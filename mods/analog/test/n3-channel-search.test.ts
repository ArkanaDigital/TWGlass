// The N3 daemon's searches for the camera's channel, on a radio that writes into its own samples.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";
import { buildWithRadio } from "./n3-radio.ts";

hostC.test("the N3's channel search finds the camera, and without one it stays where it was", () => {
  const dir = tmpDir("tg-n3-search-");
  const r = spawnSync(buildWithRadio(dir, "mods/analog/test/n3-channel-search.c"), [dir], { encoding: "utf8", timeout: 20_000 });
  assert.equal(r.status, 0, r.stdout.slice(-2000) + r.stderr);
});
