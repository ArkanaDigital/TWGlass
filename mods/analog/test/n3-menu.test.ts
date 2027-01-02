import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { readFileSync, rmSync, writeFileSync } from "node:fs";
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
  ccSanitized(bin, "mods/analog/test/n3-menu-buttons.c", flags, ["mods/analog/view/picture.c", "-ldl", "-lpthread", "-lm"]);
  execFileSync(bin, [], { timeout: 10000 });
});

test("N3 shows HDZero and analog on the video layer, and paints them itself while that layer is not to be had", () => {
  const bin = join(dir, "layer"), src = join(dir, "layer.c");
  const mods = "mods/analog/n3/analog-n3/mods/mods";
  const view = readFileSync(join(mods, "sdr-view/sdr_view.c"), "utf8"), menu = readFileSync(join(mods, "analog-menu/analog_menu.c"), "utf8");
  const blend = menu.indexOf("ODJI_MOD_API_EXPORT void odji_analog_menu_blend(");
  assert.ok(blend > 0 && view.includes("sleep(3);"));
  writeFileSync(src, view.replace("sleep(3);", ";").replaceAll("/data/local/tmp/odji", dir).replaceAll("/tmp/odji-", `${dir}/`).replaceAll("/dev/input/", `${dir}/`) +
    menu.slice(blend, menu.indexOf("\n}\n", blend) + 3) +
    `#include ${JSON.stringify(join(process.cwd(), "mods/analog/test/n3-video-layer.c"))}\n`);
  ccSanitized(bin, src, [...flags, "-rdynamic", `-DN3_ANALOG_VIDEO=${JSON.stringify(join(dir, "sdr-shm.bin"))}`],
    ["mods/analog/view/picture.c", "-ldl", "-lpthread", "-lm"]);
  execFileSync(bin, [dir], { timeout: 40_000 });
});

test("N3 lays the menu over DJI's screen only when it has changed, and never over live video", () => {
  const bin = join(dir, "paint"), src = join(dir, "paint.c"), menu = "mods/analog/n3/analog-n3/mods/mods/analog-menu";
  writeFileSync(src, readFileSync(join(menu, "analog_menu.c"), "utf8").replaceAll("/data/local/tmp/odji", dir).replaceAll("/tmp/odji-", `${dir}/`) +
    `#include ${JSON.stringify(join(process.cwd(), "mods/analog/test/n3-menu-paint.c"))}\n`);
  ccSanitized(bin, src, [...flags, "-rdynamic", "-I", menu, `-DLIVE=${JSON.stringify(join(dir, "sdr-shm.bin"))}`], ["-ldl", "-lpthread", "-lm"]);
  execFileSync(bin, [], { timeout: 20_000 });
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
