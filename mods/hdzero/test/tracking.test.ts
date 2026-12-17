import { execFileSync } from "node:child_process";
import { existsSync, rmSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { hdZeroArchive, prepareHDZero } from "../../../host/cli/src/hdzero.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("HDZero reports DSP antenna levels and tracks pilots without accumulating timing bias", {
  skip: existsSync(hdZeroArchive) ? false : "requires the receiver archive cached by an HDZero build",
}, async () => {
  const dir = fileURLToPath(new URL(".", import.meta.url));
  const tmp = tmpDir("tg-hdz-tracking-");
  try {
    const mod = await prepareHDZero(join(dir, ".."), tmp);
    const bin = join(tmp, "tracking_test");
    ccSanitized(bin, join(dir, "tracking_test.c"), ["-O3", "-std=gnu11", "-I", mod, "-I", join(mod, "hook/s2")], ["-lm"]);
    execFileSync(bin, { cwd: tmp, timeout: 30_000 });
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
});
