# HDZero FPV for TWGlass

**Beta, bench only.** This optional receiver targets DJI Goggles 3 (`zv902`) on
firmware `01.00.1600`, build `38460`. [RAM bench tests](../../docs/safety.md#hdzero-fpv-on-goggles-3)
confirmed CPU and DSP reception at 540p90 on L4. We also confirmed 540p60
Narrow on the installed CPU receiver. The first supported Lowband channel
is L4 (5473 MHz). L1 through L3 are below the receiver range. Keep aircraft
disarmed. Scanning and viewing interrupt the DJI video and control links.
For Goggles N3, see the separate [standalone bench receiver](#n3-live-receiver-bench-test).

## Build

From the TWGlass root, with pnpm dependencies and the Android NDK installed,
choose one build. Each includes the core modules and only the optional mods named.

```sh
TG_VERSION_SUFFIX=hdzero-beta ./tg dev build --only=hdzero
TG_VERSION_SUFFIX=analog-hdzero-beta ./tg dev build --only=analog,hdzero
```

To preview the ZIP locally, substitute its path in this command.

```sh
./tg web --bundle=out/twglass-0.3.0-hdzero-beta.zip
```

The standard beta includes **HDZero FPV**. Select it in **Choose your mods**.
For a bench session use **Just try it (until restart)** and leave boot start off.
Other installed mods are hidden during a RAM session unless selected in this bundle.
The complete G3 catalog exceeds the 3 MiB code budget. The installer stages
only the selected mods and core services.

## On the goggles

1. Exit Analog first. In **Mods → HDZero FPV**, choose **Receiver (CPU/DSP)** and **RF Band**.
   Use **Narrow** for 540p60 and **Wide** for 540p90. This sets the
   receiver bandwidth. Set the camera mode separately. CPU with Auto
   probes the channel and tries the other bandwidth after three seconds
   without lock or a new picture. Sparrow2 DSP needs **Wide** or
   **Narrow**, or a detection from **Search** in the current channel picker.
   A saved scan is for reference only. Reopen the channel picker after changing
   either setting. Use CPU for the cleaner picture. On our G3, **Sparrow2 DSP → Wide**
   reduced picture processing time on L4 at 540p90 but showed more speckles and
   dropped frames. See the [bench comparison](../../docs/safety.md#hdzero-030-picture-timing-and-dsp-startup).
2. Open **Apps → HDZero FPV** or **Select Aircraft → HDZERO**. Choose **Search**
   or push **Right** for the channel grid. From the list, push **Left** to edit
   the same receiver and band as in the web app. Move up or down to select a
   setting and left or right to change it. **OK** saves both changes for
   the next tune. **Back** cancels. Select a channel and press **OK**.
   A search uses the CPU receiver with either setting.
3. Push **Up** over live video for the quick bar. Move **Left/Right** between
   controls and **Up/Down** to change the channel group (such as L or R)
   or channel number. Press **OK** to tune
   or **Back** to cancel. **Exit HDZero** and **Search** each need a second
   **OK** within five seconds. The bar closes after ten seconds of inactivity.
4. **Back** cancels a search or exits live video when the bar is closed.
   Wait for O4 to restart and verify DJI video and control before using them.
   If either is missing, power-cycle the goggles and verify again.
   See [safety notes](../../docs/safety.md#hdzero-fpv-on-goggles-3).

Under **Mods → HDZero FPV → Picture shape**, **4:3** fills the panel height
with side margins, as in Analog. **16:9** fills the whole screen for a wide
camera and stretches a 4:3 image horizontally. **Native 2x** doubles 540p
pixels to 1440 × 1072. Larger modes use the 4:3 window for this setting.
Shape changes apply live. **Reception HUD**, **HUD position** and **HUD size**
control the antenna and channel display independently of the HDZero OSD.
The web panel shows link quality and decoded and submitted frame rates.
The goggles do not go to sleep while HDZero is open, with a signal or without.
Switch them off after flying.

## Recording

With a microSD card installed and live video on screen, push **Up**, then
**Right** twice from Band. Press **OK** on **REC → Start**. Check for the
red dot and timer. Use the same keys to select **REC → Stop** and wait for
the indicator to clear before removing the card. Exiting HDZero also requests
a stop for a clip it started. The goggles record their screen, including
visible overlays, to a MOV file in DCIM. The file uses DJI's recorder timing.

## Picture timing

The decoder starts on a frame while its later rows are still arriving, eight
macroblock rows at a time. The picture is the same as from a complete frame, and
it is shown only once the frame is complete. A frame that arrives while another
is being decoded waits, and a newer one replaces it. A frame that never
completes is dropped. Two threads share the macroblock rows and then the
scaling, and both NV12 planes are finished before the picture is submitted.
The log reports two-second averages in microseconds for the frames submitted
in that window (`pic_n`). Add `wait_us`, `idct_us` (including the OSD),
`scale_us` and `push_us` for the time from complete frame to display submission.
Work done before the frame is complete is not in them.
This excludes camera exposure, reception, demodulation and panel scanout.

The CPU path processes radio samples on the goggles' ARM cores. The DSP path
runs demodulation on the Sparrow2 CEVA-XC hardware and leaves video decoding
and OSD rendering on the ARM cores. The stock
aircraft menu entry is optional at runtime. Apps remains the entry point if the
menu layout cannot be matched. See the HDZero log on Home for viewer diagnostics
and `./tg logs --mod=hdzero` for preload messages.

## N3 bench replay

The N3 target is a separate ARM64 tool for recorded samples, outside the
installable G3 bundle. Build with the Android NDK. For replay, connect an
already authorized N3 on firmware 01.00.0900, build 29024, via ADB.
Keep the aircraft off and the goggles on the bench.

```sh
./tg dev n3-hdzero
./tg dev n3-hdzero narrow 15360000 sample.cs16 first.nv12 --json
./tg dev n3-hdzero narrow 15360000 sample.iqp --json
./tg dev n3-hdzero narrow 15360000 - --json < sample.iqp
./tg dev n3-hdzero wide 27000000 sample.s2sym --json
./tg dev n3-hdzero narrow 17000000 - --symbols < narrow.s2sym
./tg dev n3-hdzero wide 27000000 - --symbols < wide.s2sym
./tg dev n3-hdzero narrow 15360000 burst.cs16 --probe
./tg dev n3-hdzero wide 15360000 burst.cs16 --probe
./tg dev n3-hdzero narrow 15360000 sample.cs16 --panel
```

With no arguments the command builds `out/n3/hdzero-decode`. Replay uses
that executable and a regular input file up to 64 MiB. CS16 means
little-endian signed 16-bit interleaved I/Q. S2SYM is a sequence of
480-byte Sparrow2 symbol packets at the native 17 or 27 MS/s rate. The
optional preview contains the first picture as NV12 at the reported
dimensions. Use a new filename. The command removes its temporary
directory after replay. A disconnected USB cable can interrupt cleanup.

N3 IQP takes an uninterrupted 15.36 MS/s Narrow stream from one antenna, in
packets of 8 KiB: the little-endian `iqp_frame_hdr` of the pinned receiver,
then 4,088 pairs of signed 8-bit I and Q ([radio_iqp.h](n3/radio_iqp.h)).
The shift may change per packet. A pause, lost samples, a sequence gap or a
different antenna ends a file replay. During streaming the decoder discards
the incomplete picture, resets synchronization and starts again at the next
complete packet. Separate snapshots cannot form a continuous stream.
For live IQP with the panel enabled, a picture worker runs the NV12 decoder
and submits frames to SHM3. While it draws, only the newest complete frame
waits. A gap cancels pending work. The worker keeps the panel for the whole
stream. It starts on a status screen. If IQ continues without a fresh
picture, the last one stays for 1.5 s as on G3, then the status screen
replaces it and the tracker keeps processing samples. `notices` counts the
status screens, the first included.
[pack.c](n3/pack.c) packs a continuous 15.36 MS/s CS16 recording as the radio
does, on a little-endian host.

Use `-` to feed IQP over USB or `- --symbols` for S2SYM. This tests the
decoder with supplied symbols. For S2SYM the frontend fills in nominal
prefix and pilot values. Count the packets and pictures to check this path.
The N3 radio has no HDZero DSP source yet.
The decoder consumes stdin once, without staging samples on the N3.
An input stall of 250 ms aborts the run. Stream `decode_ms` includes
input waits. `cpu_ms` is the decoder's CPU time. `thread_ms` gives for
each thread the milliseconds it ran and the milliseconds it waited for a
CPU. A wait near the run time means the decoder was kept off the cores,
not that it needs more of them. In a live session the four sample threads
run SCHED_FIFO 2 and the picture thread stays at nice -15: short of CPU, the
N3 shows fewer pictures instead of losing samples. DJI's kernel ends programs
whose real-time threads fill a core, so the sample threads of a core share
60 ms of every 100 ms ([budget.h](n3/budget.h)). `over_budget` counts how
often one of them finished such a window at nice -15. `shift` counts
the radio's packets per scale 0 to 8: a packet's largest raw sample was at
most `127 << scale`. `level` gives the spread and the offset of the samples
in 8-bit steps, from one packet in 128; the synthetic test card reads 27.18
and 1.50. `carrier_hz` and `snr_db` are the tracker's carrier offset and
signal-to-noise ratio at the end of the run. With `--panel` each complete frame goes straight to the idle
presenter, without replay or artificial pacing. The normal N3 Analog build
does not advertise a continuous IQ source.

`--probe` checks cyclic prefix timing on up to the first 16 ms of I/Q.
At 15.36 MS/s the Wide probe reports timing only. Even a high score
does not demonstrate a decoded frame. `--panel` checks the recording and
then replays the file in a loop for eight seconds through the installed TWGlass
N3 Analog presenter. Each pass starts with a fresh decoder lock. The
`frames`, `dropped` and `decode_ms` fields describe the first pass.
`published` counts pictures sent to the presenter across the replay loops.
It does not count panel refreshes or measure glass-to-glass latency.
Leave the receiver idle in DJI mode with no aircraft connected. Avoid
starting Analog or changing sources during the preview.

See the [N3 bench results](../../docs/safety.md#n3-hdzero-file-decoder)
for throughput and the limits of the current Analog radio path.

### N3 live receiver bench test

See [N3 HDZero handover and bench checklist](../../docs/hdzero-n3-backlog.md).
In the web app select **Goggles N3 → Connect → Mods**. Select **Include HDZero
with Analog FPV** and choose **Install Analog + HDZero** or **Add HDZero**.
This replaces the shared receiver. The combined build includes the decoder
inside the receiver executable and uses the same installer file list.
Finish the install and start the mods before unplugging USB. For the menu
to be available after a reboot, check **Start at power-on**.
To switch back, clear the checkbox and choose **Keep Analog only**.

**Bench only.** This interrupts DJI video and control. Verify disarm yourself
and provide airflow to the goggles and transmitter. One N3 has shown a camera on
L4 at 60 pictures a second for 45 s. Not tested: longer sessions, a camera on
any other channel, and DJI video and control with an aircraft afterwards.

1. Leave the N3 idle in DJI mode. Set the transmitter to **540p60 Narrow** on
   L4 to L8, R1 to R8, E1, F1, F2 or F4. The N3 tuner does not reach L1 to L3.
   The first start uses L4, later ones the last channel. Live reception uses
   the CPU. The Analog DSP handles FM.
2. From the DJI wallpaper, press **Left → Mods → HDZero FPV**. Press **OK**
   twice after checking disarm. The receiver runs until you exit or the
   stream fails. It has no computer or external USB dependency.
   **Start HDZero** in the web app sends the same request. Its acknowledgement
   confirms a session, not a picture. Check the goggles for moving video.
   The **HDZERO** row in DJI's **Switch Aircraft** menu starts it too,
   without the confirmation.
3. Press **Up** for the bar with **Exit HDZero**, **Search**, **Band** and
   **Channel**. **Left / Right** select, **Up / Down** change the band or the
   channel and **OK** tunes. **OK** twice on **Search** looks for a camera on
   all channels and stays on yours if there is none.
   Beside the picture stand channel, antenna, link quality, level and the
   goggles' battery, and in it the flight controller's OSD. The goggles stay on
   while HDZero is open, with a signal or without. Switch them off after flying.
4. Press **Back → OK → OK** on the goggles or choose **Stop HDZero** in the
   web app. A second **Back** cancels the dialog. Verify DJI video and control
   before relying on them.

**USB test** in the app and both CLI live diagnostics below still use a
temporary decoder. Keep USB connected until they finish checking the
original DJI channel.

With the NDK and ARM embedded GCC available, build both sides offline with
`./tg dev n3-hdzero --receiver`. This produces the decoder and a separate
N3 bench receiver in `out/n3/hdzero-receiver/`. It does not contact the goggles.
`./tg install --bundle=out/n3/hdzero-receiver` installs that receiver and
`./tg install` returns to the standard one. Both keep boot start and settings.

On a verified bench receiver, use one of these CLI commands.

```sh
./tg dev n3-hdzero --live --bench --continuous  # Ctrl+C to stop
./tg dev n3-hdzero --live --bench --json        # eight-second diagnostic
```

Both require an idle DJI session,
no recording, a known previous channel, and neither a presenter file nor a
stream FIFO left on the goggles. In continuous mode the receiver stops after
two seconds without progress. The decoder stops after 250 ms without input.
A picture older than 1.5 s gives way to the status screen even if samples
keep arriving.
Verify DJI video and control after the session.

A stream reports complete `packets`, `gaps` and `resets` alongside frame
counts and the last acquisition scores (`cp` and `pilots`). The frontend
counts rejected picture candidates in `dropped`. The decoder counts
pictures more than a row short, which it still shows, in `partial`, superseded
pending pictures in `replaced`
and stale IQ packets removed on restart in `discarded`. The short diagnostic
requires eight seconds of elapsed time and input samples within the 250 ms
idle allowance. It also checks final lock and a picture submitted to the
presenter within the last 250 ms (`picture_fresh`). This permits recovery
after a brief loss. Inspect the frame and reset counts for continuity.
After a broken stream the report retains counts from before the failure.
The daemon writes
one `hdzero:` line per stage to `/data/local/tmp/odji/sdr-daemon.log`.

To look at the samples themselves, [capture.c](n3/capture.c) records the
start of one eight-second stream on the goggles. It asks the receiver for
the stream as the test decoder does, so the same conditions apply. Build it
for the goggles with the NDK and run it in a private folder:
`./capture <stream FIFO> <command file> <packets> <out.iqp>`, with both
paths from the [target contract](../../contract/targets.json). Then
`node n3/spectrum.mjs <out.iqp> [bands] [samples per second]` prints the
level and the spectrum on the host. The rate defaults to 15.36 MS/s. Keep
recordings out of Git.

## Sources and checks

TWGlass includes the [unmodified source archive](../../third_party/tinkerglass-mod-hdzero-2fe579a2b441f63706706b657ecc95fc0a518a08.zip)
from the upstream `sparrow2-rxdfe-dsp` branch at revision `2fe579a`. The archive
includes the upstream license, notices and sources for both DSP assets.
The [build helper](../../host/cli/src/hdzero.ts) verifies SHA-256 before extraction.
It stages the decoder, receive code and DSP assets in the temporary build tree,
applies the CP startup, symbol tracking and [flight reception](../../docs/safety.md#hdzero-cpu-reception-an-aircraft-in-flight)
fixes, then overlays this directory.
The AP uses the M7 single-precision FPU and sends gain and antenna levels in
reserved packet fields. This keeps the 480-byte symbol format unchanged.
The viewer, launcher, UI integration and safety checks are maintained here.
The unfinished upstream L1C Lite mode is excluded.
See [NOTICE](NOTICE) and [third-party licenses](../../THIRD-PARTY-NOTICES).

The Linux tests cover the menu row, receiver settings, build and firmware selection,
O4 status checks and mutual exclusion with Analog. The upstream synthetic decoder
tests passed against [fpvDROID](https://github.com/Auburn/fpvDROID/tree/bb1a06afccedd6b8b5908754195d70ddf3c42217).
The two-antenna DSP simulation decoded 13 matching frames at 720p60 with zero
drops and 19 matching frames at 540p90 with two drops. Rebuilding both DSP
assets from the pinned source reproduced their bytes. These are offline checks.
