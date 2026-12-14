import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { readdirSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { targets } from "#core/targets.ts";
import { sha256Hex } from "#core/bundle.ts";
import { n3Decoder } from "../web/n3install.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";
import { decodedField, pattern, verifyPattern, type Format } from "../web/decoder.ts";

const { test, before, after } = linuxC;
const dir = tmpDir("tw-n3-");
const bin = join(dir, "decoder");
const { rate, captureMs } = targets.zv300.analog.decoder;

before(() => {
  ccSanitized(bin, "mods/analog/n3/decoder.c", ["-std=gnu11", "-O3", "-Wall", "-Wextra",
    `-DN3_RATE=${rate}`, `-DN3_CAPTURE_MS=${captureMs}`, "mods/analog/view/fm_cvbs_demod.c", "-lm"]);
});
after(() => rmSync(dir, { recursive: true, force: true }));

function run(input: Uint8Array, format: Format = "phase8") {
  const r = spawnSync(bin, [format], { input });
  assert.equal(r.status, 0, r.stderr?.toString());
  return decodedField(r.stdout);
}

for (const pal of [false, true]) {
  test(`standalone N3 decoder: ${pal ? "PAL" : "NTSC"} from phase and signed I/Q`, () => {
    const ph = pattern(pal);
    verifyPattern(run(ph), pal);
    const sine = Int16Array.from({ length: 256 }, (_, i) => Math.round(12000 * Math.sin(i * Math.PI / 128)));
    const iq = new Int16Array(ph.length * 2);
    for (let i = 0; i < ph.length; i++) {
      iq[i * 2] = sine[(ph[i] + 64) & 255];
      iq[i * 2 + 1] = sine[ph[i]];
    }
    verifyPattern(run(new Uint8Array(iq.buffer), "cs16"), pal);
  });
}

test("N3 never reports a picture from a carrier, a lost signal or a partial window", () => {
  const ph = pattern(true);
  ph.fill(0, ph.length / 2);
  assert.throws(() => run(ph), /No stable/);
  assert.throws(() => run(ph.fill(0)), /No stable/);
  const r = spawnSync(bin, ["phase8"], { input: ph.subarray(1) });
  assert.equal(r.status, 3);
  assert.equal(r.stdout.length, 0);
  assert.throws(() => decodedField(Buffer.from("NTSC")), /Incomplete/);
});

test("install, verify, decode and remove in an isolated shell without a receiver", async () => {
  const binary = readFileSync(bin), sha = await sha256Hex(binary);
  const prefix = targets.zv300.analog.decoder.prefix;
  const local = (s: string) => s.replaceAll(prefix, join(dir, "tw-"));
  let corrupt = false, uploads = 0;
  const decoder = n3Decoder({
    async sh(cmd) {
      if (cmd === "getprop ro.product.cpu.abi") return { code: 0, out: "arm64-v8a" };
      if (cmd.startsWith("getprop")) return { code: 0, out: "e3t_zv300\nzv300\n29024" };
      const r = spawnSync("sh", ["-c", local(cmd)], { encoding: "utf8" });
      return { code: r.status ?? -1, out: r.stdout };
    },
    async push(path, data, mode) {
      assert.ok(path.startsWith(prefix));
      uploads++;
      writeFileSync(local(path), corrupt ? data.subarray(0, 4) : data, { mode, flag: "wx" });
    },
    async exchange(cmd, input) {
      const r = spawnSync("sh", ["-c", local(cmd)], { input });
      if (r.status) throw new Error("Verification failed");
      return r.stdout;
    },
  }, sha);
  assert.equal(await decoder.present(), false);
  corrupt = true;
  await assert.rejects(decoder.install(binary), /Verification failed/);
  assert.deepEqual(readdirSync(dir), ["decoder"]);
  corrupt = false;
  verifyPattern(await decoder.install(binary), true);
  assert.equal(await decoder.present(), true);
  verifyPattern(await decoder.install(binary), true);
  assert.equal(uploads, 2);
  verifyPattern(await decoder.decode("phase8", pattern(false)), false);
  await decoder.remove();
  assert.deepEqual(readdirSync(dir), ["decoder"]);
  symlinkSync(bin, local(prefix + sha));
  await assert.rejects(decoder.install(binary), /No file was replaced/);
  await assert.rejects(decoder.remove(), /removal/);
  assert.equal(uploads, 2);
});
