# Goggles 2 internal analog bench

The native analog receiver for DJI Goggles 2 (ZV900, internal Pigeon radio) is
built from TWGlass's N3 FM-S8 decoder, TWGlass's own receiver and the OpenDJI
Pigeon control/display sources vendored under `opendji/` (MIT). From an
authorized root-ADB session the web app installs the helpers and display mods,
patches the unit's **own** stock Pigeon images in the page, brings the radio up
through volatile LK mode 0, streams the receiver into the browser and publishes
to the goggles' display. No external OpenDJI installation or desktop process is
needed for reception.

Only synthetic and simulated tests have run in TWGlass. OpenDJI's bench report
verified the same approach on a physical unit (Android build 19109, radio image
10.00.81.84); the TWGlass native flow is not yet verified on hardware. Keep it
on the bench.

This model is distinct from DJI FPV Goggles V2. [DJI's compatibility
note](https://support.dji.com/help/content?customId=01700007228&documentType=&lang=en&paperDocType=ARTICLE&re=US&spaceId=17)
rules out analog input on stock Goggles 2. Virtual Flight takes H.264 video and
cannot supply the receiver's radio samples.

## Install and run from the web app

Use an NDK build of TWGlass in desktop Chrome or Edge, with `arm-none-eabi-gcc`
available at build time. Connect Goggles 2 with root ADB already authorized
(**Enable root ADB**, then power-cycle). The app checks the model, ARM64 ABI,
Android API level (28 or newer), Android build 19109 and `flock`/BusyBox. The
native radio also requires the stock Pigeon image set 10.00.81.84; the app
verifies the SHA-256 of the unit's own `normal.img`, `cp.img`, `info.img` and
`bootarea.img` before patching and refuses any other image set. Nothing is
patched or written before those checks pass.

1. Open **Goggles 2 → TWGlass → Connect**.
2. **Install TWGlass** verifies the build manifest and the ARM64 receiver
   (published in `/data/local/tmp/twglass-g2-<receiver-sha>`), runs its
   synthetic decoder test and installs the Pigeon helpers and display mods in
   `/data/local/tmp/twglass-g2-pigeon-<manifest-prefix>/`.
3. **Test display** starts the display mods, submits an independent moving
   white bar for eight seconds and restores the stock UI. Confirm that both
   eyes show movement and the normal screen returns, then tick the checkbox.
   Choose **Open console** for the [menu alone](#twglass-console) or continue
   to step 4 for live video.
4. Paste the public o-gs **`TBIE-2020-02`** key (32 hex characters; it is not
   embedded in TWGlass and stays in the tab), choose a receive frequency
   (5470–5969 MHz) and rate (15.36 MS/s colour or 7.68 MS/s mono), then
   **Start analog**. TWGlass reads the stock images, patches them in the page,
   uploads only patched copies to `/data/local/tmp`, loads them over volatile
   LK, starts the Pigeon FM-S8 producer, the display mods and the receiver, and
   shows the browser preview plus both goggle panels.
5. **Stop** stops the producer and receiver, restores the stock Pigeon radio
   through `dji.sdrs_agent_service` and the GPIO reset, and restarts the stock
   `dji_glasses` UI. Wait for the stopped message before **Disconnect** or
   **More → Remove TWGlass**. A channel change needs Stop then Start again (the
   channel is pinned in the patched image and loaded with LK; OpenDJI measured
   about 30 seconds per reload). **More → Recovery → Restore stock radio and screen**
   is available if a previous session was interrupted. A forced tab close,
   cable pull or power loss can leave the patched radio running until a
   power-cycle, which also returns the radio to stock.

### TWGlass console

**Open console** shows the G3-style drawer on the G2 display without starting
the radio or asking for a key. Use the USB controls in the browser. With a
button focused, the arrow keys move, Enter selects and Esc goes back.
When the drawer is closed, Left opens it, Up opens the quick bar and OK
opens the channel grid. **End console** returns to the stock display.

- **Home** shows video status. **Mods → Analog FPV** has the 65-channel
  grid, quick bar and HUD position and size. Channel picks are previews.
  **Scanner preview** uses simulated samples only in the standalone console.
- During **Start analog**, the same drawer provides **Steady black level**
  and **Sync flywheel**. The HUD shows sync, format, colour lock and input
  rate. Dashes mark unavailable antenna, channel, signal and CPU readings.
- **Logs** lists recent session events. **System** dims the menu.
  Settings last for this session. There is no boot entry or touchpad input.

The console has been tested on the host only.

### What the native radio writes

- Only `/data/local/tmp/twglass-g2-pigeon-<manifest-prefix>/` (patched
  `normal_volatile.img`, `cp_volatile.img`, `info_volatile.img` and helpers)
  plus transient state/canvas/log files under `/data/local/tmp/odji/`.
- The patched images are loaded via LK fastboot into the `modem-*` staging
  partitions `modem-share_info`, `modem-rta7_nvram`, `modem-rf_nvram`,
  `modem-amt`, `modem-package` and `modem-normal`. **`modem-pub_key` is
  deliberately omitted**, so Pigeon LK stays in checksum-only verify mode 0.
  No `/vendor` or `/system` write, no bootloader/efuse/OTP/RPMB write and no
  flash update is performed. The stock `dji_sdrs_agent` re-stages all stock
  images from `/vendor/modem_firmware/pigeon` on every normal boot; Stop and
  Recovery explicitly trigger that path.
- The LRFS patch makes `system/bin/setup_usb.sh` choose its ADB branch;
  `cp.img` gets the receive-only RTA7 IQ-ring hook, the widened 5.8 GHz Band 4
  range and channel/search table values in RTOS/X164. The patched containers
  are plaintext with recomputed checksums. No radio image is distributed and
  the user's stock files are never modified.
- An advanced checkbox exposes OpenDJI's `--lock-all-tables` extra 5.8 GHz
  slots (`0x0E8C24..`, `0x0E8DDC..` etc.); it is off by default because OpenDJI
  had not completed live RF bench verification for those slots.

### Display mods

The verified display path is OpenDJI's `libodji_loader.so`,
`mod_display_hook.so` and `mod_sdr_view.so` (with `/data/local/tmp/odji/g2-fullscreen`)
started by restarting `dji_glasses` with `LD_PRELOAD` and `ODJI_MODS_DIR`; TWGlass
copies only the chosen route into its own mods directory under the stage path.
An optional `VIDEO0` route (`mod_g2_video0.so`) is also built and selectable in
Advanced; OpenDJI observed that `VIDEO0` plane 4 can stay behind the stock
`GRAP0` wallpaper, so the fullscreen `sdr-view` route is the default. The
display mods have no boot service and no `/vendor` install; **Test display**
gates live video on the operator seeing the test bar and the stock UI returning.
`Stop` and **Restore** restart stock `dji_glasses` without the preload.

## Pigeon compatibility

[OpenDJI](https://github.com/LAP87/OpenDJI/pull/68) reported NTSC video from
the G2 radio. The [first bench report](https://github.com/LAP87/OpenDJI/blob/c27c5437934d34f22fd5c3caf79d50cf0c5248a7/docs/g2-analog.md)
covered one unit with radio image 10.00.81.84 and measured 4 to 10 frames per
second. Its [follow-up](https://github.com/LAP87/OpenDJI/pull/69)
added the fullscreen display path, lower sample rate and extra table patches.
TWGlass follows the [OpenDJI receiver interface](https://github.com/LAP87/OpenDJI/blob/c27c5437934d34f22fd5c3caf79d50cf0c5248a7/sdr/pigeon_sdr_daemon.c)
and ports the Pigeon image patcher (`pigeon_patch_analog.py`), volatile
bringup (`pigeon_bringup.py`), on-die RTA7 hook and FM-S8 producer
(`pigeon_rta7_hook.c`, `pigeon_iq_tx.c`, `pigeon_adb.c`), helper loader and
display mods into TWGlass (`mods/analog/g2/opendji/`, MIT). TWGlass's native
flow uses its own receiver and ADB/WebUSB UI; there is no external OpenDJI
process.

The frequency is no longer only metadata on the native path: it is pinned in
the patched RTOS/X164 tables and loaded with LK. Runtime `CMD_SET_NF` is present
in the hook but OpenDJI's live test showed CEVA X164 caches its tuned channel
in private TCM, so the native UI changes channel by stopping and re-patching
for a new LK reload.

### Receiver binary and OpenDJI compatibility mode

Build the ARM64 Android receiver with the Android NDK.

```sh
./tg dev g2 --android
```

The output is `out/g2/pigeon_sdr_daemon`. `./tg web` builds the complete native
bundle (`bundle/g2-pigeon/manifest.json`, receiver, helpers and display mods)
with the NDK and `arm-none-eabi-gcc`; **Manual download** on the G2 page offers
the receiver and its SHA-256.

The receiver still accepts an already-running OpenDJI Pigeon stream or a
compatible platform SDR directly. Use a single reader. In an existing OpenDJI
session the binary can also take the place of OpenDJI's host receiver: its
launcher form is `-d --ntsc --freq 5804 USB_DEVICE`, with `--pal` or `--auto`
for other sources. The launcher publishes `analog.status`, consumes
`analog.cmd` and writes the OSDR canvas. `display --pigeon auto` adds the
browser preview and the OSDR canvas used by the native display mods;
`pattern` draws the moving display test bar on the canvas.

The receiver checks the USB descriptors and submits only bulk input requests.
It leaves a busy interface alone.

- The default input is signed FM-S8 at 15.36 MS/s. Append `--7m68` for a
  matching 7.68 MS/s monochrome stream. These are headerless FM increments,
  distinct from BBD1 containers, phase bytes and I/Q.
- The decoder keeps incomplete sample groups across USB transfers. A gap over
  20 ms restarts sync acquisition. After 100 ms without a valid field the
  display clears. A two-second input stall ends reception.
- Two complete fields of the same standard establish lock. The canvas shows
  4:3 video with black side bars in a 640 × 360 ARGB surface.

## Check a recording on Linux

```sh
./tg dev g2
out/g2/twglass-g2-check check --fms8 < capture.s8
out/g2/twglass-g2-check frame --fms8 --7m68 < mono.s8 > field.y4m
./tg dev g2 --viewer
out/g2/twglass-g2-view view --fms8 < capture.s8
```

`check` and `frame` require one second of raw samples. The viewer consumes
input as it arrives. These three commands also accept `--pigeon USB_DEVICE`
in place of `--fms8` for a live feed.

## Separate Linux V4L2 tests

```sh
./tg dev g2
out/g2/twglass-g2-check bench
out/g2/twglass-g2-check probe
out/g2/twglass-g2-check check
out/g2/twglass-g2-check frame > field.y4m

./tg dev g2 --viewer
out/g2/twglass-g2-view view
```

The checker links statically. Set `CC` for a cross build. ARM hard-float and
AArch64 builds cover two Linux ABIs. Neither is verified against G2 firmware.
The viewer requires target SDL2 development files through `pkg-config` at build
time, then a matching C runtime, SDL2 and a working application display.

- `bench` needs no driver. Each line times one second of synthetic PAL including
  unpacking, sync and decoding. A `decode_ms` of 1000 or more falls behind in
  that run. Faster results still exclude input, display and thermal load.
- `probe` reads the current [Linux V4L2 SDR](https://docs.kernel.org/userspace-api/media/v4l/dev-sdr.html)
  configuration. `SDR_INPUT` confirms a compatible platform interface only.
  `UNAVAILABLE` means the candidate device could not be opened or validated.
  `UNSUPPORTED`, `FORMAT` and `RATE` identify incompatible inputs.
- `check` reads one second of samples. NTSC and PAL counts are accepted fields
  after initial sync. `final=NONE` means there is no valid picture at the end.
- `frame` writes a single 4:3 YUV4MPEG2 field to standard output after the same
  check. Use the output only on exit code zero. No picture is emitted on loss.
- `view` presents each field directly in an SDL window. Escape or closing the
  window exits. A missing signal clears the picture. A stalled input ends the run.

Without an explicit input, the candidate V4L2 path and limits come from
`zv900.analog` and `zv900.analog.pigeonNative` in `contract/targets.json`.
The path is a hypothesis. A missing node leaves other driver designs untested.
The input must already be tuned and support read-only capture of CU8, CS8 or
CU16LE at 7.68, 15.36 or 20 MS/s. These are test rates. At 15.36 MS/s the raw
input alone requires 30.72 MB/s for CU8 and 61.44 MB/s for CU16LE. This V4L2 path
rejects USB SDRs. These commands leave the radio settings alone. Only the
explicit `--tune` option for web preview or screen mode requests an RF change
on a compatible platform SDR. Normal shutdown restores the exact original
driver value and reads it back.

## Evidence still needed

Linux tests cover both FM-S8 rates, simulated USB completions, NTSC and PAL,
loss and recovery, the shared display, launcher commands, V4L2 input and SDL
pixel readback. Host tests cover the synthetic IM*H reader/repack and analog
patch offsets, the image-hash gates, simulated LK bringup and restore,
forbidden-partition refusal, producer chunks, bundle install/remove and the
moving-bar canvas. With synthetic FM-S8, Linux ARM64 under QEMU and x86-64
produced byte-identical Y4M fields for both standards at both rates. Emulator
timings cannot predict G2 latency.

On a physical G2 verify the firmware version and ABI, install from TWGlass on a
clean unit, choose two distinct channels and both rates, confirm the picture on
both panels and in the browser, confirm the stopping source clears the picture,
and check shutdown, cable loss, cold restart and removal. Check colour,
sustained display timing, temperature and return to the stock UI. No G2
firmware is verified by TWGlass for this receiver.
