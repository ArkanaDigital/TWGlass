// A short recording goes directly to stdin. The decoder never stores it on the goggles.
import { targets } from "#core/targets.ts";
import { unpackField } from "./n3.ts";

const { rate, captureMs } = targets.zv300.analog.decoder;
export type Format = "phase8" | "cs16";
export function sampleBytes(format: Format) {
  if (format !== "cs16" && format !== "phase8") throw new Error("Unsupported N3 recording format.");
  return rate * captureMs / 1000 * (format === "cs16" ? 4 : 1);
}

export function decodedField(bytes: Uint8Array) {
  const tag = new TextDecoder().decode(bytes.subarray(0, 4));
  if (tag === "NONE") throw new Error("No stable video sync in this recording.");
  const standard = tag === "NTSC" ? "NTSC" : tag === "PAL " ? "PAL" : null;
  if (!standard) throw new Error("The N3 decoder did not return a picture.");
  return { standard, ...unpackField(bytes.subarray(4), standard === "NTSC" ? 240 : 288) };
}

// Synthetic FM CVBS, two luminance levels, interlaced half-lines as in video_test.c.
// A full turn is 65536. The test verifies both sync and the decoded pixel levels.
export function pattern(pal: boolean) {
  const data = new Uint8Array(sampleBytes("phase8"));
  const half = rate / (pal ? 15625 : 15734.2657) / 2;
  let phase = 0;
  for (let h = 0; h * half < data.length; h++) {
    const f = h % (pal ? 625 : 525);
    const pulse = f >= 18 ? (h % 2 ? 0 : 4.7) : f >= 6 && f < 12 ? 27.1 : 2.3;
    const start = h * half;
    const sync = start + pulse * rate / 1e6;
    const line = start - (h % 2) * half;
    const end = Math.min(data.length, Math.ceil(start + half));
    for (let i = Math.ceil(start); i < end; i++) {
      const white = f >= 42 && i > line + 11 * rate / 1e6 && i < line + 36 * rate / 1e6;
      phase += i < sync ? -11474 : white ? 4694 : -6780;
      data[i] = phase >> 8;
    }
  }
  return data;
}

export function verifyPattern(frame: ReturnType<typeof decodedField>, pal: boolean) {
  const mid = frame.width * frame.height / 2;
  const pixel = (x: number) => frame.rgba[(mid + x) * 4];
  if (frame.standard !== (pal ? "PAL" : "NTSC") || pixel(160) < 180 || pixel(480) > 70)
    throw new Error("The decoder returned an unexpected test picture.");
}
