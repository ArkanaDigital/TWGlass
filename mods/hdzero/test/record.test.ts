// Exercise the preload worker against a fake recorder and a real viewer status file.
import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

linuxC.test("HDZero REC accepts fresh live requests, protects other clips and stops on viewer exit", () => {
  const dir = fileURLToPath(new URL(".", import.meta.url));
  const tmp = tmpDir("tg-hdz-record-");
  const bin = join(tmp, "record_test");
  try {
    execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-D_GNU_SOURCE",
      "-I", join(dir, "../../../device/sdk"), "-I", join(dir, "../gen"),
      join(dir, "record_test.c"), "-ldl", "-o", bin], { stdio: "inherit" });
    execFileSync(bin, { cwd: tmp });
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
});
