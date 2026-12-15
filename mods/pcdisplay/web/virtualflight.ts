// Stock Goggles 2 display transport. See Ammaar-Alam/goggles-bridge docs/PROTOCOL.md.
// Neither the G3 bridge nor a debugging interface participates in Virtual Flight.
import { device } from "#core/contract.ts";
import { crc8, crc16, HOST, makePkt } from "#core/duml.ts";
import { targets } from "#core/targets.ts";

const vf = targets.zv900.virtualFlight;
const heartbeat = [0, 0, 32, 0, 0, 0];
const controller = 28, display = 60;
const chunk = 1023 - 13 - 32;

// One bounded allocation per access unit. The chunk counter counts packets, not pictures.
export class VideoPackets {
  sequence = 0;
  fragment = 0;

  encode(annexB: Uint8Array, now = Date.now()) {
    if (!annexB.length || annexB.length > vf.maxFrame) throw new Error("Invalid Virtual Flight picture size.");
    const total = annexB.length;
    const bytes = new Uint8Array(total + 45 * Math.ceil(total / chunk));
    const v = new DataView(bytes.buffer);
    for (let start = 0, p = 0; start < total; start += chunk) {
      const size = Math.min(chunk, total - start), len = size + 45;
      bytes[p] = 0x55;
      v.setUint16(p + 1, len | 0x400, true);
      bytes[p + 3] = crc8(bytes.subarray(p, p + 3));
      bytes[p + 4] = HOST;
      bytes[p + 5] = display;
      v.setUint16(p + 6, this.sequence++, true);
      bytes[p + 9] = 11;
      bytes[p + 10] = 83;
      bytes[p + 12] = Number(total > chunk);
      bytes[p + 13] = Number(start + size === total);
      v.setUint32(p + 15, this.fragment++, true);
      v.setInt32(p + 19, now | 0, true);
      v.setInt32(p + 23, (now | 0) < 0 ? -1 : 0, true);
      bytes[p + 27] = 32;
      v.setUint32(p + 31, size, true);
      bytes[p + 35] = Number(!start);
      bytes.set(annexB.subarray(start, start + size), p + 43);
      v.setUint16(p + len - 2, crc16(bytes.subarray(p, p + len - 2)), true);
      p += len;
    }
    return bytes;
  }
}

// Replies may straddle bulk reads or share one transfer.
export class Replies {
  private carry = new Uint8Array();
  feed(data: DataView, accept: (packet: Uint8Array) => void) {
    const b = new Uint8Array(this.carry.length + data.byteLength);
    b.set(this.carry);
    b.set(new Uint8Array(data.buffer, data.byteOffset, data.byteLength), this.carry.length);
    let at = 0;
    while (at + 4 <= b.length) {
      const size = b[at + 1] + ((b[at + 2] & 3) << 8);
      if (b[at] !== 85 || b[at + 2] >> 2 !== 1 || size < 13 ||
          crc8(b.subarray(at, at + 3)) !== b[at + 3]) { at++; continue; }
      if (at + size > b.length) break;
      const end = at + size;
      if (crc16(b.subarray(at, end - 2)) !== b[end - 2] + (b[end - 1] << 8)) { at++; continue; }
      accept(b.subarray(at, end));
      at = end;
    }
    this.carry = b.slice(at);
  }
}

export async function connectFlight(usb: USBDevice, lost: (reason: string) => void) {
  if (usb.vendorId !== device.usb.vid || usb.productId !== device.usb.pid || usb.opened)
    throw new Error("Select a free stock Goggles 2 USB device.");
  await usb.open();
  let closed = false;
  let clock: ReturnType<typeof setInterval> | undefined;
  const packets = new VideoPackets();
  const replies = new Replies();
  let tail = Promise.resolve();
  let pending: { dst: number; set: number; id: number; seq: number;
    resolve: (data: Uint8Array) => void; reject: (e: Error) => void } | undefined;

  async function close() {
    if (closed) return;
    closed = true;
    clearInterval(clock);
    pending?.reject(new Error("Virtual Flight disconnected."));
    await usb.close().catch(() => {});
  }
  function fail(reason: string) {
    if (closed) return;
    void close();
    lost(reason);
  }
  function write(b: Uint8Array) {
    tail = tail.then(async () => {
      for (let p = 0; p < b.length; p += vf.batch) {
        if (closed) throw new Error("USB closed.");
        const part = b.subarray(p, p + vf.batch);
        const r = await usb.transferOut(vf.out, part as BufferSource);
        if (r.status !== "ok" || r.bytesWritten !== part.length) throw new Error("Incomplete USB transfer.");
      }
    });
    return tail;
  }
  function accept(p: Uint8Array) {
    const a = pending;
    if (!a || p[4] !== a.dst || p[5] !== HOST || (p[6] | (p[7] << 8)) !== a.seq ||
        !(p[8] & 128) || p[9] !== a.set || p[10] !== a.id) return;
    if (p.length < 14 || p[11]) a.reject(new Error("Goggles rejected the request. Open DJI Virtual Flight."));
    else a.resolve(p.slice(12, -2));
  }
  async function request(dst: number, set: number, id: number, data: number[]) {
    const seq = packets.sequence++ & 65535;
    let timer: ReturnType<typeof setTimeout> | undefined;
    try {
      return await new Promise<Uint8Array>((resolve, reject) => {
        pending = { dst, set, id, seq, resolve, reject };
        timer = setTimeout(() => reject(new Error("No response. Open More → DJI Virtual Flight on Goggles 2.")), 1500);
        write(makePkt(dst, set, id, data, 64, seq)).catch(reject);
      });
    } finally { pending = undefined; clearTimeout(timer); }
  }
  async function receive() {
    while (!closed) {
      const r = await usb.transferIn(vf.in, 4096);
      if (r.status !== "ok" || !r.data) throw new Error("USB read failed.");
      replies.feed(r.data, accept);
    }
  }
  const beat = () => request(controller, 0, 0, heartbeat);
  function send(data: Uint8Array) {
    if (closed) return Promise.reject(new Error("USB closed."));
    // A short write can leave the receiver part-way through a packet.
    return write(packets.encode(data)).catch(e => {
      fail("Virtual Flight USB write failed.");
      throw e;
    });
  }
  try {
    if (!usb.configuration) await usb.selectConfiguration(1);
    const a = usb.configuration?.interfaces.find(i => i.interfaceNumber === vf.interface)?.alternate;
    const ep = (dir: USBDirection, n: number) => a?.endpoints.some(e => e.type === "bulk" &&
      e.direction === dir && e.endpointNumber === n && e.packetSize === vf.packet);
    if (!a || a.interfaceClass !== 255 || a.interfaceSubclass !== vf.subclass ||
        a.interfaceProtocol !== vf.protocol || !ep("in", vf.in) || !ep("out", vf.out))
      throw new Error("No Goggles 2 Virtual Flight USB interface.");
    await usb.claimInterface(vf.interface);
    void receive().catch(() => fail("Goggles disconnected."));
    await beat();
    const identity = new TextDecoder().decode(await request(display, 0, 255, [0]));
    if (!/^E3T ZV900(?:[ \0]|$)/i.test(identity)) throw new Error("PC Display requires DJI Goggles 2.");
    await request(controller, 11, 26, [1, 1, 0, 0]);
    clock = setInterval(() => {
      if (!closed && !pending) void beat().catch(() => fail("Virtual Flight stopped responding."));
    }, vf.heartbeatMs);
    return { close, send };
  } catch (e) { await close(); throw e; }
}
