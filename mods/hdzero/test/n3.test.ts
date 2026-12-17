import assert from "node:assert/strict";
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { once } from "node:events";
import { existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { hdZeroArchive, n3HDZeroSources } from "../../../host/cli/src/hdzero.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

function compiler() {
  if (spawnSync("clang", ["--version"]).status === 0) return ["clang"];
  const ndk = process.env.ANDROID_NDK_HOME;
  if (ndk && process.arch === "x64") {
    const clang = join(ndk, "toolchains/llvm/prebuilt/linux-x86_64/bin/clang");
    if (existsSync(clang)) return [clang, "--target=x86_64-linux-gnu", "--sysroot=/", "--gcc-toolchain=/usr"];
  }
  // The portable FFT still needs the vector shuffle builtin absent from GCC 11.
  const input = "typedef float V __attribute__((vector_size(16))); V f(V x){return __builtin_shufflevector(x,x,0,1,2,3);}";
  if (spawnSync("cc", ["-x", "c", "-fsyntax-only", "-"], { input }).status === 0) return ["cc"];
}

function symbols() {
  const data = Buffer.alloc(480 * 440);
  for (let i = 0; i < 440; i++) {
    const p = data.subarray(i * 480, (i + 1) * 480);
    p.writeUInt16LE(0x5348);
    p[2] = i % 4;
    p[3] = 1;
    p.writeUInt32LE(i, 4);
    p.writeFloatLE(1, 12);
    p.writeUInt32LE(0x12345678, 28); // Optional antenna levels must not affect the picture.
    // Outer points for the header, then one quarter inner points for 720p60 data.
    p.fill(0xcc, 32);
    if (i < 3 || i > 16) for (let j = 32; j < p.length; j += 4) p[j] = 0;
  }
  return data;
}

linuxC.test("N3 HDZero replays a symbol frame and rejects invalid recordings without overwriting previews", {
  skip: existsSync(hdZeroArchive) ? false : "needs the receiver archive cached by an HDZero build",
}, async t => {
  const tool = compiler();
  if (!tool) return t.skip("needs clang or cc with __builtin_shufflevector");
  const tmp = tmpDir("tg-hdz-n3-");
  try {
    const [cc, ...flags] = tool;
    const bin = join(tmp, "decode");
    const src = await n3HDZeroSources(fileURLToPath(new URL("..", import.meta.url)), tmp);
    const video = join(tmp, "shm");
    const local = src.filter(s => !/^-DN3_(BENCH_MS|ANALOG_VIDEO)=/.test(s));
    execFileSync(cc, [...flags, "-O2", "-std=gnu11", ...local, "-DN3_BENCH_MS=300",
      `-DN3_ANALOG_VIDEO=${JSON.stringify(video)}`, "-pthread", "-lm", "-o", bin]);
    const input = join(tmp, "recording");
    const preview = join(tmp, "preview.nv12");
    function run(data: Buffer, status: number, args = ["wide", "s2sym", "27000000"]) {
      writeFileSync(input, data);
      const r = spawnSync(bin, [...args, input, preview], { encoding: "utf8", timeout: 10_000 });
      assert.equal(r.status, status, r.stderr || String(r.error));
      return r.stdout;
    }
    run(Buffer.alloc(3), 1, ["narrow", "cs16", "15360000"]);
    run(Buffer.alloc(4096), 1, ["wide", "cs16", "15360000"]);
    run(Buffer.alloc(4096), 2, ["narrow", "cs16", "15360000"]);
    const iqp = ["narrow", "iqp", "15360000"];
    function packet(seq: number, size: number) {
      const b = Buffer.alloc(16 + size);
      b.write("IQP1");
      b.writeUInt16LE(seq, 4);
      b[6] = 0x22; // antenna 2, IQ44
      b[7] = 9;
      b.writeUInt16LE(size, 8);
      return b;
    }
    const first = packet(65535, 32752), second = packet(0, 73);
    run(Buffer.concat([first, second]), 2, iqp);
    const pack = join(tmp, "pack");
    execFileSync(cc, [...flags, "-O2", "-std=gnu11", "-I", join(tmp, "hdzero/view"),
      join(tmp, "hdzero/n3/pack.c"), "-o", pack]);
    const packed = execFileSync(pack, { input: Buffer.alloc((8192 + 7) * 4) });
    assert.equal(packed.length, 8192 + 7 + 32);
    assert.equal(packed.readUInt16LE(8192 + 16 + 4), 1);
    assert.equal(packed.readUInt16LE(8192 + 16 + 8), 7);
    assert.equal(spawnSync(pack, [], { input: Buffer.alloc(3) }).status, 1);
    const pipe = [...iqp, "-", "-", "--panel"];
    // Empty radio data must finish without a picture or a leftover presenter.
    assert.equal(spawnSync(bin, pipe, { input: packed, timeout: 2000 }).status, 2);
    assert.equal(spawnSync(bin, pipe, { input: packed.subarray(0, -1), timeout: 2000 }).status, 1);
    assert.equal(spawnSync(bin, pipe, { input: first.subarray(0, 6), timeout: 2000 }).status, 1);
    const stalled = spawn(bin, pipe, { timeout: 2000 });
    stalled.stdin.write(first.subarray(0, 6));
    assert.equal((await once(stalled, "close"))[0], 1);
    assert.equal(existsSync(video), false);
    run(first, 1, ["wide", "iqp", "15360000"]);
    run(first, 1, ["narrow", "iqp", "17000000"]);
    run(packet(0, 0), 1, iqp);
    run(packet(0, 65521), 1, iqp);
    run(first.subarray(0, 15), 1, iqp);
    run(first.subarray(0, first.length - 1), 1, iqp);
    for (const [byte, value] of [[0, 0], [4, 1], [6, 0x32], [6, 0x21], [6, 0xa2], [7, 13], [12, 1]]) {
      const bad = Buffer.from(second);
      bad[byte] = value;
      run(Buffer.concat([first, bad]), 1, iqp);
    }
    writeFileSync(input, Buffer.alloc(4096));
    const probe = JSON.parse(execFileSync(bin, ["narrow", "cs16", "15360000", input, "-", "--probe"], { encoding: "utf8" }));
    assert.equal(probe.locked, false);
    assert.equal(probe.frames, 0);
    // Plain CP-OFDM with no HDZero pilots is a timing match, never a picture.
    const samples = Buffer.alloc(1056 * 24 * 4);
    let seed = 7;
    for (let sym = 0; sym < 24; ++sym) {
      const start = sym * 1056 * 4;
      for (let i = 0; i < 1024; ++i) {
        seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
        samples.writeUInt32LE(seed, start + (i + 32) * 4);
      }
      samples.copy(samples, start, start + 1024 * 4, start + 1056 * 4);
    }
    writeFileSync(input, samples);
    const score = (band: string, rate: string) =>
      JSON.parse(execFileSync(bin, [band, "cs16", rate, input, "-", "--probe"], { encoding: "utf8" }));
    const timing = score("narrow", "17000000");
    assert.ok(timing.prefix > 0.99);
    assert.equal(timing.frames, 0);
    const partial = score("wide", "15360000");
    assert.ok(partial.prefix < 0.4);
    assert.equal(partial.timing_only, true);
    assert.equal(partial.locked, false);
    const data = symbols();
    run(data.subarray(1), 1);
    const gap = Buffer.from(data);
    gap.writeUInt32LE(99, 484);
    run(gap, 1);
    gap[483] |= 4; // A lock reset explicitly permits a new sequence.
    run(gap.subarray(0, 960), 2);
    assert.equal(existsSync(preview), false);
    const result = JSON.parse(run(data, 0));
    assert.deepEqual([result.mode, result.frames, result.dropped], ["720p60", 1, 0]);
    assert.equal(result.published, 0);
    assert.equal(readFileSync(preview).length, 960 * 720 * 3 / 2);
    const panel = ["wide", "s2sym", "27000000", input, "-", "--panel"];
    const loop = JSON.parse(execFileSync(bin, panel, { encoding: "utf8", timeout: 5000 }));
    assert.equal(loop.frames, 1);
    assert.ok(loop.published > 1 && loop.published <= 19, String(loop.published));
    assert.equal(existsSync(video), false);
    writeFileSync(video, "busy");
    assert.equal(spawnSync(bin, panel, { timeout: 5000 }).status, 4);
    assert.equal(readFileSync(video, "utf8"), "busy");
    writeFileSync(preview, "keep");
    run(data, 1);
    assert.equal(readFileSync(preview, "utf8"), "keep");
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
});
