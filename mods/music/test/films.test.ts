// Films on the laptop: their files and subtitles, and what is seen of them as the goggles' buttons are pressed, with
// stand-in headphones and a decoder that gives one shade a picture. The films are ffmpeg's test picture, 64x36, 25 a
// second, two seconds: film.mp4 H.264, AAC and tx3g; film.mkv H.265, MP3 and SRT; film-ass.mkv H.265, AAC and ASS. What
// is expected of them is what ffprobe lists. long.mp4: five minutes, one picture a second, every tenth a key one, no
// sound. laced.mkv: six seconds, ten a second, a key one every three, MP3 with a click at every second, eight packets to
// a block as mkvmerge has them. late.mkv: ten a second, seven seconds, a second of MP3 at 24 kHz from 5.4 s on. Files
// other programs write are put together here.
import assert from "node:assert/strict";
import { execFile, execFileSync } from "node:child_process";
import { copyFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, extname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";
import { deflateSync } from "node:zlib";
import { hostC, linuxC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import contract from "../contract.json" with { type: "json" };
import { block, el, num, u32 } from "./matroska.ts";

const { after, before, test } = hostC;

const HERE = dirname(fileURLToPath(import.meta.url));
const TMP = tmpDir("music-films-");
const BIN = join(TMP, "film"), PLAY = join(TMP, "play"), WATCH = join(TMP, "watch");
const ROOT = resolve(HERE, "../../.."), UI = join(ROOT, "device/lib/ui"), COMMON = join(ROOT, "device/runtime/common");
before(async () => {
  const asan = process.env.TG_ASAN === "1" ? ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] : [];
  const build = (out: string, driver: string, src: string[], ...more: string[]) => promisify(execFile)("cc", [...asan, "-O1", "-Wall", "-Wextra", "-std=gnu11", "-DTG_HOST",
    "-I", join(HERE, "../gen"), "-I", join(ROOT, "device/sdk"), "-I", COMMON, "-I", UI, "-o", out, join(HERE, driver),
    ...src.map((f) => join(HERE, `../src/${f}.c`)), ...more, "-lm", "-lpthread", "-ldl"]);
  const reads = ["film_file", "subtitles", "film_sound", "film_decoder"], plays = [...reads, "player", "song"];
  await Promise.all([build(BIN, "film_driver.c", [...reads, "film_picture"], join(COMMON, "tgc.c")), build(PLAY, "play_driver.c", plays, join(COMMON, "tgc.c")),
    build(WATCH, "watch_driver.c", [...plays, "film_play", "film_picture", "film_notes", "parts"], join(UI, "draw.c"), join(COMMON, "tgc.c"))]);
});
after(() => rmSync(TMP, { recursive: true, force: true }));

const film = (name: string) => resolve(HERE, "fixtures", name);
const run = (...args: (string | number)[]) => execFileSync(BIN, args.map(String)).toString().trimEnd().split("\n");
const file = (name: string, data: Buffer | string) => { const p = join(mkdtempSync(join(TMP, "d-")), name); writeFileSync(p, data); return p; };
/** per track: how many packets, how many of them key ones, the first and the last time in ms, the bytes of all */
function packets(path: string) {
  const out = run("packets", path), all = out.filter((l) => /^\d+ [01] /.test(l)).map((l) => l.split(" ").map(Number));
  assert.equal(out.at(-1), "end 0");
  return [...new Set(all.map((p) => p[0]))].sort().map((t) => {
    const of = all.filter((p) => p[0] === t), us = of.map((p) => p[2]!).filter((v) => v !== -1);
    return [of.length, of.filter((p) => p[1]).length, Math.min(...us) / 1000, Math.max(...us) / 1000, of.reduce((a, p) => a + p[4]!, 0)];
  });
}

test("a film's packets: in MP4 and in Matroska, video as the decoder takes it", () => {
  assert.deepEqual(run("packets", film("film.mp4")).slice(0, 4), ["2000000 us", "track 0 kind 1 codec 1 avc1 '' '' 64x36 config 0",
    "track 1 kind 2 codec 3 mp4a '' '' 0x0 config 5", "track 2 kind 3 codec 7 tx3g 'ind' '' 0x0 config 0"]);
  assert.deepEqual(run("packets", film("film.mkv")).slice(0, 4), ["2023000 us", "track 0 kind 1 codec 2 V_MPEGH/ISO/HEVC '' '' 64x36 config 0",
    "track 1 kind 2 codec 4 A_MPEG/L3 '' '' 0x0 config 0", "track 2 kind 3 codec 5 S_TEXT/UTF8 '' '' 0x0 config 0"]);
  const mp4 = packets(film("film.mp4")), mkv = packets(film("film.mkv"));
  assert.deepEqual([mp4[0]!.slice(0, 4), mp4[1]!.slice(0, 4), mp4[2]!.slice(0, 4)], [[50, 2, 0, 1960], [95, 95, -21.333, 1984], [5, 5, 0, 1800]]);
  assert.deepEqual([mkv[0]!.slice(0, 4), mkv[1]!.slice(0, 4), mkv[2]!.slice(0, 4)], [[50, 2, 0, 1960], [85, 85, -23.021, 1992.979], [2, 2, 200, 1000]]);
  const raw = join(TMP, "raw"), units = (b: Buffer) => b.toString("latin1").split("\0\0\0\x01").slice(1);
  run("raw", film("film.mp4"), 0, raw);
  const h264 = units(readFileSync(raw)).map((u) => u.charCodeAt(0) & 31);
  assert.deepEqual([h264.slice(0, 2), h264.filter((t) => t === 7).length, h264.filter((t) => t === 5).length], [[7, 8], 2, 2]);
  run("raw", film("film.mkv"), 0, raw);
  const h265 = units(readFileSync(raw)).map((u) => u.charCodeAt(0) >> 1);
  assert.deepEqual([h265.slice(0, 3), h265.filter((t) => t === 32).length, h265.filter((t) => t < 32).length], [[32, 33, 34], 2, 50]);
});

test("a jump goes to a key picture, with the sound and the subtitle that last into it", () => {
  const to = (f: string, ms: number, on: number) => run("seek", film(f), ms, on).map((l) => l.split(" ").slice(0, 3).map(Number));
  assert.deepEqual(to("film.mp4", 999, 0), [[0], [0, 1, 0], [1, 1, 0], [2, 1, 0]]);
  assert.deepEqual(to("film.mp4", 999, 1), [[1_000_000], [0, 1, 1_000_000], [1, 1, 981_333], [2, 1, 1_000_000]]);
  assert.deepEqual(to("film.mp4", 1900, 0)[0], [1_000_000]);
  assert.deepEqual(to("film.mkv", 1900, 0).filter((p) => p[0] !== 1), [[1_000_000], [0, 1, 1_000_000], [2, 1, 1_000_000]]);
  assert.deepEqual(to("film.mkv", 500, 1)[0], [1_000_000]);
  const bars = run("shape", film("film.mp4"), 10)[0]!.trim().split(" ").map(Number);
  assert.ok(Math.max(...bars) === 1 && bars[0]! > .5 && bars[5]! > .5 && bars[3]! < .5, bars.join(" "));
  assert.deepEqual(run("peek", film("film.mp4"), film("film.mkv"), join(HERE, "film_driver.c")), ["2000000", "2023000", "0"]);
});

/* ---- MP4 as large films have it ---- */

const u64 = (n: number) => Buffer.concat([u32(Math.floor(n / 2 ** 32)), u32(n % 2 ** 32)]);
/** the same file with some of its boxes made anew */
function remade(b: Buffer, make: (type: string, body: Buffer) => [string, Buffer] | undefined): Buffer {
  const out: Buffer[] = [];
  for (let at = 0; at < b.length;) {
    const size = b.readUInt32BE(at), type = b.toString("latin1", at + 4, at + 8), body = b.subarray(at + 8, at + size);
    const [name, to] = ["moov", "trak", "mdia", "minf", "stbl"].includes(type) ? [type, remade(body, make)] : make(type, body) ?? [type, body];
    out.push(u32(to.length + 8), Buffer.from(name), to);
    at += size;
  }
  return Buffer.concat(out);
}
/** ... with 64-bit places */
const wide = (b: Buffer, grown: number) => remade(b, (type, body) => type !== "stco" ? undefined : ["co64",
  Buffer.concat([body.subarray(0, 8), ...Array.from({ length: body.readUInt32BE(4) }, (_, i) => u64(body.readUInt32BE(8 + 4 * i) + grown))])]);

test("an MP4 with 64-bit places reads the same; one in pieces, one cut off and something else are refused in words", () => {
  const b = readFileSync(film("film.mp4")), grown = wide(b, 0).length - b.length;
  assert.ok(grown > 0);
  const big = file("big.mp4", wide(b, grown));
  assert.deepEqual(run("packets", big), run("packets", film("film.mp4")));
  const put = (...pairs: [string, string][]) => Buffer.from(pairs.reduce((s, [a, z]) => s.replace(a, z), b.toString("latin1")), "latin1");
  for (const pieces of [put(["stts", "xxxx"], ["udta", "mvex"]), put(["udta", "mvex"])])     // the first piece may be in its index
    assert.deepEqual(run("packets", file("pieces.mp4", pieces)), ["This MP4 is stored in pieces. Save it as a normal MP4 first."]);
  assert.deepEqual(run("packets", file("text.mp4", put(["sbtl", "text"]))), run("packets", film("film.mp4")), "subtitles as MP4Box names them");
  let made = 0;
  const back = remade(b, (type) => type !== "stts" || made++ ? undefined : [type, Buffer.concat([0, 3, 10, 512, 1, 2 ** 32 - 1536, 39, 512].map(u32))]);
  assert.ok(packets(file("back.mp4", back))[0]![3]! < 2000, "a clock that was set back while it recorded");
  const moov = b.indexOf("moov") - 4;
  assert.deepEqual(run("packets", file("cut.mp4", b.subarray(0, moov))), ["This file is not complete. Copy it to the card again."]);
  assert.deepEqual(run("packets", file("other.mp4", "a text of more than twelve letters")), ["This is no MP4 or MKV film."]);
  assert.deepEqual(run("packets", join(TMP, "missing.mp4")), ["This file cannot be read. Is the card or drive in?"]);
});

test("damaged copies end or are refused, whatever is wrong with them", () => {
  for (const f of ["film.mp4", "film.mkv", "film-ass.mkv"]) assert.deepEqual(run("harm", film(f), 7, 300), ["whole"]);
});

/* ---- Matroska as other programs write it ---- */

/** an endless segment and clusters, as something that records live leaves them */
const endless = (id: string, ...body: Buffer[]) => Buffer.concat([Buffer.from(id, "hex"), Buffer.from("01ffffffffffffff", "hex"), ...body]);
const packed = (how: number, ...head: Buffer[]) => el(0x6d80, el(0x6240, el(0x5034, el(0x4254, num(how)), ...head)));
const segment = (...parts: Buffer[]) => file("made.mkv", Buffer.concat([el(0x1a45dfa3, el(0x4282, "matroska")), endless("18538067", ...parts)]));
const cluster = (blocks: Buffer[]) => endless("1f43b675", ...blocks);
const matroska = (tracks: Buffer[], ...clusters: Buffer[][]) => segment(el(0x1549a966, el(0x2ad7b1, num(1_000_000))), el(0x1654ae6b, ...tracks), ...clusters.map(cluster));
/** the same with its length and an index, which only leads to its start */
function lasting(ms: number, tracks: Buffer[], blocks: Buffer[]) {
  const length = Buffer.alloc(8), index = (at: number) => el(0x1c53bb6b, el(0xbb, el(0xb3, num(0)), el(0xb7, el(0xf7, num(1)), el(0xf1, num(at)))));
  length.writeDoubleBE(ms);
  const head = Buffer.concat([el(0x1549a966, el(0x2ad7b1, num(1_000_000)), el(0x4489, length)), el(0x1654ae6b, ...tracks)]);
  return segment(head, index(head.length + index(0).length), cluster(blocks));
}

test("Matroska with several packets in a block, packed ones, and no sizes", () => {
  const mp3 = el(0xae, el(0xd7, num(1)), el(0x83, num(2)), el(0x86, "A_MPEG/L3"), el(0x22b59c, "eng"), el(0x22b59d, "pt-BR"));
  const text = el(0xae, el(0xd7, num(2)), el(0x83, num(17)), el(0x86, "S_TEXT/UTF8"), el(0x536e, "Forced"), packed(0));
  const cut = el(0xae, el(0xd7, num(3)), el(0x83, num(17)), el(0x86, "S_TEXT/UTF8"), packed(3, el(0x4255, "Hel")));
  const path = matroska([mp3, text, cut],
    [el(0xe7, num(5000)), block(1, 10, 0x82, Buffer.from([2, 3, 4]), "aaabbbbcc"), block(1, 100, 0x86, Buffer.from([2, 0x83, 0xc0]), "aaabbbbcc")],
    [el(0xe7, num(6000)), block(1, 0xfff6, 0x84, Buffer.from([2]), "aaabbbccc"),
      el(0xa0, el(0xa1, Buffer.from([0x82, 0, 20, 0]), deflateSync("Halo.")), el(0x9b, num(1500))), block(3, 30, 0x80, "lo.")]);
  const out = run("packets", path), sums = (...s: string[]) => s.map((t) => run("packets", matroska([mp3], [block(1, 0, 0x80, t)])).at(-2)!.split(" ")[5]);
  assert.deepEqual(out.slice(1, 4), ["track 0 kind 2 codec 4 A_MPEG/L3 'pt' '' 0x0 config 0", "track 1 kind 3 codec 5 S_TEXT/UTF8 'eng' 'Forced' 0x0 config 0",
    "track 2 kind 3 codec 5 S_TEXT/UTF8 'eng' '' 0x0 config 0"]);
  const [a, b, c, bbb, ccc, hello] = sums("aaa", "bbbb", "cc", "bbb", "ccc", "Hello.");
  assert.deepEqual(out.slice(4, -1), [`0 1 5010000 0 3 ${a}`, `0 1 -1 0 4 ${b}`, `0 1 -1 0 2 ${c}`, `0 1 5100000 0 3 ${a}`, `0 1 -1 0 4 ${b}`, `0 1 -1 0 2 ${c}`,
    `0 1 5990000 0 3 ${a}`, `0 1 -1 0 3 ${bbb}`, `0 1 -1 0 3 ${ccc}`, out[13], `2 1 6030000 0 6 ${hello}`]);
  assert.match(out[13]!, /^1 1 6020000 1500000 5 /);
  assert.deepEqual(run("text", path, 6000, 6100, 7600), ["|", "Halo.|", "|"]);
});

/** the elements in this part of a file */
function* kids(b: Buffer, at = 0, end = b.length) {
  while (at < end) {
    const name = Math.clz32(b[at]!) - 23, n = Math.clz32(b[at + name]!) - 23, data = at + name + n;
    const next = data + Number(BigInt(`0x${b.toString("hex", at + name, data)}`) & (1n << BigInt(7 * n)) - 1n);
    yield { id: b.readUIntBE(at, name), at, data, end: next };
    at = next;
  }
}

test("Matroska with its parts where an editor has left them, and with a cover before the film", () => {
  const LIST = 0x114d9b74, INFO = 0x1549a966, TRACKS = 0x1654ae6b, CUES = 0x1c53bb6b, CLUSTER = 0x1f43b675;
  const b = readFileSync(film("film.mkv")), seg = [...kids(b)][1]!, parts = [...kids(b, seg.data, seg.end)];
  const body = (id: number) => { const p = parts.find((x) => x.id === id)!; return b.subarray(p.data, p.end); };
  const [info, tracks, cues] = [INFO, TRACKS, CUES].map((id) => el(id, body(id))) as [Buffer, Buffer, Buffer];
  const pictures = parts.filter((p) => p.id === CLUSTER), from = pictures[0]!.at, to = pictures.at(-1)!.end;
  const list = (...of: [number, number][]) => el(LIST, ...of.map(([id, at]) => el(0x4dbb, el(0x53ab, num(id)), el(0x53ac, num(at)))));
  /** the pictures stay where they are, for the cues' sake; the first list names the parts behind them, or only another list there */
  const moved = (front: Buffer[], behind: Buffer[], second = false) => {
    let at = to - seg.data;
    const places = behind.map((p): [number, number] => { at += p.length; return [p.readUInt32BE(0), at - p.length]; });
    const first = second ? list([LIST, at]) : list(...places), room = from - seg.data - Buffer.concat([first, ...front]).length - 9;
    return file("moved.mkv", Buffer.concat([b.subarray(0, seg.at), endless("18538067", first, ...front, el(0xec, Buffer.alloc(room)),
      b.subarray(from, to), ...behind, ...second ? [list(...places)] : [])]));
  };
  const seen = (path: string) => [...run("packets", path), ...run("seek", path, 1900, 0)], whole = seen(film("film.mkv"));
  assert.deepEqual(seen(moved([], [info, tracks, cues])), whole);
  assert.deepEqual(seen(moved([info, tracks], [cues], true)), whole);
  assert.deepEqual(seen(moved([info], [cues, tracks], true)), whole);
  assert.deepEqual(run("packets", moved([info, tracks], [el(CUES)])), run("packets", film("film.mkv")), "an index with nothing in it");
  const cover = el(0xae, el(0xd7, num(9)), el(0x83, num(1)), el(0x86, "V_MJPEG"));
  const first = moved([info], [el(TRACKS, cover, body(TRACKS)), cues]);
  assert.equal(run("seek", first, 1900, 0)[0], "1000000");
  assert.ok(Math.max(...run("shape", first, 10)[0]!.trim().split(" ").map(Number)) > 0);
});

test("Matroska made to do harm: lists in lists, elements without end, a head that would fill the memory", () => {
  const text = (...more: Buffer[]) => el(0xae, el(0xd7, num(1)), el(0x83, num(17)), el(0x86, "S_TEXT/UTF8"), ...more);
  const deep = Buffer.concat(Array.from({ length: 300_000 }, (_, i) => Buffer.concat([Buffer.from("624001000000", "hex"), u32((299_999 - i) * 10)])));
  assert.equal(run("packets", matroska([text(el(0x6d80, deep))], [block(1, 0, 0x80, "a")])).at(-1), "end 0");
  assert.match(run("packets", matroska([text(packed(3, el(0x4255, Buffer.alloc(300))))], [block(1, 0, 0x80, "a")]))[1]!, / codec 0 /);
  assert.deepEqual(run("packets", file("many.mkv", Buffer.concat([el(0x1a45dfa3, el(0x4282, "matroska")), endless("18538067", Buffer.from("ec80".repeat(200_000), "hex"),
    el(0x1654ae6b, text()), endless("1f43b675", block(1, 0, 0x80, "a")))]))), ["This file is not complete. Copy it to the card again."]);
});

/* ---- subtitles ---- */

test("subtitles from inside a film: tx3g, SRT and ASS", () => {
  for (const f of ["film.mp4", "film.mkv", "film-ass.mkv"])
    assert.deepEqual(run("text", film(f), 100, 300, 950, 1200, 1900), ["|", "Satu, dua|", "|", "Baris satu", "baris dua|", "|"], f);
  const ass = el(0xae, el(0xd7, num(1)), el(0x83, num(17)), el(0x86, "S_TEXT/ASS"));
  const say = (at: number, t: string) => el(0xa0, el(0xa1, Buffer.from([0x81, 0, at, 0]), t), el(0x9b, num(50)));
  assert.deepEqual(run("text", matroska([ass], [say(0, "0,0,Default,,0,0,0,,{\\i1}Tunggu,{\\i0} di sini\\N- Baik"), say(100, "1,0,Sign,,0,0,0,,{\\p1}m 0 0 l 9 9{\\p0}")]), 10, 110),
    ["Tunggu, di sini", "- Baik|", "|"]);
  const srt = el(0xae, el(0xd7, num(1)), el(0x83, num(17)), el(0x86, "S_TEXT/UTF8"));
  assert.deepEqual(run("text", matroska([srt], [say(0, "<00:01.5>Buka<i>")]), 10), ["Buka|"], "a mark at the very end");
});

const srt = (...texts: string[]) => texts.map((t, i) => `${i + 1}\r\n00:00:0${i},000 --> 00:00:0${i},900\r\n${t}\r\n`).join("\r\n");

test("subtitle files: marks taken off, letters brought to what the goggles have, any of the usual encodings", () => {
  const at = (name: string, data: Buffer | string, ...ms: number[]) => run("text", file(name, data), ...ms);
  const lines = srt("{\\an8}<b>Café</b> — “ya”…", "a < b &amp; c", "<font color=\"#fff\">♪ la la ♪</font>", " \r\n");
  assert.deepEqual(at("a.srt", `\ufeff${lines}`, 100, 950, 1100, 2100, 3100), ['Cafe - "ya"...|', "|", "a < b & c|", "~ la la ~|", "|"]);
  assert.deepEqual(at("b.srt", Buffer.from([0xff, 0xfe, ...Buffer.from(srt("Señor"), "utf16le")]), 100), ["Senor|"]);
  assert.deepEqual(at("c.srt", Buffer.concat([Buffer.from("1\n0:0:0,0 --> 0:0:1,5\n"), Buffer.from([0x93, 0x4e, 0x6f, 0xeb, 0x6c, 0x94, 0x85])]), 100, 1400, 1600), ['"Noel"...|', '"Noel"...|', "|"]);
  assert.deepEqual(at("d.vtt", "WEBVTT\n\n00:01.500 --> 00:02.000 line:0\n<v Ann>Hi\n\n1:00:00.000 --> 1:00:01.000\nLate", 1600, 3_600_500), ["Hi|", "Late|"]);
  assert.deepEqual(at("y.vtt", "WEBVTT\nKind: captions\n\n00:00:00.240 --> 00:00:02.389 align:start position:0%\n \nto<00:00:00.560><c> my</c><00:00:00.720><c> channel</c>\n\n" +
    "00:00:02.389 --> 00:00:02.399 align:start position:0%\nto my channel\n \n", 1000), ["to my channel|"], "YouTube's own");
  assert.deepEqual(at("e.srt", srt("السلام عليكم"), 100), ["foreign", "|"]);
  assert.deepEqual(at("f.srt", "no subtitles in here", 100), ["none"]);
  // two at once, in the wrong order
  assert.deepEqual(at("g.srt", "2\n00:00:01,000 --> 00:00:03,000\nB\n\n1\n00:00:00,000 --> 00:00:02,000\nA\n", 500, 1500, 2500), ["A|", "A", "B|", "B|"]);
});

test("subtitle files made to take minutes are read in a moment", () => {
  const cue = "1\n00:00:01,000 --> 00:00:02,000\n", read = (text: string) => execFileSync(BIN, ["text", file("s.srt", text), "1500"], { timeout: 8000 }).toString();
  read(cue + "<a".repeat(400_000));
  read(Array.from({ length: 100_000 }, (_, i) => `${cue}${i}\n`).join("\n"));
});

test("which subtitle files belong to a film", () => {
  const dir = dirname(file("Night Drive (2019).mkv", ""));
  for (const n of ["Night Drive (2019).srt", "Night Drive (2019).id.srt", "Night Drive (2019).en.forced.srt", "Night Drive (2019) 2.srt", "Other film.srt", "._Night Drive (2019).srt"])
    copyFileSync(film("film.mp4"), join(dir, n));
  assert.deepEqual(run("beside", join(dir, "Night Drive (2019).mkv")), ["2|Night Drive (2019) 2.srt", "en.forced|Night Drive (2019).en.forced.srt",
    "From the file|Night Drive (2019).srt", "Indonesian|Night Drive (2019).id.srt", "Other film|Other film.srt"]);
  writeFileSync(join(dir, "Other film.mp4"), "");
  assert.deepEqual(run("beside", join(dir, "Other film.mp4")), ["From the file|Other film.srt"]);
});

/* ---- the picture, the sound, and both together ---- */

test("every shape of film on the panel: whole, wide, stretched", () => {
  const lies = (w: number, h: number, sw: number, sh: number, how: number, turn = 0) => run("fit", w, h, sw, sh, how, turn)[0];
  assert.deepEqual([0, 1, 2].map((how) => lies(1920, 804, 1920, 804, how)), ["0 138 1920 804 true", "0 0 1920 1080 true", "0 0 1920 1080 true"]);
  assert.deepEqual([0, 1, 2].map((how) => lies(720, 480, 640, 480, how)), ["240 0 1440 1080 true", "0 0 1920 1080 true", "0 0 1920 1080 true"]);
  assert.deepEqual([lies(1280, 534, 1280, 534, 0), lies(1440, 1080, 1920, 1080, 0), lies(608, 1080, 608, 1080, 0), lies(64, 36, 64, 36, 0)],
    ["0 138 1920 802 true", "0 0 1920 1080 true", "656 0 608 1080 true", "0 0 1920 1080 true"]);
  assert.deepEqual([1, 3].map((turn) => lies(608, 1080, 9, 16, 0, turn)), Array(2).fill("656 0 608 1080 true"), "a phone's, held upright");
  assert.deepEqual([lies(1920, 1080, 16, 9, 0, 2), lies(1280, 534, 1280, 534, 0, 2), lies(350, 622, 9, 16, 0, 1)], ["0 0 1920 1080 true", "0 138 1920 802 true", "656 0 608 1080 true"]);
});

/** film.mp4 as a phone writes it that was held another way: only its track says so */
function held(turn: number, mirrored = false): Buffer {
  const one = 0x10000, [x, xy, y, yy] = [[one, 0, 0, one], [0, one, -one, 0], [-one, 0, 0, -one], [0, -one, one, 0]][turn]!, [xx, yx] = mirrored ? [-x!, -y!] : [x, y];
  return remade(readFileSync(film("film.mp4")), (type, body) => type !== "tkhd" ? undefined :
    [type, Buffer.concat([body.subarray(0, 40), ...[xx!, xy!, 0, yx!, yy!, 0, 0, 0, 2 ** 30].map((n) => u32(n >>> 0)), body.subarray(76)])]);
}

test("a film from a phone stands upright however it was held", () => {
  assert.deepEqual([0, 1, 2, 3].map((turn) => run("size", file("held.mp4", held(turn)))[0]), [0, 1, 2, 3].map((turn) => `64x36 of ${turn % 2 ? "36x64" : "64x36"} turned ${turn}`));
  assert.deepEqual([0, 1, 2, 3].map((turn) => run("size", file("held.mp4", held(turn, true)))[0]!.at(-1)), ["0", "1", "2", "3"], "the camera beside the screen may store a mirror's picture");
  for (const [turn, left, right] of [[1, 656, 1264], [2, 0, 1920]] as const) {
    const c = cinema(file("held.mp4", held(turn))), ppm = join(TMP, "held.ppm");
    assert.match(c.watch(1000, "found", "key OK", "key UP", "see", `dump ${ppm}`)[0]!, turn === 1 ? /; Whole picture;/ : /; Fills the screen;/);
    const row = readFileSync(ppm).subarray(-1080 * 1920 * 3).subarray(200 * 1920 * 3, 201 * 1920 * 3), seen = Array.from({ length: 1920 }, (_, x) => row[3 * x]! > 8);
    assert.deepEqual([seen.indexOf(true), seen.lastIndexOf(true) + 1], [left, right]);
  }
});

test("the pictures' size is read from their own settings; MP3 sound comes out whole", () => {
  assert.deepEqual([run("size", film("film.mp4")), run("size", film("film.mkv"))], [["64x36 of 64x36 turned 0"], ["64x36 of 64x36 turned 0"]]);
  const pcm = join(TMP, "pcm");
  assert.deepEqual(run("sound", film("film.mkv"), pcm), ["48000 Hz, 97920 frames from -23021 us"]);
  assert.equal(readFileSync(pcm).length, 97920 * 4);
});

const play = (name: string, from: number, ...steps: string[]) => slowly(0, name, from, ...steps);
/** from a card that takes so many microseconds for each packet */
const slowly = (us: number, name: string, from: number, ...steps: string[]) =>
  execFileSync(PLAY, [resolve(film("."), name), String(from), ...steps], { env: { ...process.env, TG_FILM_SLOW: String(us) } }).toString().trimEnd().split("\n");
const over = (name: string, ...steps: string[]) => play(name, 0, "bt=1", "play", "found", ...steps, "look").at(-1)!;

/** H.264 of this many 16-pixel squares, as far as its settings; the pictures' content is never looked at */
function h264(across: number, down: number): Buffer {
  const ue = (n: number) => { const b = (n + 1).toString(2); return b.padStart(2 * b.length - 1, "0"); };
  const bits = `010000100000000000101000${ue(0)}${ue(0)}${ue(2)}${ue(1)}0${ue(across - 1)}${ue(down - 1)}11001`;
  const set = Buffer.from([0x67, ...bits.match(/.{1,8}/g)!.map((x) => parseInt(x.padEnd(8, "0"), 2))]);
  return el(0xae, el(0xd7, num(1)), el(0x83, num(1)), el(0x86, "V_MPEG4/ISO/AVC"), el(0x63a2, Buffer.from([1, 66, 0, 40, 0xff, 0xe1, 0, set.length]), set, Buffer.from([1, 0, 1, 0x68])));
}
const key = (at: number) => block(1, at, 0x80, u32(2), Buffer.from([0x65, 0x88])), next = (at: number) => block(1, at, 0, u32(2), Buffer.from([0x41, 0x9a]));
const mp3 = el(0xae, el(0xd7, num(2)), el(0x83, num(2)), el(0x86, "A_MPEG/L3"));

test("one picture with minutes of sound: it is seen, and the sound is not all read at once; one too narrow is refused", () => {
  const frame = Buffer.concat([Buffer.from([0xff, 0xfb, 0xe4, 0]), Buffer.alloc(956)]);
  const minutes = (more: Buffer[]) => Array.from({ length: 20 }, (_, c) => [el(0xe7, num(c * 24_000)), ...c ? c % 3 ? [] : more : [key(0)], ...Array.from({ length: 1000 }, (_, i) => block(2, i * 24, 0x80, frame))]);
  const begins = (more: Buffer[]) => play(matroska([h264(20, 12), mp3], ...minutes(more)), 0, "bt=1", "play", "found", "run=300", "look", "ahead").slice(-2);
  assert.match(begins([]).join(), /picture 0,(\d|1[0-2]) MB, [1-8] again/);
  assert.match(begins([next(0)]).join(), /picture 0,(\d|1[0-2]) MB, 0 again/, "that must not come between a picture and the one it builds on");
  assert.deepEqual(play(matroska([h264(4, 144)], [key(0)]), 0), ["The goggles cannot decode pictures of this size."]);
});

test("a film runs by its sound from the first picture to the last, and stands while it is paused", () => {
  const [ran, over] = play("film.mkv", 0, "bt=1", "play", "run=6000", "look");
  const [, n, first, last, odd] = /^(\d+) pictures, (\d+) to (\d+), off by \d+, (\d+) odd/.exec(ran!)!.map(Number);
  assert.ok(n! > 25 && n! <= 50 && first! < 200 && last === 1960 && odd === 0, ran);
  assert.match(over!, /, over$/);
  const [stood] = play("film.mkv", 700, "bt=1", "found", "look", "run=300", "look");
  assert.equal(stood, "at 700 of 2023, picture 680");
});

test("a jump leads to the very picture, a fast search to the key pictures", () => {
  assert.deepEqual(play("film.mkv", 0, "found", "jump=1500", "found", "look", "jump=100", "found", "look", "jump=1900", "found", "look"),
    ["at 1500 of 2023, picture 1480", "at 100 of 2023, picture 80", "at 1523 of 2023, picture 1520"], "at most to half a second before the end");
  assert.deepEqual(play("film.mkv", 0, "found", "scan=300", "found", "look", "back=900", "found", "look", "scan=1500", "found", "look"),
    ["at 1000 of 2023, picture 1000", "at 0 of 2023, picture 0", "at 1000 of 2023, picture 1000"]);
});

test("a jump before the film's first picture is a jump like the others", () => {
  assert.deepEqual(play("film.mkv", 0, "bt=1", "play", "rest=50", "jump=1500", "look", "found", "look"), ["at 1500 of 2023, picture -1, searching", "at 1500 of 2023, picture 1480"]);
});

test("after a jump the sound fits the picture, with several packets of it in a block too", () => {
  const at = play("laced.mkv", 0, "bt=1", "play", "found", "jump=4500", "found", "run=1200").map((l) => /^a click is heard at (\d+)$/.exec(l)?.[1]).filter(Boolean).map(Number);
  assert.ok(at.length === 1 && Math.abs(at[0]! - 5000) < 80, at.join(" "));
});

test("a film ends whatever happened in its last moment", () => {
  assert.match(over("film.mkv", "upto=1850", "pause", "run=60", "play", "run=2500"), /, over$/, "paused and played again when all its sound was on its way");
  const longer = lasting(4000, [h264(20, 12)], [key(0), next(1000), next(2000)]);         // its last part has no picture, and no sound the goggles can decode
  assert.equal(over(longer, "jump=9000", "found", "run=1500"), "at 3500 of 4000, picture 2000, over");
  assert.equal(over(longer, "loses=1000", "jump=9000", "found", "run=1500"), "at 3500 of 4000, picture 2000, over", "the decoder has left a picture out");
});

test("a decoder that gives no more pictures in the middle of a film is noticed", () => {
  const ten = matroska([h264(20, 12)], [key(0), ...Array.from({ length: 60 }, (_, i) => next(i * 100 + 100))]);
  assert.match(over(ten, "run=300", "silent", "run=5000"), /The goggles' decoder has given up\. Open the film again\.$/);
});

test("sound that begins late is heard in time and at its own speed", () => {
  const [heard, ran, rate, lasts, end] = slowly(30_000, "late.mkv", 0, "bt=1", "play", "found", "upto=300", "run=15000", "rate", "lasts", "look");
  assert.equal(rate, "24000 Hz");
  assert.ok(Math.abs(parseInt(heard!.split(" at ")[1]!) - 5400) < 80, heard);
  assert.ok(Math.abs(parseInt(lasts!) - 1000) < 80, lasts);
  const [, n, off, odd, stood] = /^(\d+) pictures, \d+ to 6900, off by (\d+), (\d+) odd, stood (\d+)$/.exec(ran!)!.map(Number);
  assert.ok(n! > 62 && off! < 60 && !odd && stood! < 400, ran);         // of 66, one every 100 ms
  assert.match(end!, /^at 69[4-9]\d of 7000, picture 6900, over$/, "the last picture is seen as long as the others");
});

/* ---- the screen ---- */

const SEEN = "Ann's AirPods Pro at 50, 5:00";
/** a folder with the long film in it, or another, and subtitles beside it, and the notes the mod keeps */
function cinema(which = "long.mp4") {
  const dir = mkdtempSync(join(TMP, "c-")), path = join(dir, `Night.Drive${extname(which)}`);
  copyFileSync(film(which), path);
  writeFileSync(join(dir, "Night.Drive.en.srt"), "1\n00:01:50,000 --> 00:02:00,000\n<i>Over the ridge</i>\nbefore dark.\n");
  writeFileSync(join(dir, "Night.Drive.id.srt"), "1\n00:01:50,000 --> 00:02:00,000\nLewat punggung bukit\n");
  const env = { ...process.env, TG_DATA_DIR: dir, TG_RUN_DIR: dir, TG_UI_FONTS: join(UI, "font") };
  return { path, notes: () => readFileSync(join(dir, "films"), "utf8"),
    watch: (from: number, ...script: string[]) => execFileSync(WATCH, [path, String(from)], { env, input: script.join("\n") + "\n" }).toString().trimEnd().split("\n"),
    show: (from: number, ms: number, which = path) => execFileSync(WATCH, ["show", which, String(from), String(ms)], { env, input: "" }).toString().trimEnd().split("\n") };
}

test("the stick: OK pauses, left and right jump, held they search fast, up and down set the volume", () => {
  const { watch } = cinema(), held = (key: string, n: number) => Array(n).fill([`held ${key}`, "wait 33"]).flat();
  assert.deepEqual(watch(100_000, "found", "key OK", "see", "key RIGHT", "found", "see", "key RIGHT", "key RIGHT", "found", "see", "key LEFT", "key LEFT", "key LEFT", "found", "see"),
    [`100 s stands, ${SEEN}`, `110 s stands, ${SEEN}, reads: Over the ridge|before dark.`, `130 s stands, ${SEEN}`, `100 s stands, ${SEEN}`]);
  const [on, back] = watch(100_000, "found", "key OK", "key RIGHT", ...held("RIGHT", 24), "wait 200", "found", "see", "key LEFT", ...held("LEFT", 24), "wait 200", "found", "see").map((l) => parseInt(l));
  assert.ok(on! >= 130 && on! % 10 === 0 && back! <= on! - 30 && back! % 10 === 0, `${on} ${back}`);
  assert.match(watch(100_000, "found", "key UP", "key UP", "key DOWN", "key UP", "wait 400", "see")[0]!, / plays, Ann's AirPods Pro at 60, /);
});

test("the choices over a paused film: subtitles, picture, sound timing; they are kept for the next film", () => {
  const c = cinema();
  assert.deepEqual(c.watch(110_000, "found", "key OK", "key UP", "see", "key RIGHT", "see", "key RIGHT", "see", "key LEFT", "key UP", "key RIGHT", "see",
    "key UP", "key LEFT", "key LEFT", "see", "key BACK", "see"), [
    `110 s stands, ${SEEN}, row 1: English; Fills the screen; As it is, reads: Over the ridge|before dark.`,
    `110 s stands, ${SEEN}, row 1: Indonesian; Fills the screen; As it is, reads: Lewat punggung bukit`,
    `110 s stands, ${SEEN}, row 1: Off; Fills the screen; As it is`,
    `110 s stands, ${SEEN}, row 2: Indonesian; Fills the screen; As it is, reads: Lewat punggung bukit`,
    `110 s stands, ${SEEN}, row 3: Indonesian; Fills the screen; 0.10 s earlier, reads: Lewat punggung bukit`,
    `110 s stands, ${SEEN}, reads: Lewat punggung bukit`]);
  assert.equal(c.notes(), "0 100 Indonesian\n110000 Night.Drive.mp4\n");
  assert.match(c.watch(110_000, "found", "key OK", "key UP", "see")[0]!, /row 1: Indonesian; Fills the screen; 0\.10 s earlier/);
});

test("where a film was left is noted, but not so near its start or its end; a jump past its end ends it", () => {
  const c = cinema();
  c.watch(200_000, "found", "key OK", "key BACK");
  assert.equal(c.notes(), "0 0 \n200000 Night.Drive.mp4\n");
  c.watch(30_000, "found", "key OK", "key BACK");
  assert.equal(c.notes(), "0 0 \n");
  assert.deepEqual(c.watch(290_000, "found", "key RIGHT", "wait 3000", "see"), [""]);
  assert.equal(c.notes(), "0 0 \n");
  assert.match(c.watch(301_000, "found", "see")[0]!, /^0 s /, "noted for a longer film of the same name");
});

test("the bar goes by itself or with BACK, which then leaves; without its headphones the film stands", () => {
  const { watch } = cinema();
  assert.deepEqual(watch(200_000, "found", "key BACK", "see", "key OK", "see", "key BACK", "see").map((l) => l.replace(/^20\d s /, "")), ["plays, bare", `stands, ${SEEN}`]);
  assert.match(watch(200_000, "found", "wait 4200", "see")[0]!, / plays, bare$/);
  assert.match(watch(200_000, "found", "wait 300", "bt 0", "wait 900", "see")[0]!, / stands, No headphones at 50, 5:00$/);
  const usb = watch(200_000, "found", "bt 0", "usb 1", "wait 900", "key OK", "wait 900", "see", "key OK", "wait 300", "see", "usb 0", "key OK", "wait 600", "see");
  assert.deepEqual(usb.map((l) => l.replace(/^20\d s /, "")), ["plays, USB-C at 50, 5:00", "stands, USB-C at 50, 5:00", "plays, No headphones at 50, 5:00"], "taken off while it stood: it goes on without");
});

test("a film that waits for the phone says so, and BACK leaves it: the message would only come again", () => {
  const says = "says: Waiting for your phone. Keep its page open and its screen on.";
  const seen = cinema().watch(200_000, "found", "wait 300", "late 2000", "wait 100", "see", "late 0", "key BACK", "wait 100", "see", "late 2000", "wait 100", "key BACK", "see");
  assert.deepEqual(seen.map((l) => l.replace(/^20\d s /, "")), [`plays, ${SEEN}, ${says}`, "plays, bare"]);
});

test("the bar's glass, worked out once, is the same when it is copied", () => {
  assert.deepEqual(cinema().watch(0, "found", "twice"), ["the same"]);
});

test("every picture is begun early enough to be drawn before its time", () => {
  const [n, hurried] = cinema("film.mkv").watch(0, "found", "wait 1700", "drawn")[0]!.split(" ").map(Number);      // 25 a second
  assert.ok(n! > 25 && hurried! < n! / 4, `${hurried} of ${n} with less than 15 ms left`);
});

linuxC.test("the player starts it in a process of its own, and another screen ends it; so does the player when it hangs", () => {
  const c = cinema();
  assert.deepEqual(c.show(200_000, 20_000), ["Night Drive", "-1"]);         // no key ever comes there: the script's end
  assert.equal(c.notes(), "0 0 \n200000 Night.Drive.mp4\n");
  process.env.TG_FILM_HANGS = "1";
  const hung = cinema().show(200_000, 20_000);
  delete process.env.TG_FILM_HANGS;
  assert.deepEqual(hung, ["Night Drive", "-1 The film broke off. Open it again to go on."]);
});

linuxC.test("a film whose phone takes its time does not hang", () => {
  process.env.TG_PHONE = film("long.mp4");
  const shown = cinema().show(200_000, 20_000, `${contract.music.phone}/Night.Drive.mp4`);
  delete process.env.TG_PHONE;
  assert.deepEqual(shown, ["Night Drive", "-1"]);
});
