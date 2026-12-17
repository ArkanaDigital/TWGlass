// DJI Pigeon (ZV900) IM*H v2 image reader/repacker and receive-only analog
// patcher. Ported from LAP87/OpenDJI tools/pigeon/{pigeon_unpack,pigeon_repack,
// pigeon_patch_analog}.py (MIT, see mods/analog/g2/opendji/LICENSE.OpenDJI).
// The TBIE key is never embedded: callers supply the public o-gs key.

const MAGIC = "IM*H";
const HEADER_SIZE = 192;
const CHUNK_HEADER_SIZE = 32;
const CHUNK_PAD = 32;

export const PIGEON_FREQ_MIN = 5470;
export const PIGEON_FREQ_MAX = 5969;
const BAND4_NF_MIN = 0x08ec;
const BAND4_NF_MAX = 0x0adf;
const BAND4_BASE_KHZ = 5470000;

const RTOS_HOOK_CALL_OFF = 0x0586ac;
const RTOS_HOOK_CALL_ORIG = [0x52, 0xf0, 0xff];
const RTOS_HOOK_CALL_PATCH = [0x53, 0xe1, 0x06];
const RTOS_HOOK_BIN_OFF = 0x210c00;
export const RTOS_HOOK_MAX_BYTES = 0x1000;
const RTOS_BAND4_LIMIT_OFF = 0x2bf400;
const RTOS_BAND4_LIMIT_PAIRS = 6;

const RTOS_NF_SLOTS: number[] = [
  0x2bebf6, 0x2bebf8, 0x2bebfa, 0x2bebfc, 0x2bebfe, 0x2bec00, 0x2bec02, 0x2bec04,
  0x2bec0a, 0x2bec0c,
  0x2bec12, 0x2bec14, 0x2bec16, 0x2bec18, 0x2bec1a, 0x2bec1c, 0x2bec1e, 0x2bec20,
  0x2bec22, 0x2bec24, 0x2bec26, 0x2bec28, 0x2bec2c, 0x2bec2e,
  0x2bec34, 0x2bec36, 0x2bec38, 0x2bec3a, 0x2bec3c, 0x2bec3e,
  0x2bedd4, 0x2bedd6, 0x2bedd8, 0x2bedda, 0x2bedde, 0x2bede0, 0x2bede2, 0x2bede4,
  ...range(0x2bee3a, 0x2bee56, 2),
  ...range(0x2bee70, 0x2bee7e, 2),
  ...range(0x2bef4c, 0x2bef58, 2),
  ...range(0x2bef5a, 0x2bef70, 2),
  0x375ad4, 0x375ad6, 0x375ad8,
  ...range(0x375b0c, 0x375b18, 2),
  ...range(0x375f4e, 0x375f56, 2),
];
const RTOS_EXTRA_NF_SLOTS = [
  0x2beddc, 0x2bede6, 0x2bede8, 0x2bedea, 0x2bedec,
  ...range(0x2bee56, 0x2bee70, 2),
];

const X164_BAND4_DESC_OFF = 0x09a010;
const X164_BAND4_ORIG_PREFIX = [0xeb, 0x09, 0x80, 0x0a];
const X164_BAND4_LIMIT_OFFS = [0x0e8a90, 0x0e8bb0];
const X164_BAND4_LIMIT_PAIRS = 5;
const X164_NF_SLOTS: number[] = [
  ...range(0x0de92c, 0x0de934, 2),
  ...range(0x0e8ab8, 0x0e8ad0, 2),
  ...range(0x0e8be4, 0x0e8bec, 2),
  ...range(0x0e8c3c, 0x0e8c44, 2),
  ...range(0x0e8c46, 0x0e8c4e, 2),
  ...range(0x0e8dc4, 0x0e8dda, 2),
  ...range(0x0eb7c8, 0x0eb7d0, 2),
];
const X164_EXTRA_NF_SLOTS = [
  ...range(0x0e8c24, 0x0e8c3a, 2),
  0x0e8c44,
  ...range(0x0e8c4e, 0x0e8c56, 2),
  ...range(0x0e8ca4, 0x0e8cd8, 2),
  ...range(0x0e8ddc, 0x0e8df4, 2),
];

function range(start: number, end: number, step: number): number[] {
  const out: number[] = [];
  for (let i = start; i < end; i += step) out.push(i);
  return out;
}

function ascii(data: Uint8Array, start: number, end: number): string {
  let out = "";
  for (let i = start; i < end && data[i]; i++) out += String.fromCharCode(data[i]);
  return out;
}

function hex(data: Uint8Array): string {
  return [...data].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function bytesEqual(a: Uint8Array, b: ArrayLike<number>, at = 0): boolean {
  if (at < 0 || at + b.length > a.length) return false;
  for (let i = 0; i < b.length; i++) if (a[at + i] !== b[i]) return false;
  return true;
}

function u32(data: Uint8Array, off: number): number {
  return new DataView(data.buffer, data.byteOffset, data.byteLength).getUint32(off, true);
}

function u64(data: Uint8Array, off: number): bigint {
  return new DataView(data.buffer, data.byteOffset, data.byteLength).getBigUint64(off, true);
}

function putU16(data: Uint8Array, off: number, value: number): void {
  if (off < 0 || off + 2 > data.length) throw new Error(`Pigeon image offset ${off.toString(16)} is out of range`);
  new DataView(data.buffer, data.byteOffset, data.byteLength).setUint16(off, value, true);
}

function putU32(data: Uint8Array, off: number, value: number): void {
  new DataView(data.buffer, data.byteOffset, data.byteLength).setUint32(off, value >>> 0, true);
}

/** Little-endian 32-bit word sum with zero padding at the end (IM*H checksums). */
export function sum32(data: Uint8Array): number {
  let total = 0;
  for (let i = 0; i < data.length; i += 4) {
    const b0 = data[i];
    const b1 = i + 1 < data.length ? data[i + 1] : 0;
    const b2 = i + 2 < data.length ? data[i + 2] : 0;
    const b3 = i + 3 < data.length ? data[i + 3] : 0;
    total = (total + ((b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)) >>> 0)) >>> 0;
  }
  return total;
}

async function sha256Bytes(data: Uint8Array): Promise<Uint8Array> {
  const digest = await crypto.subtle.digest("SHA-256", data as BufferSource);
  return new Uint8Array(digest);
}

// --- AES-128 ECB decrypt (one block) for the per-image scram key -------------
// WebCrypto has no ECB; AES-CTR covers the bulk IM*H payload.

function gfMul(a: number, b: number): number {
  let p = 0;
  for (let i = 0; i < 8; i++) {
    if (b & 1) p ^= a;
    const hi = a & 0x80;
    a = (a << 1) & 0xff;
    if (hi) a ^= 0x1b;
    b >>= 1;
  }
  return p;
}

function gfPow(a: number, n: number): number {
  let r = 1;
  while (n) {
    if (n & 1) r = gfMul(r, a);
    a = gfMul(a, a);
    n >>= 1;
  }
  return r;
}

const SBOX = new Uint8Array(256);
const INV_SBOX = new Uint8Array(256);
for (let x = 0; x < 256; x++) {
  const inv = x ? gfPow(x, 254) : 0;
  const rot = (n: number) => ((inv << n) | (inv >> (8 - n))) & 0xff;
  const s = inv ^ rot(1) ^ rot(2) ^ rot(3) ^ rot(4) ^ 0x63;
  SBOX[x] = s;
  INV_SBOX[s] = x;
}

const RCON = [0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36];

function expandKey(key: Uint8Array): Uint8Array {
  const w = new Uint8Array(176);
  w.set(key, 0);
  for (let i = 16; i < 176; i += 4) {
    let t0 = w[i - 4], t1 = w[i - 3], t2 = w[i - 2], t3 = w[i - 1];
    if (i % 16 === 0) {
      [t0, t1, t2, t3] = [SBOX[t1] ^ RCON[i / 16 - 1], SBOX[t2], SBOX[t3], SBOX[t0]];
    }
    w[i] = w[i - 16] ^ t0;
    w[i + 1] = w[i - 15] ^ t1;
    w[i + 2] = w[i - 14] ^ t2;
    w[i + 3] = w[i - 13] ^ t3;
  }
  return w;
}

function addRoundKey(state: Uint8Array, rk: Uint8Array, round: number): void {
  for (let i = 0; i < 16; i++) state[i] ^= rk[round * 16 + i];
}

function invShiftRows(s: Uint8Array): void {
  for (let r = 1; r < 4; r++) {
    const row = [s[r], s[4 + r], s[8 + r], s[12 + r]];
    for (let c = 0; c < 4; c++) s[c * 4 + r] = row[(c - r + 4) % 4];
  }
}

function invSubBytes(s: Uint8Array): void {
  for (let i = 0; i < 16; i++) s[i] = INV_SBOX[s[i]];
}

function invMixColumns(s: Uint8Array): void {
  for (let c = 0; c < 4; c++) {
    const i = c * 4;
    const a0 = s[i], a1 = s[i + 1], a2 = s[i + 2], a3 = s[i + 3];
    s[i] = gfMul(a0, 0x0e) ^ gfMul(a1, 0x0b) ^ gfMul(a2, 0x0d) ^ gfMul(a3, 0x09);
    s[i + 1] = gfMul(a0, 0x09) ^ gfMul(a1, 0x0e) ^ gfMul(a2, 0x0b) ^ gfMul(a3, 0x0d);
    s[i + 2] = gfMul(a0, 0x0d) ^ gfMul(a1, 0x09) ^ gfMul(a2, 0x0e) ^ gfMul(a3, 0x0b);
    s[i + 3] = gfMul(a0, 0x0b) ^ gfMul(a1, 0x0d) ^ gfMul(a2, 0x09) ^ gfMul(a3, 0x0e);
  }
}

/** AES-128-ECB decrypt of a single 16-byte block. */
export function aesEcbDecryptBlock(key: Uint8Array, block: Uint8Array): Uint8Array {
  if (key.length !== 16 || block.length !== 16) throw new Error("AES-128 needs 16-byte key and block");
  const rk = expandKey(key);
  const s = block.slice();
  addRoundKey(s, rk, 10);
  for (let round = 9; round >= 1; round--) {
    invShiftRows(s);
    invSubBytes(s);
    addRoundKey(s, rk, round);
    invMixColumns(s);
  }
  invShiftRows(s);
  invSubBytes(s);
  addRoundKey(s, rk, 0);
  return s;
}

async function aesCtr(key: Uint8Array, data: Uint8Array): Promise<Uint8Array> {
  if (!data.length) return new Uint8Array(0);
  if (key.length !== 16) throw new Error("AES-128 needs a 16-byte key");
  const k = await crypto.subtle.importKey("raw", key as BufferSource, "AES-CTR", false, ["encrypt"]);
  const out = await crypto.subtle.encrypt(
    { name: "AES-CTR", counter: new Uint8Array(16), length: 128 }, k, data as BufferSource);
  return new Uint8Array(out);
}

// --- gzip + newc cpio --------------------------------------------------------

async function streamThrough(data: Uint8Array, transform: CompressionStream | DecompressionStream): Promise<Uint8Array> {
  const input = new ReadableStream<Uint8Array>({
    start(controller) { controller.enqueue(data); controller.close(); },
  });
  const reader = input.pipeThrough(transform as unknown as TransformStream<Uint8Array, Uint8Array>).getReader();
  const parts: Uint8Array[] = [];
  let total = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    parts.push(value);
    total += value.length;
  }
  const out = new Uint8Array(total);
  let at = 0;
  for (const part of parts) { out.set(part, at); at += part.length; }
  return out;
}

export async function gunzip(data: Uint8Array): Promise<Uint8Array> {
  return streamThrough(data, new DecompressionStream("gzip"));
}

export async function gzip(data: Uint8Array): Promise<Uint8Array> {
  return streamThrough(data, new CompressionStream("gzip"));
}

const pad4 = (n: number) => (4 - (n & 3)) & 3;

function cpioEntry(hdr: Uint8Array, nameRaw: Uint8Array, data: Uint8Array): Uint8Array {
  const out = new Uint8Array(110 + nameRaw.length + pad4(110 + nameRaw.length) + data.length + pad4(data.length));
  out.set(hdr, 0);
  out.set(nameRaw, 110);
  out.set(data, 110 + nameRaw.length + pad4(110 + nameRaw.length));
  return out;
}

function patchNewcCpio(cpio: Uint8Array, replacements: Record<string, Uint8Array>): { data: Uint8Array; patched: string[] } {
  const out: Uint8Array[] = [];
  const patched: string[] = [];
  const decoder = new TextDecoder("utf-8", { fatal: false });
  let pos = 0;
  while (pos + 110 <= cpio.length) {
    const magic = ascii(cpio, pos, pos + 6);
    if (magic !== "070701" && magic !== "070702")
      throw new Error(`cpio: bad magic at offset ${pos.toString(16)}`);
    const sizeHex = ascii(cpio, pos + 54, pos + 62);
    const namesizeHex = ascii(cpio, pos + 94, pos + 102);
    const filesize = Number.parseInt(sizeHex, 16);
    const namesize = Number.parseInt(namesizeHex, 16);
    if (!Number.isFinite(filesize) || !Number.isFinite(namesize)) throw new Error("cpio: invalid header");
    const nameStart = pos + 110;
    const nameEnd = nameStart + namesize;
    if (nameEnd > cpio.length) throw new Error(`cpio: truncated filename at offset ${pos.toString(16)}`);
    const nameRaw = cpio.subarray(nameStart, nameEnd);
    const name = decoder.decode(nameRaw).replace(/\0+$/, "");
    const dataStart = nameEnd + pad4(110 + namesize);
    const dataEnd = dataStart + filesize;
    if (dataEnd > cpio.length) throw new Error(`cpio: truncated file data for ${JSON.stringify(name)}`);
    const next = dataEnd + pad4(filesize);
    if (name === "TRAILER!!!") {
      out.push(cpio.subarray(pos));
      pos = cpio.length;
      break;
    }
    const norm = name.startsWith("./") ? name.slice(2) : name;
    if (Object.hasOwn(replacements, norm)) {
      const data = replacements[norm];
      const hdr = cpio.subarray(pos, nameStart).slice();
      const lenAscii = data.length.toString(16).toUpperCase().padStart(8, "0");
      for (let i = 0; i < 8; i++) hdr[54 + i] = lenAscii.charCodeAt(i);
      if (magic === "070702") {
        let sum = 0;
        for (const b of data) sum = (sum + b) >>> 0;
        const c = sum.toString(16).toUpperCase().padStart(8, "0");
        for (let i = 0; i < 8; i++) hdr[102 + i] = c.charCodeAt(i);
      }
      out.push(cpioEntry(hdr, nameRaw, data));
      patched.push(norm);
    } else {
      out.push(cpio.subarray(pos, next));
    }
    pos = next;
  }
  if (pos !== cpio.length) throw new Error("cpio: missing TRAILER!!! record");
  const total = out.reduce((n, p) => n + p.length, 0);
  const result = new Uint8Array(total);
  let at = 0;
  for (const p of out) { result.set(p, at); at += p.length; }
  return { data: result, patched };
}

function patchSetupUsbForAdb(script: Uint8Array): Uint8Array {
  const text = new TextDecoder("utf-8", { fatal: true }).decode(script);
  const needle = "if [ $mpstate -eq 0 ] && ([ $sec_state -eq 0 ] || [ $sec_exist -ne 0 ]); then";
  if (!text.includes(needle)) throw new Error("setup_usb.sh: expected production ADB gate line not found");
  const patched = text.replace(needle, "if false; then # OpenDJI volatile ADB enable");
  return new TextEncoder().encode(patched);
}

export async function buildAdbPatchedLrfs(lrfs: Uint8Array): Promise<Uint8Array> {
  const isGz = lrfs.length >= 2 && lrfs[0] === 0x1f && lrfs[1] === 0x8b;
  const raw = isGz ? await gunzip(lrfs) : lrfs;
  let orig: Uint8Array | null = null;
  let pos = 0;
  while (pos + 110 <= raw.length) {
    const magic = ascii(raw, pos, pos + 6);
    if (magic !== "070701" && magic !== "070702") throw new Error("cpio: bad magic");
    const filesize = Number.parseInt(ascii(raw, pos + 54, pos + 62), 16);
    const namesize = Number.parseInt(ascii(raw, pos + 94, pos + 102), 16);
    const nameStart = pos + 110;
    const nameEnd = nameStart + namesize;
    if (nameEnd > raw.length) throw new Error("cpio: truncated filename");
    const name = ascii(raw, nameStart, nameEnd);
    const norm = name.startsWith("./") ? name.slice(2) : name;
    const dataStart = nameEnd + pad4(110 + namesize);
    const dataEnd = dataStart + filesize;
    if (dataEnd > raw.length) throw new Error("cpio: truncated file data");
    if (name === "TRAILER!!!") break;
    if (norm === "system/bin/setup_usb.sh") { orig = raw.subarray(dataStart, dataEnd); break; }
    pos = dataEnd + pad4(filesize);
  }
  if (!orig) throw new Error("LRFS cpio does not contain system/bin/setup_usb.sh");
  const { data, patched } = patchNewcCpio(raw, { "system/bin/setup_usb.sh": patchSetupUsbForAdb(orig) });
  if (!patched.includes("system/bin/setup_usb.sh")) throw new Error("failed to patch system/bin/setup_usb.sh in LRFS");
  return isGz ? gzip(data) : data;
}

// --- IM*H v2 containers ------------------------------------------------------

export interface PigeonChunk {
  id: string;
  offset: number;
  size: number;
  attrib: number;
  address: bigint;
  reserved: Uint8Array;
}

export interface PigeonContainer {
  data: Uint8Array;
  baseOffset: number;
  headerVersion: number;
  size: number;
  headerSize: number;
  signatureSize: number;
  payloadSize: number;
  targetSize: number;
  authAlg: number;
  authKey: string;
  encKey: string;
  scramKey: Uint8Array;
  name: string;
  type: string;
  version: number;
  date: number;
  encrCksum: number;
  userdata: Uint8Array;
  entry: Uint8Array;
  plainCksum: number;
  chunkNum: number;
  payloadDigest: Uint8Array;
  chunks: PigeonChunk[];
}

export function parsePigeonContainer(input: Uint8Array): PigeonContainer {
  let data = input;
  let baseOffset = 0;
  if (data.length >= 0x404 && ascii(data, 0, 4) !== MAGIC && ascii(data, 0x400, 0x404) === MAGIC) {
    baseOffset = 0x400;
    data = data.subarray(0x400);
  }
  if (data.length < HEADER_SIZE || ascii(data, 0, 4) !== MAGIC) throw new Error("not an IM*H container");
  const headerVersion = u32(data, 4);
  const size = u32(data, 8);
  const headerSize = u32(data, 16);
  const signatureSize = u32(data, 20);
  const payloadSize = u32(data, 24);
  const targetSize = u32(data, 28);
  const authAlg = u32(data, 36);
  const authKey = ascii(data, 40, 44);
  const encKey = ascii(data, 44, 48);
  const scramKey = data.slice(48, 64);
  const name = ascii(data, 64, 96);
  const type = ascii(data, 96, 100);
  const version = u32(data, 100);
  const date = u32(data, 104);
  const encrCksum = u32(data, 108);
  const userdata = data.slice(128, 144);
  const entry = data.slice(144, 152);
  const plainCksum = u32(data, 152);
  const chunkNum = u32(data, 156);
  const payloadDigest = data.slice(160, 192);
  if (headerSize < HEADER_SIZE || headerSize + signatureSize + payloadSize > data.length)
    throw new Error("implausible header/payload sizes");
  const chunks: PigeonChunk[] = [];
  for (let i = 0; i < chunkNum; i++) {
    const off = HEADER_SIZE + CHUNK_HEADER_SIZE * i;
    if (off + CHUNK_HEADER_SIZE > headerSize) throw new Error("chunk table overruns header");
    const id = ascii(data, off, off + 4);
    chunks.push({
      id,
      offset: u32(data, off + 4),
      size: u32(data, off + 8),
      attrib: u32(data, off + 12),
      address: u64(data, off + 16),
      reserved: data.slice(off + 24, off + 32),
    });
  }
  return {
    data, baseOffset, headerVersion, size, headerSize, signatureSize, payloadSize, targetSize,
    authAlg, authKey, encKey, scramKey, name, type, version, date, encrCksum, userdata, entry,
    plainCksum, chunkNum, payloadDigest, chunks,
  };
}

export function parseTbieKey(text: string): Uint8Array {
  const clean = text.trim().replace(/[\s:]/g, "").replace(/^0x/i, "");
  if (!/^[0-9a-fA-F]{32}$/.test(clean)) throw new Error("TBIE key must be 32 hex characters (16 bytes).");
  return Uint8Array.from(clean.match(/../g)!.map((h) => Number.parseInt(h, 16)));
}

export async function decryptPigeonContainer(c: PigeonContainer, tbieKey: Uint8Array): Promise<Record<string, Uint8Array>> {
  if (c.headerVersion !== 2) throw new Error(`header_version=${c.headerVersion}, expected 2`);
  if (tbieKey.length !== 16) throw new Error("TBIE key must be 16 bytes");
  if (c.baseOffset) throw new Error("0x400-prefixed Pigeon containers are not repacked");
  const contentKey = aesEcbDecryptBlock(tbieKey, c.scramKey);
  const payload = c.data.subarray(c.headerSize + c.signatureSize, c.headerSize + c.signatureSize + c.payloadSize);
  let end = 0;
  let cursor = 0;
  for (const chunk of c.chunks) {
    if (!chunk.size) continue;
    if (chunk.offset < cursor) throw new Error(`chunk ${chunk.id} overlaps previous chunk`);
    const pad = (CHUNK_PAD - (chunk.size % CHUNK_PAD)) % CHUNK_PAD;
    cursor = chunk.offset + chunk.size + pad;
    end = Math.max(end, cursor);
  }
  if (end > payload.length) throw new Error(`chunk table points past payload (${end.toString(16)} > ${payload.length.toString(16)})`);
  const plainStream = await aesCtr(contentKey, payload.subarray(0, end));
  const plain: Record<string, Uint8Array> = {};
  let sum = 0;
  for (const chunk of c.chunks) {
    if (!chunk.size) continue;
    const blob = plainStream.slice(chunk.offset, chunk.offset + chunk.size);
    plain[chunk.id] = blob;
    sum = (sum + sum32(blob)) >>> 0;
  }
  if (sum !== c.plainCksum)
    throw new Error(`plain_cksum mismatch (header ${c.plainCksum.toString(16)}, computed ${sum.toString(16)}); wrong key or unsupported variant`);
  return plain;
}

/** Repack a parsed container as plaintext LK mode-0 image with optional chunk overrides. */
export async function repackPigeonPlaintext(
  c: PigeonContainer,
  plain: Record<string, Uint8Array>,
  overrides: Record<string, Uint8Array> = {},
): Promise<Uint8Array> {
  if (c.headerVersion !== 2) throw new Error(`unsupported header_version=${c.headerVersion}`);
  if (c.baseOffset) throw new Error("repack does not support 0x400-prefixed containers");
  for (const id of Object.keys(overrides)) if (!(id in plain)) throw new Error(`unknown chunk id ${JSON.stringify(id)}`);
  const chunks: { id: string; offset: number; size: number; attrib: number; address: bigint; reserved: Uint8Array }[] = [];
  const plainChunks: Uint8Array[] = [];
  let payloadLen = 0;
  let plainCksum = 0;
  for (const chunk of c.chunks) {
    if (!chunk.size) {
      chunks.push({ ...chunk, offset: payloadLen, size: 0 });
      continue;
    }
    const blob = overrides[chunk.id] ?? plain[chunk.id];
    if (!blob) throw new Error(`missing chunk ${chunk.id}`);
    plainCksum = (plainCksum + sum32(blob)) >>> 0;
    const off = payloadLen;
    plainChunks.push(blob);
    payloadLen += blob.length;
    const pad = (CHUNK_PAD - (blob.length % CHUNK_PAD)) % CHUNK_PAD;
    payloadLen += pad;
    chunks.push({ id: chunk.id, offset: off, size: blob.length, attrib: chunk.attrib, address: chunk.address, reserved: chunk.reserved });
  }
  const encPayload = new Uint8Array(payloadLen);
  let at = 0;
  for (let i = 0; i < c.chunks.length; i++) {
    const chunk = c.chunks[i];
    if (!chunk.size) continue;
    const blob = overrides[chunk.id] ?? plain[chunk.id];
    encPayload.set(blob, at);
    at += blob.length + ((CHUNK_PAD - (blob.length % CHUNK_PAD)) % CHUNK_PAD);
  }
  const digest = await sha256Bytes(encPayload);
  const headerSize = c.headerSize;
  const sigSize = c.signatureSize;
  const totalSize = headerSize + sigSize + encPayload.length;
  const hdr = c.data.slice(0, headerSize);
  putU32(hdr, 8, totalSize);
  putU32(hdr, 24, encPayload.length);
  putU32(hdr, 28, totalSize);
  putU32(hdr, 36, 0);
  putU32(hdr, 108, 0);
  putU32(hdr, 152, plainCksum);
  hdr.set(digest, 160);
  for (let i = 0; i < chunks.length; i++) {
    const chunk = chunks[i];
    const off = HEADER_SIZE + CHUNK_HEADER_SIZE * i;
    const id = chunk.id.padEnd(4, "\0").slice(0, 4);
    for (let k = 0; k < 4; k++) hdr[off + k] = id.charCodeAt(k) & 0xff;
    putU32(hdr, off + 4, chunk.offset);
    putU32(hdr, off + 8, chunk.size);
    putU32(hdr, off + 12, chunk.attrib);
    new DataView(hdr.buffer, hdr.byteOffset, hdr.byteLength).setBigUint64(off + 16, chunk.address, true);
    hdr.set(chunk.reserved.subarray(0, 8), off + 24);
  }
  const summaryLen = HEADER_SIZE + CHUNK_HEADER_SIZE * chunks.length;
  const sum = (sum32(hdr.subarray(0, summaryLen)) + sum32(encPayload)) >>> 0;
  putU32(hdr, 108, (0 - sum) >>> 0);
  const out = new Uint8Array(headerSize + sigSize + encPayload.length);
  out.set(hdr, 0);
  out.set(encPayload, headerSize + sigSize);
  return out;
}

// --- Receive-only analog patches (cp.img fw 10.00.81.84) ---------------------

export function freqMhzToNf(freqMhz: number): number {
  if (!Number.isInteger(freqMhz) || freqMhz < PIGEON_FREQ_MIN || freqMhz > PIGEON_FREQ_MAX)
    throw new Error(`frequency ${freqMhz} MHz is outside widened Band 4 (${PIGEON_FREQ_MIN}..${PIGEON_FREQ_MAX} MHz)`);
  return BAND4_NF_MIN + (freqMhz - PIGEON_FREQ_MIN);
}

export function patchCpRtos(rtos: Uint8Array, hook: Uint8Array, nf: number, lockAllTables = false): Uint8Array {
  if (hook.length > RTOS_HOOK_MAX_BYTES)
    throw new Error(`hook binary too large (${hook.length} > ${RTOS_HOOK_MAX_BYTES})`);
  if (nf < BAND4_NF_MIN || nf > BAND4_NF_MAX) throw new Error(`nf ${nf.toString(16)} out of range`);
  if (RTOS_HOOK_CALL_OFF + 3 > rtos.length || RTOS_HOOK_BIN_OFF + hook.length > rtos.length)
    throw new Error("cp_RTOS is too short for this Pigeon firmware");
  const buf = rtos.slice();
  if (!bytesEqual(buf, RTOS_HOOK_CALL_ORIG, RTOS_HOOK_CALL_OFF))
    throw new Error(`unexpected cp_RTOS bytes at ${RTOS_HOOK_CALL_OFF.toString(16)}: ${hex(buf.subarray(RTOS_HOOK_CALL_OFF, RTOS_HOOK_CALL_OFF + 3))}`);
  buf.set(RTOS_HOOK_CALL_PATCH, RTOS_HOOK_CALL_OFF);
  buf.set(hook, RTOS_HOOK_BIN_OFF);
  for (let i = 0; i < RTOS_BAND4_LIMIT_PAIRS; i++) {
    putU16(buf, RTOS_BAND4_LIMIT_OFF + 4 * i, BAND4_NF_MIN);
    putU16(buf, RTOS_BAND4_LIMIT_OFF + 4 * i + 2, BAND4_NF_MAX);
  }
  for (const off of RTOS_NF_SLOTS) putU16(buf, off, nf);
  if (lockAllTables) for (const off of RTOS_EXTRA_NF_SLOTS) putU16(buf, off, nf);
  return buf;
}

export function patchCpX164(x164: Uint8Array, nf: number, lockAllTables = false): Uint8Array {
  if (nf < BAND4_NF_MIN || nf > BAND4_NF_MAX) throw new Error(`nf ${nf.toString(16)} out of range`);
  if (X164_BAND4_DESC_OFF + 4 > x164.length || X164_BAND4_ORIG_PREFIX.some((b, i) => x164[X164_BAND4_DESC_OFF + i] !== b))
    throw new Error(`unexpected cp_X164 Band 4 descriptor at ${X164_BAND4_DESC_OFF.toString(16)}: ` +
      hex(x164.subarray(X164_BAND4_DESC_OFF, X164_BAND4_DESC_OFF + 8)));
  const buf = x164.slice();
  putU16(buf, X164_BAND4_DESC_OFF, BAND4_NF_MIN);
  putU16(buf, X164_BAND4_DESC_OFF + 2, BAND4_NF_MAX);
  putU32(buf, X164_BAND4_DESC_OFF + 4, BAND4_BASE_KHZ);
  for (const base of X164_BAND4_LIMIT_OFFS) {
    for (let i = 0; i < X164_BAND4_LIMIT_PAIRS; i++) {
      putU16(buf, base + 4 * i, BAND4_NF_MIN);
      putU16(buf, base + 4 * i + 2, BAND4_NF_MAX);
    }
  }
  for (const off of X164_NF_SLOTS) putU16(buf, off, nf);
  if (lockAllTables) for (const off of X164_EXTRA_NF_SLOTS) putU16(buf, off, nf);
  return buf;
}

export interface PigeonImagesInput {
  normal: Uint8Array;
  cp: Uint8Array;
  info: Uint8Array;
}

export interface PigeonPatchOptions {
  key: Uint8Array;
  hook: Uint8Array;
  freqMhz: number;
  lockAllTables?: boolean;
}

export async function buildPigeonAnalogImages(
  input: PigeonImagesInput,
  opts: PigeonPatchOptions,
): Promise<PigeonImagesInput> {
  const nf = freqMhzToNf(opts.freqMhz);
  if (opts.hook.length > RTOS_HOOK_MAX_BYTES) throw new Error("Pigeon RTA7 hook is too large");
  const normalC = parsePigeonContainer(input.normal);
  const normalPlain = await decryptPigeonContainer(normalC, opts.key);
  const lrfs = normalPlain["LRFS"];
  if (!lrfs) throw new Error("normal.img has no LRFS chunk");
  const patchedLrfs = await buildAdbPatchedLrfs(lrfs);
  const normalOut = await repackPigeonPlaintext(normalC, normalPlain, { LRFS: patchedLrfs });

  const cpC = parsePigeonContainer(input.cp);
  const cpPlain = await decryptPigeonContainer(cpC, opts.key);
  if (!cpPlain["RTOS"] || !cpPlain["X164"]) throw new Error("cp.img is missing RTOS or X164");
  const rtos = patchCpRtos(cpPlain["RTOS"], opts.hook, nf, !!opts.lockAllTables);
  const x164 = patchCpX164(cpPlain["X164"], nf, !!opts.lockAllTables);
  const cpOut = await repackPigeonPlaintext(cpC, cpPlain, { RTOS: rtos, X164: x164 });

  const infoC = parsePigeonContainer(input.info);
  const infoPlain = await decryptPigeonContainer(infoC, opts.key);
  const infoOut = await repackPigeonPlaintext(infoC, infoPlain);

  return { normal: normalOut, cp: cpOut, info: infoOut };
}
