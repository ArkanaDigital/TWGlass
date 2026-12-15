import assert from "node:assert/strict";
import { test, type TestContext } from "node:test";
import { setImmediate } from "node:timers/promises";
import { USB_CLASS, USB_PROTOCOL, USB_SUBCLASS, type ControlLink } from "#core/link.ts";
import { startStream, W, H } from "../web/stream.ts";

function desktop(t: TestContext) {
  const encoded: number[] = [], closed: number[] = [], sent: number[] = [];
  let ended = false, released = false;
  let feed!: ReadableStreamDefaultController, release!: () => void;
  const track = { getSettings: () => ({}), stop() { ended = true; }, addEventListener() {} };
  const media = { getTracks: () => [track], getVideoTracks: () => [track] };
  const browser = {
    navigator: { mediaDevices: { getDisplayMedia: async () => media } },
    window: { VideoEncoder: true, MediaStreamTrackProcessor: class {
      readable = new ReadableStream({ start(c) { feed = c; } });
    } },
    OffscreenCanvas: class { getContext() { return { fillRect() {} }; } },
    VideoFrame: class { timestamp = 0; close() {} },
    VideoEncoder: class {
      static async isConfigSupported() { return { supported: true }; }
      encodeQueueSize = 0;
      output: EncodedVideoChunkOutputCallback;
      constructor(opts: VideoEncoderInit) { this.output = opts.output; }
      configure() {}
      close() {}
      encode({ timestamp }: VideoFrame) {
        if (timestamp) encoded.push(timestamp); // zero is the encoder probe
        this.output({ type: "key", timestamp, duration: null, byteLength: 1,
          copyTo(dst) { assert.ok(dst instanceof Uint8Array); dst[0] = timestamp; } });
      }
    },
  };
  for (const [name, value] of Object.entries(browser)) {
    const prev = Object.getOwnPropertyDescriptor(globalThis, name);
    Object.defineProperty(globalThis, name, { value, configurable: true });
    t.after(() => {
      if (prev) Object.defineProperty(globalThis, name, prev);
      else Reflect.deleteProperty(globalThis, name);
    });
  }
  const replies = ["00000005da03020804", "000000060a0131920400"]; // Info, Configure READY
  const usb = {
    opened: true,
    configuration: { interfaces: [{ interfaceNumber: 1, alternates: [{
      interfaceClass: USB_CLASS, interfaceSubclass: USB_SUBCLASS, interfaceProtocol: USB_PROTOCOL.video,
      endpoints: ["in", "out"].map(direction => ({ direction, type: "bulk", endpointNumber: 2 })),
    }] }] },
    claimInterface: async () => {},
    releaseInterface: async () => { released = true; },
    async transferIn() {
      const hex = replies.shift();
      if (!hex) return new Promise(() => {});
      return { status: "ok", data: new DataView(Uint8Array.from(Buffer.from(hex, "hex")).buffer) };
    },
    async transferOut(_: number, data: Uint8Array) {
      if (data[4] === 0x92) {
        sent.push(data.at(-1)!);
        if (sent.length === 1) await new Promise<void>(done => { release = done; });
      }
      return { status: "ok", bytesWritten: data.length };
    },
  } as unknown as USBDevice;
  const control = { launch: async () => ({ pid: 1 }) } as unknown as ControlLink;
  return {
    start: () => startStream({ usb, control, fps: 60, bitrate: 20e6, accel: "hardware", codec: "h264" }),
    frame: (timestamp: number) => feed.enqueue({ timestamp, displayWidth: W, displayHeight: H, close() { closed.push(timestamp); } }),
    usb, sent, encoded, closed, resume: () => release(), finished: () => ended && released,
  };
}

test("G3 keeps the latest screen change under USB backpressure without losing encoded pictures", async t => {
  const d = desktop(t);
  const session = await d.start();
  t.after(() => session.stop());
  for (let i = 1; i <= 8; i++) d.frame(i);
  await setImmediate();
  assert.deepEqual(d.encoded, [1, 2]);
  assert.deepEqual(d.sent, [1]);
  d.resume();
  await setImmediate();
  assert.deepEqual(d.sent, [1, 2, 8]);
  assert.deepEqual(d.closed, [1, 2, 3, 4, 5, 6, 7, 8]);
  await session.stop();
  assert.ok(d.finished());
});

test("G3 releases capture and USB if the bridge disconnects before Info", async t => {
  const d = desktop(t);
  d.usb.transferIn = async () => { throw new Error("disconnected"); };
  await assert.rejects(d.start(), /USB connection ended/);
  assert.ok(d.finished());
});
