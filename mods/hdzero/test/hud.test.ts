import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { prepareHDZero } from "../../../host/cli/src/hdzero.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC, linuxC } from "../../../host/testing.ts";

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

hostC.test("HDZero writes the aircraft's OSD text into its own cells of every picture size", async t => {
  const tmp = tmpDir("tg-hdz-osd-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const bin = join(tmp, "osd_test"), view = join(await prepareHDZero(join(dir, ".."), tmp), "view");
  ccSanitized(bin, join(dir, "osd_test.c"), ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-I", view]);
  execFileSync(bin, { timeout: 5000 });
});
