import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { once } from "node:events";
import { mkdirSync, readFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { setTimeout as wait } from "node:timers/promises";
import { targets } from "#core/targets.ts";
import { g2AnalogFlags } from "#core/g2analog.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";
import { pattern, previewFields, verifyPattern } from "../web/decoder.ts";
import { fmPattern } from "./fm-pattern.ts";

const { test, before, after } = linuxC;
const dir = tmpDir("tw-g2-");
const bin = join(dir, "g2");
const canvasBin = join(dir, "g2-canvas");
const canvasDir = join(dir, "odji");
const { rates, pigeon } = targets.zv900.analog;

const flags = [
  "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O3", "-DCVBS_OUT_YUV",
  ...g2AnalogFlags(), "-UG2_DIR", `-DG2_DIR=${JSON.stringify(canvasDir)}`,
  "mods/analog/g2/canvas.c", "mods/analog/g2/pigeon.c",
  // Reuse the read-only Linux SDR fixture. It rejects every unexpected ioctl.
  "-DN3_SOURCE=G2_SOURCE", "-DN3_MAX_BUFFER=G2_MAX_BUFFER", `-DN3_RATE=${rates[0]}`,
  "mods/analog/test/n3-sdr.c", "-Wl,--wrap=open,--wrap=ioctl,--wrap=fstat",
  "mods/analog/view/fm_cvbs_demod.c",
];
before(() => {
  mkdirSync(canvasDir, { recursive: true });
  ccSanitized(bin, "mods/analog/g2/receiver.c", flags, ["-lm"]);
  ccSanitized(canvasBin, "mods/analog/g2/receiver.c", [
    "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O3", "-DCVBS_OUT_YUV",
    ...g2AnalogFlags(), "-UG2_DIR", `-DG2_DIR=${JSON.stringify(canvasDir)}`,
    "mods/analog/g2/canvas.c", "mods/analog/g2/pigeon.c", "mods/analog/view/fm_cvbs_demod.c",
  ], ["-lm"]);
});
after(() => rmSync(dir, { recursive: true, force: true }));

function run(hz: number, scenario: string, input?: Uint8Array) {
  const result = spawnSync(bin, [input ? "check" : "probe"], {
    input, env: { ...process.env, N3_TEST: scenario, TEST_SDR_HZ: String(hz) }, timeout: 15000,
  });
  assert.ifError(result.error);
  return { code: result.status, out: result.stdout.toString().trim() };
}

function samples(hz: number, pal: boolean, ms = 1000) {
  const ph = pattern(pal, hz, ms);
  const sine = Int8Array.from({ length: 256 }, (_, i) => Math.round(100 * Math.sin(i * Math.PI / 128)));
  const iq = Buffer.allocUnsafe(2 * ph.length);
  for (let i = 0; i < ph.length; i++) {
    iq[2*i] = 128 + sine[(ph[i]+64) & 255];
    iq[2*i+1] = 128 + sine[ph[i]];
  }
  return iq;
}

test("G2 synthetic CPU benchmark operates without a radio and labels every result", () => {
  const r = spawnSync(bin, ["bench"], { encoding: "utf8", timeout: 15000 });
  assert.equal(r.status, 0, r.stdout);
  const lines = r.stdout.trim().split("\n");
  assert.equal(lines.length, rates.length);
  for (const [i, hz] of rates.entries()) {
    assert.ok(lines[i].startsWith(`SYNTHETIC rate=${hz} `));
    assert.match(lines[i], /PAL=4\d decode_ms=\d+ input_ms=1000$/);
  }
});

test("G2 probe rejects USB SDRs, non-radio inputs, unsupported rates and incomplete reads", () => {
  for (const scenario of ["absent", "file", "external", "stream-only", "rf", "oversize", "bad-format"])
    assert.equal(run(rates[0], scenario).code, 1, scenario);
  assert.deepEqual(run(123456, "CU8"), { code: 1, out: "RATE" });
  assert.equal(run(rates[0], "CU8", Buffer.alloc(1)).code, 3);
  assert.equal(run(rates[0], "CU8", Buffer.alloc(2000)).code, 3);
});

for (const hz of rates) {
  test(`G2 ${hz} samples/s: sustained NTSC and PAL at field cadence`, () => {
    assert.deepEqual(run(hz, "CU8"), { code: 0, out: `SDR_INPUT rate=${hz}` });
    for (const pal of [false, true]) {
      const r = run(hz, "CU8", samples(hz, pal));
      assert.equal(r.code, 0, r.out);
      assert.match(r.out, pal ? /^NTSC=0 PAL=4[0-9] final=PAL$/ : /^NTSC=5[0-9] PAL=0 final=NTSC$/);
    }
  });
}

test("Pigeon FM-S8 replay produces NTSC and PAL fields at both rates without a radio", () => {
  for (const hz of [pigeon.rate, pigeon.lumaRate]) {
    const args = ["frame", "--fms8"];
    if (hz === pigeon.lumaRate) args.push("--7m68");
    for (const pal of [false, true]) {
      const input = fmPattern(pal, hz, 1000);
      const r = spawnSync(bin, args, { input, timeout: 15000 });
      assert.ifError(r.error);
      assert.equal(r.status, 0, r.stderr.toString());
      const h = pal ? 288 : 240;
      const start = r.stdout.indexOf("\nFRAME\n") + 7;
      assert.ok(start > 7);
      assert.equal(r.stdout.length, start + 640 * h * 2);
      const mid = start + 640 * h / 2;
      assert.ok(r.stdout[mid + 160] > 180 && r.stdout[mid + 480] < 70);
      if (hz === pigeon.lumaRate) assert.ok(r.stdout.subarray(start + 640 * h).every(c => c === 128));
    }
  }
});

test("Pigeon rejects incomplete samples, carriers and conflicting sources", () => {
  for (const [bytes, code] of [[17, 3], [pigeon.lumaRate, 5]]) {
    const r = spawnSync(bin, ["frame", "--fms8", "--7m68"], { input: Buffer.alloc(bytes), timeout: 10000 });
    assert.equal(r.status, code);
    assert.equal(r.stdout.length, 0);
  }
  for (const args of [["check", "--7m68"], ["panel", "--fms8"], ["probe", "--fms8"],
    ["check", "--pigeon", "/dev/null", "--fms8"], ["-d", "--freq", "6000", "/dev/null"]])
    assert.equal(spawnSync(bin, args).status, 2, args.join(" "));
});

test("G2 sends complete NV12 previews to the web and reports the end of sample input", async () => {
  for (const pal of [false, true]) {
    const input = fmPattern(pal, pigeon.rate, 300);
    const r = spawnSync(bin, ["preview", "--fms8"], { input, timeout: 10000, maxBuffer: 4000000 });
    assert.ifError(r.error);
    assert.equal(r.status, 3);
    const chunks = async function*() {
      for (let at = 0; at < r.stdout.length; at += 8191) yield r.stdout.subarray(at, at + 8191);
    };
    let frames = 0;
    await assert.rejects(async () => {
      for await (const frame of previewFields(chunks(), "G2")) {
        if (frame) { verifyPattern(frame, pal); frames++; }
      }
    }, /No sample stream/);
    assert.ok(frames > 0);
  }
});

test("G2 display mode writes preview fields and the OSDR canvas while running", async () => {
  const input = fmPattern(false, pigeon.rate, 400);
  const child = spawn(canvasBin, ["display", "--fms8"], { stdio: ["pipe", "pipe", "pipe"], timeout: 10000 });
  const closed = once(child, "close");
  let preview = "";
  child.stdout.on("data", (d) => { preview += d.toString("latin1"); });
  try {
    // The first preview precedes the end of the synthetic input. Killing
    // the receiver with a pending write can fail the test with EPIPE.
    if (!child.stdin.write(input)) await once(child.stdin, "drain");
    for (let i = 0; i < 80 && !preview.includes("NTSC"); i++) await wait(50);
    assert.ok(preview.includes("NTSC"), preview.slice(0, 40));
    const image = readFileSync(join(canvasDir, pigeon.canvas));
    assert.equal(image.readUInt32LE(0), 0x5244534f);
    assert.equal(image.readUInt32LE(12) & 1, 0);
    let bright = 0;
    for (let x = 0; x < 640; x++)
      if (image.readUInt32LE(64 + (180 * 640 + x) * 4) !== 0xff000000) bright++;
    assert.ok(bright > 10, "canvas carries the field");
  } finally {
    child.kill("SIGKILL");
    await closed;
  }
});

test("G2 pattern mode publishes a moving bar on the shared canvas", async () => {
  const child = spawn(canvasBin, ["pattern", "--ms", "2000"], { timeout: 10000 });
  const closed = once(child, "close");
  try {
    let found = false;
    for (let i = 0; i < 40 && !found; i++) {
      await wait(50);
      try {
        const image = readFileSync(join(canvasDir, pigeon.canvas));
        if (image.length === 64 + 640 * 360 * 4 && image.readUInt32LE(12) % 2 === 0) {
          for (let x = 0; x < 640; x++)
            if (image.readUInt32LE(64 + (120 * 640 + x) * 4) > 0xffff0000) { found = true; break; }
        }
      } catch { /* file not created yet */ }
    }
    assert.ok(found, "moving bar reached the canvas");
  } finally {
    child.kill("SIGTERM");
    await closed;
  }
});

test("G2 rejects wideband noise at every candidate sample rate", () => {
  let seed = 724;
  for (const hz of rates) {
    const noise = Buffer.allocUnsafe(hz * 2);
    for (let i = 0; i < noise.length; i++) {
      seed = (Math.imul(seed, 1664525) + 1013904223) | 0;
      noise[i] = seed >>> 24;
    }
    assert.deepEqual(run(hz, "CU8", noise), { code: 5, out: "NTSC=0 PAL=0 final=NONE" });
  }
});

test("G2 clears lost video, rejects a carrier and reacquires the other standard", () => {
  const hz = rates[1];
  const dead = Buffer.alloc(hz * 2, 128);
  assert.deepEqual(run(hz, "CU8", dead), { code: 5, out: "NTSC=0 PAL=0 final=NONE" });
  samples(hz, false, 300).copy(dead);
  const lost = run(hz, "CU8", dead);
  assert.equal(lost.code, 5, lost.out);
  assert.match(lost.out, /^NTSC=[1-9]\d* PAL=0 final=NONE$/);
  samples(hz, true, 500).copy(dead, hz);
  const back = run(hz, "CU8", dead);
  assert.equal(back.code, 0, back.out);
  assert.match(back.out, /^NTSC=[1-9]\d* PAL=[1-9]\d* final=PAL$/);
});

test("G2 headless snapshot emits one complete 4:3 field and no stale image on loss", () => {
  const hz = rates[1];
  function frame(input: Uint8Array, scenario = "CU8") {
    const r = spawnSync(bin, ["frame"], {
      input, env: { ...process.env, N3_TEST: scenario, TEST_SDR_HZ: String(hz) }, timeout: 15000,
    });
    assert.ifError(r.error);
    return r;
  }
  for (const pal of [false, true]) {
    const h = pal ? 288 : 240;
    const header = Buffer.from(`YUV4MPEG2 W640 H${h} F${pal ? "50:1 Ip A3:5" : "60000:1001 Ip A1:2"} C422\nFRAME\n`);
    const input = samples(hz, pal);
    const r = frame(input);
    assert.equal(r.status, 0);
    assert.deepEqual(r.stdout.subarray(0, header.length), header);
    assert.equal(r.stdout.length, header.length + 640 * h * 2);
    const mid = header.length + 640 * h / 2;
    assert.ok(r.stdout[mid + 160] > 180 && r.stdout[mid + 480] < 70);
    // Changing the first lines of a new field cannot alter the previous one.
    input.fill(0, input.length - hz * 2 * 5 / 1000);
    const partial = frame(input);
    assert.equal(partial.status, 0);
    assert.ok(partial.stdout.equals(r.stdout));
  }
  const lost = Buffer.alloc(hz * 2, 128);
  samples(hz, false, 300).copy(lost);
  const blank = frame(lost);
  assert.equal(blank.status, 5);
  assert.equal(blank.stdout.length, 0);
  const absent = frame(Buffer.alloc(0), "absent");
  assert.equal(absent.status, 1);
  assert.equal(absent.stdout.length, 0);
});

test("G2 SDL surface shows NTSC, clears on loss, then shows PAL and exits", t => {
  const cflags = spawnSync("pkg-config", ["--cflags", "sdl2"], { encoding: "utf8" });
  const ldflags = spawnSync("pkg-config", ["--libs", "sdl2"], { encoding: "utf8" });
  if (cflags.status !== 0 || ldflags.status !== 0) return t.skip("needs SDL2 development files");
  const view = join(dir, "view"), hz = rates[1];
  ccSanitized(view, "mods/analog/g2/receiver.c", [
    ...flags, "-DG2_SDL", "mods/analog/g2/display.c", "mods/analog/test/g2-display.c",
    "-Wl,--wrap=SDL_RenderPresent", ...cflags.stdout.trim().split(/\s+/),
  ], [...ldflags.stdout.trim().split(/\s+/), "-lm"]);
  const r = spawnSync(view, ["view"], {
    input: Buffer.concat([samples(hz, false, 300), Buffer.alloc(hz * 2 / 5, 128), samples(hz, true, 500)]),
    env: { ...process.env, N3_TEST: "CU8", TEST_SDR_HZ: String(hz), SDL_VIDEODRIVER: "dummy", SDL_RENDER_DRIVER: "software" },
    encoding: "utf8", timeout: 15000,
  });
  assert.equal(r.status, 0, r.stderr);
  assert.equal(r.stdout, "CLEAR\nPICTURE\nCLEAR\nPICTURE\n");
});
