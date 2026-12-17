import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { once } from "node:events";
import { existsSync, linkSync, readdirSync, readFileSync, rmSync, statSync, symlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { test, type TestContext } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { targets } from "#core/targets.ts";
import { g2Installer, radioInputs, type G2Command } from "#mods/analog/web/g2install.ts";
import { previewFields } from "#mods/analog/web/decoder.ts";
import { tmpDir } from "../../leftovers.ts";

const { receiver, rates, pigeon } = targets.zv900.analog;
const identity = ["e3t_zv900", "zv900", "19109", receiver.abi, String(receiver.minSdk)];
const binary = Buffer.from(`#!/bin/sh
case "$1" in
  bench)
    ${rates.map(rate => `echo SYNTHETIC rate=${rate} PAL=44 decode_ms=100 input_ms=1000`).join("\n    ")}
    ;;
  screen) echo playing; read -r stop ;;
  *) echo "$*" ;;
esac
`);
const sha = await sha256Hex(binary);
const linux = { skip: process.platform !== "linux" && "needs a Linux shell and flock" };

test("G2 accepts only bounded radio capabilities and distinguishes multiple USB candidates", () => {
  const info = "PIGEON=MULTIPLE SDR=READY RATE=15360000 RF=5725-5850";
  assert.deepEqual(radioInputs(info), { pigeon: false, ambiguous: true, sdr: true, rate: 15360000, min: 5725, max: 5850 });
  for (const bad of ["", info + " trailing", info.replace("5725", "4800"), info.replace("5850", "5470"),
    info.replace("READY", "UNSUPPORTED"), info.replace("15360000", "1")])
    assert.throws(() => radioInputs(bad));
});

test("G2 never reports a clean stop after a lost connection, failed display or unconfirmed RF restore", async () => {
  const run = async (text: string) => {
    const chunks = async function*() { for (const s of text) yield Buffer.from(s); };
    const fields = [];
    for await (const field of previewFields(chunks(), "G2")) fields.push(field);
    return fields;
  };
  assert.deepEqual(await run("NONEDONE"), [null]);
  await assert.rejects(run("NONE"), /without confirmation/);
  await assert.rejects(run("NONEHAL!"), /display unavailable/);
  await assert.rejects(run("REST"), /restore/);
  await assert.rejects(run("TUNE"), /frequency/);
  await assert.rejects(run("NTSCbroken"), /Incomplete/);
});

test("G2 refuses mismatched models, ABI, API level and incomplete replies before file access", async () => {
  for (const id of [
    [], identity.slice(0, 4), [...identity, "extra"], ["zv900a", ...identity.slice(1)],
    ["", ...identity.slice(1)], ["zv900", "zv300", ...identity.slice(2)], [...identity.slice(0, 2), "", ...identity.slice(3)],
    [...identity.slice(0, 3), "armeabi-v7a", "29"], [...identity.slice(0, 4), String(receiver.minSdk - 1)],
    [...identity.slice(0, 4), "29.5"],
  ]) {
    const g2 = g2Installer({
      async sh(cmd) {
        assert.ok(cmd.split(" && ").every(c => /^getprop [a-z.]+$/.test(c)));
        return { code: 0, out: id.join("\r\n") };
      },
      async push() { assert.fail("unexpected file write"); },
    }, sha);
    for (const op of [g2.status, () => g2.install(binary), () => g2.command(["radio"]), g2.remove])
      await assert.rejects(op(), /identity|API/);
  }
});

test("G2 rejects stale payloads and invalid receiver arguments before USB access", async () => {
  const dev = { async sh() { return assert.fail("unexpected query"); }, async push() { assert.fail("unexpected upload"); } };
  assert.throws(() => g2Installer(dev, "bad"), /No G2/);
  const g2 = g2Installer(dev, sha);
  await assert.rejects(g2.install(binary.subarray(1)), /checksum/);
  const [min, max] = pigeon.frequencyMHz;
  for (const args of [
    [], ["bench"], ["console", "--tune", "5804"], ["radio", "--7m68"], ["screen-test", "--pigeon", "auto"], ["preview", "--7m68"],
    ["screen", "--pigeon", "/dev/null"], ["preview", "--pigeon", "auto", "--tune", "5804"],
    ["screen", "--tune", String(min - 1)], ["preview", "--tune", String(max + 1)],
    ["preview", "--tune", "5804;echo"], ["screen", "--tune", "5804", "--7m68"],
  ]) await assert.rejects(g2.command(args as unknown as G2Command), /Unsupported/);
});

function fixture(t: TestContext) {
  const dir = tmpDir("g2-install-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const local = (s: string) => s.replaceAll(receiver.prefix, join(dir, "receiver-"));
  const file = local(receiver.prefix + sha);
  const dev = {
    corrupt: false, collide: false, shortBench: false, uploads: 0, tool: "flock",
    async sh(cmd: string) {
      if (cmd.startsWith("getprop")) return { code: 0, out: identity.join("\r\n") + "\r\n" };
      let script = local(cmd);
      if (this.tool !== "flock") {
        script = script.replace("command -v flock", "false");
        script = (this.tool === "busybox"
          ? 'busybox() { if [ "$1" = --list ]; then echo flock; else "$@"; fi; }\n'
          : "busybox() { return 1; }\n") + script;
      }
      const r = spawnSync("sh", ["-c", script], { encoding: "utf8", timeout: 5000 });
      assert.ifError(r.error);
      const out = this.shortBench && cmd.includes(" bench") ? r.stdout.split("\n")[0] : r.stdout;
      return { code: r.status ?? -1, out };
    },
    async push(path: string, data: Uint8Array, mode?: number) {
      assert.ok(path.startsWith(receiver.prefix) && path.endsWith(".part"));
      assert.equal(mode, 0o600);
      this.uploads++;
      writeFileSync(local(path), this.corrupt ? data.subarray(1) : data, { mode, flag: "wx" });
      if (this.collide) writeFileSync(file, "other install", { flag: "wx" });
    },
  };
  return { dev, local, file, dir, g2: g2Installer(dev, sha) };
}

test("G2 checks the transfer and all three bench rates before publishing, without replacing another file", linux, async t => {
  const { dev, dir, file, g2 } = fixture(t);
  assert.deepEqual(await g2.status(), { installed: false, incremental: identity[2] });
  await assert.rejects(g2.command(["radio"]), /Install/);
  dev.tool = "absent";
  await assert.rejects(g2.install(binary), /BusyBox/);
  assert.equal(dev.uploads, 0);
  dev.tool = "flock";
  dev.corrupt = true;
  await assert.rejects(g2.install(binary), /verification/);
  assert.deepEqual(readdirSync(dir), []);
  dev.corrupt = false;
  dev.shortBench = true;
  await assert.rejects(g2.install(binary), /video test/);
  assert.deepEqual(readdirSync(dir), []);
  dev.shortBench = false;
  dev.collide = true;
  await assert.rejects(g2.install(binary), /confirm/);
  assert.equal(readFileSync(file, "utf8"), "other install");
  assert.equal(readdirSync(dir).length, 1);
  rmSync(file);
  const other = join(dir, "other");
  writeFileSync(other, binary, { mode: 0o700 });
  for (const link of [symlinkSync, linkSync]) {
    link(other, file);
    await assert.rejects(g2.install(binary), /verify/);
    await assert.rejects(g2.remove(), /verify/);
    assert.ok(existsSync(file));
    rmSync(file);
  }
});

test("G2 verifies commands at execution, supports BusyBox and keeps an active receiver linked", linux, async t => {
  const { dev, local, file, g2 } = fixture(t);
  dev.tool = "busybox";
  await g2.install(binary);
  await g2.install(binary);
  assert.equal(dev.uploads, 1);
  assert.equal(statSync(file).mode & 0o777, 0o700);
  assert.equal((await g2.status()).installed, true);
  for (const args of [
    ["radio"], ["screen-test"], ["pattern"], ["console"], ["preview"], ["display"], ["display", "--pigeon", "auto"],
    ["display", "--pigeon", "auto", "--7m68"], ["preview", "--pigeon", "auto"],
    ["preview", "--pigeon", "auto", "--7m68"], ["preview", "--tune", String(pigeon.frequencyMHz[0])],
  ] as const) assert.deepEqual(await dev.sh(await g2.command(args)), { code: 0, out: args.join(" ") + "\n" });
  await g2.remove();
  assert.ok(!existsSync(file));

  dev.tool = "flock";
  await g2.install(binary);
  const child = spawn("sh", ["-c", local(await g2.command(["screen"]))], { timeout: 5000 });
  const closed = once(child, "close");
  try {
    const [output] = await Promise.race([once(child.stdout, "data"), closed]);
    assert.equal(String(output), "playing\n");
    await assert.rejects(g2.remove(), /Stop any running session/);
    assert.ok(existsSync(file));
  } finally {
    child.stdin.end("stop\n");
    await closed;
  }
  const command = await g2.command(["radio"]);
  writeFileSync(file, "#!/bin/sh\necho wrong\n");
  assert.notEqual((await dev.sh(command)).code, 0);
  await assert.rejects(g2.remove(), /verify/);
  writeFileSync(file, binary);
  await g2.remove();
  assert.ok(!existsSync(file));
});

test("G2 leaves a manually started executable in place until it exits", linux, async t => {
  const { dev, local } = fixture(t);
  // A renamed multicall sleep can exit immediately. Keep this exact inode
  // running until the test closes stdin, without taking the installer's lock.
  const exe = readFileSync("/bin/sh");
  const digest = await sha256Hex(exe);
  const file = local(receiver.prefix + digest);
  writeFileSync(file, exe, { mode: 0o700 });
  const g2 = g2Installer(dev, digest);
  const child = spawn(file, ["-c", "echo ready; read -r stop"], { argv0: "sh", timeout: 10000 });
  const closed = once(child, "close");
  try {
    const [output] = await Promise.race([once(child.stdout, "data"), closed]);
    assert.equal(String(output), "ready\n");
    await assert.rejects(g2.remove(), /Stop any running session/);
    assert.ok(existsSync(file));
  } finally {
    child.stdin.end("stop\n");
    await closed;
  }
  await g2.remove();
  assert.ok(!existsSync(file));
});
