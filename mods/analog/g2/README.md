# Goggles 2 internal analog bench

The experimental receiver for DJI Goggles 2 (ZV900) uses TWGlass's N3
FM-S8 decoder with the internal Pigeon stream. The web app installs one
standalone receiver with a browser preview and a VIDEO0 client. Only
synthetic video has been tested. Keep it on the bench.

This model is distinct from DJI FPV Goggles V2. [DJI's compatibility
note](https://support.dji.com/help/content?customId=01700007228&documentType=&lang=en&paperDocType=ARTICLE&re=US&spaceId=17)
rules out analog input on stock Goggles 2. Virtual Flight takes H.264
video and cannot supply the receiver's radio samples.

## Install from the web app

Use an NDK build of TWGlass in desktop Chrome or Edge. Connect Goggles 2
with USB debugging already authorized. The app checks the model, ARM64 ABI,
Android API level (28 or newer), build and file locking support. It does
not change the USB mode. A standard `flock` or BusyBox with `flock` is required.

1. Open **Goggles 2 → Analog → Connect for analog**.
2. Choose **Install & test receiver**. TWGlass verifies the file hash,
   runs the synthetic decoder test and publishes the executable in temporary
   storage. There is no separate display package or boot service.
3. **Check inputs** lists the local platform SDR and any unique Pigeon
   candidate. A Pigeon stream must already be active. Choose its current
   rate. If an SDR driver reports a supported RF tuner, an optional whole
   MHz setting applies to that input only. Leave it empty to keep the channel.
4. Use **Preview** to check live video in the browser. On Android build
   19109, **Test display** submits a moving white bar to VIDEO0 for eight
   seconds without needing a radio. Only confirm visibility if both eyes
   show movement and the normal UI returns. This enables **Show on goggles**
   for this session. If the stock UI covers the picture, leave the box clear.
5. Keep the tab and cable connected. **Stop** requests a clean shutdown.
   Wait for confirmation before **Disconnect** or **Remove receiver**.
   Removal checks the current build's hash and refuses an active reader.

The web receiver runs independently of OpenDJI's launcher and canvas.
The stock radio producer remains an open [hardware prerequisite](../../../docs/analog-g2-backlog.md).
Neither a successful USB probe nor a submitted display frame confirms
reception on a physical unit.

## Pigeon compatibility

[OpenDJI](https://github.com/LAP87/OpenDJI/pull/68) reported NTSC video from
the G2 radio. The [first bench report](https://github.com/LAP87/OpenDJI/blob/c27c5437934d34f22fd5c3caf79d50cf0c5248a7/docs/g2-analog.md)
covered one unit with radio image 10.00.81.84 and measured 4 to 10 frames
per second. Its [follow-up](https://github.com/LAP87/OpenDJI/pull/69)
added a full-screen display path and a lower sample rate. TWGlass follows
the [OpenDJI receiver interface](https://github.com/LAP87/OpenDJI/blob/c27c5437934d34f22fd5c3caf79d50cf0c5248a7/sdr/pigeon_sdr_daemon.c).
TWGlass needs a compatible FM-S8 source. It cannot activate analog mode
on the stock Pigeon radio and includes no radio image or display hook.

Build the ARM64 Android receiver with the Android NDK.

```sh
./tg dev g2 --android
```

The output is `out/g2/pigeon_sdr_daemon`. A web build with the NDK also offers
the same file and its SHA-256 in **Goggles 2 → Analog → Manual download**.
Downloading it does not change the goggles.

Use a single reader. In an existing OpenDJI session the binary can also take the place of
OpenDJI's host receiver. Its launcher form is
`-d --ntsc --freq 5804 USB_DEVICE`, with `--pal` or `--auto` for other sources.
The frequency is reported as metadata only. The reader acknowledges startup
after claiming the USB input and opening the canvas, allows up to 60 seconds
for the first samples, updates `analog.status` and accepts `stop` in
`analog.cmd`. Stopping this process only releases the reader and blanks the
canvas. The session owner remains responsible for stopping the producer
and returning to the normal UI.

For foreground use with an active stream, `panel --pigeon USB_DEVICE`
publishes to the same OpenDJI OSDR canvas until SIGINT, SIGTERM or input
failure. Supply the exact internal USB device node. The reader checks the
USB descriptors and submits only bulk input requests. It leaves a busy
interface alone.

- The default input is signed FM-S8 at 15.36 MS/s. Append `--7m68` for a
  matching 7.68 MS/s monochrome stream. These are headerless FM increments,
  distinct from BBD1 containers, phase bytes and I/Q.
- The decoder keeps incomplete sample groups across USB transfers. A gap
  over 20 ms restarts sync acquisition. After 100 ms without a valid field
  the display clears. A two-second input stall ends reception.
- Two complete fields of the same standard establish lock. The canvas
  shows 4:3 video with black side bars in a 640 × 360 ARGB surface.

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
`zv900.analog` in `contract/targets.json`.
The path is a hypothesis. A missing node leaves other driver designs untested.
The input must already be tuned and support read-only capture of CU8, CS8 or
CU16LE at 7.68, 15.36 or 20 MS/s. These are test rates. At 15.36 MS/s the raw
input alone requires 30.72 MB/s for CU8 and 61.44 MB/s for CU16LE. This V4L2 path
rejects USB SDRs. These commands leave the radio settings alone. Only
the explicit `--tune` option for web preview or screen mode requests an RF
change on a compatible platform SDR. Normal shutdown restores the exact
original driver value and reads it back.

## Evidence still needed

Linux tests cover both FM-S8 rates, simulated USB completions, NTSC and
PAL, loss and recovery, the shared display, launcher commands, V4L2 input
and SDL pixel readback. With synthetic FM-S8, Linux ARM64 under QEMU and
x86-64 produced byte-identical Y4M fields for both standards at both rates.
Emulator timings cannot predict G2 latency.

On a physical G2, verify the firmware version and ABI, then correlate a
known local video source going on and off with the received picture.
Check colour, sustained display timing, temperature, signal recovery
and return to the stock UI. No G2 firmware is verified for this receiver.
