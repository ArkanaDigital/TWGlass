// The actual TWGlass mod must remain optional and independent of Analog.
import assert from "node:assert/strict";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { isAlpha, supportsFirmware } from "#core/mod/manifest.ts";
import { discoverMods, modsForBuild } from "../src/build.ts";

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
  assert.ok(supportsFirmware(m, "zv902", "01.00.1600"));
  assert.ok(!supportsFirmware(m, "zv902", "01.00.1500"));
  assert.ok(!supportsFirmware(m, "other", "01.00.1600"));
});
