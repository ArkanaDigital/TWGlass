# Goggles N3 analog A/B bench

Compare two recorded sessions on the same N3. The command reads local files only.
A passing result covers the sampled conditions and the named temperature sensor.
It cannot certify flight performance or infer camera-to-eye latency from decode time.

## Collect paired observations

1. Use the same disarmed bench setup, firmware, camera, video standard, channel,
   bandwidth, scene, RF level, DVR state, brightness, power supply, starting battery
   charge, airflow and ambient temperature. Match the initial device temperature and
   warm-up. Give this setup one ID and each uninterrupted run its own session ID.
   Keep the antenna mode fixed unless testing the move from dual to four antennas.
   Use a separate pair for each standard, bandwidth and workload, including DVR and
   Screen Cast. Keep the same physical antenna arrangement in both runs.
2. Keep the checkout and local bundle matched to the installed build for each run.
   Record the N3 output of `./tg status --json` at fixed intervals during live analog.
   Aim for one observation every 30 seconds for at least 20 minutes, longer for heat soak.
   Use identical timing on both runs. Do not discard drops, restarts or spikes.
3. For each observation record a synchronized optical camera-to-eye measurement
   (`latencyMs`, for example from a high-speed recording of the same flash at source and
   eyepiece) and input power (`watts` from the same meter and sampling window).
   Some units omit `status.temp_c`. Only in that case, provide a measured `probeC`
   from the same external probe location in both runs. Surface temperature cannot
   establish the internal SoC temperature. Never substitute a default or a clock speed.

## Import a trace

Each line is one N3 status JSON object with the extra top-level keys `setup`, `session`,
`standard` (NTSC or PAL), `latencyMs`, `watts` and, where needed, `probeC`.
For example, use this command once per matched observation, with `status.json` containing
the saved receiver result and `meter.json` containing the simultaneous numeric measurements.
Set `SETUP`, `SESSION`, `STANDARD` and `TRACE` in the shell before importing. Use an empty
file per run and preserve the acquisition order.

```sh
jq -c --arg setup "$SETUP" --arg session "$SESSION" --arg standard "$STANDARD" \
  --slurpfile m meter.json '
  if ($m | length) != 1 then error("expected one measurement") else
    . + { $setup, $session, $standard, latencyMs: $m[0].latencyMs, watts: $m[0].watts }
      + ($m[0] | {probeC} | with_entries(select(.value != null)))
  end' status.json >> "$TRACE"
```

## Compare

From the repository root with dependencies installed and Node 24.2 or newer,
compare two runs with the same active antenna mode.

```sh
node scripts/n3-bench.ts baseline.jsonl candidate.jsonl
```

To test the cost of enabling four antennas, explicitly compare a `DUAL2+3` baseline
against a `FOUR` candidate. This permits only that change in the recorded conditions.
The report preserves the active antenna mode for each run.

```sh
node scripts/n3-bench.ts --dual-to-four dual.jsonl four.jsonl
```

Every `FOUR` observation must have all of the following live receiver fields.

| Status field | Required value |
| --- | --- |
| `ant_active` | `FOUR` |
| `dual_fallback` | 0 |
| `four_capable` | 1 |
| `four_fallback` | 0 |
| `four_mask` | 15 (all four lanes) |
| `four_gaps` | 0 (no lost samples, no restart of the stream) |

Use the receiver's current status for each sample. A saved menu choice cannot
establish active reception. Older single or dual receivers may omit the four-way
fields. On these modes, any reported four-way mask, fallback or gap count must be
zero. Both sessions require `dual_fallback=0`. If a receiver loses a lane, preserve
the failed trace and investigate it before repeating the complete run.

## Interpret the result

- Exit **0** means the candidate met the comparison below. Exit **1** lists regressions
  in `failures`. Exit **2** means invalid or unpaired evidence. Keep the JSON report
  together with both raw traces and the setup description.
- Each run must contain at least 20 observations for a nearest-rank p95 and span at least
  20 minutes. Frame count and uptime must advance, gaps may not exceed 65 seconds,
  and paired elapsed times must agree within two seconds. The comparison rejects
  link loss, automatic fallback, mixed builds within a run or changes in the recorded
  setup, standard, channel, active antenna, bandwidth, recording state or sensor.
- Mean, p95 and maximum latency, temperature, input power and decode time must not
  increase, and minimum, p05 and mean reported FPS must not decrease, by more than the
  tolerance below. It is the same for both comparisons and part of the JSON report.
  Sampling can miss short transients. Repeat the pair in reverse acquisition order,
  keeping the baseline file first in the command. Investigate any failures before
  changing defaults.

| Metric | Tolerance | Why |
| --- | ---: | --- |
| `latencyMs` | 1 ms | one picture of a 1,000 fps recording |
| `temperatureC` | 2 °C | whole degrees, and the room is never quite the same |
| `watts` | 0.3 W | meter resolution and load of the goggles' other programs |
| `decodeUs` | 400 µs | three short runs of one build differed by 45 µs in the mean and 250 µs in the maximum (N3, 29 December 2026) |
| `fps` | 1 | reported in whole pictures |

Without it a run fails against a second run of the same build. A change that costs more
than this is a decision to take with the numbers in hand, not a reason to widen the table.
