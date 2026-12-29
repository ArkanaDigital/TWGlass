import assert from "node:assert/strict";
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { readdirSync, readFileSync, rmSync, statSync, symlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { targets } from "#core/targets.ts";
import { sha256Hex } from "#core/bundle.ts";
import { n3Decoder } from "../web/n3install.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";
import { fmPattern } from "./fm-pattern.ts";
import { decodedField, pattern, previewFields, recording, verifyPattern, type Format } from "../web/decoder.ts";

const { test, before, after } = linuxC;
const dir = tmpDir("tw-n3-");
const bin = join(dir, "decoder");
const shared = join(dir, "video");
const { rate, apRate, captureMs, source, maxBuffer, timeoutMs } = targets.zv300.analog.decoder;
const flags = ["-std=gnu11", "-O3", "-Wall", "-Wextra",
  `-DN3_SHARED_VIDEO=${JSON.stringify(shared)}`, `-DN3_RECEIVER_VIDEO=${JSON.stringify(shared + ".secondary")}`,
  `-DN3_RATE=${rate}`, `-DN3_AP_RATE=${apRate}`, `-DN3_CAPTURE_MS=${captureMs}`, `-DN3_SOURCE=${JSON.stringify(source)}`,
  `-DN3_MAX_BUFFER=${maxBuffer}`, `-DN3_TIMEOUT_MS=${timeoutMs}`, "mods/analog/view/fm_cvbs_demod.c",
  "mods/analog/view/mrc4.c", "mods/analog/view/iqlp.c", "-lm"];

before(() => {
  ccSanitized(bin, "mods/analog/n3/decoder.c", flags);
});
after(() => rmSync(dir, { recursive: true, force: true }));

function run(input: Uint8Array, format: Format = "phase8") {
  const r = spawnSync(bin, [format], { input });
  assert.equal(r.status, 0, r.stderr?.toString());
  return decodedField(r.stdout);
}

for (const pal of [false, true]) {
  for (const [hz, ms] of [[rate, captureMs], [apRate, captureMs], [apRate, captureMs * 2]]) {
    test(`N3 native FM-S8 BBD1 ${pal ? "PAL" : "NTSC"} at ${hz} Hz for ${ms} ms`, async () => {
      const deltas = fmPattern(pal, hz, ms), h = Buffer.alloc(40 + 24);
      h.write("BBD1");
      h.writeUInt32LE(1, 4);
      h.writeBigUInt64LE(BigInt(deltas.length), 8);
      h.writeUInt32LE(1, 24);
      deltas.fill(127, 4000, 4096);
      deltas.fill(128, 4096, 4256);
      const { input, format } = await recording(new Blob([h, deltas]), "bbd");
      assert.equal(format, ms === captureMs && hz === apRate ? "fms8-ap" : "fms8");
      assert.equal(input.length, (format === "fms8-ap" ? apRate : rate) * captureMs / 1000);
      assert.ok(input.every((value, i) => value === deltas[i]));
      verifyPattern(run(input, format), pal);
    });
  }

  test(`standalone N3 decoder: ${pal ? "PAL" : "NTSC"} from phase and signed I/Q`, () => {
    const ph = pattern(pal);
    const field = run(ph);
    assert.equal(field.nv12.length, pal ? 276480 : 230400);
    verifyPattern(field, pal);
    const sine = Int16Array.from({ length: 256 }, (_, i) => Math.round(12000 * Math.sin(i * Math.PI / 128)));
    const iq = new Int16Array(ph.length * 2);
    for (let i = 0; i < ph.length; i++) {
      iq[i * 2] = sine[(ph[i] + 64) & 255];
      iq[i * 2 + 1] = sine[ph[i]];
    }
    verifyPattern(run(new Uint8Array(iq.buffer), "cs16"), pal);
  });
}

test("N3 MRC lowers phase noise compared to two live lanes and resets on each lane change", t => {
  const work = tmpDir("tw-n3-diversity-");
  t.after(() => rmSync(work, { recursive: true, force: true }));
  const out = join(work, "diversity");
  ccSanitized(out, "mods/analog/test/n3-diversity.c", ["-std=gnu11", "-O3"],
    ["mods/analog/view/mrc4.c", "mods/analog/view/iqlp.c", "-lm"]);
  t.diagnostic(execFileSync(out, { encoding: "utf8", timeout: 5000 }).trim());
});

function fourInputs(pal: boolean) {
  const ph = pattern(pal);
  const iq = Buffer.alloc(ph.length * 8);
  const sine = Int8Array.from({ length: 256 }, (_, i) => Math.round(95 * Math.sin(i * Math.PI / 128)));
  for (let i = 0; i < ph.length; i++) {
    for (let j = 0; j < 4; j++) {
      const angle = ph[i] + 59 * j;
      iq[8*i + 2*j] = sine[(angle + 64) & 255];
      iq[8*i + 2*j + 1] = sine[angle & 255];
    }
  }
  return iq;
}

test("N3 IQ8x4 combines aligned lanes, survives a stuck pair and recovers in the same stream", async () => {
  const iq = fourInputs(false);
  const { input, format } = await recording(new Blob([iq]), "iq8x4");
  assert.equal(format, "iq8x4");
  verifyPattern(run(input, format), false);
  // A saturated pair can have more power than either live antenna.
  for (let i = 0; i < iq.length; i += 8) iq.writeUInt32LE(0x7f80807f, i);
  verifyPattern(run(iq, format), false);
  const pal = fourInputs(true);
  verifyPattern(run(pal, format), true);
  const unlocked = Buffer.alloc(rate / 10 * 8);
  for (let i = 0; i < unlocked.length; i += 16) unlocked.fill(85, i, i + 8);
  const stream = Buffer.concat([input, iq, unlocked, Buffer.alloc(2048 * 8), pal]);
  const r = spawnSync(bin, ["stream-iq8x4"], { input: stream, maxBuffer: 12 * 1024 * 1024, timeout: 30000 });
  assert.equal(r.status, 0, r.stderr.toString());
  async function* packets() { yield r.stdout; }
  let ntsc = 0, palCount = 0, gap = false;
  for await (const field of previewFields(packets())) {
    if (field?.standard === "NTSC") ntsc++;
    if (!field && ntsc >= 16) gap = true;
    if (field?.standard === "PAL" && gap) palCount++;
  }
  assert.ok(ntsc >= 16 && palCount >= 5, JSON.stringify({ ntsc, gap, palCount }));
  await assert.rejects(recording(new Blob([iq.subarray(1)]), "iq8x4"), /at least/);
  for (const mode of ["iq8x4", "stream-iq8x4"]) {
    const short = spawnSync(bin, [mode], { input: iq.subarray(0, 127) });
    assert.equal(short.status, 3);
    assert.equal(short.stdout.length, 0);
  }
});

test("N3 times out a stalled live producer and marks moving inputs without sync as lost", async () => {
  const child = spawn(bin, ["stream-iq8x4"], { timeout: timeoutMs + 5000 });
  const stopped = new Promise<number | null>((resolve, reject) => {
    child.on("error", reject);
    child.on("close", resolve);
  });
  child.stdin.write(Buffer.alloc(7));
  assert.equal(await stopped, 3);
  const moving = Buffer.alloc(rate / 10 * 8);
  for (let i = 0; i < moving.length; i += 16) moving.fill(85, i, i + 8);
  const r = spawnSync(bin, ["stream-iq8x4"], { input: moving });
  assert.equal(r.status, 0, r.stderr.toString());
  assert.equal(r.stdout.toString(), "NONE");
});

test("N3 rejects broken BBD1 metadata before reading the payload", async () => {
  const h = Buffer.alloc(40);
  await assert.rejects(recording(new Blob([h]), "bbd"), /Expected/);
  h.write("BBD1");
  h.writeUInt32LE(1, 4);
  h.writeBigUInt64LE(1n << 32n, 8);
  await assert.rejects(recording(new Blob([h]), "bbd"), /sample length/);
  h.writeBigUInt64LE(0n, 8);
  await assert.rejects(recording(new Blob([h]), "bbd"), /at least/);
  h.writeUInt32LE(0xffffffff, 24);
  await assert.rejects(recording(new Blob([h]), "bbd"), /event table/);
});

test("N3 never reports a picture from a carrier, a lost signal or a partial window", () => {
  const ph = pattern(true);
  ph.fill(0, ph.length / 2);
  assert.throws(() => run(ph), /No stable/);
  assert.throws(() => run(ph.fill(0)), /No stable/);
  const r = spawnSync(bin, ["phase8"], { input: ph.subarray(1) });
  assert.equal(r.status, 3);
  assert.equal(r.stdout.length, 0);
  assert.throws(() => decodedField(Buffer.from("NTSC")), /Incomplete/);
  for (const format of ["fms8", "fms8-ap"] as const) {
    const raw = Buffer.alloc((format === "fms8" ? rate : apRate) * captureMs / 1000);
    assert.throws(() => run(raw, format), /No stable/);
    assert.throws(() => run(raw.fill(128), format), /No stable/);
    const short = spawnSync(bin, [format], { input: raw.subarray(1) });
    assert.equal(short.status, 3);
    assert.equal(short.stdout.length, 0);
  }
});

test("N3 never publishes stale rows when sync repeats before the last active line", () => {
  // A 220-line field clears the line-sync threshold but cannot fill a 240-row picture.
  const ph = pattern(false);
  const period = Math.round(220 * rate / 15734.2657);
  for (let i = period; i < ph.length; i++) ph[i] = ph[i - period];
  assert.throws(() => run(ph), /No stable/);
});

test("install, verify, decode and remove in an isolated shell without a receiver", async () => {
  const binary = readFileSync(bin), sha = await sha256Hex(binary);
  const prefix = targets.zv300.analog.decoder.prefix;
  const local = (s: string) => s.replaceAll(prefix, join(dir, "tw-"));
  let corrupt = false, uploads = 0, collision = false;
  const installed = local(prefix + sha);
  const decoder = n3Decoder({
    async sh(cmd) {
      if (cmd.startsWith("getprop")) return { code: 0, out: "e3t_zv300\nzv300\n29024\narm64-v8a\n01.00.0900\n\n" };
      const r = spawnSync("sh", ["-c", local(cmd)], { encoding: "utf8" });
      return { code: r.status ?? -1, out: r.stdout };
    },
    async push(path, data, mode) {
      assert.ok(path.startsWith(prefix));
      uploads++;
      assert.equal(mode, 0o700);
      writeFileSync(local(path), corrupt ? data.subarray(0, 4) : data, { mode: 0o644, flag: "wx" });
      if (collision) writeFileSync(installed, "other upload", { flag: "wx" });
    },
    async exchange(cmd, input) {
      const r = spawnSync("sh", ["-c", local(cmd)], { input });
      if (r.status) throw new Error("Verification failed");
      return r.stdout;
    },
  }, sha);
  assert.deepEqual(await decoder.status(), { installed: false, firmware: "01.00.0900" });
  corrupt = true;
  await assert.rejects(decoder.install(binary), /Verification failed/);
  assert.deepEqual(readdirSync(dir), ["decoder"]);
  corrupt = false;
  verifyPattern(await decoder.install(binary), true);
  assert.equal(statSync(installed).mode & 0o777, 0o700);
  assert.equal((await decoder.status()).installed, true);
  verifyPattern(await decoder.install(binary), true);
  assert.equal(uploads, 2);
  verifyPattern(await decoder.decode("phase8", pattern(false)), false);
  verifyPattern(await decoder.decode("iq8x4", fourInputs(true)), true);
  await decoder.remove();
  assert.deepEqual(readdirSync(dir), ["decoder"]);
  collision = true;
  await assert.rejects(decoder.install(binary), /could not be confirmed/);
  assert.equal(readFileSync(installed, "utf8"), "other upload");
  rmSync(installed);
  assert.deepEqual(readdirSync(dir), ["decoder"]);
  symlinkSync(bin, local(prefix + sha));
  await assert.rejects(decoder.install(binary), /No file was replaced/);
  await assert.rejects(decoder.remove(), /removal/);
  assert.equal(uploads, 3);
});

const cross = ["aarch64-linux-gnu-gcc", "qemu-aarch64"].every(tool =>
  spawnSync("sh", ["-c", `command -v ${tool}`]).status === 0);
test("SHM3 requires fresh commits and only publishes complete fields from valid slots", () => {
  const slotSize = 640 * 576 * 4, offset = 512 + 16 * 640 * 4;
  const data = Buffer.alloc(offset + 3 * slotSize);
  const put = (at: number, n: number) => data.writeUInt32LE(n, at);
  [0x53484d33, 1, 512, 3, 640, 576, 640, 16, 0, 1, 2, 0, 1].forEach((v, i) => put(i * 4, v));
  data.fill(255, offset + 2 * slotSize);
  const probe = () => execFileSync(bin, ["probe-shared"], { encoding: "utf8" }).trim();
  const reader = join(dir, "reader");
  ccSanitized(reader, "mods/analog/n3/decoder.c", [...flags, "mods/analog/test/n3-shared.c",
    "-Wl,--wrap=pread,--wrap=usleep"]);
  function read(action: string, torn = false) {
    const r = spawnSync(reader, [action], { timeout: 3000, env: { ...process.env, N3_TORN: torn ? "1" : "" } });
    assert.equal(r.status, action === "probe-shared" ? 0 : 3, r.stderr?.toString());
    return r.stdout;
  }
  try {
    writeFileSync(shared, data);
    assert.equal(probe(), "UNAVAILABLE");
    assert.equal(read("probe-shared").toString().trim(), "SHARED");
    for (const rows of [240, 576]) {
      [3, 640, rows, 640, rows === 240 ? 480 : rows, rows === 240 ? 1 : 0, rows]
        .forEach((v, i) => put(256 + 4 * i, v));
      writeFileSync(shared, data);
      const frame = decodedField(read("preview-shared"));
      assert.equal(frame.standard, rows === 240 ? "NTSC" : "PAL");
      assert.equal(frame.nv12[0], 235);
    }
    assert.equal(read("preview-shared", true).subarray(0, 4).toString(), "NONE");
    put(280, 128);
    writeFileSync(shared, data);
    assert.equal(read("preview-shared").subarray(0, 4).toString(), "NONE");
    put(40, 3);
    writeFileSync(shared, data);
    assert.equal(probe(), "UNAVAILABLE");
    writeFileSync(shared, data.subarray(0, 512));
    assert.equal(probe(), "UNAVAILABLE");
    rmSync(shared);
    symlinkSync(bin, shared);
    assert.equal(probe(), "UNAVAILABLE");
  } finally { rmSync(shared, { force: true }); rmSync(reader, { force: true }); }
});

test("N3 panel requests only VIDEO0 for locked fields and releases it on failure", () => {
  const out = join(dir, "panel"), { panel } = targets.zv300.analog.decoder;
  ccSanitized(out, "mods/analog/n3/decoder.c", [...flags, "mods/analog/test/n3-panel.c",
    "-DN3_BUILD", "-DN3_ION=\"ion\"", "-DN3_DISPLAY=\"display\"", "-DN3_BENCH_MS=100",
    `-DN3_PLANE=${panel.plane}`, `-DN3_WIDTH=${panel.width}`, `-DN3_HEIGHT=${panel.height}`,
    "-rdynamic", "-Wl,--wrap=dlopen"], ["-ldl"]);
  const ntsc = pattern(false);
  for (const [scenario, result] of Object.entries({
    ntsc: "OK", pal: "OK", busy: "BUSY", other: "PLANE", silent: "NO_SIGNAL",
    oom: "MEMORY", push: "PUSH", close: "OK",
  })) {
    const input = scenario === "silent" ? Buffer.alloc(ntsc.length) : scenario === "pal" ? pattern(true) : ntsc;
    const r = spawnSync(out, ["panel-phase8"], {
      input, env: { ...process.env, N3_PANEL_TEST: scenario }, timeout: 5000,
    });
    assert.equal(r.status, result === "OK" && scenario !== "close" ? 0 : 4, r.stderr?.toString());
    assert.equal(r.stdout.toString().trim(),
      `PANEL ${result} frames=${Number(result === "OK")} cycles=0 cleanup=${scenario === "close" ? "ion" : "ok"}`, scenario);
  }
});

test("N3 BT.601 color bars and ARM64 chroma rounding", async t => {
  const src = "mods/analog/test/n3-nv12.c", out = join(dir, "colors");
  ccSanitized(out, src, ["-O3", "-DN3_SCALAR"]);
  const reference = execFileSync(out);
  assert.deepEqual([...reference.subarray(0, 10)], [16,16,235,235,82,82,144,144,41,41]);
  const uv = 640 * 288;
  assert.deepEqual([...reference.subarray(uv, uv + 10)], [128,128,128,128,90,240,54,34,240,110]);
  await t.test("NEON matches every byte in a PAL field", { skip: cross ? false : "needs ARM64 cross tools" }, () => {
    execFileSync("aarch64-linux-gnu-gcc", ["-O3", "-static", "-o", out, src]);
    assert.ok(execFileSync("qemu-aarch64", [out]).equals(reference));
  });
});

test("read-only N3 input probe and continuous sync, loss and recovery", async t => {
  const fake = join(dir, "sdr");
  ccSanitized(fake, "mods/analog/n3/decoder.c", [...flags, "mods/analog/test/n3-sdr.c",
    "-Wl,--wrap=open,--wrap=ioctl,--wrap=fstat"]);
  function sdr(scenario: string, input?: Uint8Array) {
    return spawnSync(fake, [input ? "preview" : "probe"], {
      input, env: { ...process.env, N3_TEST: scenario }, maxBuffer: 4 * 1024 * 1024, timeout: 15000,
    });
  }
  for (const [name, status] of Object.entries({
    absent: "UNAVAILABLE", file: "UNAVAILABLE", external: "UNSUPPORTED", "stream-only": "UNSUPPORTED",
    rf: "UNSUPPORTED", "bad-format": "FORMAT", oversize: "FORMAT", "bad-rate": "RATE", low: "READY",
  })) {
    const r = sdr(name);
    assert.equal(r.status, 0, r.stderr?.toString());
    assert.equal(r.stdout.toString().trim(), status, name);
    if (status !== "READY") assert.equal(sdr(name, new Uint8Array()).status, 3);
  }
  assert.equal(sdr("CU8", Uint8Array.of(0)).status, 3);
  const ph = pattern(false), pal = pattern(true);
  const sine = Int8Array.from({ length: 256 }, (_, i) => Math.round(100 * Math.sin(i * Math.PI / 128)));
  for (const fmt of ["CS8", "CU8", "CU16"]) {
    await t.test(fmt, async () => {
      const stream = Buffer.concat([ph, Buffer.alloc(ph.length), pal, pal]);
      const iq = fmt === "CU16" ? new Uint16Array(stream.length * 2) : new Uint8Array(stream.length * 2);
      const gain = fmt === "CU16" ? 256 : 1, offset = fmt === "CS8" ? 0 : 128;
      for (let i = 0; i < stream.length; i++) {
        iq[i * 2] = (sine[(stream[i] + 64) & 255] + offset) * gain;
        iq[i * 2 + 1] = (sine[stream[i]] + offset) * gain;
      }
      const r = sdr(fmt, new Uint8Array(iq.buffer));
      assert.equal(r.status, 3, r.stderr?.toString()); // input disconnected
      async function* chunks() {
        yield r.stdout.subarray(0, 1);
        yield r.stdout.subarray(1, 73);
        yield r.stdout.subarray(73);
      }
      const fields = [];
      for await (const field of previewFields(chunks())) fields.push(field);
      assert.deepEqual(fields.map(f => f?.standard), ["NTSC", undefined, "PAL", "PAL"]);
      verifyPattern(fields[0]!, false);
      verifyPattern(fields[3]!, true);
    });
  }
});
