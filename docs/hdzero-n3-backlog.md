# HDZero on Goggles N3 · where it stands and what is open

Updated 2026-12-18. Branch `users/rachmataditiya/n3-hdzero-realtime`.
Start with [AGENTS.md](../AGENTS.md). Every measurement quoted here is in
the [bench record](safety.md#n3-hdzero-continuous-receiver).

This is receive-only work on the owner's own goggles and transmitter:
HDZero Freestyle V2 VTX, **540p60 Narrow**, **5473 MHz**. HDZero calls the
channel **L4**, the N3 Analog chart calls it **D4**. Everything was
measured on one Goggles N3, firmware 01.00.0900, build 29024.

## Where it stands

On 18 December the operator saw **half of each picture, late and slow, and
noise in the other half**. Before that day the panel showed only noise.

| Stage | State |
|---|---|
| Radio set-up and tune | Works. About 31 s to the first sample. After about half of the set-ups the radio ignores tunes for 16 to 33 s more. |
| Receive bandwidth | Solved on the bench. The radio's second scan slot gives 20 MHz; the whole Narrow signal is in the samples. |
| Sample stream to the decoder | Continuous. No ring overrun and no skipped packet in most 8 s runs. |
| Signal quality at the decoder | Good. Lock, EVM -15.8 dB, pilots 0.97. The synthetic test card reads -17.4 dB and 0.96. |
| Pictures | **Open.** The decoder finds almost every frame, but nearly all arrive incomplete. |
| Panel | Holds the last picture for 1.5 s, then shows a status screen. No more DJI wallpaper between pictures. |

## How N3 receives HDZero

The N3 has no HDZero receiver in its radio. The path is:

1. The Analog receiver's set-up script reloads the radio with our add-on
   ([s2_rf_switch.sh](../mods/analog/n3/analog-n3/sdr/s2_rf_switch.sh),
   [s2_ap_hook.c](../mods/analog/n3/analog-n3/sdr/s2_ap_hook.c)).
2. The daemon tunes, moves the radio's search to its second scan slot and
   asks for the HDZero stream (`hdz_live` and `hdz_second_slot` in
   [s2_sdr_daemon.c](../mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c)).
3. The add-on packs every second sample of one antenna into 4+4-bit pairs,
   8,176 pairs a packet, 15.36 MS/s ([radio_iqp.h](../mods/hdzero/n3/radio_iqp.h)).
4. The daemon writes the packets to a pipe. The decoder, a child of the
   daemon, demodulates on the CPU and draws on the panel
   ([decode.c](../mods/hdzero/n3/decode.c), [display.h](../mods/hdzero/n3/display.h)).
   The demodulator itself is the pinned G3 source in `third_party/`,
   patched at build time ([hdzero.ts](../host/cli/src/hdzero.ts)).

Nothing passes through FM demodulation. The Analog module is only the
code that runs the radio and reads raw samples on N3.

## Measured on 18 December

Sessions of 8 s with the VTX on L4 at bench distance, unless noted.

| Build | Receive path | EVM | Pilots | Pictures shown | Incomplete | Rejected | Gaps |
|---|---|---|---|---|---|---|---|
| `81d834e`, 34.5 s | 10 MHz, decoder short of CPU | -10.2 dB | 0.71 | 86 | 327 | 639 | 62 |
| Scheduling fix, 121 s | 10 MHz | -9.4 dB | — | 149 | 495 | 1,643 | 3 |
| Scheduling fix | 10 MHz | -10.0 dB | 0.72 | 21 | 64 | 212 | 0 |
| Second slot | 20 MHz | -14.0 dB | 0.91 | 46 | 273 | 146 | 1 |
| Second slot, higher 4-bit level | 20 MHz | -15.8 dB | 0.97 | 20 | 428 | 20 | 3 |
| Test card, no radio | — | -17.4 dB | 0.96 | all | 0 | 0 | 0 |

An 8 s session holds about 480 frames. In the last two rows of live runs
the decoder found about 470 of them.

## Open work, in order

- [ ] **Complete pictures.** This is the one thing between the present state
  and video. With lock, an EVM of -15.8 dB and pilots at 0.97, almost every
  frame still reaches `picture()` in [decode.c](../mods/hdzero/n3/decode.c)
  with fewer cells than a whole picture, and is counted in `partial`.
  It reproduces without the radio: a one-second recording of the live
  stream, replayed through the decoder, gave lock, pilots 0.97, holes
  0.014 and 59 incomplete frames of 60. So it can be worked on offline.
  Ruled out with that recording:
  - Lost samples. The radio adds a small pulse every millisecond, 33
    samples long; its spacing is exactly 15,360 samples throughout.
  - That pulse itself. It raises the power of those samples by 0.5 dB.
  - The 0.5 MHz offset. The recording shifted to the centre on the host
    still gives no complete frame.
  - The sample level, the receive bandwidth and CPU time: see the table.

  Not yet looked at:
  - What makes the frontend deliver a short frame (`hdz_frontend.c`,
    `hdz_datalink.c` in the pinned source). Start there.
  - The N3-only patches to that source in [hdzero.ts](../host/cli/src/hdzero.ts):
    the acquisition window cut from 200 to 64 symbols and the changed
    resampler kernel. Build the decoder without them and replay the same
    recording.
  - The input rate. G3 decodes this transmitter from 20.48 MS/s with the
    signal centred; N3 feeds 15.36 MS/s, which leaves 0.3 MHz of margin.
    The add-on could send two of every three samples instead of one of
    two, as G3's does.
  - The decoder's `clock_ppm`, which the report does not print yet.
- [ ] **Latency and frame rate.** The operator called the picture late and
  slow. With most frames incomplete this cannot be judged yet. Measure
  after the item above. The picture thread reached about 47 pictures a
  second on the test card.
- [ ] **Test the add-on as CI builds it.** Every wide-stream run used an
  add-on built on a laptop with Arm GCC 16. The add-on must stay under
  24,576 bytes; the laptop build is 23,832.
- [ ] **Control the gain.** The search has three gains. The daemon fixes the
  first, where noise reads an RMS of 1.9 counts and the VTX at bench
  distance about 150. The third reads noise at 96 counts, 34 dB more, and
  is what range needs. The Analog receiver has a gain control to copy.
- [ ] **Make the tune take.** After about half of the set-ups the radio
  ignores every tune request for 16 to more than 33 s, then takes the next
  one. The loop retries 24 times, so this costs time, not the session.
  Tried without effect: setting 10 MHz and 20 MHz again before each retry,
  and a tune to a channel 37 MHz away first. Next: read the channel word
  between requests without tuning again, to see whether the radio takes
  the first request late or needs a new one.
- [ ] **Shorten the start and show it.** Each session reloads the radio
  through the Analog set-up script, whose fixed waits add up to about
  13 s, and each exit reloads it again. G3 loads the same kind of images
  with 50 ms polls. The panel shows DJI's wallpaper until samples flow;
  a status screen during set-up would say what is happening.
- [ ] **Remaining gaps.** One 8 s run with lock had two ring laps, two ring
  overruns and 71 packets skipped at the pipe. The add-on's ring holds
  2.13 ms at 30.72 MS/s and each of its watchdog yields costs up to 1 ms.
  The decoder's sample threads are pinned to cores, so a higher real-time
  priority on a core holds them.
- [ ] **Filter before dropping samples.** Dropping every second sample folds
  the noise from 7.68 to 9.6 MHz into the outer quarter of the band,
  2.5 dB more there. A half-band filter in the add-on would remove it if
  the radio's processor has the time.
- [ ] **Read which slot the radio is on.** The session infers a missed slot
  change from the time an epoch takes. Find the search's state in the
  radio's RAM and read it.
- [ ] **Verify standalone operation.** With the receiver running, disconnect
  USB. Press **Left → Mods → HDZero FPV → OK → OK** on N3 and use
  **Back → OK → OK** to exit, also over the status screen. Verify DJI
  video and control each time.
- [ ] **Verify recovery.** After every bench session the stream FIFO and the
  presenter were released and the status read idle DJI O4. Still open:
  DJI video and control, loss of signal and its return, a busy presenter.
- [ ] **Integrate after verification.** Match G3's channel picker, RF Band,
  source switching, web status, recording and exit behaviour. Keep
  unsupported modes unavailable. Wide needs more than this path gives.
- [ ] **Demodulate in the radio.** G3's other receiver does, and the host
  reference for it runs on N3 packets
  ([n3-s2-ref.test.ts](../mods/hdzero/test/n3-s2-ref.test.ts)). It would
  take the work off the goggles' CPU and off USB.

## Done

- **Decoder scheduling.** At nice -15 each sample thread waited for a CPU
  about as long as it ran, the pipe overflowed and every gap cost the
  lock. The sample threads now run SCHED_FIFO 2 on fixed cores within the
  Analog decoder's CPU budget.
- **20 MHz receive path.** The path the Analog set-up leaves passes 10 MHz
  of the 14.76 MHz signal. See the next section for how the second scan
  slot was found and how the session uses it.
- **4-bit level.** The add-on aimed the packet peak at 10 steps, which left
  the samples a spread of 2.4 steps and the decoder's SNR at the 18 dB
  that allows. It now aims at 14: spread 3.2 steps.
- **Panel.** The picture thread keeps the panel for the whole stream, holds
  the last picture for 1.5 s as G3 does, then draws G3's status screen.
- **Pipe and retries.** Up to four epochs of pipe, and 24 tune attempts.
- **Report.** The decoder reports per-thread CPU and wait times, carrier
  offset, SNR, sample level, packets per scale and status screens. See
  the [README](../mods/hdzero/README.md#n3-bench-replay).

## The radio's two scan slots

The radio's own program searches with two scan slots and changes between
them every 480 counts of its timer. Each slot has a channel and a
bandwidth code: 4 is 10 MHz at 15.36 MS/s, 5 is 20 MHz at 30.72 MS/s.
The stock values are 10 MHz on the first slot and 20 MHz on the second.
The Analog set-up holds the search on the first slot.

| Word | Address | Meaning |
|---|---|---|
| Bandwidth codes | 0x7125331c | byte 1 first slot, byte 2 second slot; stock `00050402` |
| Slot channels | 0x71253324, 0x71253328 | channel in the upper half, and in the lower half |
| Tuned channel | 0x71238dac | upper half |
| Slot the search wants | 0x73029da4 | stock `f0f1fbb0`; `bf002001` makes it the second slot |
| Search hold | 0x73029db0 | held `7320e050`, stock `7320d040` |
| Gain index for the next window | 0x73029c64 | stock `7ba29906`; `22009906` fixes the first of three |
| Receiver tick counters | 0x520410b8 + 0x1000 per receiver | receivers 2 and 3 run, 0 and 1 do not |

After the tune, `hdz_second_slot` checks the stock words, fixes the gain
index, lets the search change slot once and holds it again. All of it is
in the radio's RAM and returns with the radio's reset at the end of the
session. The add-on then reads a ring at 30.72 MS/s and sends every
second sample (`hdz_radio_pack2`).

Do not repeat these, they were tried on 18 December:

- Bandwidth code 5 on the first slot: all four receivers stop.
- The set-up script's `n3_ab_keep2`: no tune takes any more.
- `n3_ab_profile1`: it forces the gain index, nothing else.
- Reading the radio's main program below 0x71200000 through the add-on
  while the radio runs: the radio stops. The daemon's `readmem` refuses it.

To read more of the radio's program: the search routine and the data
from 0x71200000 and 0x73018000 up can be read through the add-on's
register read during a session. The main program can be read through the
loader's console during set-up, `dw <address> <bytes>`, after the stock
images are staged. The stock image files on the goggles cannot be read
as they are. The sample-rate table of the main program is at 0x71015a08.

## How to work on it

Build and host tests. Use a Linux host with the Android NDK, Arm embedded
GCC, Node and the workspace dependencies.

```sh
./tg dev n3-hdzero --receiver --json   # decoder and receiver bundle in out/n3
pnpm typecheck
./tg dev test                          # all tests; pnpm test skips the Linux-only ones
```

For the end-to-end tests set `HDZ_TEST_540P60` to a generated 15.36 MS/s
little-endian CS16 Narrow test card of at least 205 ms. See the
[generator notes](safety.md#n3-hdzero-file-decoder).

On the bench:

- **Install.** `./tg install --bundle=<dir>` installs a receiver bundle and
  keeps it across restarts. Keep the previous bundle to go back. To try a
  change, replace only the files that changed in the installed bundle and
  their sizes and hashes in its `manifest.json`.
- **Run.** Start from the goggles, or `./tg dev n3-hdzero --live --bench`
  for 8 s. The session interrupts DJI video and control. Run it only with
  no aircraft linked and the flight controller disarmed.
- **Read.** The daemon writes one `hdzero:` line per stage to
  `/data/local/tmp/odji/sdr-daemon.log`, and for a start from the goggles
  also the decoder's report.
- **Record and replay.** [capture.c](../mods/hdzero/n3/capture.c) records
  the start of a stream and [spectrum.mjs](../mods/hdzero/n3/spectrum.mjs)
  shows its level and spectrum. The decoder replays a recording without
  the radio: `./tg dev n3-hdzero narrow 15360000 <file.iqp>`, on the N3
  or built for a Linux host. Keep recordings, logs and device identifiers
  out of Git.

Leave the goggles in DJI mode when no test runs. A bench session returns
there by itself.

## Where to diagnose a failure

| Symptom | First check |
|---|---|
| Receiver refused | [CLI readiness and restore](../host/cli/src/n3hdzero.ts), [target contract](../contract/targets.json) and matching build capability. |
| No packets | The daemon's `hdzero:` lines name the stage that ended the session and each tune attempt. Check FIFO ownership, idle worker and reader readiness. |
| Packets but no lock | Record the stream and look at its spectrum: a Narrow signal runs from -7.9 to +6.9 MHz. The report gives `carrier_hz`, `snr_db`, `level` and `shift`. |
| Frequent resets | The daemon logs the radio's gap causes (control rewritten, ring lap, receiver paused, ring overrun) and the packets a full pipe cost. The report's `thread_ms` gives each thread's time on a CPU and waiting for one: a wait near the run time means the decoder was kept off the cores. |
| Lock but incomplete pictures | The first open item above. Compare `partial`, `dropped` and `frames` with a replay of the [synthetic test](../mods/hdzero/test/n3.test.ts). |
| Lock but no motion | Compare [decoder](../mods/hdzero/n3/decode.c) and [display](../mods/hdzero/n3/display.h) counters. |

## Other models

The G3 build receives the same transmitter on L4 with the same decoder:
its own radio program gives it 20.48 MS/s, centred, with gain control.
G3 HDZero is opt-in in the beta picker. From the channel list, push
**Left** to select CPU or DSP and Auto, Wide or Narrow.
