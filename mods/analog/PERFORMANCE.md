# Analog performance and thermal validation (experimental fork)

This is a bench-first investigation, not a flight-ready release. The reported symptom is more heat after 20 minutes of analog than after 40 minutes of O4; no matched temperature or power measurements have been supplied. Target firmware remains 01.00.1600.

## Changes in this draft

- Noise metric: 16 phase differences per AArch64 NEON vector, same scalar threshold and block boundaries. Host and optional ARM64 equivalence tests.
- DC correction: skip the sample lookup when the quantized 256-byte map is exactly the identity; forgetting a map no longer rebuilds the identity table. Nonidentity maps and the estimator are unchanged.
- Radio-to-cleaner and cleaner-to-decoder queues: notify on empty-to-nonempty / full-to-not-full transitions; separate ready and space waits. One scaler waiter uses signal. A pthread stress test uses the same notification helpers for both blocked sides, in-order delivery and unsigned counter wrap. Buffer sizes, scheduling priorities, samples and screen pacing unchanged.
- Horizontal scaling: read interior groups directly from the source row and pad only the boundary groups. Keep the same cubic weights and arithmetic. Scalar and optional ARM64 tests compare against the previous padded-row reference.
- Sample radio report counters at most four times per second, not every decoded block. Track restart notifications separately from ten-second deltas. Record CPU clocks and queue/USB counters every ten seconds via the existing nonblocking bounded writer.

## Interpreting radio.log

The ordinary line keeps the existing signal and lost-sample metrics. Each perf line is a separate best-effort record; if the writer is busy it can be dropped. Match elapsed t/window to the adjacent flight report within the same picture process (t restarts with the viewer).

- process_cpu_pct: process CPU time / elapsed wall time, 100% is one busy core; decoder_cpu_pct is the main thread's contribution. These exclude the separate stock DJI processes and Sparrow2. A value of -1 means unavailable.
- usb_frame_MiB_s: validated radio frame bytes including headers and discarded frames, not physical USB bus throughput or protocol overhead. Never assume all modes send I/Q: best one sends phase, two send phase pairs, four send 8-bit I/Q.
- radio_queue and decoder_queue: pending frames/blocks at the sample; radio_peak is since radio_start, decoder_peak is since the previous performance report. Both include the frame being consumed. A growing queue can increase latency; do not shrink it before stress tests.
- line_panel_mean_ms/max_ms and missed_groups/line_groups: existing internal paced-display estimate, not camera-to-eye latency; -1 and zero groups mean no valid paced-display measurement. No percentile or thermal measurement is inferred.

## Bench matrix

Use the same goggles, camera/VTX, channel, firmware, display brightness, DVR state, fan setting, battery state and ambient temperature. Compare main and this draft with the same settings, randomize order and allow return to the same starting temperature. Use a stationary transmitter with adequate cooling. No flight until bench tests pass.

| Run | Duration | Measurements |
| --- | --- | --- |
| Stock O4 (reference only) | up to 40 min | power, E3T/Sparrow2/RF/panel/battery temperatures, external latency |
| Main analog vs draft, 20 MHz all four | up to 60 min | same, plus logs and image/sync comparison |
| Main vs draft, each 10/20 MHz and best one/two/all four | matched 10 min runs | CPU, sample loss, queue peak, USB frames, image quality |
| Strong/weak signal, fades and transmitter restart | repeated short tests | recovery, no new blackout, sync, late lines, restart count |
| DVR off/on, album, O4 return | repeated short tests | recording integrity, UI and pairing recovery |

Stop on any thermal warning, unexpected overheating, black screen or loss of control; do not bypass protection. Use the read-only stock blackbox temperatures if available. Upstream [#135](https://github.com/tinkerglass-org/tinkerglass/pull/135) proposes a read-only Home display; it was still open when reviewed and is not bundled. Do not run DJI self-test scripts, write sensor registers or alter fans.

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
