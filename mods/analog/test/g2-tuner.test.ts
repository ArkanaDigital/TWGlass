import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { g2AnalogFlags } from "#core/g2analog.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const { before, after, test } = linuxC;
const dir = tmpDir("tw-g2-tuner-"), bin = join(dir, "tuner");

before(() => ccSanitized(bin, "mods/analog/test/g2-tuner.c", [
  "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O2", ...g2AnalogFlags(), "-Dioctl=g2_test_ioctl",
]));
after(() => rmSync(dir, { recursive: true, force: true }));

test("G2 tunes only whole MHz within the RF range and restores the exact original units", () => {
  execFileSync(bin, ["limits"]);
});

test("G2 rejects ambiguous bands, unrepresentable units and invalid snapshots without tuning", () => {
  execFileSync(bin, ["unsupported"]);
});

test("G2 rolls back rounded tunes and retries an unverified restore", () => {
  execFileSync(bin, ["recovery"]);
});
