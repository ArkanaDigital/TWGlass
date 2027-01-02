import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { prepareAvatar } from "../../../host/cli/src/receiver-source.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";

const work = tmpDir("tg-avatar-");
const source = join(work, "source");
const ui = join(import.meta.dirname, "../../../device/lib/ui");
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

hostC.test("Open Avatar uses TWGlass menus and a quick bar without the old logo assets", () => {
  const mod = join(source, "avatar");
  const manifest = JSON.parse(readFileSync(join(mod, "mod.json"), "utf8"));
  assert.ok(!manifest.assets.some((file: string) => file.includes("logo_")));
  const bin = join(work, "menu");
  execFileSync("cc", ["-std=gnu11", "-D_GNU_SOURCE", "-DTG_HOST", "-I", ui, "-I", join(ui, "../../sdk"),
    "-I", join(mod, "include"), "-I", join(mod, "gen"), join(mod, "test/menu.c"), join(ui, "draw.c"),
    "-o", bin, "-lm"], { stdio: "inherit" });
  execFileSync(bin, [join(ui, "font")], { cwd: work, stdio: "inherit" });
});
