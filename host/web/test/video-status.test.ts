import assert from "node:assert/strict";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { test } from "node:test";
import { fileURLToPath, pathToFileURL } from "node:url";
import { compile } from "svelte/compiler";
import { render } from "svelte/server";
import { n3VideoStatus } from "#mods/analog/web/n3analog.ts";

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
});
