# TWGlass on Goggles N3

The N3 console shares the Goggles 3 icon artwork, Atkinson Hyperlegible type, translucent navy
sheets and gold focus outline. The renderer and video decoder run in the N3 application.
The screenshots below are cropped host renders at native resolution with simulated readings.

| Home | Mods → Analog FPV |
| --- | --- |
| ![Chip temperature on Home](../../../docs/images/screenshots/n3-home.png) | ![Picture controls on N3](../../../docs/images/screenshots/n3-analog.png) |

## Five-way controls

- Push **Left** on DJI's home screen or over analog video for the TWGlass rail. Choose
  Home, Mods, Logs or System with **Up / Down**. Press **OK** or push inward to open a
  category. **Back** moves up one level and closes the rail. System can move the rail to
  the left. Inward and outward mirror with it.
- **Home → Start Analog** opens the receiver. Over analog video, tap **Up** to open the
  quick bar directly or hold **Up** for the console. Press **OK** on video to open Analog
  FPV at **Band and channel**, then **OK** for the same bar.
- On the quick bar **Left / Right** select Exit Analog, Search, Band or Channel.
  **Up / Down** edit the last two. Frequency previews the proposed channel and signal
  describes current reception. **OK** tunes. **Back** or ten seconds idle discards pending
  edits and returns to the picture or the menu that opened the bar.
- From video, **Back** selects Exit Analog. **Exit Analog** and **Search** over live video
  both require two presses of **OK** within five seconds. Search interrupts the picture.
  Keep the aircraft disarmed for bench checks. N3 does not provide reliable arming status.
- Over HDZero the same bar has **Exit HDZero**, **Search** and HDZero's own bands and
  channels. **Up** opens it on Band and **Back** on Exit HDZero. The console and the grid
  belong to Analog.
- Over Analog and HDZero, with a signal or without, **Down** opens DJI's top bar and **Right** its left
  menu, as on DJI's home screen. While one is open every key is DJI's, and DJI's own OSD shows in place of
  the TWGlass HUD. **Back** closes it.
- **Record** on the top bar (**Down**, then **OK**) starts and stops DJI's recorder for Analog and HDZero.
  The HUD shows a red dot and the time. The recorder takes what the goggles show, so a menu is in the file
  while it is open. Files are `DCIM/100MEDIA/DJI_*.MOV` on the microSD, without sound. A recording ends
  when you leave Analog or HDZero. It does not run together with TWGlass's own **Analog DVR**.
  A computer on the USB cable gets the microSD from DJI's software: unplug it to record.
- DJI's **Switch Aircraft** menu has an **ANALOG** row, and an **HDZERO** row when HDZero is
  installed. OK on one starts that receiver, and OK on an aircraft ends it. Both refuse while DJI
  reports an aircraft in the air.
- The goggles stay on while Analog or HDZero is open, with a signal or without. Switch them
  off after flying.
- Search opens the grid. It marks scan results in green. **Left / Right** move within
  a band and **Up / Down** select the nearest channel in the next band. The grid and bar
  skip frequencies outside the N3 tuner range. **OK** tunes and **Back** cancels.
- In Mods, **Left / Right** change switches, volume, live picture and HUD settings.
  Receiver changes open a preview. **OK** applies the selection and **Back** cancels.
  The preview under **Analog HUD** uses sample data.
- **Mods → Screen Cast** switches the N3 Screen Cast bridge on or off. It is on by default at
  boot; PC receivers find the N3 over USB through ADB and receive the displayed screen
  (DJI liveview, Analog FPV or HDZero). No host command is needed to toggle it.
- **Mods → Display → Home wallpaper / Screensaver** pick from the G3 presets **Bromo**,
  **Aurora**, **Stars**, **Contours**, or stock DJI. **Bromo** is the default home wallpaper on
  N3. Any 1920×1080 JPEG placed in `/data/local/tmp/odji/bg/` also appears in both pickers.
  Home wallpaper applies at the next UI start; a new screensaver file is read as the slideshow
  cycles. DJI's UI slides the screensaver to the left, so a picture that is not 2304×1080, the
  size of DJI's own, is scaled to fill that (a 1920×1080 one loses 90 rows at the top and at the
  bottom).

![N3 quick bar](../../../docs/images/screenshots/n3-quick.png)
![N3 HUD preview and colour picker](../../../docs/images/screenshots/n3-hud.png)

## Bench controls and picture settings

Keep the aircraft off. Both scan modes retune the only receiver. The menu checks
fresh status and blocks the new scans during recording, on a reported armed state
or at a reported hot chip temperature. N3 may omit the temperature or arming state.

- **Search on Analog start** defaults to off. When enabled, confirm the search from
  **Home → Start Analog** with DJI idle. A detected camera becomes the tuned channel.
  With no candidate the receiver keeps the saved channel. Boot and an existing video
  session never trigger this search.
- **Live spectrum** requires two confirmations over analog video. The sweep takes up
  to eight seconds. From All four, changing to the scanner's receiver and back comes
  on top. Bars show estimated channel levels in frequency
  order, with duplicate frequencies counted once. The quietest readout waits for
  a complete sweep. This is a sequential RSSI scan. Press **Back** to stop and
  return to the original tuning, including fine tuning.
- In the web app, **Camera profiles** saves named picture settings in this browser.
  Select a profile, review the differences and press **Apply**. Channel, antennas
  and HUD stay unchanged. Profiles do not follow you to a different browser.

For live analog video the presenter uses regular buffer returns at 50 or 60 Hz
to prioritize new fields close to the next display cycle. Irregular returns disable
the hint. This adds no intentional wait and leaves panel clocks unchanged.
Submit timing excludes camera capture and panel scanout. Use the
[paired bench procedure](../../../docs/n3-bench.md) for optical latency, power and heat.

## Internal four-antenna receiver

A new installation on a Goggles N3 running **01.00.0900, build 29024** starts with
**All four (bench)**. An installed one keeps its antenna setting: to change it, keep
the aircraft off, stop recording, select the option in the antenna menu and confirm
the video interruption. The same option is available through the web settings and
`./tg config analog antennas="ALL FOUR"`. Older values 6–8 remain dual.

The receiver requests all four internal inputs with maximum-ratio combining
on the radio's CP. It accepts only the combined `IQ8_MRC4` stream at 15.36 MS/s.
Each piece contains four power measurements and 2,016 complex samples. A
seven-tap low-pass filter and phase detector feed signed FM samples straight
into the existing TWGlass ring. There is no additional field queue. The
TWGlass CVBS decoder, video layer, HUD, DVR and Screen Cast use their usual
interfaces. HDZero has its own receiver path and starts from DJI mode.

- **All four** uses Auto gain, nominal tuning and colour at 10 or 20 MHz
  within 5470–5969 MHz. The previous gain, fine tuning and colour preferences
  stay in the configuration for the legacy receiver.
- Check `./tg status --json` during live reception. Look for `ant_active=FOUR`,
  `four_mask=15`, `four_gaps=0` and `four_fallback=0`. The mask means all four
  inputs reported nonzero power. Noise can also produce power. The HUD uses
  one estimated composite level. Confirm RF contribution separately by varying
  attenuation on each receive path on the bench.
- Lost samples cost the lines they hit. Reception stays on All four, and
  `four_gaps` counts each loss. A stream that stopped is started again, but not
  twice within 10 seconds.
- Selecting manual gain, a nonzero fine adjustment or B/W long range during
  reception selects the legacy path. So do a silent input, losses that keep
  coming (about 15 a second), a second stop, a hot chip reading and an
  unavailable CP. The first legacy picture took about 10 seconds on the bench.
  `./tg status` and the web app show the reason, as in
  `DUAL2+3 (fallback: samples lost)`. The legacy path tries the usual dual
  mode, which can itself fall back to single.
  Check the active receiver in the HUD. To retry, select another antenna mode
  and then select All four again. Search and spectrum interrupt reception and
  use the legacy scanner.
- **Stop**, `./tg stop` and a reinstall first wait until DJI has its radio back,
  35 seconds at most. If that takes longer they end with an error and leave the
  receiver running, so that it can finish.
- Before use beyond the bench, run the [matched comparison](../../../docs/n3-bench.md)
  and check DVR playback, Screen Cast, return to DJI and a subsequent HDZero
  session. N3 can lack temperature telemetry and reports a constant armed flag.
  Keep the aircraft off and use an external temperature probe when needed.

### Receiver source

The offline build uses the unmodified receiver subset of
[tinkerglass-org/tinkerglass-mod-analog](https://github.com/tinkerglass-org/tinkerglass-mod-analog/tree/61d6bfc07f896860a367a3fcf7b8e7de86102eac)
under AGPL-3.0-or-later with upstream notices and component licenses in the
archive. It builds the upstream images and radio library from source, selecting
the `zv300` contract independently of TWGlass G3. The settings, viewer, recording
and panel control code from upstream are outside the subset. The SHA-256 pin
is in [n3four.ts](../../../host/cli/src/n3four.ts). Reproduce the source archive
in an upstream checkout with Bash.

```sh
rev=61d6bfc07f896860a367a3fcf7b8e7de86102eac
git archive --format=zip --prefix="tinkerglass-mod-analog-$rev/" \
  -o "tinkerglass-mod-analog-$rev.zip" "$rev" \
  LICENSE LICENSE.analog-n3 NOTICE THIRD-PARTY-NOTICES README.md N3-receiver-notes.md \
  mod.json contract.json hook view/{antenna.h,fastgain.h,headband.h,iq_pack.h,load.c,load.h,radio.c,radio.h,ram_free.h,LICENSE.OpenDJI}
```

## Four-input bench decoder

The standalone decoder accepts a separate, synchronized raw I/Q source.
It can run independently of the internal radio.

- Interleave signed 8-bit `I0 Q0 I1 Q1 I2 Q2 I3 Q3` in sample order at 15.36 MS/s
  per lane, with no header or USB framing. In the web app choose an `.iq8x4`
  recording. One 200 ms window is 24,576,000 bytes.
- For a bench producer, the standalone binary's `stream-iq8x4` mode reads stdin
  in groups of 2,048 samples per lane and emits completed NV12 fields tagged
  `NTSC` or `PAL `. `NONE` signals loss of lock. End on a block boundary.
  A truncated block or input timeout ends the stream with an error.
- The decoder drops constant lanes, combines the surviving lanes with MRC,
  filters the combined I/Q before taking phase and repairs impulse noise.
  Losing both extra lanes leaves the remaining pair. A changing noise source
  can still count as a lane.

## Differences from Goggles 3

| G3 feature | N3 behavior |
| --- | --- |
| Remember last mode | The current N3 power-on path resets the mode to DJI O4. System shows this as read-only. Boot auto-start loads the mod. The channel and previous preference remain saved. |
| Bandwidth | 10 or 20 MHz for colour with both antennas. 20 MHz is sharper and its colours are truer; 10 MHz reaches slightly further. One antenna and B/W long range use 10 MHz and retain the setting. |
| Antennas | The original Auto, single and dual modes plus internal four-way MRC, the default of a new installation. |
| Picture shape | 4:3, 16:9 and Native 2x, drawn with G3's scaler on the display's video layer. Native 2x doubles NTSC pixels. PAL uses full height. |
| Color saturation | Starts at 100 % of the standard, as does the picture's detail. A saved 60 %, the earlier default, becomes 100 %. |
| Picture preset | Custom retains manual filters. Sharp disables temporal filtering and line concealment. Rescue enables both. Auto uses the smoothed click rate with hysteresis. Auto in rescue and Rescue reduce sharpening and colour gain as clicks increase. All three managed presets use automatic click filtering. |
| Reception HUD and HUD size | Right, left or off, four sizes, layout, font, colour and preview. HUD changes send only the HUD settings. Beside a 4:3 picture the card includes the goggles' battery. |
| Click filter | Auto, single samples, median 3 or median 5. N3 processes demodulated samples. G3's phase impulse option needs earlier phase data. |
| Channel filter | Internal four-way MRC and the standalone four-input decoder filter I/Q before demodulation. The picture decoder receives FM-S8. |
| Steady black level and sync flywheel | The N3 decoder tracks levels and timing internally. It has no independent G3-compatible switches. |
| Hold lost lines | Repairs groups of noisy lines and single lines with both noisy sync and unusually frequent FM clicks. Select Custom to compare on and off with the other filters unchanged. |
| Temporal filter | Uses N3 luma history. Switching the filter invalidates both field histories. |
| Low latency (beta) | G3's worker and queue controls depend on its sampling pipeline. No equivalent N3 latency switch or measured camera-to-eye parity. |
| Search on open | Optional search on confirmed Start Analog with DJI idle. Manual search is always available from the quick bar. |
| Temperature | Home and the rail show chip temperature, amber at 70 °C and red at 80 °C. Missing or expired data shows a dash. No separate panel temperatures, continuous video overlay alert or sound. |
| Other mods | N3 has its own DVR, sounds, display, G3 background presets (Bromo default), custom wallpaper/screensaver files in `/data/local/tmp/odji/bg/`, warnings, logs and telemetry. PC Display, network and phone casting, album integration and web wallpaper upload are outside the N3 runtime. |
| Shortcuts | Left opens the console and Up opens the quick bar as on G3. Down and Right open DJI's own menus over the picture. |

## Host checks · 2026-12-17

These timings predate the shared channel controls and receiver transition screens.

Linux x86-64, `cc -O3`, one pinned CPU, 30 warm-up draws and 300 measured draws per scene.
These are medians of three runs in microseconds. The full-paint baseline uses the same layouts
with the drawing optimizations reverted. Checksums agree across all 13 full scenes.
The test also compares each cursor transition with a fresh frame, pixel by pixel, on both docks.
All 13 scenes rendered byte-for-byte identically on Linux x86-64 and under Linux AArch64
emulation after giving the two font atlases distinct hidden ELF symbols. A separate ARM64
decoder check covered 192 PAL/NTSC configuration transitions, including resetting luma
history when temporal filtering changes. No live video was used for these checks.

| Drawing operation | Earlier full paint | Optimized paint |
| --- | ---: | ---: |
| Rail | 676 | 107 |
| Home | 1,400 | 349 |
| Analog FPV, full paint | 1,415 | 358 |
| HUD preview and picker | 1,805 | 621 |
| Quick bar | 274 | 136 |
| Analog FPV, two-row focus change | — | 57 |
| Analog FPV, scroll one line | — | 102 |

For orientation, a six-row G3 host pane with four tabs took about 68 µs to redraw a selection
with `tg_ui_reselect` in the same environment. It uses a different compositor. The timers cover
drawing alone and exclude input, clearing the surrounding buffer, composition, transport and display
refresh. They cannot establish latency on the goggles.

Run `pnpm test` on Linux for the regression suite. For the render benchmark, from the repository
root with the dependencies installed, run the following in Bash.

```bash
mapfile -t flags < <(node --import tsx --input-type=module -e \
  "import {n3MenuFlags} from './host/cli/src/build.ts'; n3MenuFlags('.').forEach(x=>console.log(x))")
cc -std=gnu11 -O3 "${flags[@]}" -Imods/analog/n3/analog-n3/mods \
  mods/analog/test/n3-menu-render.c -lm -o /tmp/tw-n3-render
/tmp/tw-n3-render check
/tmp/tw-n3-render bench
```

[Physical checks and remaining verification](../../../docs/safety.md#n3-analog-receiver)
