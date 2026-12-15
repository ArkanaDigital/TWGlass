import assert from "node:assert/strict";
import { test } from "node:test";
import { crc16, crc8, frame } from "#core/duml.ts";
import { device } from "#core/contract.ts";
import { targets } from "#core/targets.ts";
import { connectFlight, Replies, VideoPackets } from "../web/virtualflight.ts";

const vf = targets.zv900.virtualFlight;

test("Goggles 2 V1 video keeps every encoded byte, signed time and counters across wrap", () => {
  const counter = new VideoPackets();
  counter.sequence = 65535;
  counter.fragment = 0xffffffff;
  for (const len of [1, 978, 979, vf.maxFrame]) {
    const pic = Uint8Array.from({ length: len }, (_, i) => i % 251);
    const out = counter.encode(pic, 0x180000002);
    const v = new DataView(out.buffer);
    let bytes = 0;
    for (let p = 0; p < out.length;) {
      const n = v.getUint16(p + 1, true) & 1023;
      assert.ok(n <= 1023 && n > 45);
      assert.equal(out[p + 3], crc8(out.subarray(p, p + 3)));
      assert.equal(v.getUint16(p + n - 2, true), crc16(out.subarray(p, p + n - 2)));
      assert.deepEqual([...out.slice(p + 8, p + 15)], [0, 11, 83, 0, +(len > 978), +(p + n === out.length), 0]);
      assert.equal(v.getUint16(p + 6, true), v.getUint32(p + 15, true) & 65535);
      assert.equal(v.getBigInt64(p + 19, true), -2147483646n);
      assert.equal(v.getUint32(p + 27, true), 32);
      assert.equal(v.getUint32(p + 31, true), n - 45);
      assert.equal(out[p + 35], +(p === 0));
      assert.deepEqual(out.slice(p + 43, p + n - 2), pic.slice(bytes, bytes + n - 45));
      bytes += n - 45;
      p += n;
    }
    assert.equal(bytes, len);
  }
  assert.throws(() => counter.encode(new Uint8Array(vf.maxFrame + 1)), /size/);
  assert.throws(() => counter.encode(new Uint8Array()), /size/);
});

test("reply reader reassembles split/coalesced USB reads and skips damaged CRCs", () => {
  const ok = frame([28, 42, 0, 0, 192, 0, 0, 0]), bad = ok.slice();
  bad[8] ^= 1;
  const buf = new Uint8Array([0, ...bad, ...ok, ...ok]);
  const reader = new Replies(), got: Uint8Array[] = [];
  reader.feed(new DataView(buf.buffer, 0, bad.length + 6), x => got.push(x));
  assert.equal(got.length, 0);
  reader.feed(new DataView(buf.buffer, bad.length + 6), x => got.push(x));
  assert.deepEqual(got, [ok, ok]);
});

function goggles(model = "ZV900", refused = false) {
  let resolve!: (d: USBInTransferResult) => void;
  const writes: Uint8Array[] = [];
  const usb = {
    vendorId: device.usb.vid, productId: device.usb.pid, opened: false,
    configuration: { interfaces: [{ interfaceNumber: 4, alternate: {
      interfaceClass: 255, interfaceSubclass: 67, interfaceProtocol: 1,
      endpoints: ["in", "out"].map(direction => ({ direction, type: "bulk", packetSize: 512,
        endpointNumber: direction === "in" ? 5 : 4 })),
    } }] },
    async open() { usb.opened = true; },
    async close() { usb.opened = false; resolve?.({ status: "stall" } as USBInTransferResult); },
    async claimInterface(n: number) { assert.equal(n, 4); },
    transferIn() { return new Promise<USBInTransferResult>(ok => { resolve = ok; }); },
    async transferOut(ep: number, b: Uint8Array) {
      assert.equal(ep, 4);
      writes.push(b);
      if (writes.length <= 3) {
        const ident = b[10] === 255 ? new TextEncoder().encode("E3T " + model + " AC") : [];
        const reply = frame([b[5], b[4], b[6], b[7], 192, b[9], b[10], +(refused && b[10] === 26), ...ident]);
        resolve({ status: "ok", data: new DataView(reply.buffer) } as USBInTransferResult);
      }
      return { status: "ok", bytesWritten: b.length };
    },
  };
  return { usb: usb as unknown as USBDevice, writes, unplug: () => resolve({ status: "stall" } as USBInTransferResult) };
}

test("stock G2 handshake precedes video, USB writes are bounded and the session closes", async () => {
  const { usb, writes } = goggles();
  const vfSession = await connectFlight(usb, assert.fail);
  try {
    assert.deepEqual(writes.map(b => Buffer.from(b).toString("hex")), [
      "551304032a1c0000400000000020000000b5b2", "550e04662a3c01004000ff002b4b", "551104922a1c0200400b1a010100009c1f",
    ]);
    await vfSession.send(new Uint8Array(vf.maxFrame));
    assert.ok(writes.length > 4 && writes.every(b => b.length <= vf.batch));
  } finally { await vfSession.close(); }
  assert.equal(usb.opened, false);
});

test("G2 stops before entering Virtual Flight on G3, N3 or an ambiguous model", async () => {
  for (const id of ["ZV902", "ZV300", "ZV9000", "ZV901"]) {
    const { usb, writes } = goggles(id);
    await assert.rejects(connectFlight(usb, assert.fail), /requires DJI Goggles 2/);
    assert.equal(writes.length, 2);
    assert.equal(usb.opened, false);
  }
  const denied = goggles("ZV900", true);
  await assert.rejects(connectFlight(denied.usb, assert.fail), /rejected/);
  assert.equal(denied.usb.opened, false);
  const bad = goggles();
  Object.defineProperty(bad.usb, "configuration", { value: { interfaces: [] } });
  await assert.rejects(connectFlight(bad.usb, assert.fail), /interface/);
  assert.equal(bad.writes.length, 0);
});

test("USB loss ends the G2 stream and blocks further video", async () => {
  const fixture = goggles();
  const lost: string[] = [];
  const flight = await connectFlight(fixture.usb, reason => lost.push(reason));
  fixture.unplug();
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(lost, ["Goggles disconnected."]);
  assert.equal(fixture.usb.opened, false);
  await assert.rejects(flight.send(Uint8Array.of(1)), /closed/);
  assert.equal(fixture.writes.length, 3);
});

test("G2 disconnects on a short video write without waiting for the heartbeat", async () => {
  const { usb } = goggles();
  const lost: string[] = [];
  const flight = await connectFlight(usb, reason => lost.push(reason));
  try {
    let attempts = 0;
    usb.transferOut = async () => {
      attempts++;
      return { status: "ok", bytesWritten: vf.batch - 1 };
    };
    await assert.rejects(flight.send(new Uint8Array(vf.maxFrame)), /Incomplete USB transfer/);
    assert.equal(usb.opened, false);
    assert.deepEqual(lost, ["Virtual Flight USB write failed."]);
    await assert.rejects(flight.send(Uint8Array.of(1)), /closed/);
    assert.equal(attempts, 1);
  } finally { await flight.close(); }
});
