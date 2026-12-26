// Screen Cast on Goggles N3: build the G3 bridge for arm64, deploy it to /vendor (dji_services
// cannot execute files under /data under enforcing SELinux), launch it through the N3 log-export
// handler, and open an ADB forward to the bridge's loopback listener.
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { shq, sleep } from "../../core/src/device.ts";
import { replyNote, type RootReply } from "../../core/src/blackbox.ts";
import { device } from "../../core/src/contract.ts";
import { rootTarget, targets } from "../../core/src/targets.ts";
import { N3Root } from "../../core/src/usb.ts";
import { usbN3, type AdbDevice } from "./adb.ts";
import { buildN3Screencast, buildN3ScreenSource, findNdk, ndkMissing } from "./build.ts";
import { ROOT } from "./registry.ts";

export const n3Screencast = targets.zv300.screencast;
const LABEL = "u:object_r:system_data_file:s0";

const sha256 = (data: Uint8Array) => createHash("sha256").update(data).digest("hex");

/** A shell command line through the N3 log-export handler, with the same retries as the web installer. */
async function rceRun(root: (command: string) => Promise<RootReply>, command: string,
  opts: { retrySilent?: boolean; silentOk?: boolean } = {}): Promise<void> {
  const target = rootTarget("zv300");
  if (!target) throw new Error("The contract has no N3 log-export handler.");
  const full = `${target.dedup_prefix ?? "foo;"}${command}`;
  if (new TextEncoder().encode(full).length > (target.string_max ?? 254))
    throw new Error("The N3 log-export command is too long.");
  let reply: RootReply = "busy";
  for (let i = 0; i < 10; i++) {
    if (i) await sleep(300);
    reply = await root(command);
    if (reply === "ran" || (reply === "silent" && opts.silentOk)) return;
    if (reply === "busy" || (reply === "silent" && opts.retrySilent)) continue;
    break;
  }
  throw new Error(`The N3 log-export handler did not run the Screen Cast command: ${replyNote(reply)}`);
}

/** Run one N3 command in dji_services through the log-export handler and close its USB claim. */
export async function withN3Root<T>(f: (run: (command: string) => Promise<RootReply>) => Promise<T>,
  log: (s: string) => void = () => {}): Promise<T> {
  const target = rootTarget("zv300");
  if (!target) throw new Error("The contract has no N3 log-export handler.");
  const usbMod = await import("usb").catch(() => {
    throw new Error("the 'usb' package is not installed (pnpm install; it needs libusb on Linux)");
  });
  const usb = new usbMod.WebUSB({ allowAllDevices: true });
  let dji = (await usb.getDevices()).filter((x: { vendorId: number }) => x.vendorId === device.usb.vid);
  for (let i = 1; i < 30 && !dji.length; i++) {
    await sleep(200);
    dji = (await usb.getDevices()).filter((x: { vendorId: number }) => x.vendorId === device.usb.vid);
  }
  const root = await N3Root.open(usbN3(dji), target, { verify: false, log });
  try { return await f((c) => root.run(c)); } finally { await root.close(); }
}

export function n3ScreencastScripts() {
  const d = n3Screencast.stateDir;
  const go = `#!/system/bin/sh
D=${shq(d)}
mkdir -p "$D/run"
export TG_RUN_DIR="$D/run" TG_CONFIG_FILE="$D/${n3Screencast.config}"
setsid ${n3Screencast.vendor} --listen=127.0.0.1:${n3Screencast.port} >"$D/${n3Screencast.out}" 2>&1 </dev/null &
`;
  const stop = `#!/system/bin/sh
D=${shq(d)}
export TG_RUN_DIR="$D/run" TG_CONFIG_FILE="$D/${n3Screencast.config}"
${n3Screencast.vendor} --stop >/dev/null 2>&1
`;
  const conf = `port=${n3Screencast.port}\ndiscovery=0\n`;
  return { go, stop, conf };
}

async function ensureStateDir(dev: AdbDevice, run: (c: string) => Promise<RootReply>) {
  const d = n3Screencast.stateDir;
  let r = await dev.sh(`umask 022; mkdir -p ${shq(d)}/run 2>&1`);
  if (r.code === 0 && !/permission denied/i.test(r.out)) return;
  await rceRun(run, `chcon -R ${LABEL} ${shq(d)} 2>/dev/null; chcon ${LABEL} /data/local/tmp 2>/dev/null; true`);
  r = await dev.sh(`umask 022; mkdir -p ${shq(d)}/run; chmod 755 ${shq(d)} 2>&1`);
  if (r.code !== 0) throw new Error(`Cannot create ${d} on the N3: ${r.out.trim() || "permission denied"}`);
}

async function shaOnDevice(dev: AdbDevice, path: string): Promise<string> {
  const r = await dev.sh(`sha256sum ${shq(path)} 2>/dev/null`);
  return r.code === 0 ? (r.out.match(/^([0-9a-f]{64})\b/)?.[1] ?? "") : "";
}

/** Build the bridge and the stream-source helper and install their scripts/config; copy the
 *  executables to /vendor only when either changed. The helper turns on the N3 display capture. */
async function deployWithRun(dev: AdbDevice, run: (command: string) => Promise<RootReply>,
  log: (s: string) => void): Promise<{ sha: string; vendorUpdated: boolean }> {
  const ndk = findNdk();
  if (!ndk) throw new Error(ndkMissing());
  log("building the N3 Screen Cast bridge and source helper…");
  const binary = new Uint8Array(readFileSync(buildN3Screencast(ROOT, ndk)));
  const screensrc = new Uint8Array(readFileSync(buildN3ScreenSource(ROOT, ndk)));
  const sha = sha256(binary), shaSrc = sha256(screensrc), s = n3ScreencastScripts();
  const d = n3Screencast.stateDir, staged = `${d}/screencast_bridge`, stagedSrc = `${d}/tw-screensrc`;
  const needBridge = (await shaOnDevice(dev, n3Screencast.vendor)) !== sha;
  const needSrc = (await shaOnDevice(dev, n3Screencast.screensrc)) !== shaSrc;
  const vendorUpdated = needBridge || needSrc;
  await ensureStateDir(dev, run);
  await dev.push(staged, binary, 0o755);
  await dev.push(stagedSrc, screensrc, 0o755);
  await dev.push(`${d}/${n3Screencast.launch}`, new TextEncoder().encode(s.go), 0o755);
  await dev.push(`${d}/${n3Screencast.stop}`, new TextEncoder().encode(s.stop), 0o755);
  await dev.push(`${d}/${n3Screencast.config}`, new TextEncoder().encode(s.conf), 0o644);
  if (await shaOnDevice(dev, staged) !== sha) throw new Error("The staged N3 Screen Cast bridge checksum did not verify.");
  if (await shaOnDevice(dev, stagedSrc) !== shaSrc) throw new Error("The staged N3 stream source helper checksum did not verify.");
  if (vendorUpdated) {
    if (await bridgeRunning(dev)) {
      log("stopping the running N3 Screen Cast bridge before replacing its binary…");
      await rceRun(run, `sh ${shq(`${d}/${n3Screencast.stop}`)}`, { silentOk: true });
      const end = Date.now() + 10000;
      while ((await bridgeRunning(dev)) && Date.now() < end) await sleep(200);
      if (await bridgeRunning(dev)) throw new Error("the running N3 Screen Cast bridge did not stop before the update");
    }
    log("copying /vendor/tw-screencast and /vendor/tw-screensrc (dji_services cannot execute /data files)…");
    await dev.sh("mount -o remount,rw /vendor");
    try {
      if (needBridge) {
        await rceRun(run, `cp ${shq(staged)} ${shq(n3Screencast.vendor)} && chmod 755 ${shq(n3Screencast.vendor)}`, { retrySilent: true });
        if (await shaOnDevice(dev, n3Screencast.vendor) !== sha)
          throw new Error("The installed /vendor/tw-screencast checksum did not verify.");
      }
      if (needSrc) {
        await rceRun(run, `cp ${shq(stagedSrc)} ${shq(n3Screencast.screensrc)} && chmod 755 ${shq(n3Screencast.screensrc)}`, { retrySilent: true });
        if (await shaOnDevice(dev, n3Screencast.screensrc) !== shaSrc)
          throw new Error("The installed /vendor/tw-screensrc checksum did not verify.");
      }
    } finally {
      for (let i = 0; i < 3; i++) {
        const r = await dev.sh("mount -o remount,ro /vendor");
        if (r.code === 0) break;
        await sleep(250);
      }
    }
    const ro = await dev.sh("grep ' /vendor ' /proc/mounts");
    if (ro.out.trim() && !/\sro[,\s]/.test(ro.out))
      throw new Error("Could not confirm /vendor is read-only after installing Screen Cast.");
  }
  return { sha, vendorUpdated };
}

export async function deployN3Screencast(dev: AdbDevice, log: (s: string) => void = () => {}): Promise<{ sha: string; vendorUpdated: boolean }> {
  let result: { sha: string; vendorUpdated: boolean } = { sha: "", vendorUpdated: false };
  await withN3Root(async (run) => { result = await deployWithRun(dev, run, log); });
  return result;
}

const lockPath = () => `${n3Screencast.stateDir}/run/bridge.lock`;

async function bridgeRunning(dev: AdbDevice): Promise<boolean> {
  const r = await dev.sh(`set -- $(ls -i ${shq(lockPath())} 2>/dev/null); [ -n "$1" ] && grep -q ":$1 " /proc/locks`);
  return r.code === 0;
}

/** Launch the bridge through the log-export handler and wait until it listens on 127.0.0.1:port. */
export async function startN3Screencast(dev: AdbDevice, log: (s: string) => void = () => {}): Promise<void> {
  const logPath = `${n3Screencast.stateDir}/${n3Screencast.log}`;
  const outPath = `${n3Screencast.stateDir}/${n3Screencast.out}`;
  // One USB claim for deploy, display-source enable and launch: closing and re-claiming the DUML
  // interface in quick succession occasionally leaves macOS enumerating no DJI device for a moment.
  await withN3Root(async (run) => {
    await deployWithRun(dev, run, log);
    // The N3 boots with stream_source_type=0; without this the liveview channel never sends.
    await rceRun(run, `${n3Screencast.screensrc} 1`, { retrySilent: true });
    await rceRun(run, `rm -f ${shq(logPath)}; sh ${shq(n3Screencast.stateDir + "/" + n3Screencast.launch)}`, { silentOk: true });
  });
  const end = Date.now() + 15000;
  let text = "";
  while (Date.now() < end) {
    await sleep(250);
    const r = await dev.sh(`cat ${shq(logPath)} 2>/dev/null; echo; echo @@OUT; cat ${shq(outPath)} 2>/dev/null`);
    text = r.out;
    const up = new RegExp(`listening on 127\\.0\\.0\\.1 TCP ${n3Screencast.port}\\b`).test(text);
    if (up) return;
    if (/not serving:|Permission denied|exec format|No such file/i.test(text)) break;
  }
  const tail = text.trim().split("\n").slice(-4).join(" | ");
  throw new Error(`the N3 Screen Cast bridge did not start listening within 15 s${tail ? `: ${tail}` : ""}`);
}

/** Stop a running N3 bridge; false when none was running. */
export async function stopN3Screencast(dev: AdbDevice, log: (s: string) => void = () => {}): Promise<boolean> {
  const was = await bridgeRunning(dev);
  const stop = `${n3Screencast.stateDir}/${n3Screencast.stop}`;
  if (!was && !(await dev.sh(`test -f ${shq(stop)}`)).code) return false;
  await withN3Root((run) => rceRun(run, `sh ${shq(stop)}`, { silentOk: true }));
  const end = Date.now() + 10000;
  while (Date.now() < end) {
    if (!(await bridgeRunning(dev))) return was;
    await sleep(200);
  }
  log("the N3 Screen Cast bridge is still running");
  throw new Error("the N3 Screen Cast bridge did not stop within 10 s");
}

function adb(dev: AdbDevice, args: string[]): string {
  const exe = process.env.ADB ?? "adb";
  return execFileSync(exe, [...(dev.serial ? ["-s", dev.serial] : []), ...args], { encoding: "utf8" }).trim();
}

/** Forward a random local port to the bridge on the N3 and return it. */
export function forwardN3Cast(dev: AdbDevice): number {
  return Number(adb(dev, ["forward", "tcp:0", `tcp:${n3Screencast.port}`]));
}

export function removeN3Forward(dev: AdbDevice, localPort: number): void {
  try { adb(dev, ["forward", "--remove", `tcp:${localPort}`]); } catch { /* already gone */ }
}

/** Forward a fixed local port (the default bridge port) for an external receiver such as ark-goggles. */
export function forwardN3Fixed(dev: AdbDevice, localPort = n3Screencast.port): number {
  try {
    adb(dev, ["forward", `tcp:${localPort}`, `tcp:${n3Screencast.port}`]);
  } catch (e) {
    throw new Error(`cannot forward local TCP ${localPort} to the N3: ${e instanceof Error ? e.message : String(e)}`);
  }
  return localPort;
}
