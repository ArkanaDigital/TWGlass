// A film from a phone, on the laptop: the server (src/phone.c) with the film's reader behind it, and a client that does
// what the page's script does. What is read through it must be what is read from the file.
import assert from "node:assert/strict";
import { type ChildProcess, execFileSync, spawn } from "node:child_process";
import { openAsBlob, readFileSync, rmSync, writeFileSync } from "node:fs";
import { type AddressInfo, connect, createServer, type Socket } from "node:net";
import { dirname, join, resolve } from "node:path";
import { createInterface } from "node:readline";
import { fileURLToPath } from "node:url";
import { hostC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import contract from "../contract.json" with { type: "json" };
import { block, el, num, u32 } from "./matroska.ts";
import { Disk, openPage } from "./page.ts";

const { after, before, test } = hostC;

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "../../..");
const TMP = tmpDir("music-phone-");
const BIN = join(TMP, "phone"), PAGE = join(HERE, "../assets/phone.html");
const FOLDER = contract.music.phone, PIECE = 512 * 1024;
let port = 0, goggles: ChildProcess, lines: AsyncIterator<string>;

async function start() {
  const free = createServer().listen(0, "127.0.0.1");
  await new Promise((done) => free.once("listening", done));
  const port = (free.address() as AddressInfo).port;
  await new Promise((done) => free.close(done));
  const goggles = spawn(BIN, [String(port), PAGE], { stdio: ["ignore", "pipe", "inherit"] });
  const lines = createInterface(goggles.stdout!)[Symbol.asyncIterator]();
  assert.equal((await lines.next()).value, "ready");
  return { port, goggles, lines };
}
before(async () => {
  execFileSync("cc", [...process.env.TG_ASAN === "1" ? ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] : [], "-O1", "-Wall", "-Wextra", "-std=gnu11", "-DTG_HOST",
    "-I", join(HERE, "../gen"), "-I", join(ROOT, "device/sdk"), "-I", join(ROOT, "device/runtime/common"), "-I", join(ROOT, "device/lib/ui"), "-o", BIN, join(HERE, "phone_driver.c"),
    ...["phone", "film_file", "subtitles"].map((f) => join(HERE, `../src/${f}.c`)), join(ROOT, "device/runtime/common/tgc.c"), "-lm", "-lpthread"]);
  ({ port, goggles, lines } = await start());
});
after(() => { goggles?.kill(); rmSync(TMP, { recursive: true, force: true }); });

const line = async () => (await lines.next()).value as string;
const post = async (to: string, body?: Buffer | string) => (await fetch(`http://127.0.0.1:${port}/${to}`, { method: "POST", body: body as BodyInit })).text();
const now = async () => await (await fetch(`http://127.0.0.1:${port}/now`)).json() as { film: number; over: boolean; through: boolean; playing: boolean; at: number; length: number; waits: boolean; why: string };
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
const until = async (what: () => Promise<boolean> | boolean) => { for (let i = 0; !await what(); i++) { assert.ok(i < 400); await sleep(20); } };

/** what the page does with a film: three rounds at once, each asks for a piece's number and sends it, until the film is over.
 *  The piece `late` comes only when goOn() is called. */
async function send(film: Buffer, name: string, subtitles?: [string, string], late = -1) {
  const id = await post(`film?size=${film.length}&name=${encodeURIComponent(name)}${subtitles ? `&text=${encodeURIComponent(subtitles[0])}` : ""}`, subtitles?.[1]);
  let goOn = () => {};
  const comes = new Promise<void>((done) => { goOn = done; });
  const phone = { id, gone: false, asked: [] as number[], goOn, done: Promise.resolve() as Promise<unknown> };
  const round = async () => {
    for (let n = Number(await post(`take?film=${id}`)); n !== -2 && !phone.gone;) {
      if (n >= 0) phone.asked.push(n);
      if (n >= 0 && n === late) await comes;
      n = Number(n < 0 ? await post(`take?film=${id}`) : await post(`piece?film=${id}&n=${n}`, film.subarray(n * PIECE, (n + 1) * PIECE)));
    }
  };
  phone.done = Promise.all([round(), round(), round()]);
  return phone;
}
const fixture = (name: string) => readFileSync(join(HERE, "fixtures", name));
const chosen = (film: Buffer, name: string) => new File([new Uint8Array(film)], name);

/** six MB: each second a key picture and some sound; its index lies behind them, as most programs have it. `gap`: so much
 *  of nothing after the 21st */
function large(gap = 0): Buffer {
  const clusters = Array.from({ length: 60 }, (_, i) => Buffer.concat([el(0x1f43b675, el(0xe7, num(i * 1000)),
    block(1, 0, 0x80, u32(100_000), Buffer.alloc(100_000, `picture ${i} `)), block(2, 0, 0x80, `sound ${i}`)), i === 20 && gap ? el(0xec, Buffer.alloc(gap)) : Buffer.alloc(0)]));
  const length = Buffer.alloc(8);
  length.writeDoubleBE(60_000);
  const info = el(0x1549a966, el(0x2ad7b1, num(1_000_000)), el(0x4489, length));
  const tracks = el(0x1654ae6b, el(0xae, el(0xd7, num(1)), el(0x83, num(1)), el(0x86, "V_MPEG4/ISO/AVC"), el(0x63a2, Buffer.from([1, 66, 0, 40, 0xff, 0xe0, 0]))),
    el(0xae, el(0xd7, num(2)), el(0x83, num(2)), el(0x86, "A_MPEG/L3")));
  const list = (at: number) => el(0x114d9b74, el(0x4dbb, el(0x53ab, num(0x1c53bb6b)), el(0x53ac, num(at))));
  let at = Buffer.concat([list(0), info, tracks]).length;
  const cues = clusters.map((c, i) => { at += c.length; return el(0xbb, el(0xb3, num(i * 1000)), el(0xb7, el(0xf7, num(1)), el(0xf1, num(at - c.length)))); });
  return Buffer.concat([el(0x1a45dfa3, el(0x4282, "matroska")), el(0x18538067, list(at), info, tracks, ...clusters, el(0x1c53bb6b, ...cues))]);
}

test("what the goggles read through the phone is what is in its file, and no piece is sent twice for nothing", async () => {
  const big = large();
  for (const [name, film] of [...["film.mp4", "film.mkv", "long.mp4"].map((f): [string, Buffer] => [f, fixture(f)]), ["Six MB.mkv", big]] as [string, Buffer][]) {
    const path = join(TMP, name);
    writeFileSync(path, film);
    const direct = execFileSync(BIN, ["direct", path]).toString().split("\n")[0];
    assert.match(direct!, /, 1$/);
    const phone = await send(film, name);
    assert.deepEqual([await line(), await line()], [`film ${FOLDER}/${name}`, direct]);
    assert.ok(phone.asked.length <= Math.ceil(film.length / PIECE) * 2, phone.asked.join(" "));     // two jumps back
    assert.ok(phone.asked.slice(0, 3).includes(Math.ceil(film.length / PIECE) - 1), "the film's end comes early: most have their index there");
    await post(`do?film=${phone.id}&what=stop`);
    await phone.done;
    assert.equal(await line(), "left: playing, skips 0, louder 0 ");
  }
});

test("its subtitles come with it, and the page is its remote control", async () => {
  const phone = await send(fixture("film.mp4"), "Old Film.mp4", ["Old Film.en.srt", "1\n00:00:01,000 --> 00:00:02,000\nHello\n"]);
  assert.deepEqual([await line(), await line()], [`film ${FOLDER}/Old Film.mp4`, `beside ${FOLDER}/Old Film.en.srt: English`]);
  assert.match(await line(), /, 1$/);
  await until(async () => (await now()).at > 0.05);
  assert.deepEqual({ ...await now(), at: 0, page: "" }, { page: "", film: Number(phone.id), over: false, through: false, playing: true, at: 0, length: 2, waits: false, volume: 40, why: "" });
  for (const what of ["what=on", "what=on", "what=back", "what=louder", "what=pause", "to=1500"]) await post(`do?film=${phone.id}&${what}`);
  assert.equal(await line(), "to 1500000");
  await until(async () => { const s = await now(); return !s.playing && s.at === 1.5; });
  await post(`do?film=${Number(phone.id) - 1}&what=stop`);
  assert.equal((await now()).over, false, "a page that still shows the film before has no say");
  await post(`do?film=${phone.id}&what=stop`);
  await phone.done;
  assert.equal(await line(), "left: paused, skips 1, louder 5 ");
});

test("subtitles are found however long the names are: the page shortens what the goggles have no room for", async () => {
  const fit = new Function(`${/^function fit[^]*?^}/m.exec(readFileSync(PAGE, "utf8"))![0]} return fit;`)() as (name: string) => string;
  for (const [stem, whole] of [["The Long Way Home ".repeat(13), true], ["Долгая дорога домой ".repeat(9), false], ["🎬".repeat(99), false]] as const) {
    const film = fit(`${stem}.mp4`), phone = await send(fixture("film.mp4"), film, [fit(`${stem}.id.srt`), "1\n00:00:01,000 --> 00:00:02,000\nHalo\n"]);
    assert.equal(film === `${stem}.mp4`, whole);
    assert.equal(await line(), `film ${FOLDER}/${film}`);
    assert.match(await line(), whole ? /\.id\.srt: Indonesian$/ : /\.id\.srt: /);
    assert.match(await line(), /, 1$/);
    await post(`do?film=${phone.id}&what=stop`);
    await phone.done;
    assert.match(await line(), /^left: /);
  }
});

test("another film that is chosen meanwhile takes its place, and the page is told when a film cannot go on", async () => {
  const first = await send(large(), "First.mkv", undefined, 5);
  assert.equal(await line(), `film ${FOLDER}/First.mkv`);
  await until(async () => (await now()).waits);
  const second = await send(large(), "Second.mkv");
  for (let l = await line(); l !== `film ${FOLDER}/Second.mkv`; l = await line()) assert.match(l, /, -1$|^left: /);
  first.goOn();
  await first.done;
  assert.match(await line(), /, 1$/);
  assert.equal(second.asked[0], 0, "not what the film before would have needed next");
  await post(`do?film=${second.id}&what=stop`);
  await second.done;
  assert.match(await line(), /^left: /);

  const lost = await send(large(), "Lost.mkv");
  lost.gone = true;                                 // out of the Wi-Fi's reach
  assert.equal(await line(), `film ${FOLDER}/Lost.mkv`);
  await until(async () => (await now()).over);
  await lost.done;
  const why = "Your phone did not send the film. Choose it there once more.";
  assert.deepEqual([(await now()).why, await line()], [why, `left: playing, skips 0, louder 0 ${why}`]);

  await (await send(fixture("film.mp4"), "Too Large.mp4")).done;
  assert.deepEqual([(await now()).over, (await now()).why], [true, "The goggles have too little memory left for this film."]);
});

test("a film whose phone falls silent is broken off, not over: neither where it begins nor in its midst is it taken for a damaged one", async () => {
  const why = "Your phone did not send the film. Choose it there once more.", big = large();
  for (const [name, film, late] of [["Head.mkv", big, Math.floor(big.length / PIECE)],
    ["Head.mp4", Buffer.concat([u32(big.length + 8), Buffer.from("mdat"), big, fixture("film.mp4")]), Math.floor((big.length + 8) / PIECE)]] as [string, Buffer, number][]) {
    const phone = await send(film, name, undefined, late);
    assert.deepEqual([await line(), await line()], [`film ${FOLDER}/${name}`, `left: playing, skips 0, louder 0 ${why}`]);
    phone.goOn();
    await phone.done;
  }
  // the 22nd second begins with the first byte of a piece
  const next = (film: Buffer) => { let at = 0; for (let i = 0; i < 22; i++) at = film.indexOf(Buffer.from("1f43b675", "hex"), at + 1); return at; };
  const midst = large(6 * PIECE - next(large(PIECE)));
  assert.equal(next(midst), 5 * PIECE);
  const phone = await send(midst, "Midst.mkv", undefined, 5);
  assert.equal(await line(), `film ${FOLDER}/Midst.mkv`);
  await until(async () => (await now()).waits);
  await sleep(2200);                                // longer than it has patience for
  phone.goOn();
  assert.match(await line(), /, -1$/);
  assert.match(await line(), /^left: .* broken off$/);
  await phone.done;
});

test("on the page a film stays chosen while an answer about the one before is still on its way", async () => {
  let asked = () => {};
  const page = openPage(PAGE, `http://127.0.0.1:${port}/`, async (to, back) => { if (to === "now" && back) { asked(); await sleep(150); } });
  try {
    page.choose(chosen(fixture("film.mp4"), "First.mp4"));
    assert.equal(await line(), `film ${FOLDER}/First.mp4`);
    assert.match(await line(), /, 1$/);
    await new Promise<void>((done) => { asked = done; });
    page.choose(chosen(large(), "Second.mkv"));
    page.tap(1);
    assert.match(await line(), /^left: /);
    assert.equal(await line(), `film ${FOLDER}/Second.mkv`);
    assert.match(await line(), /, 1$/);
    await sleep(300);
    assert.deepEqual([page.sees[0], page.$("title").textContent], ["remote", "Second"]);
  } finally {
    page.close();
    await post(`do?film=${(await now()).film}&what=stop`);
    assert.match(await line(), /^left: /);
  }
});

test("on the page the time goes on after the slider was put back where it was, which browsers do not call a change", async () => {
  const page = openPage(PAGE, `http://127.0.0.1:${port}/`), place = page.$("place"), at = () => page.$("at").textContent;
  try {
    page.choose(chosen(large(), "Slide.mkv"));
    await until(() => at() === "0:01");
    place.fire("input");
    place.fire("pointerup");
    await until(() => at() === "0:03");
    page.$("stop").fire("click");
    await until(() => page.sees[0] === "shelf");
  } finally {
    page.close();
    await post(`do?film=${(await now()).film}&what=stop`);
    for (const l of [/^film /, /, 1$/, /^left: /]) assert.match(await line(), l);
  }
});

test("the page says when the phone cannot read the film any more, and when the goggles do not take it", async () => {
  const path = join(TMP, "Gone.mp4");
  writeFileSync(path, fixture("film.mp4"));
  const gone = new File([await openAsBlob(path)], "Gone.mp4"), page = openPage(PAGE, `http://127.0.0.1:${port}/`);
  writeFileSync(path, "another");
  try {
    page.choose(gone);
    await until(() => page.sees[0] === "shelf" && page.sees[1] !== "");
    assert.deepEqual([page.sees[1], page.films], ["This phone does not let the page read that film any more. Choose it again.", ["Gone: Choose it again to watch it"]]);
  } finally {
    page.close();
    for (const l of [/^film /, /^left: /]) assert.match(await line(), l);
  }
  let tries = 0;
  const refused = openPage(PAGE, `http://127.0.0.1:${port}/`, async (to) => {
    if (!to.includes("Never")) return;
    if (++tries === 20) { refused.choose(chosen(fixture("film.mp4"), "Good.mp4")); refused.tap(1); }        // before the page gives the other one up
    throw new Error("not now");
  }, 20);
  try {
    refused.choose(chosen(fixture("film.mp4"), "Never.mp4"));
    await until(() => refused.sees[0] === "shelf" && refused.sees[1] !== "");
    assert.deepEqual([tries, refused.sees[1]], [10, "The goggles did not take this film. Try it once more."]);
    refused.tap(0);
    assert.equal(await line(), `film ${FOLDER}/Good.mp4`);
    assert.match(await line(), /, 1$/);
    assert.deepEqual(refused.sees, ["remote", ""]);
    refused.$("stop").fire("click");
    assert.match(await line(), /^left: /);
  } finally { refused.close(); }
});

test("a film the phone gives up at last does not stop the one chosen after it", async () => {
  const alone = new Disk(), failed: (() => void)[] = [];
  alone.local.keep = "no";                          // or making the copy would read the film too
  const page = openPage(PAGE, `http://127.0.0.1:${port}/`, undefined, 100, alone);
  const far = { name: "Far.mp4", size: 5 * PIECE, slice: () => ({ arrayBuffer: () => new Promise((_, no) => { failed.push(() => no(new Error("gone"))); }) }) };
  try {
    page.choose(far as unknown as File);
    assert.equal(await line(), `film ${FOLDER}/Far.mp4`);
    for (let i = 0; i < 4; i++) { await until(() => failed.length === 3); for (const f of failed.splice(0)) f(); }
    await until(() => failed.length === 3);
    page.choose(chosen(fixture("film.mp4"), "Near.mp4"));
    page.tap(1);
    for (const l of [/^left: /, /^film .*Near/, /, 1$/]) assert.match(await line(), l);
    for (const f of failed) f();
    await sleep(200);
    assert.equal((await now()).over, false);
    page.$("stop").fire("click");
    assert.match(await line(), /^left: /);
  } finally { page.close(); }
});

test("one film follows the other on the shelf when it was seen to its end, not when it was left", async () => {
  const page = openPage(PAGE, `http://127.0.0.1:${port}/`, undefined, 20);
  try {
    page.choose(chosen(fixture("film.mp4"), "Whole One.mp4"), chosen(fixture("film.mkv"), "Two_of_them.mkv"), chosen(fixture("film.mp4"), "Three.mp4"),
      new File(["1\n00:00:01,000 --> 00:00:02,000\nHalo\n"], "Two_of_them.id.srt"), new File([""], "Nobody's.srt"));
    for (const l of [/^film .*\/Whole One\.mp4$/, /, 1$/]) assert.match(await line(), l);
    assert.deepEqual([page.sees[0], page.films.map((f) => f.split(":")[0])], ["remote", ["Whole One", "Two of them", "Three"]]);
    for (const l of [/^over: /, /^film .*\/Two_of_them\.mkv$/, /^beside .*: Indonesian$/, /, 1$/]) assert.match(await line(), l);
    await until(() => page.sees[0] === "remote");
    assert.equal((await now()).through, false, "that was the film before");
    page.$("stop").fire("click");
    assert.match(await line(), /^left: /);
    await until(() => page.sees[0] === "shelf");
    await sleep(600);
    assert.equal((await now()).over, true, "nothing follows a film that was left");
    page.tap(0);
    for (const l of [/^film .*One/, /, 1$/, /^over: /]) assert.match(await line(), l);
    await until(() => !page.$("bar").hidden && page.$("bar-name").textContent === "Two of them");
    page.$("bar-do").fire("click");
    await sleep(600);
    assert.deepEqual([(await now()).over, page.$("bar").hidden], [true, true], "nor one the user does not want now");
  } finally { page.close(); }
});

test("the shelf is still there when the page is opened again, and its films are played from their copies", async () => {
  const disk = new Disk(), film = large(20 * 1024 * 1024), path = join(TMP, "Two Parts.mkv"), at = `http://127.0.0.1:${port}/`;
  writeFileSync(path, film);
  const direct = execFileSync(BIN, ["direct", path]).toString().split("\n")[0];
  let page = openPage(PAGE, at, undefined, 20, disk);
  try {
    page.choose(chosen(fixture("film.mp4"), "Small.mp4"), chosen(film, "Two Parts.mkv"));
    for (const l of [/^film .*Small/, /, 1$/]) assert.match(await line(), l);
    await until(() => disk.all.parts.size === 3 && !page.films.some((f) => f.includes("Kept")));
    page.up(1);
    page.close();
    // the goggles have not lost the film yet, and the page goes on with it
    page = openPage(PAGE, at, undefined, 20, disk);
    await until(() => page.sees[0] === "remote" && page.$("title").textContent === "Small");
    page.$("back").fire("click");
    assert.deepEqual([page.sees[0], page.films.map((f) => f.split(":")[0])], ["shelf", ["Two Parts", "Small"]]);
    await until(() => page.posters.every((p) => p === "a picture"));
    page.tap(0);
    assert.match(await line(), /^left: /);
    assert.deepEqual([await line(), await line()], [`film ${FOLDER}/Two Parts.mkv`, direct]);
    page.remove(0);
    assert.match(await line(), /^left: /);
    await until(() => disk.all.parts.size === 1);
    page.close();
    page = openPage(PAGE, at, undefined, 20, disk);
    await until(() => page.films.length > 0);
    assert.deepEqual(page.films.map((f) => f.split(":")[0]), ["Small"]);
    // the browser needed the room for something else
    disk.all.parts.clear();
    page.tap(0);
    await until(() => page.sees[1] === "Small is not on this phone any more. Choose it again.");
  } finally { page.close(); }
});

test("a film there is no room for, and a browser that keeps nothing: it plays all the same, and has to be chosen again next time", async () => {
  const at = `http://127.0.0.1:${port}/`, disk = new Disk();
  disk.full = true;
  for (const keeps of [disk, null]) {
    let page = openPage(PAGE, at, undefined, 20, keeps);
    try {
      page.choose(chosen(fixture("film.mp4"), "Full.mp4"));
      for (const l of [/^film /, /, 1$/]) assert.match(await line(), l);
      await until(() => page.sees[0] === "remote");
      page.$("stop").fire("click");
      assert.match(await line(), /^left: /);
      page.close();
      page = openPage(PAGE, at, undefined, 20, keeps);
      await sleep(200);
      assert.deepEqual(page.films, keeps ? ["Full: Choose it again to watch it"] : []);
      if (!keeps) continue;
      page.tap(0);
      page.choose(chosen(fixture("film.mkv"), "Full.mp4"));        // the phone may have converted it another way this time
      for (const l of [/^film /, /, 1$/]) assert.match(await line(), l);
      assert.equal(page.films.length, 1);
      await until(() => page.sees[0] === "remote");
      page.$("stop").fire("click");
      assert.match(await line(), /^left: /);
    } finally { page.close(); }
  }
});

test("a phone keeps the page to open it without the goggles, and changes it for theirs when that is another one and nothing is lost by it", async () => {
  const at = `http://127.0.0.1:${port}/`, served = join(TMP, "served.html"), answer = await fetch(at), state = await fetch(`${at}now`);
  writeFileSync(served, await answer.text());
  assert.match(answer.headers.get("cache-control")!, /^max-age=\d{7,}$/);
  assert.equal(state.headers.get("cache-control"), "no-store");
  assert.equal(readFileSync(served, "utf8"), readFileSync(PAGE, "utf8").replace('data-page="00000000"', `data-page="${((await state.json()) as { page: string }).page}"`));
  for (const [kept, chooses, reloads] of [[served, false, 0], [PAGE, false, 1], [PAGE, true, 0]] as const) {
    const page = openPage(kept, at, undefined, 20);
    try {
      if (chooses) {
        page.choose(chosen(fixture("film.mp4"), "Chosen.mp4"));
        for (const l of [/^film /, /, 1$/]) assert.match(await line(), l);
      }
      await until(() => page.$("link").className === "on");
      await sleep(200);
      assert.equal(page.reloads, reloads);
      if (!chooses) continue;
      page.$("stop").fire("click");
      assert.match(await line(), /^left: /);
    } finally { page.close(); }
  }
});

test("where something else has the goggles' address, a browser shows that and not the kept page, and the app waits for the goggles", async () => {
  const radio = createServer((s) => s.on("error", () => {}).once("data", () => s.end("HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n<h1>Radio</h1>")));
  await new Promise<void>((r) => radio.listen(0, "127.0.0.1", r));
  try {
    for (const app of [false, true]) {
      const page = openPage(PAGE, `http://127.0.0.1:${(radio.address() as AddressInfo).port}/`, undefined, 20, undefined, app);
      try {
        await until(() => page.$("goggles-are").textContent === "Your goggles do not answer");
        assert.equal(page.reloads, app ? 0 : 1);
      } finally { page.close(); }
    }
  } finally { radio.close(); }
});

test("a page still open from an earlier run of the program has no say in this one's films", async () => {
  const runs = [await start(), await start()];
  try {
    const [before, after] = await Promise.all(runs.map(async (r) => (await fetch(`http://127.0.0.1:${r.port}/film?size=9&name=a.mp4`, { method: "POST" })).text()));
    assert.notEqual(before, after);
  } finally { for (const r of runs) r.goggles.kill(); }
});

test("whoever asks anew before the answer is gone, and whoever takes up all places loses the most silent one: a phone still gets in", async () => {
  const page = openPage(PAGE, `http://127.0.0.1:${port}/`), host = `Host: 127.0.0.1:${port}\r\n\r\n`;
  page.choose(chosen(large(), "Busy.mkv"));
  for (const l of [/^film /, /, 1$/]) assert.match(await line(), l);
  const { film } = await now(), ask = `POST /take?film=${film} HTTP/1.1\r\n${host}`;
  const all: Socket[] = [];
  try {
    await sleep(300);                               // until the film has all it wants
    assert.equal(await raw(ask, `GET /now HTTP/1.1\r\n${host}`), "");
    for (let i = 0; i < 24; i++) {
      const c = connect(port, "127.0.0.1", () => c.write(ask)).on("error", () => {});
      all.push(c);
      if (i % 12 === 11) await sleep(1200);
    }
    assert.equal(await raw(`GET /now HTTP/1.1\r\n${host}`), "HTTP/1.1 200 OK");
    assert.equal(page.sees[0], "remote");
  } finally {
    for (const c of all) c.destroy();
    page.close();
    await post(`do?film=${film}&what=stop`);
    assert.match(await line(), /^left: /);
  }
});

/** the first line of what comes back; "": nothing, the connection was closed */
const raw = (text: string | Buffer, then?: string) => new Promise<string>((done) => {
  const c = connect(port, "127.0.0.1", () => { c.write(text); if (then) setTimeout(() => c.write(then), 100); });
  let got = "";
  c.on("data", (d) => { got += d.toString("latin1"); c.end(); });
  c.on("error", () => {});
  c.on("close", () => done(got.split("\r\n")[0]!));
  setTimeout(() => c.destroy(), 1500).unref();
});

test("only its own page may ask, and nothing a stranger in the same network sends does harm", async () => {
  const { film: before } = await now(), host = `Host: 127.0.0.1:${port}\r\n`, no = async (code: number, text: string) => assert.equal(await raw(text), `HTTP/1.1 ${code} No`, text.slice(0, 60));
  assert.equal(await raw(`GET / HTTP/1.1\r\n${host}\r\n`), "HTTP/1.1 200 OK");
  assert.equal(await (await fetch(`http://127.0.0.1:${port}/`)).text().then((t) => t.replace(/data-page="\w+"/, 'data-page="00000000"')), readFileSync(PAGE, "utf8"));
  await no(403, `GET / HTTP/1.1\r\nHost: films.example:${port}\r\n\r\n`);
  await no(403, "GET / HTTP/1.1\r\n\r\n");
  await no(403, `POST /film?size=9&name=a.mp4 HTTP/1.1\r\n${host}Origin: http://films.example\r\n\r\n`);
  await no(404, `GET /../../etc/passwd HTTP/1.1\r\n${host}\r\n`);
  await no(400, `POST /film?size=0&name=a.mp4 HTTP/1.1\r\n${host}\r\n`);
  await no(400, `POST /film?size=9 HTTP/1.1\r\n${host}\r\n`);
  await no(400, `POST /film?size=9&name=a.mp4&text=a.srt HTTP/1.1\r\n${host}Content-Length: 99999999\r\n\r\n`);
  await no(411, `POST /take?film=1 HTTP/1.1\r\n${host}Content-Length: -5\r\n\r\n`);
  await no(411, `POST /take?film=1 HTTP/1.1\r\n${host}Transfer-Encoding: chunked\r\n\r\n`);
  await no(431, `GET / HTTP/1.1\r\n${host}X: ${"x".repeat(9000)}`);
  assert.equal((await now()).film, before, "no film was begun");

  const phone = await send(large(), "../..//.x\n.mkv", ["../../../tmp/y.srt", "1\n"]);
  assert.equal(await line(), `film ${FOLDER}/________x .mkv`);
  for (const [n, size] of [[0, 9], [-1, PIECE], [4e9, PIECE], [3, PIECE + 1]]) await post(`piece?film=${phone.id}&n=${n}`, Buffer.alloc(size!)).catch(() => {});
  let seed = 5;
  const any = (n: number) => (seed = (seed * 1103515245 + 12345) % 2 ** 31) % n;
  await Promise.all(Array.from({ length: 60 }, () => raw(Buffer.from([`POST /piece?film=${phone.id}&n=${any(20)} HTTP/1.1\r\n${host}Content-Length: ${any(PIECE * 2)}\r\n\r\n`,
    `POST /do?film=${phone.id}&to=${"9".repeat(any(40))} HTTP/1.1\r\n${host}\r\n`, "\r\n".repeat(any(9)), `GET /now HTTP/1.1\r\nHost:${":".repeat(any(200))}`][any(4)]! +
    Array.from({ length: any(300) }, () => String.fromCharCode(any(256))).join(""), "latin1"))));
  assert.equal((await now()).film, Number(phone.id));
  const deaf = connect(port, "127.0.0.1").on("error", () => {}).pause();      // asks, and reads no answer
  let longest = 0;
  for (let i = 0; i < 600; i++) {
    const asked = performance.now();
    deaf.write(`GET / HTTP/1.1\r\n${host}\r\n`);
    await now();
    longest = Math.max(longest, performance.now() - asked);
  }
  deaf.destroy();
  assert.ok(longest < 400, `held up for ${longest} ms`);
  await post(`do?film=${phone.id}&what=stop`);
  await phone.done;
});
