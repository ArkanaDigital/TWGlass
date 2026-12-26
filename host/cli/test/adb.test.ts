import assert from "node:assert/strict";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { registerHooks } from "node:module";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { device } from "../../core/src/contract.ts";
import "../src/commands.ts";
import { usbN3 } from "../src/n3.ts";
import { commands } from "../src/registry.ts";

test("tg adb --serial opens only the matching DJI USB device, never a fallback", async () => {
  const fake = `export class WebUSB {
    async getDevices() {
      return [[${device.usb.vid}, "other", "Goggles3-1"], [${device.usb.vid}, "chosen", "Goggles_N3 -1"], [0, "missing", "Goggles"]]
        .map(([vendorId, serialNumber, productName]) => ({
          vendorId, serialNumber, productName, async open() { throw Error("opened " + serialNumber); }
        }));
    }
  }`;
  const hook = registerHooks({ resolve(specifier, context, next) {
    return specifier === "usb" ? { url: `data:text/javascript,${encodeURIComponent(fake)}`, shortCircuit: true }
      : next(specifier, context);
  } });
  try {
    const adb = async (serial: string) => commands.adb.run({ cmd: "adb", pos: [], json: false,
      flags: new Map([["serial", serial]]) }, () => {});
    await assert.rejects(adb("chosen"), { message: "opened chosen" });
    await assert.rejects(adb("missing"), /no DJI USB device matches/);
    await assert.rejects(adb("device:e3t_zv300"), { message: "opened chosen" });
    await assert.rejects(adb("device:e3t_zv902"), { message: "opened other" });
    await assert.rejects(adb("device:e3t_zv900"), /no DJI USB device matches/);
    await assert.rejects(commands.adb.run({ cmd: "adb", pos: [], json: false, flags: new Map() }, () => {}), /several goggles on USB/);
  } finally {
    hook.deregister();
  }
});

test("goggles that share a serial number are listed by a name adb can tell them apart by", async () => {
  const dir = mkdtempSync(join(tmpdir(), "tg-adb-")), adb = join(dir, "adb"), before = process.env.ADB;
  const line = (serial: string, port: string, model: string) =>
    `${serial}  device usb:${port} product:${model} model:Android device:${model} transport_id:1`;
  const list = async (want: string | undefined, ...lines: string[]) => {
    writeFileSync(adb, `#!/bin/sh\necho "$*" >&2\ncat <<'EOF'\nList of devices attached\n${lines.join("\n")}\n\nEOF\n`, { mode: 0o755 });
    return (await adbDevices(want)).map(d => `${d.serial} ${d.state}`);
  };
  process.env.ADB = adb;
  const source: string = "../src/adb.ts?fake";   // its own copy of the module, which reads $ADB once
  const { adbDevices } = await import(source) as typeof import("../src/adb.ts");
  try {
    const n3 = line("0123", "1-1", "e3t_zv300"), g3 = line("0123", "1-2", "e3t_zv902");
    assert.deepEqual(await list(undefined, n3), ["0123 device"]);
    assert.deepEqual(await list(undefined, n3, g3, line("4567", "1-3", "e3t_zv902")),
      ["device:e3t_zv300 device", "usb:1-2 device", "4567 device"]);
    assert.deepEqual(await list(undefined, n3, "0123  unauthorized usb:1-2 transport_id:2"),
      ["device:e3t_zv300 device", "usb:1-2 unauthorized"]);
    // --serial takes every name adb takes, whether or not the other goggles are connected
    for (const want of ["device:e3t_zv300", "usb:1-1", "product:e3t_zv300"]) {
      assert.deepEqual(await list(want, n3), ["0123 device"]);
      assert.deepEqual(await list(want, n3, g3), ["device:e3t_zv300 device"]);
    }
    assert.deepEqual(await list("0123", n3, g3), ["device:e3t_zv300 device", "device:e3t_zv902 device"]);
    assert.deepEqual(await list("device:e3t_zv900", n3, g3), []);
  } finally {
    if (before === undefined) delete process.env.ADB; else process.env.ADB = before;
    rmSync(dir, { recursive: true, force: true });
  }
});

test("the N3's root commands go to the N3 alone when more DJI devices are on USB", () => {
  const n3 = { productName: "Goggles_N3 -0123" }, g3 = { productName: "Goggles3-0123" }, unnamed = {};
  assert.equal(usbN3([g3, n3]), n3);
  assert.equal(usbN3([n3]), n3);
  assert.equal(usbN3([unnamed]), unnamed);   // ADB has already told its model
  assert.throws(() => usbN3([g3]), /leave only the Goggles N3 connected/);
  assert.throws(() => usbN3([g3, unnamed]), /leave only the Goggles N3 connected/);
  assert.throws(() => usbN3([n3, n3]), /leave only the Goggles N3 connected/);
  assert.throws(() => usbN3([]), /no DJI device/);
});
