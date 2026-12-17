import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { readFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const src = "mods/hdzero/test/n3-panel.c";
const flags = ["-O3", "-std=gnu11", "-Wall", "-Wextra", "-Imods/analog/n3/analog-n3/mods/mods/sdr-view",
  "-DN3_BENCH_MS=300", "-DN3_CAPTURE_MS=20"];

linuxC.test("N3 HDZero rotates complete 4:3 pictures and leaves an existing receiver alone", () => {
  const dir = tmpDir("tg-hdz-panel-");
  try {
    const out = join(dir, "display"), video = join(dir, "shm");
    ccSanitized(out, src, [...flags, `-DN3_ANALOG_VIDEO=${JSON.stringify(video)}`]);
    const stdout = execFileSync(out, { timeout: 5000, stdio: "pipe" });
    assert.equal(stdout.length, 0);
    assert.equal(readFileSync(video, "utf8"), "active");
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

const cross = ["aarch64-linux-gnu-gcc", "qemu-aarch64"].every(t => spawnSync(t, ["--version"]).status === 0);
linuxC.test("N3 HDZero NEON conversion matches the reference for all picture sizes", {
  skip: cross ? false : "needs aarch64-linux-gnu-gcc and qemu-aarch64",
}, () => {
  const dir = tmpDir("tg-hdz-colors-");
  try {
    const out = join(dir, "display");
    execFileSync("aarch64-linux-gnu-gcc", ["-static", ...flags, '-DN3_ANALOG_VIDEO="unused"', src, "-o", out]);
    execFileSync("qemu-aarch64", [out, "colors"], { timeout: 30_000 });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
