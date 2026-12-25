import assert from "node:assert/strict";
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { once } from "node:events";
import { closeSync, constants, existsSync, lstatSync, openSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { setTimeout as delay } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { n3HDZeroSources } from "../../../host/cli/src/hdzero.ts";
import { targets } from "../../../host/core/src/targets.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC, linuxC } from "../../../host/testing.ts";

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

async function buildDecoder(tmp: string, [cc, ...flags]: string[], mode: "normal" | "short" | "standalone" = "normal") {
  const bin = join(tmp, "decode"), video = join(tmp, "shm");
  // The standalone receiver must work even when neither controller path can be created.
  const control = mode === "standalone" ? join(tmp, "missing") : tmp;
  const fifo = join(control, "iqp"), commands = join(control, "analog.cmd");
  const short = mode === "short";
  const src = await n3HDZeroSources(fileURLToPath(new URL("..", import.meta.url)), tmp);
  const local = src.filter(s => !/^-DN3_(ANALOG_VIDEO|IQP_FIFO|COMMANDS|SETUP_MS)=/.test(s) &&
    !(short && s.startsWith("-DN3_BENCH_MS=")));
  if (short) local.push("-DN3_BENCH_MS=300");
  if (mode === "standalone") local.push(`-DN3_RECEIVER_EXE=${JSON.stringify(bin)}`, join(tmp, "hdzero/test/n3-live.c"));
  execFileSync(cc, [...flags, "-O2", "-std=gnu11", ...local, "-DN3_SETUP_MS=1000",
    `-DN3_IQP_FIFO=${JSON.stringify(fifo)}`, `-DN3_COMMANDS=${JSON.stringify(commands)}`,
    `-DN3_ANALOG_VIDEO=${JSON.stringify(video)}`, "-pthread", "-lm", "-o", bin]);
  async function startLive(continuous = false) {
    writeFileSync(commands, "previous\n");
    const child = spawn(bin, continuous ? ["--live", "--continuous"] : ["--live"],
      { cwd: tmp, timeout: continuous ? 20_000 : short ? 3000 : 10_000 });
    const closed = once(child, "close");
    for (let i = 0; i < 100 && readFileSync(commands, "utf8") === "previous\n"; i++) await delay(5);
    assert.equal(readFileSync(commands, "utf8"), continuous ? "previous\nhdzero-continuous\n" : "previous\nhdzero-live\n");
    const st = lstatSync(fifo);
    assert.ok(st.isFIFO());
    assert.equal(st.mode & 0o777, 0o600);
    return { child, closed };
  }
  return { bin, video, commands, fifo, startLive };
}

// quiet: every so many symbols one carries no picture data, as a camera sends them.
function symbols(mode: "720p60" | "540p60" = "720p60", quiet = 0) {
  // Narrow has a 268 + 268 + 269 symbol cycle, with picture data from symbol 38.
  const narrow = mode === "540p60";
  const count = narrow ? 3 * 268 + 1 : 440;
  const pictureFrom = narrow ? 38 : 17;
  const data = Buffer.alloc(480 * count);
  for (let i = 0; i < count; i++) {
    const p = data.subarray(i * 480, (i + 1) * 480);
    p.writeUInt16LE(0x5348);
    p[2] = i % 4;
    p[3] = 1;
    p.writeUInt32LE(i, 4);
    p.writeFloatLE(1, 12);
    p.writeUInt32LE(0x12345678, 28); // Optional antenna levels must not affect the picture.
    // Outer points for the header, one quarter inner points for picture data.
    const pos = narrow ? i % 268 : i;
    p.fill(0xcc, 32);
    const carries = pos < 3 || pos >= pictureFrom && !(quiet && pos % quiet === 5);
    if (carries) for (let j = 32; j < p.length; j += 4) p[j] = 0;
  }
  return data;
}

linuxC.test("N3 HDZero replays a symbol frame and rejects invalid recordings without overwriting previews", async t => {
  const tool = compiler();
  if (!tool) return t.skip("needs clang or cc with __builtin_shufflevector");
  const tmp = tmpDir("tg-hdz-n3-");
  try {
    const [cc, ...flags] = tool;
    const { bin, video, fifo, commands, startLive } = await buildDecoder(tmp, tool, "short");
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
    function packet(seq: number) {
      const b = Buffer.alloc(8192);
      b.write("IQP1");
      b.writeUInt16LE(seq, 4);
      b[6] = 0x28; // antenna 2, IQ88
      b[7] = 4;
      b.writeUInt16LE(4088, 8);
      return b;
    }
    const first = packet(65535), second = packet(0);
    run(Buffer.concat([first, second]), 2, iqp);
    const pack = join(tmp, "pack");
    execFileSync(cc, [...flags, "-O2", "-std=gnu11", "-I", join(tmp, "hdzero/view"),
      join(tmp, "hdzero/n3/pack.c"), "-o", pack]);
    const packed = execFileSync(pack, { input: Buffer.alloc((2 * 4088 + 7) * 4) });
    assert.equal(packed.length, 2 * 8192);
    assert.equal(packed.readUInt16LE(8192 + 4), 1);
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
    assert.equal(report.input_ms, 0.532);
    // Preload half an epoch on stdin so FIONREAD is deterministic. Only a
    // discontinuity may retire queued IQ, and skipped headers still validate.
    function backlog(skip: number, corrupt = false) {
      const data = Buffer.concat(Array.from({ length: 32 }, (_, i) => packet(i ? i + skip : i)));
      if (corrupt) data[8192 * 8] = 0;
      writeFileSync(input, data);
      const fd = openSync(input, "r");
      try {
        const res = spawnSync(bin, pipe, { stdio: [fd, "pipe", "pipe"], encoding: "utf8", timeout: 3000 });
        assert.equal(res.status, corrupt ? 1 : 2, res.stderr);
        return JSON.parse(res.stdout);
      } finally { closeSync(fd); }
    }
    const clean = backlog(0), burst = backlog(1);
    assert.deepEqual([clean.packets, clean.resets, clean.discarded], [32, 0, 0]);
    assert.deepEqual([burst.packets, burst.resets, burst.discarded], [32, 1, 30]);
    assert.equal(backlog(1, true).packets, 8);
    stream(packed.subarray(0, -1), 1);
    stream(first.subarray(0, 6), 1);
    const stalled = spawn(bin, pipe, { timeout: 2000 });
    stalled.stdin.write(first.subarray(0, 6));
    assert.equal((await once(stalled, "close"))[0], 1);
    assert.equal(existsSync(video), false);
    run(first, 1, ["wide", "iqp", "15360000"]);
    run(first, 1, ["narrow", "iqp", "17000000"]);
    run(first.subarray(0, 15), 1, iqp);
    run(first.subarray(0, first.length - 1), 1, iqp);
    for (const [byte, value] of [[0, 0], [6, 0x22], [6, 0x68], [7, 9], [8, 0], [9, 0x20]]) {
      const bad = Buffer.from(second);
      bad[byte] = value;
      run(Buffer.concat([first, bad]), 1, iqp);
      stream(Buffer.concat([first, bad]), 1);
    }
    // Sequence gaps, antenna changes, pauses and lost samples each start a
    // fresh live run. No picture in zero IQ (2), but the file is invalid (1).
    for (const [byte, value] of [[4, 1], [6, 0x38], [6, 0xa8], [12, 1]]) {
      const after = Buffer.from(second);
      after[byte] = value;
      const next = packet(after.readUInt16LE(4) + 1);
      next[6] = after[6] & ~0x80;
      const data = Buffer.concat([first, after, next]);
      run(data, 1, iqp);
      stream(data, 2);
      const gapped = JSON.parse(spawnSync(bin, pipe, { input: data, encoding: "utf8", timeout: 2000 }).stdout);
      assert.deepEqual([gapped.packets, gapped.gaps, gapped.resets], [3, 1, 1]);
    }
    const partialPacket = Buffer.concat([first, second.subarray(0, -1)]);
    const truncated = spawnSync(bin, pipe, { input: partialPacket, encoding: "utf8", timeout: 2000 });
    assert.equal(truncated.status, 1);
    assert.equal(JSON.parse(truncated.stdout).packets, 1);
    // A 300 ms test session permits one reset. Sequence wrap costs none.
    stream(Buffer.concat([first, second, packet(2)]), 2);
    assert.match(stream(Buffer.concat([first, packet(1), packet(3)]), 1), /too many IQP stream resets/);
    // Giving up on a broken stream still reports the gaps behind it.
    const churn = JSON.parse(spawnSync(bin, pipe, { input: Buffer.concat([first, packet(1), packet(3)]), encoding: "utf8", timeout: 2000 }).stdout);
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
    const stopPath = join(tmp, targets.zv300.hdzeroReplay.stopFile);
    const setup = await startLive(true);
    let reply = "";
    setup.child.stdout.setEncoding("utf8").on("data", chunk => { reply += chunk; });
    writeFileSync(stopPath, "");
    assert.equal((await setup.closed)[0], 0);
    assert.deepEqual(JSON.parse(reply), { stopped: true });
    assert.equal(existsSync(fifo), false);
    rmSync(stopPath);

    // Losing the supervising shell while tuning must release the FIFO too.
    const disconnected = await startLive(true);
    disconnected.child.stdout.destroy();
    assert.equal((await disconnected.closed)[0], 1);
    assert.equal(existsSync(fifo), false);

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

hostC.test("N3 resampler turns 15.36 into 17 MS/s with the tones at their level and without the radio's offset", async t => {
  const tmp = tmpDir("tg-hdz-rs8-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  await n3HDZeroSources(fileURLToPath(new URL("..", import.meta.url)), tmp);
  const bin = join(tmp, "resample8");
  ccSanitized(bin, join(tmp, "hdzero/test/n3-resample8.c"),
    ["-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I", join(tmp, "hdzero/view")], ["-lm"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 10_000 }).trim());
});

hostC.test("N3 offset remover finds the radio's window and takes a new offset away every millisecond", async t => {
  const tmp = tmpDir("tg-hdz-offset-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  await n3HDZeroSources(fileURLToPath(new URL("..", import.meta.url)), tmp);
  const bin = join(tmp, "offset");
  ccSanitized(bin, join(tmp, "hdzero/test/n3-offset.c"),
    ["-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I", join(tmp, "hdzero/view")], ["-lm"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 30_000 }).trim());
});

const synthetic = process.env.HDZ_TEST_540P60;
linuxC.test("N3 standalone receiver re-execs the decoder over a private pipe and reaps it on EOF or failure", async t => {
  const tool = compiler();
  if (!tool) return t.skip("needs clang or cc with __builtin_shufflevector");
  const tmp = tmpDir("tg-hdz-onboard-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const { bin, video, fifo, commands } = await buildDecoder(tmp, tool, "standalone");
  function run(input: string, expected: number, timeout = 3000, card: string[] = []) {
    const r = spawnSync(bin, [input, ...card], { cwd: tmp, encoding: "utf8", timeout });
    assert.equal(r.status, expected, r.stderr || String(r.error));
    for (const path of [video, fifo, commands, join(tmp, targets.zv300.hdzeroReplay.stopFile)]) {
      assert.equal(existsSync(path), false, path);
    }
    return r;
  }
  // Only the daemon ends a session on the goggles: neither a packet of zeros
  // nor a pause does. The panel still comes back from a daemon that hangs.
  for (const input of ["--empty", "--malformed"]) assert.equal(JSON.parse(run(input, 2).stdout).packets, 0);
  assert.equal(JSON.parse(run("--stall", 1, 12_000).stdout).packets, 1);
  const silent = JSON.parse(run("--silent", 2).stdout);
  assert.deepEqual([silent.packets, silent.frames, silent.published, silent.locked], [1, 0, 0, false]);

  await t.test("publishes 540p60 beyond ten seconds and releases the presenter on writer close", {
    skip: synthetic ? false : "set HDZ_TEST_540P60 to a generated 15.36 MS/s CS16 test card (at least 205 ms)",
  }, () => {
    assert.ok(synthetic && existsSync(synthetic), "missing synthetic test card");
    const live = JSON.parse(run(resolve(synthetic), 0, 18_000).stdout);
    assert.equal(live.mode, "540p60");
    assert.ok(live.decode_ms > 8000 && live.packets >= 36 * 768);
    assert.ok(live.gaps >= 35 && live.frames >= 200);
    assert.equal(live.published, live.frames);
    assert.equal(live.stopped, undefined);

    // The sender's own line may stand before or after the report.
    function counted(input: string) {
      const lines = run(input, 0, 10_000, [resolve(synthetic!)]).stdout.split("\n");
      const r = JSON.parse(lines.find(line => line.startsWith("{")) ?? "{}");
      t.diagnostic(input + JSON.stringify([r.packets, r.gaps, r.resets, r.frames, r.published, r.notices, r.mhz]));
      assert.ok(r.frames >= 4 && r.locked);
      assert.equal(r.published, r.frames);
      return r;
    }
    const rough = counted("--rough");
    assert.ok(rough.resets >= 60);
    assert.equal(rough.mhz, 5473);
    const second = counted("--replaced");
    assert.ok(second.notices >= 1);
    assert.equal(second.mhz, 5658);
  });
});

linuxC.test("N3 HDZero keeps its picture while the signal's strength changes within milliseconds", {
  skip: synthetic ? false : "set HDZ_TEST_540P60 to a generated 15.36 MS/s CS16 test card (at least 205 ms)",
}, async t => {
  assert.ok(synthetic && existsSync(synthetic), "missing synthetic test card");
  const tool = compiler();
  assert.ok(tool, "needs clang or cc with __builtin_shufflevector");
  const tmp = tmpDir("tg-hdz-level-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const { bin } = await buildDecoder(tmp, tool);
  const card = readFileSync(synthetic), input = join(tmp, "card"), preview = join(tmp, "picture.nv12");
  function evm(gain: (ms: number) => number) {
    const iq = new Int16Array(card.buffer.slice(card.byteOffset, card.byteOffset + 4 * 15360 * 200));
    for (let i = 0; i < iq.length; i++) iq[i] *= gain((i >> 1) / 15360);
    writeFileSync(input, iq);
    rmSync(preview, { force: true });
    const r = spawnSync(bin, ["narrow", "cs16", "15360000", input, preview], { encoding: "utf8", timeout: 20_000 });
    assert.equal(r.status, 0, r.stderr || String(r.error));
    return JSON.parse(r.stdout).evm_db;
  }
  const steady = evm(() => 1);
  // A hand waved before the aircraft, 12 dB up and down 150 times a second, and the radio's own steps of 2 dB.
  const waved = evm(ms => 0.625 + 0.375 * Math.sin(2 * Math.PI * 0.15 * ms));
  const stepped = evm(ms => 10 ** (-0.1 * (Math.floor(ms / 5.1) % 3)));
  t.diagnostic(`EVM ${steady} dB steady, ${waved} dB waved, ${stepped} dB stepped`);
  assert.ok(waved < steady + 0.5 && stepped < steady + 0.5);
});

hostC.test("N3 sample threads of a core stay below the kernel's limit for real time together", t => {
  const tmp = tmpDir("tg-hdz-rt-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const bin = join(tmp, "budget"), test = fileURLToPath(new URL("n3-budget.c", import.meta.url));
  ccSanitized(bin, test, ["-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
    "-I", fileURLToPath(new URL("../n3", import.meta.url))], []);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 10_000 }).trim());
});

linuxC.test("N3 HDZero publishes synthetic 540p60 through the live FIFO across a packet gap", {
  skip: synthetic ? false : "set HDZ_TEST_540P60 to a generated 15.36 MS/s CS16 test card (at least 205 ms)",
}, async t => {
  assert.ok(synthetic && existsSync(synthetic), "missing synthetic test card");
  const tool = compiler();
  assert.ok(tool, "needs clang or cc with __builtin_shufflevector");
  const tmp = tmpDir("tg-hdz-live-");
  try {
    const { bin, fifo, video, startLive } = await buildDecoder(tmp, tool);
    const [cc, ...flags] = tool;
    const sender = join(tmp, "sender");
    execFileSync(cc, [...flags, "-O2", "-std=gnu11", "-I", join(tmp, "hdzero/view"),
      "-I", fileURLToPath(new URL("../../analog/n3/analog-n3/mods/mods/sdr-view", import.meta.url)),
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
    assert.equal(r.input_ms, 768 * 4088 / 15360);
    // Each segment is only 102.2 ms. Eight pictures require both sides of the gap.
    assert.ok(r.frames >= 8 && r.frames <= 12);
    assert.equal(r.published, r.frames);
    assert.equal(r.picture_fresh, true);
    assert.equal(r.engine, "CPU");
    assert.equal(r.band, "Narrow");
    // Per thread: time on a CPU and time waiting for one, across the reset.
    assert.deepEqual(Object.keys(r.thread_ms), ["reader", "tracker", "rotator", "equalizer", "presenter"]);
    assert.ok(Object.values<number[]>(r.thread_ms).every(t => t.length === 2 && t.every(Number.isInteger)));
    assert.ok(r.cpu_ms > 0 && Number.isInteger(r.over_budget));
    assert.equal(existsSync(fifo), false);
    assert.equal(existsSync(video), false);

    // A broken packet after lock must retain the last complete packet and frame counts.
    const pack = join(tmp, "pack");
    execFileSync(cc, [...flags, "-O2", "-std=gnu11", "-I", join(tmp, "hdzero/view"),
      join(tmp, "hdzero/n3/pack.c"), "-o", pack]);
    const iq = readFileSync(synthetic).subarray(0, 192 * 4088 * 4);
    const packed = execFileSync(pack, { input: iq, maxBuffer: 2 * 1024 * 1024 });
    const cut = spawnSync(bin, ["narrow", "iqp", "15360000", "-", "-", "--panel"],
      { input: packed.subarray(0, -1), encoding: "utf8", timeout: 3000 });
    assert.equal(cut.status, 1);
    const failed = JSON.parse(cut.stdout);
    assert.equal(failed.packets, 191);
    assert.ok(failed.frames > 0 && failed.published > 0);
    assert.equal(existsSync(video), false);

    // Keep the IQ clock continuous after the picture disappears. The panel
    // must stay, change to the status screen after the hold and spend no
    // tracker reset.
    const quiet = spawn(bin, ["narrow", "iqp", "15360000", "-", "-", "--panel"], { timeout: 8000 });
    const ended = once(quiet, "close");
    let report = "";
    quiet.stdout.setEncoding("utf8").on("data", chunk => { report += chunk; });
    quiet.stdin.write(packed);
    const silence = Buffer.alloc(8192);
    packed.copy(silence, 0, 0, 16);
    const last = 192 + Math.ceil((targets.zv300.hdzeroReplay.holdMs + 600) / 30);
    for (let seq = 192; seq < last; seq++) {
      silence.writeUInt16LE(seq, 4);
      quiet.stdin.write(Buffer.from(silence));
      await delay(30);
    }
    const kept = existsSync(video);
    quiet.stdin.end();
    assert.equal((await ended)[0], 0);
    assert.ok(kept);
    assert.equal(existsSync(video), false);
    const loss = JSON.parse(report);
    assert.deepEqual([loss.packets, loss.gaps, loss.resets], [last, 0, 0]);
    // One status screen after the hold, and one at the start unless the first picture came sooner.
    assert.ok(loss.notices === 1 || loss.notices === 2);
    assert.ok(loss.published > 0 && loss.partial >= 0 && loss.replaced >= 0);

    // While the daemon searches the channels no samples come for longer than a radio may be silent.
    const search = Buffer.alloc(8192);
    packed.copy(search, 0, 0, 16);
    search.writeUInt16LE(1, 10);
    const found = spawn(bin, ["narrow", "iqp", "15360000", "-", "-", "--panel"], { timeout: 8000 });
    const left = once(found, "close");
    report = "";
    found.stdout.setEncoding("utf8").on("data", chunk => { report += chunk; });
    found.stdin.on("error", () => {});
    found.stdin.write(Buffer.concat([packed, search]));
    await delay(4 * targets.zv300.hdzeroReplay.idleMs);
    found.stdin.end(packed);
    assert.equal((await left)[0], 0);
    assert.deepEqual([JSON.parse(report).packets, JSON.parse(report).resets], [2 * 192 + 1, 2]);

    // Exercise more than 32 resets over the course of a long session.
    // Stop only after a new SHM3 picture beyond 10.5 seconds.
    const session = await startLive(true);
    stdout = stderr = "";
    session.child.stdout.setEncoding("utf8").on("data", chunk => { stdout += chunk; });
    session.child.stderr.setEncoding("utf8").on("data", chunk => { stderr += chunk; });
    const stop = join(tmp, targets.zv300.hdzeroReplay.stopFile);
    const loop = spawnSync(sender, [synthetic, fifo, video, stop], { timeout: 18_000, encoding: "utf8" });
    const [status] = await session.closed;
    assert.equal(loop.status, 0, loop.stderr || stderr || String(loop.error));
    assert.equal(status, 0, stderr);
    const live = JSON.parse(stdout);
    t.diagnostic(stdout.trim());
    assert.equal(live.stopped, true);
    assert.ok(live.packets >= 35 * 768 && live.packets <= Number(loop.stdout));
    assert.ok(live.gaps >= 35 && live.frames >= 200);
    assert.equal(live.published, live.frames);
    assert.equal(existsSync(fifo), false);
    assert.equal(existsSync(video), false);
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
});

linuxC.test("N3 streams Sparrow2 symbols across counter wrap, loss and explicit reacquisition", async t => {
  const tool = compiler();
  if (!tool) return t.skip("needs clang or cc with __builtin_shufflevector");
  const tmp = tmpDir("tg-hdz-s2-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const { bin, video } = await buildDecoder(tmp, tool, "short");
  const wide = ["wide", "s2sym", "27000000", "-", "-", "--panel"];
  const narrow = ["narrow", "s2sym", "17000000", "-", "-", "--panel"];
  function stream(input: Buffer, status: number, args = wide) {
    const r = spawnSync(bin, args, { input, encoding: "utf8", timeout: 3000 });
    assert.equal(r.status, status, r.stderr || String(r.error));
    assert.equal(existsSync(video), false);
    return JSON.parse(r.stdout);
  }
  const wrapped = symbols(), reset = symbols();
  for (let i = 0; i < 440; i++) wrapped.writeUInt32LE((i - 16) >>> 0, i * 480 + 4);
  reset[3] |= 4;
  const ok = stream(Buffer.concat([wrapped, symbols(), reset]), 0);
  assert.deepEqual([ok.mode, ok.frames, ok.published, ok.gaps, ok.resets], ["720p60", 3, 3, 1, 2]);
  assert.equal(ok.packets, 1320);
  assert.equal(ok.input_ms, Number((1320 * 1056 / 27000).toFixed(3)));
  assert.equal(ok.engine, undefined); // Input format alone cannot identify a hardware producer.

  // Dropping a symbol inside the picture must not join the two halves.
  const partial = symbols();
  const cut = stream(Buffer.concat([partial.subarray(0, 200 * 480), partial.subarray(201 * 480)]), 2);
  assert.deepEqual([cut.gaps, cut.resets, cut.published], [1, 1, 0]);
  for (const tail of [Buffer.alloc(480), reset.subarray(0, 479)]) {
    const failed = stream(Buffer.concat([wrapped, tail]), 1);
    assert.deepEqual([failed.packets, failed.published], [440, 1]);
  }
  const card = symbols("540p60");
  assert.equal(stream(card.subarray(0, 480), 2, narrow).input_ms, 0.062);
  const cycle = stream(card, 0, narrow);
  assert.deepEqual([cycle.mode, cycle.width, cycle.height, cycle.locked], ["540p60", 720, 536, true]);
  assert.deepEqual([cycle.frames, cycle.published, cycle.gaps, cycle.dropped], [3, 3, 0, 0]);
  assert.equal(cycle.packets, 805);
  assert.equal(cycle.input_ms, Number((805 * 1056 / 17000).toFixed(3)));
  assert.equal(cycle.engine, undefined);
  // A camera's 540p60 picture ends 53 cells short: six of its 233 symbols are quiet. It is shown
  // like a whole one. With 12 quiet symbols two rows are missing, which `partial` counts. The
  // stream stops before the third picture's last symbol.
  for (const [quiet, partial] of [[40, 0], [20, 2]]) {
    const camera = stream(symbols("540p60", quiet), 0, narrow);
    assert.deepEqual([camera.frames, camera.published, camera.partial, camera.dropped], [2, 2, partial, 0]);
  }
});
