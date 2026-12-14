// Goggles 2 root ADB: the version gate, the network name written back, and the marker the
// boot reads. The USB fake answers the identity XML and the three module commands, so the
// whole enable flow runs against the contract.
import assert from "node:assert/strict";
import { mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { frame } from "../src/duml.ts";
import { device } from "../src/contract.ts";
import { rootTarget } from "../src/targets.ts";
import { assertSsid, firmwareFromReply, injectionValue, markerPath, markerPresent, removeMarker } from "../src/g2root.ts";
import { enableAdb } from "../src/usb.ts";
import { FakeGoggles } from "./fake.ts";

const root = rootTarget("zv900")!;

test("the version reply names the build and only the listed one takes the procedure", () => {
  const reply = new Uint8Array(22);
  reply[19] = 70;
  assert.deepEqual(firmwareFromReply(reply, root), { minor: 70, name: "V01.05", build: "10.00.70.96", known: true, supported: true });
  reply[19] = 81;
  assert.equal(firmwareFromReply(reply, root)?.supported, false);
  assert.equal(firmwareFromReply(reply, root)?.name, "V01.14");
  reply[19] = 42;
  assert.equal(firmwareFromReply(reply, root)?.known, false, "a reply from another model is not a G2 build");
  assert.equal(firmwareFromReply(reply.subarray(0, 19), root), null);
  assert.equal(firmwareFromReply(null, root), null);
});

test("a network name with a quote or a line break is refused before anything is written", () => {
  assertSsid(new TextEncoder().encode("Home"), root);
  for (const bad of ["it's", "two\nlines", "three\rlines"]) {
    assert.throws(() => assertSsid(new TextEncoder().encode(bad), root), /quote or a line break/);
  }
  assert.throws(() => assertSsid(new Uint8Array(0), root), /1 to 32/);
  assert.throws(() => assertSsid(new Uint8Array(33), root), /1 to 32/);
});

test("the written value is the shell line the module runs, between its own quotes", () => {
  assert.equal(new TextDecoder().decode(injectionValue("touch /data/enable_uvc")), "'\ntouch /data/enable_uvc\n'");
});

test("the marker is read and removed over ADB", async () => {
  const dev = new FakeGoggles(mkdtempSync(join(tmpdir(), "tg-g2-")));
  assert.equal(await markerPresent(dev, root), false);
  await dev.sh(`mkdir -p ${markerPath(root).replace(/\/[^/]+$/, "")}`);
  (await import("node:fs")).writeFileSync(join(dev.root, markerPath(root)), "");
  assert.equal(await markerPresent(dev, root), true);
  await removeMarker(dev, root);
  assert.equal(await markerPresent(dev, root), false);
});

/** A Goggles 2 in normal mode: the identity XML, then the module commands the flow uses. */
function fakeG2({ minor = 70, ssid = "FieldNet", identityHtml = `<dji><device id="zv900" formal="V01.05"/></dji>` } = {}) {
  const identity = new TextEncoder().encode(identityHtml);
  const queue: Uint8Array[] = [];
  const writes: Uint8Array[] = [];
  let current = ssid;
  const reply = (req: Uint8Array, payload: number[]) =>
    frame([req[5], req[4], req[6], req[7], 0x40, req[9], req[10], ...payload]);
  const usb = Object.assign(
    {
      vendorId: device.usb.vid, productId: 0x0020, opened: false, configuration: { interfaces: [] as unknown[] },
      async open() { this.opened = true; },
      async close() { this.opened = false; },
      async claimInterface() {},
      async releaseInterface() {},
      async transferIn() {
        const b = queue.shift() ?? identity;
        return { data: new DataView(b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength)) };
      },
      async transferOut(_: number, b: Uint8Array) {
        writes.push(b);
        const [cs, cid] = [b[9], b[10]];
        if (cs === 0x00 && cid === 0x01) {
          const version = new Uint8Array(22);
          version[19] = minor;
          queue.push(reply(b, [...version]));
        } else if (cs === 0x07 && cid === 0x07) {
          const name = new TextEncoder().encode(current);
          queue.push(reply(b, [0x00, name.length, ...name]));
        } else if (cs === 0x07 && cid === 0x08) {
          const len = b[11];
          current = new TextDecoder().decode(b.slice(12, 12 + len));
          queue.push(reply(b, [0x00]));
        }
      },
    },
  );
  return { usb, writes, current: () => current };
}

const ssidWrites = (writes: Uint8Array[]) =>
  writes.filter((b) => b[9] === 0x07 && b[10] === 0x08)
    .map((b) => new TextDecoder().decode(b.slice(12, 12 + b[11])));

test("a Goggles 2 is put into root ADB and its network name is put back", async () => {
  const { usb, writes, current } = fakeG2();
  const r = await enableAdb({} as USB, { pick: async () => usb, log: () => {}, installerOnly: false, confirmFirmware: async () => true });
  assert.equal(r.method, "ssid");
  assert.equal(r.firmware.version, "V01.05");
  assert.equal(r.alreadyEnabled, false);
  assert.equal(usb.opened, false);
  assert.deepEqual(ssidWrites(writes), ["'\ntouch /data/enable_uvc\n'", "'\nsync\n'", "FieldNet"]);
  assert.equal(current(), "FieldNet", "the network name is back");
});

test("a firmware the procedure is not reported on is refused before any write", async () => {
  const { usb, writes } = fakeG2({ minor: 81 });
  await assert.rejects(
    enableAdb({} as USB, { pick: async () => usb, log: () => {}, installerOnly: false, confirmFirmware: async () => true }),
    /V01.14 \(10\.00\.81\.97\) does not take this procedure; it is reported on V01\.05 only/,
  );
  assert.equal(ssidWrites(writes).length, 0, "no network name was written");
  assert.equal(usb.opened, false);
});

test("the G2 fallback is not used by the installer's generic Connect", async () => {
  // An identity that names no model: only the tool paths may probe the version command.
  const { usb, writes } = fakeG2();
  Object.assign(usb, { async transferIn() {
    const b = new TextEncoder().encode("<dji><device/></dji>");
    return { data: new DataView(b.buffer) };
  } });
  await assert.rejects(
    enableAdb({} as USB, { pick: async () => usb, log: () => {}, confirmFirmware: async () => true }),
    /no way to enable ADB/,
  );
  assert.equal(writes.filter((b) => b[5] === 0xbc && b[9] === 0x00 && b[10] === 0x01).length, 0, "no version command was sent");
});

test("a version reply that is not a Goggles 2 build is refused before any write", async () => {
  const { usb, writes } = fakeG2({ minor: 42 });
  await assert.rejects(
    enableAdb({} as USB, { pick: async () => usb, log: () => {}, installerOnly: false, confirmFirmware: async () => assert.fail("must be refused before confirmation") }),
    /not a Goggles 2 build this procedure knows/,
  );
  assert.equal(ssidWrites(writes).length, 0, "no network name was written");
  assert.equal(usb.opened, false);
});

test("a tool connection keeps the identity error when the probe is not a G2 build", async () => {
  // The identity answers without a model; the version request answers, but not with a G2 build.
  const { usb, writes } = fakeG2({ minor: 42, identityHtml: "<dji><device/></dji>" });
  await assert.rejects(
    enableAdb({} as USB, { pick: async () => usb, log: () => {}, installerOnly: false, confirmFirmware: async () => true }),
    /no way to enable ADB/,
  );
  assert.equal(ssidWrites(writes).length, 0, "no network name was written");
  assert.equal(usb.opened, false);
});
