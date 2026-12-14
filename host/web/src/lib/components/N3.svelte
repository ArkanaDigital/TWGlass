<script lang="ts">
  import { onDestroy } from "svelte";
  import { WebAdbDevice } from "#web/webadb.ts";
  import { targets } from "#core/targets.ts";
  import { device } from "#core/contract.ts";
  import { stockIdentity } from "#core/usb.ts";
  import { antennas, channels, connectReceiver, modes, type Receiver, type Reception } from "#mods/analog/web/n3.ts";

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

  async function run(action: "check" | "connect" | "apply" | "capture") {
    error = message = "";
    busy = true;
    try {
      if (action === "check") {
        const usb = await navigator.usb.requestDevice({ filters: [{ vendorId: device.usb.vid }] });
        if (ended) return;
        const { model, version } = await stockIdentity(usb);
        if (model !== "zv300") throw new Error("Goggles N3 could not be verified. Check the selected device.");
        message = version === targets.zv300.firmware
          ? `Goggles N3 · ${version}. Firmware matches. A running receiver is still required.`
          : `Goggles N3 · ${version ?? "unknown firmware"}. This firmware is unverified.`;
      } else if (action === "connect") {
        const dev = await WebAdbDevice.pickReceiver();
        if (ended) { await dev.close(); return; }
        receiver = dev;
        const active = await connectReceiver(dev);
        if (ended) return;
        controller = active;
        reading = active.initial;
        channel = channels.find(c => c.mhz === reading?.mhz)?.name ?? "";
        timer = setTimeout(refresh, 1200);
      } else if (action === "apply") {
        captured = false;
        const next = await controller!.tune(channel, standard, antenna);
        if (!ended && controller) {
          reading = next;
          message = `Receiver reports ${next.mhz} MHz. Standard and antenna requested.`;
        }
      } else {
        const frame = await controller!.snapshot();
        if (ended || !controller || !picture) return;
        picture.width = frame.width;
        picture.height = frame.height;
        const ctx = picture.getContext("2d")!;
        const image = ctx.createImageData(frame.width, frame.height);
        image.data.set(frame.rgba);
        ctx.putImageData(image, 0, 0);
        captured = true;
      }
    } catch (e) {
      if (action === "connect") disconnect();
      error = (e as Error).message;
    } finally { busy = false; }
  }
</script>

<div class="stack">
  <span class="eyebrow">Experimental · {targets.zv300.firmware}</span>
  <h2>Internal analog receiver</h2>
  {#if controller && reading}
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
    {#if message}<p role="status">{message}</p>{/if}
    <canvas hidden={!captured} bind:this={picture} aria-label="Last analog snapshot"></canvas>
  {:else}
    <p>Connect to a running OpenN3Display analog session over authorized USB debugging. TWGlass can tune the internal receiver and capture a frame.</p>
    <p class="small muted">Requires build {targets.zv300.incremental} and an active SHM3 receiver. Stock N3 firmware alone cannot provide this session. Nothing is installed.</p>
    <div class="row">
      <button class="primary" disabled={busy} onclick={() => run("connect")}>Connect receiver</button>
      <button disabled={busy} onclick={() => run("check")}>Check stock firmware</button>
    </div>
    {#if message || busy}<p role="status">{busy ? "Checking goggles…" : message}</p>{/if}
  {/if}
  {#if error}<p class="note bad" role="alert">{error}</p>{/if}
</div>

<style>
  .fields { display: flex; flex-wrap: wrap; gap: 12px; }
  label { display: grid; font-size: 13px; gap: 6px; flex: 1 0 auto; }
  select { background: var(--surface-2); color: var(--ink); border: 1px solid var(--line); border-radius: 8px; padding: 10px; }
  canvas { width: 100%; height: auto; aspect-ratio: 4/3; border-radius: var(--r-sm); }
</style>
