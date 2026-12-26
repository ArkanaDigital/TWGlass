// The mod's program as the menu starts it: one runs however often it is started, what Home reads while it does, and
// that it leaves nothing behind. Screens, headphones and Bluetooth are main_driver.c's.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { linuxC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";

const { after, before, test } = linuxC;

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "../../..");
const TMP = tmpDir("music-main-");
const BIN = join(TMP, "music"), CARD = join(TMP, "card"), RUN = join(TMP, "run");
before(() => {
  /* its own socket and folders: not those of a player that runs here, or of another test */
  const header = readFileSync(join(HERE, "../gen/tg_music_contract.h"), "utf8")
    .replace('"tg-music"', `"tg-music-test-${process.pid}"`).replace(/"\/mnt\/media_rw\/sdcard0\/Music"/, JSON.stringify(CARD));
  for (const dir of ["gen", "card", "run"]) mkdirSync(join(TMP, dir));
  writeFileSync(join(TMP, "gen/tg_music_contract.h"), header);
  for (const name of ["a", "b"]) writeFileSync(join(CARD, `${name}.mp3`), Buffer.concat(Array(60).fill(readFileSync(join(HERE, "fixtures/tone.mp3")))));
  execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-DTG_HOST", "-I", join(TMP, "gen"), "-I", join(ROOT, "device/sdk"), "-I", join(ROOT, "device/runtime/common"),
    "-o", BIN, join(HERE, "main_driver.c"), ...["main", "player", "song"].map((f) => join(HERE, `../src/${f}.c`)), join(ROOT, "device/runtime/common/tgc.c"), "-lm", "-lpthread"]);
});
after(() => rmSync(TMP, { recursive: true, force: true }));

const env = (more: object) => ({ ...process.env, TG_ROOT: TMP, TG_RUN_DIR: RUN, TG_DATA_DIR: TMP, ...more });
const word = (w: string) => execFileSync(BIN, [w], { env: env({}), timeout: 2000 }).toString();
function start(w: string, more: object) {
  const p = spawn(BIN, [w], { env: env(more), stdio: ["ignore", "pipe", "inherit"] });
  let out = "";
  p.stdout.on("data", (d) => { out += d; });
  return { p, ended: once(p, "exit").then(([code]) => ({ code, out })) };
}
async function until(what: () => boolean) {
  for (const end = Date.now() + 5000; !what();) {
    assert.ok(Date.now() < end, `in time: ${what}`);
    await sleep(10);
  }
}
const status = () => { try { return readFileSync(join(RUN, "status"), "utf8"); } catch { return ""; } };
const says = (...what: string[]) => until(() => what.every((l) => status().split("\n").includes(l)));
const here = () => existsSync(join(RUN, "music.pid"));

test("the switch in the menu starts it, other starts only hand it their word, and the switch ends it", async () => {
  const { ended } = start("toggle", { TEST_USB: "1" });
  await says("tone=green", "value=a", "short=Playing", "pill=music green -");
  word("next");
  await says("value=b");
  word("play");
  await says("tone=grey", "detail=Paused");
  assert.equal(word("toggle"), "");
  assert.deepEqual(await ended, { code: 0, out: "" });
  assert.deepEqual(readdirSync(RUN), ["music.log"]);
  assert.match(readFileSync(join(RUN, "music.log"), "utf8"), /^\d+ started: 2 songs\n(.*\n)*\d+ ended\n$/);
});

test("without one running, stop starts none", () => {
  assert.equal(word("stop"), "");
  assert.equal(here(), false);
});

test("a screen that is closed without music and headphones ends it; with music it stays, and other screens follow", async () => {
  assert.deepEqual(await start("show", {}).ended, { code: 0, out: "screen 1 at 0\n" });
  const { p, ended } = start("toggle", { TEST_USB: "1" });
  await says("short=Playing");
  word("songs");
  await sleep(60);
  word("pair");
  await sleep(400);
  assert.ok(here());
  p.kill("SIGTERM");
  assert.deepEqual(await ended, { code: 0, out: "screen 3 at 0\nscreen 2 at 0\n" });
  assert.equal(here(), false);
});

test("switched on again while it is still ending, it starts anew", async () => {
  const { ended } = start("toggle", { TEST_USB: "1", TEST_OFF_MS: "400" });
  await says("short=Playing");
  word("toggle");
  await until(() => !here());
  word("toggle");
  await says("short=Playing");
  word("stop");
  assert.equal((await ended).code, 0);
  assert.equal(here(), false);
});

test("a film is what Home names while one runs; its own process is this program too", async () => {
  const { p, ended } = start("toggle", { TEST_USB: "1", TEST_FILM: "Night Drive" });
  await says("tone=green", "value=Night Drive", "detail=Playing", "pill=music green -");
  p.kill("SIGTERM");
  assert.equal((await ended).code, 0);
  assert.equal(execFileSync(BIN, ["film", "7", "5000000", "/card/a b.mp4"], { env: env({}) }).toString(), "film 7 5000000 /card/a b.mp4\n");
});

test("the player's edge is read each time it opens", async () => {
  mkdirSync(join(TMP, "data/tinkerglass/config"), { recursive: true });
  writeFileSync(join(TMP, "data/tinkerglass/config/music.conf"), "position=Right\n");
  assert.equal((await start("show", {}).ended).out, "screen 1 at 2\n");
});
