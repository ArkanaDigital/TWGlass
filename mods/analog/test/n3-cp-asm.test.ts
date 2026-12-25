import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { tmpDir } from "../../../host/leftovers.ts";

// The kernel is ARM assembly in the radio's hook: built for ARM and run in qemu-arm, where both are installed
const haveArm = ["arm-none-eabi-gcc", "qemu-arm"].every((t) => spawnSync("sh", ["-c", `command -v ${t}`]).status === 0);
test("the N3 signal processor adds both ring words of each antenna before it takes the phase", { skip: haveArm ? false : "needs arm-none-eabi-gcc and qemu-arm" }, () => {
  const dir = tmpDir("tg-n3-cp-asm-");
  try {
    const bin = join(dir, "cp_asm");
    execFileSync("arm-none-eabi-gcc", ["-march=armv7-a", "-mthumb", "-mfloat-abi=soft", "-O2", "-ffreestanding", "-nostdlib",
      "-nostartfiles", "-static", "-o", bin, join(import.meta.dirname, "n3-cp-asm.c"), "-lgcc"], { stdio: "inherit" });
    assert.equal(spawnSync("qemu-arm", [bin], { timeout: 60_000 }).status, 0, "assembly and C differ");
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
