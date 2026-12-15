import assert from "node:assert/strict";
import { test } from "node:test";
import { shareG2 } from "../web/g2stream.ts";

test("G2 sends each screen change once and keeps the last one while USB is busy", async t => {
  let tick!: FrameRequestCallback, update!: () => void, release!: () => void;
  let cancelled = false, stopped = false;
  const track = { stop() { stopped = true; } };
  const media = { getTracks: () => [track], getVideoTracks: () => [track] };
  const video = {
    videoWidth: 1280, videoHeight: 720, async play() {},
    requestVideoFrameCallback(cb: () => void) { update = cb; return 1; },
    cancelVideoFrameCallback() { cancelled = true; },
  };
  const sources: unknown[] = [], draws: number[][] = [], keys: boolean[] = [];
  const browser = {
    navigator: { mediaDevices: { getDisplayMedia: async () => media } },
    document: { createElement: () => video },
    requestAnimationFrame(cb: FrameRequestCallback) { tick = cb; return 1; },
    cancelAnimationFrame() {},
    OffscreenCanvas: class {
      getContext() {
        return { canvas: this, fillRect() {}, drawImage(_: unknown, ...rect: number[]) { draws.push(rect); } };
      }
    },
    VideoFrame: class {
      constructor(source: unknown) { sources.push(source); }
      close() {}
    },
    VideoEncoder: class {
      static async isConfigSupported() { return { supported: true }; }
      output: EncodedVideoChunkOutputCallback;
      constructor(init: VideoEncoderInit) { this.output = init.output; }
      configure() {}
      encode(_: unknown, opts: { keyFrame: boolean }) {
        keys.push(opts.keyFrame);
        // Reject the first picture. A static screen still needs a keyframe retry.
        this.output({ type: "key", timestamp: 0, duration: null, byteLength: keys.length === 1 ? 0 : 1, copyTo() {} });
      }
      close() {}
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
  const session = new AbortController();
  await shareG2(() => new Promise<void>(done => { release = done; }), assert.fail, () => {}, session.signal);
  tick(0);
  tick(20);
  assert.deepEqual(keys, [true, true]);
  assert.ok(sources.every(s => s === video));
  video.videoWidth = 960;
  update();
  tick(40);
  assert.equal(sources.length, 2);
  release();
  await Promise.resolve();
  tick(60);
  assert.deepEqual(draws, [[160, 0, 960, 720]]);
  release();
  await Promise.resolve();
  tick(80);
  assert.deepEqual(keys, [true, true, false]);
  session.abort();
  assert.ok(cancelled && stopped);
});
