import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { readFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

linuxC.test("N3 HDZero publishes a complete 4:3 SHM3 picture and leaves an existing receiver alone", () => {
  const dir = tmpDir("tg-hdz-panel-");
  try {
    const out = join(dir, "display"), video = join(dir, "shm");
    ccSanitized(out, "mods/hdzero/test/n3-panel.c", ["-O2", "-std=gnu11", "-Wall", "-Wextra",
      "-Imods/analog/n3/analog-n3/mods/mods/sdr-view", "-DN3_BENCH_MS=300", "-DN3_CAPTURE_MS=20",
      `-DN3_ANALOG_VIDEO=${JSON.stringify(video)}`]);
    const stdout = execFileSync(out, { timeout: 5000, stdio: "pipe" });
    assert.equal(stdout.length, 0);
    assert.equal(readFileSync(video, "utf8"), "active");
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
