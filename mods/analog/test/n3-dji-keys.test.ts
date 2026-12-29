import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("DJI's menus open over our picture on the N3, and our own keys stay ours", () => {
  const dir = tmpDir("tg-n3-keys-");
  try {
    const bin = join(dir, "keys");
    ccSanitized(bin, "mods/analog/test/n3-dji-keys.c", ["-std=gnu11", "-Wall", "-Wextra", "-DODJI_INPUT_TEST"]);
    execFileSync(bin, [], { timeout: 5000 });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
