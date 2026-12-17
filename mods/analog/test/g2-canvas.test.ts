// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, linkSync, mkdirSync, readFileSync, rmSync, symlinkSync, unlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const { before, beforeEach, after, test } = linuxC;
const dir = tmpDir("tw-g2-canvas-");
const parent = join(dir, "odji"), path = join(parent, "canvas"), bin = join(dir, "check");
before(() => ccSanitized(bin, "mods/analog/test/g2-canvas.c", [
  "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O3", "-DCVBS_OUT_YUV",
  `-DG2_DIR=${JSON.stringify(parent)}`, '-DG2_CANVAS="canvas"', "mods/analog/g2/canvas.c",
]));
beforeEach(() => {
  rmSync(parent, { recursive: true, force: true });
  mkdirSync(parent);
});
after(() => rmSync(dir, { recursive: true, force: true }));

test("G2 keeps the OpenDJI mapping and lock, scales NTSC and PAL, and clears on loss or exit", () => {
  execFileSync(bin);
});

test("G2 refuses unrelated files, symbolic links and hard-linked canvases without writing", () => {
  const other = join(dir, "other");
  const data = Buffer.alloc(64 + 640 * 360 * 4);
  for (const size of [0, 64, data.length]) {
    const bytes = data.subarray(0, size);
    writeFileSync(path, bytes);
    execFileSync(bin, ["refuse"]);
    assert.ok(readFileSync(path).equals(bytes));
  }
  unlinkSync(path);
  [0x5244534f, 640, 360, 14, 1, 0, 0, 0, 0, 1].forEach((word, i) => data.writeUInt32LE(word, i * 4));
  writeFileSync(other, data);
  for (const link of [symlinkSync, linkSync]) {
    link(other, path);
    execFileSync(bin, ["refuse"]);
    assert.ok(readFileSync(other).equals(data));
    unlinkSync(path);
  }
});

test("G2 does not follow a symlink in place of the display directory", () => {
  rmSync(parent, { recursive: true, force: true });
  symlinkSync(dir, parent);
  execFileSync(bin, ["refuse"]);
  assert.equal(existsSync(join(dir, "canvas")), false);
});
