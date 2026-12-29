// SPDX-License-Identifier: AGPL-3.0-or-later
// Offline comparison only. See docs/n3-bench.md for the matched JSONL capture format.
import { readFileSync } from "node:fs";
import { tunedChannel } from "../mods/analog/web/n3analog.ts";

function sample(line: string, index: number) {
  const invalid = (message: string): never => { throw new Error(`line ${index + 1}: ${message}`); };
  const number = (value: unknown, key: string, min = Number.MIN_VALUE, max = Number.MAX_SAFE_INTEGER) =>
    typeof value === "number" && value >= min && value <= max ? value : invalid(`missing or invalid ${key}`);
  const integer = (value: unknown, key: string, min = 1, max = Number.MAX_SAFE_INTEGER) =>
    Number.isSafeInteger(value) ? number(value, key, min, max) : invalid(`missing or invalid ${key}`);
  const label = (value: unknown, key: string) =>
    typeof value === "string" && value.trim() ? value.trim() : invalid(`missing or invalid ${key}`);
  const row = JSON.parse(line);
  const s = row?.status;
  if (row?.ok !== true || row.model !== "zv300" || row.installed !== true || row.running !== true ||
      row.switching !== false || s?.die !== "Sparrow2-Analog-RX" || s.link !== 1 || s.dual_fallback !== 0)
    invalid("expected live N3 Analog without switching or fallback");
  if (!["NTSC", "PAL"].includes(row.standard) || ![10, 20].includes(s.rx_mhz) ||
      !Number.isInteger(s.tuned_band) || !Number.isInteger(s.tuned_ch) || !tunedChannel(s))
    invalid("check standard, bandwidth and channel");
  if ((s.temp_c === undefined) === (row.probeC === undefined))
    invalid("supply exactly one temperature source (status.temp_c or measured probeC)");
  const conditions = {
    setup: label(row.setup, "setup"), standard: row.standard, channel: tunedChannel(s),
    bandwidthMHz: s.rx_mhz, antenna: label(s.ant_active, "ant_active"), recording: integer(s.recording, "recording", 0, 1),
    temperatureSource: s.temp_c === undefined ? "external probe" : "SoC",
  };
  return {
    session: label(row.session, "session"), version: label(row.version, "version"), conditions,
    seconds: integer(s.uptime_s, "uptime_s", 0), frames: integer(s.frames, "frames"),
    latencyMs: number(row.latencyMs, "latencyMs"), watts: number(row.watts, "watts"),
    temperatureC: number(s.temp_c ?? row.probeC, "temperature", 0, 125),
    decodeUs: integer(s.dec_us, "dec_us"), fps: integer(s.fps, "fps", 1, 120),
  };
}

function trace(text: string) {
  const rows = text.trim().split(/\r?\n/).map(sample);
  const first = rows[0];
  for (const [i, row] of rows.entries()) {
    if (row.session !== first.session || row.version !== first.version ||
        JSON.stringify(row.conditions) !== JSON.stringify(first.conditions))
      throw new Error(`line ${i + 1}: mixed sessions, builds or conditions`);
    if (i && (row.frames <= rows[i - 1].frames || row.seconds <= rows[i - 1].seconds ||
        row.seconds - rows[i - 1].seconds > 65))
      throw new Error(`line ${i + 1}: stalled, restarted or missing samples`);
  }
  const durationS = rows.at(-1)!.seconds - first.seconds;
  if (rows.length < 20 || durationS < 1200) throw new Error("Need at least 20 samples spanning 20 minutes.");
  return { rows, durationS, session: first.session, version: first.version, conditions: first.conditions };
}

function stats(values: number[]) {
  values.sort((a, b) => a - b);
  const percentile = (p: number) => values[Math.ceil(values.length * p) - 1];
  return {
    min: values[0], p05: percentile(.05), mean: values.reduce((a, b) => a + b, 0) / values.length,
    p95: percentile(.95), max: values.at(-1)!,
  };
}

export function compareN3(before: string, after: string) {
  const { rows: a, ...baseline } = trace(before);
  const { rows: b, ...candidate } = trace(after);
  if (baseline.session === candidate.session) throw new Error("Use two distinct sessions.");
  if (JSON.stringify(baseline.conditions) !== JSON.stringify(candidate.conditions))
    throw new Error("A/B conditions differ.");
  if (a.length !== b.length || a.some((row, i) =>
    Math.abs((row.seconds - a[0].seconds) - (b[i].seconds - b[0].seconds)) > 2))
    throw new Error("Unpaired samples or mismatched elapsed times.");
  const failures: string[] = [];
  const metrics = (["latencyMs", "temperatureC", "watts", "decodeUs", "fps"] as const).map(metric => {
    const left = stats(a.map(row => row[metric])), right = stats(b.map(row => row[metric]));
    const fields = metric === "fps" ? ["min", "p05", "mean"] as const : ["mean", "p95", "max"] as const;
    for (const field of fields)
      if (metric === "fps" ? right[field] < left[field] : right[field] > left[field])
        failures.push(`${metric}.${field}`);
    return { metric, baseline: left, candidate: right };
  });
  return { pass: !failures.length, failures, pairs: a.length, baseline, candidate, metrics };
}

if (import.meta.main) {
  try {
    if (process.argv.length !== 4) throw new Error("Usage: node scripts/n3-bench.ts baseline.jsonl candidate.jsonl");
    const result = compareN3(readFileSync(process.argv[2], "utf8"), readFileSync(process.argv[3], "utf8"));
    console.log(JSON.stringify(result, null, 2));
    if (!result.pass) process.exitCode = 1;
  } catch (e) {
    console.error((e as Error).message);
    process.exitCode = 2;
  }
}
