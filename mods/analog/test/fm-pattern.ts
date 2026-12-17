import { pattern } from "../web/decoder.ts";

// Convert the test oscillator's absolute phase to signed FM increments.
export function fmPattern(pal: boolean, hz: number, ms: number) {
  const ph = pattern(pal, hz, ms);
  return ph.map((p, i) => Math.round(((p - (ph[i - 1] ?? 0)) << 24 >> 24) * 127 / 128));
}
