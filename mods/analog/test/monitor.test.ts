// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";
import { reportReader, videoStatus } from "../web/monitor.ts";

test("analog status shows a picture only when both link and video are present", () => {
  const text = "state=viewing\nlink=1\nvideo=1\nsync=100\nsignal_db=-43\nstandard=NTSC\nchannel=R5\n";
  assert.deepEqual(videoStatus(text), { label: "NTSC", channel: "R5", live: true, signal: -43, sync: 100 });
  assert.equal(videoStatus(text.replace("NTSC", "PAL")).label, "PAL");
  for (const key of ["link", "video"]) {
    const status = videoStatus(text.replace(key + "=1", key + "=0"));
    assert.equal(status.label, "No video");
    assert.equal(status.signal, null);
    assert.equal(status.sync, null);
  }
  assert.equal(videoStatus("state=searching\nlink=0").label, "Searching for video…");
  assert.equal(videoStatus("").live, false);
});

const perf = (t: number) => `2026-01-02 12:00:00 perf t=${t} window=10.01 process_cpu_pct=214.7 late_fields=0 no_buffer=0 recovered_fields=2 line_panel_mean_ms=3.141 line_groups=800 missed_groups=0`;

test("only fresh viewer reports contribute metrics, including after a restart or rotation", () => {
  const read = reportReader();
  const expected = { cpu: 214.7, delay: 3.141, issues: [] };
  assert.equal(read(perf(50), 0), null);
  assert.equal(read(perf(50), 3000), null);
  assert.deepEqual(read(perf(60), 6000), expected);
  assert.deepEqual(read(perf(60), 18000), expected);
  assert.equal(read(perf(60), 22000), null);
  assert.equal(read(perf(70) + "\npicture starts: A1", 23000), null);
  assert.deepEqual(read(perf(10), 33000), expected);
  assert.equal(read("", 34000), null);
});

test("a dropped field, late rows and sample loss are reported for their window only", () => {
  const read = reportReader();
  read("", 0);
  const radio = "2026-01-02 12:00:00 t=10 5800 MHz bw=20 fields/s=60.0 | lost: decoder 0.02% ring 0.02%\n";
  const issue = perf(10).replace("no_buffer=0", "no_buffer=1").replace("missed_groups=0", "missed_groups=5");
  assert.deepEqual(read(radio + issue, 1)?.issues, ["Dropped fields", "Late rows", "Sample loss"]);
  assert.deepEqual(read(radio + issue + "\n" + perf(20), 10001)?.issues, []);
  assert.deepEqual(read(perf(30).replace("late_fields=0", "late_fields=1"), 20001)?.issues, ["Dropped fields"]);
});

test("an unavailable CPU or delay is never displayed as zero", () => {
  const read = reportReader();
  read("", 0);
  assert.deepEqual(read(perf(10).replace("214.7", "-1").replace("line_groups=800", "line_groups=0"), 1),
    { cpu: null, delay: null, issues: [] });
  assert.equal(read("perf t=20 window=10 process_cpu_pct=0", 2)?.cpu, 0);
  assert.equal(read("perf t=30 window=10 process_cpu_pct=NaN", 3)?.cpu, null);
});
