import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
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

hostC.test("N3 Avatar defaults to Cancel and waits for the confirmed receiver to stop before returning to DJI", () => {
  const mod = join(source, "avatar"), music = join(import.meta.dirname, "../../music"), bin = join(work, "n3-session");
  mkdirSync(join(work, "sys"));
  writeFileSync(join(work, "sys/prctl.h"), "#define prctl(...) 0\n");
  execFileSync("cc", ["-std=gnu11", "-DTG_HOST", "-DTG_MUSIC_N3", "-DTG_AVATAR_N3", "-I", work,
    "-I", join(music, "n3/include"), "-I", ui, "-I", join(ui, "../../sdk"), "-I", join(ui, "../../runtime/common"),
    "-I", join(mod, "include"), "-I", join(mod, "gen"), join(mod, "test/n3-session.c"), join(mod, "avatar_menu.c"),
    join(ui, "draw.c"), join(music, "n3/tgc.c"), "-o", bin, "-lm", "-lpthread"], { stdio: "inherit" });
  for (const mode of ["refuse", "cancel", "accept", "armed", "restore-error"]) {
    const cwd = join(work, mode);
    mkdirSync(cwd);
    execFileSync(bin, [join(ui, "font"), mode], { cwd, stdio: "inherit", timeout: 10000 });
  }
});

hostC.test("N3 Avatar requires an idle daemon, discards competing commands and keeps the lock on uncertain recovery", () => {
  const mod = join(source, "avatar"), bin = join(work, "n3-supervisor");
  execFileSync("cc", ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I", join(mod, "gen"),
    "-I", join(import.meta.dirname, "../../analog/n3/analog-n3/sdr"), join(mod, "test/n3-supervisor.c"),
    "-o", bin], { stdio: "inherit" });
  execFileSync(bin, [], { cwd: work, stdio: "inherit" });
});

hostC.test("N3 Avatar hands fresh HEVC pictures to its parent's full-screen view without overwriting a busy frame", () => {
  const mod = join(source, "avatar"), music = join(import.meta.dirname, "../../music"), bin = join(work, "n3-video");
  execFileSync("cc", ["-std=gnu11", "-DTG_HOST", "-DTG_MUSIC_N3", "-I", join(music, "n3/include"),
    "-I", join(music, "n3"), "-I", join(music, "src"), "-I", join(mod, "include"), "-I", join(mod, "gen"),
    join(mod, "test/n3-video.c"), join(music, "src/film_decoder.c"), join(music, "src/film_picture.c"),
    "-o", bin, "-lm", "-lpthread"], { stdio: "inherit" });
  execFileSync(bin, [], { cwd: work, stdio: "pipe" });
});

hostC.test("Open Avatar uses TWGlass menus and a quick bar without the old logo assets", () => {
  const mod = join(source, "avatar");
  const manifest = JSON.parse(readFileSync(join(mod, "mod.json"), "utf8"));
  assert.ok(!manifest.assets.some((file: string) => file.includes("logo_")));
  for (const n3 of [false, true]) {
    const bin = join(work, n3 ? "menu-n3" : "menu");
    execFileSync("cc", ["-std=gnu11", "-D_GNU_SOURCE", "-DTG_HOST", ...(n3 ? ["-DTG_AVATAR_N3"] : []),
      "-I", ui, "-I", join(ui, "../../sdk"), "-I", join(mod, "include"), "-I", join(mod, "gen"),
      join(mod, "test/menu.c"), join(ui, "draw.c"), "-o", bin, "-lm"], { stdio: "inherit" });
    execFileSync(bin, [join(ui, "font")], { cwd: work, stdio: "inherit" });
  }
});
