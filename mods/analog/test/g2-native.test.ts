import assert from "node:assert/strict";
import { test } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { G2_BUNDLE_PATHS } from "#core/g2analog.ts";
import { targets } from "#core/targets.ts";
import {
  stageDirFor, validateG2Bundle, type G2BundleEntry, type G2BundleManifest,
} from "../web/g2bundle.ts";
import {
  bringupPigeonRadio, cleanupG2State, nativeContext, pullStockPigeonImages,
  restorePigeonRadio, startG2Display, startPigeonProducer, stopG2Display, stopPigeonProducer,
  type G2NativeContext,
} from "../web/g2native.ts";

const native = targets.zv900.analog.pigeonNative;

async function manifestFixture() {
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
  const entries: G2BundleEntry[] = [];
  const data = new Map<string, Uint8Array>();
  for (const [path, role] of Object.entries(roles)) {
    const bytes = new TextEncoder().encode(`fixture:${path}`);
    data.set(path, bytes);
    entries.push({
      path, role, mode: path === G2_BUNDLE_PATHS.hook ? 0o644 : 0o755,
      size: bytes.length, sha256: await sha256Hex(bytes),
    });
  }
  const manifest: G2BundleManifest = {
    format: 1, target: "zv900", incremental: native.incremental, version: "test", entries,
  };
  const manifestSha = await sha256Hex(new TextEncoder().encode(JSON.stringify(manifest)));
  return { manifest, manifestSha, data };
}

class FakeG2 {
  files = new Map<string, { data: Uint8Array; sha: string; mode: number }>();
  state = { agent: "1", usb: "pigeon" as "bootrom" | "lk" | "pigeon" | "none", display: false };
  partitions: string[] = [];
  producer = "";
  startCommands: string[] = [];
  displayLaunches: string[] = [];
  restorePulses = 0;
  failBrload = false;
  failFastboot: string | null = null;
  bootareaWrong = false;
  stockPullOverride: Record<string, Uint8Array> = {};

  async put(path: string, data: Uint8Array, mode = 0o644) {
    const sha = await sha256Hex(data);
    this.files.set(path, { data, sha, mode });
    return sha;
  }

  private usbNodes() {
    if (this.state.usb === "bootrom") return `${native.usbRoot}/001/010\n`;
    if (this.state.usb === "lk") return `${native.usbRoot}/001/011\n`;
    if (this.state.usb === "pigeon") return `${native.usbRoot}/002/123\n`;
    return "";
  }

  private async checkShas(cmd: string): Promise<boolean> {
    const re = /test "\$\(sha256sum < '([^']+)' \| cut -c1-64\)" = '([0-9a-f]{64})'/g;
    let found = false;
    for (const m of cmd.matchAll(re)) {
      found = true;
      const file = this.files.get(m[1]);
      if (!file || file.sha !== m[2]) return false;
    }
    return found;
  }

  async sh(cmd: string): Promise<{ out: string; code: number }> {
    if (cmd.startsWith("getprop ")) {
      return { out: "e3t_zv900\nzv900\n19109\narm64-v8a\n28\n", code: 0 };
    }
    if (cmd.startsWith("if command -v flock")) return { out: "flock\n", code: 0 };
    const statCheck = /^test -f '([^']+)' && test ! -L '([^']+)' && test "\$\(stat -c %h '([^']+)'\)" = 1 && test "\$\(sha256sum < '([^']+)' \| cut -c1-64\)" = '([0-9a-f]{64})'$/.exec(cmd);
    if (statCheck) {
      const file = this.files.get(statCheck[1]);
      return { out: "", code: file && file.sha === statCheck[5] ? 0 : 1 };
    }
    const bareVerify = /^test -f '([^']+)' && test ! -L '([^']+)' && test "\$\(sha256sum < '([^']+)' \| cut -c1-64\)" = '([0-9a-f]{64})'$/.exec(cmd);
    if (bareVerify) {
      const file = this.files.get(bareVerify[1]);
      return { out: "", code: file && file.sha === bareVerify[4] ? 0 : 1 };
    }
    if (cmd.includes("sha256sum <") && cmd.includes("bootarea.img")) {
      const want = this.bootareaWrong ? "0".repeat(64) : native.images.bootarea.sha256;
      return { out: want + "\n", code: 0 };
    }
    if (cmd.startsWith("for d in /sys/bus/usb/devices/*; do")) return { out: this.usbNodes(), code: 0 };
    if (cmd.includes("echo out > '/sys/class/gpio/gpio0/direction'")) {
      if (this.state.agent === "0") { this.state.usb = "bootrom"; }
      else { this.state.usb = "pigeon"; this.restorePulses++; }
      return { out: "", code: 0 };
    }
    const prop = /^setprop 'dji\.sdrs_agent_service' '?([01])'?$/.exec(cmd);
    if (prop) { this.state.agent = prop[1]; return { out: "", code: 0 }; }
    if (cmd.startsWith("DIE_PROBE_ALLOW_SEND=1 ")) {
      if (cmd.includes(" brload ")) {
        if (this.failBrload) return { out: "brload failed\n", code: 1 };
        assert.equal(this.state.usb, "bootrom");
        this.state.usb = "lk";
        return { out: "brload OK\n", code: 0 };
      }
      if (cmd.endsWith(" fbgetvar")) {
        assert.equal(this.state.usb, "lk");
        return { out: "OKAY\n", code: 0 };
      }
      assert.fail(`unexpected die_probe command: ${cmd}`);
    }
    const fastboot = /^'\/system\/bin\/fastboot' flash '([^']+)' '([^']+)'$/.exec(cmd);
    if (fastboot) {
      const [, part, path] = fastboot;
      assert.ok(!native.partitions.forbidden.includes(part), `forbidden partition ${part}`);
      assert.ok(this.files.has(path) || path.startsWith("/cali/"), `missing image ${path}`);
      this.partitions.push(part);
      if (part === native.partitions.normal) {
        this.state.usb = "pigeon";
        return { out: "booting\n", code: 1 };
      }
      if (this.failFastboot === part) return { out: "FAIL\n", code: 1 };
      return { out: "OKAY\n", code: 0 };
    }
    if (cmd.startsWith("umask 022; mkdir -p ") && !cmd.includes("cp ")) return { out: "", code: 0 };
    const exists = /^test -f '([^']+)' && test ! -L '([^']+)'$/.exec(cmd);
    if (exists) return { out: "", code: this.files.has(exists[1]) ? 0 : 1 };
    if (cmd.startsWith("umask 022; mkdir -p ") && cmd.includes("cp ")) {
      for (const m of cmd.matchAll(/cp '([^']+)' '([^']+)'/g)) {
        const src = this.files.get(m[1]);
        assert.ok(src, `missing copy source ${m[1]}`);
        this.files.set(m[2], { ...src });
      }
      // The test checks the destination hashes at the end of the command.
      const tail = cmd.slice(cmd.indexOf("test \"$(sha256sum"));
      return { out: "", code: await this.checkShas(tail) ? 0 : 1 };
    }
    if (cmd.startsWith("rm -f ") && (cmd.includes("mods.list") || cmd.includes("g2-fullscreen"))) {
      return { out: "", code: 0 };
    }
    if (cmd.includes("setsid env LD_PRELOAD=")) {
      this.displayLaunches.push(cmd);
      this.state.display = true;
      return { out: "", code: 0 };
    }
    if (cmd.startsWith("stop 'dji_glasses'") || cmd.includes("start 'dji_glasses'")) {
      this.state.display = false;
      return { out: "", code: 0 };
    }
    if (cmd.startsWith("rm -f ") && cmd.includes("pigeon_nf.req")) return { out: "", code: 0 };
    const pigeon = /^'([^']+pigeon_adb)' '([^']+)' '(.*)'$/s.exec(cmd);
    if (pigeon) {
      this.startCommands.push(pigeon[3]);
      const inner = pigeon[3];
      if (inner.includes("printf %s ")) {
        const m = /^printf %s (\S+) >> \/tmp\/tx\.b64$/.exec(inner);
        assert.ok(m, inner);
        this.producer += m[1];
      }
      if (inner.includes("busybox base64 -d")) this.startCommands.push("START:" + inner);
      return { out: "", code: 0 };
    }
    if (cmd.startsWith("test -f '") && cmd.includes("'/sys/")) return { out: "", code: 1 };
    assert.fail(`unexpected shell command: ${cmd}`);
  }

  async push(path: string, data: Uint8Array, mode?: number) {
    await this.put(path, data, mode);
  }

  async pull(path: string) {
    if (this.stockPullOverride[path]) return this.stockPullOverride[path];
    const file = this.files.get(path);
    if (file) return file.data;
    if (path.endsWith(native.images.bootarea.file)) return new TextEncoder().encode("bootarea");
    throw new Error(`missing pulled file ${path}`);
  }
}

async function preparedContext() {
  const { manifest, manifestSha, data } = await manifestFixture();
  const stageDir = stageDirFor(manifestSha);
  const fake = new FakeG2();
  for (const [path, bytes] of data) await fake.put(`${stageDir}/${path}`, bytes);
  const patched = {
    normal: new TextEncoder().encode("patched:normal"),
    cp: new TextEncoder().encode("patched:cp"),
    info: new TextEncoder().encode("patched:info"),
  };
  for (const kind of ["normal", "cp", "info"] as const)
    await fake.put(`${stageDir}/${native.patched[kind]}`, patched[kind], 0o600);
  const ctx: G2NativeContext = nativeContext(fake as unknown as Parameters<typeof nativeContext>[0], manifest, stageDir);
  return { ctx, fake, manifest, manifestSha, stageDir, data, patched };
}

test("G2 manifest validation requires every native role and safe paths", async () => {
  const { manifest } = await manifestFixture();
  assert.equal(validateG2Bundle(manifest).entries.length, 9);
  const withoutHook = { ...manifest, entries: manifest.entries.filter((e) => e.path !== G2_BUNDLE_PATHS.hook) };
  assert.throws(() => validateG2Bundle(withoutHook), /lacks browser/);
  const traversal = { ...manifest, entries: manifest.entries.map((e) => e.path === G2_BUNDLE_PATHS.view ? { ...e, path: "../view.so" } : e) };
  assert.throws(() => validateG2Bundle(traversal), /Invalid/);
});

test("G2 refuses unsupported stock images before any write", async () => {
  const { ctx, fake } = await preparedContext();
  const path = `${native.vendorDir}/${native.images.normal.file}`;
  fake.stockPullOverride[path] = new Uint8Array([1, 2, 3]);
  await assert.rejects(pullStockPigeonImages(ctx), /Unsupported Pigeon normal\.img/);
});

test("G2 bringup stages only the allowed volatile partitions and restores stock on failure", async () => {
  const { ctx, fake, patched } = await preparedContext();
  const node = await bringupPigeonRadio(ctx, patched);
  assert.equal(node, `${native.usbRoot}/002/123`);
  assert.deepEqual(fake.partitions, [
    native.partitions.info, native.partitions.rta7, native.partitions.rf,
    native.partitions.amt, native.partitions.package, native.partitions.normal,
  ]);
  assert.equal(fake.state.agent, "1");
  assert.equal(fake.state.usb, "pigeon");

  const { ctx: ctx2, fake: fake2, patched: p2 } = await preparedContext();
  fake2.failBrload = true;
  await assert.rejects(bringupPigeonRadio(ctx2, p2), /brload failed/);
  assert.equal(fake2.state.agent, "1");
  assert.equal(fake2.state.usb, "pigeon");
  assert.deepEqual(fake2.partitions, []);

  const { ctx: ctx3, fake: fake3, patched: p3 } = await preparedContext();
  fake3.bootareaWrong = true;
  await assert.rejects(bringupPigeonRadio(ctx3, p3), /Unsupported Pigeon bootarea/);
  assert.equal(fake3.partitions.length, 0);
});

test("G2 producer transfers the verified binary in chunks and supports mono", async () => {
  const { ctx, fake, stageDir } = await preparedContext();
  const node = `${native.usbRoot}/002/123`;
  await startPigeonProducer(ctx, node, "mono");
  const raw = fake.files.get(`${stageDir}/${G2_BUNDLE_PATHS.pigeonIqTx}`)!.data;
  const expectedB64 = Buffer.from(raw).toString("base64");
  assert.equal(fake.producer, expectedB64);
  assert.ok(fake.startCommands.some((c) => c.startsWith("START:") && c.includes("pigeon_iq_tx") && c.includes(" 7m ")));
  await stopPigeonProducer(ctx, node);
  assert.ok(fake.startCommands.some((c) => c.includes("touch /tmp/pigeon_stop")));
});

test("G2 display copies only the chosen route mods and launches the preload UI", async () => {
  const { ctx, fake, stageDir } = await preparedContext();
  await startG2Display(ctx, "sdr-view");
  const modsDir = `${stageDir}/display/${native.display.modsPrefix}sdr-view`;
  assert.ok(fake.files.has(`${modsDir}/mod_display_hook.so`));
  assert.ok(fake.files.has(`${modsDir}/mod_sdr_view.so`));
  assert.ok(!fake.files.has(`${modsDir}/mod_g2_video0.so`));
  assert.ok(fake.displayLaunches.length === 1);
  assert.ok(fake.displayLaunches[0].includes(`ODJI_MODS_DIR='${modsDir}'`));
  assert.ok(fake.displayLaunches[0].includes(`${stageDir}/${G2_BUNDLE_PATHS.loader}`));
  await stopG2Display(ctx);
  assert.equal(fake.state.display, false);

  const { ctx: ctx2, fake: fake2, stageDir: dir2 } = await preparedContext();
  await startG2Display(ctx2, "video0");
  const modsDir2 = `${dir2}/display/${native.display.modsPrefix}video0`;
  assert.ok(fake2.files.has(`${modsDir2}/mod_g2_video0.so`));
  assert.ok(!fake2.files.has(`${modsDir2}/mod_sdr_view.so`));
});

test("G2 restore returns the stock radio through the agent and GPIO reset", async () => {
  const { ctx, fake } = await preparedContext();
  fake.state.agent = "0";
  fake.state.usb = "none";
  const node = await restorePigeonRadio(ctx);
  assert.equal(node, `${native.usbRoot}/002/123`);
  assert.equal(fake.state.agent, "1");
  assert.equal(fake.restorePulses, 1);
  await cleanupG2State(ctx);
});
