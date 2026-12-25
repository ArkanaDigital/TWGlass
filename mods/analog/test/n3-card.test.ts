import { execFileSync } from "node:child_process";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";

hostC.test("the N3's signal card shows the goggles' battery and a digital link's quality", () => {
  const bin = join(tmpDir("tg-n3-card-"), "card");
  execFileSync("cc", ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Wno-unused-function", "-Imods/analog/n3/analog-n3/mods/mods/sdr-view",
    "mods/analog/test/n3-card.c", "-lm", "-o", bin], { stdio: "inherit" });
  execFileSync(bin, { stdio: "inherit" });
});
