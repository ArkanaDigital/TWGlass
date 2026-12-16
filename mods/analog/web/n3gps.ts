// SPDX-License-Identifier: AGPL-3.0-or-later
// Port of TamairNV/analog-n3 n3boot/patch_gps_hook.py and web/src/lib/gps_patch.ts
// (https://github.com/TamairNV/analog-n3, GPL-3.0-or-later). It swaps the
// DT_SONAME entry of the N3's stock gps.default.so for DT_NEEDED "/vendor/b.so"
// (14 bytes changed, same file size), only for the known fw 01.00.0900 file.
import { targets } from "#core/targets.ts";

const cfg = targets.zv300.analog.n3Analog;
export const GPS_STOCK_MD5 = cfg.gpsStockMd5;
export const GPS_PATCHED_MD5 = cfg.gpsPatchedMd5;

const DT_NEEDED = 1n;
const DT_STRTAB = 5n;
const DT_SONAME = 14n;
const OLD_BYTES = new TextEncoder().encode("gps.default.so\0");
const NEW_BYTES = new TextEncoder().encode("/vendor/b.so\0\0\0");

/** Minimal RFC 1321 MD5 (WebCrypto has no MD5; the stock file's MD5 is the gate). */
export function md5Hex(input: Uint8Array): string {
  const len = input.length;
  const bitLen = BigInt(len) * 8n;
  const padLen = ((56 - ((len + 1) % 64)) + 64) % 64;
  const buf = new Uint8Array(len + 1 + padLen + 8);
  buf.set(input);
  buf[len] = 0x80;
  const view = new DataView(buf.buffer);
  view.setUint32(buf.length - 8, Number(bitLen & 0xffffffffn), true);
  view.setUint32(buf.length - 4, Number((bitLen >> 32n) & 0xffffffffn), true);

  let a0 = 0x67452301;
  let b0 = 0xefcdab89;
  let c0 = 0x98badcfe;
  let d0 = 0x10325476;
  const s = [
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
  ];
  const K = new Uint32Array(64);
  for (let i = 0; i < 64; i++) K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;
  const M = new Uint32Array(16);
  for (let off = 0; off < buf.length; off += 64) {
    for (let j = 0; j < 16; j++) M[j] = view.getUint32(off + j * 4, true);
    let A = a0, B = b0, C = c0, D = d0;
    for (let i = 0; i < 64; i++) {
      let F: number, g: number;
      if (i < 16) { F = (B & C) | (~B & D); g = i; }
      else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) % 16; }
      else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; }
      else { F = C ^ (B | ~D); g = (7 * i) % 16; }
      const sum = (A + F + K[i] + M[g]) >>> 0;
      const rot = ((sum << s[i]) | (sum >>> (32 - s[i]))) >>> 0;
      A = D; D = C; C = B; B = (B + rot) >>> 0;
    }
    a0 = (a0 + A) >>> 0; b0 = (b0 + B) >>> 0; c0 = (c0 + C) >>> 0; d0 = (d0 + D) >>> 0;
  }
  const out = new Uint8Array(16);
  const ov = new DataView(out.buffer);
  ov.setUint32(0, a0, true); ov.setUint32(4, b0, true); ov.setUint32(8, c0, true); ov.setUint32(12, d0, true);
  return Array.from(out, (b) => b.toString(16).padStart(2, "0")).join("");
}

function readDynamic(view: DataView): Array<{ off: number; tag: bigint; val: bigint }> {
  const phoff = Number(view.getBigUint64(0x20, true));
  const phentsize = view.getUint16(0x36, true);
  const phnum = view.getUint16(0x38, true);
  const entries: Array<{ off: number; tag: bigint; val: bigint }> = [];
  for (let i = 0; i < phnum; i++) {
    const p = phoff + i * phentsize;
    if (view.getUint32(p, true) === 2) {
      const off = Number(view.getBigUint64(p + 8, true));
      const size = Number(view.getBigUint64(p + 32, true));
      for (let e = off; e < off + size; e += 16) {
        const tag = view.getBigInt64(e, true);
        const val = view.getBigUint64(e + 8, true);
        entries.push({ off: e, tag, val });
        if (tag === 0n) break;
      }
      break;
    }
  }
  return entries;
}

function vaddrToOff(view: DataView, vaddr: bigint): number {
  const phoff = Number(view.getBigUint64(0x20, true));
  const phentsize = view.getUint16(0x36, true);
  const phnum = view.getUint16(0x38, true);
  for (let i = 0; i < phnum; i++) {
    const p = phoff + i * phentsize;
    if (view.getUint32(p, true) === 1) {
      const off = view.getBigUint64(p + 8, true);
      const va = view.getBigUint64(p + 16, true);
      const fsz = view.getBigUint64(p + 32, true);
      if (vaddr >= va && vaddr < va + fsz) return Number(off + (vaddr - va));
    }
  }
  throw new Error("ELF vaddr not found in any PT_LOAD segment");
}

function bytesEqualAt(buf: Uint8Array, pos: number, needle: Uint8Array): boolean {
  if (pos < 0 || pos + needle.length > buf.length) return false;
  for (let i = 0; i < needle.length; i++) if (buf[pos + i] !== needle[i]) return false;
  return true;
}

/** Swap the DT_SONAME/DT_NEEDED entry and check both the input and output MD5 gates. */
export function patchGpsDefaultSoWith(input: Uint8Array, mode: "add" | "remove",
  stockMd5: string, patchedMd5: string): { out: Uint8Array; md5: string } {
  const inMd5 = md5Hex(input);
  const wantIn = mode === "add" ? stockMd5 : patchedMd5;
  const wantOut = mode === "add" ? patchedMd5 : stockMd5;
  if (inMd5 !== wantIn)
    throw new Error(`gps.default.so MD5 mismatch (${inMd5.slice(0, 12)}... != expected ${wantIn.slice(0, 12)}...). Refusing to patch.`);
  const out = new Uint8Array(input);
  const view = new DataView(out.buffer);
  const dyn = readDynamic(view);
  const strtab = dyn.find((d) => d.tag === DT_STRTAB)?.val;
  if (strtab === undefined) throw new Error("DT_STRTAB not found in gps.default.so");
  const strOff = vaddrToOff(view, strtab);
  const tagFrom = mode === "add" ? DT_SONAME : DT_NEEDED;
  const tagTo = mode === "add" ? DT_NEEDED : DT_SONAME;
  const sFrom = mode === "add" ? OLD_BYTES : NEW_BYTES;
  const sTo = mode === "add" ? NEW_BYTES : OLD_BYTES;
  const hits = dyn.filter((d) => d.tag === tagFrom && bytesEqualAt(out, strOff + Number(d.val), sFrom));
  if (hits.length !== 1) throw new Error(`Expected 1 matching dynamic entry in gps.default.so, found ${hits.length}`);
  const hit = hits[0];
  out.set(sTo, strOff + Number(hit.val));
  view.setBigInt64(hit.off, tagTo, true);
  const outMd5 = md5Hex(out);
  if (outMd5 !== wantOut) throw new Error(`Patched gps.default.so MD5 check failed (${outMd5} != ${wantOut}). Aborted.`);
  return { out, md5: outMd5 };
}

export function patchGpsDefaultSo(input: Uint8Array, mode: "add" | "remove") {
  return patchGpsDefaultSoWith(input, mode, GPS_STOCK_MD5, GPS_PATCHED_MD5);
}
