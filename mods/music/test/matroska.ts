// Matroska files put together element by element, for the tests.
export const u32 = (n: number) => { const b = Buffer.alloc(4); b.writeUInt32BE(n); return b; };
export const num = u32;
export const el = (id: number, ...body: (Buffer | string)[]) => {
  const b = Buffer.concat(body.map((x) => Buffer.from(x)));
  return Buffer.concat([Buffer.from(id.toString(16), "hex"), Buffer.from([1, 0, 0, 0]), u32(b.length), b]);
};
export const block = (track: number, at: number, flags: number, ...body: (Buffer | string)[]) =>
  el(0xa3, Buffer.from([0x80 | track, at >> 8, at & 255, flags]), ...body);
