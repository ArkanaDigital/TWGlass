import assert from "node:assert/strict";
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { once } from "node:events";
import { closeSync, constants, existsSync, lstatSync, openSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { setTimeout as delay } from "node:timers/promises";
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

async function buildDecoder(tmp: string, [cc, ...flags]: string[], short = false) {
  const bin = join(tmp, "decode"), video = join(tmp, "shm");
  const fifo = join(tmp, "iqp"), commands = join(tmp, "analog.cmd");
  const src = await n3HDZeroSources(fileURLToPath(new URL("..", import.meta.url)), tmp);
  const local = src.filter(s => !/^-DN3_(ANALOG_VIDEO|IQP_FIFO|COMMANDS|SETUP_MS)=/.test(s) &&
    !(short && s.startsWith("-DN3_BENCH_MS=")));
  if (short) local.push("-DN3_BENCH_MS=300");
  execFileSync(cc, [...flags, "-O2", "-std=gnu11", ...local, "-DN3_SETUP_MS=1000",
    `-DN3_IQP_FIFO=${JSON.stringify(fifo)}`, `-DN3_COMMANDS=${JSON.stringify(commands)}`,
    `-DN3_ANALOG_VIDEO=${JSON.stringify(video)}`, "-pthread", "-lm", "-o", bin]);
  async function startLive() {
    writeFileSync(commands, "previous\n");
    const child = spawn(bin, ["--live"], { timeout: short ? 3000 : 10_000 });
    const closed = once(child, "close");
    for (let i = 0; i < 100 && readFileSync(commands, "utf8") === "previous\n"; i++) await delay(5);
    assert.equal(readFileSync(commands, "utf8"), "previous\nhdzero-live\n");
    const st = lstatSync(fifo);
    assert.ok(st.isFIFO());
    assert.equal(st.mode & 0o777, 0o600);
    return { child, closed };
  }
  return { bin, video, commands, fifo, startLive };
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
    const { bin, video, fifo, commands, startLive } = await buildDecoder(tmp, tool, true);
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
    function stream(input: Buffer, status: number) {
      const r = spawnSync(bin, pipe, { input, encoding: "utf8", timeout: 2000 });
      assert.equal(r.status, status, r.stderr || String(r.error));
      return r.stderr;
    }
    // Empty radio data must finish without a picture or a leftover presenter.
    stream(packed, 2);
    // Without a picture the stream still says what arrived.
    const silent = spawnSync(bin, pipe, { input: packed, encoding: "utf8", timeout: 2000 });
    const report = JSON.parse(silent.stdout);
    assert.deepEqual([silent.status, report.mode, report.frames, report.packets, report.gaps, report.locked], [2, "", 0, 2, 0, false]);
    assert.equal(report.input_ms, 0.534);
    stream(packed.subarray(0, -1), 1);
    stream(first.subarray(0, 6), 1);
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
    for (const [byte, value] of [[0, 0], [6, 0x21], [6, 0x62], [7, 13]]) {
      const bad = Buffer.from(second);
      bad[byte] = value;
      run(Buffer.concat([first, bad]), 1, iqp);
      stream(Buffer.concat([first, bad]), 1);
    }
    // Sequence gaps, antenna changes, pauses and lost samples each start a
    // fresh live run. No picture in zero IQ (2), but the file is invalid (1).
    for (const [byte, value] of [[4, 1], [6, 0x32], [6, 0xa2], [12, 1]]) {
      const after = Buffer.from(second);
      after[byte] = value;
      const next = packet(after.readUInt16LE(4) + 1, 15);
      next[6] = after[6] & ~0x80;
      const data = Buffer.concat([first, after, next]);
      run(data, 1, iqp);
      stream(data, 2);
      const gapped = JSON.parse(spawnSync(bin, pipe, { input: data, encoding: "utf8", timeout: 2000 }).stdout);
      assert.deepEqual([gapped.packets, gapped.gaps, gapped.resets], [3, 1, 1]);
    }
    const partialPacket = Buffer.concat([first, packet(0, 73).subarray(0, -1)]);
    const truncated = spawnSync(bin, pipe, { input: partialPacket, encoding: "utf8", timeout: 2000 });
    assert.equal(truncated.status, 1);
    assert.equal(JSON.parse(truncated.stdout).packets, 1);
    // A 300 ms test session permits one reset. Sequence wrap costs none.
    stream(Buffer.concat([first, second, packet(2, 73)]), 2);
    assert.match(stream(Buffer.concat([first, packet(1, 73), packet(3, 73)]), 1), /too many IQ44 stream resets/);
    // Giving up on a broken stream still reports the gaps behind it.
    const churn = JSON.parse(spawnSync(bin, pipe, { input: Buffer.concat([first, packet(1, 73), packet(3, 73)]), encoding: "utf8", timeout: 2000 }).stdout);
    assert.ok(churn.frames === 0 && churn.gaps >= 1 && churn.resets >= 1);
    assert.equal(existsSync(video), false);

    function refuseLive() {
      const r = spawnSync(bin, ["--live"], { encoding: "utf8", timeout: 3000 });
      assert.equal(r.status, 1, r.stderr || String(r.error));
    }
    refuseLive();
    assert.equal(existsSync(commands), false);
    assert.equal(existsSync(fifo), false);
    writeFileSync(input, "keep");
    symlinkSync(input, commands);
    refuseLive();
    assert.equal(readFileSync(input, "utf8"), "keep");
    assert.equal(existsSync(fifo), false);
    rmSync(commands);
    writeFileSync(commands, "previous\n");
    symlinkSync(input, fifo);
    refuseLive();
    assert.equal(lstatSync(fifo).isSymbolicLink(), true);
    assert.equal(readFileSync(commands, "utf8"), "previous\n");
    rmSync(fifo);
    refuseLive(); // No daemon. Setup timeout must release the FIFO.
    assert.equal(existsSync(fifo), false);

    const live = await startLive();
    const writer = openSync(fifo, constants.O_WRONLY | constants.O_NONBLOCK);
    try {
      await delay(350); // Setup time must not consume the 300 ms stream budget.
      writeFileSync(writer, second);
    } finally {
      closeSync(writer);
    }
    assert.equal((await live.closed)[0], 2);
    assert.equal(existsSync(fifo), false);
    assert.equal(existsSync(video), false);
    const waiting = await startLive();
    rmSync(fifo);
    writeFileSync(fifo, "replacement");
    waiting.child.kill("SIGTERM");
    assert.equal((await waiting.closed)[0], 1);
    assert.equal(readFileSync(fifo, "utf8"), "replacement");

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
    assert.equal(result.resets, 0);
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

const synthetic = process.env.HDZ_TEST_540P60;
linuxC.test("N3 HDZero publishes synthetic 540p60 through the live FIFO across a packet gap", {
  skip: synthetic ? false : "set HDZ_TEST_540P60 to a generated 15.36 MS/s CS16 test card (at least 205 ms)",
}, async t => {
  assert.ok(synthetic && existsSync(synthetic), "missing synthetic test card");
  assert.ok(existsSync(hdZeroArchive), "needs the cached receiver archive");
  const tool = compiler();
  assert.ok(tool, "needs clang or cc with __builtin_shufflevector");
  const tmp = tmpDir("tg-hdz-live-");
  try {
    const { bin, fifo, video, startLive } = await buildDecoder(tmp, tool);
    const [cc, ...flags] = tool;
    const sender = join(tmp, "sender");
    execFileSync(cc, [...flags, "-O2", "-std=gnu11", "-I", join(tmp, "hdzero/view"),
      join(tmp, "hdzero/test/n3-live.c"), "-o", sender]);
    const { child, closed } = await startLive();
    let stdout = "", stderr = "";
    child.stdout.setEncoding("utf8").on("data", chunk => { stdout += chunk; });
    child.stderr.setEncoding("utf8").on("data", chunk => { stderr += chunk; });
    const tx = spawnSync(sender, [synthetic, fifo], { timeout: 5000, encoding: "utf8" });
    const [code] = await closed;
    assert.equal(tx.status, 0, tx.stderr || stderr || String(tx.error));
    assert.equal(code, 0, stderr);
    const r = JSON.parse(stdout);
    t.diagnostic(tx.stdout.trim());
    t.diagnostic(stdout.trim());
    assert.deepEqual([r.width, r.height, r.mode, r.locked, r.resets], [720, 536, "540p60", true, 1]);
    assert.equal(r.input_ms, 384 * 8176 / 15360);
    // Each segment is only 102.2 ms. Eight pictures require both sides of the gap.
    assert.ok(r.frames >= 8 && r.frames <= 12);
    assert.equal(r.published, r.frames);
    assert.equal(r.picture_fresh, true);
    assert.equal(r.engine, "CPU");
    assert.equal(r.band, "Narrow");
    assert.equal(existsSync(fifo), false);
    assert.equal(existsSync(video), false);

    // A broken packet after lock must retain the last complete packet and frame counts.
    const pack = join(tmp, "pack");
    execFileSync(cc, [...flags, "-O2", "-std=gnu11", "-I", join(tmp, "hdzero/view"),
      join(tmp, "hdzero/n3/pack.c"), "-o", pack]);
    const iq = readFileSync(synthetic).subarray(0, 96 * 8192 * 4);
    const packed = execFileSync(pack, { input: iq });
    const cut = spawnSync(bin, ["narrow", "iqp", "15360000", "-", "-", "--panel"],
      { input: packed.subarray(0, -1), encoding: "utf8", timeout: 3000 });
    assert.equal(cut.status, 1);
    const failed = JSON.parse(cut.stdout);
    assert.equal(failed.packets, 95);
    assert.ok(failed.frames > 0 && failed.published > 0);
    assert.equal(existsSync(video), false);
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
});
