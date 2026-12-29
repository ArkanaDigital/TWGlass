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
  cycles.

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
- **Live spectrum** requires two confirmations over analog video. It interrupts the
  picture for up to eight seconds. Bars show estimated channel levels in frequency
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

## Four-input bench decoder

The internal receiver still delivers one demodulated FM-S8 stream from a single
antenna or ANT2+3. Its output cannot recover four independent antenna signals.
The standalone decoder accepts a separate, synchronized raw I/Q source.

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
  can still count as a lane. No internal four-antenna mode is advertised.

## Differences from Goggles 3

| G3 feature | N3 behavior |
| --- | --- |
| Remember last mode | The current N3 power-on path resets the mode to DJI O4. System shows this as read-only. Boot auto-start loads the mod. The channel and previous preference remain saved. |
| Bandwidth | 10 or 20 MHz for colour with both antennas. 20 MHz is sharper and its colours are truer; 10 MHz reaches slightly further. One antenna and B/W long range use 10 MHz and retain the setting. |
| Antennas | Auto, either N3 antenna, or both together. Four-way MRC requires an external synchronized I/Q source on N3. |
| Picture shape | 4:3, 16:9 and Native 2x, drawn with G3's scaler on the display's video layer. Native 2x doubles NTSC pixels. PAL uses full height. |
| Color saturation | Starts at 100 % of the standard, as does the picture's detail. A saved 60 %, the earlier default, becomes 100 %. |
| Picture preset | Custom retains manual filters. Sharp disables temporal filtering and line concealment. Rescue enables both. Auto uses the smoothed click rate with hysteresis. Auto in rescue and Rescue reduce sharpening and colour gain as clicks increase. All three managed presets use automatic click filtering. |
| Reception HUD and HUD size | Right, left or off, four sizes, layout, font, colour and preview. HUD changes send only the HUD settings. Beside a 4:3 picture the card includes the goggles' battery. |
| Click filter | Auto, single samples, median 3 or median 5. N3 processes demodulated samples. G3's phase impulse option needs earlier phase data. |
| Channel filter | Pre-demodulation filtering applies to the standalone four-input decoder. The internal N3 picture decoder receives FM-S8. |
| Steady black level and sync flywheel | The N3 decoder tracks levels and timing internally. It has no independent G3-compatible switches. |
| Hold lost lines | Repairs groups of noisy lines and single lines with both noisy sync and unusually frequent FM clicks. Select Custom to compare on and off with the other filters unchanged. |
| Temporal filter | Uses N3 luma history. Switching the filter invalidates both field histories. |
| Low latency (beta) | G3's worker and queue controls depend on its sampling pipeline. No equivalent N3 latency switch or measured camera-to-eye parity. |
| Search on open | Optional search on confirmed Start Analog with DJI idle. Manual search is always available from the quick bar. |
| Temperature | Home and the rail show chip temperature, amber at 70 °C and red at 80 °C. Missing or expired data shows a dash. No separate panel temperatures, continuous video overlay alert or sound. |
| Other mods | N3 has its own DVR, sounds, display, G3 background presets (Bromo default), custom wallpaper/screensaver files in `/data/local/tmp/odji/bg/`, warnings, logs and telemetry. G3 recorder timing correction, PC Display, network and phone casting, album integration and web wallpaper upload are outside the N3 runtime. |
| Shortcuts | Left opens the console and Up opens the quick bar as on G3. To use DJI's own menu, leave analog with Back and confirm Exit Analog with OK twice. |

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
