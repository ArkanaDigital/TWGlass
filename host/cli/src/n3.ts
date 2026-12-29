// `tg` on a Goggles N3: the command names of Goggles 3, acting on the N3 Analog receiver through
// the installer the web app uses (mods/analog/web/n3analog.ts). Imported after the commands it wraps.
import { execFileSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { connect } from "node:net";
import { join } from "node:path";
import type { RootReply } from "../../core/src/blackbox.ts";
import { device } from "../../core/src/contract.ts";
import { shOk, sleep } from "../../core/src/device.ts";
import { platform, rootTarget, targets } from "../../core/src/targets.ts";
import * as A from "../../../mods/analog/web/n3analog.ts";
import { AdbDevice, adbDevices, connectDevice, usbN3 } from "./adb.ts";
import { buildN3Analog, buildN3HDZero, findNdk, ndkMissing } from "./build.ts";
import { shows } from "./commands.ts";
import { commands, DEV, ROOT, type Args, type Out } from "./registry.ts";

const cfg = A.n3AnalogConfig;
const flag = (a: Args, k: string) => (typeof a.flags.get(k) === "string" ? String(a.flags.get(k)) : undefined);
const say = (a: Args, out: Out) => (a.json ? () => {} : (s: string) => out(`  ${s}`));

/** The connected goggles when they are an N3, else null (the Goggles 3 command then runs and reports). */
async function n3Device(a: Args): Promise<AdbDevice | null> {
  try {
    const want = flag(a, "serial") ?? process.env.ANDROID_SERIAL;
    const devs = (await adbDevices(want)).filter((d) => d.state === "device");
    if (devs.length !== 1) return null;
    const model = (await new AdbDevice(devs[0].serial).sh("getprop ro.product.device")).out;
    return platform(model) === "zv300" ? await connectDevice(devs[0].serial, { requireInstaller: false }) : null;
  } catch {
    return null;
  }
}

export { usbN3 };

/** The N3's root command channel (its log-export handler over USB), as `tg adb` opens it. */
async function openRoot(a: Args, out: Out) {
  const usbMod = await import("usb").catch(() => {
    throw new Error("the 'usb' package is not installed (pnpm install; it needs libusb on Linux)");
  });
  const { N3Root } = await import("../../core/src/usb.ts");
  const dji = (await new usbMod.WebUSB({ allowAllDevices: true }).getDevices()).filter((x) => x.vendorId === device.usb.vid);
  return N3Root.open(usbN3(dji), rootTarget("zv300")!, { verify: false, log: say(a, out) });
}

async function withRoot<T>(a: Args, out: Out, f: (root: (c: string) => Promise<RootReply>) => Promise<T>): Promise<T> {
  const h = await openRoot(a, out);
  try { return await f((c) => h.run(c)); } finally { await h.close(); }
}

const HDZERO_DIR = join(ROOT, "out/n3/hdzero-receiver");

function manifestIn(dir: string): A.AnalogManifest | undefined {
  const path = join(dir, "manifest.json");
  return existsSync(path) ? A.validateAnalogManifest(JSON.parse(readFileSync(path, "utf8"))) : undefined;
}

/** The Analog + HDZero bundle file if it was built once; the plain Analog bundle has no HDZero row. */
function hdZeroManifest(): A.AnalogManifest | undefined {
  return manifestIn(HDZERO_DIR);
}

/** What `status`, `doctor` and `boot` judge by: the installed manifest, preferring Analog + HDZero
 * when that bundle is on the goggles. */
async function activeManifest(dev: AdbDevice): Promise<A.AnalogManifest> {
  const hd = hdZeroManifest();
  if (hd && (await A.inspectAnalog(dev, hd)).installed) return hd;
  for (const dir of [join(ROOT, "out/n3-analog"), join(ROOT, "host/web/static/bundle/n3-analog")]) {
    const m = manifestIn(dir);
    if (m) return m;
  }
  throw new Error("no N3 bundle built yet: run ./tg install (or ./tg web --build) once");
}

/** --bundle=<dir> (a built N3 bundle), else the working tree built into out/n3-analog, or into
 * out/n3/hdzero-receiver when the goggles already run the Analog + HDZero bundle (like the web page). */
async function bundle(a: Args, out: Out, dev?: AdbDevice) {
  let dir = flag(a, "bundle");
  if (!dir) {
    const ndk = findNdk();
    if (!ndk) throw new Error(ndkMissing());
    const standardDir = join(ROOT, "out/n3-analog");
    const m = buildN3Analog(ROOT, ndk, standardDir);
    const hd = dev ? hdZeroManifest() : undefined;
    if (dev && hd && (await A.inspectAnalog(dev, hd)).installed) {
      await buildN3HDZero(ROOT, true);
      const hm = hdZeroManifest()!;
      dir = HDZERO_DIR;
      say(a, out)(`built N3 Analog + HDZero ${hm.version} (${hm.entries.length} files)`);
    } else {
      dir = standardDir;
      say(a, out)(`built N3 Analog ${m.version} (${m.entries.length} files)`);
    }
  }
  if (!existsSync(join(dir, "manifest.json"))) throw new Error(`${dir} is not an N3 bundle (no manifest.json)`);
  const manifest = A.validateAnalogManifest(JSON.parse(readFileSync(join(dir, "manifest.json"), "utf8")));
  return { manifest, fetchBytes: async (e: A.AnalogEntry) => new Uint8Array(readFileSync(join(dir!, e.path))) };
}

function receiverSummary(s: A.AnalogState): string {
  switch (s.installState) {
    case "installed": return `N3 Analog receiver ${s.version} installed`;
    case "different": return "N3 Analog receiver files differ from this bundle (./tg install to update)";
    case "missing": return "N3 Analog receiver not installed (./tg install)";
    case "unknown": return "N3 Analog installation is incomplete or could not be verified";
  }
}

function bootSummary(s: A.AnalogState): string {
  if (s.killSwitch) return "off (kill switch)";
  if (s.permanent) return "on";
  if (s.gps !== "stock") return "unverified";
  return s.installed ? "off (./tg boot on)" : "not installed";
}

function runtimeSummary(s: A.AnalogState) {
  if (s.switching) return "switching video source";
  if (s.running) return "running";
  if (s.killSwitch) return "start disabled";
  return s.installed ? "stopped (./tg start)" : "stopped";
}

function describe(s: A.AnalogState): string {
  const st = s.status, video = A.n3VideoStatus(s);
  return [
    receiverSummary(s) + ", " + runtimeSummary(s),
    video.mode === "Analog"
      ? `mode: analog ${video.channel ?? "?"}, ${video.label}, ${st.signal_db ?? "?"} dBm, ${st.fps ?? "?"} fps, antenna ${A.activeAntenna(st)}, ${st.rx_mhz ?? "?"} MHz`
      : `mode: ${video.label}${video.mode === "DJI" && s.installed ? " (./tg config analog mode=Analog)" : ""}`,
    `boot start: ${bootSummary(s)}; GPS library ${s.gps}`,
  ].join("\n");
}

async function install(a: Args, out: Out, dev: AdbDevice, want: "keep" | "permanent") {
  const b = await bundle(a, out, dev);
  const mode = want === "keep" ? A.installMode(await A.inspectAnalog(dev, b.manifest)) : want;
  const r = await withRoot(a, out, (root) => A.installAnalog(dev, b.manifest, {
    mode, root, fetchBytes: b.fetchBytes, log: (p) => say(a, out)(`${p.step}/${p.total} ${p.detail}`),
    // the web app downloads this copy of the stock library; out/ is never committed
    backup: (stock) => {
      mkdirSync(join(ROOT, "out/n3-analog-backup"), { recursive: true });
      writeFileSync(join(ROOT, "out/n3-analog-backup/gps.default.so.stock"), stock);
    },
  }));
  return { ...r, manifest: b.manifest };
}

/** One JPEG of the panel from the receiver's display mirror. */
async function snap(dev: AdbDevice): Promise<{ jpeg: Buffer; w: number; h: number }> {
  const adb = process.env.ADB ?? "adb", sel = dev.serial ? ["-s", dev.serial] : [];
  const port = Number(execFileSync(adb, [...sel, "forward", "tcp:0", `tcp:${cfg.mirrorPort}`]).toString().trim());
  try {
    return await new Promise((resolve, reject) => {
      const s = connect(port, "127.0.0.1"), parts: Buffer[] = [];
      const req = Buffer.alloc(12);
      req.write("AG3N"); req.writeUInt16LE(1, 4); req.writeUInt16LE(30, 6); req.writeUInt16LE(80, 8);
      s.setTimeout(8000, () => s.destroy(new Error("the display mirror did not answer (is the receiver running?)")));
      s.on("error", reject);
      s.on("connect", () => s.write(req));
      s.on("data", (d: Buffer) => {
        parts.push(d);
        const all = Buffer.concat(parts);
        if (all.length < 32) return;
        const n = all.readUInt32LE(16);
        if (all.length < 32 + n) return;
        s.destroy();
        resolve({ jpeg: all.subarray(32, 32 + n), w: all.readUInt32LE(8), h: all.readUInt32LE(12) });
      });
      s.on("close", () => reject(new Error("the display mirror closed early")));
    });
  } finally {
    execFileSync(adb, [...sel, "forward", "--remove", `tcp:${port}`]);
  }
}

type N3Run = (a: Args, out: Out, dev: AdbDevice) => Promise<number>;
const pushed: N3Run = async (a, out, dev) => {
  const r = await install(a, out, dev, "keep");
  const s = await A.inspectAnalog(dev, r.manifest), boot = s.permanent && !s.killSwitch;
  out(`N3 Analog ${r.version} installed and started (boot start ${boot ? "stays on" : "off: ./tg boot on"})`,
    { ok: true, version: r.version, permanent: s.permanent, boot: boot ? "on" : "off" });
  return 0;
};

const n3: Record<string, N3Run> = {
  status: async (_a, out, dev) => {
    const s = await A.inspectAnalog(dev, await activeManifest(dev));
    out(describe(s), { ok: true, model: "zv300", ...s });
    return 0;
  },
  install: pushed,
  [`${DEV}push`]: pushed,
  uninstall: async (a, out, dev) => {
    const m = await activeManifest(dev);
    await withRoot(a, out, (root) => A.removeAnalog(dev, m, { root, log: (p) => say(a, out)(`${p.step}/${p.total} ${p.detail}`) }));
    out("N3 Analog receiver removed", { ok: true });
    return 0;
  },
  start: async (a, out, dev) => {
    await withRoot(a, out, (root) => A.startAnalog(dev, root));
    out("receiver started", { ok: true });
    return 0;
  },
  stop: async (a, out, dev) => {
    await withRoot(a, out, (root) => A.stopAnalog(dev, root));
    out("receiver stopped: DJI's own UI until ./tg start or the next boot", { ok: true });
    return 0;
  },
  boot: async (a, out, dev) => {
    const mode = a.pos[0];
    if (mode !== "on" && mode !== "off" && mode !== "never") throw new Error("usage: tg boot on|off");
    if (mode !== "on") {
      await A.setKillSwitch(dev, true);
      out("boot start off: the kill switch is set, the receiver stays installed", { ok: true, boot: "off" });
      return 0;
    }
    if (!(await A.inspectAnalog(dev, await activeManifest(dev))).permanent) await install(a, out, dev, "permanent");
    await A.setKillSwitch(dev, false);
    out("boot start on: the receiver starts with the goggles from the next power-on (./tg boot off undoes it)", { ok: true, boot: "on" });
    return 0;
  },
  config: async (a, out, dev) => {
    const pairs = a.pos.filter((p) => p.includes("="));
    if (pairs.length) {
      const want = Object.fromEntries(pairs.map((p) => {
        const id = p.slice(0, p.indexOf("=")), v = p.slice(p.indexOf("=") + 1).toLowerCase();
        const name = Object.keys(A.analogSettings[id]?.options ?? {}).find((n) => n.toLowerCase() === v);
        if (!name) throw new Error(`${p}: ${A.analogSettings[id] ? `choices: ${Object.keys(A.analogSettings[id].options).join(", ")}` : `settings: ${Object.keys(A.analogSettings).join(", ")}`}`);
        return [id, name];
      }));
      if (want.antennas === A.allFour) say(a, out)(A.fourNotice);
      await A.setAnalogSettings(dev, want);
    }
    const cur = await A.readAnalogSettings(dev);
    out(Object.entries(A.analogSettings).map(([id, s]) =>
      `${id}=${cur[id] ?? "?"}   (${s.label}: ${Object.keys(s.options).map(n => n === A.allFour ? "All four [bench only]" : n).join(", ")})`).join("\n"),
      { ok: true, config: cur });
    return 0;
  },
  logs: async (a, out, dev) => {
    const re = flag(a, "grep") ? new RegExp(flag(a, "grep")!) : null, mod = flag(a, "mod");
    const lines = (await A.readAnalogLogs(dev, Number(flag(a, "lines") ?? 60))).split(/\r?\n/)
      .filter((l) => l && (!mod || l.startsWith(mod)) && (!re || re.test(l)));
    out(lines.join("\n"), { ok: true, lines });
    return 0;
  },
  doctor: async (_a, out, dev) => {
    const m = await activeManifest(dev), s = await A.inspectAnalog(dev, m);
    const checks: [boolean, string][] = [
      [true, `${targets.zv300.name}, firmware ${targets.zv300.firmware}`],   // inspectAnalog refuses any other
      [s.installed, receiverSummary(s)],
      [s.running, "receiver " + runtimeSummary(s)],
      [s.gps !== "unknown", `GPS library: ${s.gps}${s.gps === "unknown" ? " (neither stock nor ours: boot start refuses to touch it)" : ""}`],
      [s.killSwitch || s.permanent || s.gps === "stock", `boot start: ${bootSummary(s)}`],
    ];
    out(checks.map(([ok, t]) => `${ok ? "ok  " : "FAIL"} ${t}`).join("\n"), { ok: checks.every(([ok]) => ok), checks: checks.map(([ok, text]) => ({ ok, text })) });
    return checks.every(([ok]) => ok) ? 0 : 1;
  },
  [`${DEV}shell`]: async (a, out, dev) => {
    if (!a.pos.length) throw new Error("usage: tg dev shell <command> (interactive: adb shell)");
    const r = await dev.sh(`{ ${a.pos.join(" ")}\n} 2>&1`);
    out(r.out.trimEnd() + (r.code ? `${r.out.trim() ? "\n" : ""}(exit ${r.code})` : ""), { ok: r.code === 0, code: r.code, out: r.out });
    return r.code === 0 ? 0 : 1;
  },
  [`${DEV}snap`]: async (a, out, dev) => {
    const shot = await snap(dev), file = a.pos[0] ?? `snap-${Date.now()}.jpg`;
    writeFileSync(file, shot.jpeg);
    out(`${file} (${shot.w}x${shot.h}, JPEG)`, { ok: true, file, w: shot.w, h: shot.h });
    return 0;
  },
  [`${DEV}key`]: async (a, out, dev) => {
    const keys = a.pos.map((k) => k.toUpperCase()), map: Record<string, { event: string; code: number }> = cfg.keys;
    const bad = keys.filter((k) => !map[k]);
    if (!keys.length || bad.length) throw new Error(`usage: tg dev key <KEY>... (keys: ${Object.keys(map).join(", ")})${bad.length ? `; unknown: ${bad.join(", ")}` : ""}`);
    const hold = Number(flag(a, "hold") ?? 30) / 1000, gap = Number(flag(a, "gap") ?? 400);
    // Not through withRoot: its handler answers "busy" to a press that it has sent.
    for (const k of keys) {
      const node = `/dev/input/${map[k].event}`, code = map[k].code;
      const ev = (v: number) => `sendevent ${node} 1 ${code} ${v} && sendevent ${node} 0 0 0`;
      await shOk(dev, `${ev(1)} && sleep ${hold} && ${ev(0)}`);
      await sleep(gap);
    }
    const file = flag(a, "snap");
    if (file) writeFileSync(file, (await snap(dev)).jpeg);
    out(`pressed ${keys.join(" ")}${file ? `; ${file}` : ""}`, { ok: true, keys, file });
    return 0;
  },
};

for (const [name, run] of Object.entries(n3)) {
  const g3 = commands[name];
  commands[name] = { ...g3, run: async (a, out) => {
    // looking for an N3 calls adb: what Goggles 3's command refuses before any device access is refused before it here too
    if (name === "config") shows(a, "show-secrets");
    const dev = await n3Device(a);
    return dev ? run(a, out, dev) : g3.run(a, out);
  } };
}
