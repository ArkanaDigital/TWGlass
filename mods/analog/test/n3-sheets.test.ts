import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("N3 lays the menu and the Music card over DJI's screen once, and DJI's UI finds its own pixels", t => {
  const dir = tmpDir("tw-n3-sheets-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = join(dir, "sheets");
  ccSanitized(bin, "mods/analog/test/n3-sheets.c", ["-std=gnu11", "-O2", "-rdynamic"], ["-ldl", "-lpthread"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 60_000 }).trim());
});
