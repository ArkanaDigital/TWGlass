// The mod's manifest against its program, and what it agrees with a headset (bluetooth_test.c).
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { readFileSync, rmSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { hostC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { validateManifest } from "../../../host/core/src/mod/manifest.ts";
import { settingsText } from "../../../host/core/src/plan.ts";

const { after, test } = hostC;

const HERE = dirname(fileURLToPath(import.meta.url));
const TMP = tmpDir("music-mod-");
after(() => rmSync(TMP, { recursive: true, force: true }));

test("the manifest names what the program writes and understands; holding the stick left opens the player", () => {
  const manifest = validateManifest(JSON.parse(readFileSync(join(HERE, "../mod.json"), "utf8")));
  const { music } = JSON.parse(readFileSync(join(HERE, "../contract.json"), "utf8"));
  const main = readFileSync(join(HERE, "../src/main.c"), "utf8");
  assert.equal(manifest.id, music.mod);
  assert.equal(manifest.menu![0].state, `${music.mod}/${music.state}`);
  assert.deepEqual(manifest.home!.logs!.map((l) => l.file), [music.log]);
  for (const e of manifest.menu!) assert.match(main, new RegExp(`"${e.args![0]}"`));
  for (const o of manifest.config!.position.options!.slice(1)) assert.match(main, new RegExp(`is_set\\("position", "${o}"\\)`));
  assert.match(settingsText([{ manifest, files: [] }]), /^open\tmusic\tmusic\.1\tPlayer$[^]*^hold\tmusic\tmusic\.1$/m);
});

test("Bluetooth: a format every headset takes, packets, and the corrections only to the file they are made for", () => {
  execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-Werror", "-std=gnu11", "-o", join(TMP, "bluetooth"), join(HERE, "bluetooth_test.c")]);
  execFileSync(join(TMP, "bluetooth"));
});
