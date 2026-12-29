# Goggles N3 analog A/B bench

Compare two recorded sessions on the same N3. The command reads local files only.
A passing result covers the sampled conditions and the named temperature sensor.
It cannot certify flight performance or infer camera-to-eye latency from decode time.

## Collect paired observations

1. Use the same disarmed bench setup, firmware, camera, video standard, channel, antenna
   mode, bandwidth, scene, RF level, DVR state, brightness, power supply, starting battery
   charge, airflow and ambient temperature. Match the initial device temperature and
   warm-up. Give this setup one ID and each uninterrupted run its own session ID.
   Use a separate pair for each standard, bandwidth and workload.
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

From the repository root with dependencies installed and Node 24.2 or newer, run

```sh
node scripts/n3-bench.ts baseline.jsonl candidate.jsonl
```

- Exit **0** means the candidate met the comparison below. Exit **1** lists regressions
  in `failures`. Exit **2** means invalid or unpaired evidence. Keep the JSON report
  together with both raw traces and the setup description.
- Each run must contain at least 20 observations for a nearest-rank p95 and span at least
  20 minutes. Frame count and uptime must advance, gaps may not exceed 65 seconds,
  and paired elapsed times must agree within two seconds. The comparison rejects
  link loss, automatic fallback, mixed builds within a run or changes in the recorded
  setup, standard, channel, active antenna, bandwidth, recording state or sensor.
- Mean, p95 and maximum latency, temperature, input power and decode time must not
  increase. Minimum, p05 and mean reported FPS must not decrease. No rounding or
  tolerance is applied. Sampling can miss short transients. Repeat the pair in reverse
  order and investigate any failures before changing defaults.
