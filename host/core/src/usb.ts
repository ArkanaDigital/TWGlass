/// <reference types="w3c-web-usb" />
// Enable root ADB over USB with DJI's own DUML command (ported from toolya's
// WebUSB client). Works with navigator.usb in the browser and with the `usb`
// package's WebUSB implementation in Node. Sends the firmware's known cmd_id
// only; the 0x60–0x6F scan of unknown commands needs allowScan (Developer mode).
import { device as contract, firmware, firmwareInfo, type FirmwareInfo } from "./contract.ts";
import { adbCommand, classify, clientStringPayload, prefixed, replyNote, type RootReply } from "./blackbox.ts";
import { G2Session, markerPath, type G2Firmware } from "./g2root.ts";
import { enablePlan, makePkt, parseFrames, parseHandshake, type DumlFrame, type DumlPort } from "./duml.ts";
import { sleep } from "./device.ts";
import { platform, requireInstaller, rootTarget, targets, type RootTarget } from "./targets.ts";

export interface EnableResult {
  alreadyEnabled: boolean;
  firmware: FirmwareInfo;
  deviceName?: string | null;
  cmdId?: number;
  /** how the unit was switched: DJI's DUML ADB command (Goggles 3), the N3 log-export
   *  handler, or the Goggles 2 marker written through the network name */
  method?: "duml" | "blackbox" | "ssid";
}

export interface EnableOpts {
  log: (s: string) => void;
  /** Pick the device (default: requestDevice with DJI's vendor id). */
  pick?: () => Promise<USBDevice>;
  /** Called after the handshake; return false to stop before enabling. */
  confirmFirmware: (fw: FirmwareInfo) => Promise<boolean>;
  allowScan?: boolean;
  /** Only models the mod installer supports (Goggles 3), as the generic Connect flow is:
   *  the default refuses an N3 before any packet is sent. The N3 tools pass false. */
  installerOnly?: boolean;
}

export class UsbClaimError extends Error {
  readonly reason?: string;
  constructor(reason?: string) {
    super(`could not claim the goggles' DUML USB interface${reason ? ` (${reason})` : ""} — on Windows Interface 4 needs WinUSB (Zadig), on Linux check the udev rule for 2ca3, or close other programs using the goggles`);
    this.name = "UsbClaimError";
    this.reason = reason;
  }
}

type Pipe = { iface: number; epOut: number; epIn: number };

export function adbInterfacePresent(d: USBDevice): boolean {
  for (const intf of d.configuration?.interfaces ?? [])
    for (const alt of intf.alternates)
      if (alt.interfaceClass === 0xff && alt.interfaceSubclass === 0x42 && alt.interfaceProtocol === 0x01) return true;
  return false;
}

/** The DUML pipes to try. A port's interface number comes first, with the endpoints that interface
 * actually has: the endpoint numbers depend on the USB mode (stock: 0x04/0x85 on interface 4;
 * tinkerglass mode: 0x05/0x85). Then the port's endpoint numbers wherever they are. */
export function resolvePipes(d: USBDevice, ports: DumlPort[]): Pipe[] {
  const pipes: Pipe[] = [];
  const add = (p: Pipe) => { if (!pipes.some((q) => q.iface === p.iface)) pipes.push(p); };
  const bulk = (alt: USBAlternateInterface, dir: USBDirection) => alt.endpoints.find((e) => e.direction === dir && e.type === "bulk")?.endpointNumber;
  for (const p of ports) {
    const intf = d.configuration?.interfaces.find((i) => i.interfaceNumber === p.iface);
    const alt = intf?.alternates[0];
    const o = alt && bulk(alt, "out"), i = alt && bulk(alt, "in");
    if (alt?.interfaceClass === 0xff && o !== undefined && i !== undefined) { add({ iface: p.iface, epOut: o, epIn: i }); continue; }
    let found: Pipe | undefined;
    outer: for (const x of d.configuration?.interfaces ?? [])
      for (const a of x.alternates) {
        const outs = a.endpoints.filter((e) => e.direction === "out").map((e) => e.endpointNumber);
        const ins = a.endpoints.filter((e) => e.direction === "in").map((e) => e.endpointNumber);
        if (outs.includes(p.epOut) && ins.includes(p.epIn)) { found = { iface: x.interfaceNumber, epOut: p.epOut, epIn: p.epIn }; break outer; }
      }
    add(found ?? { iface: p.iface, epOut: p.epOut, epIn: p.epIn });
  }
  return pipes;
}

async function handshake(d: USBDevice, pipe: Pipe, packets: Uint8Array[], initCount: number): Promise<Uint8Array> {
  const chunks: Uint8Array[] = [];
  let done = false;
  let reading = true;
  const seen = () => new TextDecoder("latin1").decode(concat(chunks)).includes("</dji>");
  const reader = (async () => {
    while (reading) {
      try {
        const r = await d.transferIn(pipe.epIn, 1024);
        if (r.data?.byteLength) {
          chunks.push(new Uint8Array(r.data.buffer.slice(r.data.byteOffset, r.data.byteOffset + r.data.byteLength)));
          if (seen()) { done = true; reading = false; }
        }
      } catch { break; }
    }
  })();
  for (let i = 0; i < packets.length && !done; i++) {
    try { await d.transferOut(pipe.epOut, packets[i] as BufferSource); } catch { break; }
    await sleep(i < initCount ? 50 : 60);
  }
  for (let i = 0; i < 20 && !done; i++) await sleep(50);
  reading = false;
  void reader;
  return concat(chunks);
}

function concat(parts: Uint8Array[]): Uint8Array {
  const out = new Uint8Array(parts.reduce((s, p) => s + p.length, 0));
  let o = 0;
  for (const p of parts) { out.set(p, o); o += p.length; }
  return out;
}

/** Send packets until the device disconnects (= switched to ADB). */
async function sendUntilGone(usb: USB, d: USBDevice, pipe: Pipe, pkts: Uint8Array[], waitMs: number): Promise<number | null> {
  let gone = false;
  const onDisc = (e: USBConnectionEvent) => { if (e.device === d) gone = true; };
  usb.addEventListener("disconnect", onDisc);
  try {
    await sleep(200);
    for (const pkt of pkts) {
      try { await d.transferOut(pipe.epOut, pkt as BufferSource); } catch { return pkt[10]; }
      const end = Date.now() + (pkts.length === 1 ? waitMs : 200);
      while (!gone && Date.now() < end) await sleep(100);
      if (gone) return pkt[10];
    }
    return null;
  } finally {
    usb.removeEventListener("disconnect", onDisc);
  }
}

async function readIdentity(d: USBDevice, log?: EnableOpts["log"]) {
  const probe = enablePlan(firmware.adb_cmd_id, []);
  let claimed = 0;
  let claimErr: string | undefined;
  for (const pipe of resolvePipes(d, probe.ports)) {
    try { await d.claimInterface(pipe.iface); } catch (e) {
      claimErr ??= e instanceof Error ? e.message : String(e);
      continue;
    }
    claimed++;
    log?.("handshake…");
    const hs = parseHandshake(await handshake(d, pipe, probe.handshake, probe.initCount));
    if (hs.ok) return { identity: hs, live: pipe };
    try { await d.releaseInterface(pipe.iface); } catch { /* ignore */ }
  }
  if (claimed === 0) throw new UsbClaimError(claimErr);
  throw new Error("the goggles did not answer on any DUML interface — check the cable and that they are switched on");
}

/** Read only the product and formal firmware on a stock USB connection. */
export async function stockIdentity(d: USBDevice) {
  if (d.vendorId !== contract.usb.vid || d.opened) throw new Error("Choose an available DJI USB device.");
  await d.open();
  try {
    if (!d.configuration) await d.selectConfiguration(1);
    if (adbInterfacePresent(d)) throw new Error("USB debugging is already active. Choose Connect N3.");
    const { identity } = await readIdentity(d);
    return { model: platform(identity.device ?? ""), version: identity.firmware };
  } finally { await d.close().catch(() => {}); }
}

/** The N3's log-export handler on the DUML interface: one command line per frame, run as
 *  root in `dji_services` without ADB (blackbox.ts). Keeps the interface claimed so a run
 *  of commands, as a persistence install needs, does not open and close USB each time. */
export class N3Root {
  readonly target: RootTarget;
  private readonly d: USBDevice;
  private readonly pipe: Pipe;
  // A fresh start keeps a late answer to a previous session (same fixed sequence) out.
  private seq = 0x1000 + Math.floor(Math.random() * 0xd000);

  private claimedByUs = false;
  private released = false;
  private rx: Uint8Array<ArrayBufferLike> = new Uint8Array(0);
  private reader?: Promise<void>;
  private waiting?: { match: (f: DumlFrame) => boolean; done: (f: DumlFrame | null) => void };

  private constructor(d: USBDevice, pipe: Pipe, target: RootTarget, claimedByUs = false) {
    for (const k of ["source", "destination", "cmd_set", "cmd_id", "type"] as const)
      if (typeof target[k] !== "number")
        throw new Error(`the contract has no ${k} for this model's log-export handler`);
    this.d = d;
    this.pipe = pipe;
    this.target = target;
    this.claimedByUs = claimedByUs;
  }

  /** Open and claim the DUML pipe. `verify` reads the identity XML first and refuses a
   *  unit that is not an N3: that is the stock mode, before the first command. An open
   *  after ADB came up skips the read (same interface, ADB is one function more). */
  static async open(d: USBDevice, target: RootTarget, opts: { verify: boolean; log?: (s: string) => void }): Promise<N3Root> {
    if (d.opened) throw new Error("the goggles' USB connection is already open (close the other program)");
    await d.open();
    try {
      if (!d.configuration) await d.selectConfiguration(1);
      let pipe: Pipe;
      if (opts.verify) {
        const { live, identity } = await readIdentity(d, opts.log);
        const model = platform(identity.device ?? "");
        if (model !== "zv300") throw new Error(`${model ? targets[model].name : "This unit"} is not a Goggles N3; the log-export handler is the N3's way to ADB`);
        pipe = live;
      } else {
        pipe = resolvePipes(d, enablePlan(firmware.adb_cmd_id, []).ports)[0];
        await d.claimInterface(pipe.iface);
      }
      return new N3Root(d, pipe, target);
    } catch (e) {
      await d.close().catch(() => {});
      throw e;
    }
  }

  /** A handler on a pipe the caller already claimed (the enable path's identity read). */
  static attach(d: USBDevice, pipe: Pipe, target: RootTarget): N3Root {
    return new N3Root(d, pipe, target);
  }

  /** Claim the DUML interface of a device another transport (WebADB) already opened and keeps
   *  the ADB interface of. Only the DUML interface is released by release(); the caller keeps
   *  owning the USB device. */
  static async openShared(d: USBDevice, target: RootTarget, log?: (s: string) => void): Promise<N3Root> {
    if (!d.opened) throw new Error("the goggles' USB connection is not open");
    if (!d.configuration) await d.selectConfiguration(1);
    let last: unknown;
    for (const pipe of resolvePipes(d, enablePlan(firmware.adb_cmd_id, []).ports)) {
      try {
        log?.(`claiming DUML interface ${pipe.iface} (endpoints ${pipe.epOut}/${pipe.epIn})…`);
        await d.claimInterface(pipe.iface);
        return new N3Root(d, pipe, target, true);
      } catch (e) {
        last = e;
      }
    }
    throw new Error(`could not claim the N3 log-export interface for writing /vendor${last ? ` (${last instanceof Error ? last.message : last})` : ""}; close other programs using the goggles and retry`);
  }

  /** Release only the interface openShared() claimed; leaves the shared USB device open. */
  async release(): Promise<void> {
    if (!this.claimedByUs || this.released) return;
    this.released = true;
    try { await this.d.releaseInterface(this.pipe.iface); } catch { /* device re-enumerated */ }
  }

  /** Run one command line through the handler (the contract's dedup prefix is added). */
  async run(command: string): Promise<RootReply> {
    const { destination: dst, cmd_set: cs, cmd_id: cid, type, source: src } = this.target;
    const seq = this.seq++ & 0xffff;
    const pkt = makePkt(dst!, cs!, cid!, clientStringPayload(this.target, prefixed(this.target, command)), type!, seq, src!);
    this.ensureReader();
    try {
      await this.d.transferOut(this.pipe.epOut, pkt as BufferSource);
    } catch {
      return "silent";
    }
    const frame = await this.waitFor((f) => f.seq === seq && f.src === dst && f.dst === src && f.cmdSet === cs && f.cmdId === cid, 5000);
    return classify(frame?.payload ?? null);
  }

  /** One reader for the whole session: a transferIn left pending after a reply would otherwise
   *  consume the next command's answer. Complete frames are matched to the active command. */
  private ensureReader(): void {
    if (this.reader) return;
    this.reader = (async () => {
      while (!this.released && (this.d as { opened?: boolean }).opened !== false) {
        let got = false;
        try {
          const r = await this.d.transferIn(this.pipe.epIn, 1024);
          if (r.data?.byteLength) {
            got = true;
            this.feed(new Uint8Array(r.data.buffer.slice(r.data.byteOffset, r.data.byteOffset + r.data.byteLength)));
          }
        } catch { break; }
        // a transport that answers at once (a fake, or a device with a backlog) must not
        // turn this into a busy loop while the caller waits for its deadline
        await sleep(5);
        if (!got && (this.d as { opened?: boolean }).opened === false) break;
      }
    })();
  }

  private feed(chunk: Uint8Array): void {
    const buf = concat([this.rx, chunk]);
    let i = 0;
    while (i + 13 <= buf.length) {
      if (buf[i] !== 0x55) { i++; continue; }
      const len = buf[i + 1] | ((buf[i + 2] & 0x03) << 8);
      if (len < 13) { i++; continue; }
      if (i + len > buf.length) break;
      const frame: DumlFrame = {
        src: buf[i + 4], dst: buf[i + 5], seq: buf[i + 6] | (buf[i + 7] << 8),
        type: buf[i + 8], cmdSet: buf[i + 9], cmdId: buf[i + 10],
        payload: buf.slice(i + 11, i + len - 2),
      };
      const w = this.waiting;
      if (w && w.match(frame)) {
        this.waiting = undefined;
        w.done(frame);
      }
      i += len;
    }
    this.rx = i ? buf.slice(i) : buf;
  }

  private waitFor(match: (f: DumlFrame) => boolean, ms: number): Promise<DumlFrame | null> {
    return new Promise((resolve) => {
      const timer = setTimeout(() => {
        if (this.waiting?.done === done) this.waiting = undefined;
        resolve(null);
      }, ms);
      const done = (frame: DumlFrame | null) => {
        clearTimeout(timer);
        resolve(frame);
      };
      this.waiting = { match, done };
    });
  }

  async close(): Promise<void> {
    this.released = true;
    try { await this.d.close(); } catch { /* re-enumerating */ }
  }
}

/** Goggles 2: write the marker the boot reads to pick its diagnostic (ADB) mode, with the
 *  firmware gate and the network name put back before returning (g2root.ts). */
async function g2Enable(d: USBDevice, g2: G2Session, root: RootTarget, opts: EnableOpts, probed?: G2Firmware): Promise<EnableResult> {
  const { log } = opts;
  const fw = probed ?? await g2.firmware().catch(async (e: unknown) => { await g2.close(); throw e; });
  if (!fw) {
    await g2.close();
    throw new Error("the goggles did not report a firmware version");
  }
  // Another model answers a version request too: only a build the G2 contract names makes
  // this a Goggles 2, so a stray reply can never send the network-name write to it.
  if (!fw.known) {
    await g2.close();
    throw new Error(`the unit reports ${fw.build}, which is not a Goggles 2 build this procedure knows; nothing was written`);
  }
  if (!fw.supported) {
    await g2.close();
    const names = (root.works_on_minor ?? []).map((m) => root.firmware_builds?.[String(m)]?.name ?? String(m)).join(", ");
    throw new Error(`firmware ${fw.name} (${fw.build}) does not take this procedure; it is reported on ${names} only`);
  }
  const info: FirmwareInfo = { ...firmwareInfo(null), version: fw.name, status: "supported" };
  log(`firmware ${fw.name} (${fw.build})`);
  let ok = false;
  try { ok = await opts.confirmFirmware(info); }
  catch (e) { await g2.close(); throw e; }
  if (!ok) {
    await g2.close();
    throw new Error("stopped before enabling ADB");
  }
  log(`this writes ${markerPath(root)}; the goggles take the diagnostic USB mode at the next power-on, and DJI's updater does not see them until it is removed`);
  const r = await g2.enableRoot(log).catch(async (e: unknown) => { await g2.close(); throw e; });
  await g2.close();
  log(`marker written; the network name is back to "${r.ssid}"`);
  return { alreadyEnabled: false, firmware: info, deviceName: d.productName, method: "ssid" };
}

/** Switch a stock unit to root ADB: DJI's own DUML command on Goggles 3, the log-export
 *  handler on the N3 (the contract's `root` entry says which). Neither writes a partition;
 *  a power-cycle returns the unit to how it booted. */
export async function enableAdb(usb: USB, opts: EnableOpts): Promise<EnableResult> {
  const { log } = opts;
  const d = opts.pick ? await opts.pick() : await usb.requestDevice({ filters: [{ vendorId: contract.usb.vid }] });
  log(`opening ${d.productName || "goggles"}…`);
  await d.open();
  if (d.configuration === null) await d.selectConfiguration(1);
  if (adbInterfacePresent(d)) {
    try { await d.close(); } catch { /* ignore */ }
    log("ADB is already enabled");
    return { alreadyEnabled: true, firmware: firmwareInfo(null), deviceName: d.productName };
  }
  let live: Pipe, identity: ReturnType<typeof parseHandshake>;
  try {
    ({ identity, live } = await readIdentity(d, log));
  } catch (e) {
    // A Goggles 2 answers no identity XML; its own version command does, and the marker
    // that guards is how that model gets ADB (contract `root`, transport ssid).
    const g2 = rootTarget("zv900");
    if (opts.installerOnly === false && g2?.transport === "ssid") {
      const pipe = resolvePipes(d, enablePlan(firmware.adb_cmd_id, []).ports)[0];
      const session = await G2Session.attach(d, pipe, g2).catch(() => null);
      if (session) {
        // Only a build the G2 contract names takes over; another model that merely answered
        // the version request keeps the original error, which names the real problem.
        const probed = await session.firmware().catch(() => null);
        if (probed?.known) return g2Enable(d, session, g2, opts, probed);
        await session.close().catch(() => {});
      }
    }
    await d.close().catch(() => {});
    throw e;
  }
  const model = platform(identity.device ?? "");
  const root = rootTarget(model);
  if (!root) {
    // An identity answer without a model id: the G2 tools can still tell by its version.
    if (opts.installerOnly === false) {
      const g2 = rootTarget("zv900");
      if (g2?.transport === "ssid") {
        await d.releaseInterface(live.iface).catch(() => {});
        const session = await G2Session.attach(d, live, g2).catch(() => null);
        if (session) {
          const probed = await session.firmware().catch(() => null);
          if (probed?.known) return g2Enable(d, session, g2, opts, probed);
          await session.close().catch(() => {});
        }
      }
    }
    await d.close().catch(() => {});
    throw new Error(`${model ?? "Unrecognized goggles"}: the contract has no way to enable ADB on this model`);
  }
  // The generic Connect flow is the mod installer's: it only knows Goggles 3, and refuses
  // anything else here, before a packet is sent (unchanged from before the N3 path).
  if (opts.installerOnly !== false) {
    try { requireInstaller(model); } catch (e) { await d.close().catch(() => {}); throw e; }
  }
  if (root.transport === "ssid") {
    const session = await G2Session.attach(d, live, root, false).catch(async (e: unknown) => {
      await d.close().catch(() => {});
      throw e;
    });
    return g2Enable(d, session, root, opts);
  }
  // contract/firmware.json is Goggles 3's matrix: another model's tested firmware is its target's
  const fw3 = firmwareInfo(identity.firmware ?? null);
  const fw: FirmwareInfo = fw3.version && model && (targets[model] as { firmware?: string }).firmware === fw3.version ? { ...fw3, status: "supported" } : fw3;
  log(`firmware ${fw.version ?? "unknown"} (${fw.status})`);
  let ok = false;
  try { ok = await opts.confirmFirmware(fw); }
  catch (e) { await d.close().catch(() => {}); throw e; }
  if (!ok) {
    try { await d.close(); } catch { /* ignore */ }
    throw new Error("stopped before enabling ADB");
  }

  if (root.transport === "blackbox") {
    log("enabling ADB through the N3 log-export handler…");
    const reply = await N3Root.attach(d, live, root).run(adbCommand(root)).catch((e: unknown) => {
      throw new Error(`the log-export handler: ${e instanceof Error ? e.message : String(e)}`);
    });
    try { await d.close(); } catch { /* re-enumerating */ }
    if (reply !== "ran" && reply !== "silent")
      throw new Error(`ADB was not enabled: ${replyNote(reply)}`);
    // `sys.usb.config none` tears the gadget down before the handler can answer, so a lost
    // reply is the expected case here; the caller checks that ADB actually came up.
    log(reply === "silent"
      ? "the USB configuration changed before the handler answered; the goggles reconnect in about 5 s"
      : "ADB enabled; the goggles reconnect in about 5 s");
    return { alreadyEnabled: false, firmware: fw, deviceName: d.productName, method: "blackbox" };
  }

  const plan = enablePlan(fw.adbCmdId, opts.allowScan ? firmware.scan_cmd_ids : []);
  log(`enabling ADB (cmd_id 0x${fw.adbCmdId.toString(16)})…`);
  let cmdId = await sendUntilGone(usb, d, live, [plan.enable], 5000);
  if (cmdId === null && opts.allowScan && plan.candidates.length) {
    log("no switch; scanning other cmd_ids (Developer mode)…");
    cmdId = await sendUntilGone(usb, d, live, plan.candidates, 0);
  }
  try { await d.close(); } catch { /* re-enumerating */ }
  if (cmdId === null) throw new Error("the goggles did not switch to ADB");
  log(`ADB enabled (cmd_id 0x${cmdId.toString(16)}); the goggles reconnect in about 5 s`);
  return { alreadyEnabled: false, firmware: fw, deviceName: d.productName, cmdId, method: "duml" };
}
