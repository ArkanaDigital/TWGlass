// SPDX-License-Identifier: AGPL-3.0-or-later
// N3 Analog (TamairNV/analog-n3) receiver integration for TWGlass on the DJI Goggles N3.
// Installs the receiver runtime built from mods/analog/n3/analog-n3 into flat /vendor files
// and /data/local/tmp/odji, optionally patches /vendor/lib64/gps.default.so for boot auto-start,
// and drives the same analog.cmd / analog.status interface the in-goggles menu uses.
import { sha256Hex } from "#core/bundle.ts";
import { replyNote, type RootReply } from "#core/blackbox.ts";
import { shOk, shq, type Device } from "#core/device.ts";
import { rootTarget, targets } from "#core/targets.ts";
import { antennas, channels, checkModel, modes } from "./n3.ts";
import { md5Hex, patchGpsDefaultSoWith } from "./n3gps.ts";

const profile = targets.zv300;
const cfg = profile.analog.n3Analog;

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
  dual_fallback?: number;
  tuned_band?: number;
  tuned_ch?: number;
  scan_mask?: string;
  [key: string]: string | number | undefined;
}

export interface AnalogState {
  installed: boolean;
  permanent: boolean;
  gps: "stock" | "patched" | "unknown";
  killSwitch: boolean;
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

async function rceRun(root: (command: string) => Promise<RootReply>, command: string) {
  const target = rceTarget();
  const full = `${target.dedup_prefix ?? "foo;"}${command}`;
  if (new TextEncoder().encode(full).length > (target.string_max ?? 254))
    throw new Error("N3 analog: the log-export command is too long.");
  const reply = await root(command);
  if (reply !== "ran") throw new Error(`The N3 log-export handler did not run: ${replyNote(reply)}`);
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

async function ensureDirs(dev: AnalogDevice) {
  await shOk(dev, `umask 022; mkdir -p ${shq(cfg.stageDir)} ${shq(cfg.backupDir)} ${shq(cfg.stateDir)} ` +
    `${shq(cfg.stateDir + "/themes")} ${shq(cfg.stateDir + "/bg")} ${shq(cfg.sharedDir)}; chmod 777 ${shq(cfg.sharedDir)}`);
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
  await ensureDirs(dev);
  const wanted = manifest.entries.filter((e) => opts.mode === "permanent" || e.role !== "boot");
  const unique = [...new Set(wanted.map((e) => e.path))];
  let step = 0;
  const total = unique.length + (opts.mode === "permanent" ? 2 : 1) + 3;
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
        const tmp = `${entry.remote}.n3a.tmp`;
        const command = `cp ${shq(staged.get(entry.path)!)} ${shq(tmp)} && mv -f ${shq(tmp)} ${shq(entry.remote)} && chmod ${octal(entry.mode)} ${shq(entry.remote)}`;
        await rceRun(opts.root, command);
        step++;
      }
      if (gpsStage) {
        log({ step, total, detail: `Installing ${cfg.gps}` });
        const tmp = `${cfg.gps}.n3a.tmp`;
        const command = `cp ${shq(gpsStage)} ${shq(tmp)} && chmod 644 ${shq(tmp)} && mv -f ${shq(tmp)} ${shq(cfg.gps)} && sync`;
        await rceRun(opts.root, command);
        step++;
      }
      await rceRun(opts.root, "sync");
    } finally {
      if (rw) {
        await shOk(dev, "mount -o remount,ro /vendor").catch(() => {});
        rw = false;
      }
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
    }
    if (opts.mode === "permanent") {
      const r = await dev.sh(`md5sum ${shq(cfg.gps)}`);
      if (!r.out.includes((opts.gate ?? defaultGate()).patched))
        throw new Error(`Verification failed for ${cfg.gps}.`);
    }

    if (opts.launch !== false) {
      log({ step, total, detail: "Starting the analog receiver" });
      // Run detached: odji_boot.sh waits for the modded UI to exit.
      await rceRun(opts.root, `(sh ${shq(cfg.stateDir + "/odji_boot.sh")} >/dev/null 2>&1 </dev/null &)`);
    }
    return { version: manifest.version, permanent: opts.mode === "permanent" };
  } finally {
    if (rw) await dev.sh("mount -o remount,ro /vendor").catch(() => {});
    await dev.sh(`rm -rf ${shq(cfg.stageDir)}`).catch(() => {});
  }
}

function parseStatus(text: string): AnalogStatus {
  const out: AnalogStatus = {};
  for (const line of text.split(/\r?\n/)) {
    const i = line.indexOf("=");
    if (i <= 0) continue;
    const key = line.slice(0, i).trim(), raw = line.slice(i + 1).trim();
    if (["link", "armed", "signal_db", "temp_c", "frames", "uptime_s", "recording", "fps",
      "dec_us", "conc_pct", "dual_fallback", "tuned_band", "tuned_ch"].includes(key)) {
      const n = Number.parseInt(raw, 10);
      out[key] = Number.isFinite(n) ? n : undefined;
    } else if (key === "version" || key === "ant_active" || key === "scan_mask" || key === "die") out[key] = raw;
  }
  return out;
}

export async function inspectAnalog(dev: AnalogDevice, manifest: AnalogManifest, gate: GpsGate = defaultGate()): Promise<AnalogState> {
  await checkModel(dev);
  const check = manifest.entries.filter((e) => e.role === "vendor" || e.role === "boot");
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
  const installed = vendor.length > 0 && vendor.every((e) => hashes.get(e.remote) === e.sha256);
  const bootOk = boot.length > 0 && boot.every((e) => hashes.get(e.remote) === e.sha256);
  const gpsR = await dev.sh(`md5sum ${shq(cfg.gps)} 2>/dev/null`);
  const gpsMd5 = gpsR.out.trim().split(/\s+/)[0]?.toLowerCase() ?? "";
  const gps: AnalogState["gps"] = gpsMd5 === gate.stock ? "stock" : gpsMd5 === gate.patched ? "patched" : "unknown";
  const dis = await dev.sh(`test -f ${shq(cfg.killSwitch)} && echo 1 || echo 0`);
  const pid = await dev.sh("pidof s2_sdr_daemon >/dev/null 2>&1 && echo 1 || echo 0");
  const statusText = (await dev.sh(`cat ${shq(cfg.status)} 2>/dev/null`)).out.trim();
  const status = parseStatus(statusText);
  return {
    installed,
    permanent: installed && bootOk && gps === "patched",
    gps,
    killSwitch: dis.out.trim() === "1",
    running: pid.out.trim() === "1",
    version: installed ? manifest.version : null,
    status,
    statusText,
  };
}

export async function setKillSwitch(dev: AnalogDevice, on: boolean) {
  const r = await dev.sh(on ? `touch ${shq(cfg.killSwitch)}` : `rm -f ${shq(cfg.killSwitch)}`);
  if (r.code !== 0) throw new Error("Could not change the N3 analog boot kill switch.");
}

export async function readAnalogStatus(dev: AnalogDevice) {
  const text = (await dev.sh(`cat ${shq(cfg.status)} 2>/dev/null`)).out.trim();
  return { text, status: parseStatus(text) };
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

export async function removeAnalog(dev: AnalogDevice, manifest: AnalogManifest,
  opts: { root: (command: string) => Promise<RootReply>; settleMs?: number; log?: (p: AnalogProgress) => void; gate?: GpsGate }) {
  await checkModel(dev);
  const log = opts.log ?? (() => {});
  const gate = opts.gate ?? defaultGate();
  let rw = false;
  let gpsStage: string | null = null;
  await ensureDirs(dev);
  try {
    const settle = opts.settleMs ?? 5500;
    if (settle > 0) {
      await dev.sh(`test -f ${shq(cfg.status)} && printf 'set-mode digital\\n' >> ${shq(cfg.commands)}`).catch(() => {});
      await new Promise((r) => setTimeout(r, settle));
    }
    const current = await dev.pull(cfg.gps).catch(() => null);
    if (current?.length && md5Hex(current) === gate.patched) {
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
        const tmp = `${cfg.gps}.n3a.tmp`;
        await rceRun(opts.root, `cp ${shq(gpsStage)} ${shq(tmp)} && chmod 644 ${shq(tmp)} && mv -f ${shq(tmp)} ${shq(cfg.gps)} && sync`);
      }
      const remotes = [...new Set(manifest.entries.filter((e) => e.role === "vendor" || e.role === "boot").map((e) => e.remote))];
      for (let i = 0; i < remotes.length;) {
        const group: string[] = [];
        let line = "rm -f";
        while (i < remotes.length && line.length + remotes[i].length + 1 < 220) {
          group.push(remotes[i]); line += ` ${remotes[i++]}`;
        }
        await rceRun(opts.root, line);
      }
      await rceRun(opts.root, "sync");
    } finally {
      if (rw) { await shOk(dev, "mount -o remount,ro /vendor").catch(() => {}); rw = false; }
    }
    log({ step: 2, total: 3, detail: "Stopping receiver" });
    await rceRun(opts.root, "pkill -x s2_sdr_daemon; true");
    await rceRun(opts.root, "pkill -x dji_glasses; true");
    await shOk(dev, `rm -rf ${shq(cfg.stateDir)} ${shq(cfg.stageDir)} ${shq(cfg.backupDir)} ${shq(cfg.sharedDir)}`);
    log({ step: 3, total: 3, detail: "Removed" });
  } finally {
    if (rw) await dev.sh("mount -o remount,ro /vendor").catch(() => {});
  }
}

export { cfg as n3AnalogConfig };
