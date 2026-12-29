import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { targets } from "#core/targets.ts";
import { prepareN3Four } from "../../../host/cli/src/n3four.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("N3 accepts only continuous four-input MRC and releases the radio on failure", t => {
  const tmp = tmpDir("tw-n3-four-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const { dir } = prepareN3Four(tmp);
  const bin = join(tmp, "n3-four"), sdr = "mods/analog/n3/analog-n3/sdr";
  const { stallMs } = targets.zv300.analog.n3Analog.four;
  // Real contract and adapter, host mocks in place of the receiver and loader.
  ccSanitized(bin, "mods/analog/test/n3-four.c", [
    "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-DN3_FOUR",
    '-DN3_FOUR_IMAGE="mock/radio_hook.bin"', `-DN3_FOUR_STALL_MS=${stallMs}`,
    "-I", sdr, "-I", dir, "-I", join(dir, "view"), "-I", "device/sdk",
  ], [join(sdr, "n3_four.c")]);
  execFileSync(bin, [], { timeout: 10000 });
});
