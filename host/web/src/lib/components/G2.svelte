<script lang="ts">
  import { onDestroy } from "svelte";
  import G2Analog from "./G2Analog.svelte";
  import { device } from "#core/contract.ts";
  import { targets } from "#core/targets.ts";
  import { enableAdb } from "#core/usb.ts";
  import { WebAdbDevice } from "#web/webadb.ts";
  import { connectFlight } from "#mods/pcdisplay/web/virtualflight.ts";
  import { shareG2 } from "#mods/pcdisplay/web/g2stream.ts";
  import { VERSION } from "#web/site.ts";
  import { standaloneSession } from "#web/connection.svelte.ts";
  import DeviceStatus from "./DeviceStatus.svelte";
  import ModHeader from "./ModHeader.svelte";
  import Icon from "./Icon.svelte";

  const marker = targets.zv900.root.marker;
  const receiverSha = import.meta.env.VITE_TG_G2_SHA256;
  const manifestSha = import.meta.env.VITE_TG_G2_MANIFEST_SHA256;
  const hasConsole = !!(receiverSha && manifestSha);
  let twglass = $state(hasConsole);
  let session = $state<{ status(): { connected: boolean; busy: boolean; running: boolean } }>();
  const receiver = $derived(session?.status());
  let link = $state.raw<Awaited<ReturnType<typeof connectFlight>>>();
  let capture = $state.raw<AbortController>();
  let busy = $state(false), error = $state(""), status = $state("");
  let rootArm = $state(false), rootBusy = $state(false), rootMsg = $state(""), rootError = $state("");
  let ended = false;

  const working = $derived(busy || rootBusy || !!capture || !!receiver?.busy);
  export function connected() { return !!link || !!receiver?.connected; }
  export function locked() { return working || connected(); }

  $effect(() => {
    standaloneSession.connected = connected();
    standaloneSession.busy = working;
    standaloneSession.running = !!receiver?.running;
  });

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
  onDestroy(() => {
    ended = true;
    disconnect();
    standaloneSession.connected = standaloneSession.running = standaloneSession.busy = false;
  });

  async function connect() {
    busy = true;
    rootArm = false;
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
    status = "";
    const current = capture = new AbortController();
    try {
      await shareG2(link.send, reason => { if (capture === current) stop(reason); },
        (fps, dropped) => { status = `${fps} fps sent · ${dropped} skipped`; }, current.signal, pattern);
    } catch (e) { if (capture === current) stop((e as Error).message); }
  }

  async function enableRootAdb() {
    rootBusy = true; rootError = ""; rootMsg = "";
    try {
      const usb = await navigator.usb.requestDevice({ filters: [{ vendorId: device.usb.vid }] });
      if (ended) return;
      const r = await enableAdb(navigator.usb, {
        log: (s) => { if (!ended) rootMsg = s; },
        pick: async () => usb,
        installerOnly: false,
        confirmFirmware: async (fw) => {
          if (fw.version === "V01.05") return true;
          throw new Error(`Firmware ${fw.version} is not the one this procedure is reported on (V01.05); nothing was written.`);
        },
      });
      if (ended) return;
      rootArm = false;
      rootMsg = r.alreadyEnabled ? "ADB is already on." : "Marker written. Power-cycle the goggles; they start with ADB.";
    } catch (e) { if (!ended) rootError = (e as Error).message; }
    finally { rootBusy = false; }
  }

  async function returnToStock() {
    rootBusy = true; rootError = ""; rootMsg = "";
    try {
      const dev = await WebAdbDevice.pickReceiver("Goggles 2 in the diagnostic mode");
      if (ended) { await dev.close(); return; }
      try {
        await dev.sh(`rm -f ${marker} && sync`);
        const check = await dev.sh(`[ -e ${marker} ] && echo STILL || echo GONE`);
        if (!check.out.includes("GONE")) throw new Error(`${marker} is still there after removing it`);
        rootMsg = "Marker removed. Rebooting into the normal USB mode.";
        await dev.sh("reboot >/dev/null 2>&1 &").catch(() => {});
      } finally { await dev.close().catch(() => {}); }
    } catch (e) { if (!ended) rootError = (e as Error).message; }
    finally { rootBusy = false; }
  }
</script>

  {#if hasConsole && !connected()}
    <div class="tools" role="group" aria-label="Goggles 2 tools">
      <button aria-pressed={twglass} disabled={locked()} onclick={() => { rootArm = false; twglass = true; }}>
        <Icon name="goggles" size={18} /> TWGlass
      </button>
      <button aria-pressed={!twglass} disabled={locked()} onclick={() => twglass = false}>
        <Icon name="monitor" size={18} /> PC Display
      </button>
    </div>
  {/if}
  {#if twglass}
    <G2Analog bind:this={session} sha={receiverSha} manifestSh={manifestSha} />
  {:else if link}
    <div class="stack">
      <DeviceStatus phase="ready" {busy} adb={false} usbTitle="Over DJI Virtual Flight" disconnect={() => disconnect()}>
        {#snippet summary()}Keep this tab visible while sending video over USB.{/snippet}
        {#snippet actions()}
          {#if capture}
            <button onclick={() => stop()}><Icon name="stop" size={18} /> Stop video</button>
          {/if}
        {/snippet}
        {#snippet chips()}
          <span class="chip"><Icon name="goggles" size={15} /> {targets.zv900.name}</span>
          <span class="chip"><Icon name="monitor" size={15} /> DJI Virtual Flight</span>
          <span class="chip"><Icon name="chip" size={15} /> TWGlass {VERSION}</span>
        {/snippet}
      </DeviceStatus>
      <div class="card mod">
        <ModHeader name="PC Display" version="Experimental" icon="monitor" summary="Share your screen with the goggles. Video only.">
          <span class="pill" class:ok={!!status} class:idle={!status}>{status ? "Active" : capture ? "Starting…" : "Ready"}</span>
        </ModHeader>
        {#if capture}
          <p role="status">{status || "Starting video…"}</p>
          <p class="small muted">The counter measures USB delivery. Check the picture in your goggles.</p>
        {:else}
          <p class="muted">Test the picture first. Check for a moving bar in the goggles before sharing your screen.</p>
          <div class="row">
            <button onclick={() => start(true)}><Icon name="image" size={18} /> Test picture</button>
            <button class="primary" onclick={() => start(false)}><Icon name="monitor" size={18} /> Share screen</button>
          </div>
        {/if}
      </div>
    </div>
  {:else}
    <ol class="how">
      <li>Open <strong>More → DJI Virtual Flight</strong> on Goggles 2.</li>
      <li>Connect a USB data cable to your computer. On Mac, use USB‑A to USB‑C.</li>
      <li>Choose <strong>Connect display</strong> and select the goggles.</li>
    </ol>
    <button class="primary big" disabled={busy || rootBusy} onclick={connect}>
      <Icon name="plug" /> {busy ? "Checking Virtual Flight…" : "Connect display"}
    </button>
    <div class="help">
      <details>
        <summary>What do I need for PC Display?</summary>
        <p class="small muted">Use a desktop browser with WebUSB and H.264 encoding. PC Display sends video only and works on stock firmware without mods.</p>
      </details>
      <details>
        <summary>Standalone tools · Experimental root ADB</summary>
        <p class="small muted">Only for standalone tools on V01.05. Writing <code>{marker}</code> enables diagnostic USB on every boot. DJI’s updater cannot see the goggles until you return to stock mode.</p>
        <div class="row">
          {#if rootArm}
            <button class="primary" disabled={busy || rootBusy} onclick={enableRootAdb}>Write the marker</button>
            <button disabled={busy || rootBusy} onclick={() => (rootArm = false)}>Cancel</button>
          {:else}
            <button disabled={busy || rootBusy} onclick={() => (rootArm = true)}>Enable root ADB</button>
            <button disabled={busy || rootBusy} onclick={returnToStock}>Return to stock mode</button>
          {/if}
        </div>
      </details>
    </div>
    {#if rootMsg}<p role="status">{rootMsg}</p>{/if}
    {#if rootError}<p class="note bad" role="alert">{rootError}</p>{/if}
  {/if}
  {#if !twglass && error}<p class="note bad" role="alert">{error}</p>{/if}

<style>
  .tools { display: grid; grid-template-columns: 1fr 1fr; gap: 8px; }
  .tools button { padding-inline: 6px; color: var(--muted); }
  .tools button[aria-pressed="true"] { border-color: var(--accent); color: var(--accent); background: var(--accent-soft); }
</style>
