// The N3 Screen Cast path: launch scripts fit the log-export handler, the bridge builds as an
// N3 executable, and --n3 refuses options that belong to a direct USB or network session.
import assert from "node:assert/strict";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { n3ScreencastScripts, n3Screencast } from "../src/n3screencast.ts";
import { buildN3ScreenSource, buildN3Screencast, findNdk } from "../src/build.ts";
import { rootTarget } from "../../core/src/targets.ts";
import { commands } from "../src/registry.ts";

test("N3 Screen Cast scripts use dji_services-safe paths and a short log-export command", () => {
  const { go, stop, conf } = n3ScreencastScripts();
  assert.equal(n3Screencast.vendor, "/vendor/tw-screencast");
  assert.equal(n3Screencast.screensrc, "/vendor/tw-screensrc");
  assert.equal(n3Screencast.stateDir, "/data/local/tmp/odji/screencast");
  assert.match(go, /\/vendor\/tw-screencast --listen=127\.0\.0\.1:47800/);
  assert.match(go, /setsid .* >"\$D\/out\.txt" 2>&1 <\/dev\/null &/);
  assert.match(go, /TG_RUN_DIR="\$D\/run" TG_CONFIG_FILE="\$D\/sc\.conf"/);
  assert.match(stop, /\/vendor\/tw-screencast --stop/);
  assert.equal(conf, "port=47800\ndiscovery=0\n");
  const target = rootTarget("zv300")!;
  const command = `${target.dedup_prefix ?? "foo;"}sh /data/local/tmp/odji/screencast/go.sh`;
  assert.ok(new TextEncoder().encode(command).length <= (target.string_max ?? 254));
});

test("the N3 bridge builds as an arm64 Android executable when the NDK is present", (t) => {
  const ndk = findNdk();
  if (!ndk) return t.skip("no Android NDK");
  const dir = mkdtempSync(join(tmpdir(), "tw-n3-screencast-"));
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = buildN3Screencast(process.cwd(), ndk, join(dir, "screencast_bridge"));
  const data = readFileSync(bin);
  assert.deepEqual([...data.subarray(0, 4)], [0x7f, 0x45, 0x4c, 0x46]);
  assert.ok(data.length > 10000);
  const src = buildN3ScreenSource(process.cwd(), ndk, join(dir, "tw-screensrc"));
  const srcData = readFileSync(src);
  assert.deepEqual([...srcData.subarray(0, 4)], [0x7f, 0x45, 0x4c, 0x46]);
  assert.ok(srcData.length > 1000);
});

test("tg screencast --n3 rejects direct-network flags before touching a device", async () => {
  await import("../src/commands.ts");
  const run = (flags: Record<string, string | true>, pos: string[] = []) =>
    commands.screencast!.run({ cmd: "screencast", pos, flags: new Map(Object.entries(flags)), json: false }, () => {});
  await assert.rejects(run({ n3: true, host: "127.0.0.1" }), /--n3 connects through ADB/);
  await assert.rejects(run({ n3: true, discover: true }), /--n3 connects through ADB/);
  await assert.rejects(run({ "n3": "yes" }), /--n3 takes no value/);
  await assert.rejects(run({ n3: true, serve: true, stop: true }), /not both/);
});
