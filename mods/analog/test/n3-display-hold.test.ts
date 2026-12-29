import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

linuxC.test("N3 holds DJI's covered drawing back while video plays, and mirrors the picture below the UI", t => {
  const dir = tmpDir("tw-n3-hold-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = join(dir, "hold");
  ccSanitized(bin, "mods/analog/test/n3-display-hold.c", ["-std=gnu11", "-O2", "-rdynamic"], ["-ldl", "-lpthread"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 10_000 }).trim());
});
