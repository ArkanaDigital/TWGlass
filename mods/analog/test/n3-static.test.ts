import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";
import { buildWithRadio } from "./n3-radio.ts";

hostC.test("the N3 without a signal shows its noise field by field, as the camera's picture", () => {
  const dir = tmpDir("tw-n3-static-");
  try {
    execFileSync(buildWithRadio(dir, "mods/analog/test/n3-static.c"), [], { timeout: 5000 });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
