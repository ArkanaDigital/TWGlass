// Exercise the command journal and the daemon's USB ownership changes on a host.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { targets } from "#core/targets.ts";
import device from "../../../contract/device.json" with { type: "json" };
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";
import { buildWithRadio } from "./n3-radio.ts";

hostC.test("N3 daemon hands FOUR samples to the existing decoder and recovers through the command journal", t => {
  const dir = tmpDir("tw-n3-four-daemon-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const src = readFileSync("mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c", "utf8");
  // buildWithRadio normally leaves out the main loop. Include it with its
  // original control flow and suppress only the executable entry point.
  writeFileSync(join(dir, "n3-main.inc"), src.slice(src.indexOf("/* ---- Main entry point ---- */")));
  const { minMHz, maxMHz } = targets.zv300.analog.n3Analog.four;
  mkdirSync(join(dir, "lock"));
  const bin = buildWithRadio(dir, "mods/analog/test/n3-four-daemon.c", [
    "-I", dir, "-DN3_FOUR", "-DN3_RECEIVER_EXE", "-Dsc6=test_syscall", '-DN3_RF_LOCK=ODJI_DIR "/lock"',
    `-DN3_FOUR_MIN_MHZ=${minMHz}`, `-DN3_FOUR_MAX_MHZ=${maxMHz}`, `-DN3_HOT_C=${device.temperature.chip_hot}`,
  ]);
  for (const scenario of ["digital", "dual", "loss", "again", "hot", "open-error", "cp-off", "manual", "trim", "fast"]) {
    const result = spawnSync(bin, [scenario], { timeout: 5000, encoding: "utf8" });
    assert.equal(result.status, 0, [scenario, result.error, result.stdout, result.stderr].join("\n"));
  }
});
