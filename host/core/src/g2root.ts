// Goggles 2 (ZV900) and root ADB, before any install.
//
// The unit picks its USB mode at boot from a marker file: present, it starts in the
// diagnostic mode that carries an ADB interface, absent, in the normal mode with the
// vendor interfaces. This writes that marker through the wireless module's network-name
// command: the module hands the name it is given to a shell line without quoting it, the
// kind of vendor plumbing the N3's log-export handler is (Twotoz/GxVRX documents the
// procedure for Goggles 2, cited in docs/safety.md). The name is then put back and read
// again before this returns; nothing else on the unit is written.
//
// The values (module addresses, command pairs, marker path, the builds it is reported on)
// come from contract/targets.json, not from here.
import { makePkt, parseFrames, type DumlFrame, type DumlPort } from "./duml.ts";
import { shq, sleep, type Device } from "./device.ts";
import type { RootTarget } from "./targets.ts";

export interface G2Firmware {
  /** the byte that names the build (contract `firmware_minor`) */
  minor: number;
  /** the build's name, e.g. V01.05 */
  name: string;
  build: string;
  /** the contract names this build at all (a reply from another model does not) */
  known: boolean;
  /** the contract lists this build for the procedure */
  supported: boolean;
}

export const markerPath = (target: RootTarget) => target.marker ?? "/data/enable_uvc";

/** The version reply as a firmware, or null when it is too short to name one. */
export function firmwareFromReply(reply: Uint8Array | null, target: RootTarget): G2Firmware | null {
  const at = target.firmware_minor ?? 19;
  if (!reply || reply.length <= at) return null;
  const minor = reply[at];
  const known = target.firmware_builds?.[String(minor)];
  return {
    minor,
    name: known?.name ?? `unknown (${minor})`,
    build: known?.build ?? `10.00.${minor}.??`,
    known: !!known,
    supported: (target.works_on_minor ?? []).includes(minor),
  };
}

/** A network name we may write and can put back: 1..ssid_max bytes without quotes or
 *  line breaks. */
export function assertSsid(name: Uint8Array, target: RootTarget): void {
  const max = target.ssid_max ?? 32;
  const text = new TextDecoder().decode(name);
  if (!name.length || name.length > max)
    throw new Error(`the network name is ${name.length} bytes; this takes 1 to ${max}`);
  if (/['\r\n]/.test(text))
    throw new Error(`the network name "${text}" has a quote or a line break; rename it on the goggles first`);
}

/** The value written as the network name for one shell line: the module's own wrapper
 *  quote is broken out of, the line runs, and the closing quote is restored. */
export function injectionValue(line: string): Uint8Array {
  return new TextEncoder().encode(`'\n${line}\n'`);
}

/** Reading and writing the unit's modules over the DUML pipe (sender, command set/id and
 *  sequence base are the values the Goggles 2 answers on). */
export class G2Session {
  readonly target: RootTarget;
  private readonly d: USBDevice;
  private readonly pipe: DumlPort;
  private seq = 0x6000;
  private buf = new Uint8Array(0);
  private reading = false;

  private constructor(d: USBDevice, pipe: DumlPort, target: RootTarget) {
    this.d = d;
    this.pipe = pipe;
    this.target = target;
  }

  /** A session on the vendor interface. `claim` when the interface is not already claimed
   *  (the identity read claims it; a fallback probe runs after those were released). */
  static async attach(d: USBDevice, pipe: DumlPort, target: RootTarget, claim = true): Promise<G2Session> {
    if (claim) await d.claimInterface(pipe.iface);
    const s = new G2Session(d, pipe, target);
    s.reading = true;
    void s.readLoop();
    return s;
  }

  private async readLoop(): Promise<void> {
    while (this.reading) {
      try {
        const r = await this.d.transferIn(this.pipe.epIn, 4096);
        if (r.data?.byteLength) this.feed(new Uint8Array(r.data.buffer.slice(r.data.byteOffset, r.data.byteOffset + r.data.byteLength)));
      } catch { break; }
      await sleep(5);
    }
  }

  private feed(chunk: Uint8Array): void {
    const merged = new Uint8Array(this.buf.length + chunk.length);
    merged.set(this.buf);
    merged.set(chunk, this.buf.length);
    this.buf = merged;
  }

  /** One frame off the buffer, or null while it is incomplete. 0x55 resynchronises. */
  private nextFrame(): DumlFrame | null {
    while (this.buf.length >= 4) {
      if (this.buf[0] !== 0x55) { this.buf = this.buf.subarray(1); continue; }
      const len = this.buf[1] | ((this.buf[2] & 0x03) << 8);
      if (len < 13 || len > 1024) { this.buf = this.buf.subarray(1); continue; }
      if (this.buf.length < len) return null;
      const f = parseFrames(this.buf.subarray(0, len))[0] ?? null;
      this.buf = this.buf.subarray(len);
      if (f) return f;
    }
    return null;
  }

  /** Send one request and take the reply that carries the same command set and id. */
  private async request(module: number, [cmdSet, cmdId]: [number, number], payload: number[], ms = 2000): Promise<Uint8Array | null> {
    const seq = this.seq++ & 0xffff;
    const pkt = makePkt(module, cmdSet, cmdId, payload, 0x40, seq, this.target.host ?? 0x2a);
    try { await this.d.transferOut(this.pipe.epOut, pkt as BufferSource); }
    catch { return null; }
    const end = Date.now() + ms;
    while (Date.now() < end) {
      for (let f = this.nextFrame(); f; f = this.nextFrame())
        if (f.cmdSet === cmdSet && f.cmdId === cmdId) return f.payload;
      await sleep(20);
    }
    return null;
  }

  async firmware(): Promise<G2Firmware | null> {
    return firmwareFromReply(await this.request(this.target.camera ?? 0xbc, this.target.cmd_version ?? [0x00, 0x01], []), this.target);
  }

  async ssid(): Promise<Uint8Array> {
    const reply = await this.request(this.target.wireless ?? 0x1b, this.target.cmd_get_ssid ?? [0x07, 0x07], []);
    if (!reply || reply.length < 2) throw new Error("the goggles did not report their network name");
    const len = reply[1];
    if (len + 2 > reply.length) throw new Error("the network name reply is short");
    return reply.slice(2, 2 + len);
  }

  /** Write one network name; false when the module did not answer (the line still ran). */
  async setSsid(name: Uint8Array): Promise<boolean> {
    const max = this.target.ssid_max ?? 32;
    if (!name.length || name.length > max)
      throw new Error(`the network name is ${name.length} bytes; this takes 1 to ${max}`);
    return (await this.request(this.target.wireless ?? 0x1b, this.target.cmd_set_ssid ?? [0x07, 0x08], [name.length, ...name])) !== null;
  }

  /** Write the marker, flush it, and put the network name back. A failed restore is an
   *  error the caller must show: the name is still the command line until it is set again. */
  async enableRoot(log: (s: string) => void): Promise<{ firmware: G2Firmware; ssid: string }> {
    const firmware = await this.firmware();
    if (!firmware) throw new Error("the goggles did not report a firmware version");
    if (!firmware.known)
      throw new Error(`the unit reports ${firmware.build}, which is not a Goggles 2 build; nothing was written`);
    if (!firmware.supported)
      throw new Error(`firmware ${firmware.name} (${firmware.build}) does not take this procedure; it is reported on ${(this.target.works_on_minor ?? []).map((m) => this.target.firmware_builds?.[String(m)]?.name ?? m).join(", ")} only`);
    const original = await this.ssid();
    assertSsid(original, this.target);
    const name = new TextDecoder().decode(original);
    const marker = markerPath(this.target);

    log(`writing ${marker} through the network name, then putting "${name}" back`);
    await this.setSsid(injectionValue(`touch ${marker}`));
    await sleep(500);
    await this.setSsid(injectionValue("sync"));
    await sleep(400);
    await this.setSsid(original);

    const back = await this.ssid();
    if (back.length !== original.length || back.some((b, i) => b !== original[i]))
      throw new Error(`the network name was not restored (now "${new TextDecoder().decode(back)}"); set it back on the goggles`);
    return { firmware, ssid: name };
  }

  async close(): Promise<void> {
    this.reading = false;
    try { await this.d.close(); } catch { /* re-enumerating */ }
  }
}

/** Whether the marker the boot reads is there (needs ADB). */
export async function markerPresent(dev: Device, target: RootTarget): Promise<boolean> {
  return (await dev.sh(`[ -e ${shq(markerPath(target))} ] && echo yes`)).out.trim() === "yes";
}

/** Remove the marker and flush it: the next boot is the normal USB mode. */
export async function removeMarker(dev: Device, target: RootTarget): Promise<void> {
  const r = await dev.sh(`rm -f ${shq(markerPath(target))} && sync`);
  if (r.code !== 0) throw new Error(`could not remove ${markerPath(target)}: ${r.out.trim().slice(-200)}`);
  if (await markerPresent(dev, target)) throw new Error(`${markerPath(target)} is still there after removing it`);
}
