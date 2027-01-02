import assert from "node:assert/strict";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { BUNDLE_SCHEMA, type Bundle } from "#core/bundle.ts";
import { device } from "#core/contract.ts";
import { isAlpha, isCore, supportsFirmware } from "#core/mod/manifest.ts";
import { defaultSelection, resolveSelection } from "#core/plan.ts";
import { discoverMods, modsForBuild } from "../src/build.ts";

const mods = discoverMods(fileURLToPath(new URL("../../..", import.meta.url)));
const release = modsForBuild(mods).map(({ manifest }) => ({ manifest, files: [] }));
const bundle: Bundle = {
  meta: { schema: BUNDLE_SCHEMA, name: "tinkerglass", sdk: device.sdk, version: "0.3.0", runtime: { files: [] }, mods: release },
  files: new Map(), source: "official",
};

test("Open Avatar is the only alpha in the regular picker and requires opt-in", () => {
  assert.deepEqual(release.filter(m => isAlpha(m.manifest)).map(m => m.manifest.id), ["avatar"]);
  const avatar = release.find(m => m.manifest.id === "avatar")!.manifest;
  assert.equal(avatar.default, false);
  assert.equal(avatar.config?.fcc.default, false);
  assert.ok(!defaultSelection(bundle).includes("avatar"));
  assert.ok(!modsForBuild(mods, { only: ["hdzero"] }).some(m => m.manifest.id === "avatar"));
});

test("Open Avatar installs independently on Goggles 3 firmware 01.00.1600 only", () => {
  const { mods } = resolveSelection(bundle, ["avatar"], "01.00.1600");
  const optional = mods.filter(m => !isCore(m.manifest.id));
  assert.deepEqual(optional.map(m => m.manifest.id), ["avatar"]);
  for (const platform of ["zv300", "zv900"])
    assert.ok(!supportsFirmware(optional[0].manifest, platform, "01.00.1600"));
  for (const firmware of ["01.00.1500", "01.00.1700"])
    assert.throws(() => resolveSelection(bundle, ["avatar"], firmware), /not compatible/);
});
