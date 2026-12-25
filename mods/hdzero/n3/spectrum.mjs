// SPDX-License-Identifier: AGPL-3.0-or-later
// Spectrum and level statistics of an N3 IQP recording (8+8 bits, 15.36 MS/s).
// usage: node spectrum.mjs <file.iqp> [bands] [samples per second]
import { readFileSync } from "node:fs";

const file = readFileSync(process.argv[2]);
const BANDS = Number(process.argv[3] ?? 32);
const FS = Number(process.argv[4] ?? 15.36e6);
const PACKET = 8192, HEADER = 16, PAIRS = (PACKET - HEADER) / 2, N = 1024;
const packets = Math.floor(file.length / PACKET);
const re = new Float32Array(packets * PAIRS), im = new Float32Array(packets * PAIRS);
const shifts = new Array(9).fill(0);
let gaps = 0, prev = -1, clipped = 0, total = 0;
for (let p = 0; p < packets; p++) {
  const o = p * PACKET;
  if (file.readUInt32LE(o) !== 0x31505149) throw new Error("bad magic at packet " + p);
  const w = file.readUInt32LE(o + 4), seq = w & 0xffff, shift = w >>> 24;
  if (prev >= 0 && seq !== ((prev + 1) & 0xffff)) gaps++;
  prev = seq;
  shifts[shift]++;
  const scale = 2 ** shift;
  for (let k = 0; k < PAIRS; k++) {
    const i = file.readInt8(o + HEADER + 2 * k), q = file.readInt8(o + HEADER + 2 * k + 1);
    if (i === 127 || i === -128) clipped++;
    if (q === 127 || q === -128) clipped++;
    re[p * PAIRS + k] = (i + 0.5) * scale;
    im[p * PAIRS + k] = (q + 0.5) * scale;
  }
  total += 2 * PAIRS;
}
// level
let sr = 0, si = 0, ss = 0;
for (let k = 0; k < re.length; k++) { sr += re[k]; si += im[k]; ss += re[k] * re[k] + im[k] * im[k]; }
const n = re.length, mr = sr / n, mi = si / n, rms = Math.sqrt(ss / n / 2 - (mr * mr + mi * mi) / 2);
console.log(JSON.stringify({ packets, gaps, shifts, rms_counts: +rms.toFixed(1), dc: [+mr.toFixed(1), +mi.toFixed(1)],
  at_8bit_limit_pct: +(100 * clipped / total).toFixed(2) }));

// Welch PSD with a Hann window
function fft(ar, ai) {
  const n = ar.length;
  for (let i = 1, j = 0; i < n; i++) {
    let bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { let t = ar[i]; ar[i] = ar[j]; ar[j] = t; t = ai[i]; ai[i] = ai[j]; ai[j] = t; }
  }
  for (let len = 2; len <= n; len <<= 1) {
    const ang = -2 * Math.PI / len, wr = Math.cos(ang), wi = Math.sin(ang);
    for (let i = 0; i < n; i += len) {
      let cr = 1, ci = 0;
      for (let k = 0; k < len / 2; k++) {
        const a = i + k, b = a + len / 2;
        const xr = ar[b] * cr - ai[b] * ci, xi = ar[b] * ci + ai[b] * cr;
        ar[b] = ar[a] - xr; ai[b] = ai[a] - xi; ar[a] += xr; ai[a] += xi;
        const t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
      }
    }
  }
}
const win = Float64Array.from({ length: N }, (_, k) => 0.5 - 0.5 * Math.cos(2 * Math.PI * k / N));
const psd = new Float64Array(N);
let segs = 0;
// Segments stay inside one packet: the radio may have dropped samples between packets.
for (let p = 0; p < packets; p += 2) {
  for (let s = p * PAIRS; s + N <= (p + 1) * PAIRS; s += N) {
    const ar = new Float64Array(N), ai = new Float64Array(N);
    for (let k = 0; k < N; k++) { ar[k] = (re[s + k] - mr) * win[k]; ai[k] = (im[s + k] - mi) * win[k]; }
    fft(ar, ai);
    for (let k = 0; k < N; k++) psd[k] += ar[k] * ar[k] + ai[k] * ai[k];
    segs++;
  }
}
// bands from -FS/2 to +FS/2
const per = N / BANDS, out = [];
let max = 0;
for (let b = 0; b < BANDS; b++) {
  let sum = 0;
  for (let k = 0; k < per; k++) { const bin = (b * per + k + N / 2) % N; sum += psd[bin]; }
  out.push(sum);
  if (sum > max) max = sum;
}
console.log("segments", segs, "| band centre MHz : dB relative to the strongest band");
for (let b = 0; b < BANDS; b++) {
  const f = (-FS / 2 + (b + 0.5) * FS / BANDS) / 1e6, db = 10 * Math.log10(out[b] / max);
  console.log(f.toFixed(2).padStart(6), db.toFixed(1).padStart(6), "#".repeat(Math.max(0, Math.round(40 + db))));
}
