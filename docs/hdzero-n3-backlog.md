# HDZero on Goggles N3 · bench handover

Updated 2026-12-17. Start with [AGENTS.md](../AGENTS.md) and the
[hardware evidence](safety.md#n3-hdzero-file-decoder).

**Next milestone** — show motion from the operator's own HDZero Freestyle V2
on an N3, then return to DJI on the original channel. Use **540p60 Narrow**
and **5473 MHz**. HDZero calls it **L4**, the N3 Analog chart calls it **D4**.
The test is limited to firmware 01.00.0900, build 29024.

## What works

| Where | Evidence | Still open |
|---|---|---|
| G3, build 38460 | Operator confirmed video on L4 with CPU and RF Band set to Narrow. Earlier 540p90 Wide worked on CPU and DSP. | Check the new Auto fallback and the appearance of the Select Aircraft tile. |
| N3 display | The operator saw a moving synthetic pattern and the DJI wallpaper on exit. The eight-second replay submitted 235 pictures. | Live camera input and sustained delivery. |
| N3 recorded radio | A contiguous 4.67 ms region of one L4 capture yielded Narrow prefix and pilot lock with a shorter acquisition window. No complete frame. | A continuous radio stream. Never concatenate snapshots. |
| Linux host | The IQ44 feeder sent 384 packets with a deliberate sequence gap. The decoder reset once and submitted 11 synthetic 540p60 pictures. | The physical radio, USB path and panel together. |

The G3 currently runs the tile build with CPU/Narrow. Commit `1ea61f0`
also changes CPU Auto to try the other bandwidth after three seconds
without lock or a new picture. That change has host coverage only.
**Mods → HDZero FPV → RF Band** controls receiver bandwidth. Reopen the
channel picker after changing it. The Quick Bar changes the channel group
and number. G3 HDZero remains opt-in and absent from the standard public
bundle. See [G3 build instructions](../mods/hdzero/README.md#build).

## Reproduce the N3 work offline

Commit `fc44ab1` adds an opt-in receiver. Use a Linux build host with the
Android NDK, ARM embedded GCC, Node and the workspace dependencies.

```sh
./tg dev n3-hdzero --receiver --json
pnpm typecheck
pnpm exec tsx --test host/cli/test/hdzero.test.ts mods/hdzero/test/n3*.test.ts
```

The build produces `out/n3/hdzero-decode` and
`out/n3/hdzero-receiver/manifest.json`. It does not install anything.
Only `s2_ap_hook_cp.bin` and `s2_sdr_daemon` differed from the 34-file
standard receiver in the bench comparison. The radio binary was 23,597
bytes against the 24,576-byte build limit. The normal website still
builds the standard N3 Analog receiver.

For the optional end-to-end test, set `HDZ_TEST_540P60` to a generated
15.36 MS/s little-endian CS16 Narrow test card lasting at least 205 ms.
A local example is `out/n3/hdzero-540p60-test.cs16`. The file and compiled
binaries are outside Git. The test needs the pinned receiver archive in
the build cache. See [the generator and timing notes](safety.md#n3-hdzero-file-decoder).

## Work in order

- [ ] **Prepare a reversible receiver test.** The connected N3 last ran
  the standard Analog daemon. A decoder-only update cannot provide live
  I/Q. Verify how to run a matching pair of bench radio and daemon builds
  on this N3 with an approved rollback path. Keep the stock files, boot
  mode, existing settings and Analog receiver recoverable. Follow the
  repository restrictions on system and vendor storage. Do not replace a
  running binary. No bench receiver has been installed on N3.
- [ ] **Check the receiver before tuning.** Confirm a single idle N3 on
  the tested firmware, no O4 aircraft link, no recording, free presenter,
  original channel recorded and `hdz_iqp=1` in daemon status. The usual
  build lacks the marker and the CLI should refuse it. The armed field
  always reads zero. Have the operator verify disarm and bench cooling.
- [ ] **Run one short test** once the receiver is ready. With the VTX
  on L4 Narrow, run `./tg dev n3-hdzero --live --bench --json`. The
  receiver interrupts DJI video and control. Allow up to 105 s for
  setup, eight seconds of samples and 60 s for the restore check.
  Move a target across the camera. Confirm motion with the operator and
  record mode, lock, frames, published frames, resets and dropped frames.
  Keep raw captures, identifiers and private logs out of Git.
- [ ] **Verify recovery.** Confirm release of the FIFO and SHM3 presenter,
  two fresh DJI status readings on the original channel, and the DJI
  wallpaper. Verify DJI video and control before relying on them.
  Test loss of signal, return, reader cancellation and a busy presenter
  separately. Stop testing on a failed restore or thermal warning.
- [ ] **Measure performance.** Compare continuous input duration with wall
  time, count gaps, and check that stale frames disappear on loss. Measure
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
| No packets | [Daemon](../mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c) owns tuning and USB. Check FIFO ownership, idle worker and reader readiness. |
| Packets but no lock | [Radio producer](../mods/analog/n3/analog-n3/sdr/s2_ap_hook.c) and [IQP layout](../mods/hdzero/n3/radio_iqp.h). Verify ANT2, eight-byte stride, DC level, actual sample clock and clipping at ring wrap. |
| Frequent resets | Check for a late DMA read, USB stalls or FIFO backpressure. Each 8 KiB packet carries 8,176 pairs. The decoder discards partial pictures across sequence gaps. |
| Lock but no motion | Compare [decoder](../mods/hdzero/n3/decode.c) and [display](../mods/hdzero/n3/display.h) counters with the [synthetic test](../mods/hdzero/test/n3.test.ts). |
