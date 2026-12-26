// Goggles N3 Music: the contract the shared program reads, the N3 settings file, and the program's
// start, word-handover and switch-off through its socket. Sound and songs are mods/music's own.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { ccSanitized, hostC, linuxC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";

const { after, test } = hostC;

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "../../..");
const TMP = tmpDir("music-n3-");
after(() => rmSync(TMP, { recursive: true, force: true }));

test("the N3 contract is generated into the header and mapped by the N3 build", () => {
  const contract = JSON.parse(readFileSync(join(HERE, "../contract.json"), "utf8"));
  const header = readFileSync(join(HERE, "../gen/tg_music_contract.h"), "utf8");
  for (const [k, v] of Object.entries(contract.n3)) {
    if (k.startsWith("$")) continue;
    const name = `TG_N3_${k.toUpperCase().replace(/[^A-Z0-9]/g, "_")}`;
    assert.match(header, new RegExp(`^#define ${name} ${typeof v === "number" ? v : JSON.stringify(v)}$`, "m"), name);
  }
  const src = join(TMP, "map.c");
  writeFileSync(src, `#include <string.h>\n#include "tg_music_contract.h"\nint main(void){\n` +
    `if(strcmp(TG_MUSIC_MOD,TG_N3_MOD)||strcmp(TG_MUSIC_SOCKET,TG_N3_SOCKET)||strcmp(TG_MUSIC_FOLDER_SD,TG_N3_FOLDER_SD)||\n` +
    `strcmp(TG_MUSIC_FOLDER_INTERNAL,TG_N3_FOLDER_INTERNAL)||strcmp(TG_MUSIC_FILMS_SD,TG_N3_FILMS_SD)||\n` +
    `strcmp(TG_MUSIC_FILMS_INTERNAL,TG_N3_FILMS_INTERNAL)||strcmp(TG_MUSIC_DRIVE,TG_N3_DRIVE)||\n` +
    `strcmp(TG_MUSIC_PHONE,TG_N3_PHONE)||strcmp(TG_MUSIC_PAGE,TG_N3_PAGE)||TG_MUSIC_PHONE_PORT!=TG_N3_PHONE_PORT||\n` +
    `strcmp(N3_ION,TG_N3_ION)||TG_MUSIC_SONGS_MAX!=TG_N3_SONGS_MAX) return 1;\nreturn 0;}\n`);
  execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-Werror", "-I", join(HERE, "../n3/include"), "-I", join(HERE, "../gen"), "-o", join(TMP, "map"), src]);
  execFileSync(join(TMP, "map"));
});

linuxC.test("N3 screen: cards and films are shown whole, and DJI's screen comes back even when the program dies", t => {
  const music = join(HERE, ".."), mods = join(ROOT, "mods/analog/n3/analog-n3/mods"), dir = join(TMP, "screen"), bin = join(TMP, "n3_screen");
  mkdirSync(dir);
  ccSanitized(bin, join(HERE, "n3_screen.c"), ["-std=gnu11", "-O2", "-rdynamic", "-DTG_HOST", "-DTG_MUSIC_N3",
    `-DMUSIC_FONTS=${JSON.stringify(join(ROOT, "device/lib/ui/font"))}`,
    ...["n3/include", "src", "gen"].flatMap(d => ["-I", join(music, d)]),
    ...["device/sdk", "device/runtime/common", "device/lib/ui"].flatMap(d => ["-I", join(ROOT, d)]),
    "-I", mods, "-I", join(mods, "mods/sdr-view")], [join(music, "n3/tgc.c"), "-ldl", "-lpthread", "-lm"]);
  t.diagnostic(execFileSync(bin, { cwd: dir, env: { ...process.env, TG_RUN_DIR: dir }, encoding: "utf8", timeout: 90_000 }).trim());
});

test("N3 settings: defaults, key=value file, sanitising and writing", () => {
  const tc = join(TMP, "sub");
  mkdirSync(tc);
  const bin = join(TMP, "tgc");
  execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-Werror", "-std=gnu11", "-DTG_HOST",
    "-I", join(HERE, "../n3/include"), "-I", join(HERE, "../src"), "-I", join(HERE, "../gen"), "-I", join(ROOT, "device/sdk"), "-I", join(ROOT, "device/runtime/common"),
    "-o", bin, join(HERE, "n3_tgc_driver.c"), join(HERE, "../n3/tgc.c")]);
  execFileSync(bin, { env: { ...process.env, TG_ROOT: tc } });
});

linuxC.test("N3 program: a word starts it, another hands it a word, the switch ends it and leaves no status", async () => {
  const root = join(TMP, "root"), run = join(root, "run");
  mkdirSync(root); mkdirSync(join(root, "tmp")); mkdirSync(run);
  const bin = join(TMP, "tw-music");
  execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-DTG_HOST",
    "-I", join(HERE, "../n3/include"), "-I", join(HERE, "../src"), "-I", join(HERE, "../gen"), "-I", join(ROOT, "device/sdk"), "-I", join(ROOT, "device/runtime/common"),
    "-o", bin, join(HERE, "n3_main_driver.c"), join(HERE, "../n3/main_n3.c"), join(HERE, "../n3/tgc.c"),
    join(HERE, "../src/player.c"), join(HERE, "../src/song.c"), "-lm", "-lpthread"]);
  const env = { ...process.env, TG_ROOT: root, TG_RUN_DIR: run, TG_DATA_DIR: run, TEST_USB: "1" };
  const status = join(root, "tmp/tw-music-status");
  const p = spawn(bin, ["play"], { env, stdio: ["ignore", "inherit", "inherit"] });
  const ended = once(p, "exit");
  try {
    for (let ms = 0; !existsSync(status) && ms < 3000; ms += 20) await sleep(20);
    assert.ok(existsSync(status), "status written");
    assert.match(execFileSync(bin, ["status"], { env }).toString(), /^songs=0$/m);
    execFileSync(bin, ["volume=25"], { env });
    for (let ms = 0; ms < 3000; ms += 20) {
      if (/volume=25/.test(execFileSync(bin, ["status"], { env }).toString())) break;
      await sleep(20);
    }
    assert.match(execFileSync(bin, ["status"], { env }).toString(), /volume=25/);
    const request = join(root, "tmp/tw-music-film-request");
    execFileSync(bin, ["filmfile", "/films/a.mkv"], { env });
    for (let ms = 0; ms < 3000; ms += 20) {
      if (/film: \/films\/a\.mkv/.test(readFileSync(join(run, "music.log"), "utf8"))) break;
      await sleep(20);
    }
    assert.match(readFileSync(join(run, "music.log"), "utf8"), /^\d+ film: \/films\/a\.mkv$/m);
    assert.equal(existsSync(request), false);
    execFileSync(bin, ["toggle"], { env });
    const [code] = await ended;
    assert.equal(code, 0);
  } finally {
    if (p.exitCode === null) p.kill("SIGKILL");
  }
  assert.equal(existsSync(status), false);
  assert.match(readFileSync(join(run, "music.log"), "utf8"), /^\d+ started: 0 songs\n(.*\n)*\d+ ended\n$/);
});

linuxC.test("N3 films: UI backend, film sound, phone stub and view mod compile for the N3 build", () => {
  const music = join(HERE, "..");
  const mods = join(ROOT, "mods/analog/n3/analog-n3/mods");
  const common = ["-O1", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
    "-I", join(music, "n3/include"), "-I", join(music, "src"), "-I", join(music, "gen"),
    "-I", join(ROOT, "device/sdk"), "-I", join(ROOT, "device/runtime/common"), "-I", join(ROOT, "device/lib/ui")];
  const fonts = `-DMUSIC_FONTS=${JSON.stringify(join(ROOT, "device/lib/ui/font"))}`;
  for (const f of ["n3/ui_n3.c", "n3/film_sound_n3.c", "n3/phone_stub.c"])
    execFileSync("cc", [...common, "-DTG_MUSIC_N3", fonts, "-c", join(music, f), "-o", join(TMP, `${f.replace(/\W/g, "_")}.o`)]);
  execFileSync("cc", ["-O1", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-variable",
    "-fPIC", "-fvisibility=hidden", "-I", mods, "-I", join(music, "n3/include"), "-I", join(music, "gen"),
    "-I", join(mods, "mods/sdr-view"), "-I", join(ROOT, "device/sdk"),
    "-c", join(music, "n3/music_view.c"), "-o", join(TMP, "music_view.o")]);
});
