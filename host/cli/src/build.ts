// tg dev build — compile the runtime, core modules and mods with the Android NDK
// and write the bundle (out/twglass-<version>.zip). Every ELF is checked for
// allowed dependencies; the total code size is checked against the budget.
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { copyFileSync, existsSync, globSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { basename, dirname, join, relative } from "node:path";
import { BUNDLE_SCHEMA, sha256Hex, writeBundle, type BundleMeta, type BundleMod, type FileEntry, type Label } from "../../core/src/bundle.ts";
import { dirName, isCore, isDeveloperOnly, modRoot, preloadPath, requiredIds, validateManifest, type BuildUnit, type Manifest } from "../../core/src/mod/manifest.ts";
import device from "../../../contract/device.json" with { type: "json" };
import targets from "../../../contract/targets.json" with { type: "json" };
import { G2_BUNDLE_PATHS, g2AnalogFlags, g2ScreenFlags } from "../../core/src/g2analog.ts";
import type { G2BundleEntry, G2BundleManifest, G2BundleRole } from "../../../mods/analog/web/g2bundle.ts";
import { RTOS_HOOK_MAX_BYTES } from "../../../mods/analog/web/pigeon-image.ts";
import { buildAvatar } from "./n3avatar.ts";
import { prepareN3Four } from "./n3four.ts";
import { prepareAvatar } from "./receiver-source.ts";
import { n3HDZeroSources, prepareHDZero } from "./hdzero.ts";
import { gen, genMod, MOD_CONTRACT } from "./gen.ts";
import { checkModProtos, protoStatus } from "./genproto.ts";
import { allSettledOrThrow, exec, ObjCache, toolchainId } from "./objcache.ts";

const API = 28;
const ALLOWED_NEEDED = new Set(["libc.so", "libdl.so", "libm.so", "liblog.so"]);
// code and assets on /vendor per version; tgd keeps the previous one too. fw 01.00.1600 has about
// 84 MB free there, the bundled OSD font atlases are about 0.7 MB of this
const BUDGET_BYTES = 3 * 1024 * 1024;

export interface BuildResult {
  version: string;
  zip: string;
  bytes: number;
  files: FileEntry[];
  mods: string[];
  warnings: string[];
}

/** boot.rc repeats the contract's USB mode values (an rc file cannot include); fail the build on drift. */
export function checkBootRc(rc: string): void {
  const u = device.usb;
  const want = [
    ...Object.values(u.functions).flatMap((f) => [`functions/ffs.${f} `, `mount functionfs ${f} /dev/usb-ffs/${f} `]),
    `on property:sys.usb.config=${u.config_mode}`, `bcdDevice ${u.mode_bcd}`, `${device.paths.current}/${device.files.usbd}`,
  ];
  const missing = want.filter((w) => !rc.includes(w));
  if (missing.length) throw new Error(`device/runtime/boot/boot.rc does not match contract usb.*: missing ${missing.map((m) => JSON.stringify(m.trim())).join(", ")}`);
}

/** What to do without an NDK, for tg dev build and tg doctor. */
export function ndkMissing(): string {
  const where = process.platform === "win32" ? String.raw`%LOCALAPPDATA%\Android\Sdk\ndk\<version>` : process.platform === "darwin" ? "~/Library/Android/sdk/ndk/<version>" : "~/Android/Sdk/ndk/<version>";
  return "the Android NDK (r25 or newer) is not installed; it is only needed to compile the code that runs on the goggles. " +
    "Install it with Android Studio (SDK Manager → NDK) or sdkmanager 'ndk;27.1.12297006', or download it from " +
    "https://developer.android.com/ndk/downloads and unpack it to " + where + " (or set ANDROID_NDK_HOME). " +
    "Without it: tg web and tg dev push --pr=<n> use the bundle CI built (needs gh).";
}

export function findNdk(): string | null {
  const cands = [process.env.ANDROID_NDK_HOME, process.env.ANDROID_NDK_LATEST_HOME, process.env.ANDROID_NDK_ROOT];
  for (const c of cands) if (c && existsSync(c)) return c;
  const bases = [join(homedir(), "Android/Sdk/ndk"), join(homedir(), "Library/Android/sdk/ndk")];
  if (process.env.LOCALAPPDATA) bases.push(join(process.env.LOCALAPPDATA, "Android/Sdk/ndk"));   // Windows
  for (const base of bases) {
    if (!existsSync(base)) continue;
    const vs = readdirSync(base).filter((v) => /^\d+\./.test(v)).sort((a, b) =>
      a.localeCompare(b, undefined, { numeric: true }));
    for (let i = vs.length - 1; i >= 0; i--) if (Number.parseInt(vs[i], 10) >= 25) return join(base, vs[i]);
  }
  return null;
}

/** The NDK's clang with an explicit target (what its aarch64-linux-android<API>-clang wrapper does;
 * the wrapper is a .cmd on Windows, which Node won't run without a shell). */
function toolchain(ndk: string) {
  const host = { darwin: "darwin-x86_64", win32: "windows-x86_64" }[process.platform as string] ?? "linux-x86_64";
  const bin = join(ndk, "toolchains/llvm/prebuilt", host, "bin");
  const exe = process.platform === "win32" ? ".exe" : "";
  return { cc: join(bin, `clang${exe}`), target: `--target=aarch64-linux-android${API}`,
    strip: join(bin, `llvm-strip${exe}`), readelf: join(bin, `llvm-readelf${exe}`),
    lld: join(bin, `ld.lld${exe}`), objcopy: join(bin, `llvm-objcopy${exe}`) };
}

/** Run a build tool synchronously; its output goes into the error only when it fails. */
export function run(cmd: string, args: string[]): void {
  try {
    execFileSync(cmd, args, { stdio: ["ignore", "pipe", "pipe"] });
  } catch (e) {
    const err = e as { stderr?: Buffer; stdout?: Buffer };
    throw new Error(`${basename(cmd)} failed:\n${err.stderr?.toString() ?? ""}${err.stdout?.toString() ?? ""}`);
  }
}

function checkElf(readelf: string, dst: string, name: string) {
  const dyn = execFileSync(readelf, ["-d", dst]).toString();
  for (const m of dyn.matchAll(/\(NEEDED\)\s+Shared library: \[([^\]]+)\]/g))
    if (!ALLOWED_NEEDED.has(m[1])) throw new Error(`${name} needs ${m[1]}, which is not allowed`);
  if (/TEXTREL/.test(dyn)) throw new Error(`${name} has text relocations`);
}

// Reuse G3's drawing code without its device services or input drivers.
export function g2ConsoleFlags(root: string) {
  const ui = join(root, "device/lib/ui");
  return [
    "-DG2_CONSOLE", "-I" + ui, "-I" + join(root, "device/sdk"),
    `-DG2_FONT_DIR=${JSON.stringify(join(ui, "font").replaceAll("\\", "/"))}`,
    "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
    join(ui, "draw.c"), ...["console", "channels", "hud", "fonts"].map(name => join(root, `mods/analog/g2/${name}.c`)),
  ];
}

// A separate bench executable. No G2 file belongs in a G3 or N3 install.
export function buildG2Analog(root: string, viewer: boolean, android = false) {
  if (viewer && android) throw new Error("The SDL2 viewer needs a Linux build.");
  const ndk = android ? findNdk() : null;
  if (android && !ndk) throw new Error(ndkMissing());
  const tc = ndk && toolchain(ndk);
  const dir = join(root, "mods/analog");
  const dst = join(root, "out/g2", android ? "pigeon_sdr_daemon" : viewer ? "twglass-g2-view" : "twglass-g2-check");
  const notices = [join(dir, "view/LICENSE.OpenDJI")];
  if (android) notices.push(join(root, "host/web/static/OpenN3Display-MIT.txt"), join(root, "device/lib/ui/font/OFL.txt"));
  mkdirSync(dirname(dst), { recursive: true });
  const flags = viewer ? execFileSync("pkg-config", ["--cflags", "--libs", "sdl2"], { encoding: "utf8" })
    .trim().split(/\s+/) : tc ? [tc.target, "-fPIE", "-pie", "-fstack-protector-strong",
      "-Wl,-z,relro,-z,now", "-D_FORTIFY_SOURCE=2", "-Wl,--build-id=none"] : ["-static"];
  run(tc ? tc.cc : process.env.CC || "cc", ["-O3", "-std=gnu11", "-Wall", "-Wextra", "-DCVBS_OUT_YUV",
    ...g2AnalogFlags(),
    `-DG2_NOTICE=${JSON.stringify(notices.map(path => readFileSync(path, "utf8")).join("\n"))}`,
    join(dir, "g2/receiver.c"), join(dir, "g2/pigeon.c"), join(dir, "g2/canvas.c"), join(dir, "view/fm_cvbs_demod.c"),
    ...(android ? [...g2ConsoleFlags(root), ...g2ScreenFlags(), join(dir, "g2/screen.c"), join(dir, "n3/panel.c"), "-ldl"] : []),
    ...(viewer ? ["-DG2_SDL", join(dir, "g2/display.c")] : []), ...flags, "-lm", "-o", dst]);
  if (tc) {
    run(tc.strip, ["--strip-all", dst]);
    checkElf(tc.readelf, dst, basename(dst));
  }
  return dst;
}

/** Build the complete G2 analog bundle: receiver, Pigeon helpers, RTA7 hook
 * and the OpenDJI MIT display mods. Served only on the G2 page. */
export function buildG2Bundle(root: string, dstDir: string): G2BundleManifest {
  const ndk = findNdk();
  if (!ndk) throw new Error(ndkMissing());
  const tc = toolchain(ndk);
  const arm = findArmGcc();
  if (!arm) throw new Error(armGccMissing());
  const armDir = /[\\/]/.test(arm) ? dirname(arm) : "";
  const armTool = (name: string) => armDir ? join(armDir, `arm-none-eabi-${name}`) : `arm-none-eabi-${name}`;
  const odj = join(root, "mods/analog/g2/opendji");
  const tmp = join(root, "out/build/g2-bundle");
  rmSync(dstDir, { recursive: true, force: true });
  rmSync(tmp, { recursive: true, force: true });
  mkdirSync(dstDir, { recursive: true });
  mkdirSync(tmp, { recursive: true });
  const entries: G2BundleEntry[] = [];
  try {
    const put = (path: string, role: G2BundleRole, mode: number, data: Uint8Array) => {
      const dst = join(dstDir, path);
      mkdirSync(dirname(dst), { recursive: true });
      writeFileSync(dst, data);
      entries.push({ path, role, mode, size: data.length, sha256: sha256Of(data) });
    };
    const receiver = readFileSync(buildG2Analog(root, false, true));
    put(G2_BUNDLE_PATHS.receiver, "receiver", 0o755, receiver);

    const free = (name: string, src: string) => {
      const out = join(tmp, name);
      run(tc.cc, ["--target=aarch64-linux-gnu", "-mcpu=cortex-a53", "-O2", "-Wall", "-Wextra",
        "-fno-stack-protector", "-ffreestanding", "-fno-builtin", "-nostdlib", "-nostdinc", "-static",
        "-fuse-ld=lld", "-Wl,--build-id=none", "-Wl,-z,noseparate-code", "-Wl,-z,max-page-size=4096",
        "-Wno-unused-function", "-o", out, src]);
      run(tc.strip, ["--strip-all", out]);
      checkElf(tc.readelf, out, name);
      if (/\(NEEDED\)/.test(execFileSync(tc.readelf, ["-d", out]).toString()))
        throw new Error(`${name} must stay freestanding without libc`);
      return readFileSync(out);
    };
    put(G2_BUNDLE_PATHS.pigeonAdb, "device", 0o755, free("pigeon_adb", join(odj, "sdr/pigeon_adb.c")));
    put(G2_BUNDLE_PATHS.dieProbe, "device", 0o755, free("die_probe", join(odj, "sdr/die-usb/die_probe.c")));

    const hookElf = join(tmp, "pigeon_rta7_hook.elf");
    const hookBin = join(tmp, "pigeon_rta7_hook.bin");
    run(arm, ["-mcpu=cortex-a7", "-marm", "-O2", "-ffreestanding", "-nostdlib",
      "-T", join(odj, "sdr/pigeon_rta7_hook.ld"), join(odj, "sdr/pigeon_rta7_hook.c"), "-o", hookElf]);
    run(armTool("objcopy"), ["-O", "binary", hookElf, hookBin]);
    const hook = readFileSync(hookBin);
    if (!hook.length || hook.length > RTOS_HOOK_MAX_BYTES)
      throw new Error(`G2 RTA7 hook is ${hook.length} bytes (limit ${RTOS_HOOK_MAX_BYTES})`);
    put(G2_BUNDLE_PATHS.hook, "browser", 0o644, hook);

    const iqTx = join(tmp, "pigeon_iq_tx");
    run(arm, ["-mcpu=cortex-a7", "-marm", "-O3", "-ffreestanding", "-nostdlib", "-fno-builtin", "-static",
      "-Wl,--build-id=none", "-Wl,-e,_start", "-Wall", "-Wextra", join(odj, "sdr/pigeon_iq_tx.c"), "-o", iqTx]);
    put(G2_BUNDLE_PATHS.pigeonIqTx, "device", 0o755, readFileSync(iqTx));

    for (const [path, src] of [
      [G2_BUNDLE_PATHS.loader, "mods/loader/loader.c"],
      [G2_BUNDLE_PATHS.hookLib, "mods/mods/display-hook/display_hook.c"],
      [G2_BUNDLE_PATHS.view, "mods/mods/sdr-view/sdr_view.c"],
      [G2_BUNDLE_PATHS.video0, "mods/mods/g2-video0/g2_video0.c"],
    ] as const) {
      const out = join(tmp, basename(path));
      run(tc.cc, [tc.target, "-O2", "-Wall", "-Wextra", "-fPIC", "-fvisibility=hidden",
        "-I", join(odj, "mods"), "-shared", "-Wl,--build-id=none", "-Wl,-z,max-page-size=4096",
        "-o", out, join(odj, src)]);
      run(tc.strip, ["--strip-unneeded", out]);
      checkElf(tc.readelf, out, basename(path));
      put(path, "device", 0o755, readFileSync(out));
    }

    const manifest: G2BundleManifest = {
      format: 1, target: "zv900", incremental: targets.zv900.analog.pigeonNative.incremental,
      version: buildVersion(root), entries,
    };
    writeFileSync(join(dstDir, "manifest.json"), JSON.stringify(manifest, null, 2) + "\n");
    return manifest;
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
}

// The HDZero bench decoder is never part of an installable bundle.
export async function buildN3HDZero(root: string, receiver = false) {
  const ndk = findNdk();
  if (!ndk) throw new Error(ndkMissing());
  const tc = toolchain(ndk);
  const dst = join(root, "out/n3/hdzero-decode");
  mkdirSync(dirname(dst), { recursive: true });
  const tmp = mkdtempSync(join(dirname(dst), "build-"));
  try {
    const args = await n3HDZeroSources(join(root, "mods/hdzero"), tmp);
    run(tc.cc, [tc.target, "-mcpu=cortex-a55", "-std=gnu11", "-O3", "-ffp-contract=fast", "-Wall", "-Wextra",
      "-fPIE", "-pie", "-fstack-protector-strong", "-D_FORTIFY_SOURCE=2", "-Wl,-z,relro,-z,now",
      "-Wl,--build-id=none", ...args, "-lm", "-o", dst]);
    run(tc.strip, ["--strip-all", dst]);
    checkElf(tc.readelf, dst, basename(dst));
    if (receiver) buildN3Analog(root, ndk, join(dirname(dst), "hdzero-receiver"), args);
    return dst;
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
}

// Built for the web separately. Never include the N3 executable in a G3 installation.
export function buildN3Decoder(root: string, ndk: string, dst: string) {
  const tc = toolchain(ndk);
  const { rate, apRate, captureMs, source, sharedVideo, maxBuffer, timeoutMs, panel } = targets.zv300.analog.decoder;
  const dir = join(root, "mods/analog");
  const notices = ["mods/analog/view/LICENSE.OpenDJI", "host/web/static/OpenN3Display-MIT.txt"]
    .map(path => readFileSync(join(root, path), "utf8")).join("\n");
  run(tc.cc, [tc.target, "-O3", "-std=gnu11", "-Wall", "-Wextra", "-fPIE", "-pie",
    "-fstack-protector-strong", "-D_FORTIFY_SOURCE=2", "-Wl,-z,relro,-z,now", "-Wl,--build-id=none",
    `-DN3_RATE=${rate}`, `-DN3_AP_RATE=${apRate}`, `-DN3_CAPTURE_MS=${captureMs}`,
    `-DN3_SOURCE=${JSON.stringify(source)}`, `-DN3_MAX_BUFFER=${maxBuffer}`, `-DN3_TIMEOUT_MS=${timeoutMs}`,
    `-DN3_SHARED_VIDEO=${JSON.stringify(sharedVideo)}`, `-DN3_RECEIVER_VIDEO=${JSON.stringify(targets.zv300.analog.frames)}`,
    `-DN3_ANALOG_VIDEO=${JSON.stringify(targets.zv300.analog.n3Analog.frames)}`,
    `-DN3_NOTICES=${JSON.stringify(notices)}`, `-DN3_BUILD=${JSON.stringify(targets.zv300.incremental)}`,
    `-DN3_ION=${JSON.stringify(panel.ion)}`, `-DN3_DISPLAY=${JSON.stringify(panel.display)}`,
    `-DN3_WIDTH=${panel.width}`, `-DN3_HEIGHT=${panel.height}`, `-DN3_PLANE=${panel.plane}`, `-DN3_BENCH_MS=${panel.benchMs}`,
    join(dir, "n3/decoder.c"), join(dir, "n3/panel.c"), join(dir, "view/fm_cvbs_demod.c"),
    join(dir, "view/mrc4.c"), join(dir, "view/iqlp.c"), "-lm", "-ldl", "-o", dst]);
  run(tc.strip, ["--strip-all", dst]);
  checkElf(tc.readelf, dst, basename(dst));
}

/** The N3 paths rewritten into the analog-n3 binaries at build time (same-length strings, same
 * rule as analog-n3's n3boot/build/patch_tmp_paths.py: whole NUL-terminated strings only). */
export const N3_ANALOG_PATH_MAP: [string, string][] = [
  ["/tmp/odji-sdr-canvas.bin.tmp", "/data/local/tmp/o/canvas.tmp"],
  ["/tmp/odji-sdr-canvas.bin", "/data/local/tmp/o/canvas"],
  ["/tmp/odji-sdr-shm.bin", "/data/local/tmp/o/shm"],
  ["/tmp/odji-rf-popup.txt", "/data/local/tmp/o/rfpu"],
];

export function patchN3AnalogBinary(data: Uint8Array): Uint8Array {
  const buf = Buffer.from(data);
  for (const [from, to] of N3_ANALOG_PATH_MAP) {
    if (from.length !== to.length) throw new Error(`N3 analog path rewrite changes length: ${from} -> ${to}`);
    const needle = Buffer.from(`${from}\0`, "latin1");
    const repl = Buffer.from(to, "latin1");
    for (let i = 0; (i = buf.indexOf(needle, i)) !== -1; i += needle.length) {
      const prev = i ? buf[i - 1] : 0;
      if (prev < 0x21 || prev > 0x7e) buf.set(repl, i);
    }
  }
  return new Uint8Array(buf.buffer, buf.byteOffset, buf.byteLength);
}

export function armGccMissing(): string {
  return "arm-none-eabi-gcc is needed to build the N3 Analog Sparrow2 hooks; install Arm GNU Toolchain " +
    "(gcc-arm-none-eabi / brew install arm-none-eabi-gcc) or set ARM_NONE_EABI_GCC";
}

function findArmGcc(): string | null {
  const candidates = [process.env.ARM_NONE_EABI_GCC, "arm-none-eabi-gcc"].filter((x): x is string => !!x);
  for (const gcc of candidates) {
    try {
      execFileSync(gcc, ["--version"], { stdio: "ignore" });
      return gcc;
    } catch { /* try next */ }
  }
  return null;
}

export interface N3AnalogEntry {
  id: string;
  path: string;
  remote: string;
  role: "vendor" | "boot" | "state" | "theme";
  mode: number;
  size: number;
  sha256: string;
}

// The N3 console uses the same pre-rendered type as G3, without a font service on the goggles.
export function n3MenuFlags(root: string) {
  const { confirmMs, quickIdleMs } = targets.zv300.analog.menu;
  const cast = targets.zv300.screencast;
  return ["-I", join(root, "device/sdk"), "-I", join(root, "device/lib/ui"), "-I", join(root, "mods/analog"),
    "-I", join(root, "mods/analog/n3/analog-n3/mods/mods/sdr-view"),
    `-DAM_FONTS=${JSON.stringify(join(root, "device/lib/ui/font"))}`,
    `-DAM_CONFIRM_MS=${confirmMs}`, `-DAM_QUICK_IDLE_MS=${quickIdleMs}`,
    `-DAM_SCREENCAST_DIR=${JSON.stringify(cast.stateDir)}`,
    `-DAM_SCREENCAST_VENDOR=${JSON.stringify(cast.vendor)}`,
    `-DAM_SCREENCAST_SCREENSRC=${JSON.stringify(cast.screensrc)}`,
    `-DAM_SCREENCAST_PORT=${cast.port}`,
    `-DAM_SCREENCAST_CONFIG=${JSON.stringify(cast.config)}`,
    `-DAM_SCREENCAST_OUT=${JSON.stringify(cast.out)}`];
}

export interface N3AnalogManifest {
  format: 1;
  version: string;
  target: "zv300";
  firmware: string;
  entries: N3AnalogEntry[];
}

/** Screen Cast's bridge as an N3 vendor executable: the same sources as the G3 mod, without the
 *  mod runtime or control link. Launched in dji_services through the N3 log-export handler. */
export function buildN3Screencast(root: string, ndk: string, dst?: string): string {
  const tc = toolchain(ndk);
  const bin = dst ?? join(root, "out/n3-screencast/screencast_bridge");
  mkdirSync(dirname(bin), { recursive: true });
  const bridge = join(root, "mods/screencast/bridge");
  const srcs = ["screencast_bridge.c", "liveview.c", "drone.c", "mdc.c", "net.c", "net_ask.c"].map((f) => join(bridge, f));
  run(tc.cc, [tc.target, "-O2", "-g0", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
    "-ffunction-sections", "-fdata-sections", "-fstack-protector-strong", "-D_FORTIFY_SOURCE=2",
    "-fPIE", "-pie", "-Wl,--gc-sections", "-Wl,-z,max-page-size=4096", "-Wl,--build-id=none", "-Wl,-z,relro,-z,now",
    "-I", join(root, "device/sdk"), "-I", join(root, "device/lib/usbvideo"), "-I", bridge,
    ...srcs, join(root, "device/lib/usbvideo/usbvideo.c"), "-ldl", "-lm", "-o", bin]);
  run(tc.strip, ["--strip-all", bin]);
  checkElf(tc.readelf, bin, basename(bin));
  return bin;
}

/** Turn on the N3 media server's display capture (stream_source_type=1) through libmediabinder.
 *  Without it zv900_app_liveview_chn has no frames even when a plane is visible on the goggles. */
export function buildN3ScreenSource(root: string, ndk: string, dst?: string): string {
  const tc = toolchain(ndk);
  const bin = dst ?? join(root, "out/n3-screencast/tw-screensrc");
  mkdirSync(dirname(bin), { recursive: true });
  run(tc.cc, [tc.target, "-O2", "-g0", "-std=gnu11", "-Wall", "-Wextra",
    "-fPIE", "-pie", "-fstack-protector-strong", "-D_FORTIFY_SOURCE=2",
    "-Wl,-z,max-page-size=4096", "-Wl,--build-id=none", "-Wl,-z,relro,-z,now",
    join(root, "mods/screencast/n3/screen_source.c"), "-ldl", "-o", bin]);
  run(tc.strip, ["--strip-all", bin]);
  checkElf(tc.readelf, bin, basename(bin));
  return bin;
}

const sha256Of = (data: Uint8Array) => createHash("sha256").update(data).digest("hex");

/** Build the N3 Analog (analog-n3) runtime for the N3 web installer. Nothing here enters a G3
 * or G2 bundle: it is served under the site's bundle/n3-analog/ to the N3 page only. */
export function buildN3Analog(root: string, ndk: string, dstDir: string, decoder?: string[]): N3AnalogManifest {
  const src = join(root, "mods/analog/n3/analog-n3");
  const tmp = join(root, "out/build/n3-analog");
  const arm = findArmGcc();
  if (!arm) throw new Error(armGccMissing());
  const armDir = /[\\/]/.test(arm) ? dirname(arm) : "";
  const objcopy = armDir ? join(armDir, "arm-none-eabi-objcopy") : "arm-none-eabi-objcopy";
  const tc = toolchain(ndk);
  const cfg = targets.zv300.analog.n3Analog;
  const replay = targets.zv300.hdzeroReplay;
  // The HDZero IQ source remains exclusive to the bench receiver.
  const iqp = decoder ? [
    "-DN3_HDZERO_IQP", "-I", join(root, "mods/hdzero/n3"),
    `-DN3_IQP_FIFO=${JSON.stringify(replay.fifo)}`, `-DN3_CHANNEL_MHZ=${replay.channelMHz}`,
    `-DN3_SETUP_MS=${replay.setupMs}`, `-DN3_BENCH_MS=${targets.zv300.analog.decoder.panel.benchMs}`,
    `-DN3_STALLED_MS=${replay.stalledMs}`,
  ] : [];
  rmSync(tmp, { recursive: true, force: true });
  rmSync(dstDir, { recursive: true, force: true });
  mkdirSync(tmp, { recursive: true });
  mkdirSync(dstDir, { recursive: true });

  const version = readFileSync(join(src, "mods/analg3n_version.h"), "utf8").match(/#define\s+ANALG3N_VERSION\s+"([^"]+)"/)?.[1];
  if (!version) throw new Error("N3 analog: ANALG3N_VERSION missing");
  const outputs = new Map<string, { data: Uint8Array; mode: number; role: "vendor" | "boot" | "state" | "theme"; remote: string; pathName?: string }>();

  const armHook = (name: string, cflags: string[], source: string, ld: string, max: number) => {
    const elf = join(tmp, `${name}.elf`);
    const bin = join(tmp, `${name}.bin`);
    run(arm, ["-mcpu=cortex-m7", "-mthumb", "-Os", "-ffunction-sections", "-fdata-sections", ...cflags,
      "-ffreestanding", "-fno-builtin", "-nostdlib", "-Wl,--gc-sections",
      "-Wall", "-Wextra", "-T", join(src, "sdr", ld), join(src, "sdr", source), "-o", elf]);
    run(objcopy, ["-O", "binary", elf, bin]);
    const data = readFileSync(bin);
    if (!data.length || data.length > max) throw new Error(`N3 analog: ${name} is ${data.length} bytes (limit ${max})`);
    outputs.set(name, { data, mode: 0o644, role: "state", remote: `${cfg.stateDir}/${name}` });
  };
  armHook("s2_ap_hook_cp.bin", ["-DENABLE_CP_OFFLOAD", "-DODJI_N3_RX_ONLY", ...iqp], "s2_ap_hook.c", "s2_ap_hook.ld", 24576);
  armHook("s2_cp_hook_n3.bin", ["-fno-stack-protector"], "s2_cp_hook_n3.c", "s2_cp_hook.ld", 6912);

  const four = prepareN3Four(tmp);
  for (const name of [cfg.four.radio, cfg.four.cp]) {
    const img = four.images[name];
    const obj = join(tmp, name + ".o"), elf = join(tmp, name + ".elf"), bin = join(tmp, name);
    run(tc.cc, ["--target=armv7em-none-eabi", "-mcpu=cortex-m7", "-mthumb", "-mfloat-abi=soft", "-O2",
      "-ffreestanding", "-fno-builtin", "-std=gnu11", "-Wall", "-Wextra", "-Werror", ...img.cflags ?? [],
      "-c", "-o", obj, join(four.dir, img.src)]);
    run(tc.lld, ["-T", join(four.dir, img.ld), "-o", elf, obj]);
    run(tc.objcopy, ["-O", "binary", elf, bin]);
    const data = readFileSync(bin);
    if (!data.length || data.length > img.max) throw new Error(`N3 analog: ${name} is ${data.length} bytes (limit ${img.max})`);
    outputs.set(name, { data, mode: 0o644, role: "state", remote: `${cfg.stateDir}/${name}` });
  }

  const bso = join(tmp, "b.so");
  run(tc.cc, [tc.target, "-mcpu=cortex-a53", "-Os", "-Wall", "-Wextra", "-fPIC", "-ffreestanding", "-nostdlib",
    "-fno-builtin", "-fno-stack-protector", "-shared", "-Wl,-soname,libodji_boot.so", "-Wl,--build-id=none",
    "-Wl,-z,max-page-size=4096", join(src, "n3boot/n3_boot.c"), "-o", bso]);
  const bsoData = patchN3AnalogBinary(readFileSync(bso));
  checkElf(tc.readelf, bso, "b.so");
  outputs.set("b.so", { data: bsoData, mode: 0o755, role: "boot", remote: `${cfg.vendorDir}/b.so` });

  const freestanding = (name: string, args: string[], max = 0) => {
    const out = join(tmp, name);
    run(tc.cc, [tc.target, ...args, "-o", out]);
    const data = patchN3AnalogBinary(readFileSync(out));
    checkElf(tc.readelf, out, name);
    if (max && data.length > max) throw new Error(`N3 analog: ${name} is ${data.length} bytes (limit ${max})`);
    return data;
  };
  const avatar = buildAvatar(root, tmp, tc, run, N3_ANALOG_PATH_MAP.filter(([name]) => name.endsWith(".bin")).map(([, path]) => path));
  const avatarName = basename(avatar);
  checkElf(tc.readelf, avatar, avatarName);
  outputs.set(avatarName, { data: readFileSync(avatar), mode: 0o755, role: "vendor", remote: `${cfg.vendorDir}/${avatarName}` });

  const daemon = freestanding("s2_sdr_daemon", [
    "-DN3_AVATAR", "-I", join(root, "mods/avatar/gen"), `-DN3_AVATAR_EXE=${JSON.stringify(cfg.vendorDir + "/" + avatarName)}`,
    ...iqp, `-DN3_SPECTRUM_MS=${targets.zv300.analog.menu.spectrumMs}`,
    // All four cores. Without its dot product the HDZero decoder falls behind the radio.
    "-mcpu=cortex-a55", "-mno-outline-atomics", "-O3", "-Wall", "-Wextra",
    // Both variants link the receiver's pthread reader statically.
    "-DN3_FOUR", `-DN3_FOUR_IMAGE=${JSON.stringify(cfg.stateDir + "/" + cfg.four.radio)}`,
    `-DN3_FOUR_MIN_MHZ=${cfg.four.minMHz}`, `-DN3_FOUR_MAX_MHZ=${cfg.four.maxMHz}`,
    `-DN3_RF_LOCK=${JSON.stringify(cfg.radioLock)}`, `-DN3_HOT_C=${device.temperature.chip_hot}`,
    `-DN3_FOUR_STALL_MS=${cfg.four.stallMs}`, "-I", join(root, "device/sdk"), "-I", four.dir,
    join(four.dir, "view/radio.c"), join(four.dir, "view/load.c"), join(src, "sdr/n3_four.c"),
    "-fstack-protector-strong", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-s", "-static", "-Wl,--build-id=none",
    "-Wl,-z,noseparate-code", "-Wl,-z,max-page-size=4096",
    join(src, "sdr/s2_sdr_daemon.c"), join(src, "sdr/cvbs/cvbs.c"), join(src, "sdr/cvbs/cvbs_sync.c"),
    join(src, "sdr/cvbs/cvbs_line.c"), join(src, "sdr/cvbs/cvbs_field.c"),
    ...(decoder ? [
      "-ffp-contract=fast", "-DN3_RECEIVER_EXE=" + JSON.stringify(cfg.vendorDir + "/s2_sdr_daemon"), ...decoder,
    ] : []), "-lm",
  ]);
  const usb3 = freestanding("s2_usb3_ctl", [
    "-mcpu=cortex-a53", "-O2", "-Wall", "-Wextra", "-fno-stack-protector", "-nostdlib", "-nostdinc", "-fno-builtin",
    "-static", "-Wl,--build-id=none", "-Wl,-z,noseparate-code", "-Wl,-z,max-page-size=4096", join(src, "sdr/s2_usb3_ctl.c"),
  ]);
  const probe = freestanding("die_probe", [
    "-mcpu=cortex-a53", "-O2", "-Wall", "-fno-stack-protector", "-nostdlib", "-nostdinc", "-fno-builtin", "-static",
    "-Wl,--build-id=none", "-Wl,-z,noseparate-code", "-Wl,-z,max-page-size=4096", join(src, "sdr/die-usb/die_probe.c"),
  ]);
  for (const [name, data, mode] of [
    ["s2_sdr_daemon", daemon, 0o755], ["s2_usb3_ctl", usb3, 0o755], ["die_probe", probe, 0o755],
  ] as const) outputs.set(name, { data, mode, role: "vendor", remote: `${cfg.vendorDir}/${name}` });

  const mods = [
    ["libodji_loader.so", ["mods/loader/loader.c"], []],
    ["mod_analog_menu.so", ["mods/mods/analog-menu/analog_menu.c"], n3MenuFlags(root)],
    // The G3 viewer's scaler, 7 ms of a field's 16.7 on an N3 core with these flags.
    ["mod_sdr_view.so", ["mods/mods/sdr-view/sdr_view.c", "../../view/picture.c"],
      [...n3MenuFlags(root), "-O3", "-mcpu=cortex-a55"]],
    ["mod_display_hook.so", ["mods/mods/display-hook/display_hook.c"], []],
    ["mod_input_guard.so", ["mods/mods/input-guard/input_guard.c", "../../record.c", "../../movtime.c"],
      ["-I", join(root, "device/sdk"), "-I", join(root, "mods/analog"), "-I", join(root, "mods/analog/gen")]],
    ["mod_switch_aircraft.so", ["mods/mods/switch-aircraft/switch_aircraft.c"], ["-I", join(root, "device/sdk"), `-DTG_ROOT=${JSON.stringify(root)}`]],
    ["mod_sounds.so", ["mods/mods/sounds/sounds.c"], []],
    ["mod_background.so", ["mods/mods/background/background.c"], []],
    ["mod_cal_hide.so", ["mods/mods/cal-hide/cal_hide.c"], []],
    ["mod_menu_inject.so", ["mods/mods/menu-inject/menu_inject.c"], ["-DODJI_LOADER"]],
  ] as [string, string[], string[]][];
  for (const [name, sources, extra] of mods) {
    const out = join(tmp, name);
    run(tc.cc, [tc.target, "-O2", "-Wall", "-Wextra", "-fPIC", "-fvisibility=hidden", "-I", join(src, "mods"),
      ...extra, "-shared", "-o", out, ...sources.map((s) => join(src, s))]);
    const data = patchN3AnalogBinary(readFileSync(out));
    checkElf(tc.readelf, out, name);
    outputs.set(name, { data, mode: 0o644, role: "vendor", remote: `${cfg.vendorDir}/${name}` });
  }

  // N3 high-bitrate LCDC writeback feeder: the feed object is freestanding (raw syscalls and
  // OMX method calls, like E420Z's n3lcdcfeed); the small adapter gives it the odji entry.
  const hi60Dir = join(src, "mods/mods/hi60");
  const hi60Out = join(tmp, "mod_hi60.so");
  run(tc.cc, [tc.target, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-fPIC", "-nostdlib", "-ffreestanding",
    "-fno-builtin", "-fno-stack-protector", "-I", join(hi60Dir, "include"),
    "-c", join(hi60Dir, "hi60_feed.c"), "-o", join(tmp, "hi60_feed.o")]);
  run(tc.cc, [tc.target, "-O2", "-Wall", "-Wextra", "-fPIC", "-I", join(src, "mods"),
    "-c", join(hi60Dir, "hi60_mod.c"), "-o", join(tmp, "hi60_mod.o")]);
  run(tc.cc, [tc.target, "-shared", "-fPIC", "-Wl,-z,max-page-size=4096",
    "-o", hi60Out, join(tmp, "hi60_feed.o"), join(tmp, "hi60_mod.o"), "-ldl"]);
  checkElf(tc.readelf, hi60Out, "mod_hi60.so");
  outputs.set("mod_hi60.so", { data: readFileSync(hi60Out), mode: 0o644, role: "vendor",
    remote: `${cfg.vendorDir}/mod_hi60.so` });

  // Music on the N3: the G3 mod's program, songs, films and drawing, with N3 sound and display.
  const music = join(root, "mods/music");
  const musicBin = join(tmp, "tw-music");
  const musicSongs = ["song", "player", "usb", "drive", "parts", "screen", "films", "film_play",
    "film_decoder", "film_picture", "film_notes", "film_file", "subtitles", "film"];
  const musicSrc = [
    join(music, "n3/main_n3.c"), join(music, "n3/tgc.c"), join(music, "n3/bt_n3.c"),
    join(music, "n3/ui_n3.c"), join(music, "n3/phone_stub.c"), join(music, "n3/film_sound_n3.c"),
    ...musicSongs.map((f) => join(music, `src/${f}.c`)), join(root, "device/lib/ui/draw.c"),
  ];
  run(tc.cc, [tc.target, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter", "-fstack-protector-strong",
    "-D_FORTIFY_SOURCE=2", "-DTG_MUSIC_N3", `-DMUSIC_FONTS=${JSON.stringify(join(root, "device/lib/ui/font"))}`,
    "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
    "-Wl,-z,max-page-size=4096", "-Wl,--build-id=none", "-Wl,-z,relro,-z,now",
    "-I", join(music, "n3/include"), "-I", join(music, "src"), "-I", join(music, "gen"),
    "-I", join(root, "device/sdk"), "-I", join(root, "device/runtime/common"), "-I", join(root, "device/lib/ui"),
    "-o", musicBin, ...musicSrc, "-ldl", "-lm"]);
  run(tc.strip, ["--strip-all", musicBin]);
  checkElf(tc.readelf, musicBin, "tw-music");
  outputs.set("tw-music", { data: readFileSync(musicBin), mode: 0o755, role: "vendor", remote: `${cfg.vendorDir}/tw-music` });

  // Screen Cast on the N3: the same bridge as Goggles 3, run from /vendor in dji_services.
  const screencastBin = buildN3Screencast(root, ndk, join(tmp, "tw-screencast"));
  outputs.set("tw-screencast", { data: readFileSync(screencastBin), mode: 0o755, role: "vendor",
    remote: `${cfg.vendorDir}/tw-screencast` });
  const screensrcBin = buildN3ScreenSource(root, ndk, join(tmp, "tw-screensrc"));
  outputs.set("tw-screensrc", { data: readFileSync(screensrcBin), mode: 0o755, role: "vendor",
    remote: `${cfg.vendorDir}/tw-screensrc` });

  // On-demand 60 Mbps LCDC writeback stream (OSD included) for Race Monitor.
  const hi60Srv = join(tmp, "tw-hi60");
  run(tc.cc, [tc.target, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-fPIE", "-pie",
    "-fstack-protector-strong", "-Wl,-z,max-page-size=4096", "-Wl,--build-id=none",
    join(root, "mods/screencast/n3/hi60_server.c"), "-o", hi60Srv]);
  run(tc.strip, ["--strip-all", hi60Srv]);
  checkElf(tc.readelf, hi60Srv, "tw-hi60");
  outputs.set("tw-hi60", { data: readFileSync(hi60Srv), mode: 0o755, role: "vendor",
    remote: `${cfg.vendorDir}/tw-hi60` });

  // The companion mod in dji_glasses: shows the canvas and film frames, keeps the UI layer clear for a film.
  const viewOut = join(tmp, "mod_music_view.so");
  run(tc.cc, [tc.target, "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-variable",
    "-fPIC", "-fvisibility=hidden", "-I", join(src, "mods"), "-I", join(music, "n3/include"), "-I", join(music, "gen"),
    "-I", join(src, "mods/mods/sdr-view"), "-I", join(root, "device/sdk"),
    "-shared", "-o", viewOut, join(music, "n3/music_view.c"), "-ldl"]);
  checkElf(tc.readelf, viewOut, "mod_music_view.so");
  outputs.set("mod_music_view.so", { data: patchN3AnalogBinary(readFileSync(viewOut)), mode: 0o644, role: "vendor",
    remote: `${cfg.vendorDir}/mod_music_view.so` });

  const rfSwitch = readFileSync(join(src, "sdr/s2_rf_switch.sh"));
  const bootSh = readFileSync(join(src, "n3boot/odji_boot.sh"));
  outputs.set("s2_rf_switch.sh", { data: rfSwitch, mode: 0o755, role: "state", remote: `${cfg.stateDir}/s2_rf_switch.sh` });
  outputs.set("odji_boot.sh:state", { data: bootSh, mode: 0o755, role: "state", remote: `${cfg.stateDir}/odji_boot.sh`, pathName: "odji_boot.sh" });
  outputs.set("odji_boot.sh:boot", { data: bootSh, mode: 0o755, role: "boot", remote: `${cfg.vendorDir}/odji_boot.sh`, pathName: "odji_boot.sh" });

  const themesDir = join(src, "mods/mods/analog-menu/themes");
  if (existsSync(themesDir)) for (const theme of readdirSync(themesDir).sort()) {
    const dir = join(themesDir, theme);
    if (!statSync(dir).isDirectory()) continue;
    for (const f of readdirSync(dir).sort()) {
      if (f !== "theme.json" && f !== "bg.ppm") continue;
      const rel = `themes/${theme}/${f}`;
      outputs.set(rel, { data: readFileSync(join(dir, f)), mode: 0o644, role: "theme", remote: `${cfg.stateDir}/${rel}` });
    }
  }

  // G3 background presets (Bromo, Aurora, Stars, Contours) for the N3 home wallpaper and
  // screensaver picker. Reuse the same 1920x1080 JPEGs shipped with the G3 background mod.
  const bgAssets = join(root, "mods/background/assets");
  if (existsSync(bgAssets)) for (const f of readdirSync(bgAssets).sort()) {
    if (!/\.(jpe?g)$/i.test(f)) continue;
    const rel = `bg/${f}`;
    outputs.set(rel, { data: readFileSync(join(bgAssets, f)), mode: 0o644, role: "theme", remote: `${cfg.stateDir}/${rel}` });
  }

  const entries: N3AnalogEntry[] = [];
  for (const [key, item] of [...outputs.entries()].sort(([a], [b]) => a.localeCompare(b))) {
    const localPath = item.pathName ?? key;
    const out = join(dstDir, localPath);
    mkdirSync(dirname(out), { recursive: true });
    writeFileSync(out, item.data);
    const data = Buffer.from(item.data);
    entries.push({
      id: `${item.role}:${item.remote}`, path: localPath, remote: item.remote, role: item.role,
      mode: item.mode, size: data.length, sha256: sha256Of(data),
    });
  }
  const manifest: N3AnalogManifest = {
    format: 1, version, target: "zv300", firmware: targets.zv300.firmware, entries,
  };
  writeFileSync(join(dstDir, "manifest.json"), JSON.stringify(manifest, null, 2) + "\n");
  rmSync(tmp, { recursive: true, force: true });
  return manifest;
}

function expand(base: string, globs: string[]): string[] {
  const out: string[] = [];
  for (const g of globs) {
    const hits = globSync(g, { cwd: base }).map((p) => join(base, p)).sort();
    if (!hits.length) throw new Error(`no files match ${g} in ${relative(process.cwd(), base)}`);
    out.push(...hits);
  }
  return out;
}

function gitRev(root: string): string | undefined {
  try {
    return execFileSync("git", ["-C", root, "rev-parse", "--short", "HEAD"]).toString().trim();
  } catch {
    return undefined;
  }
}

export function discoverMods(root: string): { dir: string; manifest: Manifest }[] {
  const dirs = [
    ...globSync("device/core/*/mod.json", { cwd: root }),
    ...globSync("mods/*/mod.json", { cwd: root }),
  ].sort();
  return dirs.map((p) => {
    const file = join(root, p);
    return { dir: dirname(file), manifest: validateManifest(JSON.parse(readFileSync(file, "utf8")), p) };
  });
}

/** Developer-only mods need --experimental or an explicit --only selection.
 * Required dependencies always come along so the bundle can be installed. */
export function modsForBuild<T extends { manifest: Manifest }>(
  mods: T[],
  opts: { only?: string[]; experimental?: boolean } = {},
): T[] {
  const byId = new Map(mods.map((m) => [m.manifest.id, m.manifest]));
  const carried = new Set( mods.filter(({ manifest }) =>
    (!isDeveloperOnly(manifest) || !!opts.experimental || !!opts.only?.includes(manifest.id)) &&
    (!opts.only || isCore(manifest.id) || opts.only.includes(manifest.id))).map((m) => m.manifest.id));
  const add = (id: string) => {
    const m = byId.get(id);
    for (const r of m ? requiredIds(m) : []) if (!carried.has(r)) { carried.add(r); add(r); }
  };
  for (const id of [...carried]) add(id);
  return mods.filter((m) => carried.has(m.manifest.id));
}

/** The site and device ZIP must agree. Only a push to main publishes a beta.
 * Explicit suffixes (including PR previews) and `none` take precedence. */
export function buildVersion(root: string, context: NodeJS.ProcessEnv = process.env): string {
  const base = (JSON.parse(readFileSync(join(root, "package.json"), "utf8")) as { version: string }).version;
  const env = context.TG_VERSION_SUFFIX?.trim();
  if (env === "none") return base;
  const rev = env ? undefined : gitRev(root);
  const beta = context.GITHUB_EVENT_NAME === "push" && context.GITHUB_REF === "refs/heads/main";
  const suffix = env || (rev && `${beta ? "beta" : "dev"}-${rev}`);
  if (!suffix) return base;
  if (!/^[a-z0-9][a-z0-9.-]{0,39}$/.test(suffix)) throw new Error(`TG_VERSION_SUFFIX ${JSON.stringify(suffix)}: only a-z, 0-9, "." and "-", at most 40`);
  return `${base}-${suffix}`;
}

export async function build(
  root: string,
  opts: { out?: string; only?: string[]; experimental?: boolean; noCache?: boolean; log?: (s: string) => void } = {},
): Promise<BuildResult> {
  const log = opts.log ?? (() => {});
  const mods = modsForBuild(discoverMods(root), opts);
  // Generated contract header and platform protobuf code must be current.
  for (const g of gen(root, false)) if (g.changed) log(`updated ${g.path}`);
  const proto = protoStatus(root);
  if (!proto.current) throw new Error(`${proto.problem}: run ./tg dev proto`);
  for (const mod of mods) checkModProtos(mod.dir, mod.manifest.build?.protos);
  for (const mod of mods) for (const g of genMod(mod.dir, mod.manifest.id, false)) if (g.changed) log(`updated ${g.path}`);
  const ndk = findNdk();
  if (!ndk) throw new Error(ndkMissing());
  const tc = toolchain(ndk);
  const version = buildVersion(root);
  const out = opts.out ?? join(root, "out");
  const stage = join(out, "build/files");
  const objs = join(out, "build/tmp");
  rmSync(join(out, "build"), { recursive: true, force: true });
  mkdirSync(stage, { recursive: true });
  mkdirSync(objs, { recursive: true });

  const avatar = mods.find(m => m.manifest.id === "avatar");
  if (avatar) avatar.dir = prepareAvatar(avatar.dir, objs);
  const hdz = mods.find(m => m.manifest.id === "hdzero");
  if (hdz) hdz.dir = await prepareHDZero(hdz.dir, objs);
  const sdk = join(root, "device/sdk");
  const common = join(root, "device/runtime/common");
  const COMMON = ["-O2", "-g0", "-Wall", "-Wextra", "-Wno-unused-parameter", "-std=gnu11", "-ffunction-sections",
    "-fdata-sections", "-fstack-protector-strong", "-D_FORTIFY_SOURCE=2", `-DTG_BUILD_VERSION="${version}"`, "-I", sdk, "-I", common];
  const LD = ["-Wl,--gc-sections", "-Wl,-z,max-page-size=4096", "-Wl,--build-id=none", "-Wl,-z,relro,-z,now"];
  const warnings: string[] = [];
  const files = new Map<string, { local: string; mode: "0755" | "0644"; label: Label }>();

  // --no-cache (release builds): objects in the build's own temp dir, nothing from earlier builds
  const cache = opts.noCache
    ? new ObjCache(join(objs, "obj"), { cc: tc.cc, reuse: false })
    : new ObjCache(join(out, "cache/obj"), { cc: tc.cc, salt: toolchainId(tc.cc, [join(ndk, "source.properties")]), fixed: ndk });
  const jobs: Promise<string>[] = [];
  const lines: (string | Promise<string>)[] = [];
  const say = (s: string) => lines.push(s);
  const compile = (kind: "exe" | "lib", relOut: string, srcs: string[], unit: Partial<BuildUnit> = {}) => {
    const dst = join(stage, relOut);
    mkdirSync(dirname(dst), { recursive: true });
    const flags = [tc.target, ...COMMON, ...(unit.cflags ?? []), ...(kind === "lib" ? ["-fPIC", "-fvisibility=hidden"] : ["-fPIE"])];
    const extra = kind === "lib" ? ["-shared", "-fPIC", "-fvisibility=hidden", `-Wl,-soname,${basename(relOut)}`] : ["-fPIE", "-pie"];
    files.set(relOut, { local: dst, mode: kind === "exe" ? "0755" : "0644", label: kind === "exe" ? "exec" : "lib" });
    jobs.push((async () => {
      const objects = await allSettledOrThrow(srcs.map((s) => cache.object(s, flags)));
      await cache.run(async () => {
        await exec(tc.cc, [tc.target, ...COMMON, ...(unit.cflags ?? []), ...extra, ...LD, "-Qunused-arguments", "-o", dst, "-x", "none", ...objects, ...(unit.libs ?? []).map((l) => `-l${l}`)]);
        await exec(tc.strip, [kind === "lib" ? "--strip-unneeded" : "--strip-all", dst]);
      });
      checkElf(tc.readelf, dst, relOut);
      return `  ${relOut} (${statSync(dst).size} bytes)`;
    })());
    jobs[jobs.length - 1].catch(() => {});   // reported after allSettled below
    lines.push(jobs[jobs.length - 1]);
  };

  // runtime
  say("runtime");
  compile("exe", device.files.tgd, [...expand(join(root, "device/runtime/tgd"), ["*.c"]), join(common, "tgc.c")], { libs: ["dl"] });
  compile("lib", device.files.loader, [join(root, "device/runtime/loader/loader.c"), join(common, "tgc.c")], { libs: ["dl"] });
  compile("exe", device.files.usbd, [join(root, "device/runtime/usbd/usbd.c"), join(common, "tgc.c")]);
  const rcRel = device.files.boot_rc;
  checkBootRc(readFileSync(join(root, "device/runtime/boot/boot.rc"), "utf8"));
  copyFileSync(join(root, "device/runtime/boot/boot.rc"), join(stage, rcRel));
  files.set(rcRel, { local: join(stage, rcRel), mode: "0644", label: "file" });
  // UI toolkit fonts (device/lib/ui, pre-rendered atlases), next to the runtime, with their licence
  for (const f of readdirSync(join(root, "device/lib/ui/font")).filter((n) => n.endsWith(".tgf") || n === "OFL.txt").sort()) {
    const rel = `${device.files.ui_fonts}/${f}`;
    mkdirSync(dirname(join(stage, rel)), { recursive: true });
    copyFileSync(join(root, "device/lib/ui/font", f), join(stage, rel));
    files.set(rel, { local: join(stage, rel), mode: "0644", label: "file" });
  }
  const runtimeFiles = [...files.keys()];
  const contractInclude = (dir: string) => existsSync(join(dir, MOD_CONTRACT)) ? ["-I", join(dir, "gen")] : [];
  /* SDK libraries a program or library can "use" */
  const withLibs = (unit: BuildUnit, srcs: string[], dir: string): [string[], Partial<BuildUnit>] => {
    const cflags = [...(unit.cflags ?? []), ...(unit.include ?? []).flatMap((d) => ["-I", join(dir, d)])];
    const libs = [...(unit.libs ?? [])];
    const all = [...srcs];
    if (unit.use?.includes("ui")) {
      const ui = join(root, "device/lib/ui");
      all.push(join(ui, "ui.c"), join(ui, "draw.c"), join(common, "tgc.c"));
      cflags.push("-I", ui);
      libs.push("dl", "m");
    }
    if (unit.use?.includes("nanopb")) {         // protobuf runtime (device/lib/nanopb, zlib licence)
      const pb = join(root, "device/lib/nanopb");
      all.push(join(pb, "pb_common.c"), join(pb, "pb_encode.c"), join(pb, "pb_decode.c"));
      cflags.push("-I", pb);
    }
    if (unit.use?.includes("usbvideo")) {       // the USB video interface (PC Display, Screen Cast)
      const uv = join(root, "device/lib/usbvideo");
      all.push(join(uv, "usbvideo.c"));
      cflags.push("-I", uv);
    }
    cflags.push(...contractInclude(dir));     // last: a header in gen/ cannot shadow a library's
    return [all, { ...unit, cflags, libs }];
  };

  // core modules and mods
  const modFiles = new Map<string, string[]>();
  for (const { dir, manifest: m } of mods) {
    say(m.id);
    const before = new Set(files.keys());
    const rootRel = modRoot(m.id);
    if (m.build?.preload) {
      const preload = m.build.preload;
      compile("lib", preloadPath(m.id), ...withLibs({ ...preload, libs: ["dl", ...(preload.libs ?? [])] },
        expand(dir, preload.src), dir));
    }
    for (const [name, unit] of Object.entries(m.build?.bins ?? {}))
      compile("exe", `${rootRel}/bin/${name}`, ...withLibs(unit, expand(dir, unit.src), dir));
    for (const [name, img] of Object.entries(m.build?.images ?? {})) {
      const rel = `${rootRel}/assets/${name}`, obj = join(objs, `${name}.o`), elf = join(objs, `${name}.elf`);
      mkdirSync(dirname(join(stage, rel)), { recursive: true });
      // Only the standalone HDZero AP enables FPv5 in its own startup code.
      // Calling the soft-float shims for each operation misses the 32-symbol deadline.
      const flags = m.id === "hdzero" && name === "ap_hdz.bin"
        ? ["-mfloat-abi=hard", "-mfpu=fpv5-sp-d16", "-O3", "-ffp-contract=fast"]
        : ["-mfloat-abi=soft", "-O2"];
      run(tc.cc, ["--target=armv7em-none-eabi", "-mcpu=cortex-m7", "-mthumb", ...flags, "-ffreestanding", "-fno-builtin",
        "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-c", "-o", obj, join(dir, img.src)]);
      run(tc.lld, ["-T", join(dir, img.ld), "-o", elf, obj]);       // undefined symbols are errors
      run(tc.objcopy, ["-O", "binary", elf, join(stage, rel)]);
      const size = statSync(join(stage, rel)).size;
      if (size > img.max) throw new Error(`${rel}: ${size} bytes, ${img.max} at most`);
      files.set(rel, { local: join(stage, rel), mode: "0644", label: "file" });
      say(`  ${rel} (${size} bytes)`);
    }
    for (const a of m.assets ? expand(dir, m.assets) : []) {
      const rel = `${rootRel}/assets/${basename(a)}`;
      mkdirSync(dirname(join(stage, rel)), { recursive: true });
      copyFileSync(a, join(stage, rel));
      files.set(rel, { local: join(stage, rel), mode: "0644", label: "file" });
    }
    modFiles.set(m.id, [...files.keys()].filter((k) => !before.has(k)));
    if (isCore(m.id) && dirName(m.id) !== basename(dir)) warnings.push(`${m.id} lives in ${basename(dir)}`);
  }

  // every compile finishes before the first failure is reported, so the error is the same each run
  const settled = await Promise.allSettled(jobs);
  const failed = settled.find((r) => r.status === "rejected");
  if (failed) throw failed.reason;
  for (const l of lines) log(await l);
  if (!opts.noCache) cache.prune();
  log(`compiled ${cache.stats.misses} object(s), ${cache.stats.hits} from cache`);

  // entries + bundle
  const data = new Map<string, Uint8Array>();
  const entry = async (p: string): Promise<FileEntry> => {
    const f = files.get(p)!;
    const bytes = new Uint8Array(readFileSync(f.local));
    data.set(p, bytes);
    return { path: p, sha256: await sha256Hex(bytes), size: bytes.length, mode: f.mode, label: f.label };
  };
  const meta: BundleMeta = {
    schema: BUNDLE_SCHEMA,
    name: "tinkerglass",
    version,
    sdk: device.sdk,
    git: gitRev(root),
    built: new Date().toISOString(),
    runtime: { files: await Promise.all(runtimeFiles.map(entry)) },
    mods: [],
  };
  for (const { manifest } of mods) {
    const bm: BundleMod = { manifest, files: await Promise.all((modFiles.get(manifest.id) ?? []).map(entry)) };
    meta.mods.push(bm);
  }
  const total = [...data.values()].reduce((s, b) => s + b.length, 0);
  if (total > BUDGET_BYTES) warnings.push(`code size ${total} bytes exceeds the ${BUDGET_BYTES} byte budget`);
  const zip = writeBundle(meta, data);
  const zipPath = join(out, `twglass-${version}.zip`);
  writeFileSync(zipPath, zip);
  writeFileSync(join(out, "bundle.json"), JSON.stringify(meta, null, 2) + "\n");
  rmSync(objs, { recursive: true, force: true });
  return {
    version,
    zip: relative(root, zipPath),
    bytes: total,
    files: [...meta.runtime.files, ...meta.mods.flatMap((m) => m.files)],
    mods: meta.mods.map((m) => m.manifest.id),
    warnings,
  };
}
