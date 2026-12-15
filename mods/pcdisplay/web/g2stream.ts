import { targets } from "#core/targets.ts";
import { select } from "./encoder.ts";

// Keep the encoder and the USB queue bounded. Dropping an encoded reference
// picture invalidates subsequent deltas until another keyframe is delivered.
export async function shareG2(send: (picture: Uint8Array) => Promise<void>, stop: (reason: string) => void,
  report: (fps: number, dropped: number) => void, signal: AbortSignal, pattern = false) {
  if (typeof VideoEncoder === "undefined") throw new Error("This browser does not support WebCodecs.");
  const width = 1280, height = 720, fps = 60;
  let media: MediaStream | undefined;
  let video: HTMLVideoElement | undefined;
  let encoder: VideoEncoder | undefined;
  let raf = 0;
  let videoCallback: number | undefined;
  const clean = () => {
    cancelAnimationFrame(raf);
    if (videoCallback !== undefined) video?.cancelVideoFrameCallback(videoCallback);
    if (encoder && encoder.state !== "closed") encoder.close();
    media?.getTracks().forEach(t => t.stop());
    if (video) video.srcObject = null;
  };
  signal.addEventListener("abort", clean, { once: true });
  try {
    if (!pattern) {
      // Display capture requires the original click, before any asynchronous probes.
      media = await navigator.mediaDevices.getDisplayMedia({ video: { frameRate: { max: fps } }, audio: false });
      signal.throwIfAborted();
      media.getVideoTracks()[0].onended = () => stop("");
      video = document.createElement("video");
      video.muted = true;
      video.srcObject = media;
      await video.play();
    }
    const { candidates } = await select({ width, height, fps, bitrate: 6e6, codec: "h264", accel: "auto" },
      async c => !!(await VideoEncoder.isConfigSupported(c)).supported);
    signal.throwIfAborted();
    if (!candidates.length) throw new Error("No H.264 encoder is available.");
    let ctx: OffscreenCanvasRenderingContext2D | undefined;
    // Keep the latest change pending while USB is busy, even if capture then goes idle.
    let fresh = true;
    if (video && typeof video.requestVideoFrameCallback === "function") {
      const changed = () => {
        fresh = true;
        videoCallback = video!.requestVideoFrameCallback(changed);
      };
      changed();
    }
    let frame = 0, busy = false, key = true, over = 0, dropped = 0, count = 0;
    let since = performance.now(), next = 0;
    const failed = (e: Error) => { if (!signal.aborted) stop(e.message); };
    encoder = new VideoEncoder({
      error: failed,
      output(chunk) {
        if (signal.aborted) return;
        if (!chunk.byteLength || chunk.byteLength > targets.zv900.virtualFlight.maxFrame || (key && chunk.type !== "key")) {
          key = true;
          fresh = true;
          busy = false;
          dropped++;
          if (++over >= 4) stop("Frames exceed the Goggles 2 limit. Share a smaller, simpler window.");
          return;
        }
        key = false;
        over = 0;
        const bytes = new Uint8Array(chunk.byteLength);
        chunk.copyTo(bytes);
        void send(bytes).then(() => { count++; busy = false; }, failed);
      },
    });
    encoder.configure(candidates[0].config);
    const tick = (time: number) => {
      if (signal.aborted) return;
      raf = requestAnimationFrame(tick);
      if (time - since >= 1000) {
        report(Math.round(1000 * count / (time - since)), dropped);
        count = 0;
        since = time;
      }
      if (time < next - 1 || busy || !fresh) return;
      if (video && (!video.videoWidth || !video.videoHeight)) return;
      next = Math.max(next + 1000 / fps, time);
      try {
        let source: HTMLVideoElement | OffscreenCanvas;
        if (video && video.videoWidth === width && video.videoHeight === height) {
          source = video;
        } else {
          ctx ??= new OffscreenCanvas(width, height).getContext("2d", { alpha: false })!;
          source = ctx.canvas;
          ctx.fillStyle = "#080e18";
          ctx.fillRect(0, 0, width, height);
          if (video) {
            const ratio = Math.min(width / video.videoWidth, height / video.videoHeight);
            const w = Math.round(video.videoWidth * ratio), h = Math.round(video.videoHeight * ratio);
            ctx.drawImage(video, (width - w) >> 1, (height - h) >> 1, w, h);
          } else {
            ctx.fillStyle = "#efc381";
            ctx.font = "bold 56px sans-serif";
            ctx.fillText("TWGlass", 72, 110);
            ctx.fillRect(72 + (time * 0.3 % 1100), 178, 36, 420);
            ctx.fillStyle = "#fff";
            ctx.font = "32px monospace";
            ctx.fillText("Goggles 2   /   " + Math.round(time) + " ms", 72, 668);
          }
        }
        const picture = new VideoFrame(source, { timestamp: Math.round(time * 1000) });
        fresh = videoCallback === undefined;
        busy = true;
        try { encoder!.encode(picture, { keyFrame: frame++ % (2 * fps) === 0 || key }); }
        finally { picture.close(); }
      } catch (e) { failed(e as Error); }
    };
    raf = requestAnimationFrame(tick);
  } catch (e) { clean(); throw e; }
}
