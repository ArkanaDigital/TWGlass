import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { n3MenuFlags } from "../../../host/cli/src/build.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const { test, after } = linuxC;
const dir = tmpDir("tw-n3-menu-");
const flags = ["-std=gnu11", "-O2", "-Imods/analog/n3/analog-n3/mods", ...n3MenuFlags(process.cwd())];
after(() => rmSync(dir, { recursive: true, force: true }));

test("N3 presenter draws setup states and distinguishes taps, holds and releases from another menu", () => {
  const bin = join(dir, "buttons");
  ccSanitized(bin, "mods/analog/test/n3-menu-buttons.c", flags, ["-ldl", "-lpthread", "-lm"]);
  execFileSync(bin, [], { timeout: 10000 });
});

test("N3 console navigation, preview, temperature and confirmation deadlines", () => {
  const bin = join(dir, "input");
  ccSanitized(bin, "mods/analog/test/n3-menu-input.c", flags, ["-lm"]);
  execFileSync(bin, [], { timeout: 10000 });
});

test("N3 console clips both docks and uses the G3 sheet opacity, type and selection", () => {
  const bin = join(dir, "render");
  ccSanitized(bin, "mods/analog/test/n3-menu-render.c", flags, ["-lm"]);
  execFileSync(bin, ["check"], { timeout: 25000 });
  const frame = execFileSync(bin, ["analog"], { maxBuffer: 1920 * 1080 * 4 + 1 });
  assert.equal(frame.length, 1920 * 1080 * 4);
  const pixel = (x: number, y: number) => frame.readUInt32LE((1920*y+x)*4);
  assert.equal(pixel(920, 156), 0xd0091426);
  assert.equal(pixel(894, 542), 0xffffc45e);
  assert.equal(pixel(1572, 400), 0);
  assert.equal(pixel(360, 540), 0);
});
