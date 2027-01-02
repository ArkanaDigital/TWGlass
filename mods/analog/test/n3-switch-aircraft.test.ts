import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

linuxC.test("N3 Switch Aircraft lists installed receivers and opens Avatar only from an idle DJI radio", () => {
  const cwd = tmpDir("tg-n3-aircraft-"), bin = join(cwd, "test");
  execFileSync("cc", ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-pthread", "-Idevice/sdk", `-DTG_ROOT=${JSON.stringify(process.cwd())}`,
    "-o", bin, "mods/analog/test/n3-switch-aircraft.c", "-ldl"], { stdio: "inherit" });
  const r = spawnSync(bin, { cwd, encoding: "utf8", timeout: 60_000 });
  assert.equal(r.status, 0, `the C test failed:\n${r.stdout}${r.stderr}`);
});
