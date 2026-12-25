// The N3 daemon's Analog stream from a radio that waits for every request with only 4.65 ms of samples in hand.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";
import { buildWithRadio } from "./n3-radio.ts";

hostC.test("the N3 receiver loses no samples when it is kept waiting, and every gain step goes out once", t => {
  const dir = tmpDir("tg-n3-stream-");
  const r = spawnSync(buildWithRadio(dir, "mods/analog/test/n3-stream.c"), [dir], { encoding: "utf8", timeout: 20_000 });
  assert.equal(r.status, 0, r.stdout.slice(-2000) + r.stderr);
  t.diagnostic(r.stdout.trim().split("\n").at(-1)!);
});
