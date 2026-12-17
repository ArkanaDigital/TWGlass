// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { once } from "node:events";
import { existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { g2AnalogFlags } from "#core/g2analog.ts";
import { targets } from "#core/targets.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";
import { setTimeout as wait } from "node:timers/promises";
import { fmPattern } from "./fm-pattern.ts";
import { radioInputs } from "../web/g2install.ts";

const { test, before, after } = linuxC;
const dir = tmpDir("tw-g2-panel-");
const bin = join(dir, "panel");
const { rate, lumaRate, usbRoot, canvas, command, status } = targets.zv900.analog.pigeon;

before(() => ccSanitized(bin, "mods/analog/g2/receiver.c", [
  "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O3", "-DCVBS_OUT_YUV",
  ...g2AnalogFlags(), "-UG2_DIR", `-DG2_DIR=${JSON.stringify(dir)}`, "-UG2_SOURCE", `-DG2_SOURCE=${JSON.stringify(join(dir, "absent"))}`,
  "mods/analog/g2/canvas.c", "mods/analog/view/fm_cvbs_demod.c", "mods/analog/test/g2-panel.c",
], ["-lm"]));
after(() => rmSync(dir, { recursive: true, force: true }));

test("G2 discovery does not need a stream, a display or an OpenDJI directory", () => {
  const r = spawnSync(bin, ["radio"], { encoding: "utf8" });
  assert.equal(r.status, 0);
  assert.deepEqual(radioInputs(r.stdout), { pigeon: true, ambiguous: false, sdr: false, rate: 0, min: 0, max: 0 });
  assert.equal(existsSync(join(dir, canvas)), false);
});

test("G2 reports no lock before data and acknowledges a web Stop without starting the display", async () => {
  const child = spawn(bin, ["preview", "--pigeon", join(usbRoot, "001/003")], { timeout: 5000 });
  const closed = once(child, "close");
  let text = "";
  for await (const data of child.stdout) {
    text += data;
    if (text === "NONE") child.stdin.write(Uint8Array.of(1));
  }
  assert.deepEqual(await closed, [0, null]);
  assert.match(text, /^(NONE)+DONE$/);
  assert.equal(existsSync(join(dir, canvas)), false);
});

test("G2 panel receives Pigeon NTSC, clears on a stall, locks PAL and blanks on SIGTERM", () => {
  for (const hz of [rate, lumaRate]) {
    const input = Buffer.concat([false, true].map(pal => fmPattern(pal, hz, 200 * rate / hz)));
    const args = ["panel", "--pigeon", "auto"];
    if (hz === lumaRate) args.push("--7m68");
    const r = spawnSync(bin, args, { input, encoding: "utf8", timeout: 10000 });
    assert.ifError(r.error);
    assert.equal(r.status, 0, `${hz} Hz: ${r.signal ?? ""} ${r.stderr}`);
    const image = readFileSync(join(dir, canvas));
    assert.equal(image.length, 64 + 640 * 360 * 4);
    assert.equal(image.readUInt32LE(12) & 1, 0);
    assert.ok(image.subarray(64).equals(Buffer.alloc(640 * 360 * 4, Buffer.from([0, 0, 0, 255]))));
  }
});

test("OpenDJI startup waits for the reader, discards an old stop and accepts a new one", async () => {
  const cmd = join(dir, command), file = join(dir, status);
  const launch = (device: string) => spawnSync(bin, [
    "-d", "--ntsc", "--7m68", "--freq", "5804", join(usbRoot, "001", device),
  ], { timeout: 4000 });
  writeFileSync(cmd, "stop\n");
  assert.equal(launch("004").status, 1);
  assert.equal(existsSync(file), false);
  assert.equal(readFileSync(cmd, "utf8"), "stop\n");
  assert.equal(launch("003").status, 0);
  assert.equal(readFileSync(cmd, "utf8"), "");
  assert.match(readFileSync(file, "utf8"), /^mode=ANALOG\ndie=pigeon\nfreq_mhz=5804\nstd=ntsc\n/);
  writeFileSync(cmd, "stop\n");
  for (let i = 0; i < 40 && !readFileSync(file, "utf8").includes("STOPPED"); i++) await wait(20);
  assert.match(readFileSync(file, "utf8"), /^mode=STOPPED\n/);
  assert.equal(readFileSync(cmd, "utf8"), "");
});
