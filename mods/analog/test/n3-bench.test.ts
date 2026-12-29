import assert from "node:assert/strict";
import { test } from "node:test";
import { compareN3 } from "../../../scripts/n3-bench.ts";

function sample(session: string, i: number) {
  return {
    session, setup: "fixture", standard: "NTSC", version: session, model: "zv300", ok: true, installed: true,
    running: true, switching: false, watts: 6, latencyMs: 24,
    status: {
      die: "Sparrow2-Analog-RX", link: 1, dual_fallback: 0, ant_active: "DUAL2+3", recording: 0,
      rx_mhz: 20, tuned_band: 4, tuned_ch: 1, temp_c: 45 + i, dec_us: 8100, fps: 60,
      frames: (i + 1) * 3600, uptime_s: (i + 1) * 60,
    },
  };
}

function run(session: string, change?: (s: ReturnType<typeof sample>, i: number) => void) {
  return Array.from({ length: 21 }, (_, i) => {
    const row = sample(session, i);
    change?.(row, i);
    return JSON.stringify(row);
  }).join("\n");
}
const base = run("base");
test("N3 benchmark compares measured latency independently of decode time, including rare spikes", () => {
  const pass = compareN3(base, run("new", s => { s.latencyMs--; }));
  assert.equal(pass.pass, true);
  assert.equal(pass.metrics.find(m => m.metric === "temperatureC")?.baseline.p95, 64);
  const worse = compareN3(base, run("new", (s, i) => {
    s.status.dec_us--;
    if (i === 20) { s.latencyMs++; s.status.temp_c++; s.watts++; s.status.fps--; }
  }));
  assert.equal(worse.pass, false);
  for (const metric of ["latencyMs.max", "temperatureC.max", "watts.max", "fps.min"])
    assert.ok(worse.failures.includes(metric));
});

test("N3 benchmark refuses gaps, restarts, mixed sessions, incomplete data and changed conditions", () => {
  assert.throws(() => compareN3(base, base), /distinct/);
  assert.throws(() => compareN3(base, run("new", s => s.status.rx_mhz = 10)), /conditions/);
  assert.throws(() => compareN3(base, run("new").split("\n").slice(1).join("\n")), /20 minutes/);
  const invalid: ((s: ReturnType<typeof sample>) => void)[] = [
    s => { Reflect.deleteProperty(s.status, "temp_c"); }, s => { Reflect.deleteProperty(s, "latencyMs"); },
    s => { s.watts = NaN; }, s => { s.status.temp_c = -1; }, s => { s.status.fps = 0; },
    s => { s.session = "other"; }, s => { s.status.tuned_ch = 2; }, s => { s.status.dual_fallback = 1; },
    s => { s.status.frames = 500; }, s => { s.status.uptime_s += 3; }, s => { s.switching = true; },
    s => { s.status.link = 0; }, s => { s.status.uptime_s = 0; }, s => { s.version = "other"; },
  ];
  for (const change of invalid) assert.throws(() => compareN3(base, run("new", (s, i) => { if (i === 8) change(s); })));
});

test("N3 benchmark keeps external probe and chip readings separate", () => {
  const probe = (s: ReturnType<typeof sample>) => {
    Object.assign(s, { probeC: 42.5 });
    Reflect.deleteProperty(s.status, "temp_c");
  };
  assert.throws(() => compareN3(base, run("new", probe)), /conditions/);
  const result = compareN3(run("old", probe), run("new", probe));
  assert.equal(result.baseline.conditions.temperatureSource, "external probe");
  assert.equal(result.pass, true);
});
