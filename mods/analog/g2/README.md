# Goggles 2 internal analog bench

Experimental Linux tools for DJI Goggles 2 (ZV900). TWGlass has not verified
internal analog reception on any G2 firmware. Keep these tools on the bench. They
run separately from the web installer, G3 runtime, N3 decoder and PC Display.

## Feasibility

[DJI's specifications](https://www.dji.com/goggles-2/specs) list 5.725–5.850 GHz
and a 1920 × 1080 panel per eye at up to 100 Hz. This covers part of the 5.8 GHz
video band. [DJI's compatibility note](https://support.dji.com/help/content?customId=01700007228&documentType=&lang=en&paperDocType=ARTICLE&re=US&spaceId=17)
rules out stock analog support on this model. DJI FPV Goggles V2 is a different product.

[OpenG2](https://github.com/unRealityWorks/OpenG2#status) lists analog SDR as
work in progress. Its firmware status does not establish a usable sample stream
on V01.05 or V01.14. [HaloOS](https://halo.racecopter.io/) lists P1 analog work in
development and separately describes an external capture card. Neither provides
a public G2 radio interface that TWGlass can use here. No OpenG2 code is used
in this receiver.

[OpenDJI's G2 bench guide](https://github.com/LAP87/OpenDJI/blob/main/docs/g2-analog.md)
reports a first NTSC colour picture on the G2 panels from the goggles' own radio
on 2026-12-13, with the code public since 2026-12-14
([pull request](https://github.com/LAP87/OpenDJI/pull/68)). The report covers one
unit whose radio image is versioned 10.00.81.84, which matches no public
firmware package. It runs a modified copy of the radio's stock image from RAM,
and a restore step returns the stock radio. Its stated limits are a channel change of about 30 s,
4 to 10 frames per second in the first run and periodic noise bands whose fix
is not yet tested on hardware. TWGlass has not reproduced it and knows of no
independent confirmation (checked 2026-12-17).

That route differs from the one these tools test. There the radio's own
processor does the FM step and passes phase samples over its internal USB link
to a program on the goggles. No V4L2 SDR node is involved, so `probe` and
`check` do not cover it. The [OpenDJI](https://github.com/LAP87/OpenDJI) FM/CVBS
decoder already in TWGlass takes complex samples. Using that route here would
need a phase-sample input for the decoder, a reader for that link, enough CPU
throughput and a supported way to present fields on the panel. The radio image
derives from DJI's firmware. A digital H.264 input such as
Virtual Flight cannot supply the radio samples.

## Build and test on Linux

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

The candidate path and limits come from `zv900.analog` in `contract/targets.json`.
The path is a hypothesis. A missing node leaves other driver designs untested.
The input must already be tuned and support read-only capture of CU8, CS8 or
CU16LE at 7.68, 15.36 or 20 MS/s. These are test rates. At 15.36 MS/s the raw
input alone requires 30.72 MB/s for CU8 and 61.44 MB/s for CU16LE. The receiver
rejects USB SDRs, never sets radio parameters and does not change firmware.

## Evidence still needed

Linux tests use synthetic FM, a simulated driver and pixel readback on an SDL
surface. ARM emulation also checked 640 × 240 NTSC and 640 × 288 PAL fields
and recovery across a signal gap. Emulator timings cannot predict G2 latency.

On a physical unit, verify the firmware version and ABI, then correlate a known
local source going on and off with the received picture. Check sustained decode
and display timing, temperature, signal recovery and return to the stock UI.
Until then there is no on-device analog mode or supported firmware matrix.
