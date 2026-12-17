<script lang="ts">
  import { onDestroy } from "svelte";
  import { beforeNavigate } from "$app/navigation";
  import { asset } from "$app/paths";
  import { targets } from "#core/targets.ts";
  import { g2Installer, radioInputs, type G2Command } from "#mods/analog/web/g2install.ts";
  import { previewFields } from "#mods/analog/web/decoder.ts";
  import { holdBusyLock } from "#web/app.svelte.ts";
  import { WebAdbDevice } from "#web/webadb.ts";

  const { sha }: { sha: string } = $props();
  const { receiver, pigeon } = targets.zv900.analog;
  const path = (asset as (p: string) => string)(pigeon.bundle);
  let device = $state.raw<Awaited<ReturnType<typeof WebAdbDevice.pickReceiver>>>();
  let installed = $state(false), build = $state(""), busy = $state(false);
  let inputs = $state.raw<ReturnType<typeof radioInputs>>();
  let source = $state("pigeon"), frequency = $state<number>();
  let live = $state.raw<AbortController>();
  let message = $state(""), error = $state("");
  let tested = $state(false), visible = $state(false), confirmRemove = $state(false);
  let picture = $state<HTMLCanvasElement>();
  let ended = false;
  const panel = $derived(build === receiver.panel.incremental);

  export function locked() { return busy || !!device; }
  beforeNavigate(({ cancel }) => { if (busy) cancel(); });
  onDestroy(() => {
    ended = true;
    live?.abort();
    if (!busy) void disconnect();
  });

  async function disconnect() {
    const old = device;
    device = inputs = undefined;
    installed = tested = visible = confirmRemove = false;
    build = message = error = "";
    await old?.close().catch(() => {});
  }

  function run(fn: () => Promise<void>) {
    if (busy) return;
    busy = true;
    confirmRemove = false;
    message = error = "";
    return holdBusyLock(fn).catch(e => {
      error = (e as Error).message;
    }).finally(() => {
      live = undefined;
      busy = false;
      if (ended) void disconnect();
    });
  }

  async function scan() {
    inputs = undefined;
    frequency = undefined;
    const dev = device!;
    const r = await dev.sh(await g2Installer(dev, sha).command(["radio"]));
    if (r.code) throw new Error("Cannot check the receiver inputs.");
    inputs = radioInputs(r.out);
    source = inputs.sdr ? "sdr" : "pigeon";
  }

  async function connect() {
    const dev = await WebAdbDevice.pickReceiver("Goggles 2");
    try {
      const state = await g2Installer(dev, sha).status();
      device = dev;
      installed = state.installed;
      build = state.incremental;
    } finally {
      if (!device) await dev.close();
    }
    if (installed) await scan();
  }

  async function install() {
    const res = await fetch(path, { cache: "no-store" });
    if (!res.ok) throw new Error("Cannot load this build’s G2 receiver.");
    message = "Verifying the receiver and decoding a test signal…";
    await g2Installer(device!, sha).install(new Uint8Array(await res.arrayBuffer()));
    installed = true;
    message = "Receiver verified. Synthetic video passed.";
    await scan();
  }

  async function remove() {
    await g2Installer(device!, sha).remove();
    inputs = undefined;
    installed = tested = visible = false;
    message = "Removed this build’s receiver.";
  }

  async function testPanel() {
    tested = visible = false;
    const dev = device!;
    message = "Look for a moving white bar in both eyes.";
    const r = await dev.sh(await g2Installer(dev, sha).command(["screen-test"]));
    if (r.code) throw new Error("The display test failed. Use browser preview instead.");
    tested = true;
    message = "Display test ended. Check that the normal screen returned.";
  }

  function input(mode: "screen" | "preview"): G2Command {
    if (source === "sdr" && inputs?.sdr) {
      if (frequency == null) return [mode];
      if (!inputs.min || !Number.isInteger(frequency) || frequency < inputs.min || frequency > inputs.max)
        throw new Error("Select a whole MHz within the SDR range.");
      return [mode, "--tune", String(frequency)];
    }
    if (!inputs?.pigeon) throw new Error("Check the radio input first.");
    return source === "mono" ? [mode, "--pigeon", "auto", "--7m68"] : [mode, "--pigeon", "auto"];
  }

  async function watch(mode: "screen" | "preview") {
    if (typeof VideoFrame === "undefined") throw new Error("Use Chrome or Edge with WebCodecs to preview live video.");
    const dev = device!;
    const cmd = await g2Installer(dev, sha).command(input(mode));
    const controller = live = new AbortController();
    message = "Waiting for video sync…";
    const stream = dev.stream(cmd, controller.signal, receiver.stopMs);
    for await (const field of previewFields(stream, "G2")) {
      if (ended || controller.signal.aborted || !picture) continue;
      const ctx = picture.getContext("2d")!;
      if (!field) {
        ctx.clearRect(0, 0, picture.width, picture.height);
        message = "Waiting for video sync…";
        continue;
      }
      const { width, height, nv12, standard } = field;
      if (picture.width !== width) picture.width = width;
      if (picture.height !== height) picture.height = height;
      const frame = new VideoFrame(nv12, {
        format: "NV12", codedWidth: width, codedHeight: height,
        timestamp: Math.round(performance.now() * 1000), colorSpace: { matrix: "bt709", fullRange: false },
      });
      try { ctx.drawImage(frame, 0, 0); } finally { frame.close(); }
      message = standard + (mode === "screen" ? " · Sending to the goggles" : " · Browser preview");
    }
    message = "Receiver stopped.";
  }
</script>

{#if !device}
  <p class="small muted">Bench use only. Connect Goggles 2 with authorized USB debugging. TWGlass installs the decoder and display test in temporary storage. Live video requires an active Pigeon stream or a compatible SDR driver.</p>
  <button class="primary big" disabled={busy} onclick={() => run(connect)}>{busy ? "Checking goggles…" : "Connect for analog"}</button>
  <div class="help">
    <details>
      <summary>Manual download</summary>
      <a href={path} download="pigeon_sdr_daemon">Download Android ARM64 receiver</a>
      <p class="small muted">SHA-256 <code>{sha}</code></p>
    </details>
  </div>
{:else}
  <p class="small muted">Build {build} · {installed ? "Receiver verified" : "Receiver not installed"}</p>
  {#if !installed}
    <p>Install the N3 decoder and G2 display client. This does not enable analog output on a stock radio.</p>
    <button class="primary big" disabled={busy} onclick={() => run(install)}>Install &amp; test receiver</button>
  {:else if live}
    <canvas bind:this={picture} aria-label="Goggles 2 analog preview"></canvas>
    <button class="primary" onclick={() => { message = "Stopping…"; live?.abort(); }}>Stop</button>
  {:else}
    <div class="stack">
      <strong>Radio input</strong>
      {#if inputs?.ambiguous}<p class="note bad">Multiple Pigeon devices found. Automatic selection is disabled.</p>{/if}
      {#if inputs && (inputs.sdr || inputs.pigeon)}
        <select aria-label="Radio input" bind:value={source} disabled={busy} onchange={() => frequency = undefined}>
          {#if inputs.sdr}<option value="sdr">Platform SDR · {inputs.rate / 1e6} MS/s</option>{/if}
          {#if inputs.pigeon}
            <option value="pigeon">Pigeon · {pigeon.rate / 1e6} MS/s</option>
            <option value="mono">Pigeon · {pigeon.lumaRate / 1e6} MS/s · Mono</option>
          {/if}
        </select>
        {#if source !== "sdr"}
          <p class="small muted">Pigeon detected. Select the rate already in use. USB detection alone cannot confirm video or start the radio.</p>
        {:else if inputs.min}
          <label class="row">Receive frequency (MHz)
            <input type="number" min={inputs.min} max={inputs.max} step="1" placeholder="Keep current" bind:value={frequency} disabled={busy} />
          </label>
          <p class="small muted">{inputs.min}–{inputs.max} MHz. Use Stop before disconnecting to restore the previous frequency.</p>
        {/if}
        <div class="row">
          <button class="primary" disabled={busy} onclick={() => run(() => watch("preview"))}>Preview</button>
          {#if panel && visible}<button disabled={busy} onclick={() => run(() => watch("screen"))}>Show on goggles</button>{/if}
        </div>
      {:else if inputs}
        <p class="small muted">No compatible input found. You can still test the display on supported builds.</p>
      {/if}
      <div class="row">
        <button disabled={busy} onclick={() => run(scan)}>Check inputs</button>
        {#if panel}
          <button disabled={busy} onclick={() => run(testPanel)}>Test display · {receiver.panel.benchMs / 1000}s</button>
        {/if}
      </div>
      {#if !panel}
        <p class="small muted">The experimental display test requires build {receiver.panel.incremental}.</p>
      {:else if tested}
        <label class="row"><input type="checkbox" disabled={busy} bind:checked={visible} /> I saw the moving bar in both eyes and the normal screen returned.</label>
      {/if}
    </div>
  {/if}
  {#if !live}
    <div class="row">
      {#if confirmRemove}
        <button disabled={busy} onclick={() => run(remove)}>Confirm removal</button>
        <button onclick={() => confirmRemove = false}>Cancel</button>
      {:else}
        <button disabled={busy} onclick={disconnect}>Disconnect</button>
        {#if installed}<button disabled={busy} onclick={() => confirmRemove = true}>Remove receiver</button>{/if}
      {/if}
    </div>
  {/if}
{/if}
{#if message && !error}<p role="status">{message}</p>{/if}
{#if error}<p class="note bad" role="alert">{error}</p>{/if}

<style>
  canvas { width: 100%; height: auto; aspect-ratio: 4/3; background: #000; }
  select, input[type="number"] { max-width: 100%; }
  input[type="number"] { width: 11rem; }
  .stack { gap: 12px; }
  code { overflow-wrap: anywhere; }
</style>
