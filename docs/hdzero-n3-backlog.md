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

**Next build, this tree, tested on N3 without a radio.** A paced
synthetic signal reproduced the gaps on the bench: at nice -15 each sample
thread waited for a CPU about as long as it ran. The sample threads now
run SCHED_FIFO 2 on G3's cores within the Analog decoder's CPU budget, and
the daemon asks for a two-epoch pipe. The same signal then ran 60 s
without a gap, at about 47 pictures a second. See the
[bench record](safety.md#n3-hdzero-continuous-receiver). The next live run
decides: compare gaps, resets, pipe skips, `thread_ms` and the EVM with the
run above. A continuous lock at the -10 dB EVM of that run can still give
a poor picture; check pilot lock and noise before changing acquisition
thresholds.

## What works

| Where | Evidence | Still open |
|---|---|---|
| G3, build 38460 | Operator confirmed video on L4 with CPU and RF Band set to Narrow. Earlier 540p90 Wide worked on CPU and DSP. | Check the new Auto fallback and the appearance of the Select Aircraft tile. |
| N3 display | The operator saw a moving synthetic pattern and the DJI wallpaper on exit. The eight-second replay submitted 235 pictures. | Sustained camera motion. |
| N3 recorded radio | A contiguous 4.67 ms region of one L4 capture yielded Narrow prefix and pilot lock with a shorter acquisition window. No complete frame. | Never concatenate snapshots. |
| N3 live stream | Four runs without a VTX each carried 8.00 s of samples without gaps and returned to the original DJI channel. With the VTX on L4, video was intermittent or absent. Without the radio the next build decoded a paced test signal for 60 s without a gap. | The next build with the radio and a VTX, stable pictures, stop controls and USB-free operation. |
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
- [ ] **Test the scheduling build on N3.** The installed combined
  receiver is `81d834e`: the site bundle of `ebf5077` with a locally built
  `s2_sdr_daemon` and decoder. Replace only those two and their manifest
  entries, so the radio's files stay the ones already run on this N3, and
  keep the installed bundle for the way back. Build the local USB test
  decoder with `./tg dev n3-hdzero` and keep USB connected.
  With the VTX on L4 Narrow, run
  `./tg dev n3-hdzero --live --bench --json`, or start from the goggles
  and read the decoder's report in `sdr-daemon.log`. The
  receiver interrupts DJI video and control. Allow up to 105 s for
  setup, eight seconds of samples and 60 s for the restore check.
  Move a target across the camera. Confirm motion with the operator and
  record mode, lock, `picture_fresh`, frames, published frames, resets,
  dropped frames, pipe skips and `thread_ms`. A fresh picture at exit
  cannot establish smooth motion across the whole session.
  Keep raw captures, identifiers and private logs out of Git.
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
| Packets but no lock | [Radio producer](../mods/analog/n3/analog-n3/sdr/s2_ap_hook.c) and [IQP layout](../mods/hdzero/n3/radio_iqp.h). Verify ANT2, eight-byte stride, DC level, actual sample clock and clipping at ring wrap. |
| Frequent resets | The CLI error counts packets, gaps and resets and ends with the decoder's own message. The daemon logs the radio's gap causes per session (control rewritten, ring lap, receiver paused, ring overrun), the packets a full pipe cost and the result of a refused pipe write. Each 8 KiB packet carries 8,176 pairs. The decoder discards partial pictures across sequence gaps. Its `thread_ms` gives each thread's time on a CPU and its time waiting for one: a wait near the run time means the decoder was kept off the cores. |
| Lock but no motion | Compare [decoder](../mods/hdzero/n3/decode.c) and [display](../mods/hdzero/n3/display.h) counters with the [synthetic test](../mods/hdzero/test/n3.test.ts). |
