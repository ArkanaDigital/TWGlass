import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("N3 HDZero radio packets hold every second sample of one antenna in 8 + 8 bits, saturated", () => {
  const dir = tmpDir("tg-hdz-iqp-");
  try {
    const bin = join(dir, "iqp");
    ccSanitized(bin, "mods/hdzero/test/n3-iqp.c", ["-O3", "-std=c11", "-Wall", "-Wextra", "-Werror"]);
    execFileSync(bin, { cwd: dir, timeout: 10_000 });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

// On the radio the packer is ARM assembly (radio_iqp.h): built for ARM and run in qemu-arm, where both are installed
const haveArm = ["arm-none-eabi-gcc", "qemu-arm"].every((t) => spawnSync("sh", ["-c", `command -v ${t}`]).status === 0);
test("N3 HDZero radio packer in ARM assembly gives the bytes of its C", { skip: haveArm ? false : "needs arm-none-eabi-gcc and qemu-arm" }, () => {
  const dir = tmpDir("tg-hdz-iqp-asm-");
  try {
    const bin = join(dir, "iqp_asm");
    execFileSync("arm-none-eabi-gcc", ["-march=armv7-a", "-mthumb", "-mfloat-abi=soft", "-O2", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-nostdlib",
      "-nostartfiles", "-static", "-o", bin, join(import.meta.dirname, "n3-iqp-asm.c"), "-lgcc"], { stdio: "inherit" });
    assert.equal(spawnSync("qemu-arm", [bin], { timeout: 60_000 }).status, 0, "assembly and C differ");
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
