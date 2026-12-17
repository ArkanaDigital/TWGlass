# HDZero FPV for TWGlass

**Alpha, bench only.** This optional receiver targets DJI Goggles 3 (`zv902`) on
firmware `01.00.1600`, build `38460`. [RAM bench tests](../../docs/safety.md#hdzero-fpv-on-goggles-3)
confirmed CPU and DSP reception at 540p90 on L4. We also confirmed 540p60
Narrow on the installed CPU receiver. The first supported Lowband channel
is L4 (5473 MHz). L1 through L3 are below the receiver range. Keep aircraft
disarmed. Scanning and viewing interrupt the DJI video and control links.

## Build

From the TWGlass root, with pnpm dependencies and the Android NDK installed,
choose one build. Each includes the core modules and only the optional mods named.

```sh
TG_VERSION_SUFFIX=hdzero-alpha ./tg dev build --only=hdzero
TG_VERSION_SUFFIX=analog-hdzero-alpha ./tg dev build --only=analog,hdzero
```

To preview the ZIP locally, substitute its path in this command.

```sh
VITE_TG_SOURCE=preview VITE_TG_DEV=1 ./tg web --bundle=out/twglass-0.3.0-hdzero-alpha.zip
```

Enable **Developer mode** to see alpha mods and explicitly select **HDZero FPV**.
For a bench session use **Just try it (until restart)** and leave boot start off.
Other installed mods are hidden during a RAM session unless selected in this bundle.
The standard build excludes HDZero. A full `--experimental` build includes
all alpha mods and currently exceeds TWGlass's 3 MiB code budget.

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

## Recording

With a microSD card installed and live video on screen, push **Up**, then
**Right** twice from Band. Press **OK** on **REC → Start**. Check for the
red dot and timer. Use the same keys to select **REC → Stop** and wait for
the indicator to clear before removing the card. Exiting HDZero also requests
a stop for a clip it started. The goggles record their screen, including
visible overlays, to a MOV file in DCIM. The file uses DJI's recorder timing.

## Picture timing

The decoder keeps one complete frame pending while another is being decoded.
New arrivals replace only the pending frame. Two threads share macroblock rows
and finish both NV12 planes before drawing the OSD and submitting the picture.
The log reports two-second averages in microseconds for the frames submitted
in that window (`pic_n`). Add `wait_us`, `idct_us` (including the OSD),
`scale_us` and `push_us` for the time from complete frame to display submission.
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

N3 IQP takes an uninterrupted 15.36 MS/s Narrow stream from one antenna.
Each little-endian `iqp_frame_hdr` from the pinned receiver is followed by
exactly `n` IQ44 bytes, with signed I in the high nibble and Q in the low
nibble. The shift may change per packet. A pause, lost samples, a sequence
gap or a different antenna ends a file replay. During streaming the decoder
discards the incomplete picture, resets synchronization and starts again at
the next complete packet. Separate snapshots cannot form a continuous stream.
[pack.c](n3/pack.c) produces bench input from a
continuous CS16 recording on a little-endian host. Build it with the pinned
receiver's `view/` directory on the include path.

Use `-` as the input name to feed IQP over USB. The decoder consumes stdin
once, without staging samples on the N3. A stream ends at EOF or after
eight seconds. A stall of 250 ms aborts the run. Stream `decode_ms` includes
input waits. With `--panel` each complete frame goes straight to the idle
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
This replaces the shared receiver. The decoder runs only on request over USB.
To switch back, clear the checkbox and choose **Keep Analog only**.

With the receiver running in DJI mode and the aircraft disarmed, **Test HDZero
for 8 seconds** runs CPU demodulation on L4 at 540p60 Narrow. It interrupts
DJI video and control. Leave USB connected until the app verifies the original
channel and DJI mode. Pictures from a live transmitter on N3 remain unverified.
The N3 Analog DSP program handles FM. It cannot demodulate HDZero. Replaying
recorded Sparrow2 symbols does not run a DSP on the N3.

With the NDK and ARM embedded GCC available, build both sides offline with
`./tg dev n3-hdzero --receiver`. This produces the decoder and a separate
N3 bench receiver in `out/n3/hdzero-receiver/`. It does not contact the goggles.
`./tg install --bundle=out/n3/hdzero-receiver` installs that receiver and
`./tg install` returns to the standard one. Both keep boot start and settings.

On a verified bench receiver, `./tg dev n3-hdzero --live --bench --json`
requests eight seconds of Narrow on L4 (5473 MHz). This interrupts DJI
video and control. The operator must confirm the aircraft is disarmed.
The command refuses a normal receiver and requires an idle DJI session,
no recording, a known previous channel, and neither a presenter file nor a
stream FIFO left on the goggles. Verify DJI operation afterwards.

A stream reports complete `packets`, `gaps` and `resets` alongside frame
counts and the last acquisition scores (`cp` and `pilots`). The live CLI
requires eight seconds of elapsed time and input samples within the 250 ms
idle allowance. It also checks final lock and a picture submitted to the
presenter within the last 250 ms (`picture_fresh`). This permits recovery
after a brief loss. Inspect the frame and reset counts for continuity.
After a broken stream the report retains counts from before the failure.
The daemon writes
one `hdzero:` line per stage to `/data/local/tmp/odji/sdr-daemon.log`.

## Sources and checks

The [DSP branch](https://github.com/0x796935/tinkerglass-mod-hdzero/tree/sparrow2-rxdfe-dsp)
includes the [CPU baseline](https://github.com/0x796935/tinkerglass-mod-hdzero/tree/607810f358017667fe98b7027d370677bf1271b8).
TWGlass pins [2fe579a](https://github.com/0x796935/tinkerglass-mod-hdzero/tree/2fe579a2b441f63706706b657ecc95fc0a518a08).
The [build helper](../../host/cli/src/hdzero.ts) downloads that archive on the first
HDZero build, verifies SHA-256 on every use, and caches it in `~/.cache/twglass/`.
It stages the decoder, receive code and DSP assets in the temporary build tree,
applies the CP startup and symbol tracking fixes, then overlays this directory.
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
