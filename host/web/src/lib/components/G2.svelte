<script lang="ts">
  import { onDestroy } from "svelte";
  import { device } from "#core/contract.ts";
  import { connectFlight } from "#mods/pcdisplay/web/virtualflight.ts";
  import { shareG2 } from "#mods/pcdisplay/web/g2stream.ts";

  let link = $state.raw<Awaited<ReturnType<typeof connectFlight>>>();
  let capture = $state.raw<AbortController>();
  let busy = $state(false), error = $state(""), status = $state("");
  let ended = false;

  function stop(reason = "") {
    capture?.abort();
    capture = undefined;
    status = "";
    error = reason;
  }
  function disconnect(reason = "") {
    stop(reason);
    void link?.close();
    link = undefined;
  }
  onDestroy(() => { ended = true; disconnect(); });

  async function connect() {
    busy = true;
    error = "";
    try {
      const usb = await navigator.usb.requestDevice({ filters: [{ vendorId: device.usb.vid, productId: device.usb.pid }] });
      if (ended) return;
      const session = await connectFlight(usb, disconnect);
      if (ended) await session.close();
      else link = session;
    } catch (e) { error = (e as Error).message; }
    finally { busy = false; }
  }

  async function start(pattern: boolean) {
    if (!link) return;
    error = "";
    status = "Starting video…";
    const current = capture = new AbortController();
    try {
      await shareG2(link.send, reason => { if (capture === current) stop(reason); },
        (fps, dropped) => { status = `${fps} fps sent · ${dropped} skipped`; }, current.signal, pattern);
    } catch (e) { if (capture === current) stop((e as Error).message); }
  }
</script>

<div class="stack">
  <span class="eyebrow">Experimental · USB · 720p</span>
  <h2>PC Display</h2>
  {#if link}
    <p role="status">{status || "Goggles 2 connected. Check that the moving bar is visible before sharing your screen."}</p>
    <div class="row">
      {#if capture}
        <button class="primary" onclick={() => stop()}>Stop video</button>
      {:else}
        <button onclick={() => start(true)}>Test picture</button>
        <button class="primary" onclick={() => start(false)}>Share screen</button>
      {/if}
      <button onclick={() => disconnect()}>Disconnect</button>
    </div>
    <p class="small muted">Keep this tab visible. The counter measures USB delivery. Check the picture in your goggles.</p>
  {:else}
    <p>Open <strong>More → DJI Virtual Flight</strong> on Goggles 2. Connect to your computer with a USB data cable. On Mac, use USB-A to USB-C.</p>
    <div><button class="primary big" disabled={busy} onclick={connect}>{busy ? "Checking Virtual Flight…" : "Connect display"}</button></div>
    <p class="small muted">Video only. Uses stock firmware and installs no mods. Use a desktop browser with WebUSB and H.264 encoding.</p>
  {/if}
  {#if error}<p class="note bad" role="alert">{error}</p>{/if}
</div>
