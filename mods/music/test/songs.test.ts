// The mod's songs and player on the laptop: what is found on the card, tags, decoding, order, volume, and what happens
// when the card or the headphones go. The headphones are player_driver.c's.
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { hostC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";

const { after, before, test } = hostC;

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "../../..");
const TMP = tmpDir("music-songs-");
const SONG = join(TMP, "song"), PLAYER = join(TMP, "player");
before(() => {
  const cc = (bin: string, ...src: string[]) => execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-I", join(HERE, "../gen"),
    "-I", join(ROOT, "device/sdk"), "-I", join(ROOT, "device/runtime/common"), "-o", bin, ...src, "-lm", "-lpthread"]);
  cc(SONG, join(HERE, "song_driver.c"), join(HERE, "../src/song.c"));
  cc(PLAYER, join(HERE, "player_driver.c"), join(HERE, "../src/player.c"), join(HERE, "../src/song.c"), join(ROOT, "device/runtime/common/tgc.c"));
});
after(() => rmSync(TMP, { recursive: true, force: true }));

/** about a second: left 1 kHz at 0.57 of full scale, right 440 Hz at 0.284 (as ffmpeg decodes it) */
const TONE = readFileSync(join(HERE, "fixtures/tone.mp3"));
const seconds = (n: number) => Buffer.concat(Array(n).fill(TONE));
const by7 = (n: number) => [n >> 21, n >> 14, n >> 7, n].map((b) => b & 127);
const by8 = (n: number) => [n >> 24, n >> 16, n >> 8, n].map((b) => b & 255);
const latin = (s: string) => Buffer.from(`\0${s}`, "latin1");
const utf8 = (s: string) => Buffer.from(`\x03${s}`);
const utf16 = (s: string) => Buffer.concat([Buffer.from([1, 0xff, 0xfe]), Buffer.from(s, "utf16le")]);
/** an ID3 tag, version 2.<v> */
function tag(v: 2 | 3 | 4, frames: Record<string, Buffer>): Buffer {
  const body = Buffer.concat(Object.entries(frames).flatMap(([id, data]) =>
    [Buffer.from(id), Buffer.from(v === 2 ? by8(data.length).slice(1) : [...(v === 4 ? by7 : by8)(data.length), 0, 0]), data]));
  return Buffer.concat([Buffer.from("ID3"), Buffer.from([v, 0, 0, ...by7(body.length)]), body]);
}
function folder(files: Record<string, Buffer | string>): string {
  const dir = mkdtempSync(join(TMP, "card-"));
  for (const [name, data] of Object.entries(files)) {
    mkdirSync(dirname(join(dir, name)), { recursive: true });
    writeFileSync(join(dir, name), data);
  }
  return dir;
}
const lines = (bin: string, ...args: string[]) => execFileSync(bin, args).toString().trimEnd().split("\n");

test("the list: every MP3 below the folder by name, numbers by value, without what a Mac leaves beside them", () => {
  const dir = folder({ "10 last.mp3": "", "9 b.MP3": "", "9 A.mp3": "", "notes.txt": "", "._9 A.mp3": "", "Album/2 Café.mp3": "", "Album/1.mp3": "", "النجم.mp3": "" });
  assert.deepEqual(lines(SONG, "list", dir, join(dir, "missing")), ["9 A", "9 b", "10 last", "1", "2 Cafe", "No Latin name"]);
});

test("title and artist from ID3 2.2, 2.3 and 2.4; one the goggles' font cannot show gives way to the file's name", () => {
  const cover = Buffer.alloc(200_000, 0xff);     // looks like sound: it has to be stepped over
  const named = (t: Buffer) => lines(SONG, "decode", join(folder({ "File name.mp3": Buffer.concat([t, TONE]) }), "File name.mp3"), "44100", join(TMP, "x"))[0];
  assert.equal(named(tag(2, { TT2: latin("Señal"), TP1: latin("Ann") })), "Senal|Ann|1.04");
  assert.equal(named(tag(3, { APIC: cover, TIT2: utf16("Night – Drive"), TPE1: utf16("Bjørn") })), "Night - Drive|Bjorn|1.04");
  assert.equal(named(tag(4, { TPE1: utf8("Ann"), APIC: cover, TIT2: utf8("Low “Clouds”") })), 'Low "Clouds"|Ann|1.04');
  assert.equal(named(tag(4, { TPE1: utf8("Ann"), TIT2: utf8("النجم") })), "File name||1.04");
  assert.equal(named(Buffer.alloc(0)), "File name||1.04");
});

/** how strong a tone is in one side of 16-bit stereo, of full scale */
function strength(pcm: Int16Array, side: 0 | 1, hz: number, rate: number): number {
  let re = 0, im = 0;
  const from = 4000, n = Math.floor(rate / 2 / 20) * 20;       // half a second: whole periods of both tones
  for (let i = 0; i < n; i++) {
    const v = pcm[2 * (from + i) + side], a = 2 * Math.PI * hz * i / rate;
    re += v * Math.cos(a);
    im += v * Math.sin(a);
  }
  return Math.hypot(re, im) * 2 / n / 32768;
}

test("a song comes out with its pitch, sides and loudness at both rates the headphones use", () => {
  for (const rate of [44100, 48000]) {
    const out = join(TMP, `tone-${rate}`), [, played] = lines(SONG, "decode", join(HERE, "fixtures/tone.mp3"), String(rate), out);
    const b = readFileSync(out), pcm = new Int16Array(b.buffer, b.byteOffset, b.length / 2);
    assert.ok(Math.abs(pcm.length / 2 / rate - 1.045) < .002, played);
    assert.ok(Math.abs(strength(pcm, 0, 1000, rate) - .57) < .005 && Math.abs(strength(pcm, 1, 440, rate) - .284) < .003, `${rate}: loudness`);
    assert.ok(strength(pcm, 0, 440, rate) < .002 && strength(pcm, 1, 1000, rate) < .002, `${rate}: the sides stay apart`);
  }
});

test("a file cut in the middle plays as far as it goes; one without sound is no song", () => {
  const dir = folder({ "cut.mp3": TONE.subarray(0, 2150), "none.mp3": "not sound ".repeat(9000), "empty.mp3": "" });
  assert.match(lines(SONG, "decode", join(dir, "cut.mp3"), "44100", join(TMP, "x"))[1], /, 0\.5\d s, end 0$/);
  for (const name of ["none.mp3", "empty.mp3", "missing.mp3"]) assert.deepEqual(lines(SONG, "decode", join(dir, name), "44100", join(TMP, "x")), ["no song"]);
});

const BT = "bt=6", CONNECTING = "bt=5", GONE = "bt=2";          // bt.h's phases
const three = () => folder({ "a.mp3": seconds(5), "b.mp3": seconds(2), "c.mp3": seconds(5) });

test("songs follow each other round and round; previous restarts one that has played for more than three seconds", () => {
  assert.deepEqual(lines(PLAYER, three(), "40", BT, "scan=0", "see=a|", "play", "hear=5.5", "look", "next", "see=c|", "next", "see=a|",
    "previous", "see=c|", "hear=3.5", "previous", "see=at 0", "previous", "see=b|", "pick=0", "see=a|"),
  ["3 songs", "quiet - 0/3 a| at 0 of 5, volume 40", "plays bt 1/3 b| at 0 of 2, volume 40", "plays bt 2/3 c| at 0 of 5, volume 40",
    "plays bt 0/3 a| at 0 of 5, volume 40", "plays bt 2/3 c| at 0 of 5, volume 40", "plays bt 2/3 c| at 0 of 5, volume 40",
    "plays bt 1/3 b| at 0 of 2, volume 40", "plays bt 0/3 a| at 0 of 5, volume 40"]);
});

test("shuffle plays every song once before one comes again, and goes on from the one that plays when it is switched on", () => {
  const dir = folder(Object.fromEntries([..."abcdefgh"].map((c) => [`${c}.mp3`, seconds(5)])));
  const heard = lines(PLAYER, dir, "40", BT, "scan=0", "pick=3", "see=plays bt 3", "scan=1", "look", ...Array(8).fill(["next", "hear=.5", "look"]).flat())
    .slice(1).filter((l) => !l.endsWith("songs")).map((l) => l.split(" ")[2]);
  assert.equal(heard[0], heard[1]);
  assert.equal(heard.at(-1), "3/8", "back at the one it started from");
  assert.equal(new Set(heard).size, 8);
});

test("volume: ours follows the ear's curve; a headset with its own gets the sound whole and is told, and tells", () => {
  const run = (...steps: string[]) => lines(PLAYER, three(), "50", BT, "scan=0", "play", "see=plays bt", "hear=.5", ...steps);
  const [, , half, all, none] = run("peak", "volume=100", "hear=.5", "peak", "volume=-5", "hear=.5", "peak").map(Number);
  assert.ok(Math.abs(all / 32768 - .59) < .03 && Math.abs(half / all - 1 / 8) < .01, `${half} of ${all}`);
  assert.equal(none, 0);
  const [, , whole, told, tells] = run("own=30", "hear=.5", "peak", "volume=70", "look", "own=20", "look");
  assert.ok(Math.abs(Number(whole) / 32768 - .59) < .03, whole);
  assert.deepEqual([told, tells].map((l) => l.split("volume ")[1]), ["70", "20"]);
});

test("headphones: USB-C before Bluetooth, waits for a headset on its way, falls silent when they go", () => {
  const dir = three();
  assert.deepEqual(lines(PLAYER, dir, "40", "scan=0", "play", "see=quiet", "look", CONNECTING, "play", "rest=300", "look", BT, "see=bt", "pause", "see=quiet -",
    "usb=1", "play", "see=usb", "usb=0", "see=quiet -", BT, "play", "see=bt", GONE, "see=quiet -").slice(2).map((l) => l.split(" ").slice(0, 2).join(" ")),
  ["quiet -", "plays -", "plays bt", "quiet -", "plays usb", "quiet -", "plays bt", "quiet -"]);
});

test("the card is taken out: it says so; put back, the same song plays, or the first when the list was read meanwhile", () => {
  const [, , gone, on, none, found, first] = lines(PLAYER, folder({ "a.mp3": seconds(9), "b.mp3": seconds(90) }), "40", BT, "scan=0", "pick=1", "see=plays bt 1",
    "gone", "see=:", "back", "play", "see=plays bt 1/2 b| at 1", "gone", "scan=0", "back", "scan=0", "play", "see=plays bt 0/2 a|");
  assert.match(gone, /^quiet - 1\/2 b\|.*: No song can be read\. Is the card or drive in\?$/);
  assert.match(on, /^plays bt 1\/2 b\| at 1 of 94, volume 40$/);
  assert.deepEqual([none, found], ["0 songs", "2 songs"]);
  assert.match(first, /^plays bt 0\/2 a\|/);
});

test("songs that cannot be read are passed over in either direction; with none at all it says so", () => {
  assert.deepEqual(lines(PLAYER, folder({ "a.mp3": seconds(9), "b.mp3": "", "c.mp3": seconds(9) }), "40", BT, "scan=0", "play", "see=plays bt", "next", "see=c|", "previous", "see=a|")
    .slice(2).map((l) => l.split(" ")[2]), ["2/3", "0/3"]);
  assert.match(lines(PLAYER, folder({ "a.mp3": "", "b.mp3": "" }), "40", BT, "scan=0", "play", "see=:")[1], /^quiet - .*: No song can be read\. Is the card or drive in\?$/);
  assert.match(lines(PLAYER, folder({}), "40", BT, "scan=0", "play", "look")[1], /^quiet - 0\/0 \|/);
});

test("a film's sound: at the headphones' pace, or at its own without any; a jump leaves the rest out; the songs wait", () => {
  const run = (...steps: string[]) => lines(PLAYER, three(), "50", "scan=0", ...steps).slice(1);
  const [, waits, loud, taken, again] = run(BT, "play", "see=plays bt", "film=1", "see=quiet -", "put=1300", "state=1", "hear=.4", "peak", "state=0", "rest=50", "taken",
    "film=0", "play", "see=plays bt");
  assert.match(waits!, /^quiet - /);
  assert.ok(Math.abs(Number(loud) / 10000 - 1 / 8) < .01, loud);
  const [part, ms, behind, state] = taken!.split(" ").map(Number);
  assert.ok(part === 0 && ms! > 400 && ms! < 900 && behind === 300 && state === 0, taken);
  assert.match(again!, /^plays bt /);
  // nobody hears it: 300 ms take 300 ms, then what is left of 1300 is jumped over; a headset comes, and goes
  const [alone, jumped, found, gone, end] = run("film=1", "put=1300", "state=1", "rest=300", "taken", "jump", "put=100", "rest=400", "taken", BT, "see=plays bt",
    "put=1000", GONE, "see=quiet -", "taken");
  assert.ok(Math.abs(Number(alone!.split(" ")[1]) - 300) < 120, alone);
  assert.equal(jumped, "1 1400 0 1");
  assert.match(found!, /^plays bt /);
  assert.match(gone!, /^quiet - /);
  assert.match(end!, /^1 \d+ 300 0$/, "it pauses the film");
  // the stick sets the headphones' volume from the film's screen, and their buttons go to the film
  assert.deepEqual(run("film=1", BT, "state=1", "louder=15", "next", "next", "previous", "rest=60", "link", "pause", "look")
    .map((l) => l.replace(/ .*\|.*/, "")), ["65 0 1 ", "quiet"]);
});

test("the picture of the sound shows what has reached the ear, and nothing once it is quiet", () => {
  const [, , heard, silent] = lines(PLAYER, three(), "10", BT, "scan=0", "play", "see=plays bt", "hear=1", "heard", "pause", "see=quiet -", "scan=0", "heard");
  assert.match(heard, /^\d{4,5} at 44100$/, "at full strength, however quiet it is set");
  assert.ok(silent);
});
