// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { g2ScreenFlags } from "#core/g2analog.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const { test, before, after } = linuxC;
const dir = tmpDir("tw-g2-screen-");
const bin = join(dir, "screen");
before(() => ccSanitized(bin, "mods/analog/test/g2-screen.c", [
  "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O3", "-DCVBS_OUT_YUV",
  ...g2ScreenFlags(), "mods/analog/g2/screen.c", "-rdynamic", "-Wl,--wrap=dlopen",
], ["-ldl"]));
after(() => rmSync(dir, { recursive: true, force: true }));

function check(scenario: string, status: number) {
  const r = spawnSync(bin, [scenario], { timeout: 5000, encoding: "utf8" });
  assert.ifError(r.error);
  assert.equal(r.status, status, `${scenario} ${r.stderr}`);
  assert.equal(r.stdout + r.stderr, "", scenario);
}

test("G2 VIDEO0 stays closed before lock and refuses other products and builds", () => {
  check("idle", 0);
  for (const scenario of ["wrong", "unknown", "build"]) check(scenario, 4);
});

test("G2 VIDEO0 presents NTSC and PAL, blanks on loss and disconnect, and preserves signal handlers", () => {
  check("live", 0);
  check("fallback", 0);
  check("disconnect", 3);
});

test("G2 VIDEO0 leaves busy planes and queued buffers alone and reports HAL failures", () => {
  for (const scenario of ["busy", "other", "sync", "push", "stall", "release"]) check(scenario, 4);
});
