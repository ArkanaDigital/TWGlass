import assert from "node:assert/strict";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { test } from "node:test";
import { fileURLToPath, pathToFileURL } from "node:url";
import { compile } from "svelte/compiler";
import { render } from "svelte/server";
import { n3AvatarStatus, n3VideoStatus } from "#mods/analog/web/n3analog.ts";
import { reportMs, videoReader } from "#mods/avatar/web/monitor.ts";

const avatar = (time: number) =>
  `pid=12\nstart=427\ndetail=unrelated event\nshort=Video\nvideo=${time} 5839 1080 60 59 46700 32 4 0\n`;

test("N3 shows Open Avatar ready only for a verified idle receiver", () => {
  const status = { die: "Stock-O4-Digital", avatar_available: 1, armed: 0, link: 0, recording: 0 };
  const state = { installState: "installed" as const, running: true, switching: false, status };
  assert.equal(n3AvatarStatus(state), "Ready");
  assert.equal(n3AvatarStatus({ ...state, installState: "missing" }), "Included");
  assert.equal(n3AvatarStatus({ ...state, installState: "unknown" }), "Unavailable");
  assert.equal(n3AvatarStatus({ ...state, running: false }), "Stopped");
  assert.equal(n3AvatarStatus({ ...state, switching: true }), "Switching");
  assert.equal(n3AvatarStatus({ ...state, status: { ...status, avatar_available: undefined } }), "Unavailable");
  for (const change of [{ die: "Sparrow2-HDZero-RX" }, { die: "Sparrow2-Analog-RX" }, { armed: 1 }, { link: 1 },
    { recording: 1 }, { link: undefined }])
    assert.equal(n3AvatarStatus({ ...state, status: { ...status, ...change } }), "Paused");
  const active = { ...state, status: { ...status, die: "Sparrow2-Avatar" } };
  assert.equal(n3AvatarStatus(active), "Running");
  assert.equal(n3AvatarStatus({ ...active, running: false }), "Unavailable");
  assert.equal(n3AvatarStatus({ ...state, status: { ...status, die: "Avatar-Recovery-Failed" } }), "Unavailable");
});

test("Open Avatar requires a fresh sample after a restart, mode change or signal loss", () => {
  const next = avatar(300);
  for (const text of [avatar(200), avatar(100), next.replace("start=427", "start=999"),
    next.replace("1080 60", "720 100"), next.replace("5839", "5770"), next.replace("46700", "bad"), "short=Lost"]) {
    const read = videoReader();
    assert.equal(read(avatar(100), 0).live, false);
    assert.equal(read(avatar(100), reportMs).live, false);
    assert.equal(read(avatar(200), reportMs * 2).live, true);
    assert.equal(read(text, reportMs * 5).metrics, undefined);
  }
  const read = videoReader();
  assert.deepEqual(read("short=Lost", 0), { live: false, label: "No signal" });
  assert.match(read("short=Radio NOT restored", 0).label, /Restart the goggles/);
});

test("the video card shows live metrics and hides them on USB errors or disconnect", async t => {
  const dir = dirname(fileURLToPath(import.meta.url));
  const source = join(dir, "../src/lib/components/VideoStatus.svelte");
  const tmp = mkdtempSync(join(dir, ".video-status-"));
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const compiled = join(tmp, "status.js");
  writeFileSync(compiled, compile(readFileSync(source, "utf8"), { filename: source, generate: "server" }).js.code);
  const { default: Status } = await import(pathToFileURL(compiled).href);
  const props = {
    name: "HDZero", live: true, label: "540p90", channel: "L4",
    metrics: [{ label: "Receiver", value: "DSP" }, { label: "Submitted", value: "90 fps" }],
    warning: "Dropped frames",
  };
  const live = render(Status, { props }).body;
  assert.match(live, /540p90 · L4/);
  assert.match(live, /Receiver.*DSP.*Submitted.*90 fps/s);
  assert.match(live, /Dropped frames/);
  for (const [state, message] of [[{ connected: false }, /Offline/], [{ failed: true }, /Status unavailable/]] as const) {
    const html = render(Status, { props: { ...props, ...state } }).body;
    assert.match(html, message);
    assert.doesNotMatch(html, /540p90|L4|DSP|90 fps|Dropped frames/);
  }
  const n3 = n3VideoStatus({ running: true, status: { die: "Sparrow2-Analog-RX", tuned_band: 0, tuned_ch: 2, link: 0 } });
  const searching = render(Status, { props: { name: "N3 Analog", ...n3 } }).body;
  assert.match(searching, /No signal · A2/);
  assert.doesNotMatch(searching, /<dl/);

  const read = videoReader();
  read(avatar(100), 0);
  const video = read(avatar(200).replace("32 4 0", "-1 4 2"), reportMs);
  const moonlight = render(Status, { props: { name: "Open Avatar", ...video } }).body;
  assert.match(moonlight, /1080p60 · 5839 MHz/);
  assert.match(moonlight, /4\/4.*46\.7 Mbps.*59 fps.*Latency.*—/s);
  assert.match(moonlight, /Radio overheating/);
  assert.doesNotMatch(moonlight, /unrelated event/);
});
