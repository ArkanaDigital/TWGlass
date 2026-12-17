import assert from "node:assert/strict";
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { once } from "node:events";
import { existsSync, readFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { hdZeroArchive, n3HDZeroSources } from "../../../host/cli/src/hdzero.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

const card = process.env.HDZ_TEST_540P60;
linuxC.test("N3 decodes single-antenna IQ44 through the host Sparrow2 Q15 reference and S2SYM pipe", {
  skip: card ? false : "set HDZ_TEST_540P60 to a generated 15.36 MS/s CS16 test card (at least 205 ms)",
}, async t => {
  assert.ok(card && existsSync(card), "missing synthetic test card");
  assert.ok(existsSync(hdZeroArchive), "needs the cached receiver archive");
  const tmp = tmpDir("tg-hdz-s2-ref-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const src = await n3HDZeroSources(fileURLToPath(new URL("..", import.meta.url)), tmp);
  const cc = spawnSync("clang", ["--version"]).status === 0 ? "clang" : "cc";
  const mod = join(tmp, "hdzero"), view = join(mod, "view");
  const ref = join(tmp, "ref"), bin = join(tmp, "decode"), video = join(tmp, "shm");
  const flags = ["-O2", "-std=gnu11"];
  execFileSync(cc, [...flags, "-fno-strict-aliasing", "-I", view, "-I", join(mod, "hook/s2"),
    join(mod, "test/n3-s2-ref.c"), join(view, "hdz_fft.c"), join(view, "hdz_resample.c"), "-lm", "-o", ref]);
  execFileSync(cc, [...flags, ...src.filter(s => !s.startsWith("-DN3_ANALOG_VIDEO=")),
    "-DN3_ANALOG_VIDEO=" + JSON.stringify(video), "-pthread", "-lm", "-o", bin]);

  const iqp = join(tmp, "card.iqp");
  const wire = execFileSync(ref, [card, iqp], { maxBuffer: 2 * 1024 * 1024, timeout: 5000 });
  const packet = 480, batch = 16 * packet; // Sixteen symbols fit one N3 transfer slot.
  assert.ok(wire.length > 3000 * packet && wire.length % packet === 0);
  for (let i = 0; i < wire.length; i += packet) {
    assert.equal(wire.readUInt16LE(i), 0x5348);
    assert.equal(wire[i + 3] & 2, 0); // Single antenna.
    assert.equal(wire.readUInt32LE(i + 4), i / packet + 8);
  }

  async function replay(skip: number) {
    const output = join(tmp, "picture-" + skip);
    const child = spawn(bin, ["narrow", "s2sym", "17000000", "-", output, "--panel"], { timeout: 5000 });
    const closed = once(child, "close");
    let stdout = "", stderr = "";
    child.stdout.setEncoding("utf8").on("data", chunk => { stdout += chunk; });
    child.stderr.setEncoding("utf8").on("data", chunk => { stderr += chunk; });
    for (let i = 0; i < wire.length; i += batch) {
      if (i === skip * batch) continue;
      if (!child.stdin.write(wire.subarray(i, i + batch))) await once(child.stdin, "drain");
    }
    child.stdin.end();
    assert.equal((await closed)[0], 0, stderr);
    const r = JSON.parse(stdout);
    t.diagnostic(stdout.trim());
    assert.deepEqual([r.mode, r.width, r.height, r.locked], ["540p60", 720, 536, true]);
    assert.equal(r.packets, wire.length / packet - (skip < 0 ? 0 : 16));
    assert.equal(r.gaps, skip < 0 ? 0 : 1);
    assert.equal(r.resets, r.gaps);
    assert.equal(r.engine, undefined);
    assert.ok(r.frames >= 8 && r.published === r.frames);
    assert.equal(existsSync(video), false);
    return readFileSync(output);
  }
  const picture = await replay(-1);
  await replay(80);

  // Both decoders see precisely the same IQ44 packets from the test card.
  const preview = join(tmp, "cpu");
  execFileSync(bin, ["narrow", "iqp", "15360000", iqp, preview], { timeout: 5000 });
  const expected = readFileSync(preview);
  assert.equal(picture.length, 720 * 536 * 3 / 2);
  assert.equal(picture.length, expected.length);
  let error = 0;
  for (let i = 0; i < picture.length; ++i) error += Math.abs(picture[i] - expected[i]);
  t.diagnostic("Mean absolute NV12 error " + (error / picture.length).toFixed(2));
  assert.ok(error / picture.length < 5);
});
