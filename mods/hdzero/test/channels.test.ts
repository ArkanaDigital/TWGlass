// Real popup, a small offline channel table and a stand-in for the viewer.
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { dirname, join } from "node:path";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { settingsText } from "../../../host/core/src/plan.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

const dir = fileURLToPath(new URL(".", import.meta.url));
const repo = join(dir, "../../..");
const ui = join(repo, "device/lib/ui");
const common = join(repo, "device/runtime/common");
const device = JSON.parse(readFileSync(join(repo, "contract/device.json"), "utf8"));
const { hdzero } = JSON.parse(readFileSync(join(dir, "../contract.json"), "utf8"));
const manifest = JSON.parse(readFileSync(join(dir, "../mod.json"), "utf8"));
const schema = settingsText([{ manifest, files: [] }]);
const temp = tmpDir("tg-hdz-channels-");
const bin = join(temp, "picker");
const bar = join(temp, "quickbar");
linuxC.before(() => {
  for (const [src, out] of [["channels_test.c", bin], ["../quickbar.c", bar]]) execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-format-truncation", "-std=gnu11",
    "-DTG_HOST", "-D_GNU_SOURCE", "-I", join(repo, "device/sdk"), "-I", common, "-I", ui,
    "-I", join(dir, "../gen"), "-I", dir, join(dir, src), join(ui, "ui.c"), join(ui, "draw.c"),
    join(common, "tgc.c"), "-o", out, "-lm", "-pthread"], { stdio: "inherit" });
});
linuxC.after(() => rmSync(temp, { recursive: true, force: true }));

function run(keys: string, cfg = "", scan = "", permit = true, settings = schema) {
  const cwd = mkdtempSync(join(temp, "picker-"));
  const viewer = join(cwd, hdzero.viewer);
  const config = join(cwd, device.paths.config, "hdzero.conf");
  mkdirSync(dirname(config), { recursive: true });
  mkdirSync(join(cwd, device.paths.current), { recursive: true });
  writeFileSync(join(cwd, device.paths.current, device.files.settings), settings);
  mkdirSync(dirname(viewer), { recursive: true });
  mkdirSync(join(cwd, device.paths.run, dirname(device.files.popup)), { recursive: true });
  mkdirSync(join(cwd, device.paths.log), { recursive: true });
  writeFileSync(viewer, '#!/bin/sh\necho "$*" > command\n', { mode: 0o755 });
  writeFileSync(join(cwd, hdzero.conf_file), "channel=L4\nfreq_mhz=5473\n");
  writeFileSync(join(cwd, hdzero.scan_file), scan);
  writeFileSync(config, cfg);
  execFileSync(bin, [], { cwd, timeout: 20000, env: {
    ...process.env, TG_ROOT: cwd, TG_DATA_DIR: cwd, TG_CONFIG_FILE: config,
    TG_UI_KEYS: keys, TG_UI_FONTS: join(ui, "font"), TG_UI_TEXT: "text", ...(!permit ? { NO_PERMIT: "1" } : {}),
  } });
  const file = (name: string) => existsSync(join(cwd, name)) ? readFileSync(join(cwd, name), "utf8") : "";
  return { command: file("command"), conf: file(hdzero.conf_file), text: file("text"), config: readFileSync(config, "utf8") };
}

linuxC.test("HDZero opens on Search without touching O4, then shows the saved channel first", () => {
  const page = run("RIGHT,BACK,BACK");
  assert.equal(page.command, "");
  assert.match(page.text, /HDZero channels[\s\S]*Search\t.*\t\*\n[\s\S]*L4  ·  5473 MHz\t.*\tlast\t/);
  assert.match(run("DOWN,OK").command, /^-f 5473 --engine hook --band auto/);
});

linuxC.test("the HDZero grid skips unavailable cells and tunes through the same launcher as the list", () => {
  const r = run("RIGHT,LEFT,UP,OK", "band=Wide\nengine=Sparrow2 DSP\n");
  assert.match(r.command, /^-f 5769 --engine s2 --band wide/);
  assert.equal(r.conf, "channel=R4\nfreq_mhz=5769\n");
});

linuxC.test("HDZero settings save both choices to the shared config and apply to the next tune", () => {
  const r = run("LEFT,RIGHT,DOWN,LEFT,OK,DOWN,OK", "gain=8\nosd=0\n");
  assert.match(r.text, /Receiver\tSparrow2 DSP\t/);
  assert.match(r.text, /RF Band\tNarrow\t/);
  assert.equal(r.config, "gain=8\nosd=0\nengine=Sparrow2 DSP\nband=Narrow\n");
  assert.match(r.command, /^-f 5473 --engine s2 --band narrow --gain 8 --osd 0/);
  assert.match(run("DOWN,OK", r.config).command, /^-f 5473 --engine s2 --band narrow/);
  const wide = run("LEFT,DOWN,RIGHT,OK,RIGHT,OK");
  assert.equal(wide.config, "band=Wide\n");
  assert.match(wide.command, /^-f 5473 --engine hook --band wide/);
});

linuxC.test("HDZero settings keep the original receiver when cancelled or saving fails", () => {
  const cfg = "band=Wide\n";
  const failed = run("DOWN,LEFT,RIGHT,OK,BACK,OK", cfg, "", true, "");
  assert.match(failed.text, /HDZero settings\tSave failed/);
  for (const r of [run("DOWN,LEFT,RIGHT,BACK,OK", cfg), failed]) {
    assert.equal(r.config, cfg);
    assert.match(r.command, /^-f 5473 --engine hook --band wide/);
  }
});

linuxC.test("HDZero sorts detections by strength, keeps stale DSP Auto and missing O4 status off the radio", () => {
  const scan = "R1 5658 -55 0.1 0.7 2\nL4 5473 -52 0.1 0.7 2\nE1 5705 -48 0.7 0.1 1\n";
  assert.match(run("DOWN,OK", "", scan).command, /^-f 5705 /);
  const stale = run("DOWN,OK,BACK", "engine=Sparrow2 DSP\n", scan);
  assert.equal(stale.command, "");
  assert.match(stale.text, /DSP needs search/);
  assert.equal(run("OK,DOWN,OK,BACK", "", scan, false).command, "");
});

function quick(keys: string, rec = "", live = true) {
  const cwd = mkdtempSync(join(temp, "bar-"));
  mkdirSync(join(cwd, device.paths.run, dirname(device.files.popup)), { recursive: true });
  mkdirSync(join(cwd, device.paths.log), { recursive: true });
  writeFileSync(join(cwd, hdzero.status_file), "pid=421\nstart=1234\n" +
    (live ? "tone=green\nshort=Live\nvalue=540p90 21dB\nlevel=4\n" : "tone=amber\nshort=Wait\n"));
  if (rec) writeFileSync(join(cwd, hdzero.rec_state), rec);
  const r = spawnSync(bar, ["5473"], { cwd, timeout: 10000, encoding: "utf8", env: {
    ...process.env, TG_ROOT: cwd, TG_RUN_DIR: cwd, TG_UI_KEYS: keys, TG_UI_FONTS: join(ui, "font"),
  } });
  assert.equal(r.signal, null, r.stderr);
  const request = join(cwd, hdzero.rec_request);
  if (rec) return existsSync(request) ? readFileSync(request, "utf8") : "";
  return r.status;
}

linuxC.test("HDZero REC binds each request to its viewer, only starts live and can stop after signal loss", () => {
  const press = "RIGHT,RIGHT,OK,BACK";
  assert.match(String(quick(press, "Idle")), /^start 421 1234 \d+$/);
  assert.match(String(quick(press, "REC", false)), /^stop 421 1234 \d+$/);
  assert.equal(quick(press, "Idle", false), "");
  for (const busy of ["Busy", "Starting", "Stopping", "Unavailable"])
    assert.equal(quick(press, busy), "");
  assert.equal(quick("RIGHT,RIGHT,UP,BACK", "Idle"), "");
});

linuxC.test("HDZero quick bar cancels edits, skips L1–L3 and asks twice before search or exit", () => {
  assert.equal(quick("RIGHT,UP,BACK"), 0);
  assert.equal(quick("RIGHT,DOWN,OK"), 42 + 4); // L4 wraps to L5 in this fixture
  assert.equal(quick("UP,OK"), 42 + 1); // L4 to R4
  assert.equal(quick("LEFT,OK,BACK"), 0);
  assert.equal(quick("LEFT,OK,OK"), 41);
  assert.equal(quick("LEFT,LEFT,OK,RIGHT,OK,BACK"), 0);
  assert.equal(quick("LEFT,LEFT,OK,OK"), 40);
});
