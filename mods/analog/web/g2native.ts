// Native Goggles 2 internal analog radio control: patch the unit's own Pigeon
// images, bring the die up through volatile LK mode 0, start the on-die FM-S8
// producer and the TWGlass display mods, and restore stock on Stop.
// Ported from LAP87/OpenDJI sdr/{pigeon_bringup.py,pigeon_iq_tx.c} and
// tools/pigeon/pigeon_patch_analog.py (MIT; see mods/analog/g2/opendji/).
import { sha256Hex } from "#core/bundle.ts";
import { shOk, shq, sleep, type Device } from "#core/device.ts";
import { targets } from "#core/targets.ts";
import {
  G2_BUNDLE_PATHS, entryOf, remoteFor, type G2BundleManifest,
} from "./g2bundle.ts";
import { g2Target } from "./g2install.ts";
import { buildPigeonAnalogImages, type PigeonImagesInput } from "./pigeon-image.ts";

const native = targets.zv900.analog.pigeonNative;
const pigeon = targets.zv900.analog.pigeon;

export type G2Rate = "color" | "mono";
export type G2DisplayRoute = "sdr-view" | "video0";

export interface G2NativeContext {
  dev: Pick<Device, "sh" | "push" | "pull">;
  manifest: G2BundleManifest;
  stageDir: string;
  log: (s: string) => void;
}

export function nativeContext(
  dev: Pick<Device, "sh" | "push" | "pull">,
  manifest: G2BundleManifest,
  stageDir: string,
  log: (s: string) => void = () => {},
): G2NativeContext {
  return { dev, manifest, stageDir, log };
}

export interface G2StockImages {
  normal: Uint8Array;
  cp: Uint8Array;
  info: Uint8Array;
}

export interface G2PatchedImages {
  normal: Uint8Array;
  cp: Uint8Array;
  info: Uint8Array;
}

function patchedRemote(ctx: G2NativeContext, kind: keyof G2StockImages): string {
  return `${ctx.stageDir}/${native.patched[kind]}`;
}

async function verifyFile(ctx: G2NativeContext, path: string): Promise<string> {
  const entry = entryOf(ctx.manifest, path);
  const remote = remoteFor(ctx.stageDir, path);
  const r = await ctx.dev.sh(
    `test -f ${shq(remote)} && test ! -L ${shq(remote)} && test "$(stat -c %h ${shq(remote)})" = 1 && ` +
    `test "$(sha256sum < ${shq(remote)} | cut -c1-64)" = ${shq(entry.sha256)}`);
  if (r.code !== 0) throw new Error(`G2 bundle file ${path} is missing or does not verify. Install the receiver again.`);
  return remote;
}

async function checkBootarea(ctx: G2NativeContext): Promise<void> {
  const want = native.images.bootarea.sha256;
  const r = await ctx.dev.sh(`sha256sum < ${shq(native.bootarea)} | cut -c1-64`);
  if (r.code !== 0 || r.out.trim() !== want)
    throw new Error(`Unsupported Pigeon bootarea (expected stock fw 10.00.81.84 ${want.slice(0, 12)}...); nothing was patched.`);
}

export async function pullStockPigeonImages(ctx: G2NativeContext): Promise<G2StockImages> {
  await g2Target(ctx.dev, native.incremental);
  const out = {} as G2StockImages;
  for (const kind of ["normal", "cp", "info"] as const) {
    const spec = native.images[kind];
    const path = `${native.vendorDir}/${spec.file}`;
    ctx.log(`Reading ${spec.file} from the goggles…`);
    const bytes = await ctx.dev.pull(path);
    const got = await sha256Hex(bytes);
    if (got !== spec.sha256)
      throw new Error(`Unsupported Pigeon ${spec.file} (${got.slice(0, 12)}…); only stock radio image 10.00.81.84 is supported. Nothing was patched.`);
    out[kind] = bytes;
  }
  await checkBootarea(ctx);
  return out;
}

export async function preparePigeonImages(
  ctx: G2NativeContext,
  opts: { key: Uint8Array; hook: Uint8Array; freqMhz: number; lockAllTables?: boolean; stock: G2StockImages },
): Promise<G2PatchedImages> {
  await g2Target(ctx.dev, native.incremental);
  if (opts.key.length !== 16) throw new Error("TBIE key must be 16 bytes.");
  ctx.log(`Patching Pigeon images for ${opts.freqMhz} MHz…`);
  const patched = await buildPigeonAnalogImages(
    { normal: opts.stock.normal, cp: opts.stock.cp, info: opts.stock.info },
    { key: opts.key, hook: opts.hook, freqMhz: opts.freqMhz, lockAllTables: opts.lockAllTables });
  await shOk(ctx.dev, `umask 022; mkdir -p ${shq(ctx.stageDir)}`);
  for (const kind of ["normal", "cp", "info"] as const) {
    const remote = patchedRemote(ctx, kind);
    ctx.log(`Uploading patched ${kind} image…`);
    await ctx.dev.push(remote, patched[kind], 0o600);
    await g2Target(ctx.dev, native.incremental);
    const sha = await sha256Hex(patched[kind]);
    const r = await ctx.dev.sh(
      `test -f ${shq(remote)} && test ! -L ${shq(remote)} && test "$(sha256sum < ${shq(remote)} | cut -c1-64)" = ${shq(sha)}`);
    if (r.code !== 0) throw new Error(`Pigeon ${kind} image did not verify after upload.`);
  }
  return patched;
}

const hex4 = (n: number) => n.toString(16).padStart(4, "0");

async function listUsbNodes(dev: Pick<Device, "sh">, vid: number, pid: number): Promise<string[]> {
  const v = hex4(vid), p = hex4(pid);
  const script =
    `for d in ${native.sysfs}/*; do ` +
    `[ -f "$d/idVendor" ] || continue; ` +
    `[ "$(cat "$d/idVendor" 2>/dev/null)" = ${shq(v)} ] || continue; ` +
    `[ "$(cat "$d/idProduct" 2>/dev/null)" = ${shq(p)} ] || continue; ` +
    `printf '%s/%03d/%03d\\n' ${shq(native.usbRoot)} "$(cat "$d/busnum" 2>/dev/null)" "$(cat "$d/devnum" 2>/dev/null)"; ` +
    `done`;
  const r = await dev.sh(script);
  if (r.code !== 0) throw new Error("Could not read the goggles' USB device list.");
  return [...new Set(r.out.split(/\r?\n/).map((s) => s.trim())
    .filter((s) => /^\/dev\/bus\/usb\/\d{3}\/\d{3}$/.test(s)))];
}

async function waitUsbNode(
  ctx: G2NativeContext, vid: number, pid: number, ms: number, label: string,
): Promise<string> {
  const deadline = Date.now() + ms;
  for (;;) {
    const nodes = await listUsbNodes(ctx.dev, vid, pid);
    if (nodes.length === 1) return nodes[0];
    if (nodes.length > 1) throw new Error(`Multiple ${label} USB devices found; refusing to choose one.`);
    if (Date.now() >= deadline) throw new Error(`Timed out waiting for ${label} (${hex4(vid)}:${hex4(pid)}).`);
    await sleep(250);
  }
}

export async function currentPigeonNode(ctx: G2NativeContext): Promise<string> {
  return waitUsbNode(ctx, native.usb.pigeon.vid, native.usb.pigeon.pid, 0, "Pigeon radio");
}

async function pulseGpio0(ctx: G2NativeContext): Promise<void> {
  const g = native.gpio;
  await shOk(ctx.dev,
    `(echo 0 > ${shq(g.export)} 2>/dev/null || true); echo out > ${shq(g.direction)}; ` +
    `echo 0 > ${shq(g.value)}; sleep 1; echo 1 > ${shq(g.value)}`);
}

export async function restorePigeonRadio(ctx: G2NativeContext): Promise<string> {
  ctx.log("Restoring stock Pigeon radio…");
  await shOk(ctx.dev, `setprop ${shq(native.agentProp)} 1`);
  await sleep(500);
  await pulseGpio0(ctx);
  try {
    const node = await waitUsbNode(ctx, native.usb.pigeon.vid, native.usb.pigeon.pid,
      native.timeouts.restoreMs, "stock Pigeon radio");
    ctx.log(`Stock Pigeon radio is back at ${node}.`);
    return node;
  } catch (e) {
    throw new Error(`Stock Pigeon radio did not return (${(e as Error).message}). Power-cycle the goggles, then use Restore stock radio again.`);
  }
}

export async function bringupPigeonRadio(ctx: G2NativeContext, patched: G2PatchedImages): Promise<string> {
  await g2Target(ctx.dev, native.incremental);
  const dieProbe = await verifyFile(ctx, G2_BUNDLE_PATHS.dieProbe);
  for (const kind of ["normal", "cp", "info"] as const) {
    const remote = patchedRemote(ctx, kind);
    const sha = await sha256Hex(patched[kind]);
    const r = await ctx.dev.sh(
      `test -f ${shq(remote)} && test ! -L ${shq(remote)} && test "$(sha256sum < ${shq(remote)} | cut -c1-64)" = ${shq(sha)}`);
    if (r.code !== 0) throw new Error(`Patched Pigeon ${kind} image is missing or changed at ${remote}.`);
  }
  await checkBootarea(ctx);
  const partition = native.partitions;
  const plan: [string, string][] = [
    [partition.info, patchedRemote(ctx, "info")],
    [partition.rta7, native.nvram.rta7],
    [partition.rf, native.nvram.rf],
    [partition.amt, native.nvram.amt],
    [partition.package, patchedRemote(ctx, "cp")],
    [partition.normal, patchedRemote(ctx, "normal")],
  ];
  const forbidden = new Set(partition.forbidden);
  for (const [part] of plan) {
    if (forbidden.has(part)) throw new Error(`SAFETY ABORT: forbidden partition ${part}.`);
  }
  let started = false;
  try {
    ctx.log("Stopping the radio agent and pulsing the Pigeon reset line…");
    await shOk(ctx.dev, `setprop ${shq(native.agentProp)} 0`);
    started = true;
    await sleep(native.timeouts.settleMs);
    await pulseGpio0(ctx);
    const bootrom = await waitUsbNode(ctx, native.usb.bootrom.vid, native.usb.bootrom.pid,
      native.timeouts.bootromMs, "Pigeon BootROM");
    ctx.log("Loading the stock bootarea into Pigeon LK…");
    const br = await ctx.dev.sh(
      `DIE_PROBE_ALLOW_SEND=1 ${shq(dieProbe)} ${shq(bootrom)} brload ${shq(native.bootarea)}`);
    if (br.code !== 0) throw new Error(`Pigeon brload failed: ${br.out.trim().slice(-300)}`);
    const lk = await waitUsbNode(ctx, native.usb.lk.vid, native.usb.lk.pid, native.timeouts.lkMs, "Pigeon LK");
    const gv = await ctx.dev.sh(`DIE_PROBE_ALLOW_SEND=1 ${shq(dieProbe)} ${shq(lk)} fbgetvar`);
    if (gv.code !== 0) throw new Error(`Pigeon LK did not answer fbgetvar: ${gv.out.trim().slice(-300)}`);
    ctx.log("Staging the volatile Pigeon images through LK (mode 0, no modem-pub_key)…");
    for (const [part, path] of plan) {
      if (forbidden.has(part)) throw new Error(`SAFETY ABORT: forbidden partition ${part}.`);
      const r = await ctx.dev.sh(`${shq(native.fastboot)} flash ${shq(part)} ${shq(path)}`);
      const last = part === partition.normal;
      if (r.code !== 0 && !last) throw new Error(`fastboot flash ${part} failed: ${r.out.trim().slice(-300)}`);
      ctx.log(`Staged ${part}`);
    }
    const node = await waitUsbNode(ctx, native.usb.pigeon.vid, native.usb.pigeon.pid,
      native.timeouts.pigeonMs, "Pigeon Linux");
    ctx.log("Keeping the stock radio agent alive for the session…");
    await shOk(ctx.dev, `setprop ${shq(native.agentProp)} 1`);
    await sleep(native.timeouts.keepaliveMs);
    return node;
  } catch (e) {
    if (started) {
      try { await restorePigeonRadio(ctx); }
      catch (re) { ctx.log(`Restore after failure: ${(re as Error).message}`); }
    }
    throw e;
  }
}

async function pigeonAdb(ctx: G2NativeContext, node: string, command: string): Promise<string> {
  const adb = await verifyFile(ctx, G2_BUNDLE_PATHS.pigeonAdb);
  return shOk(ctx.dev, `${shq(adb)} ${shq(node)} ${shq(command)}`);
}

function toBase64(bytes: Uint8Array): string {
  let binary = "";
  for (let i = 0; i < bytes.length; i += 0x8000)
    binary += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(binary);
}

export async function startPigeonProducer(
  ctx: G2NativeContext, node: string, rate: G2Rate, log?: (s: string) => void,
): Promise<void> {
  const remote = await verifyFile(ctx, G2_BUNDLE_PATHS.pigeonIqTx);
  const bytes = await ctx.dev.pull(remote);
  const entry = entryOf(ctx.manifest, G2_BUNDLE_PATHS.pigeonIqTx);
  if (bytes.length !== entry.size || await sha256Hex(bytes) !== entry.sha256)
    throw new Error("Pigeon producer binary changed on the goggles; reinstall the receiver.");
  const b64 = toBase64(bytes);
  log?.("Stopping any previous Pigeon producer…");
  await pigeonAdb(ctx, node,
    "touch /tmp/pigeon_stop; sleep 0.4; rm -f /tmp/tx.b64 /tmp/pigeon_iq_tx /tmp/pigeon_stop /tmp/iq_tx.log /tmp/pigeon_nf");
  const chunk = native.producer.chunkChars;
  for (let at = 0; at < b64.length; at += chunk) {
    const part = b64.slice(at, at + chunk);
    await pigeonAdb(ctx, node, `printf %s ${part} >> /tmp/tx.b64`);
  }
  log?.("Starting the Pigeon FM-S8 producer…");
  const rateArg = rate === "mono" ? " 7m" : "";
  await pigeonAdb(ctx, node,
    `busybox base64 -d /tmp/tx.b64 > /tmp/pigeon_iq_tx && chmod +x /tmp/pigeon_iq_tx && ` +
    `busybox nohup /tmp/pigeon_iq_tx ${native.producer.halves}${rateArg} >/tmp/iq_tx.log 2>&1 </dev/null &`);
}

export async function stopPigeonProducer(ctx: G2NativeContext, node: string): Promise<void> {
  try {
    await pigeonAdb(ctx, node,
      `touch /tmp/pigeon_stop; i=0; while [ $i -lt 30 ]; do ps | grep -q "[p]igeon_iq_tx" || break; sleep 0.1; i=$((i+1)); done`);
  } catch (e) {
    ctx.log(`Pigeon producer stop: ${(e as Error).message}`);
  }
}

export async function startG2Display(ctx: G2NativeContext, route: G2DisplayRoute = "sdr-view"): Promise<void> {
  const loader = await verifyFile(ctx, G2_BUNDLE_PATHS.loader);
  const hookSrc = await verifyFile(ctx, G2_BUNDLE_PATHS.hookLib);
  const viewSrc = await verifyFile(ctx, route === "video0" ? G2_BUNDLE_PATHS.video0 : G2_BUNDLE_PATHS.view);
  const viewEntry = entryOf(ctx.manifest, route === "video0" ? G2_BUNDLE_PATHS.video0 : G2_BUNDLE_PATHS.view);
  const hookEntry = entryOf(ctx.manifest, G2_BUNDLE_PATHS.hookLib);
  const odji = pigeon.dir;
  const modsDir = `${ctx.stageDir}/display/${native.display.modsPrefix}${route}`;
  const hookDst = `${modsDir}/mod_display_hook.so`;
  const viewName = route === "video0" ? "mod_g2_video0.so" : "mod_sdr_view.so";
  const viewDst = `${modsDir}/${viewName}`;
  const g = native.glasses;
  await shOk(ctx.dev,
    `umask 022; mkdir -p ${shq(odji)} ${shq(modsDir)}; ` +
    `rm -f ${shq(modsDir + "/mod_display_hook.so")} ${shq(modsDir + "/mod_sdr_view.so")} ${shq(modsDir + "/mod_g2_video0.so")}; ` +
    `cp ${shq(hookSrc)} ${shq(hookDst)} && cp ${shq(viewSrc)} ${shq(viewDst)} && chmod 755 ${shq(hookDst)} ${shq(viewDst)} && ` +
    `test "$(sha256sum < ${shq(hookDst)} | cut -c1-64)" = ${shq(hookEntry.sha256)} && ` +
    `test "$(sha256sum < ${shq(viewDst)} | cut -c1-64)" = ${shq(viewEntry.sha256)}`);
  await shOk(ctx.dev,
    `rm -f ${shq(odji + "/glasses.log")} ${shq(odji + "/sdr-view.log")} ${shq(odji + "/display-hook.state")} ${shq(odji + "/display-hook.log")} ` +
    `${shq(odji + "/loader.log")} ${shq(odji + "/state")} ${shq(odji + "/frames")} ${shq(odji + "/mods.list")} ${shq(odji + "/mods.available")} ` +
    `${shq(odji + "/g2-video0.log")} ${shq(odji + "/DISABLED")}; rm -f ${shq(odji + "/" + native.display.fullFlag)} ${shq(odji + "/sdr-view-off")} ${shq(odji + "/analog-on")} ` +
    `${shq(odji + "/g2-video0-off")}; ` +
    (route === "sdr-view" ? `touch ${shq(odji + "/" + native.display.fullFlag)}` : "true"));
  const preload = `${loader}:${hookDst}`;
  await shOk(ctx.dev,
    `setprop ${shq(g.serviceProp)} 0; stop ${shq(g.name)} 2>/dev/null || true; pkill -x ${shq(g.name)} 2>/dev/null || true; ` +
    `sleep 0.5; setsid env LD_PRELOAD=${shq(preload)} ODJI_MODS_DIR=${shq(modsDir)} ` +
    `${shq(g.bin)} -g -f </dev/null >${shq(odji + "/glasses.log")} 2>&1 & true`);
  await sleep(500);
}

export async function stopG2Display(ctx: G2NativeContext): Promise<void> {
  const g = native.glasses;
  const odji = pigeon.dir;
  await ctx.dev.sh(
    `stop ${shq(g.name)} 2>/dev/null || true; pkill -x ${shq(g.name)} 2>/dev/null || true; ` +
    `setprop ${shq(g.serviceProp)} 0; rm -f ${shq(odji + "/" + native.display.fullFlag)}; sleep 0.5; ` +
    `setprop ${shq(g.serviceProp)} 1; start ${shq(g.name)} 2>/dev/null || true`).catch(() => {});
  await sleep(500);
}

export async function cleanupG2State(ctx: G2NativeContext): Promise<void> {
  const odji = pigeon.dir;
  const files = [
    native.display.fullFlag, "sdr-view-off", "analog-on", "g2-video0-off", "analog.cmd", "analog.status",
    "pigeon_nf.req", "glasses.log", "sdr-view.log", "display-hook.log", "display-hook.state", "loader.log",
    "state", "frames", "mods.list", "mods.available", "g2-video0.log", "DISABLED", pigeon.canvas,
  ];
  await ctx.dev.sh(`rm -f ` + files.map((f) => shq(`${odji}/${f}`)).join(" ")).catch(() => {});
}
