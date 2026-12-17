import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("N3 CVBS rejects level outliers and isolated fades while preserving clean lines and ELA rows", (t) => {
  const dir = tmpDir("tw-n3-levels-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = join(dir, "levels");
  const src = "mods/analog/n3/analog-n3/sdr/cvbs";
  ccSanitized(bin, "mods/analog/test/n3-cvbs-levels.c", ["-std=gnu11", "-O2"],
    ["cvbs.c", "cvbs_sync.c", "cvbs_line.c", "cvbs_field.c"].map(file => join(src, file)).concat("-lm"));
  execFileSync(bin, [], { timeout: 10000 });
});
