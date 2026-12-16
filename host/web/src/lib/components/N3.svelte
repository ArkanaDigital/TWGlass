<script lang="ts">
  import { onDestroy } from "svelte";
  import { asset } from "$app/paths";
  import { WebAdbDevice } from "#web/webadb.ts";
  import { targets } from "#core/targets.ts";
  import { device } from "#core/contract.ts";
  import { stockIdentity, enableAdb } from "#core/usb.ts";
  import { antennas, channels, connectReceiver, firmwareVersions, modes, type Receiver, type Reception } from "#mods/analog/web/n3.ts";
  import { n3Decoder } from "#mods/analog/web/n3install.ts";
  import { recording } from "#mods/analog/web/decoder.ts";
  import Icon from "./Icon.svelte";

  const sha = import.meta.env.VITE_TG_N3_SHA256;
  const { captureMs, rate, apRate, timeoutMs } = targets.zv300.analog.decoder;
  let decoder = $state.raw<ReturnType<typeof n3Decoder>>();
  let installed = $state(false);
  let firmware = $state<string | null>(null);
  let input = $state("");
  const canPreview = $derived(input === "READY" || input === "SHARED");
  let preview = $state.raw<AbortController>();
  let receiver: Receiver | undefined;
  let controller = $state.raw<Awaited<ReturnType<typeof connectReceiver>>>();
  let reading = $state.raw<Reception>();
  let channel = $state("");
  let standard = $state<keyof typeof modes>("Auto");
  let antenna = $state<keyof typeof antennas>("Auto");
  let busy = $state(false), error = $state(""), message = $state("");
  let picture = $state<HTMLCanvasElement>();
  let captured = $state(false);
  let timer: ReturnType<typeof setTimeout>;
  let ended = false;

  export function locked() { return busy || !!decoder || !!controller; }

  function disconnect() {
    clearTimeout(timer);
    preview?.abort();
    input = "";
    void receiver?.close();
    receiver = controller = reading = undefined;
    decoder = undefined;
    installed = false;
    firmware = null;
    captured = false;
    error = "";
    message = "";
  }
  onDestroy(() => { ended = true; disconnect(); });

  async function refresh() {
    const active = controller;
    if (!active) return;
    try {
      if (!busy) {
        const next = await active.status();
        if (active !== controller) return;
        if (next.mode !== 1 || next.sequence === reading?.sequence) throw new Error("Analog feed stopped. Reconnect when the receiver is running.");
        if (!busy) reading = next;
      }
    } catch (e) {
      if (active === controller) { disconnect(); error = (e as Error).message; }
      return;
    }
    if (controller === active) timer = setTimeout(refresh, 1200);
  }

  function show(frame: { width: number; height: number } & ({ rgba: Uint8ClampedArray } | { nv12: Uint8Array })) {
    if (ended || !picture) return;
    if (picture.width !== frame.width) picture.width = frame.width;
    if (picture.height !== frame.height) picture.height = frame.height;
    const ctx = picture.getContext("2d")!;
    if ("nv12" in frame) {
      const video = new VideoFrame(frame.nv12, {
        format: "NV12", codedWidth: frame.width, codedHeight: frame.height,
        timestamp: Math.round(performance.now() * 1000),
        colorSpace: { matrix: "smpte170m", fullRange: false },
      });
      try { ctx.drawImage(video, 0, 0); } finally { video.close(); }
    } else {
      const image = ctx.createImageData(frame.width, frame.height);
      image.data.set(frame.rgba);
      ctx.putImageData(image, 0, 0);
    }
    captured = true;
  }

  async function watch() {
    if (busy || !decoder || !canPreview) return;
    const session = new AbortController();
    preview = session;
    busy = true;
    captured = false;
    error = "";
    message = "Waiting for the first field…";
    const expire = () => {
      captured = false;
      error = "No new fields. Check USB and the radio input.";
      session.abort();
    };
    let deadline = setTimeout(expire, timeoutMs);
    try {
      for await (const frame of decoder.preview(session.signal, input === "SHARED")) {
        if (session.signal.aborted || ended) break;
        clearTimeout(deadline);
        deadline = setTimeout(expire, timeoutMs);
        if (frame) show(frame);
        else captured = false;
        message = frame ? `${frame.standard} · USB preview` : "No video sync. Waiting for signal…";
      }
    } catch (e) {
      if (!session.signal.aborted) error = (e as Error).message;
    } finally {
      clearTimeout(deadline);
      preview = undefined;
      captured = busy = false;
      message = "";
    }
  }

  async function run(action: "check" | "enable" | "connect" | "apply" | "capture" | "decoder" | "install" | "test" | "recording" | "remove", file?: File) {
    if (busy) return;
    error = message = "";
    busy = true;
    captured = false;
    try {
      if (action === "check") {
        const usb = await navigator.usb.requestDevice({ filters: [{ vendorId: device.usb.vid }] });
        if (ended) return;
        const { model, version } = await stockIdentity(usb);
        if (model !== "zv300") throw new Error("Goggles N3 could not be verified. Check the selected device.");
        const versions = firmwareVersions(version ?? "");
        message = versions.length === 1 && versions[0] === targets.zv300.firmware
          ? `Goggles N3 · ${versions[0]}. Firmware matches. USB debugging and radio access were not tested.`
          : "Goggles N3 · This firmware is unverified.";
      } else if (action === "enable") {
        const usb = await navigator.usb.requestDevice({ filters: [{ vendorId: device.usb.vid }] });
        if (ended) return;
        const r = await enableAdb(navigator.usb, {
          log: (s) => { if (!ended) message = s; },
          pick: async () => usb,
          installerOnly: false,
          confirmFirmware: async (fw) => {
            if (fw.version === targets.zv300.firmware) return true;
            throw new Error(`Firmware ${fw.version ?? "unknown"} is not the tested ${targets.zv300.firmware}; USB was not changed.`);
          },
        });
        if (ended) return;
        message = r.alreadyEnabled
          ? "USB debugging is already on. Choose Connect N3."
          : "USB debugging enabled for this session; it ends at power-off. Choose Connect N3.";
      } else if (action === "decoder" || action === "connect") {
        if (action === "decoder" && typeof VideoFrame === "undefined")
          throw new Error("This browser needs WebCodecs to display N3 video. Use a recent Chrome or Edge.");
        const dev = await WebAdbDevice.pickReceiver();
        if (ended) { await dev.close(); return; }
        receiver = dev;
        if (action === "decoder") {
          const local = n3Decoder(dev, sha);
          const status = await local.status();
          installed = status.installed;
          firmware = status.firmware;
          input = await local.input(installed);
          if (!ended) decoder = local;
          return;
        }
        const active = await connectReceiver(dev);
        if (ended) return;
        controller = active;
        reading = active.initial;
        channel = channels.find(c => c.mhz === reading?.mhz)?.name ?? "";
        timer = setTimeout(refresh, 1200);
      } else if (action === "install" || action === "test") {
        const local = decoder!;
        if (action === "install") {
          const response = await fetch((asset as (p: string) => string)("bundle/n3-decoder"));
          if (!response.ok) throw new Error("N3 decoder unavailable. Reload this site.");
          const binary = new Uint8Array(await response.arrayBuffer());
          if (ended || local !== decoder) return;
          const frame = await local.install(binary);
          installed = true;
          show(frame);
        } else show(await local.test());
        input = await local.input(true);
        message = "NTSC and PAL tests passed. Showing the synthetic PAL field.";
      } else if (action === "remove") {
        await decoder!.remove();
        installed = false;
        input = await decoder!.input(false);
        message = "Decoder removed.";
      } else if (action === "recording") {
        if (!file) return;
        const { format, input } = await recording(file, file.name.toLowerCase().split(".").pop());
        if (ended || !decoder) return;
        const frame = await decoder.decode(format, input);
        show(frame);
        message = `${frame.standard} field from your recording · ${frame.width} × ${frame.height}`;
      } else if (action === "apply") {
        const next = await controller!.tune(channel, standard, antenna);
        if (!ended && controller) {
          reading = next;
          message = `Receiver reports ${next.mhz} MHz. Standard and antenna requested.`;
        }
      } else {
        show(await controller!.snapshot());
      }
    } catch (e) {
      if (action === "connect" || action === "decoder") disconnect();
      error = (e as Error).message;
    } finally { busy = false; }
  }
</script>

  {#if decoder}
    <div>
      <strong>TWGlass decoder · {installed ? "Installed" : "Not installed"}</strong>
      <p class="small muted">USB connected · Build {targets.zv300.incremental} · {firmware ? `Firmware ${firmware}` : "Firmware version unavailable"}</p>
    </div>
    {#if input === "READY"}
      <p>Compatible SDR input. Preview the current channel in this browser at up to {1000 / captureMs} fields/s. Bench use only.</p>
    {:else if input === "SHARED"}
      <p>Live SHM3 video detected. Read-only USB preview at up to {1000 / captureMs} fields/s. Bench use only.</p>
    {:else if input === "SHARED_CANDIDATE"}
      <p>Shared video file found. Install the decoder to check for live frames.</p>
    {:else if input === "CANDIDATE"}
      <p>SDR input found. Install the decoder to check its format and sample rate.</p>
    {:else}
      <p class="note">{input === "RATE" ? `Input must already run at ${rate / 1e6} MS/s.` : input === "FORMAT" ? "Unsupported sample format or buffer size." : input === "UNSUPPORTED" ? "Incompatible SDR interface." : "No accessible SDR input or active shared video."} Only recordings and synthetic tests are available. Leave the aircraft off.</p>
    {/if}
    {#if installed && !preview}
      <p class="small muted">Decode {captureMs} ms on the goggles. Use {rate / 1e6} MS/s for raw recordings. BBD1 also supports {apRate / 1e6} MS/s.</p>
      <label>Recording (.bbd, .cs16 or .phase8)
        <input type="file" disabled={busy} accept=".bbd,.cs16,.phase8" onchange={(e) => {
          const f = e.currentTarget.files?.[0];
          e.currentTarget.value = "";
          if (f) void run("recording", f);
        }} />
      </label>
    {:else if !installed}
      <p class="small muted">Install in temporary storage and run synthetic NTSC and PAL tests. Keep USB connected. You can remove this copy here.</p>
    {/if}
    <div class="row">
      {#if preview}
        <button class="primary" onclick={() => preview?.abort()}>Stop preview</button>
      {:else if installed}
        {#if canPreview}
          <button class="primary" disabled={busy} onclick={watch}>Start preview</button>
        {/if}
        <button disabled={busy} onclick={() => run("test")}>Test decoder</button>
        <button disabled={busy} onclick={() => run("remove")}>Remove decoder</button>
      {:else}
        <button class="primary" disabled={busy} onclick={() => run("install")}>Install &amp; test decoder</button>
      {/if}
      {#if !preview}<button disabled={busy} onclick={disconnect}>Disconnect</button>{/if}
    </div>
  {:else if controller && reading}
    <div class="row" role="status">
      <strong>Internal receiver</strong>
      <strong>{reading.mhz} MHz</strong>
      <span>{reading.db} dB</span><span>Sync {reading.sync}%</span>
      <span>{reading.standard ?? "No picture"}</span>
    </div>
    <div class="fields">
      <label>Channel
        <select bind:value={channel} disabled={busy}>
          <option value="" disabled>Select</option>
          {#each channels as c}<option value={c.name}>{c.name} · {c.mhz} MHz</option>{/each}
        </select>
      </label>
      <label>Standard
        <select bind:value={standard} disabled={busy}>
          {#each Object.keys(modes) as m}<option>{m}</option>{/each}
        </select>
      </label>
      <label>Antenna
        <select bind:value={antenna} disabled={busy}>
          {#each Object.keys(antennas) as a}<option>{a}</option>{/each}
        </select>
      </label>
    </div>
    <p class="small muted">Apply sends all three settings and may interrupt video. Keep the aircraft disarmed. Use the goggles to return to DJI.</p>
    <div class="row">
      <button class="primary" disabled={busy || !channel} onclick={() => run("apply")}>Apply</button>
      <button disabled={busy || !reading.picture} onclick={() => run("capture")}>Snapshot</button>
      <button disabled={busy} onclick={disconnect}>Disconnect</button>
    </div>
  {:else}
    {#if sha}
      <ol class="how">
        <li>Switch on the goggles and connect a USB data cable.</li>
        <li>Check build {targets.zv300.incremental} and authorize USB debugging.</li>
        <li>Choose <strong>Connect N3</strong> to check the radio input for a browser preview. Bench use only.</li>
      </ol>
      <button class="primary big" disabled={busy} onclick={() => run("decoder")}><Icon name="plug" /> Connect N3</button>
    {:else}
      <p class="note info">This site was built without the standalone N3 decoder. You can still check the firmware or connect an existing receiver.</p>
    {/if}
    <div class="help">
      <details>
        <summary>Firmware and USB debugging</summary>
        <p class="small muted">The firmware check only reads the model and version. USB debugging enables root ADB until power-off and leaves the card unchanged.</p>
        <div class="row">
          <button disabled={busy} onclick={() => run("check")}>Check stock firmware</button>
          <button disabled={busy} onclick={() => run("enable")}>Enable USB debugging</button>
        </div>
      </details>
      <details>
        <summary>What can I preview?</summary>
        <p class="small muted">Bench use only. Live browser preview needs a configured V4L2 SDR input or a running SHM3 video source such as analog-n3. The decoder cannot tune the radio or show video in the goggles.</p>
      </details>
      <details>
        <summary>Already running OpenN3Display?</summary>
        <p class="small muted">Use its receiver to tune channels and take snapshots.</p>
        <button disabled={busy} onclick={() => run("connect")}>Connect receiver</button>
      </details>
    </div>
  {/if}
  {#if message || busy}<p role="status">{busy && !preview ? (decoder ? "Working with the decoder…" : "Checking goggles…") : message}</p>{/if}
  {#if error}<p class="note bad" role="alert">{error}</p>{/if}
  <canvas hidden={!captured} bind:this={picture} aria-label={preview ? "Analog USB preview" : "Last analog snapshot"}></canvas>

<style>
  .fields { display: flex; flex-wrap: wrap; gap: 12px; }
  label { display: grid; font-size: 13px; gap: 6px; flex: 1 0 auto; }
  input { width: 100%; min-width: 0; }
  select { background: var(--surface-2); color: var(--ink); border: 1px solid var(--line); border-radius: 8px; padding: 10px; }
  canvas { width: 100%; height: auto; aspect-ratio: 4/3; border-radius: var(--r-sm); }
</style>
