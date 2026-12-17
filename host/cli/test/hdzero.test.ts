// The actual TWGlass mod must remain optional and independent of Analog.
import assert from "node:assert/strict";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { modMaturity, supportsFirmware } from "#core/mod/manifest.ts";
import { discoverMods, modsForBuild } from "../src/build.ts";
import { commands, DEV } from "../src/registry.ts";
import { checkLivePicture, liveDiagnosis } from "../src/n3hdzero.ts";

const mods = discoverMods(fileURLToPath(new URL("../../..", import.meta.url)));
const hasHDZero = (selection: typeof mods) => selection.some(m => m.manifest.id === "hdzero");

test("HDZero ships in the beta picker and builds with or without Analog", () => {
  assert.ok(hasHDZero(modsForBuild(mods)));
  assert.ok(hasHDZero(modsForBuild(mods, { experimental: true })));
  const solo = modsForBuild(mods, { only: ["hdzero"] });
  assert.ok(hasHDZero(solo));
  assert.ok(!solo.some(m => m.manifest.id === "analog"));
  const both = modsForBuild(mods, { only: ["hdzero", "analog"] });
  assert.ok(hasHDZero(both) && both.some(m => m.manifest.id === "analog"));
});

test("HDZero targets G3 firmware 01.00.1600 and defaults to CPU", () => {
  const m = mods.find(m => m.manifest.id === "hdzero")!.manifest;
  assert.equal(modMaturity(m), "beta");
  assert.equal(m.default, false);
  assert.equal(m.config?.engine.default, "CPU");
  assert.deepEqual(m.config?.engine.options, ["CPU", "Sparrow2 DSP"]);
  assert.equal(m.config?.band.default, "Auto");
  assert.deepEqual(m.config?.band.options, ["Auto", "Wide", "Narrow"]);
  assert.ok(supportsFirmware(m, "zv902", "01.00.1600"));
  assert.ok(!supportsFirmware(m, "zv902", "01.00.1500"));
  assert.ok(!supportsFirmware(m, "other", "01.00.1600"));
});

test("N3 live reception requires an explicit bench session separate from builds and replay", async () => {
  const cmd = DEV + "n3-hdzero";
  const reject = (flags: string[], pos: string[], reason: RegExp) => assert.rejects(async () => {
    await commands[cmd].run({ cmd, flags: new Map(flags.map(f => [f, true as const])), pos, json: false }, () => {});
  }, reason);
  await reject(["live"], [], /--bench/);
  await reject(["continuous"], [], /tg dev n3-hdzero/);
  await reject(["live", "continuous"], [], /--bench/);
  await reject(["live", "bench", "symbols"], [], /tg dev n3-hdzero/);
  await reject(["symbols"], ["narrow", "17000000", "input.iqp"], /tg dev n3-hdzero/);
  await reject(["symbols"], ["narrow", "15360000", "-"], /17 MS/);
  await reject(["symbols"], ["wide", "17000000", "-"], /27 MS/);
  await reject(["bench"], [], /tg dev n3-hdzero/);
  await reject(["live", "bench", "receiver"], [], /tg dev n3-hdzero/);
  await reject(["live", "bench", "panel"], [], /tg dev n3-hdzero/);
  await reject(["live", "bench"], ["wide", "27000000", "input.iqp"], /tg dev n3-hdzero/);
  await reject(["receiver"], ["narrow", "15360000", "input.cs16"], /tg dev n3-hdzero/);
});

test("a live N3 stream without a picture says where it stopped", () => {
  const none = { packets: 0, gaps: 0, resets: 0, locked: false, input_ms: 0, decode_ms: 8000, cp: 0, pilots: 0,
    frames: 0, published: 0, picture_fresh: false };
  assert.match(liveDiagnosis(none), /^No packets/);
  assert.equal(liveDiagnosis({ ...none, packets: 15000, input_ms: 7984.6, gaps: 2, resets: 2, cp: 0.081, pilots: 0.1 }),
    "No lock (prefix 0.08, pilots 0.10): 15000 packets carried 7985 ms of samples in 8000 ms, 2 gaps, 2 resets.");
  assert.match(liveDiagnosis({ ...none, packets: 10, locked: true }), /^Locked without a complete picture: 10 packets/);
});

test("N3 requires a fresh picture after signal loss even when IQ keeps flowing", () => {
  const recovered = { packets: 15031, gaps: 0, resets: 1, locked: true, input_ms: 8000, decode_ms: 8001,
    cp: 0.95, pilots: 0.96, frames: 11, published: 11, picture_fresh: true };
  checkLivePicture(recovered);
  assert.throws(() => checkLivePicture({ ...recovered, locked: false }), /11 submitted, final lock no/);
  assert.throws(() => checkLivePicture({ ...recovered, picture_fresh: false }), /No current HDZero picture/);
  assert.throws(() => checkLivePicture({ ...recovered, published: 0 }), /0 submitted/);
  assert.throws(() => checkLivePicture({ ...recovered, input_ms: 3000 }), /Incomplete/);
  assert.throws(() => checkLivePicture({ ...recovered, decode_ms: 3000 }), /Incomplete/);
});
