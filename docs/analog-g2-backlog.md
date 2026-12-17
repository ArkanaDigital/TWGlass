# Goggles 2 analog · owner backlog

Updated 2026-12-17. Scope is **Goggles 2 (ZV900)** with the owner's own
video source. See the [receiver guide](../mods/analog/g2/README.md) and
[safety notes](safety.md#goggles-2-analog-bench). Keep the tests on the bench.

**Goal** — On a clean unit, install from TWGlass, choose a channel, see live
video on both panels, stop, and return to normal digital video. No external
OpenDJI installation or desktop process should be required for reception.

## P0 · Inputs needed from the owner

- [ ] **Identify the test unit.** Record the model, Android incremental build,
  ABI, DJI firmware version and radio version separately. Confirm an authorized
  ADB connection. The [OpenDJI bench report](https://github.com/LAP87/OpenDJI/blob/c27c5437934d34f22fd5c3caf79d50cf0c5248a7/docs/g2-analog.md)
  names Android build 19109 and radio image 10.00.81.84. Matching either
  value alone does not establish compatibility. Keep serials and raw device
  logs out of Git.
- [ ] **Obtain a supported radio source.** Establish which authorized interface
  can start and stop a receive-only Pigeon stream on this unit from a cold
  boot. Supply its interface contract and supported versions, or a documented
  platform SDR driver. USB enumeration alone is insufficient. The stock G2
  producer is the blocker for one-click analog on a clean unit. TWGlass does
  not alter firmware verification or distribute a radio image.
- [ ] **Verify channel and rate control.** With a known local signal, confirm
  that selecting two distinct receive channels actually changes reception.
  Check FM-S8 at 15.36 MS/s and, if available, 7.68 MS/s monochrome. Record
  supported rates, time to first sample, time to sync and whether the previous
  setting is restored on stop. The existing Pigeon frequency label is metadata.
- [ ] **Confirm visibility in both eyes.** Try the independent moving test
  pattern before attempting live video. Record whether the stock wallpaper
  covers it, whether the motion is continuous, and whether the normal UI
  returns after the test. A successful VIDEO0 submission alone does not pass
  this check. If it stays hidden, identify an authorized foreground display
  surface available to a standalone client on that build.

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
