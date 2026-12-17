import assert from "node:assert/strict";
import { createCipheriv, createDecipheriv, createHash } from "node:crypto";
import { test } from "node:test";
import {
  PIGEON_FREQ_MAX, PIGEON_FREQ_MIN, RTOS_HOOK_MAX_BYTES, buildAdbPatchedLrfs,
  buildPigeonAnalogImages, decryptPigeonContainer, freqMhzToNf, gzip, gunzip,
  parsePigeonContainer, patchCpRtos, patchCpX164, parseTbieKey, sum32,
} from "../web/pigeon-image.ts";

const pad4 = (n: number) => (4 - (n & 3)) & 3;

function cpioEntry(name: string, data: Uint8Array, mode = 0o100755): Uint8Array {
  const nameRaw = Buffer.from(`${name}\0`, "utf8");
  const header = Buffer.from(
    "070701" +
    [1, mode, 0, 0, 1, 0, data.length, 0, 0, 0, 0, nameRaw.length, 0]
      .map((v) => v.toString(16).toUpperCase().padStart(8, "0")).join(""), "ascii");
  const out = Buffer.alloc(110 + nameRaw.length + pad4(110 + nameRaw.length) + data.length + pad4(data.length));
  header.copy(out, 0);
  nameRaw.copy(out, 110);
  Buffer.from(data).copy(out, 110 + nameRaw.length + pad4(110 + nameRaw.length));
  return new Uint8Array(out);
}

function cpio(files: Record<string, Uint8Array>): Uint8Array {
  const parts = Object.entries(files).map(([name, data]) => cpioEntry(name, data));
  parts.push(cpioEntry("TRAILER!!!", new Uint8Array(0), 0));
  return new Uint8Array(Buffer.concat(parts));
}

function encryptedContainer(tbieKey: Uint8Array, chunks: [string, Uint8Array, bigint][]): Uint8Array {
  const scram = Uint8Array.from({ length: 16 }, (_, i) => 0xa0 + i);
  const ecb = createDecipheriv("aes-128-ecb", tbieKey, null);
  ecb.setAutoPadding(false);
  const contentKey = Buffer.concat([ecb.update(scram), ecb.final()]);
  const plain: Buffer[] = [];
  const table: Buffer[] = [];
  let offset = 0;
  let cksum = 0;
  for (const [id, blob, addr] of chunks) {
    cksum = (cksum + sum32(blob)) >>> 0;
    plain.push(Buffer.from(blob), Buffer.alloc((32 - blob.length % 32) % 32));
    const hdr = Buffer.alloc(32);
    hdr.write(id.padEnd(4, "\0").slice(0, 4), 0, "ascii");
    hdr.writeUInt32LE(offset, 4);
    hdr.writeUInt32LE(blob.length, 8);
    hdr.writeUInt32LE(0, 12);
    hdr.writeBigUInt64LE(addr, 16);
    table.push(hdr);
    offset += blob.length + ((32 - blob.length % 32) % 32);
  }
  const stream = Buffer.concat(plain);
  const ctr = createCipheriv("aes-128-ctr", contentKey, Buffer.alloc(16));
  const payload = Buffer.concat([ctr.update(stream), ctr.final()]);
  const headerSize = 192 + 32 * chunks.length;
  const sigSize = 256;
  const total = headerSize + sigSize + payload.length;
  const hdr = Buffer.alloc(headerSize);
  hdr.write("IM*H", 0, "ascii");
  hdr.writeUInt32LE(2, 4);
  hdr.writeUInt32LE(total, 8);
  hdr.writeUInt32LE(headerSize, 16);
  hdr.writeUInt32LE(sigSize, 20);
  hdr.writeUInt32LE(payload.length, 24);
  hdr.writeUInt32LE(total, 28);
  hdr.write("PRAK", 40, "ascii");
  hdr.write("TBIE", 44, "ascii");
  Buffer.from(scram).copy(hdr, 48);
  hdr.write("normal", 64, "ascii");
  hdr.writeUInt32LE(1, 100);
  hdr.writeUInt32LE(cksum, 152);
  hdr.writeUInt32LE(chunks.length, 156);
  createHash("sha256").update(payload).digest().copy(hdr, 160);
  table.forEach((t, i) => t.copy(hdr, 192 + 32 * i));
  let sum = (sum32(hdr) + sum32(payload)) >>> 0;
  hdr.writeUInt32LE((0 - sum) >>> 0, 108);
  sum = 0;
  return new Uint8Array(Buffer.concat([hdr, Buffer.alloc(sigSize), payload]));
}

function plainChunks(img: Uint8Array, ids: string[]): Record<string, Uint8Array> {
  const c = parsePigeonContainer(img);
  assert.equal(c.authAlg, 0);
  const payload = img.subarray(c.headerSize + c.signatureSize, c.headerSize + c.signatureSize + c.payloadSize);
  assert.equal(createHash("sha256").update(payload).digest("hex"), Buffer.from(c.payloadDigest).toString("hex"));
  const hdrZero = img.subarray(0, 192 + 32 * c.chunks.length).slice();
  hdrZero.set([0, 0, 0, 0], 108);
  assert.equal((sum32(hdrZero) + sum32(payload) + c.encrCksum) >>> 0, 0);
  const out: Record<string, Uint8Array> = {};
  for (const id of ids) {
    const chunk = c.chunks.find((x) => x.id === id);
    assert.ok(chunk, id);
    out[id] = payload.slice(chunk.offset, chunk.offset + chunk.size);
  }
  return out;
}

function synthetic(wrongSetup = false): { normal: Uint8Array; cp: Uint8Array; info: Uint8Array; key: Uint8Array } {
  const key = Uint8Array.from({ length: 16 }, (_, i) => i + 1);
  const setup = Buffer.from(
    "#!/system/bin/sh\n" +
    "if [ $mpstate -eq 0 ] && ([ $sec_state -eq 0 ] || [ $sec_exist -ne 0 ]); then\n" +
    "  setprop sys.usb.config rndis,mass_storage,bulk,acm\n" +
    "else\n" +
    "  setprop sys.usb.config rndis,mass_storage,bulk,acm,adb\n" +
    "fi\n");
  if (wrongSetup) setup[0] = 0x21;
  const lrfs = cpio({ "system/bin/setup_usb.sh": new Uint8Array(setup), "etc/keep.txt": new TextEncoder().encode("untouched-payload") });
  const normal = encryptedContainer(key, [
    ["TZOS", Uint8Array.from({ length: 100 }, () => 0x41), 0x1f600000n],
    ["KERN", Uint8Array.from({ length: 333 }, () => 0x42), 0x05000000n],
    ["LRFS", lrfs, 0x06000000n],
  ]);
  // Dummy gzip LRFS in synthetic normal is replaced by compressed form below.
  const rtos = new Uint8Array(0x380000);
  rtos.set([0x52, 0xf0, 0xff], 0x0586ac);
  const x164 = new Uint8Array(0x100000);
  x164.set([0xeb, 0x09, 0x80, 0x0a], 0x09a010);
  const cp = encryptedContainer(key, [
    ["RTOS", rtos, 0x10020000n],
    ["X164", x164, 0x12804000n],
  ]);
  const info = encryptedContainer(key, [["SHRI", Uint8Array.from({ length: 56 }, (_, i) => i), 0xfffc2000n]]);
  return { normal, cp, info, key };
}

async function syntheticGzip(): Promise<ReturnType<typeof synthetic>> {
  const s = synthetic();
  const n = parsePigeonContainer(s.normal);
  const plain = await decryptPigeonContainer(n, s.key);
  const gz = await gzip(plain["LRFS"]);
  const chunks: [string, Uint8Array, bigint][] = [
    ["TZOS", plain["TZOS"], 0x1f600000n],
    ["KERN", plain["KERN"], 0x05000000n],
    ["LRFS", gz, 0x06000000n],
  ];
  return { ...s, normal: encryptedContainer(s.key, chunks) };
}

test("Pigeon image parser decrypts and verifies synthetic IM*H v2 containers", async () => {
  const s = synthetic();
  const c = parsePigeonContainer(s.normal);
  assert.equal(c.headerVersion, 2);
  assert.deepEqual(c.chunks.map((x) => x.id), ["TZOS", "KERN", "LRFS"]);
  const plain = await decryptPigeonContainer(c, s.key);
  assert.deepEqual(plain["TZOS"], Uint8Array.from({ length: 100 }, () => 0x41));
  assert.equal(plain["KERN"].length, 333);
  assert.throws(() => parseTbieKey("xyz"), /32 hex/);
  assert.equal(parseTbieKey("00 11 22 33 44 55 66 77 88 99 aa bb cc dd ee ff").length, 16);
  await assert.rejects(decryptPigeonContainer(c, new Uint8Array(16)), /plain_cksum/);
});

test("Pigeon LRFS patcher changes only setup_usb.sh and keeps other entry data", async () => {
  const raw = cpio({ "system/bin/setup_usb.sh": new TextEncoder().encode(
    "if [ $mpstate -eq 0 ] && ([ $sec_state -eq 0 ] || [ $sec_exist -ne 0 ]); then\necho no\nelse\necho adb\nfi\n",
  ), "etc/keep.txt": new TextEncoder().encode("untouched-payload") });
  const out = await buildAdbPatchedLrfs(await gzip(raw));
  const decoded = await gunzip(out);
  const text = new TextDecoder().decode(decoded);
  assert.ok(text.includes("if false; then # OpenDJI volatile ADB enable"));
  assert.ok(text.includes("untouched-payload"));
  assert.ok(!text.includes("if [ $mpstate -eq 0 ]"));
});

test("Pigeon analog patch builds readable plaintext images with exact patch points", async () => {
  const s = await syntheticGzip();
  const hook = Uint8Array.from({ length: 64 }, (_, i) => i + 1);
  const out = await buildPigeonAnalogImages(s, { key: s.key, hook, freqMhz: 5804, lockAllTables: false });
  const n = plainChunks(out.normal, ["TZOS", "KERN", "LRFS"]);
  assert.deepEqual(n["TZOS"], Uint8Array.from({ length: 100 }, () => 0x41));
  assert.equal(n["KERN"].length, 333);
  const lrfs = new TextDecoder().decode(await gunzip(n["LRFS"]));
  assert.ok(lrfs.includes("if false; then # OpenDJI volatile ADB enable"));
  assert.ok(lrfs.includes("untouched-payload"));

  const cp = plainChunks(out.cp, ["RTOS", "X164"]);
  const nf = freqMhzToNf(5804);
  assert.equal(nf, 0x0a3a);
  assert.deepEqual([...cp["RTOS"].subarray(0x0586ac, 0x0586af)], [0x53, 0xe1, 0x06]);
  assert.deepEqual([...cp["RTOS"].subarray(0x210c00, 0x210c00 + 64)], [...hook]);
  assert.equal(new DataView(cp["RTOS"].buffer, cp["RTOS"].byteOffset).getUint16(0x2bebf6, true), nf);
  assert.equal(new DataView(cp["X164"].buffer, cp["X164"].byteOffset).getUint16(0x0e8dc4, true), nf);
  const x164View = new DataView(cp["X164"].buffer, cp["X164"].byteOffset);
  assert.equal(x164View.getUint16(0x09a010, true), 0x08ec);
  assert.equal(x164View.getUint16(0x09a012, true), 0x0adf);
  assert.equal(x164View.getUint32(0x09a014, true), 5470000);
  const info = plainChunks(out.info, ["SHRI"]);
  assert.equal(info["SHRI"].length, 56);
});

test("Pigeon analog patch checks firmware bytes and bounds before altering images", () => {
  const s = synthetic();
  const cp = parsePigeonContainer(s.cp);
  void cp;
  const rtos = new Uint8Array(0x380000);
  rtos.set([0x52, 0xf0, 0xff], 0x0586ac);
  const x164 = new Uint8Array(0x100000);
  x164.set([0xeb, 0x09, 0x80, 0x0a], 0x09a010);
  const nf = freqMhzToNf(PIGEON_FREQ_MIN);
  const patchedRtos = patchCpRtos(rtos, new Uint8Array(16), nf, true);
  assert.equal(new DataView(patchedRtos.buffer).getUint16(0x2beddc, true), nf);
  const patchedX164 = patchCpX164(x164, nf, true);
  assert.equal(new DataView(patchedX164.buffer).getUint16(0x0e8ddc, true), nf);
  assert.throws(() => patchCpRtos(rtos, new Uint8Array(RTOS_HOOK_MAX_BYTES + 1), nf), /too large/);
  const bad = rtos.slice();
  bad[0x0586ac] = 0;
  assert.throws(() => patchCpRtos(bad, new Uint8Array(1), nf), /unexpected cp_RTOS/);
  const badX = x164.slice();
  badX[0x09a010] = 0;
  assert.throws(() => patchCpX164(badX, nf), /unexpected cp_X164/);
  assert.throws(() => freqMhzToNf(PIGEON_FREQ_MIN - 1), /outside/);
  assert.throws(() => freqMhzToNf(PIGEON_FREQ_MAX + 1), /outside/);
  assert.throws(() => patchCpRtos(new Uint8Array(0x1000), new Uint8Array(1), nf), /too short/);
});
