// SPDX-License-Identifier: AGPL-3.0-or-later
// N3 Analog (TamairNV/analog-n3) receiver integration for TWGlass on the DJI Goggles N3.
// Installs the receiver runtime built from mods/analog/n3/analog-n3 into flat /vendor files
// and /data/local/tmp/odji, optionally patches /vendor/lib64/gps.default.so for boot auto-start,
// and drives the same analog.cmd / analog.status interface the in-goggles menu uses.
import { sha256Hex } from "#core/bundle.ts";
import { replyNote, type RootReply } from "#core/blackbox.ts";
import { device } from "#core/contract.ts";
import { shOk, shq, sleep, type Device } from "#core/device.ts";
import { rootTarget, targets } from "#core/targets.ts";
import avatarConfig from "#mods/avatar/contract.json" with { type: "json" };
import { antennas, channels, checkModel, modes } from "./n3.ts";
import { md5Hex, patchGpsDefaultSoWith } from "./n3gps.ts";

const profile = targets.zv300;
const cfg = profile.analog.n3Analog;
const cast = profile.screencast;

export interface AnalogEntry {
  id: string;
  path: string;
  remote: string;
  role: "vendor" | "boot" | "state" | "theme";
  mode: number;
  size: number;
  sha256: string;
}

export interface AnalogManifest {
  format: number;
  version: string;
  target: string;
  firmware: string;
  entries: AnalogEntry[];
}

export interface AnalogProgress {
  step: number;
  total: number;
  detail: string;
}

export interface AnalogDevice extends Pick<Device, "sh" | "push" | "pull"> {
  /** Run one command through the N3 log-export handler in dji_services (needed to write /vendor). */
  root?(command: string): Promise<RootReply>;
}

export interface AnalogStatus {
  link?: number;
  armed?: number;
  signal_db?: number;
  temp_c?: number;
  frames?: number;
  uptime_s?: number;
  recording?: number;
  version?: string;
  fps?: number;
  dec_us?: number;
  conc_pct?: number;
  ant_active?: string;
  avatar_available?: number;
  dual_fallback?: number;
  four_capable?: number;
  four_fallback?: number;
  four_mask?: number;
  four_gaps?: number;
  /** why it fell back, for example "samples lost" */
  four_reason?: string;
  /** Receiver width in use: 20 MHz needs both antennas and falls back to 10. */
  rx_mhz?: number;
  tuned_band?: number;
  tuned_ch?: number;
  scan_mask?: string;
  [key: string]: string | number | undefined;
}

export interface AnalogState {
  installState: "installed" | "different" | "missing" | "unknown";
  previousHDZero: boolean;
  installed: boolean;
  permanent: boolean;
  gps: "stock" | "patched" | "unknown";
  killSwitch: boolean;
  switching: boolean;
  running: boolean;
  version: string | null;
  status: AnalogStatus;
  statusText: string;
}

export interface GpsGate { stock: string; patched: string }

export interface InstallAnalogOptions {
  mode: "ram" | "permanent";
  fetchBytes: (entry: AnalogEntry) => Promise<Uint8Array>;
  root: (command: string) => Promise<RootReply>;
  /** Called with the stock gps.default.so before a permanent install modifies it. */
  backup?: (stock: Uint8Array) => void;
  launch?: boolean;
  log?: (p: AnalogProgress) => void;
  /** The contract's MD5 gate; tests substitute a synthetic ELF's gate. */
  gate?: GpsGate;
  /** Time to let the radio revert to DJI before stopping a running receiver. */
  stopWaitMs?: number;
}

const defaultGate = (): GpsGate => ({ stock: cfg.gpsStockMd5, patched: cfg.gpsPatchedMd5 });

export function validateAnalogManifest(value: unknown): AnalogManifest {
  const m = value as Partial<AnalogManifest> | null;
  if (!m || m.format !== 1 || m.target !== "zv300" || m.firmware !== profile.firmware ||
      typeof m.version !== "string" || !Array.isArray(m.entries))
    throw new Error("This site has no compatible N3 analog receiver bundle.");
  const seen = new Set<string>();
  for (const raw of m.entries) {
    const e = raw as Partial<AnalogEntry>;
    if (!e || typeof e.id !== "string" || seen.has(e.id) || typeof e.path !== "string" || typeof e.remote !== "string" ||
        !e.path || e.path.startsWith("/") || e.path.includes("..") || !e.remote.startsWith("/") ||
        e.remote.includes("..") || !["vendor", "boot", "state", "theme"].includes(e.role ?? "") ||
        typeof e.mode !== "number" || !Number.isInteger(e.mode) || e.mode < 0 || e.mode > 0o777 ||
        typeof e.size !== "number" || !Number.isInteger(e.size) || e.size < 1 ||
        typeof e.sha256 !== "string" || !/^[0-9a-f]{64}$/.test(e.sha256))
      throw new Error("Invalid N3 analog receiver bundle entry.");
    const prefix = e.role === "vendor" || e.role === "boot" ? `${cfg.vendorDir}/` : `${cfg.stateDir}/`;
    if (!e.remote.startsWith(prefix)) throw new Error("Invalid N3 analog receiver bundle entry.");
    seen.add(e.id);
  }
  return m as AnalogManifest;
}

const octal = (mode: number) => `0${(mode & 0o777).toString(8).padStart(3, "0")}`;
const rceTarget = () => {
  const root = rootTarget("zv300");
  if (!root) throw new Error("The contract has no N3 log-export handler.");
  return root;
};

async function rceRun(root: (command: string) => Promise<RootReply>, command: string,
  opts: { retrySilent?: boolean; silentOk?: boolean } = {}) {
  const target = rceTarget();
  const full = `${target.dedup_prefix ?? "foo;"}${command}`;
  if (new TextEncoder().encode(full).length > (target.string_max ?? 254))
    throw new Error("N3 analog: the log-export command is too long.");
  let reply: RootReply = "busy";
  for (let i = 0; i < 10; i++) {
    if (i) await sleep(300);
    reply = await root(command);
    if (reply === "ran" || (reply === "silent" && opts.silentOk)) return;
    if (reply === "busy" || (reply === "silent" && opts.retrySilent)) continue;
    break;
  }
  throw new Error(`The N3 log-export handler did not run: ${replyNote(reply)}`);
}

/** Restarting DJI's radio takes about 3 s, and up to 30 s when it is slow to come back. */
const handBackMs = 35_000;
/** No radio switch takes this long: an older lock was left by a crash or a power cut. */
const switchMaxS = 120;

async function stopRuntime(dev: AnalogDevice, root: (command: string) => Promise<RootReply>, waitMs = handBackMs) {
  const current = await readAnalogStatus(dev);
  // Ended while it holds the radio, the receiver leaves the goggles without DJI's link.
  const returned = (now: typeof current) => {
    const block = n3AvatarBlock(now);
    if (block) throw new Error(block);
    if ((now.switching || now.running) && now.status.die === "Sparrow2-HDZero-RX")
      throw new Error("Exit HDZero and wait for DJI mode before changing the receiver.");
    return !now.switching && n3VideoStatus(now).mode !== "Analog";
  };
  const idle = returned(current);
  if (!current.text.includes("version=")) return;
  if (!idle) {
    await dev.sh(`printf 'set-mode digital\\n' >> ${shq(cfg.commands)}`).catch(() => {});
    // Twice in a row: the lock changes a moment before the status does.
    for (let seen = 0, end = Date.now() + waitMs; waitMs > 0 && seen < 2;) {
      if (Date.now() > end)
        throw new Error("The goggles are still returning the radio to DJI. Wait a moment and try again, or restart them.");
      await sleep(500);
      const now = await readAnalogStatus(dev).catch(() => null);
      seen = now && returned(now) ? seen + 1 : 0;
    }
  }
  await rceRun(root, "pkill -x s2_sdr_daemon >/dev/null 2>&1; pkill -x dji_glasses >/dev/null 2>&1; true").catch(() => {});
  if (waitMs > 0) await sleep(600);
}

/** Long-lived N3 services live outside the UI process; overwriting their /vendor files while
 * they run fails with ETXTBSY (and the modded UI must be stopped before replacing its mods). */
async function stopInstallTargets(root: (command: string) => Promise<RootReply>, waitMs = 800) {
  await rceRun(root, "pkill -x tw-screencast >/dev/null 2>&1; pkill -x tw-hi60 >/dev/null 2>&1; pkill -x dji_glasses >/dev/null 2>&1; true").catch(() => {});
  if (waitMs > 0) await sleep(waitMs);
}

async function bestEffort(dev: AnalogDevice, command: string) {
  for (let i = 0; i < 6; i++) {
    if (i) await sleep(400);
    try {
      const r = await dev.sh(command);
      if (r.code === 0) return true;
    } catch { /* retry while USB settles */ }
  }
  return false;
}

async function pushVerified(dev: AnalogDevice, path: string, bytes: Uint8Array, mode: number, sha256?: string) {
  await dev.push(path, bytes, mode);
  await shOk(dev, `chmod ${octal(mode)} ${shq(path)}`);
  if (sha256) {
    const r = await dev.sh(`test "$(sha256sum < ${shq(path)} | cut -c1-64)" = ${sha256}`);
    if (r.code !== 0) throw new Error(`Checksum mismatch after upload: ${path}`);
  }
}

async function pushEntry(dev: AnalogDevice, stageDir: string, entry: AnalogEntry, bytes: Uint8Array) {
  const actual = await sha256Hex(bytes);
  if (actual !== entry.sha256) throw new Error(`Checksum mismatch for ${entry.path}. Reload the page.`);
  if (bytes.length !== entry.size) throw new Error(`Size mismatch for ${entry.path}. Reload the page.`);
  const staged = stagedName(stageDir, entry.path);
  await pushVerified(dev, staged, bytes, 0o644, entry.sha256);
  return staged;
}

function stagedName(stageDir: string, path: string) {
  return `${stageDir}/${path.replaceAll("/", "__")}`;
}

function parentDir(path: string) {
  const i = path.lastIndexOf("/");
  return i <= 0 ? "/" : path.slice(0, i);
}

/** Android's own label for /data/local/tmp (shell_data_file, met on some units) gives this root shell (su) nothing
 *  there under the N3's enforcing policy. The log-export handler's domain may change the label. */
async function openFolders(dev: AnalogDevice, root: (command: string) => Promise<RootReply>) {
  const r = await dev.sh(`ls -d ${shq(cfg.stateDir)} ${shq(cfg.sharedDir)} ${shq(cast.stateDir)} 2>&1`);
  if (!/permission denied/i.test(r.out)) return;
  const label = "u:object_r:system_data_file:s0";
  await rceRun(root, `chcon -R ${label} ${cfg.stateDir} ${cfg.sharedDir}; chcon ${label} ${parentDir(cfg.stateDir)}`);
}

async function ensureDirs(dev: AnalogDevice) {
  await shOk(dev, `umask 022; mkdir -p ${shq(cfg.stageDir)} ${shq(cfg.backupDir)} ${shq(cfg.stateDir)} ` +
    `${shq(cfg.stateDir + "/themes")} ${shq(cfg.stateDir + "/bg")} ${shq(cast.stateDir + "/run")} ` +
    `${shq(cfg.sharedDir)}; chmod 777 ${shq(cfg.sharedDir)}`);
}

async function prepareGps(dev: AnalogDevice, opts: InstallAnalogOptions) {
  const gate = opts.gate ?? defaultGate();
  const current = await dev.pull(cfg.gps).catch(() => null);
  if (!current?.length) throw new Error(`Cannot read ${cfg.gps} before a permanent install.`);
  const md5 = md5Hex(current);
  if (md5 === gate.stock) {
    const patched = patchGpsDefaultSoWith(current, "add", gate.stock, gate.patched).out;
    opts.backup?.(current);
    const backup = `${cfg.backupDir}/gps.default.so.stock`;
    await pushVerified(dev, backup, current, 0o644);
    const stock = await dev.sh(`md5sum ${shq(backup)}`);
    if (!stock.out.includes(gate.stock)) throw new Error("The stock gps.default.so backup did not verify.");
    const staged = `${cfg.stageDir}/gps.default.so.patched`;
    await pushVerified(dev, staged, patched, 0o644);
    const check = await dev.sh(`md5sum ${shq(staged)}`);
    if (!check.out.includes(gate.patched)) throw new Error("The patched gps.default.so did not verify.");
    return { patchedStage: staged, alreadyPatched: false };
  }
  if (md5 === gate.patched) {
    let stock: Uint8Array | undefined;
    try {
      const old = await dev.pull(`${cfg.backupDir}/gps.default.so.stock`);
      if (md5Hex(old) === gate.stock) stock = old;
    } catch { /* no earlier backup: rebuild it from the patched file */ }
    if (!stock) {
      stock = patchGpsDefaultSoWith(current, "remove", gate.stock, gate.patched).out;
      opts.backup?.(stock);
      await pushVerified(dev, `${cfg.backupDir}/gps.default.so.stock`, stock, 0o644);
    }
    return { patchedStage: null, alreadyPatched: true };
  }
  throw new Error(`Unexpected ${cfg.gps} MD5 ${md5.slice(0, 12)}...; only the stock fw ${profile.firmware} file can be patched. Restore stock firmware first.`);
}

export async function installAnalog(dev: AnalogDevice, manifest: AnalogManifest, opts: InstallAnalogOptions) {
  const { abi, firmware } = await checkModel(dev);
  if (abi !== profile.analog.decoder.abi) throw new Error("Cannot verify the N3 CPU architecture.");
  if (firmware && firmware !== manifest.firmware)
    throw new Error(`Analog receiver needs firmware ${manifest.firmware}; this N3 reports ${firmware}.`);
  const log = opts.log ?? (() => {});
  await openFolders(dev, opts.root);
  await stopRuntime(dev, opts.root, opts.stopWaitMs);
  await stopInstallTargets(opts.root, opts.stopWaitMs === 0 ? 0 : 800);
  await ensureDirs(dev);
  const wanted = manifest.entries.filter((e) => opts.mode === "permanent" || e.role !== "boot");
  const unique = [...new Set(wanted.map((e) => e.path))];
  let step = 0;
  // one step per upload and per file put in /vendor; a permanent install adds the gps check (2) and its copy
  const total = unique.length + wanted.filter((e) => e.role === "vendor" || e.role === "boot").length + (opts.mode === "permanent" ? 3 : 0);
  const staged = new Map<string, string>();
  let rw = false;
  try {
    for (const path of unique) {
      const entry = wanted.find((e) => e.path === path)!;
      log({ step, total, detail: `Fetching ${entry.path}` });
      const bytes = await opts.fetchBytes(entry);
      log({ step, total, detail: `Uploading ${entry.path}` });
      staged.set(path, await pushEntry(dev, cfg.stageDir, entry, bytes));
      step++;
    }
    let gpsStage: string | null = null;
    if (opts.mode === "permanent") {
      log({ step, total, detail: "Checking gps.default.so" });
      const gps = await prepareGps(dev, opts);
      gpsStage = gps.patchedStage;
      step += 2;
    }

    // State files, themes and the launch script live under /data and are copied as root.
    for (const entry of wanted) {
      if (entry.role !== "state" && entry.role !== "theme") continue;
      log({ step, total, detail: `Installing ${entry.remote}` });
      const parent = parentDir(entry.remote);
      if (parent !== cfg.stateDir && parent !== parentDir(cfg.stateDir))
        await shOk(dev, `mkdir -p ${shq(parent)}`);
      await shOk(dev, `cp ${shq(staged.get(entry.path)!)} ${shq(entry.remote)} && chmod ${octal(entry.mode)} ${shq(entry.remote)}`);
      const r = await dev.sh(`test "$(sha256sum < ${shq(entry.remote)} | cut -c1-64)" = ${entry.sha256}`);
      if (r.code !== 0) throw new Error(`Could not verify ${entry.remote}.`);
    }
    await pushVerified(dev, `${cfg.stateDir}/ui_preload`, new TextEncoder().encode(cfg.uiPreload), 0o644);
    // Start from a script file: a trailing '&' in the log-export client string runs twice on
    // the N3's sh; inside a script the detached launcher runs once.
    const launchScript = `#!/system/bin/sh\n` +
      `if pidof s2_sdr_daemon >/dev/null || pidof ${shq(avatarConfig.avatar_n3.binary)} >/dev/null; then exit 0; fi\n` +
      `setprop dji.glasses_service 1\nsetsid sh ${shq(cfg.stateDir + "/odji_boot.sh")} >/dev/null 2>&1 </dev/null &\n`;
    await pushVerified(dev, `${cfg.stateDir}/${cfg.launch}`, new TextEncoder().encode(launchScript), 0o755);
    await shOk(dev, `[ -f ${shq(cfg.config)} ] || printf '%s' ${shq(cfg.defaultConfig)} > ${shq(cfg.config)}`);
    await shOk(dev, `[ -f ${shq(cfg.commands)} ] || : > ${shq(cfg.commands)}`);
    const flags = cfg.flags.map((f) => shq(`${cfg.stateDir}/${f}`)).join(" ");
    await shOk(dev, `touch ${flags}`);

    // Vendor files are flat vendor_file entries. su remounts /vendor; only dji_services
    // (the log-export handler) may write vendor_file, so each copy runs through it.
    log({ step, total, detail: "Remounting /vendor read-write" });
    await shOk(dev, "mount -o remount,rw /vendor");
    rw = true;
    try {
      const vendorEntries = wanted.filter((e) => e.role === "vendor" || e.role === "boot");
      for (const entry of vendorEntries) {
        log({ step, total, detail: `Installing ${entry.remote}` });
        // Direct overwrite: the N3's toybox mv over an existing /vendor file leaves the
        // previous metadata in place for a moment, so cp + chmod is used like analog-n3's flasher.
        const command = `cp ${shq(staged.get(entry.path)!)} ${shq(entry.remote)} && chmod ${octal(entry.mode)} ${shq(entry.remote)}`;
        await rceRun(opts.root, command, { retrySilent: true });
        step++;
      }
      if (gpsStage) {
        log({ step, total, detail: `Installing ${cfg.gps}` });
        await rceRun(opts.root, `cp ${shq(gpsStage)} ${shq(cfg.gps)} && chmod 644 ${shq(cfg.gps)}`, { retrySilent: true });
        step++;
      }
    } finally {
      if (rw && await bestEffort(dev, "mount -o remount,ro /vendor")) rw = false;
    }
    const ro = await dev.sh("grep ' /vendor ' /proc/mounts");
    if (ro.out.trim() && !/\sro[,\s]/.test(ro.out)) throw new Error("Could not confirm /vendor is read-only after installing.");

    // Verify every installed vendor/boot file and the optional gps patch.
    log({ step, total, detail: "Verifying installed files" });
    const checks = wanted.filter((e) => e.role === "vendor" || e.role === "boot");
    if (checks.length) {
      const r = await dev.sh(`sha256sum ${checks.map((e) => shq(e.remote)).join(" ")}`);
      const got = new Map<string, string>();
      for (const line of r.out.split(/\r?\n/)) {
        const m = line.trim().match(/^([0-9a-f]{64})\s+(.+)$/);
        if (m) got.set(m[2].trim(), m[1]);
      }
      for (const e of checks) if (got.get(e.remote) !== e.sha256) throw new Error(`Verification failed for ${e.remote}.`);
      const modes = await dev.sh(`stat -c '%a %n' ${checks.map((e) => shq(e.remote)).join(" ")}`);
      for (const line of modes.out.split(/\r?\n/)) {
        const m = line.trim().match(/^([0-7]{3,4})\s+(.+)$/);
        if (!m) continue;
        const want = checks.find((e) => e.remote === m[2].trim());
        if (want && Number.parseInt(m[1], 8) !== want.mode)
          throw new Error(`Installed mode mismatch for ${want.remote}: expected ${octal(want.mode)}, got ${m[1]}.`);
      }
    }
    if (opts.mode === "permanent") {
      const r = await dev.sh(`md5sum ${shq(cfg.gps)}`);
      if (!r.out.includes((opts.gate ?? defaultGate()).patched))
        throw new Error(`Verification failed for ${cfg.gps}.`);
    }

    if (opts.launch !== false) {
      log({ step, total, detail: "Starting the analog receiver" });
      // The script detaches with setsid and returns; odji_boot.sh waits for the modded UI.
      await rceRun(opts.root, `sh ${shq(cfg.stateDir + "/" + cfg.launch)}`, { silentOk: true });
    }
    return { version: manifest.version, permanent: opts.mode === "permanent" };
  } finally {
    if (rw) await bestEffort(dev, "mount -o remount,ro /vendor");
    await bestEffort(dev, `rm -rf ${shq(cfg.stageDir)}`);
  }
}

// The daemon reports zero-based BAND_NAMES indices, not the order of the channel picker.
export function tunedChannel(status: AnalogStatus): string | undefined {
  const { tuned_band, tuned_ch } = status;
  const band = tuned_band == null ? undefined : "ABEFRLDUOHX"[tuned_band];
  return channels.find(c => c.band === band && c.ch === tuned_ch)?.name;
}

/** Missing heartbeats cannot establish that the separate Avatar process released the radio. */
export function n3AvatarBlock({ running, status }: Pick<AnalogState, "running" | "status">) {
  if (status.die === "Avatar-Recovery-Failed")
    return "DJI O4 did not recover after Open Avatar. Restart the goggles before using them.";
  if (status.die === "Sparrow2-Avatar")
    return running ? "Exit Open Avatar and wait for DJI O4 before changing the receiver."
      : "Open Avatar stopped responding. Restart the goggles before using them.";
  return "";
}

/** Match the menu's idle checks. Only the goggles can confirm a start. */
export function n3AvatarStatus(state: Pick<AnalogState, "switching" | "running" | "status" | "installState">) {
  const { running, status, installState } = state;
  if (state.switching) return "Switching";
  if (running && status.die === "Sparrow2-Avatar") return "Running";
  if (n3AvatarBlock(state) || installState === "unknown") return "Unavailable";
  if (installState !== "installed") return "Included";
  if (!running) return "Stopped";
  if (status.avatar_available !== 1) return "Unavailable";
  return status.die === "Stock-O4-Digital" && status.link === 0 && status.armed === 0 && status.recording === 0
    ? "Ready" : "Paused";
}

export function n3VideoStatus({ running, status, switching }: Pick<AnalogState, "running" | "status"> & { switching?: boolean }) {
  if (switching) return { label: "Switching video source…", mode: null, live: false, channel: undefined };
  if (running && status.die === "Sparrow2-Avatar")
    return { label: "Open Avatar", mode: "Avatar" as const, live: false, channel: undefined };
  const block = n3AvatarBlock({ running, status });
  if (block) return { label: block, mode: null, live: false, channel: undefined };
  // The daemon retains its last channel and decoder counters after returning to DJI.
  if (!running) return { label: "Receiver stopped", mode: null, live: false, channel: undefined };
  if (status.die === "Stock-O4-Digital")
    return { label: "DJI O4", mode: "DJI" as const, live: false, channel: undefined };
  if (status.die === "Sparrow2-HDZero-RX")
    return { label: "HDZero", mode: "HDZero" as const, live: false, channel: undefined };
  const live = status.link === 1;
  if (status.die !== "Sparrow2-Analog-RX" && !status.ant_active && !live)
    return { label: "Waiting for receiver…", mode: null, live: false, channel: undefined };
  return { label: live ? "Signal detected" : "No signal", mode: "Analog" as const, live, channel: tunedChannel(status) };
}

/** The N3 manual launcher also honors DISABLED. Stop only restores O4 on its own with a live link. */
export function n3RuntimeBlock(state: Pick<AnalogState, "switching" | "running" | "killSwitch" | "status">) {
  if (state.switching) return "Switching video source. Wait for the goggles to finish.";
  const block = n3AvatarBlock(state);
  if (block) return block;
  if (!state.running) return state.killSwitch ? "Enable Start at power-on below to allow manual starts." : "";
  const video = n3VideoStatus(state);
  if (video.mode === "HDZero") return "Stop HDZero before stopping the receiver.";
  return video.mode === "DJI" || video.live ? "" : "Return to DJI O4 before stopping the receiver.";
}

export const allFour = "All four";
export const fourNotice = "All four is for bench tests only. Keep the aircraft off. Reloading interrupts video. " +
  "All four uses Auto gain, zero fine tune and color. Choosing manual gain, a frequency offset or B/W switches back to dual. " +
  "Channels outside " + cfg.four.minMHz + "–" + cfg.four.maxMHz + " MHz also fall back.";

/** A saved request does not imply the receiver is running with four inputs. */
export function activeAntenna(status: AnalogStatus) {
  if (!status.ant_active || status.link !== 1 || (status.die && status.die !== "Sparrow2-Analog-RX")) return "—";
  if (status.ant_active === "FOUR")
    return status.die === "Sparrow2-Analog-RX" && status.four_capable === 1 && status.four_mask === 15 &&
      status.four_fallback === 0 && !status.dual_fallback ? allFour : "—";
  const why = status.four_fallback && status.four_reason ? ": " + status.four_reason : "";
  return status.ant_active + (status.four_fallback || status.dual_fallback ? ` (fallback${why})` : "");
}

export function canRequestFour(status: AnalogStatus) {
  return status.four_capable === 1 && status.armed === 0 && status.recording === 0 &&
    (status.temp_c == null || status.temp_c < device.temperature.chip_hot) &&
    ((status.die === "Sparrow2-Analog-RX" && (status.link === 0 || status.link === 1)) ||
      (status.die === "Stock-O4-Digital" && status.link === 0));
}

function parseStatus(text: string): AnalogStatus {
  const out: AnalogStatus = {};
  for (const line of text.split(/\r?\n/)) {
    const i = line.indexOf("=");
    if (i <= 0) continue;
    const key = line.slice(0, i).trim(), raw = line.slice(i + 1).trim();
    if (["link", "armed", "signal_db", "temp_c", "frames", "uptime_s", "recording", "fps", "avatar_available",
      "dec_us", "conc_pct", "dual_fallback", "four_capable", "four_fallback", "four_mask", "four_gaps",
      "rx_mhz", "tuned_band", "tuned_ch"].includes(key)) {
      const n = Number(raw);
      out[key] = /^-?\d+$/.test(raw) && Number.isSafeInteger(n) ? n : undefined;
    } else if (key === "version" || key === "ant_active" || key === "scan_mask" || key === "die" || key === "four_reason") out[key] = raw;
  }
  return out;
}

async function vendorFilesAbsent(dev: AnalogDevice, entries: AnalogEntry[]) {
  const empty = await dev.sh(`test -x ${shq(cfg.vendorDir)} && ` +
    entries.map((e) => `test ! -e ${shq(e.remote)} && test ! -L ${shq(e.remote)}`).join(" && "));
  return empty.code === 0;
}

/** Another compiler changes every byte of a build, but not the names inside it. */
async function names(dev: AnalogDevice, file: string, text: string) {
  const data = await dev.pull(`${cfg.vendorDir}/${file}`).catch(() => new Uint8Array());
  return new TextDecoder("latin1").decode(data).includes(text);
}

export async function inspectAnalog(dev: AnalogDevice, manifest: AnalogManifest, gate: GpsGate = defaultGate()): Promise<AnalogState> {
  const { abi, firmware } = await checkModel(dev);
  const check = manifest.entries.filter((e) => e.role !== "theme");
  const hashes = new Map<string, string>();
  if (check.length) {
    const r = await dev.sh(`sha256sum ${check.map((e) => shq(e.remote)).join(" ")} 2>/dev/null`);
    for (const line of r.out.split(/\r?\n/)) {
      const m = line.trim().match(/^([0-9a-f]{64})\s+(.+)$/);
      if (m) hashes.set(m[2].trim(), m[1]);
    }
  }
  const vendor = manifest.entries.filter((e) => e.role === "vendor");
  const boot = manifest.entries.filter((e) => e.role === "boot");
  const vendorOk = vendor.length > 0 && vendor.every((e) => hashes.get(e.remote) === e.sha256);
  const bootOk = boot.length > 0 && boot.every((e) => hashes.get(e.remote) === e.sha256);
  const gpsR = await dev.sh(`md5sum ${shq(cfg.gps)} 2>/dev/null`);
  const gpsMd5 = gpsR.out.trim().split(/\s+/)[0]?.toLowerCase() ?? "";
  const gps: AnalogState["gps"] = gpsMd5 === gate.stock ? "stock" : gpsMd5 === gate.patched ? "patched" : "unknown";
  if (dev.root && vendor.some((e) => hashes.has(e.remote))) await openFolders(dev, dev.root).catch(() => {});
  const dis = await dev.sh(`test -f ${shq(cfg.killSwitch)} && echo 1 || echo 0`);
  const { text: statusText, status, running, switching } = await readAnalogStatus(dev);
  const verified = firmware === profile.firmware && abi === profile.analog.decoder.abi && gps !== "unknown";
  const installed = verified && vendorOk && (gps !== "patched" || bootOk);
  let installState: AnalogState["installState"] = installed ? "installed" : "unknown";
  let previousHDZero = false;
  if (!installed && vendor.length && verified) {
    const runtime = [...vendor, ...boot];
    const required = gps === "patched" ? runtime : vendor;
    const shared = vendor.some((e) => hashes.get(e.remote) === e.sha256);
    if (hashes.size && await names(dev, "mod_analog_menu.so", "TWGlass")) {
      installState = "different";
      previousHDZero = await names(dev, "s2_sdr_daemon", "Sparrow2-HDZero-RX");
    } else if (shared && required.every((e) => hashes.has(e.remote))) {
      installState = "different";
    } else if (gps === "patched" && hashes.size) {
      // macOS builds can share no vendor binaries with Linux CI. Match the entire
      // known set, including boot and radio helpers. Newer vendor paths must be absent.
      const lines = [...hashes].map(([path, hash]) => `${path} ${hash}`).sort().join("\n");
      const digest = await sha256Hex(new TextEncoder().encode(lines));
      if (digest === cfg.legacyAnalog920Sha256 || digest === cfg.legacyHDZero920Sha256) {
        const missing = check.filter(e => !hashes.has(e.remote));
        // Both pinned 9.20 sets predate the optional four-input receiver.
        // Even those specific new files must be absent, including dangling links.
        const expected = missing.every(e => e.role === "vendor" ||
          (e.role === "state" && [cfg.four.radio, cfg.four.cp].some(name => e.remote === cfg.stateDir + "/" + name)));
        if (!missing.length || (expected && await vendorFilesAbsent(dev, missing))) {
          installState = "different";
          previousHDZero = digest === cfg.legacyHDZero920Sha256;
        }
      }
    } else if (gps === "stock" && !running && !switching && !runtime.some(e => hashes.has(e.remote))) {
      if (await vendorFilesAbsent(dev, runtime)) installState = "missing";
    }
  }
  return {
    installState,
    previousHDZero,
    installed,
    permanent: installed && bootOk && gps === "patched",
    gps,
    killSwitch: dis.out.trim() === "1",
    switching,
    running,
    version: installed ? manifest.version : null,
    status,
    statusText,
  };
}

/** An install keeps boot start as it is, like tgd's: with the boot hook in place its files are renewed too. */
export const installMode = (s: Pick<AnalogState, "gps">): "ram" | "permanent" => s.gps === "patched" ? "permanent" : "ram";

export async function setKillSwitch(dev: AnalogDevice, on: boolean) {
  const r = await dev.sh(on ? `touch ${shq(cfg.killSwitch)}` : `rm -f ${shq(cfg.killSwitch)}`);
  if (r.code !== 0) throw new Error("Could not change the N3 analog boot kill switch.");
}

export async function readAnalogStatus(dev: AnalogDevice) {
  const text = (await dev.sh(`cat ${shq(cfg.status)} 2>/dev/null`)).out.trim();
  const status = parseStatus(text);
  // pidof cannot see the daemon across SELinux domains. Ignore its last status once it stops.
  // Avatar keeps the radio lock and a heartbeat throughout its session, including a failed restore.
  // A power cut leaves the last status and lock on disk. Ignore them only after a verified change of boot.
  const avatar = status.die === "Sparrow2-Avatar" || status.die === "Avatar-Recovery-Failed";
  const check = avatar ?
    `old=$(cat ${shq(cfg.bootId)} 2>/dev/null) && now=$(cat ${shq(avatarConfig.avatar.boot_id)} 2>/dev/null) && ` +
    'test "${#old}" = 36 && test "${#now}" = 36 && test "$old" != "$now"' :
    `test -d ${shq(cfg.radioLock)} && ! test -f ${shq(cfg.radioLock + "/live")} && ` +
    `s=$(( $(date +%s) - $(stat -c %Y ${shq(cfg.radioLock)} 2>/dev/null || echo 0) )) && test $s -ge 0 && test $s -le ${switchMaxS}`;
  const age = await shOk(dev, `if ${check}; then echo ${avatar ? "rebooted" : "switching"}; ` +
    `elif test -f ${shq(cfg.status)}; then echo $(( $(date +%s) - $(stat -c %Y ${shq(cfg.status)}) )); fi`);
  if (age.trim() === "rebooted") return { text: "", status: {} as AnalogStatus, running: false, switching: false };
  const running = !!text && /^\d+$/.test(age.trim()) && Number(age) <= 10;
  return { text, status, running, switching: age.trim() === "switching" };
}

export async function appendAnalogCommands(dev: AnalogDevice, lines: string[]) {
  if (!lines.length || lines.some((l) => !l || /[\r\n\0]/.test(l)))
    throw new Error("Invalid receiver command.");
  const file = shq(cfg.commands);
  const request = lines.join("\n");
  const r = await dev.sh(`test -f ${file} && test ! -L ${file} && printf '%s\\n' ${shq(request)} >> ${file}`);
  if (r.code !== 0) throw new Error("Receiver command interface unavailable. Start the N3 analog receiver first.");
}

export async function tuneAnalog(dev: AnalogDevice, channel: string, standard: keyof typeof modes, antenna: keyof typeof antennas) {
  const target = channels.find((c) => c.name === channel);
  if (!target || !Object.hasOwn(modes, standard) || !Object.hasOwn(antennas, antenna))
    throw new Error("Invalid N3 reception settings.");
  await appendAnalogCommands(dev, [
    `set-mode analog band ${target.band} ch ${target.ch} freq ${target.mhz}`,
    `set-standard ${modes[standard]}`,
    `set-antenna ${antennas[antenna]}`,
  ]);
  return target;
}

export async function returnToDji(dev: AnalogDevice) {
  await appendAnalogCommands(dev, ["set-mode digital"]);
}

interface Choice { conf: Record<string, string>; send: string[] }
const opt = (key: string, value: string | number, line?: string): Choice => ({ conf: { [key]: String(value) }, send: line ? [line] : [] });
const list = (key: string, cmd: string | null, names: string[]) =>
  Object.fromEntries(names.map((n, i) => [n, opt(key, i, cmd ? `${cmd} ${i}` : undefined)]));
// The N3 menu and decoder exchange all five HUD fields in one command, in this order.
const hudKeys = ["hud_side", "hud_layout", "hud_font", "hud_size", "hud_color"];

/** The receiver's settings under the names the Goggles 3 mod gives them (mods/analog/mod.json `config`).
 *  A choice is the analog.conf values (the goggles' menu reads the file each time it opens) and the lines
 *  the running receiver takes. Mode and channel are not stored here: the menu adopts what the receiver streams. */
export const analogSettings: Record<string, { label: string; options: Record<string, Choice> }> = {
  mode: { label: "Mode", options: { DJI: { conf: {}, send: ["set-mode digital"] }, Analog: { conf: {}, send: ["set-mode analog"] } } },
  channel: { label: "Channel", options: Object.fromEntries(channels.map((c) =>
    [c.name, { conf: {}, send: [`set-mode analog band ${c.band} ch ${c.ch} freq ${c.mhz}`] }])) },
  standard: { label: "Standard", options: list("standard", "set-standard", ["Auto", "NTSC", "PAL"]) },
  bandwidth: { label: "Bandwidth", options: { "10 MHz": opt("rx_bw", 10, "set-rxbw 10"), "20 MHz": opt("rx_bw", 20, "set-rxbw 20") } },
  antennas: { label: "Antennas", options: {
    "Best one": opt("antenna", 0, "set-antenna auto"), "Antenna 2": opt("antenna", 1, "set-antenna ant2"),
    "Antenna 3": opt("antenna", 2, "set-antenna ant3"), "Both combined": opt("antenna", 5, "set-antenna dual"),
    [allFour]: opt("antenna", 9, "set-antenna four") } },
  picture_shape: { label: "Picture shape", options: {
    "4:3": { conf: { aspect: "0", scale_mode: "0" }, send: ["set-scale 0", "set-aspect 0"] },
    "16:9": { conf: { aspect: "1", scale_mode: "0" }, send: ["set-scale 0", "set-aspect 1"] },
    Native: opt("scale_mode", 1, "set-scale 1") } },
  color_sat: { label: "Color saturation", options: Object.fromEntries([30, 40, 50, 60, 70, 80, 100, 120].map(pct =>
    [`${pct}%`, { conf: { color_sat: String(pct), sat_rev: "1" }, send: [`set-sat ${pct}`] }])) },
  picture_preset: { label: "Picture preset", options: list("picture_preset", "set-preset", ["Custom", "Auto", "Sharp", "Rescue"]) },
  hud_side: { label: "Reception HUD", options: { Right: opt("hud_side", 1), Left: opt("hud_side", 2), Off: opt("hud_side", 0) } },
  hud_layout: { label: "HUD layout", options: list("hud_layout", null, ["Bottom bar", "Side middle (4:3)"]) },
  hud_font: { label: "HUD font", options: list("hud_font", null, ["DJI italic", "Clean sans", "Tactical", "Retro pixel"]) },
  hud_size: { label: "HUD size", options: list("hud_size", null, ["Small", "Medium", "Large", "Extra large"]) },
  hud_color: { label: "HUD color", options: list("hud_color", null,
    ["Auto signal", "Stock white", "Emerald", "Cyan", "Amber", "Night green", "Crimson", "Violet"]) },
  click_filter: { label: "Click filter", options: {
    Auto: opt("click_filter", 0, "set-clickmed auto"), "Single samples": opt("click_filter", 1, "set-clickmed 0"),
    "Median 3": opt("click_filter", 2, "set-clickmed 3"), "Median 5": opt("click_filter", 3, "set-clickmed 5") } },
  hold_lost_lines: { label: "Hold lost lines", options: list("hold_lost_lines", "set-nzhide", ["Off", "On"]) },
  temporal_filter: { label: "Temporal filter", options: list("temporal_filter", "set-tnr", ["Off", "On"]) },
  deinterlace: { label: "Deinterlace", options: list("deinterlace", "set-deinterlace", ["Bob", "ELA", "Weave", "Adaptive"]) },
};

function configValues(conf: string) {
  return new Map(conf.split(/\r?\n/).filter(l => l.includes("=")).map(l =>
    [l.slice(0, l.indexOf("=")), l.slice(l.indexOf("=") + 1).trim()]));
}

/** The choice each setting has in analog.conf. Mode and channel come from the live receiver. */
export function currentAnalogSettings(conf: string): Record<string, string | null> {
  const kv = configValues(conf);
  // 6–8 were all dual modes. None should ever select the four-input path.
  if (["6", "7", "8"].includes(kv.get("antenna") ?? "")) kv.set("antenna", "5");
  // Both the N3 menu and receiver migrate the old, unversioned 60% default to 100%.
  if (!kv.has("sat_rev")) {
    if (kv.get("color_sat") === "60") kv.set("color_sat", "100");
    kv.set("sat_rev", "1");
  }
  return Object.fromEntries(Object.entries(analogSettings).map(([id, s]) => [id,
    Object.entries(s.options).find(([, c]) => Object.keys(c.conf).length &&
      Object.entries(c.conf).every(([k, v]) => kv.get(k) === v))?.[0] ?? null]));
}

export async function readAnalogSettings(dev: AnalogDevice, state?: Pick<AnalogState, "running" | "status">) {
  const settings = currentAnalogSettings((await dev.sh(`cat ${shq(cfg.config)} 2>/dev/null`)).out);
  const video = n3VideoStatus(state ?? await readAnalogStatus(dev));
  settings.mode = video.mode;
  settings.channel = video.channel ?? null;
  return settings;
}

export async function setAnalogSettings(dev: AnalogDevice, changes: Record<string, string>) {
  const picked = Object.entries(changes).map(([id, name]) => {
    if (!Object.hasOwn(analogSettings, id) || !Object.hasOwn(analogSettings[id].options, name))
      throw new Error(`Unknown N3 setting ${id}=${name}.`);
    return analogSettings[id].options[name];
  });
  const hudChanged = hudKeys.some(key => Object.hasOwn(changes, key));
  const four = changes.antennas === allFour;
  if (hudChanged || four) {
    const { firmware, abi } = await checkModel(dev);
    if (firmware !== profile.firmware || abi !== profile.analog.decoder.abi)
      throw new Error("Cannot verify the N3 firmware and CPU for " + (four ? "all four antennas." : "HUD settings."));
  }
  const state = await readAnalogStatus(dev);
  const block = n3AvatarBlock(state);
  if (block) {
    if (picked.length === 1 && changes.mode === "DJI" && n3VideoStatus(state).mode === "Avatar")
      return returnToDji(dev);
    throw new Error(block);
  }
  const { status, running, switching } = state;
  if (four && (!running || switching || !canRequestFour(status)))
    throw new Error("All four needs a compatible receiver on the bench. Check the link, recording and temperature.");
  const file = shq(cfg.config);
  const r = await dev.sh(`cat ${file}`);
  if (r.code !== 0) throw new Error("No receiver settings on the goggles. Install and start the N3 analog receiver first.");
  if (changes.antennas && !four && configValues(r.out).get("antenna") === "9") {
    if (switching || (running && status.recording === 1))
      throw new Error("Wait for switching to finish and stop DVR before changing antennas.");
  }
  const lines = r.out.split(/\r?\n/).filter(Boolean);
  for (const [k, v] of picked.flatMap((c) => Object.entries(c.conf))) {
    const i = lines.findIndex((l) => l.startsWith(`${k}=`));
    if (i < 0) lines.push(`${k}=${v}`); else lines[i] = `${k}=${v}`;
  }
  const send = picked.flatMap((c) => c.send);
  if (hudChanged) {
    const conf = configValues(`${cfg.defaultConfig}\n${lines.join("\n")}`);
    const values = hudKeys.map(key => {
      const value = conf.get(key);
      if (!Object.values(analogSettings[key].options).some(choice => choice.conf[key] === value))
        throw new Error(`Invalid N3 ${key} in the saved HUD settings.`);
      return value;
    });
    send.push(`set-hud-cfg ${values.join(" ")}`);
  }
  // Written in place: the file keeps its owner, mode and SELinux label.
  if (picked.some((c) => Object.keys(c.conf).length))
    await shOk(dev, `printf '%s\\n' ${lines.map(shq).join(" ")} > ${file}`);
  await appendAnalogCommands(dev, send);
}

/** The last lines of each receiver log on the goggles, every line led by its file's name. */
export async function readAnalogLogs(dev: AnalogDevice, lines = 60) {
  const n = Math.max(1, Math.min(2000, Math.trunc(lines)));
  return (await dev.sh(`cd ${shq(cfg.stateDir)} 2>/dev/null && for f in *.log; do tail -n ${n} "$f" | sed "s|^|$f: |"; done`)).out;
}

export async function startAnalog(dev: AnalogDevice, root: (command: string) => Promise<RootReply>) {
  await checkModel(dev);
  const state = await readAnalogStatus(dev);
  const block = n3AvatarBlock(state);
  if (block) throw new Error(block);
  if (state.switching || state.running) throw new Error("The N3 receiver is already running or switching video sources.");
  await rceRun(root, `sh ${shq(cfg.stateDir + "/" + cfg.launch)}`, { silentOk: true });
}

export async function stopAnalog(dev: AnalogDevice, root: (command: string) => Promise<RootReply>, waitMs?: number) {
  await checkModel(dev);
  await openFolders(dev, root);
  await stopRuntime(dev, root, waitMs);
}

export async function removeAnalog(dev: AnalogDevice, manifest: AnalogManifest,
  opts: { root: (command: string) => Promise<RootReply>; settleMs?: number; log?: (p: AnalogProgress) => void; gate?: GpsGate }) {
  const { abi, firmware } = await checkModel(dev);
  if (abi !== profile.analog.decoder.abi || firmware !== profile.firmware)
    throw new Error("Cannot verify N3 firmware for removal.");
  const log = opts.log ?? (() => {});
  const gate = opts.gate ?? defaultGate();
  const current = await dev.pull(cfg.gps);
  const hash = current?.length ? md5Hex(current) : "";
  if (hash !== gate.stock && hash !== gate.patched)
    throw new Error("Cannot verify the GPS library. Receiver files and backup left in place.");
  let rw = false;
  let gpsStage: string | null = null;
  await openFolders(dev, opts.root);
  await ensureDirs(dev);
  try {
    await stopRuntime(dev, opts.root, opts.settleMs);
    if (hash === gate.patched) {
      const stock = patchGpsDefaultSoWith(current, "remove", gate.stock, gate.patched).out;
      gpsStage = `${cfg.stageDir}/gps.default.so.stock`;
      await pushVerified(dev, gpsStage, stock, 0o644);
      if (!(await dev.sh(`md5sum ${shq(gpsStage)}`)).out.includes(gate.stock))
        throw new Error("Restored gps.default.so did not verify.");
    }
    log({ step: 1, total: 3, detail: "Restoring /vendor" });
    await shOk(dev, "mount -o remount,rw /vendor");
    rw = true;
    try {
      if (gpsStage) {
        await rceRun(opts.root, `cp ${shq(gpsStage)} ${shq(cfg.gps)} && chmod 644 ${shq(cfg.gps)}`, { retrySilent: true });
      }
      // The boot files and recovery copy must outlive the hook that uses them.
      if (md5Hex(await dev.pull(cfg.gps)) !== gate.stock)
        throw new Error("Could not verify the restored GPS library. Receiver files and backup left in place.");
      const remotes = [...new Set(manifest.entries.filter((e) => e.role === "vendor" || e.role === "boot").map((e) => e.remote))];
      for (let i = 0; i < remotes.length;) {
        const group: string[] = [];
        let line = "rm -f";
        while (i < remotes.length && line.length + remotes[i].length + 1 < 220) {
          group.push(remotes[i]); line += ` ${remotes[i++]}`;
        }
        await rceRun(opts.root, line, { retrySilent: true });
      }
    } finally {
      if (rw && await bestEffort(dev, "mount -o remount,ro /vendor")) rw = false;
    }
    const ro = await dev.sh("grep ' /vendor ' /proc/mounts");
    if (ro.out.trim() && !/\sro[,\s]/.test(ro.out)) throw new Error("Could not confirm /vendor is read-only after removal.");
    log({ step: 2, total: 3, detail: "Cleaning state" });
    await bestEffort(dev, `rm -rf ${shq(cfg.stateDir)} ${shq(cfg.stageDir)} ${shq(cfg.backupDir)} ${shq(cfg.sharedDir)}`);
    await rceRun(opts.root, "setprop dji.glasses_service 1 >/dev/null 2>&1; true", { retrySilent: true }).catch(() => {});
    log({ step: 3, total: 3, detail: "Removed" });
  } finally {
    if (rw) await bestEffort(dev, "mount -o remount,ro /vendor");
  }
}

export { cfg as n3AnalogConfig };
