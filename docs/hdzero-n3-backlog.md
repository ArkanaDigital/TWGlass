# HDZero on Goggles N3 · where it stands and what is open

Updated 2026-12-25.
Start with [AGENTS.md](../AGENTS.md). Every measurement quoted here is in
the [bench record](safety.md#n3-hdzero-continuous-receiver).

This is receive-only work on the owner's own goggles and transmitter:
HDZero Freestyle V2 VTX, **540p60 Narrow**, **5473 MHz**. HDZero calls the
channel **L4**, the N3 Analog chart calls it **D4**. Everything was
measured on one Goggles N3, firmware 01.00.0900, build 29024.

## Where it stands

On 25 December the N3 showed a camera from the air on its panel: **60 pictures
a second for 45 s, none torn**. The operator saw a few speckles now and then.
Their cause is found and fixed. That fix has shown a camera for half a minute
since, but **nobody has moved a hand fast before it yet**.

| Stage | State |
|---|---|
| Radio set-up and tune | Works. The first samples come about 3 s after the start. A channel changes in 7 to 18 ms, and samples come 35 ms later. |
| Receive bandwidth | Solved. The radio's second scan slot gives 20 MHz; the whole Narrow signal is in the samples. |
| Sample stream to the decoder | 8 bits, continuous: 514,000 packets in three sessions with one gap, at a start. The radio's task never found time to sleep, so it has little to spare. |
| Signal quality at the decoder | EVM -24.5 dB from the air, -23.1 dB with a hand moving fast before the camera. It was -15.8 dB on 18 December. |
| Pictures | All of them reach the panel. **Open** on the goggles: the last speckles. |
| Panel | The display's own video layer, without slices. It holds the last picture for 1.5 s, then shows a status screen. Beside it the signal card with the goggles' battery, in it the flight controller's OSD. |
| Power | The goggles stay on while the picture or the status screen is up. |
| Controls | Own quick bar with 17 channels, Search and Exit. Only L4 has been tried with a camera. |

## How N3 receives HDZero

The N3 has no HDZero receiver in its radio. The path is:

1. The Analog receiver's set-up script reloads the radio with our add-on
   ([s2_rf_switch.sh](../mods/analog/n3/analog-n3/sdr/s2_rf_switch.sh),
   [s2_ap_hook.c](../mods/analog/n3/analog-n3/sdr/s2_ap_hook.c)).
2. The daemon tunes, moves the radio's search to its second scan slot and
   asks for the HDZero stream (`hdz_live` in
   [s2_hdzero.h](../mods/analog/n3/analog-n3/sdr/s2_hdzero.h), `n3_scan_slot` in
   [s2_sdr_daemon.c](../mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c)).
3. The add-on packs every second sample of one antenna into 8+8-bit pairs,
   4,088 pairs a packet, 15.36 MS/s ([radio_iqp.h](../mods/hdzero/n3/radio_iqp.h)).
4. The daemon writes the packets to a pipe. The decoder, a child of the
   daemon, demodulates on the CPU ([decode.c](../mods/hdzero/n3/decode.c)). It
   removes the radio's offset ([offset.h](../mods/hdzero/n3/offset.h)), brings
   the samples to 17 MS/s ([resample8.h](../mods/hdzero/n3/resample8.h)) and
   levels each symbol ([level.h](../mods/hdzero/view/level.h)).
   The demodulator itself is the pinned G3 source in `third_party/`,
   patched at build time ([hdzero.ts](../host/cli/src/hdzero.ts)).
5. The viewer in DJI's UI process doubles each picture onto the display's
   video layer, below DJI's UI
   ([video_plane.h](../mods/analog/n3/analog-n3/mods/mods/sdr-view/video_plane.h)).

Nothing passes through FM demodulation. The Analog module is only the
code that runs the radio and reads raw samples on N3.

## Measured on 18 December, before the fixes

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

- [ ] **The last speckles.** Move a hand fast before the camera with the build
  that has the fix for the edges of the radio's 1 ms window. Recordings
  went from 36.7 wrong cells a picture to 1.4.
- [ ] **On battery.** Leave the picture or the status screen up for more than two
  minutes without USB. Before the fix the goggles were off after 100 s.
- [ ] **Channels and Search with a camera.** Both work without one. In a
  simulation a Wi-Fi transmitter within 2 m passed as a camera in 1 to 12 % of
  the looks at its channels. A threshold of 0.5 instead of 0.2 at reduced gain
  ended that; try it with a camera at 1 m. A near camera on L1 to L3, which the
  N3 cannot tune to, may be found on another channel.
- [ ] **Goggles taken off during a session.** The viewer gives up the video layer
  when the display returns no buffer for 60 pictures. Whether it does so while
  its panels are off is not known.
- [ ] **Longer sessions.** The longest was 50 s. Watch the temperature, `gaps`
  and `over_budget`: the sample threads used up their share of a core 588
  times in 45 s. The add-on's ring holds 2.13 ms at 30.72 MS/s and each of its
  watchdog yields costs up to 1 ms.
- [ ] **Latency.** Not measured from the camera to the eye. From the finished
  picture to the display's queue it is 2.2 to 2.4 ms.
- [ ] **Second antenna.** The stream carries one of the two.
- [ ] **Filter before dropping samples.** Dropping every second sample folds
  the noise from 7.68 to 9.6 MHz into the outer quarter of the band,
  2.5 dB more there. A half-band filter in the add-on would remove it if
  the radio's processor has the time.
- [ ] **Verify standalone operation.** With the receiver running, disconnect
  USB. Press **Left → Mods → HDZero FPV → OK → OK** on N3 and use
  **Back → OK → OK** to exit, also over the status screen. Verify DJI
  video and control each time.
- [ ] **Verify recovery.** The radio and DJI's screen return after every session.
  Still open: DJI video and control with an aircraft, loss of signal and its
  return, a busy presenter.
- [ ] **Match the rest of G3.** RF Band and web status (DJI's recorder takes
  HDZero since 2026-12-30). Keep unsupported modes unavailable. Wide needs more than this path gives.
- [ ] **Demodulate in the radio.** G3's other receiver does, and the host
  reference for it runs on N3 packets
  ([n3-s2-ref.test.ts](../mods/hdzero/test/n3-s2-ref.test.ts)). It would
  take the work off the goggles' CPU and off USB.

## Also wanted: music and films

The Music mod was written for the Goggles 3. For the N3:

- [x] Sound: USB-C headphones path (device-tested 2026-12-26; see [safety](safety.md#n3-analog-receiver)).
  Bluetooth is not available on N3 firmware 01.00.0900: no `bluetoothd`, `libsbc`, HCI adapter
  or `/dev/ttyBT0` was found on the unit; the N3 program reports it unavailable.
- [x] Films: the video decoder and the display's video layer (device-tested 2026-12-26: H.264 pictures on plane 4, MP3 and AAC sound; see [safety](safety.md#n3-analog-receiver))
- [x] Player, songs and film list in the N3's menu (opened there by the owner, 2026-12-26)
- [ ] The new way of drawing them on the goggles: looked at through the mirror on 2026-12-26. What is
  still to look at and to measure is listed in [safety](safety.md#n3-analog-receiver) under "Not yet on the goggles"
- [ ] A long film in 1920 × 1080, and one at 60 pictures/s
- [ ] Films from a phone: the N3 has no Wi-Fi (no `wlan0`), so not the way the Goggles 3 do it
- [ ] Screen Cast ([draft](https://github.com/ArkanaDigital/TWGlass/pull/12))

## Done

- **Decoder scheduling.** At nice -15 each sample thread waited for a CPU
  about as long as it ran, the pipe overflowed and every gap cost the
  lock. The sample threads now run SCHED_FIFO 2 on fixed cores within the
  Analog decoder's CPU budget.
- **20 MHz receive path.** The path the Analog set-up leaves passes 10 MHz
  of the 14.76 MHz signal. See the next section for how the second scan
  slot was found and how the session uses it.
- **Complete pictures** (24 December, off the goggles). A camera ends its
  pictures 53 or 876 cells early and the decoder refused all of those.
- **8-bit samples and a longer resampler** (24 December, off the goggles).
  4 bits and four taps left 3 to 7 % of a picture's cells wrong.
- **The add-on's size** (25 December). It may take 24,576 bytes. GCC 16.2 makes
  24,017 of them and CI's GCC 14.2.1 some 400 more, so the N3 build leaves out
  the console text and what only the Goggles 3's commands use.
- **Gain** (24 December). The set-up fixes the search's second gain, which has
  the front amplifier on, and the Analog receiver's gain control follows the
  level with limits for OFDM.
- **Ignored tunes** (25 December). The search reads its channel only when it
  changes its slot or its gain. The set-up had stopped the timer of both.
- **Pictures that stopped** (25 December). DJI's kernel ended the decoder when
  the real-time threads of a core together ran for 950 ms of a second. They
  now share 60 ms of every 100 ms ([budget.h](../mods/hdzero/n3/budget.h)).
- **Speckles** (25 December). The radio's offset correction leaves a new offset
  every millisecond, its zero lay on two carriers of the picture, and a hand
  before the antenna changes the strength within milliseconds. The decoder
  removes the first and levels the last. The set-up moves the zero.
- **Slices in moving pictures** (25 December). Painting DJI's UI layer took
  15 ms a picture. The video layer takes 2.
- **Channel, Search and Exit** (25 December). HDZero has its own quick bar and
  keeps its channel for the next start.
- **Panel.** The picture thread keeps the panel for the whole stream, holds
  the last picture for 1.5 s as G3 does, then draws G3's status screen.
- **Pipe.** Up to four epochs.
- **Report.** The decoder reports per-thread CPU and wait times, carrier
  offset, SNR, sample level, packets per scale and status screens. See
  the [README](../mods/hdzero/README.md#n3-bench-replay).

## The radio's two scan slots

The radio's own program searches with two scan slots and changes between
them every 480 counts of its timer. Each slot has a channel and a
bandwidth code: 4 is 10 MHz at 15.36 MS/s, 5 is 20 MHz at 30.72 MS/s.
The stock values are 10 MHz on the first slot and 20 MHz on the second.
The Analog set-up keeps the search on the first slot. The search's timer
stays as it is: the search reads the channel only when it changes its slot or
its gain, and with the timer stopped it ignored new channels.

| Word | Address | Meaning |
|---|---|---|
| Bandwidth codes | 0x7125331c | byte 1 first slot, byte 2 second slot; stock `00050402` |
| Slot channels | 0x71253324, 0x71253328 | channel in the upper half, and in the lower half |
| Tuned channel | 0x71238dac | upper half |
| Slot the search wants | 0x73029da4 | stock `f0f1fbb0`; `bf002001` makes it the second slot |
| Gain the search wants | 0x73029d94 | stock `09122217`; `22012217` fixes the second of three |
| Search's timer | 0x73029db0 | stock `7320d040`; leave it |
| Slot in use | 0x7124c500 | second byte |
| Gain step in use | 0x7124c502 | byte; a wrong value makes the search set up again within 1 ms |
| Receiver tick counters | 0x520410b8 + 0x1000 per receiver | receivers 2 and 3 run, 0 and 1 do not |

A tune writes the channel for both slots and then a wrong gain step, so the
search takes the channel at its next step. `n3_scan_slot` changes the wanted
slot and waits until it is in use. All of it is in the radio's RAM and returns
with the radio's reset at the end of the session. The add-on then reads a
ring at 30.72 MS/s and sends every second sample. The Analog receiver uses
the same slot for its 20 MHz ([bench record](safety.md#n3-analog-receiver)).

Do not repeat these, they were tried between 18 and 25 December:

- Bandwidth code 5 on the first slot: all four receivers stop.
- The set-up script's `n3_ab_keep2`: no tune takes any more.
- Bandwidth code 4 on the second slot, then a change to that slot: the radio
  stops answering until the daemon resets it.
- An add-on that stops the running receive DMA to read the whole ring, then a
  change of bandwidth: the goggles hang and need a power cycle. The ring can
  only be read while it fills, or with the daemon's `capture`, which starts
  the DMA again.
- Reading the radio's main program below 0x71200000 through the add-on
  while the radio runs: the radio stops. The daemon's `readmem` refuses it.
- The search's timer stopped (`7320e050` at 0x73029db0): every tune is ignored
  after about half of the set-ups.
- A test that fills the goggles' memory. There is no swap, and the goggles
  freeze until a power cycle.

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
  their sizes and hashes in its `manifest.json`. Restart the goggles after
  several installs, as DJI's log program keeps growing. With a Goggles 3 on the
  same computer add `--serial=device:e3t_zv300`.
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
| No packets | The daemon's `hdzero:` lines name the stage that ended the session. Check FIFO ownership, idle worker and reader readiness. |
| The picture stops after a second or two | Look for `RT throttling` in the kernel's log, `/blackbox/system/kmsg.log`. It names the program that used a core for too long. |
| Speckles | Record the stream and replay it. `carrier_hz` reads about +67 kHz when the radio's zero lies on the empty carriers. |
| Packets but no lock | Record the stream and look at its spectrum: a Narrow signal runs from -7.9 to +6.9 MHz. The report gives `carrier_hz`, `snr_db`, `level` and `shift`. |
| Frequent resets | The daemon logs the radio's gap causes (control rewritten, ring lap, receiver paused, ring overrun) and the packets a full pipe cost. The report's `thread_ms` gives each thread's time on a CPU and waiting for one: a wait near the run time means the decoder was kept off the cores. |
| Lock but incomplete pictures | `partial` counts pictures more than a row short, so samples were lost: look at `gaps`. Compare `dropped` and `frames` with a replay of the [synthetic test](../mods/hdzero/test/n3.test.ts). |
| Lock but no motion | Compare [decoder](../mods/hdzero/n3/decode.c) and [display](../mods/hdzero/n3/display.h) counters. |

## Other models

The G3 build receives the same transmitter on L4 with the same decoder:
its own radio program gives it 20.48 MS/s, centred, with gain control.
G3 HDZero is opt-in in the beta picker. From the channel list, push
**Left** to select CPU or DSP and Auto, Wide or Narrow.
