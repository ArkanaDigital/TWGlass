# analog-n3 source used by TWGlass

Vendored from [TamairNV/analog-n3](https://github.com/TamairNV/analog-n3) at commit
`9c30240c25d56816880b861e708bebcf296d3dd3` (GPL-3.0-or-later; original OpenDJI parts
remain MIT, see `LICENSE.MIT` and `mods/LICENSE`).

Only the N3 receive path, the UI/display mods it needs and the boot launcher are kept:

- `sdr/`: Sparrow2 AP/CP hooks, the ARM64 SDR/CVBS/DVR daemon, `s2_usb3_ctl`, the
  `die_probe` BootROM/LK helper and `s2_rf_switch.sh`.
- `mods/`: the `odji` loader and the in-goggles mods (`analog-menu`, `sdr-view`,
  `display-hook`, `input-guard`, `switch-aircraft`, `sounds`, `background`, `cal-hide`,
  `menu-inject`) with their default themes.
- `n3boot/`: `n3_boot.c` (`/vendor/b.so`) and the N3 `odji_boot.sh` launcher.

TWGlass builds these sources in `host/cli/src/build.ts` (`buildN3Analog`) with the Android
NDK and `arm-none-eabi-gcc`, rewrites the `/tmp/odji-*` shared-memory paths to
`/data/local/tmp/o/*` exactly as upstream `n3boot/build/patch_tmp_paths.py` does, and serves
the verified result from `bundle/n3-analog/` to the N3 Analog installer in the web app.
No DJI firmware, decompiled code or vendor binaries are included.

Changes made locally:
- `mods/mods/analog-menu/` uses the [TWGlass four-tab console](../README.md) with the G3
  font atlases, icons, transparent overlay and quick bar. The N3 UI build embeds the font license.
- `sdr/cvbs/picture.h` applies picture presets to the existing N3 filters. A change in temporal
  filtering invalidates both luma histories. Missing sensor readings are omitted from status.
- `mods/mods/sdr-view/g3_analog_hud.h`: the 4:3 side-mid HUD matches the G3 TWGlass layout
  (compact 52 px-scaled icon in the right pillar bar at y 455, `MRC`/`AUTO`/`FIX` label, signal
  rows, channel and dB, no duplicated battery block).
- `mods/mods/menu-inject/menu_inject.c`: the stock menu row is titled `TWGlass` (`Mods`).
- `sdr/s2_ap_hook.c`: the N3 build defines `ODJI_N3_RX_ONLY` and omits the debug IQ
  streamer/benchmark commands from the AP hook so it fits the 24 KiB ITCM region with the
  older `arm-none-eabi-gcc` versions used in CI; the receiver command path is unchanged.
- `sdr/s2_cp_hook_n3.c`: removes the unused CP benchmark op and shares the segment/click
  threshold setup so the CP hook stays under its 6,912-byte ITCM limit on GCC 12–16.

`host/cli/src/build.ts` supplies the shared UI includes, fonts and timing limits to the menu
and builds the two Sparrow2 hooks with unused-section removal (`-ffunction-sections
-fdata-sections -Wl,--gc-sections`).
