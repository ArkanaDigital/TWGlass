import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { existsSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { test } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { G2_BUNDLE_PATHS } from "#core/g2analog.ts";
import { targets } from "#core/targets.ts";
import {
  g2BundleInstaller, stageDirFor, validateG2Bundle, type G2BundleEntry, type G2BundleManifest,
} from "#mods/analog/web/g2bundle.ts";
import { tmpDir } from "../../leftovers.ts";

const native = targets.zv900.analog.pigeonNative;
const identity = ["e3t_zv900", "zv900", native.incremental, "arm64-v8a", "28"];
const linux = { skip: process.platform !== "linux" && "needs a Linux shell and GNU stat" };

async function manifest() {
  const roles: Record<string, G2BundleEntry["role"]> = {
    [G2_BUNDLE_PATHS.receiver]: "receiver",
    [G2_BUNDLE_PATHS.hook]: "browser",
    [G2_BUNDLE_PATHS.pigeonAdb]: "device",
    [G2_BUNDLE_PATHS.pigeonIqTx]: "device",
    [G2_BUNDLE_PATHS.dieProbe]: "device",
    [G2_BUNDLE_PATHS.loader]: "device",
    [G2_BUNDLE_PATHS.hookLib]: "device",
    [G2_BUNDLE_PATHS.view]: "device",
    [G2_BUNDLE_PATHS.video0]: "device",
  };
  const bytes = new Map<string, Uint8Array>();
  const entries: G2BundleEntry[] = [];
  for (const [path, role] of Object.entries(roles)) {
    const data = new TextEncoder().encode(`g2-bundle:${path}`);
    bytes.set(path, data);
    entries.push({ path, role, mode: path === G2_BUNDLE_PATHS.hook ? 0o644 : 0o755, size: data.length, sha256: await sha256Hex(data) });
  }
  const value: G2BundleManifest = { format: 1, target: "zv900", incremental: native.incremental, version: "test", entries };
  return { manifest: value, bytes, manifestSha: await sha256Hex(new TextEncoder().encode(JSON.stringify(value))) };
}

test("G2 bundle validates every required role and rejects unsafe entries", async () => {
  const { manifest: m } = await manifest();
  assert.equal(validateG2Bundle(m).entries.length, 9);
  assert.throws(() => validateG2Bundle({ ...m, target: "zv300" }), /no compatible/);
  assert.throws(() => validateG2Bundle({ ...m, entries: m.entries.filter((e) => e.path !== G2_BUNDLE_PATHS.dieProbe) }), /lacks device/);
  assert.throws(() => validateG2Bundle({ ...m, entries: [...m.entries, m.entries[0]] }), /Invalid/);
  assert.throws(() => validateG2Bundle({ ...m, entries: [{ ...m.entries[0], path: "/abs" }] }), /Invalid/);
  assert.throws(() => validateG2Bundle({ ...m, entries: [{ ...m.entries[0], sha256: "x" }] }), /Invalid/);
});

test("G2 bundle installs verified device files, skips reupload and refuses active removal", linux, async t => {
  const dir = tmpDir("g2-bundle-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const { manifest: m, bytes, manifestSha } = await manifest();
  const stage = stageDirFor(manifestSha);
  const stageLocal = join(dir, `stage-${manifestSha.slice(0, 16)}`);
  const local = (s: string) => s.replace(/\/data\/local\/tmp\/twglass-g2-pigeon-([0-9a-f]+)/g,
    (_m, id: string) => join(dir, `stage-${id}`));
  const dev = {
    uploads: 0, inuse: false, tool: "flock",
    async sh(cmd: string) {
      if (cmd.startsWith("getprop ")) return { code: 0, out: identity.join("\r\n") + "\r\n" };
      if (cmd.startsWith("if command -v flock")) return { code: 0, out: dev.tool + "\n" };
      if (cmd.includes("for p in /proc/[0-9]*/exe")) return { code: 0, out: (dev.inuse ? "1" : "0") + "\n" };
      let script = local(cmd);
      if (dev.tool !== "flock") {
        script = script.replace("command -v flock", "false");
        script = (dev.tool === "busybox"
          ? 'busybox() { if [ "$1" = --list ]; then echo flock; else "$@"; fi; }\n'
          : "busybox() { return 1; }\n") + script;
      }
      const r = spawnSync("sh", ["-c", script], { encoding: "utf8", timeout: 5000 });
      assert.ifError(r.error);
      return { code: r.status ?? -1, out: r.stdout };
    },
    async push(path: string, data: Uint8Array, mode?: number) {
      assert.ok(path.startsWith(stage) && path.endsWith(".part"));
      assert.notEqual(mode, undefined);
      dev.uploads++;
      const target = local(path);
      mkdirSync(dirname(target), { recursive: true });
      writeFileSync(target, data, { mode: mode ?? 0o600, flag: "wx" });
    },
  };
  const installer = g2BundleInstaller(dev, m, manifestSha);
  assert.equal((await installer.status()).installed, false);
  let loads = 0;
  await installer.install(async (path) => { loads++; return bytes.get(path)!; });
  assert.equal(loads, 7);
  assert.equal(dev.uploads, 7);
  assert.equal((await installer.status()).installed, true);
  await installer.install(async () => { assert.fail("should not reload verified files"); });
  assert.equal(dev.uploads, 7);
  for (const e of m.entries.filter((x) => x.role === "device"))
    assert.ok(existsSync(local(installer.remote(e.path))));

  // Failed payload verification happens before any upload; existing bad files are never replaced.
  const changed = { ...m, entries: m.entries.map((e) => e.path === G2_BUNDLE_PATHS.pigeonAdb ? { ...e, size: e.size + 1 } : e) };
  const changedSha = await sha256Hex(new TextEncoder().encode(JSON.stringify(changed)));
  const bad = g2BundleInstaller({ ...dev, push: async () => {} }, changed, changedSha);
  await assert.rejects(bad.install(async (p) => bytes.get(p)!), /Checksum mismatch/);
  const viewPath = local(installer.remote(G2_BUNDLE_PATHS.view));
  writeFileSync(viewPath, "tampered");
  assert.equal(await installer.verifyAll(), false);
  await assert.rejects(installer.install(async () => bytes.get(G2_BUNDLE_PATHS.view)!), /existing G2 file/);

  dev.inuse = true;
  await assert.rejects(installer.remove(), /Stop any running/);
  assert.ok(existsSync(stageLocal));
  dev.inuse = false;
  writeFileSync(viewPath, bytes.get(G2_BUNDLE_PATHS.view)!);
  await installer.remove();
  assert.ok(!existsSync(stageLocal));
});

test("G2 bundle refuses non-19109 builds and non-busybox/absent locking tool", linux, async () => {
  const { manifest: m, manifestSha } = await manifest();
  const dev = {
    async sh(cmd: string) {
      if (cmd.startsWith("getprop ")) return { code: 0, out: ["e3t_zv900", "zv900", "19109", "arm64-v8a", "28"].join("\n") };
      if (cmd.startsWith("if command -v flock")) return { code: 0, out: "absent\n" };
      return { code: 0, out: "" };
    },
    async push() { assert.fail("unexpected upload"); },
  };
  const installer = g2BundleInstaller(dev, m, manifestSha);
  await assert.rejects(installer.install(async () => new Uint8Array()), /flock/);
  const wrong = {
    async sh(cmd: string) {
      if (cmd.startsWith("getprop ")) return { code: 0, out: ["e3t_zv900", "zv900", "19108", "arm64-v8a", "28"].join("\n") };
      if (cmd.startsWith("if command -v flock")) return { code: 0, out: "flock\n" };
      return { code: 0, out: "" };
    },
    async push() { assert.fail("unexpected upload"); },
  };
  await assert.rejects(g2BundleInstaller(wrong, m, manifestSha).install(async () => new Uint8Array()), /Android build 19109/);
  assert.throws(() => stageDirFor("bad"), /Invalid G2 bundle digest/);
});
