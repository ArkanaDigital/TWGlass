// HDZero menu, receiver choice and preflight checks on a Linux host.
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

const { after, before, test } = linuxC;

const DIR = resolve(dirname(fileURLToPath(import.meta.url)));
const BIN = tmpDir("tg-hdz-aircraft-");

before(() => {
  for (const name of ["aircraft_test", "receiver_test"]) execFileSync("cc", [
    "-O1", "-Wall", "-Wextra", "-std=gnu11", "-D_GNU_SOURCE", "-pthread", "-I", join(DIR, "../../../device/sdk"),
    "-I", join(DIR, "../gen"), "-o", join(BIN, name), join(DIR, name + ".c"),
  ], { stdio: "inherit" });
});
after(() => rmSync(BIN, { recursive: true, force: true }));

test("the HDZERO row is added below the stock rows and another mod's, and a press opens the channel list", () => {
  const r = spawnSync(join(BIN, "aircraft_test"), { encoding: "utf8", timeout: 60_000 });
  assert.equal(r.status, 0, `the C test failed:\n${r.stdout ?? ""}${r.stderr ?? ""}`);
});

test("the DSP needs a fresh detection in Auto, and manual bands win on both engines", () => {
  execFileSync(join(BIN, "receiver_test"), ["bands"], { cwd: BIN });
});

test("arming, loss of link and a stale preload lock prevent a radio switch", () => {
  execFileSync(join(BIN, "receiver_test"), ["permit"], { cwd: BIN });
});
