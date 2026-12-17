import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("N3 HDZero packs either CS16 antenna into signed IQ44 with saturation", () => {
  const dir = tmpDir("tg-hdz-iq44-");
  try {
    const bin = join(dir, "iq44");
    ccSanitized(bin, "mods/hdzero/test/n3-iq44.c", ["-O3", "-std=c11", "-Wall", "-Wextra", "-Werror"]);
    execFileSync(bin, { cwd: dir, timeout: 10_000 });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
