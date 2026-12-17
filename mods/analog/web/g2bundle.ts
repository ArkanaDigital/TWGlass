// G2 analog bundle manifest and native file installation over authorized ADB.
// All device files are verified against the build's manifest before use.
import { sha256Hex } from "#core/bundle.ts";
import { shOk, shq, type Device } from "#core/device.ts";
import { G2_BUNDLE_PATHS } from "#core/g2analog.ts";
import { targets } from "#core/targets.ts";
import { g2LockTool, g2Target } from "./g2install.ts";

export { G2_BUNDLE_PATHS };

export type G2BundleRole = "receiver" | "device" | "browser";

export interface G2BundleEntry {
  path: string;
  role: G2BundleRole;
  mode: number;
  size: number;
  sha256: string;
}

export interface G2BundleManifest {
  format: 1;
  target: "zv900";
  incremental: string;
  version: string;
  entries: G2BundleEntry[];
}

const SAFE_PATH = /^[A-Za-z0-9._-]+(\/[A-Za-z0-9._-]+)*$/;

export function validateG2Bundle(value: unknown): G2BundleManifest {
  const m = value as Partial<G2BundleManifest> | null;
  if (!m || m.format !== 1 || m.target !== "zv900" || m.incremental !== targets.zv900.analog.pigeonNative.incremental ||
      typeof m.version !== "string" || !m.version || !Array.isArray(m.entries))
    throw new Error("This site has no compatible Goggles 2 analog bundle.");
  const seen = new Set<string>();
  const entries: G2BundleEntry[] = [];
  for (const raw of m.entries) {
    const e = raw as Partial<G2BundleEntry>;
    if (!e || typeof e.path !== "string" || !SAFE_PATH.test(e.path) || seen.has(e.path) ||
        e.path.split("/").some((s) => s === "." || s === "..") ||
        !["receiver", "device", "browser"].includes(e.role ?? "") ||
        typeof e.mode !== "number" || !Number.isInteger(e.mode) || e.mode < 0 || e.mode > 0o777 ||
        typeof e.size !== "number" || !Number.isInteger(e.size) || e.size < 1 ||
        typeof e.sha256 !== "string" || !/^[0-9a-f]{64}$/.test(e.sha256))
      throw new Error("Invalid Goggles 2 analog bundle entry.");
    seen.add(e.path);
    entries.push(e as G2BundleEntry);
  }
  const require = (path: string, role: G2BundleRole) => {
    const e = entries.find((x) => x.path === path);
    if (!e || e.role !== role) throw new Error(`Goggles 2 analog bundle lacks ${role} ${path}.`);
  };
  require(G2_BUNDLE_PATHS.receiver, "receiver");
  require(G2_BUNDLE_PATHS.hook, "browser");
  for (const path of [G2_BUNDLE_PATHS.pigeonAdb, G2_BUNDLE_PATHS.pigeonIqTx, G2_BUNDLE_PATHS.dieProbe,
    G2_BUNDLE_PATHS.loader, G2_BUNDLE_PATHS.hookLib, G2_BUNDLE_PATHS.view, G2_BUNDLE_PATHS.video0])
    require(path, "device");
  return { format: 1, target: "zv900", incremental: m.incremental, version: m.version, entries };
}

export function stageDirFor(manifestSha: string): string {
  if (!/^[0-9a-f]{64}$/.test(manifestSha)) throw new Error("Invalid G2 bundle digest.");
  return targets.zv900.analog.pigeonNative.stagePrefix + manifestSha.slice(0, 16);
}

export function remoteFor(stageDir: string, entryPath: string): string {
  if (!SAFE_PATH.test(entryPath)) throw new Error("Invalid bundle path.");
  return `${stageDir}/${entryPath}`;
}

export function entryOf(manifest: G2BundleManifest, path: string): G2BundleEntry {
  const entry = manifest.entries.find((e) => e.path === path);
  if (!entry) throw new Error(`G2 analog bundle lacks ${path}.`);
  return entry;
}

// Connect only through the user's authorized ADB session. No model setup or reconnect.
export function g2BundleInstaller(dev: Pick<Device, "sh" | "push">, manifest: G2BundleManifest, manifestSha: string) {
  validateG2Bundle(manifest);
  const stageDir = stageDirFor(manifestSha);
  const deviceEntries = manifest.entries.filter((e) => e.role === "device");

  async function checkTarget() {
    await g2Target(dev, manifest.incremental);
    await g2LockTool(dev);
  }

  const regular = (p: string) => `test -f ${p} && test ! -L ${p} && test "$(stat -c %h ${p})" = 1`;
  const verified = (p: string, sha: string) =>
    `${regular(p)} && test "$(sha256sum < ${p} | cut -c1-64)" = ${shq(sha)}`;

  async function verifyEntry(entry: G2BundleEntry) {
    const r = await dev.sh(verified(shq(remoteFor(stageDir, entry.path)), entry.sha256));
    return r.code === 0;
  }

  async function verifyAll() {
    await checkTarget();
    for (const e of deviceEntries) if (!(await verifyEntry(e))) return false;
    return true;
  }

  return {
    manifest, manifestSha, stageDir,
    remote(path: string) { return remoteFor(stageDir, path); },
    async status() {
      await g2Target(dev, manifest.incremental);
      const lock = await g2LockTool(dev);
      return { installed: await verifyAll(), incremental: manifest.incremental, lock };
    },
    verifyAll,
    async install(load: (path: string) => Promise<Uint8Array>, log: (s: string) => void = () => {}) {
      await checkTarget();
      await shOk(dev, `umask 022; mkdir -p ${shq(stageDir)} ${shq(stageDir + "/display")}`);
      for (const entry of deviceEntries) {
        const remote = remoteFor(stageDir, entry.path);
        if (await verifyEntry(entry)) continue;
        log(`Uploading ${entry.path}`);
        const bytes = await load(entry.path);
        if (bytes.length !== entry.size || (await sha256Hex(bytes)) !== entry.sha256)
          throw new Error(`Checksum mismatch for ${entry.path}. Reload the page.`);
        const exists = await dev.sh(`test -e ${shq(remote)} || test -L ${shq(remote)}`);
        if (exists.code === 0)
          throw new Error(`Cannot verify the existing G2 file ${remote}. Remove the receiver first.`);
        const tmp = `${remote}.${crypto.randomUUID()}.part`;
        let moved = false;
        try {
          await dev.push(tmp, bytes, entry.mode);
          await g2Target(dev, manifest.incremental);
          const ok = await dev.sh(`${verified(shq(tmp), entry.sha256)} && chmod ${toOctal(entry.mode)} ${shq(tmp)}` +
            (entry.mode & 0o111 ? ` && test -x ${shq(tmp)}` : ""));
          if (ok.code !== 0) throw new Error(`G2 upload verification failed for ${entry.path}.`);
          const r = await dev.sh(`test -f ${shq(tmp)} && test ! -L ${shq(tmp)} && test ! -e ${shq(remote)} && test ! -L ${shq(remote)} && ` +
            `mv -n ${shq(tmp)} ${shq(remote)} && test ! -e ${shq(tmp)}`);
          moved = r.code === 0;
          if (!moved || !(await verifyEntry(entry))) throw new Error(`Could not confirm installation of ${entry.path}.`);
        } finally {
          if (!moved) await dev.sh(`rm -f ${shq(tmp)}`).catch(() => {});
        }
      }
      if (!(await verifyAll())) throw new Error("G2 native files did not verify after installation.");
    },
    async remove() {
      await g2Target(dev, manifest.incremental);
      const exists = await dev.sh(`test -d ${shq(stageDir)} && test ! -L ${shq(stageDir)}`);
      if (exists.code !== 0) return;
      // Never unlink a file a live process still executes or maps.
      const inuse = await dev.sh(
        `inuse=0; for p in /proc/[0-9]*/exe /proc/[0-9]*/maps; do ` +
        `if test -e "$p" && grep -q ${shq(stageDir)} "$p" 2>/dev/null; then inuse=1; fi; done; echo $inuse`);
      if (inuse.code !== 0 || inuse.out.trim() !== "0")
        throw new Error("Stop any running G2 analog session before removing the receiver.");
      await shOk(dev, `rm -f ` + deviceEntries.map((e) => shq(remoteFor(stageDir, e.path))).join(" ") +
        ` && rm -rf ${shq(stageDir)}`);
      if ((await dev.sh(`test -e ${shq(stageDir)} || test -L ${shq(stageDir)}`)).code === 0)
        throw new Error("Could not remove the G2 native files.");
    },
  };
}

function toOctal(mode: number): string {
  return "0" + (mode & 0o777).toString(8).padStart(3, "0");
}
