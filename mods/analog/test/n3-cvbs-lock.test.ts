import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("N3 CVBS locks onto bright and weak pictures, past a carrier above the video and onto phase steps", (t) => {
  const dir = tmpDir("tw-n3-lock-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = join(dir, "lock");
  const src = "mods/analog/n3/analog-n3/sdr/cvbs";
  ccSanitized(bin, "mods/analog/test/n3-cvbs-lock.c", ["-std=gnu11", "-O2"],
    ["cvbs.c", "cvbs_sync.c", "cvbs_line.c", "cvbs_field.c"].map(file => join(src, file)).concat("-lm"));
  execFileSync(bin, [], { timeout: 30000 });
});
