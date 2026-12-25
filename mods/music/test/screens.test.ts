// The mod's screens on the laptop (screen_driver.c): what the stick does on each, where they lead, and that nothing is
// drawn outside the popup, which the driver checks with every frame.
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { copyFileSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { hostC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";

const { after, before, test } = hostC;

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "../../..");
const UI = join(ROOT, "device/lib/ui");
const TMP = tmpDir("music-screens-");
const BIN = join(TMP, "screens"), SOUND = join(TMP, "sound");
before(() => {
  execFileSync("cc", ["-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-std=gnu11", "-DTG_HOST", "-DIDLE_MS=20000", "-I", join(HERE, "../gen"), "-I", join(ROOT, "device/sdk"),
    "-I", join(ROOT, "device/runtime/common"), "-I", UI, "-o", BIN, join(HERE, "screen_driver.c"),
    ...["screen", "parts", "films", "film_file", "film_notes", "subtitles", "song", "phone_card"].map((f) => join(HERE, `../src/${f}.c`)), join(UI, "draw.c"), "-lm"]);
  writeFileSync(SOUND, Buffer.from(Int16Array.from({ length: 44100 * 3 }, (_, i) => 12000 * Math.sin(i / 20) + 4000 * Math.sin(i / 3)).buffer));
});
after(() => rmSync(TMP, { recursive: true, force: true }));

type Place = "bottom" | "left" | "right";
const AT = { bottom: "open 370 872 1180 172", left: "open 48 250 344 580", right: "open 1528 250 344 580", card: "open 886 90 906 872" };
const MOVIES = join(TMP, "movies");
function run(screen: "player" | "pair" | "songs" | "films" | "phone", place: Place, ...script: string[]): string[] {
  return execFileSync(BIN, [join(UI, "font"), screen, place, MOVIES], { env: { ...process.env, TG_DATA_DIR: MOVIES }, input: script.join("\n") + "\n" }).toString().trimEnd().split("\n");
}
const ON = ["set phase 6", "set output 2", "set name Ann's AirPods Pro"];         // bt.h, player.h: connected, playing there

test("the player: the stick plays, skips and sets the volume at any edge; it closes by itself, sooner than while it explains", () => {
  for (const place of ["bottom", "left", "right"] as const)
    assert.deepEqual(run("player", place, ...ON, "wait 500", "key OK", "wait 100", "key OK", "key RIGHT", "key LEFT", "key UP", "key DOWN", "key DOWN", "wait 5900", "key UP", "wait 6100"),
      [AT[place], "play 1", "play 0", "skip 1", "skip -1", "volume 45", "volume 40", "volume 35", "volume 40", "close", "nothing shown"]);
  assert.deepEqual(run("player", "bottom", ...ON, "wait 500", "key BACK"), [AT.bottom, "close", "nothing shown"]);
  assert.deepEqual(run("player", "bottom", "set songs 0", "wait 14000", "key OK", "wait 14000", "key BACK"), [AT.bottom, "close", "nothing shown"]);
});

test("the player: the LEFT that opened it is still held and skips nothing; a held volume goes in steps one can follow", () => {
  const held = Array(30).fill(["wait 33", "held UP"]).flat();
  const [, ...steps] = run("player", "bottom", ...ON, "set volume 0", "wait 10", "held LEFT", "wait 33", "held LEFT", ...held, "key BACK").slice(0, -2);
  assert.ok(steps.every((s) => s.startsWith("volume ")) && steps.length >= 8 && steps.length <= 12, steps.join(", "));
});

test("OK without headphones: the USB-C socket is tried, then they are paired, and the song plays on them", () => {
  assert.deepEqual(run("player", "left", "set phase 2", "wait 300", "key OK", "set playing 0", "wait 200",
    "set phase 3", "found 7 -48 0 Buds", "wait 900", "key OK", "set phase 4", "wait 900", "set phase 5", "wait 900", "set phase 6", "wait 1800", "set output 2", "wait 100", "key BACK"),
  [AT.left, "play 1", "close", AT.card, "search 1", "choose 7", "search 0", "close", AT.left, "play 1", "close", "nothing shown"]);
});

test("pairing: the chosen headset stays the chosen one while the list is sorted anew; a failure lets one try again", () => {
  assert.deepEqual(run("pair", "bottom", "set phase 3", "found 1 -48 1 Ann's AirPods Pro", "found 2 -60 0 Buds", "wait 900", "key DOWN", "wait 40",
    "lost", "found 2 -40 0 Buds", "found 1 -48 1 Ann's AirPods Pro", "wait 40", "key OK", "set phase 7", "set bwhy It did not work. Try again.", "wait 1000", "key OK", "key BACK"),
  [AT.card, "search 1", "choose 2", "search 1", "search 0", "close", "nothing shown"]);
  assert.deepEqual(run("pair", "right", "set phase 3", "found 1 -48 2 Buds", "wait 900", "key OK", "wait 100", "key BACK"),
    [AT.card, "search 1", "search 0", "close", AT.right, "close", "nothing shown"], "the one in use: to the player");
});

test("the songs: by one, by eight, as far as the ends; OK plays one and shows the player", () => {
  assert.deepEqual(run("songs", "bottom", ...ON, "set songs 30", "set song 5", "wait 500", "key RIGHT", "key RIGHT", "key LEFT", "key DOWN", "key OK", "wait 100", "key BACK"),
    [AT.card, "pick 14", "close", AT.bottom, "close", "nothing shown"]);
  for (const [keys, song] of [[["UP", "UP"], 0], [["RIGHT", "RIGHT", "RIGHT", "RIGHT", "DOWN"], 29]] as const)
    assert.equal(run("songs", "bottom", ...ON, "set songs 30", "set song 1", "wait 10", ...keys.map((k) => `key ${k}`), "key OK", "key BACK")[1], `pick ${song}`);
  assert.deepEqual(run("songs", "bottom", "set songs 0", "wait 500", "key DOWN", "key OK", "key BACK"), [AT.card, "close", "nothing shown"]);
});

test("the films: the one left last is chosen and goes on from there, RIGHT begins it anew; none is started that cannot be shown, or where it has no place", () => {
  assert.deepEqual(run("films", "bottom", "wait 500", "key DOWN", "key OK", "key RIGHT", "wait 100", "key BACK"), [AT.card, "close", "nothing shown"], "without any");
  mkdirSync(MOVIES);
  for (const [as, from] of [["Alps.mp4", "film.mp4"], ["Night.Drive.mkv", "film.mkv"], ["Zenith.mp4", "long.mp4"]] as const) copyFileSync(join(HERE, "fixtures", from), join(MOVIES, as));
  writeFileSync(join(MOVIES, "Broken.mp4"), "a text of more than twelve letters");
  assert.deepEqual(run("films", "bottom", "wait 500", "key OK", "wait 500", "key BACK"), [AT.card, "close", "film Alps.mp4 from 0", AT.card, "close", "nothing shown"]);
  writeFileSync(join(MOVIES, "films"), "0 0 \n200000 Zenith.mp4\n70000 Night.Drive.mkv\n");
  assert.deepEqual(run("films", "bottom", "wait 500", "key OK", "wait 10", "key RIGHT", "wait 10", "key UP", "key OK", "wait 10", "key UP", "wait 500", "key OK", "key RIGHT", "key UP", "key RIGHT", "key OK", "key BACK"),
    [AT.card, "close", "film Zenith.mp4 from 200000", AT.card, "close", "film Zenith.mp4 from 0", AT.card, "close", "film Night.Drive.mkv from 0",
      AT.card, "close", "film Alps.mp4 from 0", AT.card, "close", "nothing shown"]);
});

test("a USB drive that comes brings its own film to the list, and when it goes the one before is chosen again", () => {
  const usb = join(TMP, "usb");
  mkdirSync(join(usb, "deep"), { recursive: true });
  for (const as of ["deep/Under.mkv", "Zoom.mkv"]) copyFileSync(join(HERE, "fixtures/film.mkv"), join(usb, as));
  const film = (...script: string[]) => run("films", "bottom", "wait 500", ...script, "wait 500", "key OK", "key BACK").filter((l) => l.startsWith("film"));
  assert.deepEqual(film(`drive ${usb}`), ["film Under.mkv from 0"]);
  assert.deepEqual(film(`drive ${usb}`, "wait 100", "key DOWN", "wait 100", "drive -"), film());
  assert.deepEqual(film("key UP", "wait 100", `drive ${usb}`, "wait 100", "drive -", "wait 100", "drive !"), film());
});

test("another start of the program changes the screen at once", () => {
  assert.deepEqual(run("player", "bottom", ...ON, "wait 500", "turn 3", "wait 100", "turn 4", "wait 100", "turn 2", "wait 100", "turn 0", "wait 100"),
    [AT.bottom, "close", AT.card, "close", AT.card, "close", AT.card, "search 1", "search 0", "close", "nothing shown"]);
});

test("the longest texts stay inside, whatever is missing", () => {
  const long = "Wide MMMM words WWWW without end ".repeat(3).trim();
  const state = [`set title ${long}`, `set artist ${long}`, `set name ${long}`, "set length 35999", "set position 35998", "set volume 100",
    "set left 100", "set right 100", "set case 100"];
  for (const place of ["bottom", "left", "right"] as const)
    for (const now of [ON.slice(0, 2), ["set phase 5"], ["set phase 2"], ["set phase 7", `set bwhy ${long}`], ["set songs 0"], [`set why ${long}`], ["set output 1", "set playing 1", `sound ${SOUND}`]])
      assert.deepEqual(run("player", place, ...state, ...now, "wait 700", "key UP", "wait 100", "key BACK").at(-1), "nothing shown");
  const eight = Array.from({ length: 8 }, (_, i) => `found ${i + 1} ${-40 - 6 * i} ${i % 3} ${long}`);
  for (const now of [["set phase 3", ...eight], ["set phase 3"], ["set phase 4"], ["set phase 5"], ["set phase 6"], ["set phase 7", `set bwhy ${long}. ${long}`]])
    assert.equal(run("pair", "bottom", ...state, ...now, "wait 900", ...Array(7).fill("key DOWN"), "wait 100", "key BACK").at(-1), "nothing shown");
  assert.equal(run("songs", "bottom", ...state, ...ON.slice(0, 2), "set songs 500", "set song 499", "wait 300", "key BACK").at(-1), "nothing shown");
});

const painted = (file: string, argb: number) => {
  const b = readFileSync(file), px = new Uint32Array(b.buffer, b.byteOffset, b.length / 4);
  return px.reduce((n, c) => n + Number(c === argb), 0);
};

test("the headphones' charge is that of the emptier side, and of the one that is there", () => {
  const file = join(TMP, "charge");
  for (const [left, right, red] of [[90, 80, false], [90, 9, true], [8, 90, true], [0, 9, true], [90, 0, false], [0, 0, false]] as const) {
    run("player", "bottom", ...ON, `set left ${left}`, `set right ${right}`, "wait 1000", `dump ${file}`, "key BACK");
    assert.equal(painted(file, 0xffff6b6b) > 0, red, `L ${left} R ${right}`);
  }
});

test("the song's line of dots stands up with the sound and lies down when it pauses", () => {
  const gold = (file: string) => painted(file, 0xffefc381);
  const [loud, still] = ["loud", "still"].map((f) => join(TMP, f));
  run("player", "bottom", ...ON, "set playing 1", "set position 374", `sound ${SOUND}`, "wait 1000", `dump ${loud}`, "set playing 0", "wait 1500", `dump ${still}`, "key BACK");
  assert.ok(gold(loud) > gold(still) * 1.3, `${gold(loud)} and ${gold(still)}`);
});

test("the phone card: Wi-Fi and the page are there as long as it is; a film chosen on the phone runs, then the card is back", () => {
  const there = ["page phone.html at 80", "wifi on", AT.card], gone = ["close", "page off", "wifi off", "nothing shown"];
  assert.deepEqual(run("phone", "bottom", "wifi 1 0 - -", "wait 500", "wifi 2 1 192.168.4.1 tinkerglass", "wait 900", "phone 1", "wait 900", "phone 1 Night Drive.mp4", "wait 100", "phone 1", "wait 900", "key BACK"),
    [...there, "close", "film Night Drive.mp4 from 0", AT.card, ...gone]);
  assert.deepEqual(run("phone", "bottom", "wifi 2 0 192.168.1.7 Home", "wait 100", "phone 1 Night Drive.mp4", "set fwhy Your phone has stopped sending the film. Its page must stay open.", "wait 100", "key OK", "wait 100", "key BACK"),
    [...there, "close", "film Night Drive.mp4 from 0", AT.card, ...gone]);
  assert.deepEqual(run("phone", "bottom", "wifi 2 0 192.168.1.7 Home", "wait 100", "turn 3", "wait 100", "key BACK"), [...there, "close", "page off", "wifi off", AT.card, "close", "nothing shown"], "another screen is asked for");
});

test("the phone card: Wi-Fi that failed is tried again with OK; without a phone it goes after a while, with one it stays", () => {
  const there = ["page phone.html at 80", "wifi on", AT.card], gone = ["close", "page off", "wifi off", "nothing shown"];
  assert.deepEqual(run("phone", "bottom", "wifi 1 0 - -", "wait 100", "key OK", "wifi 3 0 - -", "wwhy The radio does not answer", "wait 900", "key OK", "wait 100", "key BACK"), [...there, "wifi on", ...gone]);
  assert.deepEqual(run("phone", "bottom", "wifi 2 1 192.168.4.1 tinkerglass", "wait 19000", "phone 1", "wait 19000", "phone 0", "wait 21000", "key BACK"), [...there, ...gone]);
  assert.deepEqual(run("phone", "bottom", "wifi 2 1 192.168.4.1 tinkerglass", "wait 19000", "phone 1", "wait 40000", "key OK", "wait 100"), [...there, "end of script"]);
});
