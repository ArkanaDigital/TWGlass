// The built site (`./tg web --build` → host/web/build, or TG_SITE=<dir>): its service worker,
// run in a fake scope, precaches every file of the build (each prerendered page, the hashed
// assets, the bundle, manifest and icons) and accepts only the bundle it was built with; the
// manifest is installable and its icons exist. Skipped without a build, unless TG_SITE_TEST=1
// (CI sets it after building the site).
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { join, relative, resolve, sep } from "node:path";
import { test } from "node:test";
import { fileURLToPath, pathToFileURL } from "node:url";
import { targets } from "#core/targets.ts";
import { validateAnalogManifest } from "#mods/analog/web/n3analog.ts";
import avatarConfig from "#mods/avatar/contract.json" with { type: "json" };
import { validateHDZeroManifest } from "#mods/hdzero/web/n3.ts";
import { checkManifest, readPng } from "./checks.ts";
import { fakeWorker } from "./fakeworker.ts";

const SITE = resolve(process.env.TG_SITE ?? fileURLToPath(new URL("../build", import.meta.url)));
const SW = join(SITE, "service-worker.js");
const skip = !existsSync(SW) && process.env.TG_SITE_TEST !== "1" && `no ${relative(process.cwd(), SW)} (./tg web --build)`;
// the SW finds its base path from its own URL; any base works for the test
const BASE = "https://site.test/some/base/";

const walk = (dir: string): string[] =>
  readdirSync(dir, { withFileTypes: true }).flatMap((e) => (e.isDirectory() ? walk(join(dir, e.name)) : [join(dir, e.name)]));
const files = () => walk(SITE).map((f) => relative(SITE, f).split(sep).join("/"));
const read = (rel: string) => readFileSync(join(SITE, rel));
const { analog: { n3Analog }, hdzeroReplay } = targets.zv300;
const skipNdk = skip || (!existsSync(join(SITE, "bundle/n3-decoder")) && process.env.TG_SITE_TEST !== "1" && "no NDK build");

/** Run the built worker's install against this build's files (with `override` replacing some). */
async function installBuilt(override: Record<string, Uint8Array> = {}) {
  const w = fakeWorker(`${BASE}service-worker.js`, (url) => {
    const rel = decodeURIComponent(new URL(url).pathname.slice(new URL(BASE).pathname.length));
    if (rel in override) return override[rel];
    for (const f of [rel, `${rel}index.html`]) if (f && existsSync(join(SITE, f)) && !f.endsWith("/")) return read(f);
    return rel === "" && existsSync(join(SITE, "index.html")) ? read("index.html") : null;
  });
  const g = globalThis as Record<string, unknown>;
  const saved = { self: g.self, location: g.location };
  g.self = w.scope;
  g.location = w.scope.location;   // SvelteKit's prologue reads the global
  try { await import(`${pathToFileURL(SW).href}?run=${Math.random()}`); } finally { Object.assign(g, saved); }
  return w;
}

test("built site: the service worker precaches the whole build", { skip }, async () => {
  const w = await installBuilt();
  await w.install();
  const cached = [...[...w.caches.stores.values()][0].entries.keys()].map((u) => u.slice(BASE.length)).sort();
  // every file of the build except the worker itself; pages as their folder URL
  const expected = files().filter((f) => f !== "service-worker.js").map((f) => f.replace(/(^|\/)index\.html$/, "$1")).sort();
  assert.deepEqual(cached, expected);
  for (const page of ["", "app/", "mods/", "about/"]) assert.ok(cached.includes(page), `page ${page || "/"}`);
  for (const f of ["bundle/twglass.zip", "manifest.webmanifest", "_app/version.json"]) assert.ok(cached.includes(f), f);
  assert.ok(cached.filter((f) => f.startsWith("_app/immutable/")).length >= 10, "the hashed assets");
});

test("built site: Goggles 2 offers the verified native bundle", { skip: skipNdk }, async () => {
  const { validateG2Bundle } = await import("#mods/analog/web/g2bundle.ts");
  const raw = read(targets.zv900.analog.pigeonNative.manifest);
  const manifest = validateG2Bundle(JSON.parse(raw.toString()));
  const manifestSha = createHash("sha256").update(raw).digest("hex");
  assert.ok(files().some(f => f.endsWith(".js") && read(f).includes(manifestSha)), "the app knows the manifest digest");
  const digest = (path: string) => {
    const data = read(path);
    assert.ok(data.length, path);
    return { sha256: createHash("sha256").update(data).digest("hex"), size: data.length };
  };
  for (const entry of manifest.entries)
    assert.deepEqual(digest(`${targets.zv900.analog.pigeon.bundle}/${entry.path}`), { sha256: entry.sha256, size: entry.size }, entry.path);
  const receiver = manifest.entries.find(e => e.role === "receiver")!;
  assert.ok(files().some(f => f.endsWith(".js") && read(f).includes(receiver.sha256)), "the app knows the receiver digest");
  const data = read(`${targets.zv900.analog.pigeon.bundle}/${receiver.path}`);
  assert.equal(data.readUInt32BE(), 0x7f454c46);
  assert.equal(data.readUInt16LE(18), 183); // EM_AARCH64
  for (const font of ["body", "strong", "small", "title", "mono"])
    assert.ok(data.includes(readFileSync(join(import.meta.dirname, "../../../device/lib/ui/font", font + ".tgf"))),
      `G2 console includes the G3 ${font} atlas`);
  assert.ok(data.includes("SIL OPEN FONT LICENSE"));
  assert.ok(data.includes("Steady black level"));
  const hook = manifest.entries.find(e => e.path === "pigeon_rta7_hook.bin");
  assert.ok(hook && hook.size <= 0x1000, "hook fits RTOS_HOOK_MAX_BYTES");
  const hookElf = read(`${targets.zv900.analog.pigeon.bundle}/pigeon_iq_tx`);
  assert.equal(hookElf.readUInt32BE(), 0x7f454c46);
  assert.equal(hookElf.readUInt16LE(18), 40); // EM_ARM
});

test("built site: N3 Analog and the HDZero bench receiver have separate verified payloads", { skip: skipNdk }, () => {
  const digest = (path: string) => {
    const data = read(path);
    assert.ok(data.length, path);
    return { sha256: createHash("sha256").update(data).digest("hex"), size: data.length };
  };
  const receiver = ({ bundle, manifest }: typeof n3Analog | typeof hdzeroReplay) => {
    const value = validateAnalogManifest(JSON.parse(read(manifest).toString()));
    for (const { path, sha256, size } of value.entries)
      assert.deepEqual(digest(`${bundle}/${path}`), { sha256, size }, path);
    return value;
  };
  const analog = receiver(n3Analog);
  const bench = validateHDZeroManifest(receiver(hdzeroReplay), analog);
  const standalone = read(hdzeroReplay.bundle + "/s2_sdr_daemon");
  assert.ok(standalone.includes("--hdzero-input"));
  assert.ok(standalone.includes("hdzero-start"));
  assert.ok(!read(n3Analog.bundle + "/s2_sdr_daemon").includes("--hdzero-input"));
  assert.ok(!("decoder" in analog));
  assert.ok(!existsSync(join(SITE, n3Analog.bundle, "hdzero-decode")));
  assert.ok("decoder" in bench);
  assert.deepEqual(bench.decoder, digest(`${hdzeroReplay.bundle}/hdzero-decode`));
  assert.ok(!bench.entries.some(e => e.path === "hdzero-decode"));
  assert.deepEqual(bench.entries.map(e => e.id), analog.entries.map(e => e.id));
  const { binary } = avatarConfig.avatar_n3;
  const avatar = analog.entries.find(e => e.path === binary);
  assert.equal(avatar?.role, "vendor");
  assert.equal(avatar?.mode, 0o755);
  assert.deepEqual(bench.entries.find(e => e.path === binary), avatar);
  assert.equal(read(`${n3Analog.bundle}/${binary}`).readUInt16LE(18), 183); // EM_AARCH64
  for (const path of [n3Analog.four.radio, n3Analog.four.cp]) {
    const image = analog.entries.find(e => e.path === path);
    assert.equal(image?.role, "state");
    assert.equal(image?.remote, n3Analog.stateDir + "/" + path);
    assert.deepEqual(bench.entries.find(e => e.path === path), image);
  }
  for (const build of [n3Analog, hdzeroReplay]) {
    const binary = read(build.bundle + "/s2_sdr_daemon");
    assert.ok(binary.includes("four_capable=1"));
    assert.ok(binary.includes(n3Analog.stateDir + "/" + n3Analog.four.radio));
  }
  for (const path of ["s2_ap_hook_cp.bin", "s2_sdr_daemon"]) {
    const ordinary = analog.entries.find(e => e.path === path);
    const iqp = bench.entries.find(e => e.path === path);
    assert.ok(ordinary && iqp, path);
    assert.notEqual(iqp.sha256, ordinary.sha256, path);
  }
});

test("built site: app, worker and bundle are one pair", { skip }, async () => {
  const sha = createHash("sha256").update(read("bundle/twglass.zip")).digest("hex");
  assert.ok(readFileSync(SW, "utf8").includes(sha), "the worker knows this bundle's hash");
  assert.ok(files().some((f) => f.startsWith("_app/immutable/") && f.endsWith(".js") && read(f).includes(sha)), "the app knows it too");
  const w = await installBuilt({ "bundle/twglass.zip": new TextEncoder().encode("another deploy's bundle") });
  await assert.rejects(w.install(), /not the bundle this version was built with/);
});

test("built site: installable manifest with existing icons, linked from every page", { skip }, () => {
  const url = `${BASE}manifest.webmanifest`;
  const manifest = JSON.parse(read("manifest.webmanifest").toString()) as { name: string };
  const { start, icons } = checkManifest(manifest, url);
  assert.ok(existsSync(join(SITE, start.pathname.slice(new URL(BASE).pathname.length), "index.html")), "start_url is a page");
  for (const i of icons) {
    const png = readPng(read(i.url.pathname.slice(new URL(BASE).pathname.length)));
    assert.deepEqual([png.w, png.h], [i.size, i.size], i.src);
  }
  for (const page of files().filter((f) => f.endsWith(".html")))
    assert.match(read(page).toString(), /<link rel="manifest" href="[./]*\/?manifest\.webmanifest"/, page);
  const kind = process.env.TG_SITE_KIND;
  if (kind) {
    assert.ok(["official", "preview", "dev"].includes(kind), `unknown site kind: ${kind}`);
    if (kind === "dev") assert.match(manifest.name, /development/);
    else if (kind === "preview") assert.match(manifest.name, /preview/);
    else assert.equal(manifest.name, "TWGlass");
  }
});
