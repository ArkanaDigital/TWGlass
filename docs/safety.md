# Safety

## Goggles 3 temperature advisories

The console and analog HUD read new, complete records in the goggles' system log.
Sensor names and units follow [Tinkerglass PR #135](https://github.com/tinkerglass-org/tinkerglass/pull/135).
Each reader starts at the end of the log and takes at most 64 KiB per poll. The first
reading appears after the next report. Missing readings expire independently after
15 seconds. Log rotation clears the old file's readings. The console keeps uptime and
storage in the header until an advisory needs the space.

| Sensor | WARM (amber) | HOT (red) |
|---|---:|---:|
| CPU, radio or RF | 70 °C | 80 °C |
| Left or right display | 45 °C | 50 °C |
| Battery | 40 °C | 45 °C |

These are provisional TWGlass display thresholds. DJI's [published specifications](https://www.dji.com/goggles-3/specs)
describe operating and charging conditions. Internal sensor limits are unverified.
A level clears when the reading is more than 2 °C below its threshold. The highest
level takes precedence on the analog HUD, including when video sync is lost.
An absent or blue indicator cannot confirm safe operation. The display depends on log
availability and can lag. Follow DJI warnings. TWGlass adds no audio, fan control or
automatic shutdown. No sensor registers or diagnostic scripts are used.

Host tests cover simulated sensor records, stale and partial lines, alert transitions,
navigation and HUD placement. Live sensor values, update cadence, alert thresholds and
the new layout have not been tested on physical goggles.

## Open Avatar on Goggles N3

**Untested on hardware. Bench use only.** Both N3 receiver packages include
[Open Avatar Alpha](../mods/avatar) for firmware `01.00.0900`, build `29024`.
Keep the aircraft powered off. The N3 daemon reports `armed=0` even without
aircraft telemetry. It cannot confirm disarm. Check before confirming on the
goggles. Selecting the menu entry opens a local dialog with **Cancel** focused.
Installing, starting the mods or opening the dialog leaves the Avatar radio off.

Confirming stops O4 video and control, loads volatile receiver code and
transmits on 5.8 GHz. The VTX can store settings and bindings. Use only
frequencies and power permitted locally. The viewer requests a stop on
reported armed VTX telemetry or critical radio heat. Neither sample is
guaranteed to arrive. SoC temperature may be unavailable.

Hold **Back** to exit. The daemon keeps the receiver lock during recovery.
If stock USB enumeration cannot be verified, the daemon refuses further
switches. Power-cycle the goggles after a crash or failed restore. Check
O4 video and control before use. USB enumeration alone cannot confirm either.

Host simulations cover confirmation, binding, session shutdown, radio
exclusion, stale video and recovery errors. Radio operation, VTX binding,
hardware decoding, display latency, temperature and O4 recovery remain
unverified on N3.

## Open Avatar on Goggles 3

[Open Avatar](../mods/avatar) is an opt-in alpha for bench use on firmware
`01.00.1600`, build `38460`. Keep the aircraft disarmed. Installation adds a
menu entry. Starting a session stops O4 video and control, loads the receiver
into radio RAM and transmits a 5.8 GHz beacon. Commands can change persistent
VTX settings. FCC mode defaults to off. Check permitted channels and power
before use. Heat warnings do not stop transmission. The session temporarily
raises scheduling priorities for the UI, screen copy and fan control threads.
A forced exit can leave priorities raised. Power-cycle after a crash.

The preload checks the build before starting its hooks. A live UI lock
indicates recent idle or disarmed O4 status. An armed sample inhibits
takeover for ten seconds after link loss unless a disarmed link returns.
The supervisor holds the same lock as Analog and HDZero through receiver
restarts and O4 recovery. A boot marker lets the preload request recovery
after a crash. Hold **Back** for 1.5 seconds to exit and verify O4 video
and control before use.

Host tests cover targeting, menu dispatch, stale and armed status, lock
inheritance and a simulated restore. Simulated input covers menu navigation,
binding confirmation and retry, an armed update during confirmation, video
loss before pairing completes, quick bar timeouts and stale video reports
in the web app. The menu and HUD were rendered on macOS with simulated
data. **Not yet validated on TWGlass
hardware** are the G3 menu, VTX binding, video, transmission, recording,
temperature warnings, coexistence and O4 recovery.

## HDZero FPV on Goggles 3

[HDZero FPV](../mods/hdzero) is an opt-in bench experiment for firmware
`01.00.1600` build `38460`. Keep aircraft disarmed. Both Search and live
view use the goggles' radio and interrupt O4 video and control. The HDZero
viewer and the Analog service share an exclusive lock. Avoid running standalone
radio tools during either session.

The HDZero launcher requires recent O4 status from the stock UI. It refuses
to switch while the motors are running and for ten seconds after losing an
armed aircraft. These checks depend on the goggles' telemetry. A forced stop
can interrupt O4 recovery. Verify video and control after exiting, and power-cycle
the goggles if recovery fails.

RAM sessions on one Goggles 3 (build `38460`) confirmed CPU / Auto reception
from an HDZero VTX on L4 (5473 MHz) at 540p90. The original viewer centered
the 720 × 536 picture at (600, 272). With HDZero 0.2.0, we opened the list,
channel grid and live quick bar, checked the HUD and switched picture shapes
on the same live feed. The goggles reported these video planes on the
1920 × 1080 panel.

| Picture shape | Video plane | Top left (x, y) |
| --- | --- | --- |
| 4:3 (default) | 1440 × 1080 | (240, 0) |
| 16:9 | 1920 × 1080 | (0, 0) |
| Native 2x | 1440 × 1072 | (240, 4) |

In 4:3 all 40 samples over about 78 seconds reported lock. The decoder
reported 90 frames/s and the viewer submitted about 72 frames/s. Newer
frames replaced intermediate frames before submission. The HUD showed a
left OLED warm warning at 46–47 °C during the bench session.

On 2026-12-17 the G3 running `0.3.0-hdzero-tile` with CPU and **RF Band →
Narrow** locked on L4 at 5473 MHz. The operator confirmed a live 540p60
picture. One receiver report showed 471 pictures decoded and 467 submitted
to the display. The installed Select Aircraft bitmap matched the package and
the menu reported adding the HDZERO row. Its appearance still needs visual
review. The later CPU Auto retry on the other bandwidth has host tests only.

### HDZero CPU reception under simulated interference

**Host replay only.** These changes still need a bench check on both G3 and
N3. The CPU receiver now gives faded pilots less weight, uses known pilot
signs to resolve phase reversals across a fade and updates the equalizer
every eight symbols. The approach follows the
[OpenOFDM receiver in fpvdangy/dji-g3-hdzero](https://github.com/fpvdangy/dji-g3-hdzero/tree/f0a3a9134e04165c61877ecd4f9db490dd71d53c/view).
The DSP demodulator is unchanged.

When VTX status is missing, the shared mode reader can mistake a 540p90
header for 1080p30 and stay in its initial 720p60 mode. TWGlass now uses the gap
between observed headers (284 or 285 symbols) to distinguish 540p90 after
the existing three startup votes. Explicit status still wins. On a clean
540p90 clip with status disabled, TWGlass recovered 19 complete frames.
Both previous receivers recovered zero. The 960x720p60 mode still needs status.

We counted full-length frame callbacks on the same 250 ms synthetic clips,
one fresh single-stream G3 CPU frontend per case. This excludes antenna
combining and video decoding. The 4-bit row is a separate set.

| Input | Cases | TWGlass `92e08dd` | OpenOFDM `f0a3a91` | TWGlass updated |
| --- | ---: | ---: | ---: | ---: |
| Wide 720p60 | 57 | 731 | 751 | 751 |
| Wide 540p90 | 57 | 940 | 1,039 | 1,104 |
| Narrow 540p60 | 57 | 695 | 752 | 751 |
| Total | 171 | 2,366 | 2,542 | 2,606 |
| 4-bit I and Q, all three modes | 36 | 381 | 511 | 569 |

All three ended locked on every primary clip. A full frame can still contain
errors. With a 7-sample echo rotating at 90 Hz on 540p90, the old and updated
receivers returned 10 and 19 frames. On average 62.0% and 14.3% of their
cells differed from the corresponding clean replay, respectively. OpenOFDM
returned no complete frame in that case. Under ARM64 emulation the same
case also gave 10, 19 and zero. No panel timing or live RF was measured.

The N3 CPU frontend with its shorter acquisition window returned 751
complete frames across the 57 Narrow cases, up from 696. The 12 additional
4-bit Narrow cases went from 138 to 168. This excludes the N3 radio,
packet transport, worker scheduling and display.

Replay used the [fpvDROID test transmitter](https://github.com/Auburn/fpvDROID/tree/bb1a06afccedd6b8b5908754195d70ddf3c42217)
at 27 MS/s Wide and 15.36 MS/s Narrow after host resampling. Each receiver
used eight averaging cycles and 8,192-sample CS16 blocks. For each mode we
tested a clean clip, 12 static echoes, 12 rotating echoes, 12 skips and 12
repeats of 6–1,900 samples, four outages of 0.5–30 ms and four noise levels.
Echo delays were 1, 3, 7, 13, 19 and 23 samples. Static echo gains were
0.65 and 0.95. Rotating echoes used gain 0.9 at 12 and 90 Hz with 8% RMS
noise (NumPy RandomState seed 21). The additional clips used delays of
2–23 samples, random phase, gain 0.55–1, rotation ±100 Hz and 4–19% RMS
noise (seed 146). Each I and Q value was rounded in steps of half the
standard deviation and clamped to the signed four-bit range.

Median process CPU time for clean clips rose by 5.8% (720p60), 6.1%
(540p90) and 8.5% (540p60) over the old receiver on one pinned x86-64 core
(Clang, `-O3 -ffast-math`, 21 interleaved runs after warmup). Measure
processing headroom on the goggles before drawing conclusions about latency.

### HDZero CPU reception: carrier and sample width

**Narrow validated on one Goggles 3 on 2026-12-24.** Firmware 01.00.1600,
engine CPU, one 540p60 camera on L4 in the same room. Each run was a few
seconds to a minute.

**Carrier.** The radio can shift its samples by 500 kHz. With the shift on,
the decoder found the camera 29 carriers (481 kHz) off centre. With it off
the camera sat 1 carrier (17 kHz) off. So the samples arrive centred, and
search, the Auto probe and live view on the CPU engine leave the shift off.
The picture did not change: a median EVM of -17.1 dB with the shift and
-16.4 dB without. The search covers ±44 carriers, which leaves 190 kHz
(32 ppm at 5.9 GHz) for the crystals even with a signal 500 kHz off. The
DSP engine still uses the shift. Nobody has checked its carrier.

**Sample width.** Narrow pictures had speckles at any signal strength. The
radio sent 4 bits of I and Q at 20.48 MS/s. We recorded the same camera
with 12 bits at 40 MS/s and sent it through the radio's packers offline:

| Samples | EVM | Wrong cells |
| --- | ---: | ---: |
| 16 bits | -26.2 dB | reference |
| 4 bits, 20.48 MS/s, one antenna | -18.8 to -15.0 dB | 1.0 to 10.4% |
| 6 bits, 27 MS/s, four antennas | -21.9 dB at worst | 0.002%, at most 0.019% |

The range for 4 bits is the packer's choice of level. The last row needs
the level 1.5 times the peak that the radio samples: one sample in 256
misses the true peak, and without the factor 0.1% of the cells were wrong.

Diversity in Narrow now uses the four-antenna path that Wide already had,
behind the radio's 20 MHz filters. On the goggles the EVM went from -17.5 dB
to between -22.9 and -24.2 dB within a minute, and the operator saw the
speckles go. After the first second of a 65 s run no sample was lost and the
decoder got 60 pictures a second. The panel showed 57 a second, as before:
3 a second were replaced while waiting. The viewer took 2.3 cores of CPU
time. We did not measure that for the old path.

**One antenna.** On this firmware the radio's own 27 MS/s never starts with
one antenna, in either band. Its second core alone loses 23% of the samples.
`Single (strongest)` therefore gets 4 bits at 30.72 MS/s in both bands. It
showed the camera at -16.7 dB, so its speckles remain.

Diversity and Single started and closed in Narrow and Wide without a lost
sample. Auto with Diversity tried Wide first, then found the camera in Narrow.
**Not validated:** reception in Wide, Search, and DJI video and control with
an aircraft after a session.

### HDZero CPU reception: an aircraft in flight

**In simulation only so far, 2026-12-25.** A session of four minutes with an
aircraft in flight on one Goggles 3 (firmware 01.00.1600, CPU, Narrow, Diversity,
one 540p60 camera on L4) with the build above gave 60 pictures a second. One
packet was skipped after the start, and 106 of 121 two-second windows had an EVM
of -22 dB or better. The goggles' own recording still showed bursts of speckles
at take-off and in fast turns, and six pictures that were wrong from some row to
the bottom. The log, the level on the recorded HUD and a simulation give three
causes:

- **Strength within milliseconds.** Reflections change the signal of a moving
  aircraft by several dB in a few milliseconds. The receiver averaged the level
  over 64 symbols (4 ms) and the channel over 32. Its 24 pilots now bring each
  symbol to unit strength, as on the N3 ([level.h](../mods/hdzero/view/level.h)),
  and the channel is averaged over 16 symbols and renewed with every fourth.
- **Symbols between those of the picture.** A transmitter puts other symbols into
  the picture, a camera usually after 45. The decoder tells them by where their
  points lie and leaves them out. In a deep fade it took symbols of the picture
  for such ones, and all that followed moved up. The line now lies between the
  two groups that recordings of a camera show.
- **Gain.** The level fell by 24 dB within two seconds of take-off and the gain
  followed in steps of 6 dB, 1.5 s apart. It now goes to the middle of its range
  in one step, at most five times a second ([agc.h](../mods/hdzero/view/agc.h)).

The test card through ten moving paths to four antennas and the radio's own
combining, at a signal-to-noise ratio of 25 dB. Each row is six courses of half
a second, and a picture has 186,930 cells:

| Speed | Direct path over the reflections | Wrong cells a picture, before | Now |
| ---: | ---: | ---: | ---: |
| 0 m/s | 0 dB | 54 | 10 |
| 5 m/s | 0 dB | 12,302 | 2,732 |
| 5 m/s | 6 dB | 398 | 3 |
| 10 m/s | 0 dB | 33,621 | 9,474 |
| 10 m/s | 3 dB | 15,519 | 1,356 |
| 10 m/s | 6 dB | 5,666 | 112 |
| 15 m/s | 6 dB | 12,703 | 957 |

So a fast aircraft without a direct path still has speckles. At 14 dB one that
stands still gets about a tenth more wrong cells than before (183 instead of
164), a moving one far fewer (1,287 instead of 8,336 at 10 m/s and 6 dB).

With the level of that flight, fast fades added and the radio's delay of 44 to
82 ms, the samples' peak stayed below 120 counts for 0.02 to 0.9 s of 132 s, not
3.5 to 8.0 s, with 39 changes of the gain instead of 33 (16 courses each).

On the goggles two recordings of half a second, the test card and a Wide signal,
gave as many pictures as before, with an EVM within 0.2 dB. The equalizer's thread
needed 0.26 to 0.31 s for the card instead of 0.22 to 0.23 s, the tracking thread
about as long as before. The installed build searched on L4 without a camera and
returned to DJI.

**Not validated:** a camera on the air with this build, in flight or on the
bench, and reception in Wide.

### HDZero 0.3.0 picture timing and DSP startup

The **Left** shortcut in the G3 channel list edits the same receiver and
band settings as the web app. The Linux popup test verified saving DSP and
Narrow together, reopening, cancelling and handling save failure. This
shortcut and DSP reception on Narrow have not been checked on the goggles.

We compared two RAM builds on the same G3 with L4, 540p90 Wide, CPU diversity,
OSD and 4:3 video at 1440 × 1080. Each row covers 20 consecutive two-second
windows after the first live report. Times are means weighted by submitted
frames. The original queue was instrumented with the same timers.

| CPU viewer | Wait | Decode and OSD | Scale and acquire | Submit | Total | Submitted per second |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Three-slot FIFO | 22.81 ms | 11.79 ms | 2.73 ms | 0.11 ms | 37.44 ms | 68.3 |
| Latest pending picture, two decoder threads | 3.91 ms | 9.60 ms | 2.43 ms | 0.17 ms | 16.11 ms | 79.0 |

Both windows received 3,601 complete frames. The viewer replaced 868 pending
frames in the first window and 440 in the second. Receiver and display skip
counters stayed flat during both samples. There were drops at startup.
The timers cover the complete-frame callback through display submission.
They exclude camera exposure, radio processing and panel scanout. The
glass-to-glass delay of the new build remains unmeasured.

On the initial DSP build the CP heartbeat was present, but L1C had not opened
the transmit side of the return channel. The loader had already started CP.
Skipping a second reset by the AP when the CP mailbox was ready restored the
handshake and the CEVA-XC booted. With software floating point the AP took
about 5.2 ms per 32 symbols against a 1.25 ms budget. With the M7 FPU enabled,
updated pilot rotation and corrected reacquisition, the diagnostic build
averaged about 1.10 ms with zero AP overruns in a 67 s run.

We repeated the timing comparison on one G3 with the same VTX position, L4
540p90 Wide, diversity and 4:3 video. Each row covers twenty consecutive
two-second windows after the first report. The receiver uses four antennas
on CPU and two on DSP. Times are weighted by submitted pictures.

| Engine | Wait | Decode and OSD | Scale and acquire | Submit | Total | Submitted per second |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| CPU | 3.607 ms | 9.221 ms | 2.340 ms | 0.178 ms | 15.346 ms | 81.0 |
| Sparrow2 DSP | 0.227 ms | 3.636 ms | 0.830 ms | 0.050 ms | 4.742 ms | 81.0 |

The CPU receiver rejected zero frames and the viewer replaced 359 pending
pictures. DSP rejected 298 and replaced none. Neither run reported queue
drops or display skips. DSP showed more visible speckles. CPU remains the
default. The 10.60 ms saving covers complete picture to display submission
only. A new glass-to-glass measurement is still needed.

The viewer has since changed and these tables describe the earlier build. It now
decodes a frame in strips while the rest of it arrives, on both engines, and two
threads share the scaling. Host tests compare every plane with the whole-frame
decoder and cover incomplete, repeated and replaced frames. A host simulation
at 90 frames/s with the CPU stage times above went from about 17.7 ms to 3 to 4 ms
between a complete frame and its submission and replaced no picture. The
simulation has no competing load. This build has **not run on the goggles**.

The final RAM build also carries gain and antenna peaks to the HUD. DSP
startup, loss of signal and exit were checked on the goggles. The updated
signal readings have only synthetic coverage. At the end the receiver was
off and configured for CPU / Auto. During an earlier no-signal CPU run a
stream restart failed and the radio logged a gain restore warning before
the O4 reset. Verify O4 video and control separately before use. Sustained
thermal behavior and O4 flight operation were not tested.

### HDZero screen recording

On the same G3 we used **REC → Start** and **REC → Stop** from the HDZero
quick bar during live CPU reception. The goggles showed a red dot and timer
and added one H.264 MOV to the microSD card. It decoded at 1920 × 1080 with
1,445 frames over 30.14 seconds of file time. Samples showed changing video
in the expected 1440 × 1080 area with dark side margins. Recording was
tested on the single decoder thread build before parallel decoding was added.
We did not measure recording overhead, playback clock accuracy or DSP recording.
Automatic stop on exit and protection of an existing recording were tested
with a simulated recorder only.

## Multi-device web preview

Only Goggles 3 uses the mod installer. The host checks model identity on the stock USB
handshake and on ADB setup, then rechecks it before staging a RAM or persistent installation.
Shared USB IDs alone cannot identify the model. An unexpected identity stops setup.

Goggles 3 now checks the packed length of each analog frame before decoding it or
playing it back. PC Display keeps the newest unencoded capture when USB falls behind
and stops on incomplete transfers. Host tests cover truncated recordings, the last
active row, phase correction, scaling, slow USB and disconnects during startup.
The [CPU measurements](../mods/analog/PERFORMANCE.md#host-comparison) use synthetic
input. These changes have not been tested on a physical Goggles 3.

The N3 adapter reads the [OpenN3Display shared frame format](https://github.com/nitinbngowda/OpenN3Display/blob/main/device/analog-sdr/sdr/sdr_shm3.h)
and uses its existing receiver command file. No third-party device executables are committed; the
N3 Analog receiver bundle is compiled from the vendored analog-n3 source by `./tg web`.
The app checks for advancing frames and reports the frequency read back after tuning.
Signal lock and antenna selection still need visual verification. A channel change interrupts video.
Keep aircraft disarmed. Exit analog on the goggles before relying on DJI video.

The G2 sender follows the [Goggles Bridge PC video protocol](https://github.com/Ammaar-Alam/goggles-bridge/blob/main/docs/PROTOCOL.md).
It checks the interface, product identity and simulator acknowledgement before sending H.264.
It rejects oversized frames and closes the link on short writes or lost heartbeats.
Where the browser reports new video frames, screen sharing skips unchanged refreshes.

Tests used simulated USB and receiver data. Chrome encoded the moving test pattern and a
synthetic screen share. Reassembled packets decoded to 1280 × 720. No physical N3 or G2
display, latency, RF performance, or new G3 identity check has been verified on hardware.
The historical G3 results below apply to their respective builds.

### Goggles 2 analog bench

The web app installs the [G2 receiver](../mods/analog/g2/README.md) and its
native Pigeon helpers/display mods over an authorized root-ADB session. It
checks both product IDs, Android build 19109, ARM64 ABI, API level and file
locking support. The build manifest, receiver and every helper are checked
against SHA-256 before publication or execution. The receiver must decode a
synthetic test signal at all three rates before publication. Install and
removal use locks; commands verify their files at execution. No system service,
boot entry, `/system` or `/vendor` partition is changed by the installer.

**Open console** uses the display session after the visual check. It takes
menu keys over USB and opens no radio input. The grid and quick bar preview
channels without retuning. Simulated scanner results stay in the standalone
demo. Unavailable readings appear as dashes. The drawer, HUD and stop
sequence have host coverage only. Physical checks remain on the
[G2 backlog](analog-g2-backlog.md).

**Native Pigeon radio.** The user supplies the public o-gs `TBIE-2020-02`
key; TWGlass does not embed or persist it. Before any write the app pulls the
unit's own `normal.img`, `cp.img`, `info.img` and checks their SHA-256 (and the
bootarea hash) against the one supported stock set, radio image 10.00.81.84 on
build 19109. Any other set is refused. Patched copies are built in the page
from those files: `normal.img` LRFS `setup_usb.sh` chooses its ADB branch;
`cp.img` gets the receive-only RTA7 IQ-ring hook, the widened 5.8 GHz Band 4
range and channel/search table values in RTOS/X164; `info.img` is repacked
plaintext. The patched files stay under `/data/local/tmp` and are pushed into
the radio only through volatile LK mode 0: `dji_sdrs_agent_service` is stopped,
GPIO0 is pulsed, the stock bootarea loads BootROM/LK, and the six `modem-*`
staging partitions are written with `modem-pub_key` deliberately omitted.
Forbidden partitions (`modem-pub_key`, `efuse`, `bootloader*`, `flyctrl*`,
`m7fw*`, `cmpu_kdr`) are refused in code and tests. No flash image, radio
image, bootloader, OTP, efuse or RPMB write is performed. Stock
`dji_sdrs_agent` restages the stock `/vendor` images on restore or power-cycle,
which is the recovery path after a forced tab close, cable loss or power loss.
The receive-only producer runs on the radio after LK; the frequency is pinned
in the patched image, so a channel change stops and reloads LK (about 30 s).
Runtime `CMD_SET_NF` is not relied on because OpenDJI measured X164 caching
its tuned channel in TCM. The advanced `lock-all-tables` extra slots remain
experimental.

**Display.** The default route starts `dji_glasses` with the vendored OpenDJI
MIT `libodji_loader.so`, `mod_display_hook.so` and `mod_sdr_view.so` (and the
`g2-fullscreen` flag) using `LD_PRELOAD`; an optional VIDEO0 route uses
`mod_g2_video0.so`. There is no boot service; Stop and Recovery restart stock
`dji_glasses`. The operator must pass the eight-second moving-bar **Test
display** and confirm both eyes plus return of the stock UI before live video.
The stock wallpaper can hide an alternate display layer. The viewport is an
NV12 browser preview plus the OSDR canvas; Stop waits for the receiver and
publishes black before closing. A lost connection is not confirmation.

Discovery also supports an existing Pigeon stream and a compatible platform
V4L2 SDR as a bench alternative; its explicit `--tune` restores the original
frequency on normal exit, and a failed restore is reported. That path does not
change the Pigeon channel or activate a stock transmitter. The command-line
OpenDJI compatibility mode still publishes canvas/status/command files and
does not stop an external producer.

**Host-tested only.** Linux tests used synthetic FM-S8, simulated USB, mock
tuner/display, synthetic IM*H containers and simulated LK/USB state. Browser
tests used a simulated ADB device. The [G2 backlog](analog-g2-backlog.md)
records the remaining physical-unit, visibility, live-video, recovery and
sustained-run checks.

### N3 decoder

With an Android NDK, `./tg web` builds a separate ARM64 decoder from the TWGlass FM/CVBS
code. On a Goggles N3, **Enable USB debugging** switches a stock unit to root ADB for the
session (see [N3 root ADB](#n3-root-adb-host-only)). **Connect** then
checks the model, incremental build, ABI and access to the SDR input without writing files.
The N3 connection adapts [OpenN3Display's compatibility check](https://github.com/nitinbngowda/OpenN3Display/blob/016d653b10208eb74a65771df4c1348b0698a79f/src/openn3display/compat.py).
After USB authorization, TWGlass waits up to four seconds for a read-only identity reply.
It checks both DJI version properties and falls back to the Android display ID when both
are empty. Conflicting or unsupported DJI versions stop setup. If no version is reported,
the page says so and still requires the N3 device ID, build `29024` and ARM64 ABI for the
decoder. The readiness check never retries a write or changes the USB mode.

**Install & test decoder** verifies the site's
SHA-256 digest and tests two synthetic inputs before publishing the file in temporary storage.
It has no boot entry. **Remove decoder** deletes only the verified copy for the current site build.
Keep USB connected throughout. An interrupted transfer can leave a temporary file.

Recording mode decodes the first 200 ms. Raw recordings use 15.36 MS/s signed interleaved
little-endian 16-bit I/Q (`.cs16`) or unsigned 8-bit phase in turns of 1/256 (`.phase8`).
[analog-n3 BBD1](https://github.com/TamairNV/analog-n3/blob/9c30240c25d56816880b861e708bebcf296d3dd3/sdr/cvbs/cvbs_replay.c)
captures (`.bbd`) contain signed FM-S8 samples without a sample rate. The browser checks
the header and sample length, skips the event table and transfers up to 3,072,000 samples
over USB. The N3 feeds the FM values directly to its line decoder and fills marked gaps
with zero. It tries 15.36 MS/s when enough data is available and 10.24 MS/s if the first
rate cannot lock or only the shorter window fits. The page displays one field.
TWGlass never saves the recording on the goggles.
The decoder and preview run without an OpenN3Display installation. The N3 build includes
an adaptation of the [OpenN3Display color converter](https://github.com/nitinbngowda/OpenN3Display/blob/016d653b10208eb74a65771df4c1348b0698a79f/device/analog-sdr/n3_analog_disp.c)
under its [MIT license](../host/web/static/OpenN3Display-MIT.txt). TWGlass sends unscaled
BT.601 NV12 fields to WebCodecs. Video payloads are 230,400 bytes for NTSC and 276,480 for
PAL, 62.5% smaller than the corresponding 32-bit ARGB fields.

The N3 preview tracks sync and colour throughout each 200 ms window and renders only
near the end. A short or unstable field can leave the preview blank until a complete
field with the same height as the previous locked field arrives. Synthetic NTSC and
PAL tests cover this path. Live reception and recovery from interference are unverified.

**Start preview** uses the first [Linux V4L2 SDR](https://docs.kernel.org/userspace-api/media/v4l/dev-sdr.html)
input on the platform bus, readable with the existing session's permissions. TWGlass checks
the capture and read capabilities, sample format (CS8, CU8 or CU16LE) and ADC rate (15.36 MS/s)
on the device and again when starting. It uses the current channel without changing radio settings.
If that input is inaccessible, TWGlass can read an existing
[SHM3 v1 feed](https://github.com/TamairNV/analog-n3/blob/9c30240c25d56816880b861e708bebcf296d3dd3/mods/mods/sdr-view/sdr_shm3.h)
from a compatible producer. It requires advancing commits in analog mode and rejects incomplete
or recycled slots. It takes one field from a full frame. The reader never starts the producer,
loads radio firmware or sends receiver commands. Both format readers are independent implementations
based on the interfaces documented by TamairNV/analog-n3.
The browser shows up to five fields per second and clears the picture on sync loss.
Stop the preview before removing the decoder. Use this on the bench only.

[DJI's N3 FAQ](https://www.dji.com/goggles-n3/faq) lists analog video as unsupported.
There is no standalone tuning or in-goggles output. Linux tests simulated the driver and signal
loss. An ARM64 Linux build ran under QEMU and Chrome used simulated USB.

#### Goggles N3 bench check · 2026-12-16

One physical N3 reported firmware `01.00.0900`, build `29024` and `arm64-v8a`. The test used
an existing USB debugging session, the TWGlass WebUSB libraries under Node and the production
Android decoder from `ed14b3c`. The uploaded copy matched the published SHA-256 digest.

- **Installer passed after two fixes.** USB sync wrote `0644` despite the requested `0700`
  and the N3 refused hard links. The installer now verifies the temporary file before setting
  its mode, tests both standards and publishes with a same-directory, no-clobber move.
  Install, repeat install, status and removal passed using the web transport in Node.
  One large transfer timed out before the change to 64 KiB writes. Both CS16 transfers
  passed with bounded writes. The device chooser and browser UI were not part of this test.
- **Decoder passed in temporary storage.** Three synthetic PHASE8 runs per standard returned
  identical fields within each standard. One synthetic CS16 run per standard also passed the
  sync and luminance checks. NTSC returned 640×240 and PAL 640×288 NV12 fields. A flat input
  returned `NONE`. The test removed its temporary files.
- **New Android build.** The same device passed all eight synthetic PHASE8 and CS16 checks
  again plus one synthetic BBD1 recording per standard, each with a gap. A separate SHM3
  test build used isolated paths and a synthetic writer. Seven NTSC fields and seven PAL
  frames passed through the USB preview with the expected brightness. The preview stopped
  when the producer stopped advancing. The test removed the reader, writer and test data.
- **Live reception unverified.** The deployed input paths had no visible V4L2 SDR or active
  SHM3 producer. Both probes returned `UNAVAILABLE`. The test did not verify the analog-n3
  producer, actual radio reception, in-goggles display or camera-to-eye latency.
- **Receiver capability check with release `3b476d5`.** A temporary read-only diagnostic
  queried all 20 V4L2 video nodes on this N3. None advertised SDR capture, radio or tuner
  capability. The 18 video capture nodes reported 18 inputs, none marked as a tuner or
  supporting NTSC/PAL. This describes the interfaces exposed to the session. It does not
  establish what the radio hardware can receive with different software. The production
  decoder passed the synthetic NTSC, PAL and flat-input checks again. Both live probes
  returned `UNAVAILABLE`. The diagnostic and decoder were removed after testing.
- **FM-S8 bench on N3.** One temporary ARM64 test executable included the upstream
  [FM discriminator](https://github.com/TamairNV/analog-n3/blob/9c30240c25d56816880b861e708bebcf296d3dd3/sdr/fm_s8_ap.h)
  for comparison. Synthetic I/Q through that function and the TWGlass line decoder passed
  NTSC and PAL sync and brightness checks at both rates. One 200 ms window per standard
  took 167–172 ms at 10.24 MS/s and 226–241 ms at 15.36 MS/s for both stages together,
  excluding USB. These measurements cover the main CPU only. Live receiver latency
  remains untested. Four synthetic BBD1 captures with gaps also passed and a flat input
  produced no picture. The test used temporary device storage and removed its executable.
  Neither live input was available. No radio firmware was loaded or altered.

### N3 HDZero file decoder

We tested the [standalone HDZero decoder](../mods/hdzero/README.md#n3-bench-replay)
on one N3 running 01.00.0900, build 29024, with four Cortex-A55 cores.
The executable and samples used a temporary ADB directory. No G3 firmware,
N3 install, boot change or new radio code was needed.

The [software transmitter](https://github.com/Auburn/fpvDROID/tree/bb1a06afccedd6b8b5908754195d70ddf3c42217)
generated eight colour bars. Narrow input was resampled from 40 to 15.36 MS/s
on the host. For each row we ran the same file three times on the N3. Times
include file reads, processing and draining the decoder workers. They exclude
USB transfer, writing the preview, presentation and panel scanout.

| Synthetic input | Duration | Complete / rejected per run | Processing time, median (range) |
| --- | ---: | ---: | ---: |
| Narrow 540p60, CS16 I/Q | 1,000 ms | 59 / 0 | 775 ms (670–991) |
| Narrow 540p60, CS16 I/Q | 250 ms | 14 / 0 | 269 ms (204–311) |
| Wide 540p90, pre-demodulated symbols | 249 ms | 19 / 2 | 111 ms (108–121) |

Every first-frame preview matched all eight reference colours within four
RGB levels. A direct VIDEO0 test submitted frames but the operator still
saw the DJI wallpaper. Using the installed TWGlass Analog presenter via
SHM3, the operator saw the decoded still for the bench test. The replay
publishes a 640 × 536 preview of a 720 × 536 picture in the full-height
4:3 area. The slot is removed on normal exit. An abrupt power loss or
forced kill could leave a file. A pre-existing slot blocks the preview.

On 2026-12-17 we repeated the panel test with moving synthetic colour bars
and a white square. The N3 decoded 41 complete 540p60 pictures from 700 ms
of CS16 with zero reported drops. The loop sent 235 pictures to SHM3 in
eight seconds (about 29 per second). The operator saw motion and the
return to the DJI wallpaper. The temporary directory was gone and the
receiver reported DJI digital mode afterwards. This counts publications,
not panel refreshes. Live reception and sustained 60 fps remain untested.

We also converted the synthetic sequence to single-antenna IQ44 in IQP1
packets. The 700 ms input occupied 10,773,008 bytes including headers,
down from 43,008,000 bytes of CS16. Both decoded to 41 pictures on N3.
The first picture differed by a mean absolute 0.047 per NV12 byte. IQ44
is lossy. Noise and weak signals on the radio remain untested.

For a separate 3 s moving IQ44 sequence, a file on N3 took 2,788 ms to
decode and the same input streamed over USB took 3,697 ms including
input waits. Each run produced 179 pictures with zero reported drops.
Both first-frame files were byte-identical. These were single runs with
the panel off. USB could not sustain real time in that run. The bench
tool stops on malformed or truncated IQP data. A sequence gap now
resets the live decoder. Recovery on physical hardware, direct receiver
input and the USB stream with the panel on still need
[bench tests](../mods/hdzero/README.md#n3-live-receiver-bench-test).

For the separate radio check we used the already installed N3 Analog
receiver and one powered HDZero VTX at L4 (5473 MHz, **D4** on the N3
Analog chart). Analog L4 is 5453 MHz, outside this tuner's range.
The receiver reported D4, and we collected one 983,040-byte single-antenna
I/Q snapshot. At 15.36 MS/s that would span 16 ms if densely packed.
Normalized prefix correlation
was 0.792 for Wide and 0.082 for Narrow. A synthetic Narrow control gave
0.049 and 0.971 respectively. This is evidence of Wide symbol timing only.
No live picture was decoded. The Analog viewer showed static. We removed
the capture and confirmed DJI digital mode and the saved R1 channel.

On 2026-12-17 we repeated the D4 test with the camera set to 540p60
Narrow. The stock TWGlass probe found no lock on the complete snapshot.
Its layout changed partway through. From byte 409,600 to the end every
second complex pair was zero. Taking only the first pair of each eight
bytes in this region yielded 71,680 samples (4.67 ms). On N3 the prefix
scores were 0.982 Narrow and 0.092 Wide. We did not join separate regions.

The normal acquisition window needs 201 symbols (12.49 ms). In a
temporary N3 decoder we shortened the prefix search from 200 to 64
symbols, keeping the 64-symbol pilot search and the original thresholds.
On replay of that region the decoder locked (prefix 0.998, pilot
coherence 0.720, hole ratio 0.096). An equally long synthetic Narrow
control locked and random noise did not. The VTX sample yielded zero
complete block rows and zero pictures. This establishes synchronization
on recorded RF only. The installed receiver was unchanged. We removed
the snapshot from N3 and verified DJI digital mode and R1 after the test.

The standard [N3 receiver](../mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c)
streams FM discriminator values. The default [build](../host/cli/src/build.ts)
omits the bench IQ source. Separate snapshots have gaps. The
20 MHz Analog setting still uses a 15.36 MS/s ring on this path. Narrow
occupies about 14.74 MHz and Wide about 23.41 MHz according to the
[pinned receiver](https://github.com/0x796935/tinkerglass-mod-hdzero/tree/2fe579a2b441f63706706b657ecc95fc0a518a08).
Live Narrow needs a continuous source of complex samples. Wide also needs
more input bandwidth or demodulation before the stream reaches the CPU.
[HDZero's mode guide](https://docs.hd-zero.com/goggles-operation) lists
540p60 on Nano 90 as Narrow. Neither live mode, thermal endurance, flight
operation nor glass-to-glass latency has been validated on the N3.

### N3 HDZero continuous receiver

**2026-12-17, receiver identification only.** On firmware 01.00.0900 the
earlier macOS Analog 9.2.0 build matched all 19 non-theme files from its
build manifest, with no vendor binary in common with the Linux web build.
The web check now recognizes that exact set as a previous version. The
read-only check on N3 reported an update available for both web profiles.
The running receiver was Analog only, in DJI mode. This check did not
install a receiver or test a transmitter.

**2026-12-27, receiver identification only.** On one N3 with firmware
01.00.0900, all 25 non-theme files matched the permanent macOS Analog +
HDZero 9.2.0 bundle. None of its 19 vendor binaries matched either Linux
web manifest. A read-only check against both manifests recognized the exact
build as an update candidate. A simulated WebUSB session kept HDZero
selected for the update and blocked an incomplete set. Recognition of the
older 19-file Analog build with the expanded manifest was host-tested only.
No update or radio switch was tested on the goggles in this check.

**2026-12-30, earlier builds by name.** The page now takes an installed
bundle for one of ours when `mod_analog_menu.so` carries the name TWGlass,
and for one with HDZero when the receiver names its HDZero mode: two
compilers share no hash. On one N3 with firmware 01.00.0900 that runs a
build made on a Mac, the page offered the update and installed it over
WebUSB, with HDZero still selected. Afterwards the mods ran, and the
receiver was permanent. Not tested: an install by another project whose
menu carries our name.

The optional HDZero receiver includes its CPU decoder in the N3 receiver
executable. Its installer file list matches Analog. On **Left → Mods →
HDZero FPV**, two **OK** presses confirm a disarmed bench session. The
receiver starts its own decoder with a private pipe. Only this child owns
the HDZero picture. The web app can send the same request, then disconnect.
**Back → OK → OK** or the web **Stop HDZero** command ends the stream.
The receiver closes the pipe, waits for the child and requests DJI mode.
It stops on two seconds without transfer progress. The decoder stops
after 250 ms without input. If IQ continues without a fresh picture, a
status screen replaces the last one after 1.5 s.

**N3 bench, 2026-12-17, firmware 01.00.0900.** The operator installed
Analog + HDZero from the local web app. The first two onboard starts
did not tune to L4 in five attempts. The third tuned on try four and
carried 26,720 packets in 14.23 s before a manual stop. With the camera
test on the next run, the fifth try reached L4. The radio delivered
1,383 epochs in 23.56 s with no radio gaps. The full decoder pipe skipped
396 packets and the reader stopped on its 33rd gap after 32 resets.
No picture was published. We confirmed fresh DJI status on R1 afterwards.

The updated N3 reader uses a 64-symbol prefix search and 16 resampler
slots. On N3 it decoded 14 synthetic 540p60 pictures from 250 ms of CS16
in 160–185 ms without the display. With the VTX on, that temporary USB
decoder submitted one 720 × 536 picture and lost lock. It saw 33 gaps,
and the radio daemon skipped 457 packets under pipe pressure. The operator
saw no motion. The next reader drops queued whole packets after a reset
when at least a quarter epoch is waiting. Replay without the panel on
this build took 288 ms for the same 250 ms sequence. The test runs show
variable CPU headroom. The receiver retries tuning immediately
after a miss, then at three-second intervals up to 24 attempts (12 until
2026-12-18) within the existing setup deadline. The [USB diagnostics](../mods/hdzero/README.md#n3-live-receiver-bench-test)
still stage a temporary decoder, need USB through the restore check and
verify the original channel.

**L4 camera, local build `f56699d`, 2026-12-17.** With USB attached the
operator started the installed CPU receiver. Tuning succeeded on the first
request, so the extended retry sequence remains untested on hardware. Over
23.05 s including search, the radio reported 1,353 epochs with no radio
gaps or overruns. The pipe skipped 1,949 packets. The decoder read 41,340
packets, discarded 1,872 stale ones, saw 78 gaps and reset 83 times.
It submitted 36 pictures to SHM3. The frontend rejected 454 picture
candidates. These counters do not establish a display rate or latency.
The operator saw brief, choppy video and noise alternating with the DJI
wallpaper. On reset the decoder releases the presenter. The run ended
at the rolling reset limit and the web app reported DJI O4 again.
Sustained motion, USB removal and DJI video and control remain unverified.

**Picture worker, `81d834e`, Linux only.** A 250 ms synthetic Narrow
sequence (469 IQP packets) was paced at 15.36 MS/s with a 20 ms delay
inserted before each ARGB conversion in temporary host builds. Across
five runs per build the median sender time fell from 560 to 250 ms.
The old reader submitted all 14 pictures. The worker submitted a median
of 11 and replaced three waiting pictures. Both readers had zero gaps
with this blocking sender. A separate test kept feeding silent packets
after video stopped and verified that SHM3 closed before EOF without
resetting the tracker. The N3 radio uses a nonblocking sender and needs
its own test with the worker.

**L4 camera, installed `81d834e`, 2026-12-18.** The operator started the
installed onboard receiver. Tuning reached L4 on the tenth
request, so the three-second retry sequence has now run on hardware. The
radio reported 2,028 epochs in 34.55 s with no gaps or overruns. The pipe
skipped 2,017 packets. The decoder read 62,848 packets, discarded 1,340
stale ones, saw 62 gaps and reset 61 times. It submitted 86 pictures,
received 327 incomplete ones and the frontend rejected 639 candidates.
The last lock had an EVM of -10.2 dB. The operator saw noise and no usable
picture. The run ended at the rolling reset limit and the receiver
requested DJI mode.

**Decoder scheduling, same N3 without a radio, 2026-12-18.** A bench
sender on the N3 repeated the 250 ms synthetic Narrow sequence (469 IQP
packets, 540p60) at 15.36 MS/s into the receiver executable's own decoder.
It used the daemon's packet size, skip rule and SCHED_FIFO 3 on a
nonblocking pipe. DJI's UI was idle on its home screen and the decoder
drew on the panel through SHM3. Nothing was installed and the radio stayed
on DJI.

- **Installed `81d834e`.** Three runs ended at the reset limit after 3.9
  to 5.9 s with 33 gaps each.
- **Old scheduling, this tree, same compiler.** With every thread at
  nice -15 and a two-epoch pipe, two runs ended at the reset limit after
  6.6 and 6.8 s. Each sample thread waited for a CPU about as long as it
  ran. In the first run the reader waited 1.7 s against 2.3 s on a CPU
  and the tracker 1.9 s against 2.3 s.
- **New scheduling.** The four sample threads run SCHED_FIFO 2 with the
  Analog decoder's budget (nice -15 for the rest of a second after 700 ms
  of CPU) on G3's cores: reader and rotator on 3, tracker on 1, equalizer
  on 2. The picture thread stays at nice -15. Eleven 8 s runs and one 60 s
  run (112,704 packets in 59.99 s) had no gap, reset or skipped packet.
  Lock held at an EVM of -17.35 dB. In the 60 s run 2,831 pictures reached
  the presenter and 293 were replaced while waiting. Per second of signal
  the reader used 0.42 s of CPU, the tracker 0.44 s, the rotator 0.16 s,
  the equalizer 0.39 s and the picture thread 0.25 s; the process used
  1.71 s. No thread came near its budget.
- **Budget.** A bench copy with the budget lowered to 300 ms made the
  reader, tracker and equalizer use it up every second. In 8 s they dropped
  to nice -15 and returned 23 times (`over_budget`). The kernel ended no
  thread, there was no gap, and the pipe filled to 60 of 63 packets while
  the threads were at nice -15.
- **Core placement.** With the sample threads left to the scheduler, 339
  to 347 pictures reached the presenter in 8 s (three runs). On the fixed
  cores it was 356 to 389.
- **Pipe.** A one-epoch pipe held at most 21 of its 31 packets with evenly
  spaced packets. It cannot take a whole epoch written at once: every epoch
  then lost packets. The daemon now asks for two epochs. That pipe held at
  most 25 of 63 packets with even spacing and 50 with whole epochs.
- **Afterwards** the presenter file was gone and the status still read
  idle DJI O4. The bench folder was removed.

**L4 camera, scheduling build, 2026-12-18.** The N3 ran the site bundle
of `ebf5077` with this branch's daemon and test decoder. The operator
started the onboard receiver. Tuning reached L4 on the seventh request.
The radio reported 7,098 epochs in 120.91 s with no gaps or overruns. The
pipe skipped 161 packets. The decoder read 226,975 packets, saw 3 gaps and
reset 3 times. No sample thread waited for a CPU more than 2.6 s in total,
except the rotator with 10.4 s, and none used up its budget. The decoder
ended without an error and the receiver requested DJI mode.

The picture stayed poor with the stream continuous: 149 pictures reached
the presenter, 495 were incomplete and the frontend rejected 1,643
candidates. The decoder was not locked at the end and its last EVM was
-9.4 dB. It reported a carrier offset of -497.5 kHz. The packets' scale
(`shift`) ranged from 0 to 7. The operator saw noisy pictures alternating
with DJI's wallpaper and screensaver: the decoder gives the panel back
after 250 ms without a fresh picture.

The offset matches the radio's channel grid, which sits 0.5 MHz above whole
megahertz. G3 shifted the stream in the radio. The N3 stream is not shifted,
and the decoder's resampler has a mixer only for CS16 input, so one edge of
the Narrow signal lies outside the resampler's pass band. A test did not
confirm that this costs the pictures: the synthetic test card rotated by
the same offset decoded on the N3 as well as the centred one, with 14
pictures, none rejected, and an EVM of -17.1 dB against -17.4 dB. The test
does not model the radio's own filters. The cause of the rejected pictures
is still open. The report now carries the sample level (`level`, and
`shift` per scale) for the next run.

Not tested with this build: the daemon's own pipe request (the log does not
print the size it got), a thread that needs more than the real 700 ms
budget, temperatures, and DJI video and control after a session.

**Hold and status screen, same N3 without a radio, 2026-12-18.** The
picture thread now keeps the panel for the whole stream. It starts on a
status screen, keeps the last picture for 1.5 s as G3 does, then shows the
status screen again. The bench sender alternated 5 s of empty packets with
the 250 ms test sequence for 16 s. The decoder showed the status screen
three times, at the start and 1.5 s after each of two passes, and 28
pictures, with no gap or reset. Screenshots of the panel showed
"SEARCHING" before the first picture and "PICTURE LOST" after it. An 8 s
continuous run showed 369 pictures and the one status screen at the start.
Afterwards the presenter file was gone and the status read idle DJI O4.

The daemon now asks for a pipe of up to four epochs and logs the size it
got. The bench sender got four epochs as root on this N3. That pipe held
at most 16 of 127 packets with even spacing and 46 with whole epochs. One
8 s run with the two-epoch pipe, started right after files were copied to
the N3, had overflowed twice; four repeats did not.

Not tested: the status screen with the radio and a transmitter, the exit
controls over it, a gap while a picture is held, and the daemon's own
request for four epochs.

**L4 start with that build, 2026-12-18.** The operator started the onboard
receiver once. None of the 12 tune requests reached L4. The receiver
logged the failed tune, the decoder ended without input and the receiver
requested DJI mode. No sample reached the decoder, so no status screen
appeared. In the three onboard starts of this day 27 of 29 tune requests
missed.

**Tune after set-up, six bench runs, 2026-12-18.** With the operator's
go-ahead the CLI ran six eight-second sessions (`--live --bench`) with
trial builds of the daemon. In four the first tune request took, and the
run ended 39 to 47 s after its start: about 31 s to the first sample. In
two the radio ignored every request for about 20 to 30 s and then took
the next one. Neither remedy tried in those two changed that: setting
10 MHz and 20 MHz again before each retry (eight requests ignored), and
tuning to a channel 37 MHz away at 10 MHz first (six ignored). Both are
removed again. The retry limit is now 24, which reaches about to the
set-up deadline. Why the radio ignores tunes after some set-ups is not
known.

In all six the daemon got its four-epoch pipe and skipped no packet. The
radio reported one ring gap in at least three runs. The decoder locked in
the first run only, with 9 pictures in 8 s; the transmitter seems to have
been off afterwards. In those runs about half of the packets had scale 0
and half scale 3, a peak of 41 to 80 counts, and the samples spread over
0.8 of a 4-bit step.

**Level and spectrum with the transmitter on L4, 2026-12-18.** One more
eight-second bench run: the first tune took, no gap, lock, 21 pictures,
212 candidates rejected, 64 incomplete, EVM -10.0 dB, SNR 14.8 dB, carrier
offset -498.3 kHz. The samples spread over 2.36 steps with an offset of
0.30, and 89 % of the packets had scale 5 or 6. So the level is good and
the 4-bit range is used.

A recording of the first second of another such stream (1,880 packets, no
gap, kept out of Git) gave a sample RMS of 128 counts, with 0.6 % of the
samples at the 4-bit limit. Its spectrum is flat within 4 dB from -4.8 to
+4.8 MHz around the tuner, 6 dB down at ±5.0 MHz and 20 dB down from
±5.3 MHz outwards, where only the 4-bit noise remains.

So the receive path that the Analog set-up leaves passes 10 MHz. HDZero
Narrow occupies 14.76 MHz, centred 0.5 MHz below the tuner. About a third
of its carriers never reach the decoder. That explains the rejected
pictures; CPU time, the sample level and the offset do not. Asking for
20 MHz before the tune does not widen the path on N3, as the radio add-on's
own note of 2026-12-12 says.

**Wider receive setting, bench trials, 2026-12-18.** A trial build of the
daemon read the radio's scan words through the add-on's register read and
could write the bandwidth word. None of it is in the tree. After set-up
the bandwidth word read 0x00040402, the two scan slots held channels
0x0a00 and 0x0a42, and receivers 2 and 3 ran while 0 and 1 did not. The
daemon's request for 20 MHz changes byte 2 of that word and nothing else.

- **Byte 1 set to 5 as well (0x00050502).** All four receivers stopped, no
  stream could start and the tune did not take. This is the radio stop
  noted on 2026-12-12.
- **`n3_ab_keep2`**, the set-up script's bench option, alone and together
  with `n3_ab_profile1`. The script applied it, and then no tune took
  within the set-up time, 20 requests in each of the two runs.
- **`n3_ab_profile1` alone.** Applied; the tune took, the stream ran at
  15.36 MS/s and its spectrum was unchanged, flat to ±4.8 MHz.

After every trial the receiver requested DJI mode, the status read idle
DJI O4, the option files were removed and the committed build was
installed again. None of these settings widens the path.

**Twenty megahertz on the second scan slot, 2026-12-18.** To see why, the
part of the radio's program that runs the channel search was read through
the add-on's register read during a session, and two ranges of its main
program through the loader's console during set-up, with a trial copy of
the set-up script. None of these copies is in Git. A first attempt read
the main program through the add-on while the radio ran. That stopped the
radio, as the note at the daemon's `readmem` command warns. The reset to
DJI mode brought it back.

- The search alternates between its two slots every 480 counts of its timer and steps a
  gain index three times in each. That day's set-up held both still,
  on the first slot. `n3_ab_profile1` forces that gain index and
  `n3_ab_keep2` changes a state byte of the receive windows. Neither
  concerns the bandwidth.
- The main program maps the bandwidth code to the sample rate as on G3:
  4 gives 15.36 MS/s and 5 gives 30.72 MS/s.

In the trial the daemon tuned as usual, then let the search go to its
second slot once and held it there: two words of the search routine
changed for 0.7 s and put back, in RAM only. Receivers 2 and 3 kept
running. In the next 8 s the add-on delivered 20,160 packets, where
15.36 MS/s yields 15,040 at most, and reported 2,153 ring overruns: the
radio filled the ring faster than the add-on read it. The recording is
flat within 2 dB from -9.6 to +9.6 MHz at 30.72 MS/s and 20 dB down from
±10.5 MHz. So the second slot gives a 20 MHz path on L4. The recording
held wideband noise at an RMS of 89 counts and no HDZero-shaped signal;
whether the transmitter was on is not known. A picture through this path
is not shown yet: the add-on must first halve the rate. After the trial
the status read idle DJI O4 and the committed build was installed again.

**Wide stream through the add-on, 2026-12-18.** The daemon now moves the
search to its second slot after the tune, fixes the search gain at its
first index and asks the add-on for every second sample, so the decoder
still gets 15.36 MS/s. The add-on for these runs was built on the laptop
with Arm GCC 16, not by CI. On the N3, without a transmitter:

- **Overruns.** The first build overran the ring 292 times in 8 s, about
  once per watchdog yield of the add-on: the 512 KiB ring holds 2.13 ms at
  30.72 MS/s. With the snap point moved to the lap margin there were none.
- **Continuity.** Five 8 s runs then carried 470 epochs each, with no ring
  lap, no overrun and no skipped packet.
- **Gain.** The search has three gains and the hold kept whichever was
  current: two runs read noise at an RMS of 1.3 and 90 counts. Fixed at
  each index in turn, noise read 1.9, 2.5 and 96 counts.
- **Spectrum.** After halving, the noise is flat and about 2.5 dB higher
  beyond ±5.8 MHz, where the band from 7.68 to 9.6 MHz folds in.
- **Decoder.** It ran 8 s on that stream without a gap and, with no
  transmitter, without lock.

**Transmitter through the wide path, 2026-12-18.** With the VTX on L4, 8 s
bench runs with the laptop-built add-on:

- **First run.** Lock, EVM -14.0 dB, pilots 0.91, SNR 18.2 dB, carrier
  offset -498.5 kHz. 46 pictures shown, 273 incomplete, 146 rejected, one
  gap. A recording shows the Narrow signal from -7.9 to +6.9 MHz, with the
  notch at its centre: the whole signal is in the samples.
- **Level.** The samples spread over 2.4 of the 4-bit steps, and 18 dB is
  what that spread allows; thermal noise is about 38 dB down. With the
  add-on's peak target raised from 10 to 14 steps the spread was 3.2 steps,
  the EVM -15.8 dB and the pilots 0.97. That run showed 20 pictures, with
  428 incomplete, 20 rejected, 3 gaps and 71 packets skipped at the pipe.
- **Operator.** Half of each picture was visible, late and slow, and the
  other half was noise.
- **Replay.** The recording of the first run replayed through the decoder
  without the radio gave lock, pilots 0.97, holes 0.014 and 59 incomplete
  frames of 60. So the incomplete pictures come with the samples, not with
  timing on the goggles. In that recording the radio's 1 ms pulses are
  exactly 15,360 samples apart and raise the power of their 33 samples by
  0.5 dB. Shifted to the centre on the host, it still gave no complete
  frame.

Not tested: the add-on as CI builds it; sessions longer than 8 s; an
onboard start with this build; the exit controls; and DJI video and
control afterwards, beyond the status reading idle DJI O4. Why the frames
arrive incomplete was found on 2026-12-24.

**Whole pictures and 8-bit samples, 2026-12-24.** Two causes, both
found with a recording of the same transmitter made by a laptop receiver and
moved to the N3's carrier offset of -498.5 kHz. The recording is not in Git.

- **Incomplete frames.** The camera ends its 540p60 pictures early, 53 or 876
  of 186,930 cells before the format's end. The G3 viewer shows them. The N3
  decoder came from a replay tool that refused every picture without all its
  cells, so it threw the real ones away and passed the test card. It now shows
  each picture with the cells it has. `partial` counts those more than a row
  short, still shown.
- **Noise in the picture.** 4-bit samples and the shared resampler's four taps
  left 3 to 7 % of a picture's cells wrong. The add-on now sends 8+8 bits, and
  a resampler of eight taps takes 15.36 to 17 MS/s.

| Samples at 15.36 MS/s | Taps | EVM |
|---|---|---|
| 4 bits | 8 | -16.5 dB |
| 6 bits | 8 | -23.2 dB |
| 8 bits | 4, shared | -22.9 dB |
| 8 bits | 8 | -25.1 to -25.9 dB over the levels tried |
| 16 bits at 30.72 MS/s | 8 | -26.3 dB |

With both changes at most 0.0005 % of the cells were wrong, at three signal
levels and with or without the offset. The offset costs nothing. The add-on
picks only even scales, as each needs its own packing loop: less than 1 dB.
The synthetic card through the new packets reads -26.8 dB, before -17.4 dB. The
assembly packer gives the bytes of its C in `qemu-arm` for every 16-bit value.
The add-on built with CI's GCC 13.2.1 is 24,084 bytes of the 24,576 it may take.

The price is twice the data: 30.72 MB/s over USB. The radio's core has 40.6
cycles for each pair sent; the estimate is 30 to 33 with the copy through its
fast RAM and 36 to 39.5 without. The daemon logs how often the radio's task
slept in an epoch, which shows the time that is left.

**The same build on an N3, 2026-12-24.** Replayed on the goggles (01.00.0900),
the recording reads -24.9 dB and the card -27.0 dB, with no picture dropped.
A second of samples costs the reader 0.37 s of CPU time, the tracker 0.52 s
and the equalizer 0.62 s. An 8 s session on L4 without a transmitter carried
30,070 packets with no gap and no overrun, and the decoder kept within its
budget. The radio's task never found time to sleep, so it has little to spare.

**Front amplifier, ignored tunes and gain, 2026-12-24 and 25.** On the same
N3:

- **Front amplifier.** The radio's search steps through three gains. The first
  leaves the front amplifier off, which costs 11 dB of signal to noise at
  20 MHz and 8 dB at 10 MHz. The set-up's hold kept whichever was current. The
  set-up now fixes the second (`search_gain`).
- **Ignored tunes.** After about half of the set-ups the radio ignored every
  new channel. The search reads its channel table only when it changes its
  slot or its gain, and the hold had stopped the timer of both. The hold is
  gone. The set-up fixes the two choices and leaves the timer alone
  (`search_slot`, `search_gain`). A tune writes the table, then marks the gain
  in the search's notes as wrong (`tune_5g_sync`): the search corrects that at
  its next step of 1 ms and takes the channel with it. A channel changes in 7
  to 18 ms and a slot in 14 to 24 ms (`n3_scan_slot`), and samples come 35 ms
  later. No later session logged an ignored tune.
- **Gain.** HDZero uses the Analog receiver's gain control with limits of its
  own: a mean level of 50 to 320 counts. One antenna's noise at 20 MHz is 7.7
  counts at gain index 10, 5.0 at 12, 3.2 at 14, 2.3 at 16, 1.6 at 19 and 1.2
  to 1.6 from there to 40. A session starts at index 10, which costs no range.
  From a level of about 400 on the peaks are pressed: what that adds lies 32
  to 34 dB below a signal of 515 to 555 counts and 25 dB below one of 706.

**Pictures that stopped, 2026-12-25.** The first sessions with a camera ended
after one or two seconds. DJI's kernel limits real-time threads by the core,
all of them together: after 950 ms of a second it stops them until the next
second and sends the busiest one signal 37. DJI's programs have a handler for
that signal. A program without one ends, as our decoder did. The kernel's log
names it three times, on cores at 950 to 952 ms. Each of its threads had kept
to a budget of 700 ms, but two of them share a core, also with DJI's own.

- The sample threads of a core now share 60 ms of every 100 ms and finish the
  rest of that window at nice -15 (`budget.h`).
- The daemon ignores signal 37. While HDZero streams it stays on core 0, where
  the radio's interrupts are. Whether ignoring the signal would be enough by
  itself was not tried.
- The decoder was built for a Cortex-A53. The N3 has four Cortex-A55. A
  recording replayed on the N3 at the radio's pace gave 43 to 47.5 pictures a
  second and lost 1,680 to 2,376 packets. Built for the A55 it gave 58 and
  lost none.
- The goggles froze once and needed a power cycle. After six installs without
  a restart DJI's log program had grown from 25 to 59 MB of the 450 MB, there
  is no swap, and a bench load took the rest. The daemon now keeps the 8 MB it
  uses in memory. Restart the goggles after several installs.

**Speckles, 2026-12-25.** Whole pictures at a strong signal still had wrong
cells, most of them while something moved near the transmitter. Recordings of
the N3's own samples, kept out of Git, show three causes:

- **The radio's offset correction.** It works as [measured for
  Analog](#n3-analog-receiver): for 32 pairs once a millisecond it is off, then
  it takes their mean away, follows the signal for 1,920 pairs and stands
  still. The mean of 32 pairs of HDZero is mostly picture. So an offset 17 to
  18 dB below the signal stays, a new one every millisecond, and spoils the
  carriers around the radio's zero. The decoder now finds the window, measures
  each offset where it stands still and removes it (`offset.h`). Two recordings went from an EVM of
  -15.2 to -23.0 dB and from -21.8 to -24.1 dB.
- **The radio's zero point.** The tuner sat 0.5 MHz above the channel. That
  put its zero on two carriers of the picture, of whose cells 40 to 51 % were
  wrong. HDZero leaves the carriers -11 to +3 empty. For HDZero the set-up now
  moves the radio's band table 566 kHz down, which puts the zero on carrier -4
  with 100 kHz to spare on both sides. `carrier_hz` reads +67 to +68 kHz since,
  not -498.5 kHz, and `snr_db` about 4 dB less for the same signal.
- **Changes of strength.** A hand before the antenna changes the signal within
  milliseconds, and an average over 16 symbols cannot follow. The 24 pilots of
  each symbol now bring it to unit strength first (`level.h`). In simulated
  fades, 80 and 150 a second, the wrong cells of a picture went from 1,812 to
  808 and from 4,691 to 1,043. A steady signal kept its 11. A weak one loses
  about 0.2 dB.

**Edges of the window, 2026-12-25, not yet on the goggles.** The few speckles
that were left lay at the two edges of the 1 ms window. The radio adds up
exactly 32 pairs there, and the pair behind them still carries half of its raw
offset (42 to 51 % in three recordings). That offset is some 120 counts, more
than the signal has while a hand covers it, and the decoder changed from one
side to the other a sample or two off. Now each window loses its own mean, so
both sides have the same offset. The window is also found to the pair in a weak
signal, and right after a step of the gain. Replayed on a laptop:

| Recording made on the N3 | Wrong cells a picture | Symbols with over 20 wrong cells |
|---|---|---|
| Zero on the empty carriers, hand moving fast | 36.7, now 1.4 | 29, now 0 |
| Older tuning, hand moving | 181.6, now 166.0 | 73, now 60 |
| Older tuning, hand moving | 295.2, now 293.4 | 361, now 357 |

A clean recording has 1.4 before and after. In the older ones most of the rest
lies on the two carriers under the radio's zero. The
[test](../mods/hdzero/test/n3-offset.c) covers the rule, a weak signal and a
window that moves.

**The display's video layer, 2026-12-25.** The presenter painted DJI's UI
layer. That took 15 ms of a core for each picture, and what moved was cut into
slices. The N3's display has a video layer below the UI (plane 4 of its first
controller; the UI is plane 5). The presenter now takes that layer while a
picture shows and keeps the UI clear above it (`video_plane.h`).

- Doubling HDZero's 720 × 536 to 1440 × 1072 takes 2.1 to 2.2 ms. From the
  finished picture to the display's queue it is 2.2 to 2.4 ms.
- The layer converts BT.709 in the limited range. HDZero sends BT.601 in the
  full one, so the doubling converts the numbers too.
- DJI's live view uses the same layer. If it is taken or gives no buffer back,
  the presenter paints the UI layer as before.
- What DJI's UI draws under running video nobody sees, but each draw cost 36 ms
  of a core, ten times a second. It now waits, and about two a second are left.
- The mirror on port 5900 copies the layer's picture and lays the UI over it.
  Two of about ten copies made while no camera was found mixed our status
  screen with DJI's home screen. The panel itself was not checked for that.

**A camera on the air, 2026-12-25.** One 540p60 camera on L4 at bench distance:

| | Older tuning | Zero on the empty carriers | Final drawing, hand moving fast |
|---|---:|---:|---:|
| Length | 41.3 s | 50.4 s | 45.2 s |
| Packets | 155,136 | 189,184 | 169,777 |
| Gaps | 0 | 0 | 1, at the start |
| Pictures decoded | 2,347 | 2,646 | 2,693 |
| Refused | 0 | 1 | 0 |
| Shown a second | 59.9 to 60.5 | 59.4 to 60.9 | 59.4 to 60.5 |
| Torn | 0 | 0 | 0 |
| EVM at the end | -24.4 dB | -24.5 dB | -23.1 dB |

In the second session the camera was on for about 44 s. The radio reported no
pause and no overrun in any of them, and the kernel stopped no thread. The
sample threads used up their share of 60 ms 588 times in the last one. The
radio set-up took about 3 s. The operator saw no slices any more and a few
speckles now and then: the edges of the window, above.

**Channels and controls, 2026-12-25, without a camera.** Over video the quick
bar now has HDZero's own bands and channels, Search and Exit. The N3's tuner
reaches 17 channels, from L4 (5473 MHz) up. With keys sent over USB the
receiver tuned to R4 and back to L4, searched all channels in under 2 s, kept
its channel for the next start and returned to DJI. A decoder that stops is
replaced while the last picture stays, up to three times in a row.

**A second pair of goggles, 2026-12-25.** The operator watched an HDZero flight
on the N3. It showed the picture without signal, battery or OSD and switched
itself off. DJI's log shows its idle manager at work: without a linked aircraft
the screensaver came 30 s after the last key, a countdown 10 s later and the
power-off 60 s after that. Our viewer takes every key while it is open, so none
reached that timer. On USB the goggles stay on, which hid it on the bench.

- While a receiver's picture or status screen is up, the key guard holds the
  idle manager in its busy state, as G3 does. That holds for Analog too, with a
  signal or without: switch the goggles off after flying.
- The card beside the picture now shows HDZero's channel, antenna, link quality
  and level. For both receivers it also has the goggles' battery, as DJI's own
  readout lies behind the picture.
- The decoder draws the flight controller's OSD with G3's code and font.
  Betaflight's own symbols are left out, as on G3.

With the operator's camera on L4, over USB: 197 pictures received and shown,
none dropped, EVM -23.9 dB, with the OSD, four bars, -27 dBm and the battery's
69 % on the panel. DJI's log has the busy state for the 24 s of the session and
the normal one after it.

Not tested: two minutes and more without USB; the edges of the window with a hand
moving fast; the card's other places and sizes over HDZero on the panel; Search
with a camera on the air and any channel but L4 with one; sessions of more than a
minute; temperatures; DJI video and control with an aircraft after a session.

A Linux test substituted a synthetic IQ44 sender for the radio and ran the
standalone decoder through its private pipe. A new 540p60 frame reached
SHM3 after 10.5 seconds. Closing the sender released the presenter and
the parent collected the child. The test also covers empty, malformed,
stalled and silent input. An ARM64 emulator verified that the Android
binary rejects an empty pipe.

A separate Linux host test repeated a 540p60 test card with one sequence gap per
rewind. In a longer run the sender waited for a new SHM3 frame after
125 seconds before requesting Stop. The decoder submitted 5,004 pictures
from 160,135 packets with 417 deliberate gaps. The sender paced each pass
over 300 ms, so the count does not measure real-time radio throughput.
An emulated ARM64 Linux build also submitted three synthetic Narrow
pictures from 805 S2SYM packets. The physical N3 DSP has yet to supply
HDZero symbols.

The [bench build](hdzero-n3-backlog.md) takes single-antenna IQ before FM
processing. The existing radio daemon owns the switch and requests a
return to DJI when the stream stops. A live test interrupts O4 video and
control. The daemon's armed field is a constant zero. The operator must
verify the aircraft is disarmed before using `--bench`. A fresh idle
status on the original channel checks software state only. Verify DJI
video and control independently before relying on them.

On 2026-12-17 the Linux host sent 384 synthetic packets through a FIFO
with one sequence gap. The decoder reset once and submitted 11 pictures
in 540p60 mode from 204.4 ms of samples. This covers packet packing,
decoder recovery and the test presenter. The N3 radio, USB throughput,
physical panel and DJI recovery have not been tested together with this
build. No bench receiver was installed during this test.

Later that day the bench receiver ran on one N3 (firmware 01.00.0900,
build 29024), installed with `./tg install --bundle=out/n3/hdzero-receiver`.
No HDZero transmitter was on and the operator was away, so this covers the
radio, USB and pipe path and the return to DJI, not lock or pictures.

- **Standard receiver.** All 34 files of the standard bundle built from
  this tree match the build of the previous commit. The bench code stays
  behind `N3_HDZERO_IQP`.
- **Radio buffer alignment.** The first bench build took the radio off its
  USB bus at the first stream of any kind, Analog included. A two-byte
  counter had moved the radio's transmit buffer off a word boundary. The
  buffer is now aligned explicitly.
- **Tuning.** A fresh radio setup often keeps the previous frequency. The
  daemon now sets the bandwidth and tunes again after three seconds of a
  running receive stream, up to five times. Sessions tuned on the first to
  the fourth attempt.
- **Radio throughput.** The first streams reached about 0.6 of the sample
  clock and the radio reported ring overruns (7 epochs in 198 ms). Loading
  four samples per burst in the packer made the stream continuous: 470
  epochs in 8,009 ms into a reader that only counted bytes.
- **Pipe writes.** USB reads cut packets at 2 KiB. Writing the pieces left
  half-empty pipe pages, and the pipe refused a write with 251,904 of its
  262,144 bytes waiting. That ended four of seven streams early. The daemon
  now writes one whole packet at a time.
- **Decoder priority.** At normal priority the decoder fell behind in two
  sessions (471 and 608 packets skipped) and stopped at the reset limit. In
  live mode it now runs at nice -15, the level the Analog decoder uses when
  it is over its real-time budget.
- **Result.** Four consecutive sessions then each carried 8.00 s of samples
  in 8.00 s (15,030 to 15,032 packets), with no sequence gap, reset or
  skipped packet and no loss reported by the radio. Without a transmitter
  the decoder reported a prefix score of 0.18 to 0.19 and no pilots.
- **Recovery.** Every session ended with the daemon back on DJI on the
  original channel, two fresh status readings by the CLI, and the FIFO and
  presenter file gone. That includes one session whose ADB connection
  dropped during setup and the sessions the decoder ended early. After the
  dropped connection the CLI kept its temporary decoder directory, as
  designed; it was removed by hand.
- **Rollback.** Installing the bundle that was on the N3 before brought back
  a status without the IQP marker, and the CLI refused `--live --bench`.
  Boot start and `analog.conf` were unchanged.

Not tested: lock and pictures from a transmitter, loss and return of the
signal, a busy presenter on hardware, DJI video and control after a
session, Analog mode on the bench build after the alignment fix, a session
in the first minutes after an install with the raised priority, latency
and temperatures. One session at normal priority showed a single gap whose
cause was not recorded.

In a later eight-second Linux host simulation, IQ continued after the
synthetic picture disappeared. The decoder submitted six early
frames and finished without lock. The eight-second CLI diagnostic rejects that result.
A second run with the test card returning before the end passed the final
lock and picture freshness checks. A truncated stream after six frames
kept its packet and picture counts. These checks used a Linux FIFO
and a simulated presenter. The updated decoder still needs an N3 test.

### N3 Analog receiver

**Pending device validation — reception and display changes.** The
[bench controls](../mods/analog/n3/README.md#bench-controls-and-picture-settings),
adaptive Auto/Rescue gain and display scheduling have host tests. A four-lane
synthetic recording exercises the standalone I/Q path only. The internal receiver
runs new radio code only with **All four (bench)**, since 2026-12-30 the default of a
new installation (its bench results are below, 2026-12-29). Clock, cooling
and boot stay as they were. Search and spectrum interrupt video. Use only on
the bench with the aircraft off, as arming and temperature reports can be missing.

The earlier hardware results below cover earlier builds. Before field use, repeat
the [A/B tests](n3-bench.md) on the same unit and check manual tuning, scan cancel,
DVR, HUD, return to O4, HDZero and Screen Cast. Host timing and display submit
counters cannot establish camera-to-eye latency or operating temperature.

**20 MHz reception with both antennas, 2026-12-24.** The radio's
first scan slot passes 10 MHz whatever `Bandwidth` asks for, and the set-up
keeps the search there. The setting changed the code of the second slot only.
So every N3 analog picture so far went through 10 MHz, and FM video needs 16
to 20. The daemon now moves the search to the second slot after the tune, as
[HDZero does](#n3-hdzero-continuous-receiver), when `Bandwidth` is 20 MHz and
the antennas are combined. The second M7 adds the two samples of each pair and
still sends 15.36 MS/s.

A synthetic camera (colour bars, text, a moving box) with noise and the
radio's stepping DC, through the N3's offset tracker, a C model of the second
M7 and the N3 decoder. Each cell gives the picture's distance from the clean
one in brightness and in colour, in dB, higher is better, and the strength of
the colour. The brightness is compared at equal level and contrast.

| Carrier to noise in 10 MHz, one antenna | NTSC, 10 MHz | NTSC, 20 MHz | PAL, 10 MHz | PAL, 20 MHz |
|---|---|---|---|---|
| no noise | 31.2 / 29.1, 121 % | 35.8 / 43.1, 99 % | 33.9 / 31.3, 116 % | 36.0 / 42.0, 99 % |
| 20 dB | 31.0 / 27.9, 122 % | 34.8 / 37.9, 98 % | 33.7 / 29.4, 115 % | 35.0 / 36.0, 98 % |
| 15 dB | 30.4 / 26.3, 122 % | 33.4 / 33.6, 95 % | 32.6 / 26.8, 115 % | 33.3 / 31.6, 93 % |
| 12 dB | 29.5 / 24.7, 120 % | 31.5 / 30.6, 92 % | 31.0 / 24.6, 112 % | 31.1 / 28.4, 87 % |
| 10 dB | 28.6 / 23.5, 118 % | 29.3 / 28.3, 87 % | 29.7 / 23.1, 107 % | 28.9 / 26.3, 79 % |
| 8 dB | 26.8 / 22.2, 113 % | 25.5 / 25.9, 77 % | 27.1 / 21.5, 97 % | 25.1 / 24.0, 65 % |
| 6 dB | 23.7 / 20.9, 100 % | 21.9 / 22.1, 53 % | 23.7 / 20.3, 80 % | 21.6 / 22.1, 25 % |

- **Limits.** Colour is closer to the original at every level. Brightness is
  better down to about 10 dB (NTSC) and 12 dB (PAL). Below that 20 MHz is up to
  3 dB behind and its colours fade sooner, so 10 MHz stays in the menu.
- **Colour strength.** 10 MHz cuts one sideband of the colour burst, so the
  decoder showed colours about 1.2 times too strong. At 20 MHz the setting is
  multiplied by 1.2 to keep the look.
- **Click filter.** 20 MHz has about ten times the clicks at the same signal.
  A median of 3 made every picture worse. A median of 5 helps the brightness
  from about 7 dB down and costs colour. The thresholds of `Auto` are scaled
  to match.
- **Pair average at 10 MHz.** With half-updated beats (`dup=1`) the same sum
  replaces one word of each pair. Without noise brightness gains 0.6 dB and
  colour 1.1 dB, at 8 dB there is no difference. The assembly matches a C model
  in `qemu-arm`
  ([test](../mods/analog/test/n3-cp-asm.test.ts)).
- **Way back.** The daemon checks each epoch of 68 or 82 ms. Five in a row at
  half the rate, or 2 s with an overrun in each, make it change the slot
  again. After three such failures it stays at 10 MHz until the setting, the
  antennas or the source change. `rx_mhz` in the status and `20 > 10 MHz` in
  the menu show the width in use.
- **Cost.** That day a channel change went over the first slot and took about
  1.4 s longer. Since 2026-12-25 both slots tune directly.

On one N3 the same day: both antennas arrive in turn at 30.72 MS/s, flat to
±9.4 MHz (±4.8 MHz on the first slot). The second M7 needs 70.7 to 77.4 % of
its time. A camera on R1 gave 60 pictures a second at -45 dBm. That was still
with the speckles and torn lines of the next entry. They brought it down to 55
at -53 dBm (20 MHz) and to 46 at -50 dBm (10 MHz).

**The radio's own offset correction, 2026-12-24.** At any signal level the
N3's analog picture had speckles and torn lines, every 15,360 samples: once a
millisecond. A bench transmitter on a USB dongle (tone, then test card) and
recordings of a camera's signal show what the radio does, on one N3:

- For 32 samples (2.08 µs) its compensation is off and the raw offset shows.
  That offset is constant for each antenna. Only gain and channel change it.
- Then it subtracts the mean of those samples. The sum begins one sample
  earlier (1.5 at 30.72 MS/s), and the carrier is part of it. A carrier near
  0 Hz hardly turns in 2 µs, so the offset jumps by up to its full radius.
- For the next 1,920 samples (125 µs) it takes 1/2048 of every sample it hands
  out from the offset. Then it holds.
- The place in the millisecond is different after every tune.

DJI's own signal does not notice this. The circle fit in `s2_dcf.h` needed 50
to 120 µs to follow, and the picture was wrong for that long. `DC_TRACK` in
the radio's table does not stop it. The new `dcs_next` learns the raw offset
from the circle's centre while the radio holds, and computes every new offset
from the samples of the window. To find the window it tries all 15,360
places, as only the right one gives the same raw offset each millisecond.
That takes 0.26 s, and longer rounds follow if the place was wrong. A plain
tone turns the same way in every millisecond and fits any place, so test the
search with a picture.

| Offset error 2 to 13 µs after the window, 50 / 90 / 97 % of the cases | Before | After |
|---|---|---|
| Strong signal, 20 MHz | 6 / 73 / 104 % of the radius | 0.8 / 2.1 / 2.8 % |
| Strong signal, 10 MHz | 6 / 62 / 103 % | 0.7 / 2.0 / 2.7 % |
| Weak signal | 9 / 48 / 87 % | 1.1 / 2.4 / 3.3 % |
| Fading, gain steps, weak, 20 MHz | 9 / 48 / 89 % | 0.7 / 2.7 / 9.2 % |

The table is a simulation: the measured rule on recordings of a camera's
signal, which are not in Git. The [test](../mods/analog/test/n3dcf_test.c)
checks the same rule on a synthetic picture.

**Steady 20 MHz, search and drawing, 2026-12-25.** On the same N3 with a
whoop's transmitter on R1, and a bench transmitter on a USB dongle that sends a
generated picture on any channel:

- **Lost blocks.** At the end of an epoch the radio waits for the next request
  with only its ring to bridge the time: 4.65 ms at 20 MHz. The daemon sent the
  request after the last byte. Whenever something kept it waiting, samples were
  lost without a mark and the picture jumped. The request now waits in the
  radio's queue from the epoch's start. In the
  [stream test](../mods/analog/test/n3-stream.test.ts) the old daemon loses 19
  of 601 blocks, the new one none. A loss of whole lines no longer leaves the
  picture at a wrong height.
- **Channel search.** It measured each channel on 2 ms of samples, and DJI's
  radio program writes into the last third of that memory. Such foreign words
  were in 7 of 600 looks at empty channels, as peaks of 517 to 6,194 counts,
  and passed for strong signals. Wi-Fi bursts of 100 to 615 counts did the same
  between 5760 and 5805 MHz. A look now takes 1.3 ms, the least of five counts
  where something is heard, and a signal must reach twice the median of all
  channels. The search found A7, E2, F2, R7 and A5. Without a transmitter it
  found none and stayed on its channel.
- **Lock.** What some transmitters add above the video, or a bright sky, hid
  the sync pulses from the first look for a picture. With a simulated camera at
  4 dB of carrier to noise it now locks in 54 of 60 cases at 10 MHz (1 before)
  and in 60 at 20 MHz (20 before). On 411 recordings no picture got worse, and
  the fields at a wrong height went from 95 to 9.
- **Offset.** 30 to 50 µs after the radio's window the error was 55 / 88 / 103 %
  of the radius in 50 / 90 / 97 % of the cases. On A7 it is now 2 to 6 % in the
  median, down to -78 dBm. Strong Wi-Fi bursts still disturb it.
- **Drawing.** Fields go to the [display's video
  layer](#n3-hdzero-continuous-receiver) through the Goggles 3 viewer's scaler
  (`field_layer.h`). Of one recorded field it gives the same edges as Goggles 3
  (32.0, before 24.8) and nearly its grain (1.81, G3 1.74, before 3.59). Text
  from the flight controller sits half a field line higher in every other
  field. Goggles 3 moves it back, and now so does the N3. Colour and detail
  start at 100 % of the standard, not 60 %. The brightness is 0.94 times that
  of Goggles 3 plus 2 to 4 levels, for a reason we did not look for.
- **Cost.** The scaler takes 7.0 ms of a core for an NTSC field at 1440 × 1080,
  7.9 for PAL, 7.2 at 1920 × 1080 and 3.7 at 1280 × 960. A field takes 6.1 to
  6.2 ms to decode (9.8 to 10.5 before) and 2.0 to 2.4 ms from there to the
  display's queue (5.8 before). Real-time threads used at most 568 of the
  950 ms that the kernel allows a core in a second.
- **Start.** The first picture shows 4.5 to 4.9 s after OK (31 to 34 s before)
  and DJI is back after 3.2 to 3.6 s (7.5 s before). The old set-up waited fixed
  times. 15 of 15 starts in a row gave a picture.
- **Channels and range.** 45 of 48 channels gave a picture. The other three,
  5362, 5399 and 5436 MHz, are below the tuner's range. With the transmitter
  turned down in four steps the level read -62, -66, -71 and -78 dBm, each
  with 60 pictures a second.
- **Five minutes.** 18,020 fields in 300 s, 60.06 a second.
- **The whoop.** 42 s with the final drawing, at -33 to -57 dBm: 60 fields a
  second, 8.5 to 8.7 ms each to decode, none late, no sync error, 60.2 to 60.4
  shown a second and none torn. One was torn while a snapshot was read over USB
  just after. The operator saw no slices any more and called the picture good.
- **Switch Aircraft.** The **ANALOG** and **HDZERO** rows started their
  receivers and an aircraft's row ended them, with keys sent over USB.
- **Two goggles on one computer.** Goggles 3 and N3 report the same ADB serial
  number. An install for the N3 sent its root commands to the Goggles 3 beside
  it, which refused them. `tg` now stops when it cannot tell the two apart.

Not tested: PAL, 16:9 and Native 2x on the video layer; range outdoors;
temperatures; camera-to-eye latency.

**Isolated fades, 2026-12-17, host only.** With Hold lost lines enabled, a
single noisy sync tip can trigger the existing line repair when FM clicks
exceed both 2% of that line and four times the smoothed field rate. The
decoder reuses measurements available in the current strip. It still draws
the line after two consecutive holds. The black level now uses the middle
half of measured values by rank, including the last eight rows of a full PAL
strip. Interpolation keeps identical odd colour values unchanged.

The [FM-S8 test](../mods/analog/test/n3-cvbs-levels.c) injects a noisy sync
tip and 160 noisy samples into one flat row at 15.36 MS/s. With repair off,
109 NTSC and 113 PAL pixels differed by over 16 blue levels from the clean
reference row. With repair on, both counts were zero. The one-row white
stroke remained visible. The test also passed under AArch64 emulation with
both float and half precision. This does not identify the source of any
particular RF glitch. Compare Hold lost lines on and off at the same weak
signal on N3 and check moving OSD edges and frame rate before judging it.

On Goggles N3, **Mods → Analog FPV → Install** installs the vendored
[TamairNV/analog-n3](https://github.com/TamairNV/analog-n3) stack (`mods/analog/n3/analog-n3`,
commit `9c30240`, GPL-3.0-or-later, with the original OpenDJI parts under MIT). `./tg web`
compiles the ARM64 daemon/mods with the Android NDK and the two Sparrow2 Cortex-M7 hooks with
`arm-none-eabi-gcc`, rewrites the upstream `/tmp/odji-*` shared-memory paths to
`/data/local/tmp/o/*` with same-length strings, verifies each uploaded file's SHA-256 and writes
the manifest under `bundle/n3-analog/`.

The receiver writes the following on the N3, only for firmware `01.00.0900` (build `29024`):

- Install: flat runtime files in `/vendor` (`s2_sdr_daemon`, `s2_usb3_ctl`, `die_probe`,
  `libodji_loader.so`, `mod_*.so`), state and hooks under `/data/local/tmp/odji/`, shared
  memory under `/data/local/tmp/o/`, and a staging directory under `/data/dji/` removed after the
  install. The Sparrow2 radio firmware/hook and channel table live in the radio's RAM only, so a
  power-cycle restores the stock radio and boot; the `/vendor` runtime files stay until **Remove**.
- On some units `/data/local/tmp` carries Android's own label, `shell_data_file`. The enforcing policy gives the
  root shell (`su`) nothing there, and an install stopped at `mkdir: '/data/local/tmp/odji': Permission denied`
  (reported from one N3, 2026-12-25). The installer then has the log-export handler relabel that folder and our two
  below it to `system_data_file`, the label they have where our own install made them. Nothing else in the folder is
  touched, and **Remove** leaves the label. The denial and the relabel were reproduced on a Goggles 3 in a folder of
  its own (kernel log, 2026-12-25); not yet validated on an N3.
- Start at power-on adds `/vendor/b.so`, `/vendor/odji_boot.sh` and replaces
  `/vendor/lib64/gps.default.so` with a 14-byte `DT_NEEDED` patch (`/vendor/b.so`), accepted only
  when the stock file matches MD5 `3d16501de7a4ed0d7232eb4611dccd03` (patched
  `18512db0aee96d3ad6d94292423e35f3`). The stock file is downloaded to the browser and kept at
  `/data/dji/n3analog-backup/gps.default.so.stock`. **Remove** restores the stock file (or
  reconstructs it by the inverse patch when the backup is missing) and removes the boot files.
  Turning it off sets the boot kill switch `/data/local/tmp/odji/DISABLED`: `b.so` does nothing
  at boot. An install with the patch in place renews the boot files with the rest and leaves the
  kill switch as it is.
- `/system` is never written; no partition or radio flash is used. The write path for `/vendor`
  is the same two-domain path analog-n3 uses: root ADB remounts `/vendor` read-write, the stock
  `dji_blackbox` log-export handler in `dji_services` copies each verified stage file to a flat
  `/vendor` entry, then root ADB remounts `/vendor` read-only. A failure still attempts the
  read-only remount.
- **N3 console.** The four tabs, type, gold focus outline and translucent sheets follow G3.
  The 4:3 reception HUD defaults to the right pillar. A stale or missing status clears the live
  readings. A missing temperature now shows a dash. The chip warning uses the G3 thresholds.
  N3 exposes no validated panel readings or independent thermal alarm through this console.
- **Controls over live video.** Search and Exit Analog require two presses of OK within five
  seconds. Moving away or pressing Back cancels confirmation. The quick bar discards unconfirmed
  edits after ten seconds. Search interrupts video. The menu checks the armed flag when present,
  but the current N3 producer publishes a constant zero. Keep the aircraft disarmed on the bench
  for tests. The link indicator alone does not prove there is a usable picture.

The upstream receiver is receive-only: its radio hooks block the transmit path and nothing is
flashed to Sparrow2. The integration in TWGlass is covered by host tests (manifest validation,
two-domain staging/removal, MD5-gated boot patch and inverse, simulated `/vendor` remount) and a
local NDK/ARM GCC build.

**Bench check on a physical N3 · 2026-12-16/17.** One N3 (firmware `01.00.0900`, build `29024`,
`arm64-v8a`, root ADB) ran the vendored bundle:

- **RAM install and live radio status passed.** The installer staged, verified SHA-256 and modes,
  wrote the runtime files to `/vendor`, started the modded UI and daemon, and confirmed `/vendor`
  was read-only. `pidof` cannot see `dji_services` processes from root ADB, so status now treats a
  fresh `/data/local/tmp/odji/analog.status` (≤10 s) as running. Tuning R1 (`5658 MHz`) loaded the
  volatile Sparrow2 AP/CP hooks and the receiver reported `die=Sparrow2-Analog-RX`, `link=1`,
  advancing `frames` and `signal_db` around −75 to −95 dB; the presenter mapped SHM3 zero-copy and
  `display-hook` pushes advanced. **Return to DJI O4** restored stock digital RF
  (`die=Stock-O4-Digital`, `link=0`). No analog VTX or recording source was attached, so actual
  video content, in-goggles menu interaction and camera-to-eye latency remain unverified.
- **Boot auto-start install, kill switch and removal passed.** Permanent install wrote
  `/vendor/b.so` and `/vendor/odji_boot.sh`, patched `/vendor/lib64/gps.default.so` to MD5
  `18512db0aee96d3ad6d94292423e35f3`, backed up the stock file (MD5
  `3d16501de7a4ed0d7232eb4611dccd03`) and returned `/vendor` to read-only. The kill switch created
  and removed `DISABLED`. **Remove** restored the stock `gps.default.so`, removed the runtime
  files, state and backup, remounted `/vendor` read-only and restored `dji.glasses_service=1`.
  A cold power-cycle was not tested because ADB reboot does not reboot the N3; the boot hook's
  next-boot behavior is therefore unverified on hardware.
- **Device quirks encoded in the installer.** A log-export command string ending in `&` ran
  twice, so the receiver is started from a staged `n3analog-start.sh` (setsid plus full stdio
  redirection) invoked without a trailing `&`; the script also sets `dji.glasses_service=1`
  before launching. `mv -f` over an existing `/vendor` file left stale metadata/mode for a
  moment, so files are written with direct `cp` plus `chmod` as in analog-n3's flasher. The
  log-export reader keeps one persistent IN reader and a per-session random sequence, and retries
  `busy` replies.
- **Snapshot limitation over USB.** At the live ~37 fps field rate, a 614 KB `snapshot()` transfer
  took longer than the three-slot SHM3 rotation window, so the generation re-check rejected every
  attempt (`The frame changed during transfer`). The decoder/preview path itself passed the
  synthetic SHM3 bench checks; snapshot against a live high-rate producer remains unverified.
  The device was left stock at the end of the test.
- **Earlier six-tile menu and HUD checked through the display mirror (2026-12-17).** A RAM install with
  the new defaults opened the menu on the right edge at x 1580–1792, y 90–962 with the `TWGlass`
  theme, six icon tiles and the bottom `DJI O4` live line; the mirror JPEG matched the G3 console
  geometry. Tuning R1 loaded the analog HUD in the right pillar bar at the G3 position
  (`R1`/`NO SIG` visible without a VTX); a live picture and key-driven submenu/HUD-preview
  interaction still need a transmitter and physical button test.

**Internal four-antenna receiver (2026-12-29, one bench session).** The optional
[All four bench mode](../mods/analog/n3/README.md#internal-four-antenna-receiver)
uses the pinned TinkerGlass receiver for N3 build 29024. The radio runs new
volatile receiver code while selected. Switching interrupts video and O4.
Keep the aircraft off. The daemon's armed flag is a constant zero. Stop DVR
before switching. Both N3 builds include the same two extra state assets.
No boot files or power policy need changing for this mode.

Mocked transport tests exercise CP-only acceptance, the four power reports,
sample and sequence continuity, timeout, retune and teardown. Synthetic
PAL and NTSC test the FM bridge and decoder. Neither measures camera-to-eye
delay, real RF diversity, heat or power. A hot reading disables the new path.

One N3 (`01.00.0900`, last aircraft DJI Neo 2, switched off) received a moving test
picture on A7 at 20 MHz, −53 to −69 dBm, from a USB transmitter on the same desk:

- **Start and return.** 11 of 11 starts were live after 4.8 to 5.2 s. A channel change took
  0.1 to 0.3 s. DJI had its radio back 2.6 to 2.8 s after it was asked for, 10 of 10 times.
- **Picture.** Five runs of 18 to 48 s: 60 fps, 7.0 to 7.2 ms mean decode, no lost samples.
- **Stop.** `./tg stop` during reception, and 0.3 s into a start, waited for the return:
  no lock left, DJI's radio on USB (`2ca3:1020`) and its service running.
- **Lost samples.** The receiver program was paused for 0.3 to 0.5 s, four times. It bridged
  three of the losses. The other one stopped the stream, which was live again within 0.2 s.
- **Fallback.** Manual gain brought the legacy receiver, with its first picture after 9.7 s
  and `four_reason=manual gain`.

Not tried: the share of each antenna, camera-to-eye delay, heat, power, DVR, Screen Cast,
an O4 link or HDZero afterwards. This N3 reported no chip temperature.
Missing thermal telemetry requires an external probe: without it the switch back to dual
on a hot chip cannot act. Since 2026-12-30 this is the default of a new installation, on the
owner's decision and ahead of the [matched A/B tests](n3-bench.md), which are still to be done,
with Screen Cast. An installed receiver keeps its antenna setting, and **Both combined** goes back.

**Four-tab console update (2026-12-17).** The owner subsequently reported a live analog picture
on the preceding N3 build. The [new menu, filters and rendering changes](../mods/analog/n3/README.md)
were tested off-device. Host tests cover both docks, key sequences, stale readings, scan results,
filter selection and pixel equality during incremental navigation. Physical input, image quality,
recording, thermal behavior, cold boot and camera-to-eye latency still need an N3 bench test.

**Radio, gestures and CLI on a physical N3 · 2026-12-17.** One N3 (`01.00.0900`) with an analog
VTX on R1 at about 3 m, RAM install of the working tree:

- **Tune lock.** After about every second radio bring-up none of the first tunes took (the picture
  stayed snow at −95 dBm). The receiver now re-clocks and tunes again 3 s into the stream: 4 of 4
  starts locked in 34 to 47 s at −57 to −62 dBm. A new bring-up remains as the bounded last resort.
- **Receive gain.** The radio replaced the receiver's gain while the AGC sat at its top index
  (25 to 30 dB lost). The receiver sends its gain again when the level reads below the receiver's
  own noise (a third of the AGC's lower threshold), no longer every 2 s at the top index. On an
  empty channel the level collapsed 19 times in 330 s with the 2 s rule and twice in 170 s with
  the new one. The cost at flying distance is not measured.
- **DC steps of the radio.** The radio re-programs its DC compensation every 0.5 ms: a pulse of
  16 to 24 samples, then a new offset. The tracker took each one as about 0.1 ms of wrong DC,
  seen as one-line streaks repeating every 1 ms. It now cuts the chunk around the pulse and
  restarts both antennas behind it. Host simulation over 10 ring captures: FM error between the
  antennas 6.65 codes rms before, 2.31 after, 2.19 with a look-ahead DC (carrier 145 to 370
  counts, −62 to −71 dBm). On the N3 with the VTX at −50 dBm the new build held 60 fields/s,
  10.7 ms decode and the same hook lag; two 0.9 s recordings showed 0.7 and 4.5 one-line streaks
  a field and a 1 ms pattern of 3 to 4 % over the floor (recordings of the build before: 8 to
  25 % at a similar gain, 79 to 161 % at −62 to −71 dBm). At that level the pulse is no larger
  than the carrier and is not found, and the simulation shows no gain (2.35 before, 2.31 after):
  a few short streaks remain. The weak-signal case is validated in simulation only.
- **Timing.** 60 fields/s, 10.6 ms decode, 6 ms from decoded field to panel with the menu closed.
- **Left opens the console** from DJI's home screen and over analog video; left inside DJI's menu
  closed that menu and opened nothing; right then opened DJI's menu on the first push. Keys were
  injected over USB, not pushed by hand. The home-screen check reads DJI's UI as Goggles 3 does.
- **`./tg`** `adb`, `status`, `install`, `config`, `logs`, `doctor`, `dev shell`, `dev snap`,
  `dev key` and `boot on` ran against the N3. `boot on` left `gps.default.so` at the patched MD5,
  the stock copy on the goggles and in `out/n3-analog-backup/`, and `/vendor` read-only.
  `start`, `stop`, `uninstall` and `boot off` did not run.
- **Cold boot of the boot hook passed.** After a power-off and power-on the hook started in
  `dji_services` within half a minute, started the decoder idle and the modded UI 5 s later, and
  stayed in DJI O4. The owner opened the console with a push left. `/vendor` was read-only.
- **Install and the power-on switch, CLI and web app.** With the patch in place `./tg install`
  renewed the boot files with the rest and left boot start on. The web app's own transport
  (ya-webadb over WebUSB and the shared root session) ran from Node against the N3: connect,
  switch off and on (`DISABLED` created and removed), an install of 33 files in 16 s and the
  receiver running again 12 s later, `/vendor` read-only. The page was not operated in a
  browser, a first-time patch was not repeated over this transport, and no cold boot followed
  this build's install.
- **Goggles stopped answering once.** About a minute after the VTX was switched off, with the
  goggles left in analog mode, the gain hunted, was sent again five times, and the radio dropped
  off its internal USB link (`-108`). Five seconds later the goggles hung and needed a power
  cycle. Radio registers had been read and written for debugging earlier in that run. Two runs
  on the empty channel without such commands (330 s on the installed build, 170 s on the new one)
  did not hang. The cause of the drop is unknown; the kernel log does not survive the power cycle.
- **Not covered.** The goggles also restarted once earlier in the session, with the picture
  breaking up for about 50 s before (sync losses, decode time up from 10.6 to 17 ms); the cause
  is unknown. Longer idle on an empty channel, thermal behaviour, range and camera-to-eye latency
  are untested.

The boot hook patch is boot-critical: keep the downloaded backup and be prepared to restore the
stock file or power-cycle. Analog-n3 itself reports live verification on `01.00.0900`; follow its
warnings and keep the aircraft disarmed on the bench.

**Music on the N3, 2026-12-26.** One N3 (`01.00.0900`, build `29024`), no aircraft, with the
Analog receiver installed and the modded UI running. The Music program is built from
`mods/music/src` with an N3 wrapper and `usb.c` into `/vendor/tw-music`; it runs in
`u:r:dji_services:s0`, the domain of `dji_audio` and the log-export handler. What was found and
measured:

- **Storage.** The N3 mounted exFAT internal storage at `/mnt/media_rw/emulated`; there was no
  `/mnt/media_rw/sdcard0` (no SD card in this unit). A 4,180-byte, 1.04 s
  `mods/music/test/fixtures/tone.mp3` copied to `/mnt/media_rw/emulated/Music/Tone.mp3` was
  listed by `tw-music list` as `0 Tone`. The test folder and file were removed afterwards.
- **USB-C sound path.** `libaudioclient.so` on N3 takes the same
  `audio_client_player_open_dev/open_stream/write_frame/close_stream/close_dev` calls and the
  same 44/16/160-byte layouts as on Goggles 3 (checked in the disassembly and on the device). With
  no USB-C headset attached, `open_dev("usb_out")` returned `-1` ("create player for dev usb_out
  failed"), matching the stock `audio.json` where `usb_out` is `offline` until something is
  plugged in. With the bench override `TG_MUSIC_DEVICE=headphone` (the stock internal `headphone`
  iodev), `open_dev` returned `0`, `open_stream` returned `0` at 48 kHz stereo 16-bit with a
  4096-byte buffer, and 20 consecutive `write_frame` calls returned `0` (about 21 ms each, which
  paces the audio by itself). `tw-music play` then wrote `playing=1 output=usb song=0 songs=1
  title=Tone length=1.04`, with the position advancing from 0.62 s; `tw-music stop` ended the
  process, wrote `ended` to `/data/local/tmp/odji/music/music.log` and removed
  `/tmp/tw-music-status`. The owner has since listened with a USB-C headset (2026-12-26). **Not yet
  validated:** whether the internal `headphone` path is audible, and hot-plugging.
- **Bluetooth is absent on this N3 firmware.** Firmware `01.00.0900` has no
  `/system/bin/bluetoothd-main` or `bluetoothd`, no `libsbc.so`, no `sprdbt_tty.ko`, no
  `/dev/ttyBT0`, no `/sys/class/bluetooth` and no `hci0`; `/system/lib/modules/bluetooth.ko` and
  `hci_uart.ko` are present but no adapter or service creates an HCI device at boot. The N3 also
  has no `wlan0` (only `lo` and the USB `rndis0`). The G3 BlueZ stack and `bt_fix.h` therefore
  cannot run here; the N3 binary carries a small `bt_n3.c` that reports Bluetooth unavailable
  and keeps trying `usb_out` only. **Not validated / open:** Bluetooth sound on N3 with real
  hardware or a different firmware that includes a Bluetooth stack.
- **Films: decoder and display layer.** For films the N3 build adds `/dev/ion` to the decoder's
  `duss_hal_initialize` device list (`duss_hal_attach_ion_mem` / `detach_ion_mem`) and opens
  `/dev/ion`; this firmware has no `/dev/ion0` node, and without that entry the decoder memory
  request failed. Each screen of the Music program is a RAM file of its own
  (`/tmp/tw-music-ui.bin`, `music_shm.h`) with the finished rows of its canvas and, for a film,
  the 1920 × 1080 NV12 picture. `mod_music_view.so` inside `dji_glasses` lays the canvas over
  DJI's screen through display-hook, and pushes the film's pictures to display video plane 4
  (`video_plane.h`) below it. `input_guard.c` treats `/data/local/tmp/odji/music-on` as active
  (suppresses stock keys while Music is open and keeps the screen awake).
- **Films: device test and sound.** On one N3 (`01.00.0900`, build `29024`, no aircraft), two
  test films copied to `/mnt/media_rw/emulated/Movies` played from `/vendor/tw-music filmfile`:
  a 16 s 640 × 360 24 fps H.264 + MP3 file and a 12 s 640 × 360 24 fps H.264 + AAC mono 48 kHz
  file. `tg dev snap` during playback showed the test pattern and its running timecode (readable
  in the snapshot), independent of the stock UI. `/tmp/tw-music-view.log` showed
  `ui active=2`, `video layer: ours, 1920x1080`, no `video push failed`, and after the end
  `ui active=0` with `video layer: given back`; status returned to `playing=0 output=none`. The
  N3 has no `libAACdec.so` (G3's `film_sound.c` uses it), so N3 film sound is in
  `n3/film_sound_n3.c`: MP3 through the songs' dr_mp3 decoder and AAC through the N3's own
  `/system/lib64/libavcodec.so` 56.13.100 (its FFmpeg 2.5-lineage API, loaded with `dlopen`).
  That library's `AVCodecContext` and `AVPacket` layouts differ from the public n2.5 headers
  (offsets checked against the disassembly: context audio fields at 0x1e8/0x1ec, packet data at
  0x18 and size at 0x2c; `AVFrame` matches n2.5). Temporary PCM counters confirmed both files
  decoded their sound tracks (AAC 1024 frames per AAC frame; MP3 1152), while status showed
  `playing=1 output=usb` with the bench `TG_MUSIC_DEVICE=headphone` output; the agent cannot
  hear whether the sound was audible and no A/V sync measurement was made. The test files were
  removed afterwards. **Not yet validated:** 1920 × 1080 or 60 fps films on the N3, long films
  and stereo/multichannel AAC. The owner has since played films from the N3's menu with a USB-C
  headset.
- **Faults of the first version on the display.** On the goggles the menu left traces of itself
  after it had closed and old background at its edge, the film list and the player were full of
  noise, and once a film stopped together with DJI's whole UI.
  - *The stop.* The view held its lock while it pushed a film's picture, which waits for
    display-hook's lock, and took its own lock again in the callbacks display-hook calls with
    its lock held. DJI's UI thread and the view then waited for each other for good. With that
    version's own source on a PC it happened in 6 of 6 runs, within the film's first pictures
    and while DJI's UI was still drawing (its moving idle screen does). On the goggles it was
    not reproduced in 14 films opened one after the other.
  - *Traces and noise.* Every add-on painted into the buffer that was on the display, DJI's
    pixels first and the card over them, so the time between was seen too. Each kept a copy of
    DJI's pixels of its own and put it back without knowing of the other's. A flip showed the
    second buffer, which holds DJI's picture before the last one. And both buffers are cached
    memory (`dfb_alloc_buffer` in `libewplatform_unity.so` asks for flags `0x1f`, `0x10` of them
    means cached): what was painted after DJI's UI had written its cache back
    (`ds_send_gfx_buffer` calls `duss_hal_mem_sync` with `0x16` before its push) stayed in the
    cache for a while. `tg dev snap` shows what the processor sees, so the last of these is not
    in its pictures.
  - *Now* display-hook alone owns what lies over DJI's screen (the sheets in `api.h`). It keeps
    DJI's own pixels where a sheet lies, writes each row once and finished, writes the cache
    back, and takes the sheets off a buffer before DJI's UI draws there. An add-on says which
    rows have changed; none holds a lock while it calls display-hook that its callbacks need.
- **Found while reading the rest of it**, and corrected:
  - LEFT in a film (10 s back) and UP held in the film list also opened the TWGlass menu, unseen
    below them and with the same keys: `sdr-view` reads the keys from the kernel and did not know
    of Music's screens.
  - `music-on` lies on `/data`. After a power cut in a film, or when the program died before the
    view had seen its screen, it stayed, and DJI's UI got no keys. The boot script takes it away
    now, and so does the view.
  - A film stayed on the screen when Analog or HDZero was started meanwhile. It ends now.
  - Before the processor reads a decoded picture its old copy has to leave the cache. On the N3
    `duss_hal_mem_sync` does that for `9`; the `2` in `film_decoder.c` writes the cache back
    instead. Films looked right all the same, 20 pictures are far more than the cache holds. The
    N3 asks for `9` now. Goggles 3 keep `2` until somebody has read their library.
- **Memory and processor.** Measured with the first version: 52 MB of 460 MB available with
  everything closed, 38 MB during a film; with the film list open and nothing moving, the view
  took 28 % of one core and pushed 28 pictures a second. The decoder's pictures are not part of
  this, they come from the 462 MB carve-out. By calculation the first version took 28 MB from
  its first film on and kept them until the UI was started again. Now it is 25 MB during a film
  (17 MB are DJI's own two buffers), 26 MB with the film list and 6 MB with the player open, all
  given back when they close, and a card that stands still causes no work. A film is read at
  most 16 MB ahead instead of 48 MB.
- **The version with sheets on the goggles.** On a PC it went through 240 random steps of DJI's
  drawing, cards, menu and flips against a model of the display (`n3-sheets.c`), and the Music
  program beside DJI's drawing in two processes, with films, refused films and the program
  killed in the middle (`n3_screen.c`). On one N3 (`01.00.0900`, 2026-12-26), seen through
  display-hook's mirror: the menu, the film list, the player's bar and a film of 12 s to its end
  were drawn without faults and left nothing behind, LEFT did not open the menu during the film,
  and Analog and HDZero started without a transmitter and went back to DJI's screen. The mirror
  shows what the processor sees, not what an unwritten cache leaves on the panels.
- **Not yet on the goggles.** The same with one's own eyes; memory and processor again; what
  writing the cache back costs; a film with a USB-C headset, paused, closed and opened again;
  Analog and HDZero with a transmitter, also started while a film is on; and what DJI's live view
  does when an aircraft links during a film, which has the video layer then.
- **Install.** A normal `./tg install --serial=device:e3t_zv300` built the N3 bundle including
  `tw-music`, verified its SHA-256 and mode `0755`, wrote `/vendor/tw-music`, returned `/vendor`
  to read-only and restarted the receiver and modded UI. The test left the device in DJI O4 with
  no aircraft. Installing the plain N3 Analog bundle replaces the receiver's HDZero-capable
  `s2_sdr_daemon` (built with `./tg dev n3-hdzero --receiver` and installed with
  `--bundle=out/n3/hdzero-receiver`); the plain bundle has no `HDZero FPV` row.

**Screen Cast on the N3, 2026-12-26.** One N3 (`01.00.0900`, build `29024`), no aircraft,
root ADB enabled for the session, with the N3 Analog receiver and modded UI running. The
host path (`tg screencast --n3`) builds `screencast_bridge` and `tw-screensrc` with the
NDK, stages them under `/data/local/tmp/tw-screencast/`, copies the verified binaries to
`/vendor/tw-screencast` and `/vendor/tw-screensrc` through the log-export handler (remount
`/vendor` rw, `cp`, remount ro), runs `tw-screensrc 1` in `u:r:dji_services:s0`, and
launches the bridge with `--listen=127.0.0.1:47800`. Launching the same binary from
`/data/local/tmp` failed with `Permission denied` under enforcing SELinux; from `/vendor` it
ran.

- **Why there were no frames at first.** The N3 media server boots with
  `stream_source_type=0`, so `app_liveview_pipe.json` gets no LCDC display source and
  `zv900_app_liveview_chn` sends no access units even though `mdc_connect` /
  `mdc_service_get_channel` / `create_receiver` succeed. `tw-screensrc` calls
  `libmediabinder.so`'s `MediaBinderClient::setParameter("stream_source_type=1")` (through
  dlopen/dlsym; layout in `mods/screencast/n3/screen_source.c`), which starts the LCDC
  display capture. The factory `test.applv.*` props only made `dji_sys` open its own
  receiver; they were set back to 0.
- **Listener and frames.** The bridge logged `mode listen` and
  `listening on 127.0.0.1 TCP 47800`; after `adb forward` the PC connected and got H.264
  1920x1080. With `stream_source_type=1`, a 5 s session sent 301 frames at about 13 Mbit/s
  with 0 dropped (no aircraft, DJI O4 idle screen); a 7 s recording decoded 229 frames with
  ffprobe. The capture is the LCDC composition, so it follows the goggles display.
- **Analog mode.** With the N3 Analog receiver streaming R1 with no VTX
  (`die=Sparrow2-Analog-RX`), `tg screencast --n3` recorded 164 frames in about 3 s from
  `stream_source_type=0` after the helper turned it on. `/vendor/tw-screensrc` was also
  added to `/vendor/odji_boot.sh` and its `/data/local/tmp/odji/odji_boot.sh` copy after the
  `DISABLED` check, so the display source is on by default at boot (both files were updated
  on the test unit; `/vendor/odji_boot.sh` is boot-critical and was kept identical to the
  repository copy). **Not yet validated:** a drone/aircraft live picture, HDZero with a
  camera, the external `ark-goggles` receiver, and the NV12 camera source
  (`--source=drone`).
- **Writes.** `/vendor/tw-screencast` and `/vendor/tw-screensrc` (flat `vendor_file`),
  `/vendor/odji_boot.sh` (boot hook line above), and state/scripts/log under
  `/data/local/tmp/tw-screencast/` at that test; the path was later moved to
  `/data/local/tmp/odji/screencast/` so `dji_services` can create and lock it from the menu
  and boot hook (inside the analog state folder). `/vendor` was read-only again and SHA-256
  of both installed binaries matched the staged ones. `/system` was not touched. The N3
  Analog bundle build (`buildN3Analog`) includes both binaries in its manifest, and its boot
  script calls the helper automatically.
- **Menu and boot bridge (added after that bench run).** The N3 boot hook now also starts
  `/vendor/tw-screencast --listen=127.0.0.1:47800` by default unless
  `/data/local/tmp/odji/screencast.off` exists; **Mods → Screen Cast** in the N3 console
  writes that marker on off, removes it on on, and spawns `tw-screensrc` + the bridge or
  `--stop`. The display-source helper runs after the modded UI restart (setting it before the
  restart left liveview sessions without frames on hardware). The boot hook also re-arms root
  ADB over USB after 6 s when `sys.usb.config` lacks `adb`, using the same `setprop` sequence
  as `tg adb --persist` (no file write). `mods/screencast/mod.json` remains `zv902`.
  **Validated on hardware (2026-12-26):** fresh N3 Analog bundle install, boot-hook bridge
  listening on `127.0.0.1:47800`, `ark-goggles` auto forward/discovery, H.264 1920x1080
  recording through the loopback forward, and the physical **Mods → Screen Cast** toggle ON
  (helper + bridge, 193 frames in 4 s) and OFF (`screencast.off`, bridge stopped). Setting
  `tw-screensrc 1` before the modded-UI restart left liveview sessions without frames; moving
  it after the restart fixed it. **Not yet validated:** auto-start/ADB re-arm across a full
  power cycle, persistence of the OFF marker across reboot, and the fixed listener staying up
  beyond the former 30-minute idle exit.

## TWGlass bench check · 2026-12-14

On Goggles 3 running firmware `01.00.1600`, persistent upgrades to `1532c0f` and `bd82957` passed the
supervisor check with five expected modules loaded. The vendor filesystem returned to
read-only. Autostart, its next-boot trigger, remember-last-mode and the settings of the four
installed mods were retained. The console opened Mods and Analog FPV, returned to Home and
closed. The goggles reported an NTSC picture after the update. The README now shows simulated previews.

### Right-side console and compact reception HUD

On the same goggles, the persistent `ab2d9e0` update preserved the selected mods,
configuration, autostart and last-mode preference. The session passed its health check
and the vendor filesystem was read-only. The 39-step USB console check reported
35 acknowledged inputs and zero drops. It covered the rail, Mods, Analog FPV, Home,
the Logs picker and return to System. The first frame took 132 ms after the settings
process started, with the display acknowledging the popup after 175 ms in this run.

R1 had no video. The compact red HUD appeared beneath the recorder readout and the
rail showed the signal-loss warning. A device capture showed the lower edge crossing
the top of the battery icon. The layout now ends at y=962, above the readout at y=970.
Host tests cover the clearance, incremental redraws and all HUD sizes on both sides
for 4:3 and widescreen inputs. The colour previews use simulated readings. Live video,
in-flight operation and physical joystick-to-screen latency remain untested on this layout.

### Console rendering under analog load

A temporary ARM64 test program on the same Goggles 3 timed the UI library with analog
running. These figures compare `28c50d6` with `ca00a68` before the right-side redesign.
The persistent `ca00a68` update loaded all five expected modules and retained the installed
mods, their settings and the boot trigger. Its 21-step console check reported no dropped keys.
These medians include rendering and
publishing the shared frame. They exclude process launch, display acknowledgement,
the slide animation and panel scanout. The test used scripted selections.

| Operation | Samples per build | Previous | Updated |
| --- | ---: | ---: | ---: |
| Open a ten-row Mods pane | 7 | 834 ms | 123 ms |
| Move between visible rows | 63 | 258 ms | 12 ms |
| Scroll the list | 56 | 245 ms | 44 ms |
| Open a confirmation | 5 | 269 ms | 57 ms |
| Move between its buttons | 40 | 87 ms | 7 ms |
| Open a ten-option picker | 5 | 270 ms | 46 ms |
| Move through its options | 40 | 79 ms | 7 ms |

The device benchmark verified the anonymous frame handoff with a local receiver. The host
test compares frames read through the shared descriptor against full renders through selection,
scrolling, wrapping and the Apply bar. It also checks the regular-file fallback. The timings
above do not measure physical joystick latency.

The Analog and HDZero channel pickers repainted their whole card on every move. They now
repaint two rows, or two cells, the reading and the spectrum on the grid. On an Apple M2 Pro the median
to draw and publish one move fell from 0.89 to 0.13 ms in the list and from 1.22 to 0.40 ms on
the grid, with the same pixels in every frame. `core.display` also wakes when a popup frame is
published instead of finding it at its next 20 ms poll. The host test compares the pickers
with full paints and checks the wake through a read-only mapping. Neither change has been
**timed or run on the goggles**.

The TWGlass checks did not include a cold power cycle, flight, other firmware or end-to-end
latency measurements. The validation history below belongs to the inherited platform.

The goggles have no recovery partition and no known way to reflash them. "Bricked" means they no
longer boot. The known ways to get there: writing `/system` (dm-verity with
`restart_on_corruption`), corrupting a boot-critical file on `/vendor` (SELinux policy, init `.rc`,
libraries loaded at boot), raw partition writes, or touching the boot slot or bootloader.
Everything below is designed around avoiding those, and around always getting back to the stock
menu.

## Invariants

| # | Invariant | Enforced by |
|---|---|---|
| I1 | We write only `/vendor/tinkerglass/**` (including the fixed `boot.rc`), `/data/tinkerglass/**` (and the removal of `/data/vendor/tinkerglass/**`, where versions up to 0.3.0 kept it), the boot-trigger files in `/cache/upgrade_test/`, and — only on a Goggles 2, only when `tg adb` or the site's root ADB button is asked — the single marker file `/data/enable_uvc` that its boot reads for the USB mode (plus the network name it writes and immediately puts back). On Goggles 3 the trigger is exactly the two files `tgd` writes. On the N3, `tg adb --persist` writes a third file there (`persist.sh`) and its own log under `/data/local/tmp/`; `tg adb --remove` deletes all four. The G2 web installer writes its own staged and verified executable under `/data/local/tmp/twglass-g2-*` and its native Pigeon bundle under `/data/local/tmp/twglass-g2-pigeon-*`; the native radio flow also writes transient state, canvas and logs under `/data/local/tmp/odji/`, pushes patched plaintext Pigeon images only under `/data/local/tmp`, and loads them into the LK `modem-*` staging partitions (`modem-share_info`, `modem-rta7_nvram`, `modem-rf_nvram`, `modem-amt`, `modem-package`, `modem-normal`; never `modem-pub_key`, `efuse`, `bootloader*`, `flyctrl*`, `m7fw*` or `cmpu_kdr`); stock `dji_sdrs_agent` restages `/vendor` on restore or power-cycle. The separate G2 Pigeon receiver in panel mode writes only the canvas in `/data/local/tmp/odji/` and, in launcher mode, the status file, its temporary copy and the stop command there. The optional N3 Analog receiver (installed only from the N3 page, firmware `01.00.0900`) writes its runtime files as flat entries in `/vendor` (`s2_sdr_daemon`, `s2_usb3_ctl`, `die_probe`, `libodji_loader.so`, `mod_*.so`, `tw-music`, `tw-screencast`, `tw-screensrc`, `tw-hi60`) plus state under `/data/local/tmp/odji/` (including the G3 background preset JPEGs in `/data/local/tmp/odji/bg/`, `lv.source`, and `hi60.*` FIFOs/counters/logs) and `/data/local/tmp/o/`, staging/backup under `/data/dji/n3analog-*`, and — only for boot auto-start — `/vendor/b.so`, `/vendor/odji_boot.sh` and the MD5-gated 14-byte patch of `/vendor/lib64/gps.default.so` (stock backup kept on device and downloaded; **Remove** restores it). The N3 Screen Cast CLI also writes `/vendor/tw-screencast` and `/vendor/tw-screensrc` (verified copies through the log-export handler, `/vendor` returned read-only) and its scripts/state under `/data/local/tmp/odji/screencast/`; the boot hook calls `tw-screensrc 1` to start the LCDC display source and starts the fixed bridge listener by default unless `/data/local/tmp/odji/screencast.off` exists (written by the N3 Mods → Screen Cast toggle). `/system` is never written, and no vendor flash image, OTP or efuse write is used (the G2 native path only stages the listed volatile LK `modem-*` partitions). One bounded exception: the network mod creates `/data/misc/wifi/wifi_board_config.ini`, the file the Wi-Fi driver reads at load, only when it is missing (DJI's `dji_network` has not created it yet), as a copy of the stock `/vendor/firmware/wifi_board_ww.ini` (what `dji_network` copies there itself); an existing file is never replaced or changed. | `tgd commit` writes only below the version dir plus `boot.rc`; index paths are validated; `boot.c` writes only the trigger pair; `host/core/src/persist.ts`; `host/core/src/g2root.ts` (the marker path from the contract, the name read back); `mods/analog/web/n3analog.ts`, `n3gps.ts` (contract paths and MD5 gate, stage, remount, verify, kill switch, restore); `mods/network` `board_ini()` (create-if-missing with `link()`, never over an existing file, never the directory); tests |
| I2 | No code of ours runs in `init`, `dji_sys`, `dji_network`, `adbd`, `dji_upgrade`. | the loader does nothing outside `dji_glasses`; only `tgd` sets `LD_PRELOAD`, only for `dji_glasses`; apps get none; `core.display`'s `read`/`ioctl` interposers are inactive in any process where it was not initialised (`dji_glasses`' children may inherit `LD_PRELOAD`); the boot trigger is one fixed command line that runs in `start_dji_system`'s domain and only calls `setprop` |
| I3 | Every failure of our code ends with the stock `dji_glasses` running. | `tgd` supervisor; tests |
| I4 | Missing or unreadable state means "not armed" / "paused". | `tgd boot`; tests |
| I5 | Only commit, cleanup (`finalize`/`settle`), rollback (`rollback`/`revert`) and uninstall remount `/vendor` read-write. They check the read-only remount on exit. | `vendor_ro()`; tests |
| I6 | State files are written atomically (tmp, fsync, rename, fsync dir). | `tgc_write_atomic` |
| I7 | Bounded flash writes: ring log of 2 × 256 KiB, rate-limited; no per-frame files. | `tgc_log` |
| I8 | One kernel-memory write per boot, only after every boot gate of `tgd boot` has passed (kill switch, boot mode, firmware build unchanged since install, BACK bypass, attempt ladder): it clears the enforce byte of `selinux_state` through `/dev/mem`, only at a firmware-matrix address whose word has the expected signature. A bypassed or skipped boot writes nothing. A failed switch (no address matches, `/dev/mem` not openable or mappable) starts no session, keeps the stock UI and counts as a failed start, so the attempt ladder pauses boot start after repeated failures (`last_boot`: "skipped: SELinux switch failed"). A host switches a stock-booted Goggles 3 the same way (busybox `devmem`) once, when its ADB connection opens, independent of those gates (a BACK-bypassed unit is switched when a host connects); a reboot resets it. The root tools' connections (the N3, a Goggles 2) skip the switch: the addresses are the Goggles 3's, those models never install or run the mods, and their root shell answers under enforcing. Where no address matches, the host writes nothing and refuses what needs permissive; the kill switch (`never`, a state file) is still tried (host-tested only). | `tgd` `selinux.c`, called once in `session.c` after the gates; addresses from `contract/firmware.json`; tests |
| I9 | Every directory has the mode and label the contract gives it (`contract/device.json` `tree`), however it was created first. tgd creates and repairs them at commit and at every start, with umask 022; host code creates only the upload stage (with the same mode). Symlinks in the tree are refused, never followed. | `device/runtime/tgd/tree.c`; tests |
| I11 | The USB mode changes the gadget only through init (`boot.rc` actions on `dji.tinkerglass.usb` and `sys.usb.config`), only in a boot session after every boot gate (BACK bypass included), and only once `tg-usbd`'s endpoints exist; if it does not bind, the previous mode comes back. DJI's functions are linked unchanged and never opened (no `ep0` of theirs, no `bulk4` access); our extra `none` action removes our links, so DJI's own modes come back clean. | `tgd` `usb.c`, `boot.rc`, `tg dev build`'s check of `boot.rc` against the contract; validated on hardware |
| I10 | The MCU head-attitude stream is switched only by the hub's IMU helper and stopper, with only the two fixed payloads, and every way the stream ends sends the stop (a forgotten stop writes a router error per packet into `/blackbox`: unbounded flash writes). | `core.hub` (`mcu.h` has no other command; the helper stops on unsubscribe, hub exit and hub death; the hub's stopper after a helper death; the `run/hub/imu_on` marker checked at every hub start and by `tgd` at the end of a session); tests |
| I12 | The O4 radio is changed only in its RAM, only by the `analog` mod's service, and only where the radio's firmware has the expected words. The program added there has no command to transmit. Every way out of analog, a crash of the picture and a killed service included, restarts the radio with DJI's firmware; a power cycle does too. | `mods/analog/view/service.c`, `load.c`, `hook/hook.c`; `mods/analog/test/service.test.ts` |

## Recovery ladder

| Level | Trigger | Needs | Result |
|---|---|---|---|
| 1 | `dji_glasses` crashes | nothing | restarted; 3 crashes in 120 s → stock menu |
| 2 | the start never becomes healthy (35 s) | nothing | stock menu; the log names the suspected module |
| 3 | 2 boots in a row that never became healthy: not healthy, a crash loop, a hang, or anything that ends the boot within the 35 s before the health check (a power cut, a switch-off, a kernel panic); a stop, reboot, power-off or update from a host never counts | nothing | boot start pauses until re-armed |
| 4 | tap BACK repeatedly from power-on until about 25 s in (the stock menu shows from ~10 s, `tgd boot` looks for BACK at ~17–20 s; under enforcing it sees key events, not a held key, since the policy blocks `EVIOCGKEY` and the keys have no autorepeat) | the goggles | stock menu for this boot |
| 5 | the app: Stop, start at power-on off, Uninstall; `tg boot never` (the kill switch: no start at all, also refused from the host, until `tg boot on` or `off`) | PC/phone + USB | stock menu |

**Health** = 35 s after start, the `dji_glasses` that `tgd` started is still running and the loader
reports that every expected module initialised. Frames pushed by the UI are logged but not
required: with the screens off (presence sensor) the UI may not render. A boot session counts
as a boot attempt until it is healthy or a host stops, reboots, switches off or updates it. After
the health check, everything `tgd` sees falls back by itself; what ends a boot with none of our
code left to notice (a panic, a hang, a power cut) no longer moves the ladder. Such a failure
(see Known gaps) would loop without pausing boot start, but each boot runs long enough to turn
tinkerglass off on the goggles (the settings menu), from the app, or with BACK at power-on.

**Suspect** = the module whose `tg_mod_init` was running when the process died (breadcrumb), else
the library that contains the crash address (best effort, recorded by the loader's signal
handler).

## N3 root ADB (host only)

Goggles 3 gets root ADB from DJI's own DUML command (`tg adb`, the firmware's `cmd_id` in
`contract/firmware.json`). The N3 answers no such command, so TWGlass uses the stock log-export
handler of `dji_blackbox`: the request carries a client string, and the handler runs
`busybox df | grep <string>` with `system()` as root in `u:r:dji_services:s0`. The string is not
quoted, so a `;` ends the grep and the rest runs as a command line. The frame values and the
dedup prefix are the N3's `root` entry in `contract/targets.json` (sender `0x0a` only,
`dji_blackbox` at `0x5d`, command set `0x19`, id `0x31`); `host/core/src/blackbox.ts` builds the
payload and reads the one-byte reply (`0x00` and `0xe8` mean the shell ran, `0xd7` busy, `0xe0`
no handler on that build).

`tg adb` and the site's **Enable USB debugging** send one frame: `setprop service.adb.root 1`,
`setprop sys.usb.config none`, then `rndis,mass_storage,bulk,acm,adb`. That is session-only:
the unit re-enumerates with the ADB interface and a power-cycle returns it to how it booted.
No partition and no stock file is touched. The page refuses a firmware other than the tested
`01.00.0900`; the CLI asks first and needs `--yes` for a version the contract marks untested.

`tg adb --persist` keeps it across boots with the same `/cache/upgrade_test` hook that carries
the G3 boot start: it writes `persist.sh` there plus the tag pair naming it, and the script
re-arms the pair (the stock reader deletes both before running) and switches the USB gadget
about six seconds after boot. `tg adb --remove` deletes the script, the pair and stops. A saved
command that is not this script is left alone, as `tgd` does for DJI's own pending
`upgrade_test` resume. Because the N3 runs no `tgd`, nothing else re-plants it: clearing
`/cache` or updating the firmware loses it, and `tg adb --status` says what is armed.

**Host-tested only.** No physical N3 has confirmed the handler on `01.00.0900` from this code,
the ADB configuration, or a boot with the script armed. The open projects report both working
on that release ([OpenDJI](https://github.com/LAP87/OpenDJI) `tools/duml/exp_blackbox_rce.py`,
[OpenN3Display](https://github.com/nitinbngowda/OpenN3Display) `enable_adb_session` and
`install_persistent_root`, and the E420Z finding cited there). Test on a unit you can
power-cycle and, if a boot goes wrong, plug into a computer to clear `/cache/upgrade_test`.

## Goggles 2 root ADB (host only)

The Goggles 2 picks its USB mode at boot from a marker file, `/data/enable_uvc`: with it the
unit starts in the diagnostic mode that carries an ADB interface, without it in the normal mode
with the vendor interfaces. **Enable root ADB** in the site and `tg adb` write that marker, and
`tg adb --remove` deletes it and restarts the goggles. There is no session-only form on this
model: the marker is permanent until it is removed.

The writer is the wireless module's network-name command (`cmd_set 0x07`, ids `0x07`/`0x08`,
module `0x1b` in `contract/targets.json`): the module passes the name it is given to a shell line
without quoting it, so a name that carries `touch /data/enable_uvc` and `sync` runs them. This is
the same kind of vendor plumbing as the N3's log-export handler, and the procedure is the one
[Twotoz/GxVRX](https://github.com/Twotoz/GxVRX) documents and ships for Goggles 2. TWGlass writes
its own frames and script from the contract; no GxVRX code is included.

The firmware gate is hard: the version reply's byte 19 (`firmware_minor`) names the build, and
only `V01.05` (`10.00.70.96`) is listed as taking the procedure (`V01.14` is not). A reply that
names a build the contract does not list at all is refused as "not a Goggles 2 build", so another
model that happens to answer the same request is never written to. Anything else is refused
before a single write. The network name is read first and must have no quote or line
break (otherwise it could not be put back); after the two command lines the original name is
written again and read back, and a failed restore is an error that says the name is still the
command line. **DJI's updater does not see the goggles while root ADB is on**: remove the marker
and reboot before updating the firmware.

**Host-tested only.** No physical Goggles 2 has run this from TWGlass; the version gate, the
write order and the restore are covered by `host/core/test/g2root.test.ts` with a simulated USB
device. Test on a unit you can power-cycle and whose network name you can set again by hand.

## Boot start (opt-in)

On fw 01.00.1600 init reads no rc from writable storage: it parses `/init.rc`,
`/init.environ.rc`, `/init.devtmpfs.rc` and `/system/etc/init` only. It does run a caller-controlled command line, though: `product_debug_config` runs
`start_upgrade_test.sh -r` on every boot, `upgrade_test load_cmd` reads
`/cache/upgrade_test/upgrade_info` and `UP_INFO_BLK_UP_TEST_SAVED_CMD`, deletes both and runs the
string as root in `u:r:start_dji_system:s0`. `tgd` plants exactly one fixed command there,
compiled into the binary and never read from a file:

```
/system/bin/setprop ctl.loadrc /vendor/tinkerglass/boot.rc; /system/bin/setprop dji.tinkerglass.boot 1; : upgrade_test
```

`ctl.loadrc` makes init parse `/vendor/tinkerglass/boot.rc` in RAM (synchronously, in the
property-service thread; a runtime-loaded `on property:` action matches later property changes),
and `dji.tinkerglass.boot=1` starts `tinkerglass_boot`. `tgd` is labeled `dji_services_exec`, so init's
existing transition runs it in `u:r:dji_services:s0`. Every failure (missing or mismatched
trigger files, missing rc, mislabeled binary) ends with init doing nothing: the stock UI runs.

`tgd boot` leaves the stock UI alone unless: armed, kill switch off, `bootmode` 0 (a charger boot
is not ours), `/data/dji/amt/state` not an aging mode, firmware build unchanged since the
install, BACK not held, fewer than 2 failed starts, and then the switch to permissive SELinux
succeeds (I8; after a failed one the next boot tries again). Every early exit decides what the
*next* boot finds, because the boot that used the trigger consumed it: retry after a bypass or an early
error; nothing after disarm, the kill switch, a firmware change or the attempt ladder.
If boot cannot take the install lock immediately, it leaves stock running for that boot. It
does not wait past the BACK window or race an uninstall to replant the trigger. Unless the
installer re-arms it, the consumed trigger stays absent until a host restores boot start.

The two files are derived state: `/cache` is wiped by the stock clean-log path, by factory/aging
scripts, by `fs_mgr` on a mount failure and possibly by an OTA. `tgd boot` plants them before it
touches the UI (so a crash during the start retries once), a manual `tgd start` repairs a wiped
`/cache` while armed, and `tg boot off`, `tg uninstall` and a commit without a `boot_rc` all remove
them. The kill switch keeps an armed trigger: the next boot still runs it and starts `tgd boot`,
which exits before touching the UI and plants nothing (the stock reader already consumed the
files), so the boot after that is plain stock. That lets the first boot on new hardware prove the
handoff without taking over the stock UI.

`tg boot never` is that kill switch (`tgd safe on`, after stopping a running session); `tg boot
on` and `tg boot off` end it, in an order where no step in between
allows more than the end state: `off` disarms (removing the trigger) before the kill switch goes;
`on` lifts it only right before arming (tgd refuses to arm while it is on) and puts it back if
arming fails. tgd itself is unchanged: `arm`, `disarm` and `safe on|off` are its commands.

The same tag carries DJI's own saved command (upgrade_test's resume after a reboot). When the
stock reader would run a command that is not ours on the next boot (the tag names a size, the
block holds that many bytes with the marker, and it is not our payload), `tgd` neither overwrites
nor removes it: `tgd arm` refuses ("power-cycle once"), a session start skips the plant and logs
it, and that boot belongs to DJI. A missing or damaged pair runs nothing and is simply replaced.

Known gaps: an interrupted charger boot can lose the trigger. Switched off on USB, the unit
boots into charger mode, where the stock reader consumes the trigger at ~5 s and `tgd boot`
plants it again milliseconds later; powering on within that window leaves the next boots stock
until a host session (`tg arm`, `tg start`) plants it again. Safe, but boot start silently
stops. Also: the unit once panicked (`hung_task`, the only panic in more than a hundred recorded
boots) about two minutes after an install had restarted the UI twice within two seconds: DJI
daemons hung in `optee_open_session` from 10 s after a stock `dji_glasses` was SIGKILLed 1.5 s
into its start. Not reproduced, cause not proven. A panic that late in a boot does not pause
boot start (see Health). `tgd` never stops a `dji_glasses` (stock or ours) that started less than
15 s ago (`ui_settle_s`): it waits, except on an orderly power-off. In-process mods need the
restart: `LD_PRELOAD` is read only at exec, and the trigger runs ~11 s after the stock UI started. If `tgd` itself dies after stopping
the stock UI, nothing restarts the stock UI for that boot (the counter catches it on later
boots when it happens before the health check; later, it is a failure none of our code is left to
notice, see Health); stop sessions with `tgd stop`, never `setprop ctl.stop tinkerglass` (init kills the whole
process group and the UI stays down until a restart). An rc failure can't loop the unit: the
services are not `critical`, syntax errors are skipped, a missing or mislabeled `tgd` is simply
not started. The one write that could stop a boot is damage to `/vendor` during an rw window
(first-stage init loads the SELinux policy from `/vendor/etc/selinux`), which is why rw windows
stay short and verified.

## Validated vs. not yet validated

Hardware results are on fw 01.00.1600, those of rows that start with N3 on one Goggles N3 with
01.00.0900. `contract/firmware.json` also lists 01.00.0900 and
01.00.1500 as untested: the ADB and SELinux values (one set for every firmware) are reported
working there; nothing of tinkerglass is validated on them and boot start is off.

| Item | Status |
|---|---|
| tgd install transaction, boot decisions, supervisor, fallback, RAM installs, directory tree | host tests (`device/runtime/tgd/test`, `host/core/test`) |
| TS planner ↔ C index parser | host test |
| Schema 3 platform / firmware compatibility gate | host-tested, including rejection before device operations; uses the build's fixed platform target, not device detection; **not yet validated** on hardware |
| ADB enable over DUML (`tg adb`) | **validated on hardware** |
| SELinux mode detection and the host's permissive switch (busybox `devmem`) | **validated on hardware** (while enforcing, reading the mode is denied: that denial is what "enforcing" looks like) |
| `tgd boot`'s permissive switch (I8) | **validated on hardware** (a normal boot switches before the modded UI; a charger boot and a BACK-bypassed boot write nothing and stay enforcing); host-tested against a fake `/dev/mem` |
| RAM install: tgd mounts the tmpfs, labels on tmpfs files, empty mount point created once | **validated on hardware** |
| Downgrade (developer mode: install the site's bundle when it is older than the installed version; same transaction as an update, the older `tgd` runs the commit) | the offer is host-tested (`host/core/test/plan.test.ts`). **Validated on hardware** (fw 01.00.1600, 2026-12-09): 0.3.1 → 0.3.0 with the same mods, healthy at 35 s, `/vendor` read-only, a changed setting kept. Not tested: a failing downgrade and its rollback, and crossing 0.3.0 downwards, where the settings in `/data/tinkerglass` would stay unread by a version that keeps them in `/data/vendor` |
| Development-site update tried over an existing install | host-tested for RAM target, boot state and no `/vendor` remount; restored install after reboot and web UI **not yet validated** on hardware |
| Sessions: health, stop, restart, crash fallback | **validated on hardware** |
| Real install on `/vendor`: atomic swap, labels, `/vendor` read-only afterwards, natartos removed, `/vendor` otherwise byte-identical to stock | **validated on hardware** |
| In-place switch with a running executable on `/vendor` | **Validated on hardware for the earlier lease-probe build**: the old executable stayed linked at its published path and `/vendor` remounted read-only. |
| Same-content reinstall of the running version | **validated on hardware** (2026-12-07, stack build v0.3.0-c02ab090): healthy at 40 s, `/vendor` read-only, boot start armed. That build withdrew old versions to `.retired-*` instead of deleting them; immediate deletion of idle versions and of such leftovers is **not yet validated** on hardware |
| First install of this design over a version installed by the earlier `tgd` | **validated on hardware** for the build that withdrew versions (2026-12-07): the previous version was renamed to a `.retired-*` entry and `/vendor` remounted read-only. Immediate deletion **not yet validated** |
| `/vendor` remounts during an install, and `tg` commands run in parallel with it | **validated on hardware** (2026-12-07): only two `EXT4-fs (mmcblk0p15): re-mounted` kernel lines (the finalize after the install), no umount; two parallel `tg status --json` and a `tg config` all exited 0 with no lock error. SELinux was permissive for the whole run, so the install lock under enforcing is **not tested**; rollback and revert are **not tested** on hardware |
| Deletion of idle versions and leftovers, a busy executable or mapping-only version kept, low space (refused during a RAM try), a full RAM try, uninstall with a busy version | Host-tested only; the tests simulate free space, the tmpfs and its underlay. **Not yet validated on hardware.** The accepted race (an external exec resolving a path just before the lease probe) is not tested |
| One install receipt (a failed swap leaves current unknown, a commit over an unsettled update keeps its rollback target), receipt-aware low-space cleanup, boot rc preserved on pre-swap failure, identical receipt sync failure, refusal of a broken rollback index, a switch target pinned through concurrent commits | **Host-tested only**, not validated on hardware. The reinstall results above predate these changes. |
| Upload isolation and first-install cleanup, incompatible bundles refused before install, identical retries preserving rollback, health bound to the loaded directory, stale `settle`/`revert`, boot-setting and read-only failures | Host-tested only, including both host/bundle pairings against the previous protocol. **Not yet validated on hardware.** |
| Session admission racing uninstall; boot skips a contended install lock without waiting for a late BACK window | Host-tested only. Shared locking from the boot domain, the skip and the subsequent trigger state are **not yet validated on hardware**. |
| Mods and host sessions in `dji_services` | **validated on hardware**, under enforcing (before sessions became permissive) |
| Boot start: `ctl.loadrc` of the runtime rc, its `on property:` action, `tgd boot` in `dji_services` | **validated on hardware** (kill-switch boot; a boot that takes over the UI, 2026-12-06) |
| `tg boot on\|off\|never` (the order of arm, disarm and the kill switch) | host-tested (`host/core/test/install.test.ts`, against the host `tgd`); **not yet validated** on hardware |
| Labels persisting across a reboot, nothing starting by itself | the old tree in `/data/vendor` did **not** keep them on one unit (01.00.1600: relabeled to `vendor_data_file` at every boot, boot start fell back to the stock UI) but did on another 01.00.1600 unit (cause unknown); `/data/tinkerglass` keeps them: **validated on hardware** (01.00.1600, 2026-12-08: a 0.3.0 tree moved by the commit, then a power-cycle started the platform by itself) |
| `tg reboot` / `tg shutdown` from a host session (hub, link and apps stop first; `sys.powerctl reboot`, or SysMode level 6 as the power button) | **validated on hardware** (2026-12-01): back on USB ~20 s after a reboot; switched off like the stock power-off (charger mode on USB), on again with a normal press. A kernel power-off (`sys.powerctl shutdown`) is not used: the power MCU then ignored the button until a 30 s press |
| Reboot / power-off over the control link, the web app's only way (core.link's `power` writes the same `run/power.req` as `tgd power`) | host-tested (`device/core/link/test`); **not yet validated** on hardware |
| Reboot / power-off from the settings System page (writes the same `run/power.req`) | host-tested (`device/core/settings/test`); **not yet validated** on hardware |
| Bypass key at boot | **validated on hardware** (BACK taps at power-on: stock menu for that boot; tested by hand, recorded 2026-12-01) |
| ADB enable while the UI is stopped or crash-looping | **not yet tested** (expected to work: the handler runs in `dji_network`) |
| core.display detour, GUI-hide lease, `EVIOCGRAB` block | **validated on hardware** |
| Background suppression while a shown GUI lies over an app's picture (layer opacity only; visibility and key focus untouched) | **validated on hardware**: background gone, OSD shown during the stream, menu and BACK work afterwards; unit host-tested (`device/core/display/test/bgsupp.test.ts`) |
| Key filter in core.display | host-tested (`device/core/display/test`); **not yet validated** on hardware |
| core.display's `double_tap` setting (GOT filter on libapp_util's two Real View toggles) | host-tested (`device/core/display/test/doubletap.test.ts`); **validated on hardware** up to DJI's toggle (2026-12-11, RAM session, taps sent as a `test:7` bus message): both slots patched, a tap reaches DJI's toggle when on and is dropped when off, the setting changes live from `tg config` and the console, also during a PC Display lease and with the console open. Real View itself did not open (DJI refuses it while the proximity sensor reports the goggles off the head), so a tap closing an open Real View with the setting off is **not yet validated** on hardware |
| core.menu: entries from manifests, apps started with fork/exec | **validated on hardware** |
| core.menu: entries available during liveview (no enable outlet copied from Wireless Streaming) | **validated on hardware** outside liveview (the entry opens the console); **not yet validated** during liveview |
| UI toolkit and settings app (self-drawn frames on the video plane, buttons, screenshots, save, reload) | **validated on hardware** |
| Popup mode (the settings card drawn by the UI itself through core.display, live GUI around it, BACK closes it; each frame copies and redraws only what changed) | **validated on hardware** under enforcing; the frame protocol (`tg_popup.h`: changed area, seqlock) host-tested (`device/core/display/test`) |
| Console key (core.display: LEFT on the home screen, gated on the root's focus being its `DuOSDView`, opens the console through a launch request; LEFT in DJI's menu, drawers, quick bar and dialogs passes untouched) and the popup's slide-in from the right edge | key filter and slide host-tested (`device/core/display/test`), `TG_LAUNCHED_BY` of its requests host-tested (`device/core/menu/test`); **not yet validated** on hardware: that LEFT does nothing in stock on the home screen, the gate in each of DJI's menus, panels and dialogs, the `console_key` setting turning it off live, and the slide's look |
| Console key held (`"key": "left_hold"` on a mod's menu entry; core.display's `HOLD_MS`): a tap opens the console at its release, a hold of 500 ms that entry; without such a mod LEFT acts at the press as in the row above | key filter host-tested (`device/core/display/test/keyfilter.test.ts`), the settings file's `hold` line in `host/core/test/plan.test.ts`; **not yet validated** on hardware: the joystick's repeats, and what DJI does with Left over the live picture |
| Music mod (`mods/music`), the goggles' Bluetooth: DJI's `sprdbt_tty.ko`, `hciattach`, a `dbus-daemon` of its own, `bluetoothd-main` (BlueZ 5.37) | **validated on hardware** (2026-12-25, one Goggles 3, RAM install, permissive): these four in this order bring the radio up within 4 s; the services use about 7 MB, and 110 MB stay available while a song plays. After `bluetoothd` ended, a second one found no adapter until the goggles were switched off and on, so the mod never ends them. Its folder and socket are in RAM; pairings are kept in `data/music/bluetooth`, and DJI's `/data/misc/bluetooth` is not touched |
| Music mod, `bluetoothd-main` corrected in a RAM copy (`bt_fix.h`, refused as a whole when one of the words there is another) | places and words compared with 01.00.1600's file, the change itself host-tested (`mods/music/test`). **Validated on hardware** with AirPods Pro (2026-12-25): they connect, which they did not with DJI's program; Music switched off and on five times and three times in quick succession, and they were back and playing after 4 to 10 s each time, with no channel left behind in the kernel (before the correction the second start failed until the goggles had been off); the volume sent at the start was confirmed by them. No other headset tried |
| Music mod itself: search, pairing, connection, SBC stream, player, songs, screens, switch, Home status | host-tested (`mods/music/test`), the D-Bus side on a PC against a stand-in for BlueZ. **Validated on hardware** (2026-12-25, AirPods Pro, 44.1 kHz, bit pool 53): paired on the goggles by their owner, who heard a 128 kbit/s MP3; after a restart of the goggles they connected 7 s after Music was switched on, without pairing; the player at the lower edge and the pairing card over DJI's home screen, both with the charge the AirPods told (L 87 %, R 86 %). The process took 3 % of one core with no screen open and up to 23 % with the player open. **Not yet validated:** other makes, the headphones' buttons, a volume changed on them, the player at the left and right edge, a song list longer than one song |
| Music mod, USB-C headphones through DJI's `libaudioclient.so` | layouts and calls read from 01.00.1600's own test program; **not yet validated** on hardware: the rate the socket takes, and whether plugging in is noticed |
| Music mod 0.3.0, a USB drive in the goggles' socket (`drive.c`): mounted read-only at `/tmp/tg-music-usb` while Music is open or on | host-tested (`mods/music/test/drive.test.ts`, the lists in `screens.test.ts`): which partition, none, one that cannot be read, one pulled out. 01.00.1600's kernel configuration has USB storage, SCSI disks, MBR and GPT, exFAT and FAT built in, its USB port changes to host by itself, and DJI's vold has no rule for USB drives. **Not yet validated** on hardware: whether the port gives a drive enough power, whether DJI's driver for phones (`usb_aoa`), which looks at what is plugged in first, leaves a drive alone, and the mount itself |
| Music mod 0.5.0, films from a phone (`phone.c`, `phone_card.c`, `wifi.c`): while the card is open or such a film runs, a page on port 80 of the goggles, and the Network mod asked for a link (`network up`), given back at the end with `network down --holder`. The phone's browser keeps the page and copies of the films | host-tested (`mods/music/test/phone.test.ts`, `wifi.test.ts`, also under ASan, UBSan and TSan): what is read through the page is what is in the file, also after jumps, a second film and a broken connection; requests of another page, for another host, too long or cut short change nothing; clients that leave their answers lying or take up every place do not keep the phone out; a film's copy is used only when it is whole, the next film follows only one that was seen to its end, and a page the phone has kept gives way to the goggles' own when that is another one, and in a browser to whatever else has their address; a link the mod did not bring up stays, one that was brought up anew because its settings changed is given back. **Validated on hardware** (2026-12-25, Goggles 3, RAM session, no aircraft), with the browser on a PC and the requests through ADB, not over the air: H.264 films at 24 and 60 pictures/s kept their time, the page's buttons worked, a phone that stopped sending was waited for and the film closed after 90 s. A network that refused the goggles was given up after 20 s, their own hotspot was up 30 s after the start, and it was off again when the program ended. With 0.4.0 the owner then sent ten films of 3 to 98 MB from their phone over the goggles' own Wi-Fi (2026-12-26): each had its screen 0.6 to 1.6 s after the phone had asked for it. **Tried in the iPhone Simulator** (2026-12-26, Safari of iOS 27.2) against `phone.c` on a Mac: films from Photos, and an MKV with its subtitles from Files, arrived as they are in the file, also with the phone locked and after its page had stood still for a minute. Safari's log has the screen kept on while a film runs and let go when it is over, with no audio session, which would draw headphones to the phone; Chromium 156 on a Mac does the same. 0.5.0 as an app on the home screen kept its shelf when it was closed by force, went on with a film from its copy, and read a film of 2.1 GB back byte for byte; its page took up to 230 MB while it copied that one. It also opened without the goggles, but not from a page that a request of its own had stored, so it compares the page's number instead. That was tried in macOS's WebKit only: it opened without the goggles, found them, took a newer page once, and gave way to another server at the same address. On the owner's Goggles 3 0.5.0 showed the hotspot's new name and password, and its page arrived whole over the USB cable (2026-12-26). **Not yet validated:** 0.5.0 with a real phone, any Android phone, the speed and reach of the Wi-Fi, a real iPhone that locks itself or saves its battery, headphones paired with both the phone and the goggles, and O4 beside it |
| Music mod 0.4.0, films a phone stored lying or upside down (`film_picture.c`) | host-tested (`mods/music/test/films.test.ts`): each way it can be held, from the file to the panel. **Validated on hardware** (2026-12-26, Goggles 3, RAM session): 1920×1080 at 60/s and 3840×2160 at 30/s, both held upright, and 1920×1080 at 60/s upside down stand right in `tg dev snap`; of 300, 150 and 300 pictures in 5 s none, none and one came late, by 1 ms. The decoder shrinks 3840×2160 to 1080×608 by itself. To turn a picture costs up to 3.5 ms of one core on top of 3.5 ms |
| Music mod in flight: Bluetooth at 2.4 GHz beside the O4 receiver, processor load beside the video, the player over the live picture, the SD card while DJI records on it, DJI's phone link after the mod used the chip | **not yet validated**; the mod's README says to try it close by first |
| Music mod 0.2.0, films: DJI's hardware decoder through `libduml_hal.so`/`libduml_vcodec.so` (`film_decoder.c`), in a process of its own that ends with the film | **measured on hardware** (2026-12-25, one Goggles 3 01.00.1600, a test program): 1080p H.264 with B-frames 273 to 337 pictures/s, H.265 374, 10-bit H.265 347 (it comes out with 8 bits), 3840×2160 H.265 99, or 104 shrunk to 1920×1080 by the decoder; the pictures are bit for bit ffmpeg's. The smallest that gave a picture were 48×48 in H.264 and 176×144 in H.265; 160×120 in H.265 and smaller gave none and are refused. It takes at most 20 picture buffers, and they come from the 430 MB carve-out, not from the 460 MB the system runs in. Closing the decoder is not safe on this firmware, hence the process |
| Music mod 0.2.0, films: reader (MP4, MOV, MKV), subtitles, sound, scaling, clock, film screen, list | host-tested (`mods/music/test/films.test.ts`) against ffmpeg's own reading of the same files, with 900 damaged copies in each run and 200,000 more by hand under ASan and UBSan, and with 360 random sequences of keys. **Validated on hardware** (2026-12-25 and 26, Goggles 3, RAM session, permissive, AirPods Pro connected, no aircraft): 1920×1080 at 24/s with B-frames and AAC 23.8 to 24.2 pictures/s, 31 % of one core; 1920×1080 at 60/s, 24 Mbit/s, 59.97 to 60.08/s, 44 %; 3840×1608 10-bit H.265 23.9 to 24.1/s, 23 %; 1280×534 at 24/s with MP3 sound, 32 %. The film's process took 14 to 36 MB, and 79 to 92 MB stayed available. After a film's first 5 s at most 1 picture in 120 came later than its time, by up to 4 ms. Pause, the end after ten minutes of it, jumps, the fast search, whole, wide and stretched picture, subtitles from a file, the headphones and their charge on the bar, going on where a film was left, and the end of a film, also after a pause in its last second, looked right in `tg dev snap`. A film's process that was stopped by SIGSTOP was ended after 10 s, and the list came back. The installed version, started at boot, played a real film from the SD card (2026-12-26, "Tears of Steel", 1920×800 H.264 at 24/s with MP3, 12 min 14 s, Indonesian and English subtitles from files): in 21.5 s its bar went from 1:11 to 1:33, the subtitles stood in their scenes, and the owner, who watched it with AirPods Pro, found the sound good. **Not yet validated:** headphones taken away during a film; the goggles staying on without USB power (`awake.c` logged its work); films from the internal storage; an aircraft that connects during a film |
| Settings applied through `run/reload.req` from the web app | host-tested; **not yet validated** on hardware |
| Launch requests (`device/sdk/tg_request.h`: one file each, claimed by rename) from the console, tgd, core.link and `tg dev open`; apps the console starts after a change that needs a reload (`run/launch.after-*`, handed to the new UI once it runs) | host-tested (`device/core/menu/test`, `device/core/settings/test`, `device/core/link/test`, `device/runtime/tgd/test`); **validated on hardware** for `tg dev open pcdisplay` and the console's Apps toggles (Screen Cast, Network), in a permissive session (2026-12-07); **not yet validated** from core.link, for apps started after a reload, or under enforcing (SELinux: core.menu renames files in `run/menu/` it did not create) |
| tinkerglass console (core.settings opened with `tg dev open core.settings`): Home with status pills and LIVE footer, Apps, Settings, a mod's setting toggled live and confirmed by `tg config` | **validated on hardware** (2026-12-07, permissive session); the setting changed back afterwards. A reload-requiring change, Logs and the physical-key route More > tinkerglass **not yet validated** |
| The console's Mods list (Apps and Settings merged: a page per mod with its switch or app first, its status, its settings, read-only strings), and the Network mod's failure readings on it | host-tested (`device/core/settings/test`, `mods/network/test`, frames rendered on the host); **not yet validated** on hardware |
| PC Display from the console's start: `tg dev open pcdisplay` starts the bridge, core.display hides the GUI plane, BACK ends it (bridge log "Back clicked", GUI plane restored, Home again) | **validated on hardware** (2026-12-07, permissive session); no PC connected, so the status pill's Ready, Serving and back to Ready is **not yet validated** |
| Loader health reports: written at the first frame and at 10/20/30 s only, nothing in between (flash wear) | **validated on hardware** (2026-12-07): polling `run/health` every second for 60 s after a start showed changes at the first frame (about 7 s) and at 10, 20 and 30 s, and none in a later 40 s window |
| PC Display: bridge, hardware decode, display output, BACK exit, also under enforcing | **validated on hardware** with eyepiece-pc 0.3 |
| Mod proxy (`tg mod proxy`): caching, release pinning, rate limit and attestation storage for GitHub mod releases | host-tested against a stubbed GitHub (`host/proxy/test`); no client uses it yet; proxy credentials make accessible releases available to every proxy user |
| Background mod: uploaded picture | **validated on hardware** |
| Background presets (shipped JPEGs served by the mod), live refresh | host-tested (`mods/background/test`); **not yet validated** on hardware |
| OSD Fonts (`osd_fonts`): own atlases for the Betaflight/INAV overlay (`font`, `icons`) | **validated on hardware** with an aircraft sending a Betaflight OSD: text and symbol layers composed on the goggles, the live switch between them and back to DJI's; the INAV canvas **not yet validated**; composition and damaged packs host-tested (`mods/osd_fonts/test`) |
| OSD Fonts (`osd_fonts`): glyphs of the goggles' four OSD text faces from an atlas (`goggles_font`) | bundled atlases **validated on hardware** as a separate library (DJI's spacing kept, icons and other fonts untouched, `dji` serves nothing); atlas checks host-tested (`mods/osd_fonts/test`); upload from the app and both parts active in one UI **not yet validated** on hardware |
| Aircraft List (`aircraft_list`): rows of DJI's Select Aircraft list hidden by returning NULL from the list's `At` for a hidden row, which the radio group skips; DJI's table, row count, selection (`OnGet`/`OnSetToSetUavType`), pairing and the remote controller's switch untouched, and rows other mods add (`analog`'s ANALOG) kept; the row the radio mark is on (`OnGet`'s answer, ANALOG while `analog` is on) stays listed when hidden | view host-tested (`mods/aircraft_list/test`); offsets and types from the 01.00.1600 dump and the stock UI's own start log. **Validated on hardware** together with `analog` (RAM session, several types hidden): the ANALOG row present, an aircraft at table index 7 shown as the second row switched to its type (141), the radio mark on the right row, ANALOG started analog; so the radio group keeps table indices across skipped rows. The earlier mechanism (wrapping `Size`, `At` and the selection, rows renumbered) was validated too but made `analog` refuse to install. Keeping the marked row by `OnGet` instead of DJI's selected index (+0x230) is **validated on hardware** too: with `analog` on, an aircraft hidden after it was selected is gone from the list and only ANALOG carries the mark. With every aircraft hidden and the mark on ANALOG that left the list empty (no tile for ANALOG to copy); DJI's selected row now stays then (host-tested, and **validated on hardware**: the list shows that aircraft and ANALOG). |
| Sounds mod (sets, live setting with preview, volume slider) | **validated on hardware**; loudness per volume step not yet judged by ear |
| Settings console button sounds via core.display and DJI's buzzer player, including the home shortcut | host-tested; **not yet validated** on hardware, including with the sounds mod disabled, muted or changing settings |
| Sounds mod: Apply to all sounds (wrapping `gs_buzzer_playback`: volume and Off for every buzzer note) | **validated on hardware**: the wrapper is in place (libapp_util's GOT slot points into `sounds.so`), and by ear the recording click follows the volume and is silent with Off |
| Analog (`analog`): loading the radio on the goggles, picture (NTSC, colour), search, channel change, leaving to O4 and back, recording, the Album, the no-signal message | **validated on hardware** on the bench (2026-12-08, one transmitter on R6): an O4 Pro air unit linked after analog. Since then the files moved to the data tree: there only the start and the picture are validated |
| Analog: the best of the four antennas, the slow DC correction | **validated on hardware** on the bench (2026-12-08): 120 starts and channel changes, 24 changes of gain and 60 s of picture without a lost sample, 1043 changes of antenna; after the changes for a running O4 aircraft again 60 starts, 24 changes of gain and 60 s; host-tested (`mods/analog/test/antenna.test.ts`) |
| Analog: in flight | one short flight close to the pilot (2026-12-08, one battery): good picture |
| Analog: from O4 to analog while the O4 aircraft stays on | **validated on hardware** (2026-12-08): 12 of 12 radio starts did not link with the aircraft; 5 of 5 switches from a running O4 picture needed one radio start, about 5 s; also by hand from the menu |
| Analog: the NEON channel filter and combiner look up 16 phases at a time, the decoder uses combined multiply-add instructions, `analog_view` is built for the Cortex-A55 | Host-tested (`iqlp_test.c`, `mrc4_test.c`, `picture_test.c`). An offline comparison with the previous build and with plain C gave the same phase bytes, fields and pictures for synthetic NTSC and PAL with noise in three picture sizes. CPU load and heat on the goggles: **not yet measured** |
| N3 Analog: 20 MHz with both antennas on the second scan slot, the offset tracker, queued requests, start and search | host-tested (`mods/analog/test/n3-*.test.ts`, a simulated radio) and **[validated on hardware](#n3-analog-receiver)** on the bench (2026-12-25): a whoop on R1, a bench transmitter on 45 channels, 300 s without a break |
| N3 Analog: fields on the display's video layer with the Goggles 3 scaler | host-tested (`n3-field-layer.c`, `n3-video-layer.c`); NTSC at 4:3 **validated on hardware** (2026-12-25, 42 s with a whoop); PAL, 16:9 and Native 2x: **not yet validated** |
| N3 HDZero radio setup with `/vendor/modem_firmware/sparrow2` linked to another aircraft set (`wa020`): OMC slot check at `0x88c` fails (`0004b104 0001bc59`, expected `00028781`) | **validated on hardware** (one N3 `01.00.0900`, build `29024`, 2026-12-27): forcing the verified `za530_lite` image set for N3 too, like G3 already did, made `SETUP OK` and `die=Sparrow2-HDZero-RX` with `[rf-switch] modem_set=/vendor/modem_firmware/sparrow2/za530_lite`; `set-mode digital` restored `Stock-O4-Digital`. Analog with `za530_lite` looped USB reads (`site=5 0xe0000005`) until `cp_nvram.bin`, `rf_nvram.bin` and `share_info.bin` were staged from the same `za530_lite` set instead of `/cali` (from active `wa020`); then Analog streamed stably and HDZero still started |
| N3 HDZero: 540p60 Narrow on the CPU, on the video layer | host-tested (`mods/hdzero/test/n3*.test.ts`) and **[validated on hardware](#n3-hdzero-continuous-receiver)** on the bench (2026-12-25, one camera on L4, 45 s at 60 pictures a second); other channels and Search with a camera: **not yet validated** |
| N3 HDZero: the edges of the radio's 1 ms window | host-tested (`n3-offset.c`) and on recordings of the N3; on the goggles it runs since 2026-12-25, with a hand moving fast: **not yet validated** |
| N3 HDZero: signal card, battery and flight controller OSD | host-tested (`mods/analog/test/n3-card.test.ts`, `mods/hdzero/test/osd_test.c`, `n3-session.c`) and **[validated on hardware](#n3-hdzero-continuous-receiver)** (2026-12-25, one camera, over USB) |
| N3: no sleep while Analog or HDZero is open | host-tested (`mods/analog/test/n3-awake.test.ts`); DJI's idle manager held busy and given back: **validated on hardware** (2026-12-25, over USB); two minutes without USB: **not yet validated** |
| N3: the ANALOG and HDZERO rows in Switch Aircraft | host-tested (`n3-switch-aircraft.test.ts`) and **validated on hardware** with keys over USB (2026-12-25) |
| N3: DJI's menus and its recorder over Analog and HDZero | host-tested (`mods/analog/test/n3-dji-keys.test.ts`, `n3-static.test.ts`, `n3-video-layer.c`, `n3-display-hold.c`, `n3-menu-buttons.c`, `n3-menu-input.c`) and **validated on hardware** with keys over USB (2026-12-30): both menus over an analog test transmitter (NTSC), over a recorded HDZero signal and over both receivers without a signal, at 60 fps of analog video with a menu open. Analog clips of 7 and 24 s run within 0.3 % of the transmitter's frame counter. The recording ended with the mode, DJI's 50 fps came back after each, and neither recorder starts while the other runs. Leaving the mode while recording holds the last picture in the file for about 2.5 s. **Not tried:** PAL, a live HDZero transmitter and the speed of its files, recordings longer than 24 s, a flight. |
| N3: an armed aircraft | the N3 reports none (the daemon's field is a constant zero), so HDZero stays a bench feature and Analog asks you to check |
| N3 Screen Cast: `/vendor/tw-screencast` + `/vendor/tw-screensrc`, `stream_source_type=1` LCDC display capture, fixed listener `127.0.0.1:47800` in `dji_services`, ADB forward and PC connect | host-tested (`host/cli/test/n3-screencast.test.ts`, `mods/analog/test/n3-menu-input.c`, C bridge tests when Linux `cc` is present) and device-tested on one N3 (`01.00.0900`, build `29024`, 2026-12-26, no aircraft): build/deploy/launch/listen/PC connect and stop passed; 301 frames in 5 s at ~13 Mbit/s H.264 1920x1080 in DJI O4 and 164 frames in ~3 s in Analog mode with the helper turning `stream_source_type` from 0 to 1; boot hook calls the helper; `/vendor` back read-only, no SELinux denial; **host-tested only:** N3 Mods → Screen Cast toggle, boot auto-start/off marker, bridge staying up without idle exit, `ark-goggles` auto ADB forward/discovery; **not yet validated:** aircraft live picture, HDZero with camera, NV12 camera source |
| N3 Screen Cast source switch: bridge runs `/vendor/tw-screensrc 1` for With OSD (H.264 1920x1080, `stream_source_type=1`) and `0` for Camera only (NV12 clean camera, `stream_source_type=0`); contract `screencast_fps_max=60`; installer stops `dji_glasses`/`tw-screencast`/`tw-hi60` before replacing `/vendor` files; `tw-hi60`/`mod_hi60.so` optional 60 Mbps direct-VENC route on 47802 | **validated on hardware** (one N3 `01.00.0900`, build `29024`, 2026-12-27, O4 air unit linked, not armed): Camera-only NV12 flowed after automatic switch to 0 (360x270, unarmed ~30 fps; HELO fps=60 accepted), With OSD flowed at 1920x1080 with OSD after switch to 1, switching back and forth between the two inputs worked through the bridge; `./tg install` stopped the running bridge/UI and verified all `/vendor` files; `tw-hi60` direct VENC produced 1920x1080 H.264 but only ~10-13 fps while Graph1 stays active (`stopRecord`/`stopBgRecord` did not stop it). **Not yet validated:** 60 fps with armed aircraft, HDZero camera on N3, `tw-hi60` at 60 fps, and `mod_hi60.so` unload/reboot |
| N3 backgrounds: G3 presets in `/data/local/tmp/odji/bg/`, **Bromo** default home wallpaper, Home wallpaper / Screensaver pickers (and custom JPEGs placed there) | host-tested (`mods/analog/test/n3-menu-input.c`, `n3analog.test.ts`, G3 `mods/background/test`); device-tested on one N3 (`01.00.0900`, 2026-12-26): bundle install wrote the four G3 JPEGs; existing `bg_rev=1`/`home_bg=stock` migrated to `home_bg=bromo.jpg`, `bg.conf` wrote `/data/local/tmp/odji/bg/bromo.jpg`, `background.log` showed `served: .../bromo.jpg`, and the N3 panel showed Bromo; Display picker listed Bromo/Aurora/Stars/Contours/Stock; selecting Screensaver **Aurora** wrote `idle=/.../aurora.jpg` and `background.log` showed `served: .../aurora.jpg` during idle. The idle picture is scaled once to 2304 × 1080 (`mods/analog/test/n3-idle-picture.test.ts`); device-tested on the same N3 (2026-12-30): Bromo covered the right edge over a whole slide (366 px), the other three presets and a 1080 × 1920 JPEG at 322 to 330 px, at the speed and processor load of DJI's own pictures (12.3 px/s, UI thread 77 % of a core). **Not yet validated:** home wallpaper live refresh without UI restart, multiple different screensaver pages (N3 maps all three stock `screenprotector_*` names to one custom `idle` file), and web/UI upload of a user picture on N3 |
| N3 Music: USB-C sound path, storage list, films (decoder, video layer, MP3/AAC sound) and program lifecycle | host-tested (`mods/music/test/n3.test.ts`: contract mapping, settings file, socket handover/switch-off, film request handover, N3 source compile checks); device-tested on one N3 (`01.00.0900`, 2026-12-26): `tw-music list` found the test MP3; `usb_out` returned `-1` with no headset; the `headphone` bench output opened at 48 kHz stereo and accepted frames. Films: 640 × 360 H.264 with MP3 (16 s) and AAC (12 s) played; `tg dev snap` showed the picture and running timecode; the view mod took and returned video plane 4; AAC decoded through the N3's `libavcodec.so` and MP3 through dr_mp3. The owner opens films from the N3's menu and listens with a USB-C headset. **Not yet validated:** HD or 60 fps films and long ones on N3, A/V sync by ear, a headset plugged in or out while something plays. **Bluetooth is absent** on this N3 firmware (no bluetoothd, libsbc, HCI adapter or ttyBT0); no wlan0 was present for Wi-Fi |
| N3: the menu, Music's cards and films laid over DJI's screen by display-hook alone, without a lock between them, and all memory given back when they close | host-tested (`mods/analog/test/n3-sheets.test.ts`, `n3-menu.test.ts`, `mods/music/test/n3.test.ts`, also under ASan and UBSan), with [the faults of the first version](#n3-analog-receiver) put back in to see that the tests notice them; looked at on one N3 through display-hook's mirror (2026-12-26); **not yet validated:** the panels themselves, memory and processor load, a transmitter |
| CLI: two goggles with the same ADB serial number on one computer | host-tested (`host/cli/test/adb.test.ts`) |
| HDZero: frames decoded in strips while they arrive, on the CPU and DSP engines | host-tested (`mods/hdzero/test/strips_test.c`, `scale_test.c`); CPU engine **validated on hardware** in Narrow (2026-12-24, one 540p60 camera); Wide and the DSP engine: **not yet validated** |
| HDZero: each symbol levelled, a shorter channel average, symbols between the picture's told apart in fades, a gain that follows a take-off | host-tested (`mods/hdzero/test/strength_test.c`, `pilots_test.c`, `agc_test.c`) and [in simulation](#hdzero-cpu-reception-an-aircraft-in-flight); with a camera on the air: **not yet validated** |
| HDZero: CPU reception without the radio's 500 kHz shift, wider carrier search, 6-bit samples of four antennas in Narrow | host-tested (`mods/hdzero/test/carrier_test.c`); Narrow **[validated on hardware](#hdzero-cpu-reception-carrier-and-sample-width)** on the bench, also from Auto (2026-12-24, one 540p60 camera on L4); Wide and Search: **not yet validated** |
| Channel pickers that repaint only what moved; popup frames shown at once by core.display | host-tested (`device/core/settings/test/pane_driver.c`); **not yet validated** on hardware |
| Analog: no screensaver; the UI starting with analog on and no O4 aircraft; the radio staying off O4's channels while the picture is paused | **validated on hardware** (2026-12-08, over USB): a forced screensaver closed 3 of 3 times, 5 of 5 starts, 6 of 6 pauses; 24 analog sessions in a row; 3 of 3 session stops left the stock radio and its service running. With an O4 Pro on, switching there and back and the channel list by hand. Not repeated without the cable |
| Analog: refusing to leave O4 while its aircraft is armed | **validated on hardware** (2026-12-08, O4 Pro armed on the ground): ANALOG refused while armed, accepted once disarmed; the service's own refusal with a simulated aircraft. Not yet tested in flight, or with another aircraft |
| Analog: lines written just before the panel draws them, the panel set to the camera's rate | **validated on hardware** on the bench (2026-12-08, one NTSC camera): about 27 ms from camera to eye (43 flashes), before about 42 (2 flashes); 12 of 12 starts from a recording set once; live more than 100 s without another setting; to O4 and back by hand. A cold start of the camera and a flight: **not yet tested** |
| Analog: the Album with the panel set to the camera's rate | the panel stood still after a video, and the goggles restarted in the end (2 of 2, found 2026-12-08). Since the panel is given back in a mode of DJI's: 4 of 4 videos, the media service kept running |
| Analog: the gain by what a change would save, the antenna changed before a fade, shorter waits in the radio's program | **validated on hardware** on the bench (2026-12-08, one transmitter, carried through rooms and waved about): 7 changes of gain in 148 s, 30 min without a restart of the radio; host-tested (`mods/analog/test/gain.test.ts`, `antenna.test.ts`). A flight: **not yet tested** |
| Analog: a change of gain without a gap at 10 MHz (the held search sent to its state 1), the DC offsets learnt again after it | **validated on hardware** at 10 MHz (2026-12-09): 2138 changes of gain on the bench (340 one by one, 1798 at 10 a second), no radio assert, no lost sample; one outdoor flight (two batteries): the gain behaved better behind a wall. The offsets learnt again ran in that flight, not measured on their own; host-tested (`mods/analog/test/offset.test.ts`) |
| Analog: PAL, with the panel at 50 Hz | on the goggles with a synthetic signal only (2026-12-08): 8 of 8 starts, 11 of 11 switches between PAL and NTSC while it is shown. With a PAL camera: **not yet tested** |
| Analog: NTSC colour with a weak burst | **validated on hardware** with one bench transmitter on R2. The decoder accepted the burst on 99.99% of lines in a three-second capture. |
| Analog: PAL colour with a weak burst, PAL line comb | synthetic signals only (2026-12-08): decoding takes 12 of the 20 ms of a field on the goggles. With a PAL camera: **not yet tested** |
| Analog: the click filter (single-sample spikes of the demodulated video) | Host and Arm reference comparisons pass. On the goggles, the fused decoder reproduced the previous filter's pixels on a saved NTSC capture and used less CPU. Its effect on a live weak picture has not been checked with matched fields. |
| Analog: 20 MHz reception (setting `bandwidth`, default 20 MHz) | **validated on hardware** on the bench (2026-12-08, R2): 411 s of one picture without a break at a strong link; at -70 dB 20 MHz with the pair average had less grain than 10 MHz in 4 of 4 interleaved windows; 10 of 10 starts from digital without a retry. With all four receivers and two antennas combined (2026-12-09): 0 % of samples lost, the radio's core at about 37 of the 41 cycles a sample it has. Flown twice at 20 MHz on earlier builds (2026-12-09); this build in flight: **not yet tested** |
| Analog: gain changes without a gap (forced search state 1), both bandwidths | **validated on hardware**: 10 MHz 340 changes and a 1798-change stress without a failure. 20 MHz with four receivers: every change applied with 0 samples lost, but L1C stalls into an assert and the radio restarts about once in 500 to 1000 changes (stress at one change every 100 ms, 2026-12-09: after 256, 467, 995 and 1598 changes); flights so far changed gain about once a minute. Writing the receiver group before the change did not help; the search's own two receivers instead did not stream. In flight: **not yet tested** |
| Analog: clipping turns the gain down at once (9 dB a step, again after 16 ms while it clips, then 0.25 s without turning up) | host-tested (`mods/analog/test/gain_test.c`: a quad coming from far to 2 m in half a second clips 2 ms, before 126 ms). Seen in a flight (2026-12-10) before this change: coming back to the goggles from a distance, the whole picture was noise for a moment at 2 to 3 m. On the goggles and in flight: **not yet tested** |
| Analog: the radio following the level itself, in every antenna mode (gain registers of the radio chips written by the hook) | host-tested (`mods/analog/test/fastgain_test.c`) and **validated on hardware** on the bench (2026-12-12, one transmitter): all four, two and one antenna at 10 and 20 MHz, each with 74 to 81 forced overloads in 20 s, without a restart of the radio and with at most 0.03 % of samples lost; 12600 register writes in a row on an earlier build. A chip made to seem dead: the goggles choose the gain again after half a second. The buses are also the L1 core's: the hook writes only while the search is held, when that sends nothing. In flight (2026-12-12, all four antennas at 20 MHz, about 9 minutes with a signal, -22 to -90 dB): some 5800 changes of gain, no restart of the radio, at most 0.04 % of samples lost in 10 s, the goggles never had to take over. O4 after it (2026-12-12, once, without a restart of the goggles): the O4 aircraft linked, and analog came back at once. With other transmitters on the air: **not yet tested** |
| Analog: the search held only in a window prepared after the last change of receivers, bandwidth or antenna modes | **validated on hardware** on the bench (2026-12-12): first streams after a radio start, 10 of 10 with all four antennas and no lost sample (six at 20 MHz, four at 10 MHz); before it 3 of 3 at 20 MHz ran without one or both radio chips |
| Analog: the ring at 0x732f0000, 6 subframes (stock's own dump reaches 0x732effff at 20 MHz) | **validated on hardware** (2026-12-09): with our dump stopped, stock rewrote 0x73200000..0x732effff at 20 MHz with 16-bit I/Q, inside the old ring's first 448 KiB; 0x732f0000..0x733bffff did not change. After the move: no inserts in a four-antenna capture, the picture at 20 MHz with four antennas without lost samples. Best one and Two combined at 20 MHz with the shorter ring (3 ms instead of 4): the picture without lost samples on the bench; antenna changes while moving: **not yet tested** |
| Analog: all four antennas combined (setting `antennas`, default All four: the dump engine's 8-bit I/Q of four antennas, combined on the goggles, gain up to +35 dB) | Host-tested: `mods/analog/test/mrc4_test.c` (simulated FM: +5.5 to +5.9 dB with four equal antennas, +2.9 dB with two of four, nothing lost when three are weak or missing), and the NEON build against the plain loop in qemu-aarch64 (the same phase bytes). **Validated on hardware** on the bench (2026-12-09): 10 and 20 MHz without lost samples, the radio's core at about 27 and 35 of the 41 cycles a sample it has, the goggles' CPU as with two antennas; the picture clean behind two walls, carried there twice, and the gain at +35 dB on a -75 dB signal. Before the gain model knew the 8-bit rounding the picture stayed out for a minute at +3 dB (fixed). Until the ring moved past stock's 20 MHz dump (below) loud 16-bit inserts tore lines every 4 ms; after the move a 350 ms capture had a flat envelope and no phase jumps on any antenna (2026-12-09). That it beats one or two antennas on a weak link: **not yet measured**. In flight: **not yet tested** |
| Analog: two antennas combined (setting `antennas`, Two combined) | Host-tested: `mods/analog/test/pair_test.c` (simulated FM: +2.4 to +2.9 dB with two equal antennas, nothing lost with a weak or missing second) and `ph8x2_asm.c` (the hook's assembly against C in qemu). **Validated on hardware** on the bench (2026-12-09): 10 and 20 MHz without lost samples, two antennas in 100 % of frames after the path modes are aligned, the picture clean at a strong link and behind two walls. That it beats one antenna on a weak link: **not yet measured**. In flight: **not yet tested** |
| Analog FPV 0.3.3 startup and Exit Analog | **Bench-tested on Goggles 3** (2026-12-14, firmware 01.00.1600, no video signal). In RAM, Up, Left twice, OK and Back kept Analog on. A second OK instead of Back returned to DJI. A persistent install with Start at power-on and Remember last mode enabled restored Analog after reboot and passed the health check. Over USB, OK and Right raised the DJI menu flag, Left and Up opened popups and Back cleared each. The operator also confirmed menu navigation. Live video was not verified on this build. Starting with Remember last mode off was tested on the host only. |
| Button sounds, long buzzer calls | A host stub verified the requested and elapsed times and unchanged playback. No long call was logged after the mod loaded on the bench boot above. The operator did not notice the long tone, but did not hear the entire boot. Earlier startup sounds and audible duration remain unmeasured. |
| Analog: button sounds on the quick bar | **Validated on hardware** (2026-12-12, fw 01.00.1600, RAM install, in one build with the other pending changes): heard when the bar opens and on its keys |
| Analog: antennas moved to one path mode (calibration table and result copy in the radio's RAM) | **validated on hardware** (2026-12-09): antenna 1 forced from mode 3 to 2 gave a clean pair with antenna 2 at once, 2+0 and 1+3 became staggered as their modes predicted; the picture stayed clean with all four aligned. RAM only, a radio start brings the calibration back. O4 after leaving analog with the modes still moved: **not yet tested** |
| Analog: the radio's USB transfers in 32 KiB (pool entries pointed at free radio RAM) and the frame on the hook task's stack (DTCM) | **validated on hardware** (2026-12-09): raw streams up to 123 MB/s without loss, the copy from DTCM 3.5 times cheaper; O4 linked normally after the patch. Over a radio start the patch is gone with the hook |
| Analog: the settings `bandwidth`, `antennas`, `click_filter`, `temporal_filter` | host-tested (`mods/analog/test/settings.test.ts`: the file is read with defaults, and each filter switch turns its filter off). The restart for another bandwidth or antenna setting with `tg config`: **validated on hardware** (2026-12-09). The console rows: **not yet tested** on the goggles |
| Analog: `Native 2x` (centred 1280x960) | Optional. Picture, timing and settings tests cover the new window. Physical panel placement, HUD alignment, recordings and switching back to O4 still need a bench test. |
| Analog: `picture_shape` (16:9 on the whole panel) | host-tested (`picture.test.ts`: both widths, plain C and NEON, the pictures' checksums, 4:3's taken from the scaler before it had a second width; `settings.test.ts`). **Validated on hardware** on the bench (2026-12-12, NTSC, one transmitter, all four antennas at 20 MHz): switched back and forth with `tg config` and in the console, the panel's plane 1920x1080 or 1440x1080; a recording, its playback in the Album, to O4 and back; from a line's arrival to the panel 1.8 to 2.0 ms in 16:9 and 1.9 to 2.0 in 4:3 without the pacer's margin, idle CPU 12 to 15 % and 14 %. The flight controller's OSD in 16:9 looked right by eye (2026-12-13). A BetaFPV Air camera sending 16:9 had the right proportions (2026-12-13, by the reporter of #136), and switching the shape was repeated on a second pair of goggles (2026-12-13). **Not yet tested:** the reception HUD over a 16:9 picture, PAL, a flight |
| Analog: `click_filter=Phase impulses`, `channel_filter`, `steady_black` | host-tested (`despike.test.ts`, `combine.test.ts`, `settings.test.ts`; the NEON code against plain C in qemu-aarch64) and measured offline on recordings (`mods/analog/FM-CLICKS.md`). Validated on hardware (2026-12-11, 20 MHz, all four antennas, -82 to -88 dB): less noise than the old path, the four cores' idle 12.5% -> 9.5% with every new setting on. 10 MHz with the best antenna: **not validated**; there `Phase impulses` measured about 17% noisier sync tips offline and showed more dots than `Single samples` on the bench. The console rows: **not yet tested** |
| Analog: `sync_flywheel`, `hold_lost_lines`, the field parity over radio pauses | host-tested (`mods/analog/test/sync.test.ts`: fade, transmitter restart, radio pause with the fields it skips counted, the setting switched while running, a start in noise; `settings.test.ts`); the viewer's parity over a pause (`view.c`) measured offline in a replay of its decoding with pauses added, not host-tested and measured offline on recordings and synthetic signals (`mods/analog/SYNC.md`). One bench test on hardware (2026-12-11): at -82 dB no field jumps (old path: 2-5 in 120 fields); at a constant -88 dB the flywheel of that day locked onto noise and sheared the picture. The fix (period limit, lock given up after 0.13 s) validated on hardware the same evening at -86 dB: steady picture with no tearing, against field jumps and torn lines on the old path and without the flywheel. A transmitter restart and a flight: **not yet validated on hardware**. `hold_lost_lines` with the FM settings looked better than the old path at -88 dB. The console rows: **not yet tested** |
| Analog: experimental fork noise SIMD, identity DC correction, queue notifications, scaling and performance logging | **Bench check on Goggles 3** (2026-12-13). Updated from `96f5144` to `c13ca43` and verified live NTSC playback at 20 MHz with four antennas for two minutes. The viewer reported both recovered and dropped fields at startup and brief sample loss. No estimated panel misses occurred, so the nonzero miss counters have only simulated coverage. Signal recovery, long runs, flight and matched temperature, power and camera-to-eye comparisons remain unverified for this build. See [thermal and latency plan](../mods/analog/PERFORMANCE.md). |
| Analog: "No video signal" goes when half of the lines' syncs come on time for two seconds, also where the transmitter measures as noisy (`view/video.h`, `lines` in `analog.status`); one such second counts as a `link`, the first second of a picture aside | host-tested (`mods/analog/test/video.test.ts`) and measured offline on recordings: 8 % of the lines on time at most in noise and on a bare carrier, 80 to 95 % at the edge of range. **Validated on hardware** (2026-12-13, fw 01.00.1600, RAM install, NTSC, all four antennas at 20 MHz): the notice came with the transmitter off and went with it on, 96 to 98 % of the lines were on time down to -82 dB (98 % at 10 MHz with a strong signal), and no notice came over a weak picture down to -86 dB; power off and on also on a second pair of goggles. The fault itself (a transmitter measuring 8 to 17 % noise), a `link` by the lines alone, the first second's exception, PAL: **not yet tested on hardware** |
| Analog: at range, next to other transmitters | **not yet tested** |
| Analog: DJI's double tap for the camera view ignored while analog is on | host-tested (`mods/analog/test/entry_test.c`). The crash it prevents was seen on hardware twice (2026-12-09): a tap in analog left the corner grey, the next one aborted `dji_media_server`, which then aborted on every restart until a power cycle. **Validated on hardware** (2026-12-09): double taps in analog did nothing, DJI's camera view opened and worked in O4 mode, and was ignored again after switching back to analog. |
| Analog: asked for while DJI's camera view is on | host-tested (`mods/analog/test/entry_test.c`). The bug was seen on hardware (2026-12-09): the view's pipeline holds the GUI's planes, the picture failed to start four times and the screen stayed black. Now the entry worker turns the view off with the double tap's own toggle, waits up to 8 s for VstManager's OFF and 1.5 s more, then starts the service; a view that stays on refuses analog with a message. **Validated on hardware** (2026-12-09): with the virtual liveview on in O4 mode, Select Aircraft > Analog turned it off in 0.3 s and the picture started 2 s later, no screen refusal, no `dji_media_server` abort; a double tap right after was ignored. The refusal path (a view that stays on) could not be forced: **not tested** |
| Analog: leaving analog for an aircraft in Select Aircraft without DJI's "switch aircraft?" dialog (the dialog's own commit, posted with a box that was never shown; between aircraft the dialog stays) | host-tested (`mods/analog/test/aircraft_switch_test.c`). **Validated on hardware** (2026-12-09, permissive session, analog camera on R2): ANALOG to O4 Air Unit Pro and ANALOG to O4 Air Unit went straight to DJI's "Switching..." with no dialog, the radio came back digital and DJI's switch followed, and the menus closed by themselves; O4 Air Unit to O4 Air Unit Pro without analog still asked (cancelled) |
| Analog: service (crashes, hangs, a stop at any moment, a killed service), channel list, Select Aircraft row, decoder's masking of bursts | host-tested (`mods/analog/test`) |
| Analog: the ANALOG row and its press with another mod wrapping the list (`aircraft_list`): checked against and chained through the first definition of `Size`, `At` and the setter, the template tile the first one listed | host-tested (`mods/analog/test/aircraft_switch_test.c`); **validated on hardware** together with `aircraft_list` (RAM session, several types hidden): the ANALOG row present, a hidden-row-skipping list switched to the pressed aircraft by its table index, ANALOG started analog |
| Analog: the radio loaded again before a 10 MHz stream that follows a 20 MHz one (a search, the bandwidth set to 10 MHz), and a search that gets nothing on its first two channels ended at once and tried again on a fresh radio | host-tested (`mods/analog/test/service_test.c`). **Validated on hardware** on the bench (2026-12-10, over USB): a search from a 20 MHz picture took 13 s (2 of 2; before 18 s, 2 of 2, and once 45 s: a sweep without samples, a radio start, a second sweep); from a 10 MHz picture 9 s without a radio start (2 of 2); 3 of 3 changes from 20 to 10 MHz with `tg config` started the radio again and streamed without a break. The transmitter had gone off before those runs, so the picture itself was not judged. The first 10 MHz stream with all four antennas after a radio start sometimes ran at twice the rate and lost half its samples to the ring (also before this change): see the next row. The early end of a search without samples: **not tested** on the goggles (not forced) |
| Analog: a stream that loses more than a quarter of its samples in its first 150 ms starts again once | **validated on hardware** on the bench (2026-12-10, over USB, transmitter off): after 20 to 10 MHz with all four antennas, the first stream lost half its samples at twice the field rate for minutes (reproduced, also on 2026-12-09); with the restart 3 of 4 switches started again and all 4 streamed at 66 fields/s without loss; 20 MHz starts never started again. The cause in the radio is not known. The picture itself: **not yet judged** |
| Analog: the channel page searching by itself only in analog mode; in O4 mode only the very first entry does, so opening it never drops a linked O4 aircraft later | host-tested (`mods/analog/test/channels.test.ts`); **not yet tested** on the goggles |
| Analog: the radio loaded with the O4 Air Unit Pro's images (`za530_pro`) and that set's blank `cp_nvram` and `share_info`, whatever aircraft DJI's service set up last, and DJI's service left off while analog is on (it writes the radio's `cp_nvram`, the pairing, back over the current type's) | **validated on hardware** (2026-12-10/11, goggles on `za530_pro`): DJI's default set `wa520` forced instead gave the words of issue #99 and was refused; another type's real `cp_nvram` (`wa520`) made `radio_park` fail as reported after Analog > Mini 4 Pro > Analog, the blank one did not; with the service off the hook was ready, tuned and streamed 3 s without a lost sample, the level of a transmitter on R5 the same as with the service (two runs each), and `cp_nvram` in `/cali` was not written. A whole session without the service went through by the user (2026-12-11): picture, recording, the Album, the channel list, Avata 2 > Analog, O4 Air Unit Pro after, reported working, not checked item by item. Nothing restarts the service meanwhile: init starts it at boot and on `dji.sdrs_agent_service=1`, which of DJI's scripts only the production one sets. A flight: **not yet tested** |
| Analog: DJI's 2.4 GHz module for its remotes (nRF52810, `dji_gfsk_agent`) off while analog is on: the service stopped, then the chip's reset pin held and its amplifier off; the service started again on leaving, or by the next service after a killed one (with the modded UI gone too, a power cycle does, as for the radio). Not within a minute of the goggles' start, when DJI's updater asks the module for its version | host-tested (`mods/analog/test/gfsk_test.c`, `service_test.c`). **Validated on hardware** (2026-12-12, over USB, no remote or aircraft linked): in analog the service stopped, the pins held for a minute and more, samples as before; after leaving, after a `kill -9` of the service (the next one kept the module off) and after `tg stop` with analog on, the service ran and the pins were back within 3 s, the chip answered and hopped again; DJI's updater did not ask the module for anything. From analog to O4 Air Unit Pro, back and to O4 again with an O4 Pro on (2026-12-12, RAM install together with another small analog change): it linked both times 5 s after the module's service came back, without pairing again. The restarted service has lost DJI's ham setting and takes the country's region (CE instead of FCC) until the UI sends the setting as the aircraft links: FCC again within 5 s of that, both times. Boot start with analog on last (a /vendor install): analog took the radio 29 s after power-on, the updater had the module's version at about 16 s, the module was silenced at 60 s, and the updater's later checks found nothing to do. With a DJI remote (2026-12-13, by the reporter of #137): its link drops and the 2.4 GHz carriers go with analog on, and it links again in the drone and the Air Unit modes, still paired. Pairing a remote anew after analog, and a DJI firmware update or DJI's app connecting during analog (the module cannot answer the updater then; leave analog first): **not yet tested** |
| Analog: the OSD keeps only the goggles' own parts (their battery, recording and SD card, the safety frame, the centre cross and auxiliary lines); the rest, whichever aircraft type chose it, is drawn with opacity 0 and given back when analog ends | **validated on hardware** (2026-12-11, Avata 2 chosen before analog): height, distance, speeds, flight mode and the no-aircraft icon gone, the goggles' battery, recording time and cross left; leaving for O4 Air Unit Pro brought DJI's OSD back (seen by the user) |
| Analog: recordings last as long as the flight. A recording of ours with NTSC starts with DJI's recorder set to 60000/1001 through the client of DJI's own RecordManager (`media_recorder_set_param`, on the press, before the start); the worker gives back the rate it read (50 a second) once the recorder is idle again with no start pending, and a session that finds 59.94 left over (a crash) gives it back on its first round. After a recording of ours stops, its DJI_nnnn.MOV gets even frame times in place (`stts` deltas and the durations; no box changes size): only files written since the start and after the last one retimed, only when their frames last the time between the presses within 1 s for a whole number of fields, else the file stays as DJI wrote it | host-tested (`mods/analog/test/movtime_test.c`, `entry_test.c`: the rewrite, refusals, file selection, the rate decision). **Validated on hardware** (2026-12-11, one NTSC camera, a stopwatch in the picture, RAM install): before, 495.8 s in the file for 466.7 s of the stopwatch (+6.3 %, the Album 2:08 for 2:00); with the rate set, DJI's own file +0.11 % and the Album with it; with both, 163.16 s in the file for 163.17 s of the stopwatch and the Album within 0.1 %. Two recordings 1.4 s apart each retimed once; leaving for an O4 aircraft gave DJI's rate back in 3 s and analog set it again. **Not tested**: PAL, a flight, a full card, a recording split into several files. Setting the rate on the press and giving it back after the recording: **validated on hardware** (2026-12-11): set 20 ms before the start, DJI's back 0.9 s after the stop, a 41 s file with every frame 33.37 ms apart; `tg stop` and `tg start` with analog on and no recording left DJI's rate as it was. A session ended during an analog recording (`tg stop`, uninstall) may leave 59.94 until the next session with this mod or a reboot: O4 recordings meanwhile run about 17 % short |
| Analog: DJI's question for the last background clip (`media_recorder_get_param`, mask 0x10, recorder 1) answered from the first reply while analog is on; every other call of it passes, as does this one outside analog, after a pause of 10 s in the asking, and after a failure | host-tested (`mods/analog/test/clip_poll.test.ts`). **Validated on hardware** on the bench (2026-12-12, eight clips stored, no transmitter, three times 20 s each): one question reached the service, the media service 9.3 % -> 2.7 % of the four cores, idle 15.5 % -> 23 %. Two recordings in analog with it (45 s and 11 s, started through the mod's own record call): every frame decodes, 29.97 fps, the length right, no further question. Out of analog DJI's questions pass again, back in analog one more and then none. By the user, with a transmitter on air: a recording in analog from the shortcut bar, over to an O4 Air Unit Pro, a recording there and back to analog, both files playing in the Album. The background clips of an O4 flight afterwards: **not yet tested** |
| Analog: OK on the Status menu's row that names the channel list (the analog row made from DJI's "connecting" notification) opens the Analog FPV channel list by a launch request; that row's list item gets an activate slot, every other row and item stays stock | **validated on hardware** (RAM session, analog on): OK on the row opened the channel list, BACK went back to the Status menu, the Calibrate row and the Switch button worked as before, with analog off the stock row did nothing. In analog the row is reached only as the menu's first focus: the arrow keys skip it, with or without this change |
| Analog: the reception HUD beside the picture (`view/hud.c`, through core.display's overlay card) | host-tested (`mods/analog/test/hud.test.ts`, `device/core/display/test/popup.test.ts`): settings, the antennas in use and their bars, the colours, places clear of the 4:3 picture and DJI's readouts, only changed pixels published, a new frame file on a move and none when off, a stop without waiting. **Validated on hardware** (2026-12-13, fw 01.00.1600, RAM install, NTSC, 20 MHz): all four, two and the best antenna each show those in use; NO SIG comes and goes with the "No video signal" message and stayed away down to -86 dB; amber at -80 dB; hides under the quick bar and comes back; to O4 and back; a line's way to the panel 2.0 ms and 14 % idle CPU with and without it. With the HUD's first version: it hides under DJI's menu, the Album and the console, and while recording five redraws a second cost 1.4 points of idle CPU and no latency. **Not yet tested**: PAL, a picture as wide as the screen, a flight |
| Screenshots (`tg dev snap`) and buttons (`tg dev key`) | **validated on hardware** |
| `tg ui`: the state `tg_ui` writes (`run/ui.state`) only while a fresh host request (`run/ui.state.req`) exists, keys acknowledged one by one, no key while none of our apps has the screen or after a key that was not `tg ui`'s, OK refused on rows and dialogs marked dangerous, presses across a USB drop | host-tested against the console built for the host (`device/core/settings/test/uistate.test.ts`, `uidrive.test.ts`); **validated on hardware** (2026-12-09, permissive RAM session, before the request file existed): navigation, sliders, choices, a script with expects, the refusal on "Reboot goggles", close. The request file, pickers, the Logs pills, dialogs and a USB drop on hardware **not yet validated** |
| Video-interface lock shared by PC Display and Screen Cast; a Screen Cast bridge signals the holder only when it is a live Screen Cast bridge (pid, start time and binary checked through a pidfd, then signalled through it; without a pidfd nothing is sent and the bridge says "close it first", the log naming the pidfd error) | host-tested (`device/lib/usbvideo/test`); **not yet validated** on hardware |
| The same lock, permissive (#59), RAM push of `feat/screencast-usb` a5e4fc0 (O3 Air Unit linked) | **validated on hardware**: with the first `tg screencast` killed (`kill -9`, its bridge left running), a second one replaced that bridge (the bridge log names it by pid and start time) and cast 44.7 fps liveview; a PC Display menu launch during a cast waited with the goggles' UI shown (`tg dev snap`), took the interface only when the cast ended, and Back ended it. That build could fall back to `kill()` without a pidfd; the pidfd-only takeover (kernel 5.4.123 has pidfds) is host-tested only and needs a hardware re-check |
| Screen Cast over USB on the stack build v0.3.0-c02ab090 (permissive, #59; USB liveview, no drone linked): a 12 s `tg screencast --source=liveview` | **validated on hardware** (2026-12-07): 44.7 fps, 1920x1080 H.264, 492 frames decoded by `ffprobe` |
| The same build: `tg screencast` killed with `kill -9` (its bridge left running), then a second `tg screencast` | **validated on hardware** (2026-12-07): the second cast replaced the first bridge (a new bridge pid, the old one gone) and cast 44.6 fps, 484 frames decoded. The replacement came from the launch (core.menu replaces a running instance of the same entry), so the bridge's own pidfd takeover (`take_interface`) did not run and its log lines were not seen: that path stays **not yet validated** on hardware. A second `tg screencast` while the first was alive was refused by the host ("video interface is in use by another program") |
| The same build: stop from the menu during a cast | **validated on hardware** (2026-12-07): Apps showed Screen Cast on with LIVE "Casting"; the bridge logged `session ended: stopped`, the CLI printed "the goggles ended the cast: the bridge was stopped", the toggle went off and no bridge process remained. The CLI's exit code was not captured |
| Screen Cast, liveview source (`--source=liveview`): the bridge subscribes to DJI's media data channel `zv900_app_liveview_chn` through DJI's client libraries (dlopen from `/system/lib64`, read only) and forwards the H.264 access units | **validated on hardware** (RAM push, SELinux enforcing, no denials from the bridge): a 20 s run gave 947 frames at 44.7 fps and 3.3 to 3.8 Mbit/s, `ffprobe` reads High profile, level 5.2, 1920x1080, a decoded frame matches `tg dev snap`; the bridge uses about 13 MB and no measurable CPU. The browser panel's WebCodecs player was run in Chrome on Linux against an installed build and showed the live stream; with a drone (O3 Air Unit) linked it showed live video at 49.9 fps and 20.0 Mbit/s. The structure layouts of DJI's client calls were found on this firmware (01.00.1600) only; other firmware may change them. **Not validated**: a long run, and the second PC-side consumer of the same channel while DJI's own phone-app share is on |
| Screen Cast, drone source (`--source=drone`): the bridge subscribes to the media data channel `zv900_liveview_pigeon_chn` (the camera picture before the OSD is drawn) through DJI's client libraries and forwards the decoded NV12 frames raw | **validated on hardware** (RAM push, SELinux enforcing, no bridge denials, O3 Air Unit linked): 1440x1080 NV12 frames (stride 1536), a decoded frame shows the camera picture with no OSD or menus (O3 Air Unit, and an O4 Air Unit); the source delivers about 50 fps; USB 2.0 (480M) carried 1440x1080 at 9 to 10 fps (168 to 187 Mbit/s, about 150 ms callback to write) and 720x540 at 27 to 29 fps (125 Mbit/s, about 30 ms). CPU use of the bridge was not measured. `liveview_wlvdec_chn` gave no frame with the drone linked. **Not validated**: the browser panel's NV12 view; the second channel's behaviour with the drone off; no hardware encoder path was tried, so raw frames are all it carries |
| Changes to Screen Cast and PC Display made after the runs above (review fixes): the takeover's SIGKILL reaches only the holder that got SIGTERM; a later HELO for the same stream gets its own INFO, one for another stream sees its INFO and the reason, and an earlier session's QUIT read with a later HELO is ignored; the drone source's first frame is reserved for INFO; no record follows one sent in part; the web app refuses a second video pipe in one page; a cast whose bridge goes silent or whose USB write fails ends as failed; `tg screencast` picks the goggles (or `--serial`) and exits non-zero on a USB failure mid-cast or an output not written out; the lock never names a dead holder, a holder that cannot write its name lets go, and the takeover waits up to a second for a holder still naming itself; a bridge without its ready marker gives the interface back; the NV12 rate is an average with at most one frame of burst (N+1 frames in any N periods); a stop during the drone source's first-frame wait skips the fallback channel; STAT's interval ends when the counters were read; the web panel gives up a pending start when it goes away | host-tested (`device/lib/usbvideo/test`, `mods/screencast/test`, `host/core/test/link-video.test.ts`, `host/cli/test/screencast-sink.test.ts`); **not yet validated** on hardware. Not host-tested (no harness): a drone fallback channel starts with an empty queue and drops an earlier subscription's frames; PC Display resets a stale 3D timing before any thread, keeps the GUI until it has the video interface (a `-1` bridge that cannot open it exits) and bounds its stop's last writes |
| Network mod (`mods/network`), hotspot (`mode=ap`): hostapd as `wifi`, dnsmasq, the holder process, the state file | **validated on hardware** (RAM push, SELinux enforcing, no denials from the session): `tg network` saved and read back the settings and refused a short password, channel 14, an unknown mode, a quote in the name and an unknown flag before the goggles were contacted; `tg config network` hid the password. More → Network brought the hotspot up (WPA2, channel 11, 802.11n); a phone joined it, got 192.168.4.53 from dnsmasq with no default route and pinged 192.168.4.1. More → Network again took it down: no hostapd, dnsmasq or holder left, no state file, `wlan0` down |
| Network mod, join (`mode=join`): wpa_supplicant as `wifi`, busybox udhcpc with the program itself as its script | **validated on hardware** on a WPA2 home network: More → Network had an address by DHCP in about 8 s, no default route added, ping both ways; `network status --json` up; `network up ap` while joined refused (exit 1), a plain `network up` changed nothing (`changed=0`); `network down` left no wpa_supplicant, udhcpc or holder and `wlan0` down; a second `down` said already down; `up` with the mode off exited 3 and touched nothing. Earlier runs of the same `wifi*.c` code: a wrong password ended the bring-up after 20 s with nothing left running; the menu entry chosen again during bring-up and SIGTERM during association and during DHCP left no daemon and `wlan0` down; `dji_network` kept its pid and start time |
| Network mod 0.3.1, join: the reason a network could not be joined | **validated on hardware** (2026-12-25, Goggles 3 01.00.1600, the program run by hand): with a router that answers probe requests but no authentication (a second receiver on its channel heard the goggles ask 14 times in four attempts, wpa_supplicant ended each with status 16) "is there, but its router does not let the goggles in"; with a name that is not in range "was not found". A wrong password, which ends in the handshake, is host-tested only |
| Network mod: refusing while DJI's own Wi-Fi runs (a hostapd or wpa_supplicant not ours); the CLI contract (`up`, `down`, `down --holder`, `status`, `toggle`, holder, state file, zombie holders, a dead holder's interface); daemons recorded through failed starts; the DHCP lease renewal | host-tested (`mods/network/test/network.test.ts`); DJI's Wi-Fi was not turned on during the hardware runs. The network panel was checked only by `svelte-check`; in a browser against real goggles it is **not yet tested**. The `usb-ethernet` link is not implemented |
| Network mod, changes after the hardware runs above | **validated on hardware** for the hotspot (permissive (#59), RAM push of a `feat/network-band` build that contains this branch, goggles' own Wi-Fi off): hostapd and dnsmasq came up with their sockets in `sockets/` in the run directory, and `network signal` no longer touched DJI's `/data/misc/wifi/sockets` (its mtime unchanged); `down --holder` with a wrong start time left the link up, with the right one took it down with nothing left. **Not yet tested on hardware**: a join, the DHCP lease renewal (`udhcpc -r` at half the lease, the link dropped when it runs out), bring-up commands stopping on SIGTERM |
| Network mod, limits seen on hardware | Under SELinux enforcing (before #59), `network status` run from the ADB shell (`su`) read the state as down because it could not see the holder. Hotspot (`mode=ap`) was also joined from a Pixel 6 Pro (WPA2, channel 11), which got an address and pinged the goggles |
| Network mod on a #59 build (RAM push of `feat/network-band`, v0.3.0-ff06e2a4, SELinux permissive (#59)), run as the program from the ADB shell (`su`) | **validated on hardware**: hotspot on 2.4 GHz channel 6 up in 0.8 s (driver loading included); a Pixel 6 Pro joined it (WPA2, 2437 MHz), got 192.168.4.79 and pinged 192.168.4.1. `status --json` from the ADB shell read the link as up. Join on a WPA2 home network: an address by DHCP in 3 to 6 s, no default route. `network down` left no hostapd, wpa_supplicant, dnsmasq, udhcpc or holder, no state file, and `wlan0` down. SIGTERM to `up` 1 s and 3 s into a join ended it ("stopped while the link came up") with the same nothing left. Not run: SIGTERM during a hotspot bring-up (it finishes in under a second) |
| Network band, 5 GHz hotspot, country and `network signal` (RAM push of `feat/network-band`, v0.3.0-ff06e2a4, SELinux permissive (#59)) | **validated on hardware**: join on a home network with `band=auto` (5240 MHz), `5low` (5240 MHz; `freq_list` and `scan_freq` 5180 to 5240, `bgscan=""`) and `24` (2422 MHz, `band_warning` for the O3 uplink band). `network signal` while joined: -21 to -33 dBm, link speed 200 to 433 Mbit/s. A network seen only on channel 157 with `band=5low` was refused in 26 s: "\"…\" is only on channel 157 (5785 MHz), which band=5low does not allow …", nothing left running. A first try before a fix, on a weaker network seen only on channel 6, gave the generic "not connected" message and its scan results held only in-band channels; wpa_supplicant answers FAIL-BUSY to a scan request while its last scan runs (seen by hand), so the look-up scan now retries on FAIL-BUSY. The weaker network was not tried again. Hotspot `channel_5g=36`, `country=US`, `band=5low`: `hw_mode=a`, up in 0.3 s, and a Pixel 6 Pro joined it at 5180 MHz (802.11ac) and pinged the goggles. Refused before anything ran: `channel_5g=36` without a country, and `channel_5g=36` with `band=24` (the message names `channel_5g` and `band`). **Limit**: in ap mode `network signal` (with and without `--peer`) gives `rssi_dbm: null`, "no signal reading": hostapd's `all_sta` has no `signal=` on this driver and `/proc/net/wireless` has no AP row. Not tested: roaming out of the band while joined (host-tested only); the panel in a browser |
| Network mod, changes after all hardware runs above (review fixes: a settings restart handed to a new `up` under the state lock, `up` behind a failed `up` fails, a cancelled `down` changes nothing, the holder's handoff never rolls back a link it does not own, pidfiles kept until the daemon is gone, zombies are no radio owner, `state=`/`wpa_state=` matched per line, an unreported frequency fails a banded join, a lease renewal counts only when recorded and is bounded by the lease, prefix checked on renewal, address republished after renewal, one config read per load) | host-tested (`mods/network/test/network.test.ts`); **not yet validated** on hardware |
| Network mod, later review fixes: the board INI linked from an unnamed `O_TMPFILE` (needs kernel and `/data` file system support), the holder's polls straight to wpa_supplicant's control socket from an abstract address, command output through a pipe, `nak` dropping the address, a join dropped after the join allowance without association or (banded) frequency, `down` resetting the interface of a holder it had to kill, a cancelled handoff answered without the state lock | host-tested (`mods/network/test/network.test.ts`); **not yet validated** on hardware |
| Network mod, join, on the stack build v0.3.0-c02ab090 (permissive, #59; this branch at fb450cc plus the Home rows of the stack) | **validated on hardware** (2026-12-07): `tg dev open network` on a saved WPA2 join went from `starting` to `up` with an address by DHCP, and the laptop pinged it twice; the Home pill went grey, green, then grey again after the Apps toggle turned the network off, and `down` left the state `down` with no address. Not checked in that run, so the two rows above keep their status: lease renewal and a NAK, AP loss and reassociation, the `O_TMPFILE` board INI, the abstract-socket polls individually, and `down` after SIGKILL of the holder |
| A Network `up` waiter rejects a replacement of its cancelled attempt; neither WebADB reconnect nor control-link fallback can switch the goggles behind the password panel; a discarded reconnect releases its USB transport; `tg adb --serial` requires the same serial at USB selection and at ADB reconnect | host-tested with a dry-run link and fake USB devices; **not yet validated** on hardware |
| Screen Cast over the network mod's hotspot (`mode=ap`): `network up` from the bridge | **validated on hardware** (RAM push, SELinux enforcing): More → Screen Cast brought the hotspot up through `network up` in 0.36 s (`changed=1`, `network.state` up, bridge listening on TCP 47800 and UDP 47801) and a Linux PC saw it beaconing (channel 6, WPA2). The first run was cut short (the PC under test crashed, cause not established); the second run is the next row. |
| Screen Cast over the network mod, second hardware run (RAM push of the PR branch, SELinux enforcing, no denials from the session; goggles' own Wi-Fi off) | **validated on hardware**: on a joined WPA2 5 GHz network, Screen Cast by `--host` and by `--discover` (1.1 s, address scan): liveview 1920x1080 H.264 at 44.7 fps, 2.5 to 4.7 Mbit/s, 0 dropped, a decoded frame is the DJI idle screen; the menu entry again stopped only the bridge when the link was already up (`changed=0`), and More → Network then took the link down. Screen Cast with the link down brought it up and the second press took it down again. Not tested: streaming over the hotspot (no app on the phone speaks the protocol) |
| Before the split: Screen Cast's own Wi-Fi hotspot, the same code as `mods/network/src/wifi*.c` | **validated on hardware** (RAM push, SELinux enforcing, no denials outside the ADB shell; Linux PC): up in under 0.5 s once the driver is loaded, the PC got 192.168.4.80 and no default route; `tg screencast --discover` (broadcast) and `--host=192.168.4.1` streamed: without a drone 30 fps, 2.4 Mbit/s, 618 and 637 frames in 20 s; with an O3 Air Unit linked the liveview at 50 fps, 20 Mbit/s and the drone source at `--scale=4` (360x270 NV12) at 30 fps, 35 Mbit/s, 0 dropped; the recordings decode with ffmpeg. Stop (the menu entry again) left no hostapd, dnsmasq or bridge and `wlan0` down with no address |
| Before the split: Screen Cast over a joined network (the same code as `mods/network/src/wifi*.c`) | **validated on hardware** on a WPA2 home network (TP-Link Deco, 5 GHz): `--discover` and `--host=` streamed (20 s: 601 and 635 frames, both decode). Discovery: the goggles' sprdwl chip misses broadcasts while asleep (the bridge received no frame at all for over a minute; `iw ... power_save off` changed nothing), so `tg screencast --discover` falls back to asking each address of the PC's /22: found the goggles in about 1.1 s, 3 of 3 times |
| Before the split: stopping Screen Cast during the Wi-Fi bring-up | **validated on hardware**: the menu entry chosen again 0.2 s and 1 s after the start stopped the bridge while Wi-Fi came up; SIGTERM during association and during DHCP ended it in 0.3 and 0.5 s; each time no hostapd, wpa_supplicant, dnsmasq, udhcpc or bridge was left and `wlan0` was down |
| Screen Cast's side of the network mod's CLI contract: `network status` only (the link, its holder, a link still starting) | host-tested (`mods/screencast/test/net_ask.test.ts`, against the network program built for the host) |
| Before 0.3.0: Screen Cast releases only the link it brought up (`down --holder`), permissive (#59), RAM push of a `feat/network-band` build that contains this branch, hotspot | **validated on hardware**: More → Screen Cast brought the hotspot up; after `network down` and a new `network up ap` from the shell, the menu entry again stopped the bridge and left the new link up (the bridge logged that its link was no longer the one it brought up); with the link brought up by the bridge itself, the second press took it down with no hostapd, dnsmasq or bridge left. Streaming over the hotspot was not tried in this run |
| Screen Cast over the network, changes since those hardware runs: live listener changes, changed-address detection, cancellation at link handoff, and reporting a truncated recording as a failure; the end of the Network mod's grant (`network status` holder) ending the session, DONE on an orderly stop, a launch request always USB and only a menu tap (`TG_LAUNCHED_BY=menu`) serving the network or stopping a bridge, the SIGKILL of a USB bridge that ignores its replacement's SIGTERM, the bridge log's shared rotation and per-minute line quota (I7) | Host tests with fake sources, the host network program and loopback sockets; **not yet validated on hardware** on this stack. `TG_LAUNCHED_BY` from `core.menu` (a tap versus a launch request) is not host-tested: `core.menu` runs only inside `dji_glasses`. |
| Network mod 0.3.0: Screen Cast reads `network status` and never starts or stops the link. The switch starts the saved Mode (`ap` or `join`, default `ap`; stored `off` reads as `ap`, band `auto` as `both`). | Host tests with the dry-run radio (`mods/network/test`, Screen Cast's `net_ask.test.ts`); **not yet validated on hardware**. Hardware rows describing Screen Cast bringing the link up predate this change. The first press with default settings starts a hotspot with a public password; the panel warns. |
| 5 GHz hotspot on by default, channel 36; single toggle back to 2.4 GHz; saved country or fixed `US` fallback | **Not yet validated on hardware**: the new default and migration are host-tested. The earlier manual `country=US`, channel 36 hotspot was validated above. Channels 36 to 48 are low-power, indoor-only in some regions. The user is responsible for local rules: set the actual country in the web panel or `tg network --country=CC`, or turn **5 GHz hotspot** off. |
| Home shows why a Network startup failed and does not overwrite a later link with an old error | **Not yet validated on hardware**. Host tests cover a missing join name, DJI Wi-Fi owning the radio, and failure to hand the link to its holder. If the run directory itself cannot be written, there is no Home file; the program still reports the failure on stderr. |
| Network refuses unreadable or oversized settings; losing the saved settings ends a running link instead of opening the default hotspot | Host-tested with a dry-run link. **Not yet validated on hardware.** |
| Screen Cast over the network mod, on the stack build v0.3.0-c02ab090 (permissive, #59; joined WPA2 home network, liveview, no drone linked) | **validated on hardware** (2026-12-07): a tap on Screen Cast in Apps started the bridge in network mode (TCP 47800, discovery UDP 47801); `tg screencast --discover --source=liveview` connected to it in 1.1 s at 44.7 fps, 442 frames decoded at 1920x1080. The UDP broadcast went unanswered on this Wi-Fi and the address scan (1022 addresses) found the goggles, so a broadcast answer is **not yet validated** here (AP broadcast filtering or the bridge's listener: not investigated). The cast must be started on the goggles first: before that `--discover` finds no bridge. The bridge logged the PC connecting and `session ended: the PC quit`, and kept listening until stopped |
| `tg screencast --serve` and `--stop` (the bridge's `--network` and `--stop` launch arguments): a network cast started and ended from the PC, never falling back to USB without a link | **validated on hardware** (2026-12-09, RAM push of `screencast` and `network` on the stack build v0.3.0-e9acc3d3, joined WPA2 home network, liveview, no drone linked): with Network on, `--serve` started the bridge in network mode (TCP 47800, discovery UDP 47801) in 0.9 s; `tg screencast --discover` cast for 14 s at 48 fps, 606 frames decoded at 1920x1080; `--stop` ended the bridge (`stopped the Screen Cast bridge`), a second one said none was running; with Network off, `--serve` failed with `the network mod has no link to give` and left no bridge, status file or USB claim. The request path is host-tested too (`mods/screencast/test/bridge.test.ts`, `host/cli/test/serve.test.ts`) |
| The same build: stop from the menu after a network cast | **validated on hardware** (2026-12-07): the tap on the running entry logged `stopping`, the toggle went off and no bridge process remained; the Apps toggle then took the network down |
| Hub: lifecycle under `tgd`, IMU fan-out, the MCU stop on every exit path (I10) | host-tested with a fake MCU (`device/core/hub/test`); **not yet validated** on hardware |
| Hub socket from the ADB shell (`su`) in a permissive session | **validated on hardware** (under enforcing `su` may not connect) |
| PC Display head tracking through the hub | host-tested (`mods/pcdisplay/test`); **not yet validated** on hardware |
| Web app on hardware (connect, install, remote, PC Display panel) | **not yet tested** |
| `tgd usb switch` in a host session (`ctl.loadrc` of `boot.rc` and the switch from the session's domain; the page reconnecting without a new device choice) | **validated on hardware** from an init service (`tinkerglass_usbswitch`): `ctl.loadrc` of `boot.rc` and the function setup work from the session's domain, the mode binds in about 0.2 s, ADB is back in it. A first try from a detached child of the ADB shell hung the goggles (init's `stop adbd` kills adbd's whole cgroup between `none` and `tinkerglass`: USB unbound, screen dark until a power-cycle, the unsynced boot trigger lost). A session started from the shell dies with adbd as well, so the host switches before it starts one or starts it again afterwards |
| USB mode at boot start (control 0/1, video; ADB without DUML), BACK bypass leaves stock USB, `tg stop`/install keep USB, `tg-usbd` restart | **validated on hardware** under enforcing (fw 01.00.1600, Windows 11 host); Linux and macOS hosts **not yet tested** |
| Fixes from static analysis: `osd_fonts` composition keeps the icons' pixels outside the cell grid, the bridge listener checks `socket()`, `pcdisplay_bridge -Z` drops `LD_PRELOAD` before running the hub, `tgd` skips index lines of spaces | host-tested only (`mods/osd_fonts/test`, `mods/pcdisplay/test`, `device/runtime/tgd/test`; the panel's rejection handler has no test); **not yet validated** on hardware |
| The permissive switch (`tgd boot` and the host) | covers the kernel's checks only: init's property service keeps enforcing, so the shell can't change the USB mode or other protected properties |
