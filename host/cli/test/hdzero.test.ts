// The actual TWGlass mod must remain optional and independent of Analog.
import assert from "node:assert/strict";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { isAlpha, supportsFirmware } from "#core/mod/manifest.ts";
import { discoverMods, modsForBuild } from "../src/build.ts";
import { commands, DEV } from "../src/registry.ts";
import "../src/n3hdzero.ts";

const mods = discoverMods(fileURLToPath(new URL("../../..", import.meta.url)));
const hasHDZero = (selection: typeof mods) => selection.some(m => m.manifest.id === "hdzero");

test("HDZero is opt-in and builds with or without Analog", () => {
  assert.ok(!hasHDZero(modsForBuild(mods)));
  assert.ok(hasHDZero(modsForBuild(mods, { experimental: true })));
  const solo = modsForBuild(mods, { only: ["hdzero"] });
  assert.ok(hasHDZero(solo));
  assert.ok(!solo.some(m => m.manifest.id === "analog"));
  const both = modsForBuild(mods, { only: ["hdzero", "analog"] });
  assert.ok(hasHDZero(both) && both.some(m => m.manifest.id === "analog"));
});

test("HDZero targets G3 firmware 01.00.1600 and defaults to CPU", () => {
  const m = mods.find(m => m.manifest.id === "hdzero")!.manifest;
  assert.ok(isAlpha(m));
  assert.equal(m.default, false);
  assert.equal(m.config?.engine.default, "CPU");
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
  await reject(["bench"], [], /tg dev n3-hdzero/);
  await reject(["live", "bench", "receiver"], [], /tg dev n3-hdzero/);
  await reject(["live", "bench", "panel"], [], /tg dev n3-hdzero/);
  await reject(["live", "bench"], ["wide", "27000000", "input.iqp"], /tg dev n3-hdzero/);
  await reject(["receiver"], ["narrow", "15360000", "input.cs16"], /tg dev n3-hdzero/);
});
