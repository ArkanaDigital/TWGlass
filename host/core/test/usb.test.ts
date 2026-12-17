/// <reference types="w3c-web-usb" />
// The DUML pipe follows interface 4's own endpoints in every USB mode.
import assert from "node:assert/strict";
import { test } from "node:test";
import { enablePlan, frame } from "../src/duml.ts";
import { device, firmware } from "../src/contract.ts";
import { enableAdb, N3Root, resolvePipes, stockIdentity } from "../src/usb.ts";
import { rootTarget } from "../src/targets.ts";

type If = { n: number; cls: [number, number, number]; eps: [number, "in" | "out"][] };
function fakeDevice(ifs: If[]): USBDevice {
  const interfaces = ifs.map((i) => ({
    interfaceNumber: i.n,
    alternates: [{
      interfaceClass: i.cls[0], interfaceSubclass: i.cls[1], interfaceProtocol: i.cls[2],
      endpoints: i.eps.map(([endpointNumber, direction]) => ({ endpointNumber, direction, type: "bulk" })),
    }],
  }));
  return { configuration: { interfaces } } as unknown as USBDevice;
}
const bulkIf = (n: number, out: number, inp: number, cls: [number, number, number] = [0xff, 0x43, 1]): If =>
  ({ n, cls, eps: [[out, "out"], [inp, "in"]] });
const ports = enablePlan(firmware.adb_cmd_id, []).ports;

function stock(model: string) {
  const bytes = new TextEncoder().encode(`<dji><device id="${model}" formal="01.00.0900"/></dji>`);
  const sent: Uint8Array[] = [];
  const usb = Object.assign(fakeDevice([bulkIf(4, 4, 5)]), {
    vendorId: device.usb.vid, opened: false,
    async open() { this.opened = true; },
    async close() { this.opened = false; },
    async claimInterface() {},
    async transferIn() { return { data: new DataView(bytes.buffer) }; },
    async transferOut(_: number, b: Uint8Array) { sent.push(b); },
  });
  return { usb, sent };
}

test("stock N3 identification closes USB after the read-only handshake", async () => {
  const { usb, sent } = stock("zv300");
  assert.deepEqual(await stockIdentity(usb), { model: "zv300", version: "01.00.0900" });
  assert.equal(usb.opened, false);
  assert.deepEqual(sent, enablePlan(firmware.adb_cmd_id, []).handshake.slice(0, 1));
});

test("a debugging session is directed to Connect N3 without changing USB mode", async () => {
  const { usb, sent } = stock("zv300");
  Object.assign(usb, fakeDevice([bulkIf(4, 4, 5, [0xff, 0x42, 1])]));
  await assert.rejects(stockIdentity(usb), /Connect N3/);
  assert.equal(usb.opened, false);
  assert.equal(sent.length, 0);
});

test("a G3 reaches the existing firmware prompt and can decline without changing USB mode", async () => {
  const { usb, sent } = stock("zv902");
  let asked = false;
  await assert.rejects(enableAdb({} as USB, {
    pick: async () => usb, log: () => {},
    confirmFirmware: async fw => { asked = true; assert.equal(fw.version, "01.00.0900"); assert.equal(fw.status, "untested"); return false; },
  }), /stopped before/);
  assert.equal(asked, true);
  assert.equal(sent.length, 1);
  assert.equal(usb.opened, false);
});

test("an N3 reaches the firmware prompt only for the N3 tools (installerOnly: false)", async () => {
  const { usb, sent } = stock("zv300");
  let asked = false;
  await assert.rejects(enableAdb({} as USB, {
    pick: async () => usb, allowScan: true, log: () => {}, installerOnly: false,
    // the N3's own tested firmware, not Goggles 3's matrix: `tg adb` asks for no --yes
    confirmFirmware: async fw => { asked = true; assert.equal(fw.version, "01.00.0900"); assert.equal(fw.status, "supported"); return false; },
  }), /stopped before/);
  assert.equal(asked, true);
  assert.equal(sent.length, 1);
  assert.equal(usb.opened, false);
});

test("the generic Connect flow still stops an N3 before any packet, as it always did", async () => {
  const { usb, sent } = stock("zv300");
  await assert.rejects(enableAdb({} as USB, {
    pick: async () => usb, allowScan: true, log: () => {},
    confirmFirmware: async () => assert.fail("must stop before confirmation"),
  }), /Goggles 3 only/);
  assert.equal(sent.length, 1);
  assert.equal(usb.opened, false);
});

test("a model the contract does not know has no host-side ADB enable", async () => {
  for (const id of ["zv9020", "zv902x", ""]) {
    const { usb, sent } = stock(id);
    await assert.rejects(enableAdb({} as USB, {
      pick: async () => usb, allowScan: true, log: () => {},
      confirmFirmware: async () => assert.fail("must stop before confirmation"),
    }), /no way to enable ADB/);
    assert.equal(sent.length, 1);
    assert.equal(usb.opened, false);
  }
});

/** An N3 that answers the identity read and then the log-export handler (`null`: the reply
 *  is lost, as the USB switch makes it). */
function n3(reply: number | null) {
  const identity = new TextEncoder().encode(`<dji><device id="zv300" formal="01.00.0900"/></dji>`);
  const sent: Uint8Array[] = [];
  let answer: Uint8Array | null = null;
  const usb = Object.assign(fakeDevice([bulkIf(4, 4, 5)]), {
    vendorId: device.usb.vid, opened: false,
    async open() { this.opened = true; },
    async close() { this.opened = false; },
    async claimInterface() {},
    async transferIn() { const b = answer ?? identity; return { data: new DataView(b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength)) }; },
    async transferOut(_: number, b: Uint8Array) {
      sent.push(b);
      if (b[9] === 0x19 && b[10] === 0x31 && reply !== null) answer = frame([0x5d, 0x0a, b[6], b[7], 0x40, 0x19, 0x31, reply]);
    },
  });
  return { usb, sent };
}

test("an N3 is switched to ADB through the log-export handler", async () => {
  const { usb, sent } = n3(0xe8);
  const r = await enableAdb({} as USB, { pick: async () => usb, log: () => {}, installerOnly: false, confirmFirmware: async () => true });
  assert.equal(r.method, "blackbox");
  assert.equal(r.alreadyEnabled, false);
  assert.equal(usb.opened, false);
  const rce = sent.find((b) => b[9] === 0x19 && b[10] === 0x31);
  assert.ok(rce, "the handler's frame was sent");
  assert.equal(rce[4], 0x0a);                      // only sender 0x0a is answered
  assert.equal(rce[5], 0x5d);                      // dji_blackbox
  const text = new TextDecoder("latin1").decode(rce);
  assert.match(text, /foo;setprop service\.adb\.root 1/);
  assert.match(text, /rndis,mass_storage,bulk,acm,adb/);
});

test("N3 log-export commands keep their replies separate on one session", async () => {
  const identity = new TextEncoder().encode(`<dji><device id="zv300" formal="01.00.0900"/></dji>`);
  const sent: Uint8Array[] = [];
  const answers: Uint8Array[] = [];
  let wake: (() => void) | undefined;
  const usb = Object.assign(fakeDevice([bulkIf(4, 4, 5)]), {
    vendorId: device.usb.vid, opened: false,
    async open() { this.opened = true; },
    async close() { this.opened = false; },
    async claimInterface() {},
    async transferIn() {
      if (!answers.length) await new Promise<void>((r) => { wake = r; });
      const b = answers.shift() ?? identity;
      return { data: new DataView(b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength)) };
    },
    async transferOut(_: number, b: Uint8Array) {
      sent.push(b);
      const seq = b[6] | (b[7] << 8);
      answers.push(frame([0x5d, 0x0a, seq & 0xff, seq >> 8, 0x40, 0x19, 0x31, sent.length === 1 ? 0xe8 : 0x00]));
      wake?.(); wake = undefined;
    },
  });
  const root = await N3Root.open(usb as unknown as USBDevice, rootTarget("zv300")!, { verify: false });
  assert.equal(await root.run("first"), "ran");
  assert.equal(await root.run("second"), "ran");
  await root.close();
  assert.equal(sent.filter((b) => b[9] === 0x19 && b[10] === 0x31).length, 2);
});

test("an absent N3 handler is reported, not retried as a success", async () => {
  const { usb } = n3(0xe0);
  await assert.rejects(enableAdb({} as USB, { pick: async () => usb, log: () => {}, installerOnly: false, confirmFirmware: async () => true }),
    /no log-export handler at that command/);
  assert.equal(usb.opened, false);
});

test("a reply lost to the USB switch is not a failure; the caller checks ADB", async () => {
  const { usb } = n3(null);
  const r = await enableAdb({} as USB, { pick: async () => usb, log: () => {}, installerOnly: false, confirmFirmware: async () => true });
  assert.equal(r.method, "blackbox");
  assert.equal(usb.opened, false);
});

test("stock mode: interface 4 with endpoints 4 OUT / 5 IN", () => {
  // rndis 0-1, mass storage 2, DJI bulk 3-7 (as read from the goggles)
  const d = fakeDevice([
    { n: 0, cls: [0xe0, 1, 3], eps: [[2, "in"]] }, { n: 1, cls: [0x0a, 0, 0], eps: [[1, "in"], [1, "out"]] },
    { n: 2, cls: [8, 6, 0x50], eps: [[3, "in"], [2, "out"]] },
    bulkIf(3, 3, 4), bulkIf(4, 4, 5), bulkIf(5, 5, 6), bulkIf(6, 6, 7), bulkIf(7, 7, 8),
  ]);
  assert.deepEqual(resolvePipes(d, ports)[0], { iface: 4, epOut: 4, epIn: 5 });
});

test("an already-open N3 device shares its DUML interface without closing the ADB transport", async () => {
  const claims: number[] = [], releases: number[] = [];
  let closed = 0;
  const usb = Object.assign(fakeDevice([bulkIf(4, 4, 5), bulkIf(8, 9, 9, [0xff, 0x42, 1])]), {
    vendorId: device.usb.vid, opened: true,
    async claimInterface(n: number) { claims.push(n); },
    async releaseInterface(n: number) { releases.push(n); },
    async close() { closed++; },
    async selectConfiguration() {},
  });
  const root = await N3Root.openShared(usb as unknown as USBDevice, rootTarget("zv300")!);
  assert.deepEqual(claims, [4]);
  await root.release();
  assert.deepEqual(releases, [4]);
  assert.equal(closed, 0);
});

test("tinkerglass mode: interface 4 keeps DUML but its endpoints move to 5 / 5", () => {
  // control 0, control 1, mass storage, DJI bulk 3-7, ADB 8, video 9 (as enumerated on Windows)
  const d = fakeDevice([
    bulkIf(0, 1, 1, [0xff, 0x54, 1]), bulkIf(1, 2, 2, [0xff, 0x54, 2]),
    { n: 2, cls: [8, 6, 0x50], eps: [[3, "in"], [3, "out"]] },
    bulkIf(3, 4, 4), bulkIf(4, 5, 5), bulkIf(5, 6, 6), bulkIf(6, 7, 7), bulkIf(7, 8, 8),
    bulkIf(8, 9, 9, [0xff, 0x42, 1]), bulkIf(9, 10, 10, [0xff, 0x54, 3]),
  ]);
  assert.deepEqual(resolvePipes(d, ports)[0], { iface: 4, epOut: 5, epIn: 5 });
});
