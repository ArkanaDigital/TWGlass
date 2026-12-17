<script lang="ts">
  import { onDestroy } from "svelte";
  import { beforeNavigate } from "$app/navigation";
  import { asset } from "$app/paths";
  import { sha256Hex } from "#core/bundle.ts";
  import { sleep } from "#core/device.ts";
  import { G2_BUNDLE_PATHS } from "#core/g2analog.ts";
  import { targets } from "#core/targets.ts";
  import { g2Installer, type G2Command } from "#mods/analog/web/g2install.ts";
  import {
    g2BundleInstaller, validateG2Bundle, type G2BundleManifest,
  } from "#mods/analog/web/g2bundle.ts";
  import {
    bringupPigeonRadio, cleanupG2State, nativeContext, preparePigeonImages,
    pullStockPigeonImages, restorePigeonRadio, startG2Display, startPigeonProducer,
    stopG2Display, stopPigeonProducer, type G2DisplayRoute, type G2Rate, type G2StockImages,
  } from "#mods/analog/web/g2native.ts";
  import { parseTbieKey, PIGEON_FREQ_MAX, PIGEON_FREQ_MIN } from "#mods/analog/web/pigeon-image.ts";
  import { decodedField, previewFields } from "#mods/analog/web/decoder.ts";
  import { holdBusyLock } from "#web/app.svelte.ts";
  import { WebAdbDevice } from "#web/webadb.ts";

  const { sha, manifestSh }: { sha: string; manifestSh: string } = $props();
  const { receiver, pigeon } = targets.zv900.analog;
  const assetPath = (p: string) => (asset as (p: string) => string)(p);
  const bundleDir = assetPath(pigeon.bundle);
  const manifestPath = assetPath(targets.zv900.analog.pigeonNative.manifest);

  let device = $state.raw<Awaited<ReturnType<typeof WebAdbDevice.pickReceiver>>>();
  let manifest = $state.raw<G2BundleManifest>();
  let native = $state.raw<ReturnType<typeof g2BundleInstaller>>();
  let installed = $state(false), build = $state(""), busy = $state(false);
  let tested = $state(false), visible = $state(false), confirmRemove = $state(false);
  let keyInput = $state(""), frequency = $state<number | undefined>(5804);
  let rate = $state<G2Rate>("color");
  let route = $state<G2DisplayRoute>("sdr-view");
  let lockTables = $state(false);
  let live = $state.raw<AbortController>();
  let activeStop: (() => Promise<void>) | undefined;
  let stock = $state.raw<G2StockImages>();
  let message = $state(""), error = $state("");
  let picture = $state<HTMLCanvasElement>();
  let ended = false;
  type PreviewField = ReturnType<typeof decodedField> | null;
  const bundleCache = new Map<string, Uint8Array>();
  const panelBuild = $derived(build === receiver.panel.incremental);

  export function locked() { return busy || !!device; }
  beforeNavigate(({ cancel }) => { if (busy) cancel(); });
  onDestroy(() => {
    ended = true;
    live?.abort();
    if (!busy) void disconnect();
  });

  async function disconnect() {
    const old = device;
    device = manifest = native = undefined;
    installed = tested = visible = confirmRemove = false;
    build = message = error = "";
    keyInput = "";
    stock = undefined;
    bundleCache.clear();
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

  async function loadManifest() {
    if (!manifestSh) throw new Error("No Goggles 2 analog bundle in this build.");
    const res = await fetch(manifestPath, { cache: "no-store" });
    if (!res.ok) throw new Error("Cannot load this build’s Goggles 2 analog bundle.");
    const raw = new Uint8Array(await res.arrayBuffer());
    if (await sha256Hex(raw) !== manifestSh)
      throw new Error("Goggles 2 analog bundle checksum mismatch. Reload the page.");
    return validateG2Bundle(JSON.parse(new TextDecoder().decode(raw)));
  }

  async function loadEntry(path: string) {
    const m = manifest;
    if (!m) throw new Error("Connect Goggles 2 first.");
    const entry = m.entries.find(e => e.path === path);
    if (!entry) throw new Error(`This build lacks ${path}. Reload the page.`);
    const cached = bundleCache.get(path);
    if (cached) return cached;
    const res = await fetch(`${bundleDir}/${path}`, { cache: "no-store" });
    if (!res.ok) throw new Error(`Cannot load ${path} from this build.`);
    const bytes = new Uint8Array(await res.arrayBuffer());
    if (bytes.length !== entry.size || await sha256Hex(bytes) !== entry.sha256)
      throw new Error(`Checksum mismatch for ${path}. Reload the page.`);
    bundleCache.set(path, bytes);
    return bytes;
  }

  async function connect() {
    const dev = await WebAdbDevice.pickReceiver("Goggles 2");
    try {
      message = "Reading the analog bundle…";
      const m = await loadManifest();
      const inst = g2BundleInstaller(dev, m, manifestSh);
      const state = await g2Installer(dev, sha).status();
      device = dev;
      manifest = m;
      native = inst;
      build = state.incremental;
      const files = state.incremental === m.incremental
        ? await inst.verifyAll().catch(() => false) : false;
      installed = state.installed && files;
      message = installed ? "Receiver and native helpers verified." : "";
    } finally {
      if (!device) await dev.close();
    }
  }

  async function install() {
    if (!device || !manifest || !native) throw new Error("Connect Goggles 2 first.");
    const recv = await loadEntry(G2_BUNDLE_PATHS.receiver);
    if (await sha256Hex(recv) !== sha) throw new Error("G2 receiver checksum mismatch. Reload the page.");
    message = "Installing and testing the receiver…";
    await g2Installer(device, sha).install(recv);
    message = "Installing Pigeon helpers and display mods…";
    await native.install((path) => loadEntry(path), (s) => { message = s; });
    installed = true;
    message = "Receiver verified. Native helpers and display mods installed.";
  }

  async function testDisplay() {
    if (!device || !manifest || !native) throw new Error("Connect Goggles 2 first.");
    if (!installed) throw new Error("Install the receiver first.");
    tested = visible = false;
    const ctx = nativeContext(device, manifest, native.stageDir, (s) => { message = s; });
    let started = false;
    try {
      message = "Starting the display mods…";
      await startG2Display(ctx, route);
      started = true;
      await sleep(3500);
      message = "Look for a moving white bar in both eyes…";
      const r = await device.sh(await g2Installer(device, sha).command(["pattern"]));
      if (r.code !== 0) throw new Error("The display test failed. Use menu recovery or check the goggles display.");
      tested = true;
      message = "Display test ended. Check that the normal screen returned.";
    } finally {
      if (started) await stopG2Display(ctx).catch(() => {});
      await cleanupG2State(ctx).catch(() => {});
    }
  }

  async function restoreStock() {
    if (!device || !manifest || !native) throw new Error("Connect Goggles 2 first.");
    const ctx = nativeContext(device, manifest, native.stageDir, (s) => { message = s; });
    message = "Restoring stock radio and screen…";
    await stopG2Display(ctx).catch(() => {});
    await restorePigeonRadio(ctx);
    await cleanupG2State(ctx).catch(() => {});
    message = "Stock radio and screen restored.";
  }

  async function startNative() {
    if (!device || !manifest || !native) throw new Error("Connect Goggles 2 first.");
    if (!installed) throw new Error("Install the receiver first.");
    if (!panelBuild) throw new Error(`Internal analog needs Android build ${receiver.panel.incremental}; this Goggles 2 reports ${build}.`);
    if (!visible) throw new Error("Run Test display first, then confirm the moving bar was visible in both eyes.");
    const key = parseTbieKey(keyInput);
    if (typeof frequency !== "number" || !Number.isInteger(frequency) ||
        frequency < PIGEON_FREQ_MIN || frequency > PIGEON_FREQ_MAX)
      throw new Error(`Select a whole frequency between ${PIGEON_FREQ_MIN} and ${PIGEON_FREQ_MAX} MHz.`);
    const freq = frequency;
    const dev = device;
    const ctx = nativeContext(dev, manifest, native.stageDir, (s) => { message = s; });
    const controller = live = new AbortController();
    activeStop = async () => { controller.abort(); };
    let node: string | undefined;
    let displayStarted = false;
    let iterator: AsyncIterator<PreviewField> | undefined;
    let failure: unknown;
    try {
      let images = stock;
      if (!images) {
        message = "Reading stock Pigeon images from the goggles…";
        images = stock = await pullStockPigeonImages(ctx);
      }
      if (controller.signal.aborted) return;
      const hook = await loadEntry(G2_BUNDLE_PATHS.hook);
      const patched = await preparePigeonImages(ctx, {
        key, hook, freqMhz: freq, lockAllTables: lockTables, stock: images,
      });
      if (controller.signal.aborted) return;
      message = "Bringing up the internal Pigeon radio…";
      node = await bringupPigeonRadio(ctx, patched);
      if (controller.signal.aborted) return;
      await startG2Display(ctx, route);
      displayStarted = true;
      if (controller.signal.aborted) return;
      const args: G2Command = rate === "mono"
        ? ["display", "--pigeon", "auto", "--7m68"]
        : ["display", "--pigeon", "auto"];
      const command = await g2Installer(dev, sha).command(args);
      if (typeof VideoFrame === "undefined")
        throw new Error("Use Chrome or Edge with WebCodecs to preview live video.");
      message = "Starting the receiver…";
      iterator = previewFields(dev.stream(command, controller.signal, receiver.stopMs), "G2")[Symbol.asyncIterator]();
      // Start the host reader before the on-die producer: it must own the
      // Pigeon bulk interface and have its URBs posted before ep2 writes begin.
      let next = await iterator.next();
      if (controller.signal.aborted) return;
      await startPigeonProducer(ctx, node, rate, (s) => { message = s; });
      activeStop = async () => {
        if (node) await stopPigeonProducer(ctx, node).catch(() => {});
        controller.abort();
      };
      if (controller.signal.aborted) return;
      message = "Waiting for video sync…";
      for (;;) {
        if (next.done) break;
        const field = next.value;
        if (!ended && !controller.signal.aborted && picture) {
          const ctx2d = picture.getContext("2d")!;
          if (!field) {
            ctx2d.clearRect(0, 0, picture.width, picture.height);
            message = "Waiting for video sync…";
          } else {
            const { width, height, nv12, standard } = field;
            if (picture.width !== width) picture.width = width;
            if (picture.height !== height) picture.height = height;
            const frame = new VideoFrame(nv12, {
              format: "NV12", codedWidth: width, codedHeight: height,
              timestamp: Math.round(performance.now() * 1000), colorSpace: { matrix: "bt709", fullRange: false },
            });
            try { ctx2d.drawImage(frame, 0, 0); } finally { frame.close(); }
            message = `${standard} · ${freq} MHz · ${rate === "mono" ? "7.68 MS/s mono" : "15.36 MS/s"}`;
          }
        }
        next = await iterator.next();
      }
    } catch (e) {
      failure = e;
    } finally {
      let cleanupError: unknown;
      // Stop the Pigeon producer while the host reader can still drain its URBs.
      if (node) {
        try { await stopPigeonProducer(ctx, node); } catch (e) { cleanupError ??= e; }
      }
      controller.abort();
      if (iterator) {
        try { await iterator.return?.(); } catch { /* process ended */ }
      }
      if (node) {
        try { await restorePigeonRadio(ctx); } catch (e) { cleanupError ??= e; }
      }
      if (displayStarted) {
        try { await stopG2Display(ctx); } catch (e) { cleanupError ??= e; }
      }
      if (node || displayStarted) {
        try { await cleanupG2State(ctx); } catch (e) { cleanupError ??= e; }
      }
      activeStop = undefined;
      if (failure && cleanupError)
        failure = new Error(`${(failure as Error).message} (cleanup: ${(cleanupError as Error).message})`);
      else if (!failure && cleanupError) failure = cleanupError;
      if (!failure && controller.signal.aborted) {
        message = "Stopped. Stock radio and screen returned.";
      }
    }
    if (failure) throw failure;
  }

  async function requestStop() {
    message = "Stopping…";
    if (activeStop) await activeStop();
    else live?.abort();
  }

  async function remove() {
    if (!device || !manifest || !native) throw new Error("Connect Goggles 2 first.");
    const ctx = nativeContext(device, manifest, native.stageDir, (s) => { message = s; });
    message = "Restoring stock radio and screen before removal…";
    await stopG2Display(ctx).catch(() => {});
    await restorePigeonRadio(ctx);
    await cleanupG2State(ctx).catch(() => {});
    message = "Removing this build’s receiver…";
    await g2Installer(device, sha).remove();
    await native.remove();
    installed = tested = visible = false;
    stock = undefined;
    bundleCache.clear();
    message = "Removed this build’s receiver, helpers and display mods.";
  }
</script>

{#if !device}
  <p class="small muted">Goggles 2 with authorized USB debugging (Android build 19109, stock radio image 10.00.81.84). TWGlass patches the unit’s own Pigeon images in memory through volatile LK mode 0, installs no firmware and writes no /system or /vendor partition.</p>
  <button class="primary big" disabled={busy} onclick={() => run(connect)}>{busy ? "Checking goggles…" : "Connect for analog"}</button>
  <div class="help">
    <details>
      <summary>Manual download</summary>
      <a href={`${bundleDir}/pigeon_sdr_daemon`} download="pigeon_sdr_daemon">Download Android ARM64 receiver</a>
      <p class="small muted">SHA-256 <code>{sha}</code></p>
    </details>
  </div>
{:else}
  <p class="small muted">Build {build} · {installed ? "Receiver and native helpers verified" : "Not installed"}</p>
  {#if !panelBuild}
    <p class="note bad">Internal analog and the display mods require Android build {receiver.panel.incremental}. This Goggles 2 reports {build}.</p>
  {/if}
  {#if !installed}
    <p>Install the receiver, Pigeon helpers and display mods. The radio images are read from this unit when starting and are never stored on the page or in the site.</p>
    <button class="primary big" disabled={busy || !panelBuild} onclick={() => run(install)}>Install &amp; test receiver</button>
  {:else if live}
    <canvas bind:this={picture} aria-label="Goggles 2 analog preview"></canvas>
    <p role="status">{message || "Waiting for video…"}</p>
    <button class="primary" onclick={() => { void requestStop(); }}>Stop</button>
  {:else}
    <div class="stack">
      <div class="help">
        <details open>
          <summary>Internal Pigeon radio</summary>
          <div class="stack">
            <label>Receive frequency (MHz)
              <input type="number" min={PIGEON_FREQ_MIN} max={PIGEON_FREQ_MAX} step="1" bind:value={frequency} disabled={busy} />
            </label>
            <label>Input rate
              <select bind:value={rate} disabled={busy}>
                <option value="color">FM-S8 · 15.36 MS/s · Color</option>
                <option value="mono">FM-S8 · 7.68 MS/s · Mono</option>
              </select>
            </label>
            <label>TBIE key (32 hex characters)
              <input type="password" autocomplete="off" spellcheck="false" placeholder="Public o-gs TBIE-2020-02 key" bind:value={keyInput} disabled={busy} />
            </label>
            <p class="small muted">The image key is not embedded in TWGlass. Copy the public o-gs <code>TBIE-2020-02</code> key from your own firmware-tools checkout; it stays in this tab only.</p>
            <details>
              <summary>Advanced</summary>
              <label class="row"><input type="checkbox" bind:checked={lockTables} disabled={busy} /> Pin all 5.8 GHz search tables (experimental)</label>
              <label>Display path
                <select bind:value={route} disabled={busy} onchange={() => { tested = false; visible = false; }}>
                  <option value="sdr-view">Fullscreen display (display-hook)</option>
                  <option value="video0">VIDEO0 plane (experimental)</option>
                </select>
              </label>
              <p class="small muted">A channel change requires Stop, then Start again: the radio runs a patched image and reloads over LK (about 30 seconds).</p>
            </details>
            <div class="row">
              <button class="primary" disabled={busy || !visible || !panelBuild} onclick={() => run(startNative)}>Start analog</button>
              <button disabled={busy || !panelBuild} onclick={() => run(testDisplay)}>Test display · {receiver.panel.benchMs / 1000}s</button>
            </div>
            {#if !visible}
              <p class="small muted">Run Test display first; the stock wallpaper can cover the live layer on some builds.</p>
            {/if}
          </div>
        </details>
      </div>
      {#if tested}
        <label class="row"><input type="checkbox" disabled={busy} bind:checked={visible} /> I saw the moving bar in both eyes and the normal screen returned.</label>
      {/if}
      <details>
        <summary>Recovery</summary>
        <p class="small muted">Use if a previous session was interrupted. Stops the display mods, returns the stock Pigeon radio and restarts the normal UI.</p>
        <button disabled={busy} onclick={() => run(restoreStock)}>Restore stock radio and screen</button>
      </details>
    </div>
  {/if}
  {#if !live}
    <div class="row">
      {#if confirmRemove}
        <button disabled={busy} onclick={() => run(remove)}>Confirm removal</button>
        <button disabled={busy} onclick={() => confirmRemove = false}>Cancel</button>
      {:else}
        <button disabled={busy} onclick={disconnect}>Disconnect</button>
        {#if installed}<button disabled={busy} onclick={() => confirmRemove = true}>Remove receiver</button>{/if}
      {/if}
    </div>
  {/if}
{/if}
{#if message && !error && !live}<p role="status">{message}</p>{/if}
{#if error}<p class="note bad" role="alert">{error}</p>{/if}

<style>
  canvas { width: 100%; height: auto; aspect-ratio: 4/3; background: #000; }
  select, input[type="number"], input[type="password"] { max-width: 100%; }
  input[type="number"], input[type="password"] { width: 15rem; }
  .stack { gap: 12px; }
  code { overflow-wrap: anywhere; }
</style>
