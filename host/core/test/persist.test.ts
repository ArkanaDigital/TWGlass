// The N3's boot ADB: the saved command the stock reader runs, the script it points at,
// and the install/removal through the log-export handler (simulated by running the same
// shell line the handler would, with the device paths mapped into a temp root).
import assert from "node:assert/strict";
import { mkdirSync, readFileSync, symlinkSync } from "node:fs";
import { mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { bootScript, installPersist, persistState, removePersist, savedCommand, triggerFiles } from "../src/persist.ts";
import { device } from "../src/contract.ts";
import { rootTarget } from "../src/targets.ts";
import type { RootReply } from "../src/blackbox.ts";
import { FakeGoggles } from "./fake.ts";

const root = rootTarget("zv300")!;

function goggles(): FakeGoggles {
  const dir = mkdtempSync(join(tmpdir(), "tg-persist-"));
  mkdirSync(join(dir, "system/bin"), { recursive: true });
  symlinkSync("/bin/sh", join(dir, "system/bin/sh"));
  return new FakeGoggles(dir);
}
/** The handler: run the command line as root would, exit code as the reply. */
const handler = (dev: FakeGoggles) => async (cmd: string): Promise<RootReply> => ((await dev.sh(cmd)).code === 0 ? "ran" : "failed");
const opts = (dev: FakeGoggles) => ({ dev, run: handler(dev), log: () => {} });

test("the saved command runs the script from the cache trigger dir and carries the marker", () => {
  const cmd = savedCommand(root);
  assert.equal(cmd, "/system/bin/sh /cache/upgrade_test/persist.sh # upgrade_test");
  assert.ok(!cmd.includes("\n"));
});

test("the tag names the block's length, and the block holds only the command", () => {
  const { block, tag } = triggerFiles(root);
  const text = new TextDecoder().decode(block);
  assert.equal(text, savedCommand(root));
  assert.ok(text.includes(device.init.payload_marker));
  assert.ok(block.length < device.limits.boot_block_max);
  assert.equal(new TextDecoder().decode(tag), `upgrade_tag:${device.init.cache_tag_key}\nvalue:0x${block.length.toString(16)}\n`);
});

test("the boot script re-arms the trigger and sets the ADB configuration", () => {
  const s = bootScript(root);
  assert.ok(s.startsWith("#!/system/bin/sh"));
  assert.ok(s.includes(device.paths.cache_dir + "/" + device.files.cache_block));
  assert.ok(s.includes(device.paths.cache_dir + "/" + device.files.cache_tag));
  assert.ok(s.includes("setprop service.adb.root 1"));
  assert.ok(s.includes(root.adb_config));
  assert.ok(s.includes(root.log!));
  for (const p of ["/vendor", "/system/bin/dji", "/system/lib64"]) assert.ok(!s.includes(` > ${p}`), `no write to ${p}`);
});

test("install stages three files, copies them into the trigger dir, and reports the state", async () => {
  const dev = goggles();
  const state = await installPersist(opts(dev), root);
  assert.equal(state.script, true);
  assert.equal(state.trigger, true);
  assert.equal(state.foreign, false);
  assert.equal(readFileSync(join(dev.root, device.paths.cache_dir, root.script!), "utf8"), bootScript(root));
  assert.equal(readFileSync(join(dev.root, device.paths.cache_dir, device.files.cache_block), "utf8"), savedCommand(root));
});

test("removal deletes our three files and leaves the state empty", async () => {
  const dev = goggles();
  await installPersist(opts(dev), root);
  const after = await removePersist(opts(dev), root);
  assert.deepEqual({ script: after.script, trigger: after.trigger }, { script: false, trigger: false });
});

test("a saved command that is not ours is left alone on removal", async () => {
  const dev = goggles();
  await installPersist(opts(dev), root);
  const block = join(dev.root, device.paths.cache_dir, device.files.cache_block);
  const tag = join(dev.root, device.paths.cache_dir, device.files.cache_tag);
  const foreign = "upgrade_test -t loop --count 3; : upgrade_test";
  (await import("node:fs")).writeFileSync(block, foreign);
  (await import("node:fs")).writeFileSync(tag, `upgrade_tag:${device.init.cache_tag_key}\nvalue:0x${foreign.length.toString(16)}\n`);
  const after = await removePersist(opts(dev), root);
  assert.equal(after.foreign, true);
  assert.equal(readFileSync(block, "utf8"), foreign, "the other saved command is still there");
  assert.equal(after.script, false, "our script is gone");
});

test("an unreadable state is not mistaken for installable", async () => {
  const dev = goggles();
  const state = await persistState(dev, root);
  assert.deepEqual({ script: state.script, trigger: state.trigger }, { script: false, trigger: false });
});
