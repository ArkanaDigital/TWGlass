// Device over the system `adb` binary (platform-tools). Works next to a
// running adb server and `adb shell` in another terminal.
import { execFile, spawn, spawnSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import type { FirmwareInfo } from "../../core/src/contract.ts";
import { parseRc, shq, sleep, wrapRc, type Device, type ShellResult } from "../../core/src/device.ts";
import { connected, stayedEnforcing } from "../../core/src/selinux.ts";
import { targets, type Platform } from "../../core/src/targets.ts";

const ADB = process.env.ADB ?? "adb";

function adb(args: string[], opts: { input?: Uint8Array; binary?: boolean; timeoutMs?: number } = {}): Promise<{ out: Buffer; err: string; code: number }> {
  return new Promise((resolve) => {
    const p = execFile(ADB, args, { encoding: "buffer", maxBuffer: 64 << 20, timeout: opts.timeoutMs ?? 120_000 }, (e, out, err) => {
      const code = e ? (typeof (e as { code?: unknown }).code === "number" ? (e as { code: number }).code : -1) : 0;
      resolve({ out: out as Buffer, err: (err as Buffer).toString(), code });
    });
    if (opts.input) p.stdin?.end(Buffer.from(opts.input));
  });
}

export function adbAvailable(): boolean {
  return spawnSync(ADB, ["version"], { encoding: "utf8" }).status === 0;
}

/** The connected devices, or those `want` names (serial, device:…, usb:…, as adb's -s takes them). Their `serial` selects
 *  one: DJI's goggles all report the same number, so two of them go by their model or, if that is the same too, their port. */
export async function adbDevices(want?: string): Promise<{ serial: string; state: string }[]> {
  const r = await adb(["devices", "-l"]);
  const devs = r.out.toString().split("\n").slice(1).map((l) => l.trim().split(/\s+/)).filter((p) => p.length >= 2);
  const own = (name?: string) => !!name && devs.filter((d) => d.includes(name)).length === 1;
  return devs.filter((d) => !want || d.includes(want)).map((d) => ({
    serial: [d[0], ...["device:", "usb:"].map((k) => d.find((w) => w.startsWith(k)))].find(own) ?? d[0], state: d[1],
  }));
}

/** Whether a DJI USB device is that model, by its product name ("Goggles_N3 -…"): the models share their USB ids. */
export function usbModel(x: { productName?: string | null }, model: Platform): boolean {
  const bare = (s: string) => s.toLowerCase().replace(/[^a-z0-9]/g, "");
  return bare(x.productName ?? "").startsWith(bare(targets[model].name));
}

/** The N3 among the DJI devices on USB. With a Goggles 3 beside it, an install once sent its root commands there. */
export function usbN3<T extends { productName?: string | null }>(dji: T[]): T {
  if (!dji.length) throw new Error("no DJI device on USB (another program may hold it)");
  const model = (x: T) => (Object.keys(targets) as Platform[]).find((m) => usbModel(x, m));
  const n3 = dji.filter((x) => model(x) === "zv300" || (dji.length === 1 && !model(x)));
  if (n3.length !== 1) throw new Error("cannot tell which DJI device on USB is the N3: leave only the Goggles N3 connected");
  return n3[0];
}

export class AdbDevice implements Device {
  readonly label: string;
  readonly serial: string | undefined;
  /** set by selinux.ts `connected` */
  firmware!: FirmwareInfo;
  permissive = true;
  private readonly sel: string[];

  constructor(serial?: string) {
    this.serial = serial;
    this.sel = serial ? ["-s", serial] : [];
    this.label = serial ? `adb ${serial}` : "adb";
  }

  // Keep the reader alive across terminal Ctrl+C. The caller sends Stop over
  // a second shell and needs this shell's exit marker before removing files.
  supervisedShell(cmd: string): Promise<ShellResult> {
    return new Promise((resolve, reject) => {
      const child = spawn(ADB, [...this.sel, "shell", wrapRc(cmd)], {
        detached: true, stdio: ["ignore", "pipe", "ignore"],
      });
      let output = "";
      child.stdout.setEncoding("utf8").on("data", chunk => { output = (output + chunk).slice(-65536); });
      child.on("error", reject);
      child.on("close", () => resolve(parseRc(output)));
    });
  }

  async sh(cmd: string): Promise<ShellResult> {
    const r = await adb([...this.sel, "shell", wrapRc(cmd)]);
    if (r.code !== 0 && !r.out.length) throw new Error(`adb: ${r.err.trim() || "failed"}`);
    return parseRc(r.out.toString("utf8"));
  }

  async push(path: string, data: Uint8Array, mode = 0o644): Promise<void> {
    const dir = mkdtempSync(join(tmpdir(), "tg-push-"));
    try {
      const f = join(dir, "f");
      writeFileSync(f, data);
      const r = await adb([...this.sel, "push", f, path]);
      if (r.code !== 0) throw new Error(`adb push ${path}: ${r.err.trim() || r.out.toString().trim()}`);
      await this.sh(`chmod ${mode.toString(8)} ${shq(path)}`);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  }

  async pull(path: string): Promise<Uint8Array> {
    const dir = mkdtempSync(join(tmpdir(), "tg-pull-"));
    try {
      const f = join(dir, "f");
      const r = await adb([...this.sel, "pull", path, f]);
      if (r.code !== 0) throw new Error(`adb pull ${path}: ${r.err.trim() || r.out.toString().trim()}`);
      return new Uint8Array(readFileSync(f));
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  }

  async reconnect(): Promise<void> {
    await adb([...this.sel, "wait-for-device"], { timeoutMs: 20_000 });
    await sleep(500);
  }
}

/** The one connected goggle (or the one named by --serial / $ANDROID_SERIAL), made permissive
 *  where the firmware allows it (selinux.ts). */
export async function connectDevice(serial?: string, opts: { requireInstaller?: boolean } = {}): Promise<AdbDevice> {
  if (!adbAvailable()) throw new Error("adb not found: install Android platform-tools (or set $ADB)");
  const want = serial ?? process.env.ANDROID_SERIAL;
  const devs = (await adbDevices(want)).filter((d) => d.state === "device");
  if (want && !devs.length) throw new Error(`device ${want} not connected (adb devices)`);
  if (!devs.length) throw new Error("no ADB device: connect the goggles and run ./tg adb to enable ADB");
  if (devs.length > 1) throw new Error(`several ADB devices (${devs.map((d) => d.serial).join(", ")}): use --serial`);
  const dev = new AdbDevice(devs[0].serial);
  await connected(dev, opts);
  if (!dev.permissive) process.stderr.write(`warning: ${stayedEnforcing(dev.firmware)}\n`);
  return dev;
}
