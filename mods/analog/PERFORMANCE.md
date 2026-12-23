# Analog performance and thermal validation (experimental fork)

The reported symptom is more heat after 20 minutes of analog than after 40 minutes of O4 on Goggles 3. The target firmware is 01.00.1600. Matched temperature, power and camera-to-eye measurements are still missing. Keep this draft on the bench.

## Low latency (beta)

Off by default. The idea of measuring the backlog in time and splitting decoding follows
[Raven v0.1.06](https://github.com/raven-analog/raven/releases/tag/v0.1.06).
This implementation uses the existing cleaner and decoder threads. The cleaner processes
FM phase, clicks and noise for the next block while the decoder handles sync and colour
in order. The scaler already receives growing fields and the end of each field immediately.
No extra worker, affinity setting or batch wait is needed. The ring reserves about 1 MiB
more address space for the intermediate samples. Changing the setting restarts the picture.

When the oldest and newest timestamps in the decoder queue span more than 12 ms,
skip toward 6 ms of backlog. Keep at least one block. Advance sync over the gap,
including earlier losses. The thresholds need bench validation. Replay never trims.

Read the ten-second perf records with the same source, bandwidth and camera for each run.
Compare CPU use, missed clear fields, skipped_blocks, backlog_max_ms and line_panel_p50_ms,
line_panel_p95_ms and line_panel_p99_ms. These are estimates for row groups in chase mode
rounded to the nearest millisecond. 64 includes the upper tail and -1 means no samples.
They cannot establish end-to-end latency. Compare actual video, power and temperature
before enabling this by default. Hardware checks for the new path are pending.

## Changes in this draft

- AArch64 NEON counts 16 phase differences at once with the original threshold and block boundaries.
- DC correction skips the sample lookup whenever the quantized map leaves all 256 values unchanged. Forgetting an offset clears the flag without rebuilding the table.
- Each queue signals its consumer when the first item arrives. The decoder signals the cleaner when a full queue has space. The scaler has one waiter. Queue capacities, priorities and screen pacing stay the same.
- The horizontal scaler computes edge indices once. All 16-byte loads stay within the source row, including the first and last groups. Two available luma lines or the two chroma planes share the same indices and cubic weights. A single available luma line is processed immediately.
- When the display owns every buffer, the scaler checks again on each decoder update through the end of the field. It retains the decoded lines and catches up from the first one if a buffer returns. There is no extra waiting period or extra buffer.
- The cleaner publishes signal and antenna statistics under the queue lock. Service mode skips the per-block and per-row timings used by the interactive console. The decoder polls radio statistics at most four times a second during playback and checks once more on stream failure.

## Reading `radio.log`

Match the ordinary report and the `perf` line by wall time and elapsed seconds `t`. The viewer resets `t` on startup. Each line has a separate slot in the bounded writer and can be dropped if its slot is busy. Queue peaks and counters cover the current `window` in seconds even if a previous line was dropped. Startup samples discarded before decoding are excluded from the first interval.

- `process_cpu_pct` measures CPU time across viewer threads. One busy core is 100%. `decoder_cpu_pct` is the main thread's share in the same units. A value of -1 means unavailable. Stock services and Sparrow2 run separately.
- `usb_frame_MiB_s` counts validated frame bytes, including headers and frames discarded when the queue is full. It excludes other USB traffic. Compare like antenna modes because their payload formats differ.
- `radio_queue` and `decoder_queue` count pending frames and blocks, including an item being consumed. `radio_peak` and `decoder_peak` start each window at its initial depth. `radio_overruns` counts frames discarded by the viewer. The ordinary report counts lost samples as the decoder consumes the next block carrying the gap.
- `shown_fields` counts fields submitted to the screen or completed while following the panel. `late_fields` counts fields started without a free scaler slot. `no_buffer` counts fields that still lacked a screen buffer at the end. `recovered_fields` is the subset of `shown_fields` submitted after an earlier buffer request failed. Earlier builds dropped the field on the first failed request.
- `line_panel_mean_ms` and `line_panel_max_ms` estimate the internal delay for `line_groups` groups of rows while the panel follows the picture. `missed_groups` counts estimated misses. A delay of -1 with zero groups means no valid measurement. External camera-to-eye latency needs a separate test.
- `missed_fields` counts shown fields with at least one estimated miss. `missed_clear_fields` counts the subset the decoder classified as clear. These fields can still be in sync. The group counter updates as rows are written and the field counters update at completion, so a field may cross a reporting boundary.

## Software verification

The Linux suite ran with the repository's Node 24 container, a non-overlay temporary directory and QEMU for the ARM and AArch64 checks. The NDK r27d experimental build and the static preview checks passed. On x86-64 and emulated AArch64, `picture_test.c` produced the same checksum (`689286b0`) on the base revision `27a2100` and this draft. The padded-row reference checks 1,024 single rows and 1,024 pairs with distinct data.

For two 16-pixel outputs the NDK r27d AArch64 inner loop uses 10 vector loads, down from 18 at `96f5144`. With the viewer's API 28 flags, LLVM MCA 14 (`-mtriple=aarch64 -mcpu=cortex-a55 -iterations=200`) estimates 25.5 cycles per 16 pixels in the paired loop and 42 in the single loop, compared with 42 for both at `96f5144`. This models only the horizontal loop. Viewer CPU and temperature still need matched measurements.

`buffer_test.c` returns a display buffer at different points in a field, checks every output pixel and tests sustained unavailability. Its simulated scan also checks that several missed groups in one field only count once. `flight_test.c` feeds synthetic frames through the reader and checks overrun accounting, restart and failure events, and two consecutive reporting windows. A 22-second host replay with a simulated display produced two complete windows. The replay exercises logging and shutdown. It cannot measure live USB traffic, panel timing, power or heat.

## Host comparison

Median process CPU time against `abd3a45` on synthetic data, 2026-12-15. Runs
alternated between builds after warm-up. The hosts, inputs and units differ by model.
These figures do not measure goggles frame rate, latency, battery use or heat.

| Goggles 3, Apple M2 Pro, Clang -O3, 16 pairs | Before | After |
| --- | ---: | ---: |
| Four antennas, filter and nonzero DC correction, 3,966 samples | 5.52 µs | 4.93 µs |
| Two-antenna phase combination, 8,182 samples | 15.61 µs | 14.16 µs |
| 240 lines in groups of four, 4:3 | 218.26 µs | 217.00 µs |
| 240 lines in groups of four, 16:9 | 263.62 µs | 255.78 µs |

The combined checksum stayed at `ef6fa724`. AArch64 applies the phase map to
16 samples at a time and scales wide rows without copying them to a padded buffer.
Half-width chroma rows reduce each scaler from 1,731,328 to 1,178,368 bytes
(540 KiB saved). The 4:3 timings were effectively unchanged.

The next revision (2026-12-23, against `9124821`) builds the viewer for the Cortex-A55, looks up
16 phases at a time in the channel filter and the combiner, and uses combined multiply-add
instructions in the decoder. LLVM MCA 23 (`-mcpu=cortex-a55`) estimates 65 cycles per 8 samples
for the channel filter's loop, before 112, and 81 for the combiner's, before 127. The decoder's
loops drop by up to 15 %. Every phase byte, field and picture of synthetic NTSC and PAL streams
stayed the same. The filter's plain C now agrees with its NEON code for samples at the 16-bit limit too.

| N3, x86-64 Linux, GCC 11.4 -O3, 15 runs per build, 200 ms input | Before | After |
| --- | ---: | ---: |
| NTSC phase8 | 60.60 ms | 23.25 ms |
| NTSC cs16 | 85.71 ms | 44.14 ms |
| PAL phase8 | 54.43 ms | 34.09 ms |
| PAL cs16 | 59.13 ms | 35.21 ms |

The preview tracks timing, levels and colour burst for the full window. It skips
pixel work for roughly the first 150 ms and publishes complete fields in the last
25 ms. All four synthetic inputs produced byte-identical NV12 output.

## Bench matrix

Use the same goggles, camera/VTX, channel, firmware, display brightness, DVR state, fan setting, battery state and ambient temperature. Compare main and this draft with the same settings, randomize order and allow return to the same starting temperature. Use a stationary transmitter with adequate cooling. No flight until bench tests pass.

| Run | Duration | Measurements |
| --- | --- | --- |
| Stock O4 (reference only) | up to 40 min | power, E3T/Sparrow2/RF/panel/battery temperatures, external latency |
| Main analog vs draft, 20 MHz all four | up to 60 min | same, plus logs and image/sync comparison |
| Main vs draft, each 10/20 MHz and best one/two/all four | matched 10 min runs | CPU, sample loss, queue peak, USB frames, image quality |
| Strong/weak signal, fades and transmitter restart | repeated short tests | recovery, no new blackout, sync, late lines, restart count |
| DVR off/on, album, O4 return | repeated short tests | recording integrity, UI and pairing recovery |

Stop on any thermal warning, unexpected overheating, black screen or loss of control. Use the read-only stock blackbox temperatures if available. The [TWGlass Home and HUD readings](../../docs/safety.md#goggles-3-temperature-advisories) follow the log format in upstream [#135](https://github.com/tinkerglass-org/tinkerglass/pull/135). Do not run DJI self-test scripts, write sensor registers or alter fans.

External camera-to-eye latency: film a repeatable flashing source and the goggles with the same high-speed camera, collect at least 100 paired samples per configuration, report median, p95, p99, maximum, sample count and measurement resolution. Measure power with a suitable inline meter or comparable battery discharge; temperature by sensor and ambient. No claimed improvement until matched measurements. Accept only if sample loss, image, sync, tail latency and recovery are no worse than main within measurement uncertainty.

## Remaining work / gates

| Area | Candidate | Gate before implementation |
| --- | --- | --- |
| Stock background | Existing clip cache already removes repeated clip decode. Profile stock service CPU; upstream [#140](https://github.com/tinkerglass-org/tinkerglass/pull/140) is a draft for 2.4 GHz remote module, not included. | Spectrum analyzer, remote link and pairing, updater, fail/recovery and O4 tests. Do not stop arbitrary services. |
| USB/memory | Avoid copy of USB data only if URB ownership can be proven through release, wrap, partial frames and restart. Existing ring copy is deliberate. | Host tests with split/short transfers, restart, backpressure, byte-for-byte equality and no new loss on hardware. |
| Scaling | Direct source loads now avoid the full padded-row copy. Existing CPU NEON line scaling and genlock remain. The repository's picture.h explicitly notes no plane scaler for VIDEO0; alternative hardware APIs are unverified. | Confirm API, pixel format, cache coherency, buffer ownership and line scanout; no frame buffering regression. |
| Adaptive MRC | Existing antenna/bandwidth mode switch restarts picture for about one second. Measure the three manual modes in the matrix. | Gapless mode negotiation on radio and viewer, hysteresis and fail-safe recovery; no mode switch during flight until verified. |
| Sparrow2 DSP | Explore whether a supported accelerator can combine/decimate before USB; existing 20 MHz four-antenna hook is already close to its cycle budget. | Establish instruction/memory and cycle budgets, exact output equivalence, no new thermal or RF regression, stock restoration. No undocumented register writes in this draft. |

The target is lower steady-state heat and stable low latency, not a numerical promise. Keep all firmware safety and recovery behavior unchanged.
