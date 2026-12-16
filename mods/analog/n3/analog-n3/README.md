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
- `mods/mods/analog-menu/analog_menu.c`, `themes/twglass/theme.json`: the menu uses the
  TWGlass Goggles 3 right-side console geometry/palette (212 px rail with category icons, 678 px
  content sheet, dark navy translucent sheets, gold selection), defaults to the right edge and
  the `TWGlass` theme, and the per-row/picker selection uses the G3 dark-blue fill with gold rim.
- `mods/mods/sdr-view/g3_analog_hud.h`: the 4:3 side-mid HUD matches the G3 TWGlass layout
  (compact 52 px-scaled icon in the right pillar bar at y 455, `MRC`/`AUTO`/`FIX` label, signal
  rows, channel and dB, no duplicated battery block).
- `mods/mods/menu-inject/menu_inject.c`: the stock menu row is titled `TWGlass` (`Mods`).

`host/cli/src/build.ts` invokes the upstream build flags and the N3 path rewrite unchanged.
