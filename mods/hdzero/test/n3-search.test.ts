import { execFileSync } from "node:child_process";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("the N3's HDZero search tells a camera from noise, an analog picture and its own neighbours", t => {
  const bin = join(tmpDir("tg-n3-search-"), "search");
  ccSanitized(bin, "mods/hdzero/test/n3-search.c", ["-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I", "mods/hdzero/n3"], ["-lm"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 30_000 }).trim().replaceAll("\n", "; "));
});
