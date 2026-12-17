import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { existsSync, mkdirSync, readFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { setTimeout as wait } from "node:timers/promises";
import { g2AnalogFlags } from "#core/g2analog.ts";
import { targets } from "#core/targets.ts";
import { g2ConsoleFlags } from "../../../host/cli/src/build.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const { test, after } = linuxC;
const dir = tmpDir("tw-g2-console-");
const canvasDir = join(dir, "odji");
const canvas = join(canvasDir, targets.zv900.analog.pigeon.canvas);
const text = join(dir, "screens.txt");
after(() => rmSync(dir, { recursive: true, force: true }));

function flags() {
  return [
    "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O3", "-DCVBS_OUT_YUV", "-DTG_HOST",
    ...g2AnalogFlags(), "-UG2_DIR", `-DG2_DIR=${JSON.stringify(canvasDir)}`,
    ...g2ConsoleFlags(process.cwd()), "mods/analog/view/fm_cvbs_demod.c",
  ];
}

test("G2 picture controls, HUD position and scanner preview work without radio input", () => {
  const bin = join(dir, "controls");
  const controls = join(dir, "controls.txt");
  ccSanitized(bin, "mods/analog/test/g2-console.c", flags(), ["-lm"]);
  execFileSync(bin, [], { env: { ...process.env, TG_UI_TEXT: controls }, timeout: 10000 });
  const page = readFileSync(controls, "utf8");
  assert.match(page, /^screen\tAnalog FPV\t/m);
  assert.doesNotMatch(page, /Scanner preview/);
  assert.match(page, /\tReception HUD\tLeft\t/);
  assert.match(page, /\tHUD size\tLarge\t/);
  assert.match(page, /\tSteady black level\t1\t/);
  assert.match(page, /\tSync flywheel\t0\t/);
});

test("G2 console without a signal publishes the TWGlass drawer and clears it on stop", async () => {
  const bin = join(dir, "receiver");
  mkdirSync(canvasDir);
  ccSanitized(bin, "mods/analog/g2/receiver.c", [
    ...flags(), "mods/analog/g2/canvas.c", "mods/analog/g2/pigeon.c",
  ], ["-lm"]);
  const child = spawn(bin, ["console"], { env: { ...process.env, TG_UI_TEXT: text }, timeout: 20000 });
  const closed = once(child, "close");
  let output = "", errors = "";
  child.stdout.on("data", data => { output += data; });
  child.stderr.on("data", data => { errors += data; });

  const black = Buffer.alloc(640 * 360 * 4, Buffer.from([0, 0, 0, 255]));
  let previous: Buffer = black;
  // The menu text is recorded at draw time, before the seqlock publishes its pixels.
  async function screen(key: string, title?: string, focus = 0) {
    if (key) child.stdin.write(key);
    for (let i = 0; i < 250 && child.exitCode === null && child.signalCode === null; i++) {
      await wait(20);
      if (!output.startsWith("NONE") || !existsSync(text) || !existsSync(canvas)) continue;
      const frame = readFileSync(canvas);
      if (frame.length !== 64 + black.length || (frame.readUInt32LE(12) & 1)) continue;
      const pixels = frame.subarray(64);
      if (previous.equals(pixels) || pixels.equals(black)) continue;
      if (!frame.equals(readFileSync(canvas))) continue;
      assert.equal(frame.readUInt32LE(0), 0x5244534f);
      assert.equal(frame.readUInt32LE(4), 640);
      assert.equal(frame.readUInt32LE(8), 360);
      const last = readFileSync(text, "utf8").split("screen\t").at(-1)!;
      if (title) {
        const head = last.split("\n", 1)[0].split("\t");
        assert.equal(head[0], title);
        assert.equal(head[2], String(focus));
      }
      previous = pixels;
      return last;
    }
    assert.fail(`G2 did not show ${title ?? "a new frame"} after ${key || "startup"}: ${errors}`);
  }

  try {
    await screen("", "Home");
    await screen("B");
    const hud = previous;
    for (let y = 0; y < 360; y++) {
      const start = y * 640 * 4;
      assert.ok(hud.subarray(start, start + 320 * 4).equals(black.subarray(0, 320 * 4)), "HUD stays on the right");
    }
    await screen("U");
    assert.ok(previous.subarray(0, 260 * 640 * 4).equals(black.subarray(0, 260 * 640 * 4)), "quick bar at the foot");
    await screen("B");
    assert.ok(previous.equals(hud), "Back from the quick bar restores the HUD");
    await screen("O");
    const grid = previous;
    await screen("R");
    await screen("D");
    await screen("U");
    await screen("L");
    assert.ok(previous.equals(grid), "returning to the original channel restores the grid selection");
    await screen("B");
    assert.ok(previous.equals(hud), "Back from the grid restores the HUD");
    await screen("L", "Home");
    const home = await screen("O", "Home", 1);
    assert.match(home, /\tAnalog FPV\tIdle\t/);
    assert.match(home, /\tSignal\t— dB\t/);
    assert.match(home, /\tCPU\t— °C\t/);
    for (const label of ["Signal", "CPU", "Reception HUD"]) {
      const row = home.split("\n").find(line => line.split("\t")[2] === label)!.split("\t");
      assert.match(row[6], /^ff/, `${label} icon must be visible`);
      assert.ok(Number(row[7]) > 0, `${label} has an icon`);
    }
    await screen("B", "Home");
    await screen("D", "Mods");
    await screen("O", "Mods", 1);
    const page = await screen("O", "Analog FPV", 1);
    assert.match(page, /\tBand and channel\t/);
    assert.match(page, /\tScanner preview\t.*\tDemo\t/);
    assert.match(page, /\tQuick bar\t/);
    assert.match(page, /\tReception HUD\tRight\t/);
    assert.match(page, /\tHUD size\tMedium\t/);
    assert.doesNotMatch(page, /Steady black level|Sync flywheel/);
    await screen("O");
    await screen("B", "Analog FPV", 1);
    await screen("D", "Analog FPV", 1);
    await screen("D", "Analog FPV", 1);
    await screen("O");
    await screen("R");
    await screen("U");
    await screen("B", "Analog FPV", 1);
    await screen("B", "Mods", 1);
    await screen("R", "Mods");
    await screen("D", "Logs");
    assert.match(await screen("O", "Logs", 1), /\tConsole opened\t/);
    await screen("B", "Logs");
    await screen("D", "System");
    assert.match(await screen("O", "System", 1), /\tDim menu\t0\t/);
    assert.match(await screen("O", "System", 1), /\tDim menu\t1\t/);
    await screen("B", "System");
    await screen("U", "Logs");
    assert.match(await screen("O", "Logs", 1), /\tMenu dimmed\t/);
    child.stdin.write(Buffer.from([1]));
    const [code] = await closed;
    assert.equal(code, 0, errors);
    assert.match(output, /^(?:NONE)+DONE$/);
    assert.ok(readFileSync(canvas).subarray(64).equals(black), "stop leaves no menu on screen");
  } finally {
    if (child.exitCode === null && child.signalCode === null) child.kill("SIGKILL");
    await closed;
  }
});
