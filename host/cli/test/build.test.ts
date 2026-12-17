// Which mods a bundle carries (--experimental opts alpha in for both tg web and tg dev build),
// and the version a build gets.
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import type { Manifest } from "#core/mod/manifest.ts";
import { buildVersion, modsForBuild, N3_ANALOG_PATH_MAP, patchN3AnalogBinary } from "../src/build.ts";

const mod = (id: string, experimental = false) =>
  ({ dir: id, manifest: { id, experimental } as Manifest });
const ids = (mods: { manifest: Manifest }[]) => mods.map((m) => m.manifest.id);

const mods = [mod("core.menu"), mod("background"), mod("osdfont", true)];

test("a release build leaves alpha mods out", () => {
  assert.deepEqual(ids(modsForBuild(mods)), ["core.menu", "background"]);
});

test("--experimental adds alpha mods", () => {
  assert.deepEqual(ids(modsForBuild(mods, { experimental: true })), ["core.menu", "background", "osdfont"]);
});

test("--only=<experimental id> implies it and drops the other optional mods", () => {
  assert.deepEqual(ids(modsForBuild(mods, { only: ["osdfont"] })), ["core.menu", "osdfont"]);
});

test("--only=<other mod> still leaves the experimental one out", () => {
  assert.deepEqual(ids(modsForBuild(mods, { only: ["background"] })), ["core.menu", "background"]);
});

test("schema-3 beta is included by default; --experimental adds alpha", () => {
  const modern = ["stable", "alpha", "beta", "eol"].map((maturity) =>
    ({ dir: maturity, manifest: { schema: 3, id: maturity, maturity } as Manifest }));
  assert.deepEqual(ids(modsForBuild(modern)), ["stable", "beta", "eol"]);
  assert.deepEqual(ids(modsForBuild(modern, { experimental: true })), ["stable", "alpha", "beta", "eol"]);
});

test("a carried mod brings what it requires, experimental or not named by --only", () => {
  const all = [...mods, { dir: "net", manifest: { id: "net", experimental: true } as Manifest },
    { dir: "cast", manifest: { id: "cast", experimental: true, requires: ["net"] } as Manifest }];
  assert.deepEqual(ids(modsForBuild(all, { only: ["cast"] })), ["core.menu", "net", "cast"]);
  assert.deepEqual(ids(modsForBuild(all)), ["core.menu", "background"]);
});

const hasGit = spawnSync("git", ["--version"]).status === 0;

test("main pushes publish beta, other builds stay dev and explicit suffixes take priority", { skip: !hasGit && "no git" }, (t) => {
  const root = mkdtempSync(join(tmpdir(), "tg-version-"));
  t.after(() => rmSync(root, { recursive: true, force: true }));
  writeFileSync(join(root, "package.json"), JSON.stringify({ version: "0.3.0" }));
  const git = (...args: string[]) =>
    execFileSync("git", ["-C", root, "-c", "user.name=t", "-c", "user.email=t@t", ...args]).toString().trim();
  git("init", "-q");
  git("commit", "-q", "--allow-empty", "-m", "x");
  const rev = git("rev-parse", "--short", "HEAD");
  const main = { GITHUB_EVENT_NAME: "push", GITHUB_REF: "refs/heads/main" };
  assert.equal(buildVersion(root, {}), `0.3.0-dev-${rev}`);
  assert.equal(buildVersion(root, main), `0.3.0-beta-${rev}`);
  assert.equal(buildVersion(root, { ...main, GITHUB_EVENT_NAME: "workflow_dispatch" }), `0.3.0-dev-${rev}`);
  assert.equal(buildVersion(root, { ...main, GITHUB_REF: "refs/heads/test" }), `0.3.0-dev-${rev}`);
  assert.equal(buildVersion(root, { ...main, TG_VERSION_SUFFIX: "none" }), "0.3.0");
  assert.equal(buildVersion(root, { ...main, TG_VERSION_SUFFIX: "pr-7-abcdef1" }), "0.3.0-pr-7-abcdef1");
});

test("N3 analog binary path rewrite keeps byte length and whole NUL strings only", () => {
  for (const [from, to] of N3_ANALOG_PATH_MAP) assert.equal(from.length, to.length);
  const input = Buffer.concat([
    Buffer.from("x\0/tmp/odji-sdr-shm.bin\0", "latin1"),
    Buffer.from("prefix/tmp/odji-sdr-shm.bin\0", "latin1"),
    Buffer.from("y\0/tmp/odji-rf-popup.txt\0", "latin1"),
  ]);
  const out = Buffer.from(patchN3AnalogBinary(input));
  assert.equal(out.length, input.length);
  assert.equal(out.toString("latin1"), "x\0/data/local/tmp/o/shm\0prefix/tmp/odji-sdr-shm.bin\0y\0/data/local/tmp/o/rfpu\0");
});
