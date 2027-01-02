import { execFileSync } from "node:child_process";
import { join } from "node:path";
import { prepareAvatar } from "../../../host/cli/src/receiver-source.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";

const work = tmpDir("tg-avatar-");
const source = join(work, "source");
hostC.before(() => {
  const mod = prepareAvatar(join(import.meta.dirname, ".."), source);
  for (const file of ["radio", "aircraft_test"]) {
    execFileSync("cc", ["-std=gnu11", "-D_GNU_SOURCE", "-I", join(import.meta.dirname, "../../../device/sdk"),
      "-I", join(mod, "include"), "-I", join(mod, "gen"), join(mod, "test", file + ".c"),
      "-o", join(work, file), "-ldl", "-lm"], { stdio: "inherit" });
  }
});

hostC.test("Avatar needs recent disarmed status, keeps the shared lock across exec and restores once per takeover", () => {
  execFileSync(join(work, "radio"), [], { cwd: work });
});

hostC.test("OPEN AVATAR dispatches start and leave without replacing existing aircraft rows", () => {
  execFileSync(join(work, "aircraft_test"), [], { cwd: work });
});
