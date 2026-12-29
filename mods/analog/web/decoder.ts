// A short recording goes directly to stdin. The decoder never stores it on the goggles.
import { targets } from "#core/targets.ts";

const { rate, apRate, captureMs } = targets.zv300.analog.decoder;
export type Format = "iq8x4" | "phase8" | "cs16" | "fms8" | "fms8-ap";
export function sampleBytes(format: Format) {
  if (format === "iq8x4") return rate * captureMs / 1000 * 8;
  if (format === "fms8-ap") return apRate * captureMs / 1000;
  if (format !== "cs16" && format !== "phase8" && format !== "fms8") throw new Error("Unsupported N3 recording format.");
  return rate * captureMs / 1000 * (format === "cs16" ? 4 : 1);
}

// BBD1 from TamairNV/analog-n3 stores signed FM increments after a fixed
// header and event table. Only read one window, even for very large captures.
export async function recording(file: Blob, extension: string | undefined) {
  if (extension !== "iq8x4" && extension !== "bbd" && extension !== "phase8" && extension !== "cs16")
    throw new Error("Select a .bbd, .cs16, .iq8x4 or .phase8 recording.");
  let format: Format = extension === "bbd" ? "phase8" : extension;
  let start = 0;
  if (extension === "bbd") {
    const h = new DataView(await file.slice(0, 40).arrayBuffer());
    if (h.byteLength !== 40 || h.getUint32(0, true) !== 0x31444242 || h.getUint32(4, true) !== 1)
      throw new Error("Expected an analog-n3 BBD1 recording.");
    start = 40 + 24 * h.getUint32(24, true);
    if (h.getBigUint64(8, true) !== BigInt(file.size - start))
      throw new Error("Invalid BBD1 sample length or event table.");
    format = file.size - start >= sampleBytes("fms8") ? "fms8" : "fms8-ap";
  }
  const size = sampleBytes(format);
  if (file.size - start < size) throw new Error(`Recording must be at least ${captureMs} ms long.`);
  const input = new Uint8Array(await file.slice(start, start + size).arrayBuffer());
  return { format, input };
}

function fieldHeight(bytes: Uint8Array) {
  const tag = new TextDecoder().decode(bytes.subarray(0, 4));
  if (tag === "NONE") return 0;
  if (tag === "NTSC") return 240;
  if (tag === "PAL ") return 288;
  throw new Error("The N3 decoder did not return a picture.");
}

const width = 640;
const fieldBytes = (height: number) => width * height * 3 / 2;
export function decodedField(bytes: Uint8Array) {
  const height = fieldHeight(bytes);
  if (!height) throw new Error("No stable video sync in this recording.");
  if (bytes.length !== 4 + fieldBytes(height)) throw new Error("Incomplete frame transfer.");
  return { standard: height === 240 ? "NTSC" : "PAL", width, height, nv12: bytes.subarray(4) };
}

// ADB can split a header or coalesce fields. Only buffer one bounded picture.
export async function* previewFields(stream: AsyncIterable<Uint8Array>, model: "N3" | "G2" = "N3") {
  const header = new Uint8Array(4);
  let packet = header, used = 0;
  for await (const chunk of stream) {
    for (let offset = 0; offset < chunk.length;) {
      const count = Math.min(packet.length - used, chunk.length - offset);
      packet.set(chunk.subarray(offset, offset + count), used);
      used += count;
      offset += count;
      if (used !== packet.length) continue;
      if (packet === header) {
        if (model === "G2") {
          const tag = new TextDecoder().decode(header);
          if (tag === "DONE") return;
          if (tag === "GONE") throw new Error("No sample stream. Check the radio input.");
          if (tag === "HAL!") throw new Error("Goggles display unavailable. Try browser preview.");
          if (tag === "TUNE") throw new Error("The SDR did not accept the selected frequency.");
          if (tag === "REST") throw new Error("Could not restore the original SDR frequency. Check the receiver.");
          if (!["NONE", "NTSC", "PAL "].includes(tag)) throw new Error("Cannot start the G2 receiver. Check the input and USB access.");
        }
        const rows = fieldHeight(header);
        if (rows) {
          packet = new Uint8Array(4 + fieldBytes(rows));
          packet.set(header);
          continue;
        }
        yield null;
      } else {
        yield decodedField(packet);
        packet = header;
      }
      used = 0;
    }
  }
  if (used) throw new Error("Incomplete frame transfer.");
  if (model === "G2") throw new Error("G2 stopped without confirmation. Check the radio and display.");
}

// Synthetic FM CVBS, two luminance levels, interlaced half-lines as in video_test.c.
// A full turn is 65536. The test verifies both sync and the decoded pixel levels.
export function pattern(pal: boolean, hz = rate, ms = captureMs) {
  const data = new Uint8Array(hz * ms / 1000);
  const half = hz / (pal ? 15625 : 15734.2657) / 2;
  const scale = rate / hz;
  let phase = 0;
  for (let h = 0; h * half < data.length; h++) {
    const f = h % (pal ? 625 : 525);
    const pulse = f >= 18 ? (h % 2 ? 0 : 4.7) : f >= 6 && f < 12 ? 27.1 : 2.3;
    const start = h * half;
    const sync = start + pulse * hz / 1e6;
    const line = start - (h % 2) * half;
    const end = Math.min(data.length, Math.ceil(start + half));
    for (let i = Math.ceil(start); i < end; i++) {
      const white = f >= 42 && i > line + 11 * hz / 1e6 && i < line + 36 * hz / 1e6;
      phase += (i < sync ? -11474 : white ? 4694 : -6780) * scale;
      data[i] = phase >> 8;
    }
  }
  return data;
}

export function verifyPattern(frame: ReturnType<typeof decodedField>, pal: boolean) {
  const mid = frame.width * frame.height / 2;
  const pixel = (x: number) => frame.nv12[mid + x];
  if (frame.standard !== (pal ? "PAL" : "NTSC") || pixel(160) < 180 || pixel(480) > 70)
    throw new Error("The decoder returned an unexpected test picture.");
}
