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
  import { VERSION } from "#web/site.ts";
  import { WebAdbDevice, type G2Press } from "#web/webadb.ts";
  import DeviceStatus from "./DeviceStatus.svelte";
  import G2Remote from "./G2Remote.svelte";
  import Icon from "./Icon.svelte";
  import ModHeader from "./ModHeader.svelte";
  import OverviewTabs from "./OverviewTabs.svelte";

  const { sha, manifestSh }: { sha: string; manifestSh: string } = $props();
  const { receiver, pigeon } = targets.zv900.analog;
  const assetPath = (p: string) => (asset as (p: string) => string)(p);
  const bundleDir = assetPath(pigeon.bundle);
  const manifestPath = assetPath(targets.zv900.analog.pigeonNative.manifest);

  type Receiver = Awaited<ReturnType<typeof WebAdbDevice.pickReceiver>>;
  let device = $state.raw<Receiver>();
  let manifest = $state.raw<G2BundleManifest>();
  let native = $state.raw<ReturnType<typeof g2BundleInstaller>>();
  let installed = $state(false), build = $state(""), busy = $state(false);
  let tested = $state(false), visible = $state(false), confirmRemove = $state(false);
  let tab = $state<"mods" | "more">("mods");
  let keyInput = $state(""), frequency = $state<number | undefined>(5804);
  let rate = $state<G2Rate>("color");
  let route = $state<G2DisplayRoute>("sdr-view");
  let lockTables = $state(false);
  let live = $state.raw<AbortController>();
  let consoleOnly = $state(false);
  let remote = $state<G2Press>();
  let running = $state(false), stopping = $state(false);
  let activeStop: (() => Promise<void>) | undefined;
  let stock = $state.raw<G2StockImages>();
  let message = $state(""), error = $state("");
  let picture = $state<HTMLCanvasElement>();
  let ended = false;
  type PreviewField = ReturnType<typeof decodedField> | null;
  const bundleCache = new Map<string, Uint8Array>();
  const panelBuild = $derived(build === receiver.panel.incremental);

  export function status() { return { connected: !!device, busy, running }; }

  function attachRemote(press?: G2Press) { remote = press; }

  function reveal(node: HTMLElement) {
    node.scrollIntoView({ block: "center" });
  }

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
    tab = "mods";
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
      remote = undefined;
      running = stopping = consoleOnly = false;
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
      message = "Checking receiver files…";
      const files = state.incremental === m.incremental
        ? await inst.verifyAll().catch(() => false) : false;
      installed = state.installed && files;
      message = "";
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
    message = "TWGlass installed. Test the display to open the console or start analog.";
  }

  async function withDisplay(show: (dev: Receiver) => Promise<void>) {
    if (!device || !manifest || !native) throw new Error("Connect Goggles 2 first.");
    if (!installed) throw new Error("Install TWGlass first.");
    if (!panelBuild) throw new Error(`TWGlass needs Android build ${receiver.panel.incremental}.`);
    const dev = device;
    const ctx = nativeContext(dev, manifest, native.stageDir, (s) => { message = s; });
    let started = false;
    try {
      message = "Starting the display mods…";
      await startG2Display(ctx, route);
      started = true;
      await sleep(3500);
      if (!ended && !stopping) await show(dev);
    } finally {
      try { if (started) await stopG2Display(ctx); }
      finally { await cleanupG2State(ctx); }
    }
  }

  async function testDisplay() {
    tested = visible = false;
    await withDisplay(async dev => {
      message = "Look for a moving white bar in both eyes…";
      const r = await dev.sh(await g2Installer(dev, sha).command(["pattern"]));
      if (r.code !== 0) throw new Error("The display test failed. Use menu recovery or check the goggles display.");
    });
    tested = true;
    message = "Display test ended. Check that the normal screen returned.";
  }

  async function startConsole() {
    if (!tested || !visible) throw new Error("Test and confirm the display first.");
    consoleOnly = true;
    const controller = live = new AbortController();
    await withDisplay(async dev => {
      message = "Opening the TWGlass console…";
      const cmd = await g2Installer(dev, sha).command(["console"]);
      if (controller.signal.aborted) return;
      const stream = dev.stream(cmd, controller.signal, receiver.stopMs, attachRemote);
      for await (const field of previewFields(stream, "G2")) {
        if (field) throw new Error("Unexpected video from the TWGlass console.");
        if (!controller.signal.aborted && !running) {
          running = true;
          message = "The console is running in the goggles. The radio is unchanged.";
        }
      }
    });
    message = "Console closed. Check that the normal screen returned.";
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
      iterator = previewFields(dev.stream(command, controller.signal, receiver.stopMs, attachRemote), "G2")[Symbol.asyncIterator]();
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
      running = true;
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
    if (!live || stopping) return;
    stopping = true;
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
    tab = "mods";
    stock = undefined;
    bundleCache.clear();
    message = "Removed this build’s receiver, helpers and display mods.";
  }
</script>

{#if !device}
  <ol class="how">
    <li>Connect the goggles with a USB data cable.</li>
    <li>Check Android build <strong>{receiver.panel.incremental}</strong> and authorize USB debugging (root ADB).</li>
    <li>Choose <strong>Connect</strong> for the TWGlass menu and Analog FPV.</li>
  </ol>
  <button class="primary big" disabled={busy} onclick={() => run(connect)}>
    <Icon name="plug" /> {busy ? "Connecting…" : "Connect"}
  </button>
  {@render feedback()}
  <div class="help">
    <details>
      <summary>What runs on the goggles?</summary>
      <p class="small muted">TWGlass draws Home, Mods, Logs and System on the goggles. Use this tab to navigate by USB. The console works without an analog signal.</p>
      <p class="small muted">For USB debugging requirements and warnings, see PC Display → Standalone tools.</p>
    </details>
    <details>
      <summary>What do I need for Analog FPV?</summary>
      <p class="small muted">Use Chrome or Edge on a computer. Analog video requires stock radio image 10.00.81.84. TWGlass includes the receiver and display tools. No separate OpenDJI install is needed. Bench use only.</p>
    </details>
    <details>
      <summary>Manual download</summary>
      <a href={`${bundleDir}/pigeon_sdr_daemon`} download="pigeon_sdr_daemon">Download Android ARM64 receiver</a>
      <p class="small muted">SHA-256 <code>{sha}</code></p>
    </details>
  </div>
{:else}
  <div class="stack">
    <DeviceStatus phase={running ? "running" : live ? "starting" : "ready"} {busy} adb {disconnect}>
      {#snippet summary()}
        {#if live}Keep USB connected until the session ends and the normal screen returns.
        {:else}Analog FPV is for bench use only. Keep the aircraft disarmed.{/if}
      {/snippet}
      {#snippet actions()}
        {#if live}
          <button use:reveal disabled={stopping} onclick={() => { void requestStop(); }}>
            <Icon name="stop" size={18} /> {stopping ? "Stopping…" : consoleOnly ? "End console" : "Stop"}
          </button>
        {/if}
      {/snippet}
      {#snippet chips()}
        <span class="chip"><Icon name="goggles" size={15} /> {targets.zv900.name}</span>
        <span class="chip" class:warn={!panelBuild}><Icon name={panelBuild ? "check" : "alert"} size={15} /> Build {build}</span>
        <span class="chip"><Icon name="chip" size={15} /> TWGlass {VERSION}</span>
      {/snippet}
    </DeviceStatus>
    {#if !panelBuild}
      <p class="note bad" role="alert">TWGlass requires Android build {receiver.panel.incremental}. These goggles report {build}.</p>
    {/if}
    {#if !live}
      {@render feedback()}
      {#if installed}
        <OverviewTabs {tab} showLogs={false} disabled={busy} select={(next) => {
          if (next === "logs" || next === tab) return;
          tab = next;
          confirmRemove = false;
          message = "";
        }} />
      {/if}
    {/if}
    {#if tab === "more"}
      <div class="card">
        <h3>Recovery</h3>
        <p class="muted">If a session was interrupted, stop the display mods and return to the stock radio and screen.</p>
        <div><button disabled={busy} onclick={() => run(restoreStock)}><Icon name="refresh" size={18} /> Restore stock radio and screen</button></div>
      </div>
      <div class="card danger-zone">
        <h3>Uninstall</h3>
        <p class="muted">Restore the stock radio and screen, then remove this build’s console, receiver, helpers and display mods.</p>
        <div class="row">
          {#if confirmRemove}
            <button class="danger" disabled={busy} onclick={() => run(remove)}>Confirm removal</button>
            <button class="ghost" disabled={busy} onclick={() => confirmRemove = false}>Cancel</button>
          {:else}
            <button class="danger" disabled={busy} onclick={() => confirmRemove = true}><Icon name="trash" size={18} /> Remove TWGlass</button>
          {/if}
        </div>
      </div>
    {:else}
      <div class="card mod">
        <ModHeader name={consoleOnly ? "TWGlass console" : live ? "Analog FPV" : "TWGlass for Goggles 2"}
          version={manifest?.version ?? ""} summary={live ? undefined : "Open the menu in your goggles with or without analog video."}>
          <span class="pill" class:ok={installed} class:idle={!installed}>{installed ? "Installed" : "Not installed"}</span>
        </ModHeader>
        {#if !installed}
          <p>Install the TWGlass menu, analog receiver and display tools in temporary storage on the goggles. Keep USB connected to use the menu controls.</p>
          <p class="small muted">Starting analog temporarily changes the radio. TWGlass reads the stock images from your goggles and keeps a copy in this tab until you disconnect.</p>
          <div><button class="primary" disabled={busy || !panelBuild} onclick={() => run(install)}>
            <Icon name="download" size={18} /> Install TWGlass
          </button></div>
        {:else if live}
          <p role="status">{stopping ? "Stopping…" : message || "Starting…"}</p>
          {#if running && remote && !stopping}<G2Remote press={remote} />{/if}
          {#if !consoleOnly}<canvas bind:this={picture} aria-label="Goggles 2 analog preview"></canvas>{/if}
        {:else}
          <div class="settings">
            <section class="stack">
              <h3>TWGlass console</h3>
              <label class="control">Display path
                <select bind:value={route} disabled={busy} onchange={() => { tested = visible = false; message = ""; }}>
                  <option value="sdr-view">Fullscreen</option>
                  <option value="video0">VIDEO0 (experimental)</option>
                </select>
              </label>
              <p class="small muted">Watch for a moving white bar in both eyes. Wait for the normal screen to return.</p>
              <div><button class:primary={!tested} disabled={busy || !panelBuild} onclick={() => run(testDisplay)}>
                <Icon name="image" size={18} /> Test display · {receiver.panel.benchMs / 1000}s
              </button></div>
              {#if tested}
                <label class="check"><input type="checkbox" disabled={busy} bind:checked={visible} onchange={() => message = ""} /> I saw the moving bar in both eyes and the normal screen returned.</label>
              {/if}
              <div><button class:primary={visible} disabled={busy || !visible || !panelBuild} onclick={() => run(startConsole)}>
                <Icon name="goggles" size={18} /> Open console
              </button></div>
              <p class="small muted">Use the menu without starting the radio. No TBIE key is needed.</p>
            </section>
            <section class="stack">
              <h3>Analog FPV</h3>
              <p class="small muted">Requires stock Pigeon radio image 10.00.81.84.</p>
              <div class="fields">
                <label class="control">Receive frequency (MHz)
                  <input type="number" min={PIGEON_FREQ_MIN} max={PIGEON_FREQ_MAX} step="1" bind:value={frequency} disabled={busy} />
                </label>
                <label class="control">Input rate (FM-S8)
                  <select bind:value={rate} disabled={busy}>
                    <option value="color">Color · 15.36 MS/s</option>
                    <option value="mono">Mono · 7.68 MS/s</option>
                  </select>
                </label>
              </div>
              <label class="control">TBIE key (32 hex characters)
                <input type="password" autocomplete="off" spellcheck="false" placeholder="TBIE-2020-02" bind:value={keyInput} disabled={busy} aria-describedby="g2-key-hint" />
              </label>
              <p class="small muted" id="g2-key-hint">Use the public o-gs key from your firmware-tools checkout. It stays in this tab.</p>
              <details>
                <summary>Advanced</summary>
                <label class="check"><input type="checkbox" bind:checked={lockTables} disabled={busy} /> Pin all 5.8 GHz search tables (experimental)</label>
              </details>
            </section>
          </div>
          <div class="row start">
            <button class="primary" disabled={busy || !visible || !panelBuild} onclick={() => run(startNative)}>
              <Icon name="play" size={18} /> Start analog
            </button>
            <p class="small muted">
              {#if !tested}Test the display before starting analog.
              {:else if !visible}Confirm the display test above to continue.
              {:else}To change channels, stop and start again. The radio takes about 30 seconds to reload.{/if}
            </p>
          </div>
        {/if}
      </div>
    {/if}
  </div>
{/if}

{#snippet feedback()}
  {#if error}
    <div class="note bad" role="alert" use:reveal>
      <Icon name="alert" /> <span>{error}</span>
      {#if installed && tab === "mods"}<span class="small">For an interrupted session, open More → Recovery.</span>{/if}
    </div>
  {:else if message}
    <p class="note info" role="status">{message}</p>
  {/if}
{/snippet}

<style>
  .settings { display: grid; grid-template-columns: minmax(0, 2fr) minmax(0, 3fr); gap: 24px; }
  .settings section { align-content: start; gap: 12px; min-width: 0; }
  .settings section + section { border-left: 1px solid var(--line); padding-left: 24px; }
  .fields { display: grid; grid-template-columns: repeat(auto-fit, minmax(min(220px, 100%), 1fr)); }
  .control, select, input { min-width: 0; }
  .start { gap: 16px; border-top: 1px solid var(--line); padding-top: 16px; }
  .start p { flex: 1 1 260px; }
  canvas { width: min(100%, 80vh); justify-self: center; aspect-ratio: 4/3; background: #000; border-radius: var(--r-sm); }
  @media (max-width: 760px) {
    .settings { grid-template-columns: minmax(0, 1fr); gap: 18px; }
    .settings section + section { border: 0; padding: 18px 0 0; border-top: 1px solid var(--line); }
    .start { gap: 10px; }
  }
</style>
