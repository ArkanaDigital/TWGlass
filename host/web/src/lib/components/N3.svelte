<script lang="ts">
  import { onDestroy } from "svelte";
  import { asset } from "$app/paths";
  import { WebAdbDevice } from "#web/webadb.ts";
  import { targets } from "#core/targets.ts";
  import { device } from "#core/contract.ts";
  import { stockIdentity } from "#core/usb.ts";
  import { antennas, channels, connectReceiver, modes, type Receiver, type Reception } from "#mods/analog/web/n3.ts";
  import { n3Decoder } from "#mods/analog/web/n3install.ts";
  import { sampleBytes } from "#mods/analog/web/decoder.ts";

  const sha = import.meta.env.VITE_TG_N3_SHA256;
  const { captureMs, rate } = targets.zv300.analog.decoder;
  let decoder = $state.raw<ReturnType<typeof n3Decoder>>();
  let installed = $state(false);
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

  function disconnect() {
    clearTimeout(timer);
    void receiver?.close();
    receiver = controller = reading = undefined;
    decoder = undefined;
    installed = false;
    captured = false;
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

  function show(frame: { width: number; height: number; rgba: Uint8ClampedArray }) {
    if (ended || !picture) return;
    picture.width = frame.width;
    picture.height = frame.height;
    const ctx = picture.getContext("2d")!;
    const image = ctx.createImageData(frame.width, frame.height);
    image.data.set(frame.rgba);
    ctx.putImageData(image, 0, 0);
    captured = true;
  }

  async function run(action: "check" | "connect" | "apply" | "capture" | "decoder" | "install" | "test" | "recording" | "remove", file?: File) {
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
        message = version === targets.zv300.firmware
          ? `Goggles N3 · ${version}. Firmware matches. USB debugging and radio access were not tested.`
          : `Goggles N3 · ${version ?? "unknown firmware"}. This firmware is unverified.`;
      } else if (action === "decoder" || action === "connect") {
        const dev = await WebAdbDevice.pickReceiver();
        if (ended) { await dev.close(); return; }
        receiver = dev;
        if (action === "decoder") {
          const local = n3Decoder(dev, sha);
          installed = await local.present();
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
          show(await local.install(binary));
          installed = true;
        } else show(await local.test());
        message = "NTSC and PAL tests passed. Showing the synthetic PAL field.";
      } else if (action === "remove") {
        await decoder!.remove();
        installed = false;
        message = "Decoder removed.";
      } else if (action === "recording") {
        const format = file?.name.toLowerCase().split(".").pop();
        if (!file || (format !== "cs16" && format !== "phase8")) throw new Error("Select a .cs16 or .phase8 recording.");
        const size = sampleBytes(format);
        if (file.size < size) throw new Error(`Recording must be at least ${captureMs} ms long.`);
        const input = new Uint8Array(await file.slice(0, size).arrayBuffer());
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

<div class="stack">
  <span class="eyebrow">Experimental · {targets.zv300.firmware}</span>
  <h2>{controller ? "Internal analog receiver" : "Analog FPV"}</h2>
  {#if decoder}
    <strong>TWGlass decoder · {installed ? "Installed" : "Ready to install"}</strong>
    {#if installed}
      <p class="small muted">Decode the first {captureMs} ms of a {rate / 1e6} MS/s recording on the goggles. The picture appears here. No live radio or in-goggles display.</p>
      <label>Raw recording (.cs16 or .phase8)
        <input type="file" disabled={busy} accept=".cs16,.phase8" onchange={(e) => {
          const f = e.currentTarget.files?.[0];
          e.currentTarget.value = "";
          if (f) void run("recording", f);
        }} />
      </label>
    {:else}
      <p>Install the decoder in temporary storage and test it with synthetic NTSC and PAL signals. It stays there after disconnect. You can remove it here.</p>
      <p class="small muted">No live radio, goggles display or autostart. Leave USB connected until the test ends.</p>
    {/if}
    <div class="row">
      {#if installed}
        <button class="primary" disabled={busy} onclick={() => run("test")}>Test decoder</button>
        <button disabled={busy} onclick={() => run("remove")}>Remove decoder</button>
      {:else}
        <button class="primary" disabled={busy} onclick={() => run("install")}>Install &amp; test decoder</button>
      {/if}
      <button disabled={busy} onclick={disconnect}>Disconnect</button>
    </div>
  {:else if controller && reading}
    <div class="row" role="status">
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
      <p>Install the TWGlass decoder for NTSC and PAL recordings. Requires authorized USB debugging on build {targets.zv300.incremental}.</p>
      <p class="small muted">Bench test only. The decoder cannot start live analog on stock goggles.</p>
    {:else}
      <p>This site was built without the standalone N3 decoder.</p>
    {/if}
    <div class="row">
      {#if sha}<button class="primary" disabled={busy} onclick={() => run("decoder")}>Connect decoder</button>{/if}
      <button disabled={busy} onclick={() => run("check")}>Check stock firmware</button>
    </div>
    <p class="small muted">Already running OpenN3Display? Connect to its live receiver to tune channels and take snapshots.</p>
    <div><button disabled={busy} onclick={() => run("connect")}>Connect receiver</button></div>
  {/if}
  {#if message || busy}<p role="status">{busy ? (decoder ? "Working with the decoder…" : "Checking goggles…") : message}</p>{/if}
  {#if error}<p class="note bad" role="alert">{error}</p>{/if}
  <canvas hidden={!captured} bind:this={picture} aria-label="Last analog snapshot"></canvas>
</div>

<style>
  .fields { display: flex; flex-wrap: wrap; gap: 12px; }
  label { display: grid; font-size: 13px; gap: 6px; flex: 1 0 auto; }
  input { width: 100%; min-width: 0; }
  select { background: var(--surface-2); color: var(--ink); border: 1px solid var(--line); border-radius: 8px; padding: 10px; }
  canvas { width: 100%; height: auto; aspect-ratio: 4/3; border-radius: var(--r-sm); }
</style>
