import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdirSync, readFileSync, rmSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { linuxC } from "../../../../host/testing.ts";
import { tmpDir } from "../../../../host/leftovers.ts";

const { before, after, test } = linuxC;
const root = resolve(dirname(fileURLToPath(import.meta.url)), "../../../..");
const tmp = tmpDir("uiover-");
const bin = join(tmp, "driver");

before(() => {
  execFileSync("cc", ["-DTG_HOST", "-O2", "-Wall", "-Wextra", "-Wno-format-truncation", "-std=gnu11",
    "-I", join(root, "device/sdk"), "-I", join(root, "device/runtime/common"), "-I", join(root, "device/lib/ui"),
    "-o", bin, join(root, "device/core/display/test/uiover_driver.c"), join(root, "device/lib/ui/draw.c"),
    join(root, "device/runtime/common/tgc.c"), "-lm", "-lpthread"]);
});
after(() => rmSync(tmp, { recursive: true, force: true }));

test("a moving picture under an app's canvas: blended right, untouched beside it, and seen in screenshots", () => {
  mkdirSync(join(tmp, "data/tinkerglass/run/display"), { recursive: true });
  const env = { ...process.env, TG_ROOT: tmp, TG_UI_FONTS: join(root, "device/lib/ui/font"), TG_UI_DUMP: join(tmp, "frame-%03d.ppm") };
  assert.equal(execFileSync(bin, [], { env }).toString(), "luma chroma\n");
  const last = readFileSync(join(tmp, "frame-002.ppm"));
  assert.ok([0xc8, 0x3c, 0x5a].every((v, i) => Math.abs(last[last.length - 3 + i]! - v) <= 3), last.subarray(-3).toString("hex"));
});
