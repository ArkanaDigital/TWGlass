import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { tmpDir } from "../../../host/leftovers.ts";
import { compareN3, tolerance } from "../../../scripts/n3-bench.ts";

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
    if (i === 20) { s.latencyMs += 2; s.status.temp_c += 3; s.watts++; s.status.fps -= 2; }
  }));
  assert.equal(worse.pass, false);
  for (const metric of ["latencyMs.max", "temperatureC.max", "watts.max", "fps.min"])
    assert.ok(worse.failures.includes(metric));
});

test("N3 benchmark allows what two runs of one build differ by, and no more", () => {
  const worse = (by: number) => run("new", s => {
    s.latencyMs += tolerance.latencyMs * by;
    s.watts += tolerance.watts * by;
    s.status.temp_c += tolerance.temperatureC * by;
    s.status.dec_us += tolerance.decodeUs * by;
    s.status.fps -= tolerance.fps * by;
  });
  const same = compareN3(base, worse(1));
  assert.deepEqual([same.pass, same.failures, same.tolerance], [true, [], tolerance]);
  assert.equal(compareN3(base, worse(2)).failures.length, 15);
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

function four(session: string, change?: (s: ReturnType<typeof sample>) => void) {
  return run(session, (s, i) => {
    Object.assign(s.status, { ant_active: "FOUR", four_capable: 1, four_fallback: 0, four_mask: 15, four_gaps: 0 });
    if (i === 8) change?.(s);
  });
}

test("N3 dual-to-four is opt-in, directional and preserves the full regression gate", () => {
  const next = four("next");
  assert.throws(() => compareN3(base, next), /conditions/);
  assert.equal(compareN3(four("earlier"), next).pass, true);
  assert.throws(() => compareN3(next, base, "dual-to-four"), /DUAL2\+3/);
  assert.throws(() => compareN3(base, run("new"), "dual-to-four"), /DUAL2\+3/);
  const single = run("single", s => s.status.ant_active = "ANT2");
  assert.throws(() => compareN3(single, next, "dual-to-four"), /DUAL2\+3/);
  assert.equal(compareN3(single, run("new", s => s.status.ant_active = "ANT2")).pass, true);
  for (const mismatch of [run("other", s => s.setup = "other"), run("other", s => s.status.rx_mhz = 10),
    run("other", s => s.status.recording = 1), run("other", s => s.status.tuned_ch = 2)])
    assert.throws(() => compareN3(mismatch, next, "dual-to-four"), /conditions/);
  const worse = compareN3(base, four("new", s => {
    s.latencyMs += 2; s.watts++; s.status.temp_c = 70; s.status.dec_us += 500; s.status.fps -= 2;
  }), "dual-to-four");
  assert.equal(worse.pass, false);
  for (const metric of ["latencyMs.max", "temperatureC.max", "watts.max", "decodeUs.max", "fps.min"])
    assert.ok(worse.failures.includes(metric));
});

test("N3 benchmark requires continuous, confirmed four-lane reception in every FOUR observation", () => {
  const next = four("next");
  for (const key of ["four_capable", "four_fallback", "four_mask", "four_gaps", "dual_fallback"]) {
    const missing = four("missing", s => { Reflect.deleteProperty(s.status, key); });
    assert.throws(() => compareN3(base, missing, "dual-to-four"), /line 9/);
    assert.throws(() => compareN3(missing, next), /line 9/);
  }
  for (const bad of [{ four_capable: 0 }, { four_fallback: 1 }, { dual_fallback: 1 }, { four_mask: 12 },
    { four_mask: "15" }, { four_gaps: 1 }, { ant_active: "DUAL2+3" }, { frames: 8 * 3600 }, { uptime_s: 480 }]) {
    const stale = four("stale", s => Object.assign(s.status, bad));
    assert.throws(() => compareN3(base, stale, "dual-to-four"), /line 9/);
  }
  for (const bad of [{ four_fallback: 1 }, { four_mask: 15 }, { four_gaps: 1 }, { dual_fallback: 1 }]) {
    const stale = run("stale", s => Object.assign(s.status, bad));
    assert.throws(() => compareN3(stale, next, "dual-to-four"), /line 1/);
  }
});

test("N3 bench CLI reports both antenna modes and rejects fallback evidence", t => {
  const dir = tmpDir("n3-bench-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const a = join(dir, "a.jsonl"), b = join(dir, "b.jsonl");
  writeFileSync(a, base);
  writeFileSync(b, four("next"));
  const cli = (...flags: string[]) =>
    spawnSync(process.execPath, ["scripts/n3-bench.ts", ...flags, a, b], { encoding: "utf8" });
  assert.equal(cli().status, 2);
  const r = cli("--dual-to-four");
  assert.equal(r.status, 0, r.stderr);
  const result = JSON.parse(r.stdout);
  assert.equal(result.mode, "dual-to-four");
  assert.equal(result.baseline.conditions.antenna, "DUAL2+3");
  assert.equal(result.candidate.conditions.antenna, "FOUR");
  writeFileSync(b, four("hot", s => s.status.temp_c = 71));
  assert.equal(cli("--dual-to-four").status, 1);
  writeFileSync(b, four("fallback", s => Object.assign(s.status, { four_fallback: 1 })));
  assert.equal(cli("--dual-to-four").status, 2);
});
