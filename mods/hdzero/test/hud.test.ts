import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

const dir = fileURLToPath(new URL(".", import.meta.url));
linuxC.test("HDZero uses the Analog HUD layout, signal and heat indicators, with live shape settings", () => {
  const tmp = tmpDir("tg-hdz-hud-");
  const bin = join(tmp, "hud_test");
  try {
    execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-D_GNU_SOURCE", "-pthread",
      "-I", join(dir, "../../../device/sdk"), "-I", join(dir, "../../analog/view"),
      join(dir, "hud_test.c"), "-lm", "-o", bin], { stdio: "inherit" });
    execFileSync(bin, { cwd: tmp });
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
});
