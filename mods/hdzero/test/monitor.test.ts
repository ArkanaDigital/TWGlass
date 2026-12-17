// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from "node:assert/strict";
import { test } from "node:test";
import { reportReader, videoStatus } from "../web/monitor.ts";

const cpu = videoStatus("pid=14\nstart=132\nshort=Live\ndetail=L4 5473 MHz (wide)\n");
const dsp = videoStatus("pid=15\nstart=201\nshort=Live\ndetail=R1 5658 MHz (wide 2-ant S2)\n");
const sample = (n: number) => `hdzero: 5473MHz ant=2 usb/2s=2531 locked=1 conj=0 cp=0.85 d=18 mode=540p90 frames=${180*n} shown=${145*n} rep=${35*n} evm=-20.8dB pauses=0 paused=0 drop=9 apwr=1,2,3,4`;
const s2 = (n: number) => `hdzero (s2): 5658MHz 2-ant chunks/2s=241 rdrop=0 locked=1 mode=720p60 frames=${120*n} shown=${110*n} rep=0 drop=${n} evm=-22.0dB`;

test("HDZero Web reports the latest two-second window only after the viewer advances", () => {
  const read = reportReader();
  const old = [sample(1), sample(2)].join("\n");
  const next = [sample(3), sample(4)].join("\n");
  assert.equal(cpu.channel, "L4");
  assert.equal(cpu.dsp, false);
  assert.equal(read(cpu, old, 0), null);
  assert.equal(read(cpu, old, 2000), null);
  const report = { mode: "540p90", evm: -20.8, decoded: 90, submitted: 72.5, issues: ["Frames replaced before display"] };
  assert.deepEqual(read(cpu, next, 4000), report);
  assert.deepEqual(read(cpu, next, 6000), report);
  assert.equal(read(cpu, next, 10000), null);
  assert.equal(read(cpu, old, 12000), null);
});

test("HDZero Web handles DSP counters and clears reports on restart, retune or loss", () => {
  const read = reportReader();
  const pair = [s2(1), s2(2)].join("\n");
  assert.equal(dsp.dsp, true);
  assert.equal(read(dsp, s2(1), 0), null);
  assert.deepEqual(read(dsp, pair, 2000),
    { mode: "720p60", evm: -22, decoded: 60, submitted: 55, issues: ["Dropped frames"] });
  assert.equal(read({ ...dsp, session: "16/322" }, pair, 4000), null);
  assert.equal(read(cpu, pair, 6000), null);
  assert.equal(read(cpu, [s2(2), sample(3)].join("\n"), 8000), null);
  assert.equal(read(cpu, [sample(3), sample(4).replace("locked=1", "locked=0")].join("\n"), 10000), null);
  assert.equal(read(cpu, [sample(4), sample(5).replace("540p90", "540p60")].join("\n"), 12000), null);
  assert.equal(read(cpu, [sample(6), sample(7).replace("-20.8", "nan")].join("\n"), 14000), null);
});

test("HDZero Web accepts no arbitrary status text and ignores stopped viewers", () => {
  for (const state of ["Error", "Wait", "Search", "Off", "Busy", "Start"]) {
    assert.equal(videoStatus(`detail=R1 5658 MHz (wide)\nshort=${state}`).watch, false);
  }
  const status = videoStatus("detail=other text\nvalue=other text\nshort=Live");
  assert.equal(status.watch, false);
  assert.equal(status.channel, "");
  assert.equal(status.label, "HDZero off");
});
