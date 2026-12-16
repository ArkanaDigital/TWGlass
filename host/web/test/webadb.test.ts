import assert from "node:assert/strict";
import { test } from "node:test";
import { AdbDaemonTransport, AdbNoneProtocolSpawner } from "@yume-chan/adb";
import { AdbDaemonWebUsbDeviceManager } from "@yume-chan/adb-daemon-webusb";
import { AdbGoggles } from "#core/goggles.ts";
import { targets } from "#core/targets.ts";
import { ReadableStream } from "@yume-chan/stream-extra";
import { HANDSHAKE_MS, WebAdbDevice } from "../src/lib/webadb.ts";

test("N3 exchange respects backpressure and preserves a short final chunk", async t => {
  const size = targets.zv300.analog.decoder.usbChunkBytes;
  const input = Uint8Array.from({ length: 2 * size + 7 }, (_, i) => i % 251);
  let pending = false, killed = false, released = false;
  const chunks: Uint8Array[] = [];
  const proc = {
    stdin: { getWriter: () => ({
      async write(chunk: Uint8Array) {
        assert.ok(!pending);
        pending = true;
        await Promise.resolve();
        chunks.push(chunk);
        pending = false;
      },
      releaseLock() { released = true; },
    }) },
    output: new ReadableStream<Uint8Array>({ start(c) { c.enqueue(Uint8Array.of(7)); c.close(); } }),
    async kill() { killed = true; },
  };
  const device = { raw: {}, async connect() { return {}; } };
  const saved = Object.getOwnPropertyDescriptor(AdbDaemonWebUsbDeviceManager, "BROWSER")!;
  Object.defineProperty(AdbDaemonWebUsbDeviceManager, "BROWSER", { value: { async requestDevice() { return device; } } });
  t.after(() => Object.defineProperty(AdbDaemonWebUsbDeviceManager, "BROWSER", saved));
  t.mock.method(AdbDaemonTransport, "authenticate", async () => ({ clientFeatures: [], async close() {} }));
  const dev = await WebAdbDevice.pickReceiver();
  t.mock.method(AdbNoneProtocolSpawner.prototype, "spawn", async () => proc);
  assert.deepEqual(await dev.exchange("fixture", input), Uint8Array.of(7));
  assert.deepEqual(chunks.map(c => c.length), [size, size, 7]);
  assert.ok(Buffer.concat(chunks).equals(input));
  assert.ok(released && killed);
  await dev.close();
});

test("an in-place WebADB reconnect cannot swap the goggles behind revealed settings", async (t) => {
  const opened: string[] = [];
  const usb = (serial: string) => ({ serial, raw: { vendorId: 1, serialNumber: serial }, async connect() { opened.push(serial); } });
  const a = usb("goggles-a"), b = usb("goggles-b"), aBack = usb("goggles-a");
  let granted = [a, b];
  const manager = { async getDevices() { return granted; } };
  const saved = Object.getOwnPropertyDescriptor(AdbDaemonWebUsbDeviceManager, "BROWSER")!;
  Object.defineProperty(AdbDaemonWebUsbDeviceManager, "BROWSER", { value: manager });
  t.after(() => Object.defineProperty(AdbDaemonWebUsbDeviceManager, "BROWSER", saved));
  t.mock.method(AdbDaemonTransport, "authenticate", async ({ serial }: { serial: string }) =>
    ({ serial, clientFeatures: [], async close() {} }));
  t.mock.method(WebAdbDevice.prototype, "sh", async function (this: WebAdbDevice, cmd: string) {
    const out = cmd.startsWith("getprop ro.product.device") ? "e3t_zv902\ne3t_zv902\n38460" :
      cmd.startsWith("getenforce") ? "Permissive" : cmd.includes("config get ")
      ? JSON.stringify({ ok: true, config: { ap_psk: `fixture-${this.adb.serial}` } }) : "";
    return { code: 0, out };
  });

  const dev = await WebAdbDevice.connect(false);
  const settings = new AdbGoggles(dev);
  assert.equal((await settings.getConfig("network")).ap_psk, "fixture-goggles-a");
  granted = [b, aBack];
  await dev.reconnect();
  assert.equal((await settings.getConfig("network")).ap_psk, "fixture-goggles-a");
  assert.deepEqual(opened, [a.serial, aBack.serial]);
  assert.equal(dev.usb, aBack.raw);
  assert.equal(dev.adb.serial, a.serial);
});

test("an ADB handshake that gets no answer is tried once more on a reset connection, then fails", async (t) => {
  const calls: string[] = [];
  const raw = {
    vendorId: 1, serialNumber: "goggles-a",
    async close() { calls.push("close"); },
    async clearHalt(dir: string) { calls.push(`clearHalt ${dir}`); },
  };
  const connection = { inEndpoint: { endpointNumber: 1 }, outEndpoint: { endpointNumber: 2 } };
  const device = { serial: "goggles-a", raw, async connect() { calls.push("connect"); return connection; } };
  const saved = Object.getOwnPropertyDescriptor(AdbDaemonWebUsbDeviceManager, "BROWSER")!;
  Object.defineProperty(AdbDaemonWebUsbDeviceManager, "BROWSER", { value: { async getDevices() { return [device]; } } });
  t.after(() => Object.defineProperty(AdbDaemonWebUsbDeviceManager, "BROWSER", saved));
  t.mock.method(WebAdbDevice.prototype, "sh", async (cmd: string) => ({ code: 0,
    out: cmd.startsWith("getprop ro.product.device") ? "e3t_zv902\ne3t_zv902\n38460" : cmd.startsWith("getenforce") ? "Permissive" : "" }));
  t.mock.timers.enable({ apis: ["setTimeout"] });

  let answers = [false, true];
  let asked = 0;
  t.mock.method(AdbDaemonTransport, "authenticate", () => {
    calls.push("CNXN");
    asked++;
    return answers.shift() ? Promise.resolve({ serial: "goggles-a", clientFeatures: [], async close() {} }) : new Promise(() => {});
  });
  const unanswered = async (n: number) => {
    while (asked < n) await new Promise((r) => setImmediate(r));
    t.mock.timers.tick(HANDSHAKE_MS);
  };

  const first = WebAdbDevice.connect(false);
  await unanswered(1);
  await first;
  assert.deepEqual(calls, ["connect", "CNXN", "close", "connect", "clearHalt in", "clearHalt out", "CNXN"]);

  answers = [false, false];
  asked = 0;
  calls.length = 0;
  const second = WebAdbDevice.connect(false);
  await unanswered(1);
  await unanswered(2);
  await assert.rejects(second, /did not answer/);
  assert.equal(calls.at(-1), "close");
});
