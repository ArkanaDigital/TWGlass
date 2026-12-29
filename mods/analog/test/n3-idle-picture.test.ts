import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("an idle picture of any size covers the N3's screen while DJI slides it", () => {
  const dir = tmpDir("tg-n3-idle-");
  try {
    const bin = join(dir, "idle");
    ccSanitized(bin, "mods/analog/test/n3-idle-picture.c", ["-std=gnu11", "-Wall", "-Wextra", "-DODJI_BG_TEST"]);
    execFileSync(bin, [], { timeout: 5000 });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
