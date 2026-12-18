# HDZero on Goggles N3 · bench handover

Updated 2026-12-18. Start with [AGENTS.md](../AGENTS.md) and the
[hardware evidence](safety.md#n3-hdzero-file-decoder).

**Next milestone** — sustain smooth motion from the operator's own HDZero Freestyle V2
on an N3, then return to DJI on the original channel. Use **540p60 Narrow**
and **5473 MHz**. HDZero calls it **L4**, the N3 Analog chart calls it **D4**.
The test is limited to firmware 01.00.0900, build 29024.

**17 December bench update.** The local app recognized the previous Analog
build and the operator installed the combined receiver. Tuning was intermittent.
The onboard decoder ran for 23.56 s with no radio overruns but skipped 396
packets at the pipe and produced no picture. A temporary 64-symbol decoder
with 16 resampler slots submitted one 720 × 536 frame before the 33rd gap.
The operator saw no motion. With the installed `f56699d` receiver, L4
tuned on the first try and 36 pictures reached the presenter in 23.05 s.
The operator saw noisy, intermittent video alternating with the wallpaper.
The receiver stopped at the reset limit. See the [bench record](safety.md#n3-hdzero-continuous-receiver).

**18 December, `81d834e` with the picture worker.** The [N3 decoder](../mods/hdzero/n3/decode.c)
hands live pictures to a worker with G3's two-slot queue. On L4 the tenth
tune request succeeded. In 34.5 s the pipe skipped 2,017 packets, the
decoder saw 62 gaps and submitted 86 pictures. The operator saw noise and
no usable picture.

**18 December, scheduling build, branch `users/rachmataditiya/n3-hdzero-realtime`.**
A paced synthetic signal reproduced the gaps on the N3 without a radio: at
nice -15 each sample thread waited for a CPU about as long as it ran. The
sample threads now run SCHED_FIFO 2 on G3's cores within the Analog
decoder's CPU budget, and the daemon asks for a two-epoch pipe. With the
VTX on L4 the stream then stayed continuous: 3 gaps in 121 s, against 62
in 34.5 s. The picture stayed poor: 149 pictures in 121 s, 1,643
candidates rejected, EVM -9.4 dB. See the
[bench record](safety.md#n3-hdzero-continuous-receiver).

**Where it stands.** Stream continuity is fixed. The cause of the poor
picture is found: the N3 receive path that the Analog set-up leaves passes
10 MHz, and HDZero Narrow occupies 14.76 MHz. A recording of the live
stream shows it. A third of the carriers never reach the decoder, so no
change to the decoder can give a clean picture.
[Continue here](#work-in-order) with the wider receive path. The sample
level, the 0.5 MHz offset and CPU time are ruled out. A way to a 20 MHz
path is found and built: the radio's second scan slot, with the add-on
sending every second sample. It runs without a gap on the bench. A picture
through it has not been tried yet: that needs the VTX on.

**On this N3.** The installed receiver is the site bundle of `ebf5077`
with this branch's `s2_sdr_daemon` and test decoder. The radio's files are
unchanged. `./tg install --bundle=<the ebf5077 site bundle>` brings the
earlier receiver back.

## What works

| Where | Evidence | Still open |
|---|---|---|
| G3, build 38460 | Operator confirmed video on L4 with CPU and RF Band set to Narrow. Earlier 540p90 Wide worked on CPU and DSP. | Check the new Auto fallback and the appearance of the Select Aircraft tile. |
| N3 display | The operator saw a moving synthetic pattern and the DJI wallpaper on exit. The eight-second replay submitted 235 pictures. | Sustained camera motion. |
| N3 recorded radio | A contiguous 4.67 ms region of one L4 capture yielded Narrow prefix and pilot lock with a shorter acquisition window. No complete frame. | Never concatenate snapshots. |
| N3 live stream | Four runs without a VTX each carried 8.00 s of samples without gaps and returned to the original DJI channel. With the VTX on L4 and the scheduling build the stream ran 121 s with 3 gaps, but only 149 pictures passed. | A clean picture, which needs a receive path of 15 MHz instead of 10. Then stop controls and USB-free operation. |
| Linux host | The IQ44 feeder sent 384 packets with a deliberate sequence gap. The decoder reset once and submitted 11 synthetic 540p60 pictures. A longer FIFO simulation submitted 5,004 pictures and a fresh frame after 125 seconds. See the [host test notes](safety.md#n3-hdzero-continuous-receiver). | The physical radio, USB path and panel together with a VTX. |

The G3 currently runs the tile build with CPU/Narrow. Commit `1ea61f0`
also changes CPU Auto to try the other bandwidth after three seconds
without lock or a new picture. That change has host coverage only.
G3 HDZero is opt-in in the beta picker. From the channel list, push
**Left** to select CPU or DSP and Auto, Wide or Narrow.

The [N3 web bench test](../mods/hdzero/README.md#n3-live-receiver-bench-test)
uses the same CPU and Narrow path as the CLI. Test switching from Analog
to the combined receiver and back on hardware. Check that boot and picture
preferences survive. The decoder now accepts [S2SYM on stdin](../mods/hdzero/README.md#n3-bench-replay)
at 17 MS/s Narrow or 27 MS/s Wide. The N3 radio still needs a source of HDZero
symbols and the same lock and recovery checks. The Analog DSP processes FM.

## Reproduce the N3 work offline

Commit `fc44ab1` adds an opt-in receiver. Use a Linux build host with the
Android NDK, ARM embedded GCC, Node and the workspace dependencies.

```sh
./tg dev n3-hdzero --receiver --json
pnpm typecheck
pnpm exec tsx --test host/cli/test/hdzero.test.ts mods/hdzero/test/n3*.test.ts mods/analog/test/n3-menu.test.ts
```

The build produces `out/n3/hdzero-decode` and
`out/n3/hdzero-receiver/manifest.json`. It does not install anything.
The website ships both N3 variants. Analog alone remains the default.
Standalone builds advertise **hdz_standalone=1**. The earlier
eight-second receiver lacks the `hdz_continuous=1` capability.

For the optional end-to-end test, set `HDZ_TEST_540P60` to a generated
15.36 MS/s little-endian CS16 Narrow test card lasting at least 205 ms.
A local example is `out/n3/hdzero-540p60-test.cs16`. The file and compiled
binaries are outside Git. The pinned receiver source archive is in `third_party/`. See [the generator and timing notes](safety.md#n3-hdzero-file-decoder).

## Work in order

- [x] **Prepare a reversible receiver test.** Done on 2026-12-17. Keep a
  copy of the bundle on the N3, then `./tg install --bundle=out/n3/hdzero-receiver`
  installs the matching radio and daemon through the validated installer.
  It keeps boot start and `analog.conf`. `./tg install --bundle=<the copy>`
  brings the previous receiver back, as it did on this N3, and
  `./tg install` the standard one of the tree. The standard bundle is
  unchanged.
- [x] **Check the receiver before tuning.** On hardware the CLI refused the
  standard receiver and a live run without `--bench`. It now also refuses
  when a presenter file or stream FIFO already exists, which was not
  exercised on hardware. Each session still needs a single idle
  N3 on the tested firmware with no O4 aircraft link and no recording. The
  armed field always reads zero. Have the operator verify disarm and bench
  cooling.
- [x] **Test the scheduling build on N3.** Done on 2026-12-18 with the
  VTX on L4: the stream stayed continuous and the picture stayed poor.
  For the next builds keep the same method. Replace only `s2_sdr_daemon`
  and the test decoder in the installed bundle, with their manifest
  entries, so the radio's files stay the ones already run on this N3.
  Start from the goggles and read the decoder's report in
  `sdr-daemon.log` after the stop. Have the operator say what the panel
  showed. Keep raw captures, identifiers and private logs out of Git.
- [ ] **Get 15 MHz through the N3 radio.** This decides whether N3 can show
  HDZero at all. Measured on 18 December with the VTX on L4: the stream is
  flat from -4.8 to +4.8 MHz and 20 dB down from ±5.3 MHz, with a good
  level (RMS 128 counts, 2.4 of the 4-bit steps). The daemon asks for
  20 MHz before the tune, but on N3 that changes nothing: see the note in
  `set_bw_code` in [s2_ap_hook.c](../mods/analog/n3/analog-n3/sdr/s2_ap_hook.c),
  where the wider setting stopped the radio at every stream start. Leads:
  G3 receives Narrow with its radio at 20 MHz and 30.72 MS/s, reduced to
  20.48 MS/s (upstream `view/radio.h`), and the Analog receiver has an
  untested 20 MHz path for N3 (`set-rxbw 20`, `FM_FLAG_WIDE20`). A wider
  stream also changes the packet rate, the pipe and the decoder's input
  rate. Measure each attempt with [capture.c](../mods/hdzero/n3/capture.c)
  and [spectrum.mjs](../mods/hdzero/n3/spectrum.mjs): the spectrum must be
  flat to ±7.4 MHz around a point 0.5 MHz below the tuner.

  Tried on 18 December, [without success](safety.md#n3-hdzero-continuous-receiver).
  The bandwidth word (stock 0x00050402) reads as one code per scan slot:
  byte 1 for the first slot, 10 MHz, and byte 2 for the second, 20 MHz. G3
  has the same pair. The radio stays on the first slot, so the daemon's
  request, which sets byte 2, does nothing. Setting byte 1 to 5 stops all
  four receivers. `n3_ab_keep2` stops tunes from taking. `n3_ab_profile1`
  changes neither rate nor width. Do not repeat these.

  **Found on 18 December: the second slot does 20 MHz.** After a normal
  tune, let the search change to its second slot once and hold it there.
  The stream then runs at 30.72 MS/s and is flat to ±9.6 MHz, with
  receivers 2 and 3 running. The [record](safety.md#n3-hdzero-continuous-receiver)
  has the measurement. The trial changed two words of the search routine
  through the add-on's register write and put them back after 0.7 s:
  - 0x73029da4, stock `f0f1fbb0`: the slot the search wants, from its tick
    counter. `bf002001` makes it the second slot.
  - 0x73029db0, held `7320e050`, stock `7320d040`: the set-up's search
    hold. The stock word lets the search change slot.
  Both words are checked before the change. The daemon's request for
  20 MHz already sets the second slot's code, and the tune writes the
  channel to both slots.

  In the tree since then, tested on the N3 without a transmitter: the
  daemon makes that change after the tune (`hdz_second_slot`), fixes the
  search gain at its first index, and asks the add-on for every second
  sample (`hdz_radio_pack2` in [radio_iqp.h](../mods/hdzero/n3/radio_iqp.h)).
  The decoder still gets 15.36 MS/s. Five 8 s runs had no ring overrun and
  no gap.

  Still to do, in order:
  1. Run it with the VTX on L4. A recording must show the Narrow signal
     from -7.9 to +6.9 MHz. Then check lock, EVM and pictures.
  2. Test the add-on as CI builds it. The trials used a laptop build with
     another compiler version.
  3. Control the gain. The first index suits a transmitter at bench
     distance; the third reads noise 34 dB higher and is what range needs.
  4. Dropping every second sample folds the noise from 7.68 to 9.6 MHz
     into the outer quarter of the band, 2.5 dB more there. A half-band
     filter in the add-on would remove that if the M7 has the time.
  5. The session cannot read which slot the radio is on. It infers a
     missed change from the epoch time. Find the search's state in RAM.

  How the radio's program was read, for the next question about it: the
  search routine and the scan words through the add-on's register read
  during a session (addresses from 0x73018000 and 0x71200000 up). The main
  program below 0x71200000 must not be read that way while the radio runs.
  Read it through the loader's console during set-up, `dw <address>
  <bytes>`, after the stock images are staged. The stock image files on
  the goggles cannot be read as they are.
- [ ] **Make the tune take.** After about half of the set-ups the radio
  ignores every tune request for 16 to more than 33 s, then takes the next
  one. On 18 December that cost three onboard starts 10, 7 and all 12
  requests; the last ended the session before any sample. When the first
  request takes, the first sample arrives about 31 s after the start.
  Tried on the bench without effect and removed again: setting 10 MHz and
  20 MHz again before each retry, and a tune to a channel 37 MHz away at
  10 MHz first. The loop in
  [s2_sdr_daemon.c](../mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c)
  (`hdz_live`) now retries 24 times, so a slow radio makes a slow start
  instead of a failed one. Still open: what the radio does in that time.
  Read its channel register between requests without tuning again, to see
  whether it takes the first request late or needs a new one. Test with
  `./tg dev n3-hdzero --live --bench --json`, which needs no VTX to show
  the tune attempts in `sdr-daemon.log`.
- [x] **Check the 0.5 MHz offset.** Measured: `carrier_hz` was -497.5 kHz.
  `out/n3/hdzero-540p60-test.cs16` rotated by that offset, packed with
  [pack.c](../mods/hdzero/n3/pack.c) and replayed on the N3
  (`./tg dev n3-hdzero narrow 15360000 <file.iqp>`) decoded as well as the
  centred card. The offset alone does not cost the pictures and the decoder
  needs no mixer for it. The test does not model the radio's own filters.
  If the band edge matters after all, upstream mixes only CS16 input, and
  G3 shifts in the radio.
- [x] **Measure the packet level.** The report counts packets per scale
  and gives `level`: the spread and the offset of the samples in 4-bit
  steps. With the VTX on L4 at bench distance the spread was 2.36 steps
  (test card: 3.29) and 89 % of the packets had scale 5 or 6. The level is
  good. Without a transmitter half of the packets carry a peak of 41 to 80
  counts, well below the signal.
- [ ] **Set the receive gain.** The HDZero session sends none, so the radio
  keeps DJI's value. At bench distance that gave an RMS of 128 counts
  against a floor of about 2.5, so nothing is needed there. Range is
  untested: the Analog receiver raises the gain after every tune and steps
  it down near overload.
- [x] **Keep the panel through short losses.** On 18 December the operator
  saw DJI's wallpaper and screensaver flash between the noisy pictures: the
  decoder gave the panel back after 250 ms without a fresh picture and at
  every gap. It now keeps the panel for the whole stream, holds the last
  picture for 1.5 s (`holdMs` in [targets.json](../contract/targets.json))
  as G3 does, and then draws G3's status screen. Checked on the N3 without
  a radio. Still open: the same with the VTX, the exit controls over the
  status screen, and a status screen during radio set-up, when the panel
  still shows DJI's wallpaper for most of a minute.
- [ ] **Explain the remaining pipe skips.** 161 packets in three gaps: the
  decoder had stopped for about 60 ms each time. The daemon now asks for
  up to four epochs, which covers such a stop, and logs the size it got.
  Still open: what stops the decoder. The sample threads are pinned, so a
  higher real-time priority on their core holds them. Check also whether
  the reader waits for the tracker while it searches without lock.
- [ ] **Shorten the start.** Each session reloads the radio through the
  Analog set-up script, whose fixed waits add up to about 13 s, and each
  exit reloads it again. Analog starts on the same script took 34 to 47 s.
  Tuning needed 10 and 7 requests in the two runs of 18 December, 3 s each
  after the second. G3 loads the same kind of images with 50 ms polls.
  Time the stages first: the logs carry no timestamps.
- [ ] **Verify standalone operation.** With the combined receiver running,
  disconnect USB. Press **Left → Mods → HDZero FPV → OK → OK** on N3.
  Verify motion beyond eight seconds and use **Back → OK → OK** to exit.
  Repeat while searching. Also start from the web, disconnect after the
  acknowledgement and exit on N3. Verify DJI video and control each time.
  The CLI continuous diagnostic still needs USB and stops with Ctrl+C.
- [ ] **Bring up the N3 DSP receiver.** The host reference test runs the
  Narrow Q15 path on synthetic IQ44, using batches of 16 symbols that fit
  the N3 slot. Check the device sample clock and the 15.36 to 17 MS/s
  conversion before attempting hardware decoding. On the same 384 IQ44
  test packets the host Q15 path submitted 11 pictures, or 10 with a
  16-symbol batch removed. The first frame differed from CPU by 1.05
  levels on average across NV12 bytes. Verify symbol timing,
  recovery and the panel on the device before exposing a DSP setting.
- [ ] **Verify recovery.** Seen after every bench session, also when the
  reader went away during setup or mid-stream: FIFO and SHM3 presenter
  released and two fresh DJI status readings on the original channel.
  Still open: the DJI wallpaper, DJI video and control, loss of signal and
  its return, and a busy presenter on hardware. Stop testing on a failed
  restore or thermal warning.
- [ ] **Measure performance.** Without a signal the input duration equals
  wall time and there are no gaps. Repeat with lock, where the decoder does
  more work, and check that stale frames disappear on loss. Measure
  glass-to-glass latency separately with the same camera and timing target
  on G3 and N3. Published frames alone cannot measure display latency.
- [ ] **Integrate after verification.** Match G3's channel picker, RF Band,
  source switching, web status, recording availability and exit behaviour.
  Keep unsupported modes unavailable. 540p90 Wide requires a wider source
  or earlier demodulation.

## Where to diagnose a failure

| Symptom | First check |
|---|---|
| Receiver refused | [CLI readiness and restore](../host/cli/src/n3hdzero.ts), [target contract](../contract/targets.json) and matching build capability. |
| No packets | [Daemon](../mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c) owns tuning and USB. Its `hdzero:` lines in `sdr-daemon.log` name the stage that ended the session and each tune attempt. Check FIFO ownership, idle worker and reader readiness. |
| Packets but no lock | [Radio producer](../mods/analog/n3/analog-n3/sdr/s2_ap_hook.c) and [IQP layout](../mods/hdzero/n3/radio_iqp.h). Verify ANT2, eight-byte stride, DC level, actual sample clock and clipping at ring wrap. The decoder's report gives `carrier_hz` (the offset the tracker found), `snr_db` and `shift` (the packets' scale). |
| Frequent resets | The CLI error counts packets, gaps and resets and ends with the decoder's own message. The daemon logs the radio's gap causes per session (control rewritten, ring lap, receiver paused, ring overrun), the packets a full pipe cost and the result of a refused pipe write. Each 8 KiB packet carries 8,176 pairs. The decoder discards partial pictures across sequence gaps. Its `thread_ms` gives each thread's time on a CPU and its time waiting for one: a wait near the run time means the decoder was kept off the cores. |
| Lock but no motion | Compare [decoder](../mods/hdzero/n3/decode.c) and [display](../mods/hdzero/n3/display.h) counters with the [synthetic test](../mods/hdzero/test/n3.test.ts). |
