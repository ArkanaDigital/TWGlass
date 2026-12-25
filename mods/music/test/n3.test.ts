// Goggles N3 Music: the contract the shared program reads, the N3 settings file, and the program's
// start, word-handover and switch-off through its socket. Sound and songs are mods/music's own.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { hostC, linuxC } from "../../../host/testing.ts";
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
    `TG_MUSIC_SONGS_MAX!=TG_N3_SONGS_MAX) return 1;\nreturn 0;}\n`);
  execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-Werror", "-I", join(HERE, "../n3/include"), "-I", join(HERE, "../gen"), "-o", join(TMP, "map"), src]);
  execFileSync(join(TMP, "map"));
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
    execFileSync(bin, ["toggle"], { env });
    const [code] = await ended;
    assert.equal(code, 0);
  } finally {
    if (p.exitCode === null) p.kill("SIGKILL");
  }
  assert.equal(existsSync(status), false);
  assert.match(readFileSync(join(run, "music.log"), "utf8"), /^\d+ started: 0 songs\n(.*\n)*\d+ ended\n$/);
});
