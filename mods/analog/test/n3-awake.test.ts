import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("the N3 stays on while our view is open and goes to sleep as before once it is closed", () => {
  const dir = tmpDir("tg-n3-awake-");
  try {
    const bin = join(dir, "awake");
    ccSanitized(bin, "mods/analog/test/n3-awake.c", ["-std=gnu11", "-Wall", "-Wextra", "-DODJI_INPUT_TEST"]);
    execFileSync(bin, [], { timeout: 5000 });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
