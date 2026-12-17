# Goggles 2 analog · owner backlog

Updated 2026-12-17. Scope is **Goggles 2 (ZV900)** with the owner's own
video source. See the [receiver guide](../mods/analog/g2/README.md) and
[safety notes](safety.md#goggles-2-analog-bench). Keep the tests on the bench.

**Goal** — On a clean unit, install from TWGlass, choose a channel, see live
video on both panels, stop, and return to normal digital video. No external
OpenDJI installation or desktop process should be required for reception.

## Ported natively into TWGlass · host-tested

- [x] Bundle and installer: receiver, `pigeon_adb`, `pigeon_iq_tx`, `die_probe`,
  RTA7 hook and OpenDJI MIT display mods are built by `./tg web` and verified
  against the bundle manifest.
- [x] Stock-image gate: pulls the unit's own `normal.img`, `cp.img`, `info.img`
  and checks the `10.00.81.84` SHA-256 set plus bootarea; other images are refused.
- [x] Patch builder in the page: LRFS ADB branch, RTOS/X164 5.8 GHz band and
  channel tables, plaintext repack; public TBIE key supplied by the operator,
  never embedded.
- [x] Volatile bringup/restore: stops/starts `dji.sdrs_agent_service`, GPIO0
  reset, BootROM `brload`, LK `fastboot` of only the six allowed `modem-*`
  partitions (never `modem-pub_key`), stock agent restore on Stop/Recovery.
- [x] Producer and display control: chunks `pigeon_iq_tx` through `pigeon_adb`
  (15.36 MS/s colour or 7.68 MS/s mono), streams the receiver into preview and
  the OSDR canvas, runs the display mods with `LD_PRELOAD`, and restarts stock
  `dji_glasses` on Stop. Channel changes re-patch and reload LK.
- [x] Tests: synthetic IM*H decrypt/repack/patch offsets, hash and partition
  guards, simulated bringup/restore, producer chunks, display route copy,
  bundle install/remove, receiver display/pattern canvas.

## G2 console

- [x] Host checks for the G3 drawer layout, USB controls, channel grid,
  quick bar, scanner demo, HUD and session-only picture controls.
- [ ] Check text and icons in both eyes, panel alignment, responsiveness
  during video, signal loss and return to the stock display on exit.
- [ ] Map and verify the G2 touchpad. Current navigation uses USB.
- [ ] Validate sources for signal, antenna, channel and CPU temperature
  before displaying measurements. Verify live scanning and tuning separately.

## P0 · Inputs needed from the owner

- [ ] **Identify the test unit.** Record the model, Android incremental build,
  ABI, DJI firmware version and radio version separately. Confirm an authorized
  ADB connection. The [OpenDJI bench report](https://github.com/LAP87/OpenDJI/blob/c27c5437934d34f22fd5c3caf79d50cf0c5248a7/docs/g2-analog.md)
  names Android build 19109 and radio image 10.00.81.84. Matching either
  value alone does not establish compatibility. Keep serials and raw device
  logs out of Git.
- [ ] **Validate the ported radio source on the unit.** Run the native TWGlass
  flow from a cold boot: image gates, LK bringup, `pigeon_iq_tx` producer and
  Stop/Recovery restore. TWGlass does not embed the TBIE key or distribute a
  radio image; the operator supplies the public key. Power-cycle recovery must
  also be exercised.
- [ ] **Verify channel and rate control.** With a known local signal, confirm
  that selecting two distinct receive frequencies (each a Stop ➜ Start with a
  new patched image and LK reload) actually changes reception. Check FM-S8 at
  15.36 MS/s and, if available, 7.68 MS/s monochrome, and test the experimental
  `lock-all-tables` extra slots. Record supported rates, time to first sample,
  time to sync and whether the previous setting is restored on stop.
- [ ] **Confirm visibility in both eyes.** Run the moving-bar display test and
  record whether the stock wallpaper covers it, whether motion is continuous,
  and whether the normal UI returns. Compare the default `sdr-view` fullscreen
  route with the optional VIDEO0 route. A successful canvas submission alone
  does not pass this check.

## P1 · Hardware acceptance

- [ ] **Live path.** Compare an identifiable moving subject on the source,
  web preview and both panels. Check geometry, colour and NTSC/PAL detection.
  Switch the source off, confirm the picture clears, then confirm recovery.
  Record visible cadence and camera-to-eye delay separately from decoder time.
- [ ] **Shutdown and recovery.** Check Stop, unplugging USB, closing the tab,
  loss of input and a cold restart. Verify that the original radio mode, UI
  and digital link return, that the receiver releases its resources, and
  that removing TWGlass leaves unrelated files and settings intact.
- [ ] **Sustained run.** With the goggles ventilated, record duration,
  temperature trend, dropped fields and disconnects. Stop on any warning
  or loss of normal cooling. Verify normal digital operation again.

## Handoff

Share one sanitized result per build with the TWGlass commit, test item,
pass/fail, expected and observed behaviour, and recovery outcome. Keep the
feature experimental until the clean-install, radio, visible-picture and
recovery checks pass together. Do not attach proprietary firmware, keys,
account details or private recordings.
