<script lang="ts">
  import { onDestroy } from "svelte";
  import { asset } from "$app/paths";
  import { WebAdbDevice } from "#web/webadb.ts";
  import { targets } from "#core/targets.ts";
  import { device } from "#core/contract.ts";
  import { stockIdentity, enableAdb } from "#core/usb.ts";
  import { antennas, channels, connectReceiver, firmwareVersions, modes, type Reception } from "#mods/analog/web/n3.ts";
  import { n3Decoder } from "#mods/analog/web/n3install.ts";
  import {
    analogSettings, inspectAnalog, installAnalog, installMode, n3AnalogConfig, readAnalogLogs, readAnalogSettings, removeAnalog,
    returnToDji, setAnalogSettings, setKillSwitch, startAnalog, stopAnalog, validateAnalogManifest,
    type AnalogManifest, type AnalogState,
  } from "#mods/analog/web/n3analog.ts";
  import { recording } from "#mods/analog/web/decoder.ts";
  import Icon from "./Icon.svelte";

  type Receiver = Awaited<ReturnType<typeof WebAdbDevice.pickReceiver>>;
  const sha = import.meta.env.VITE_TG_N3_SHA256;
  const { captureMs, rate, apRate, timeoutMs } = targets.zv300.analog.decoder;
  let decoder = $state.raw<ReturnType<typeof n3Decoder>>();
  let installed = $state(false);
  let firmware = $state<string | null>(null);
  let input = $state("");
  const canPreview = $derived(input === "READY" || input === "SHARED");
  let preview = $state.raw<AbortController>();
  let receiver = $state.raw<Receiver>();
  let analogManifest = $state.raw<AnalogManifest>();
  let analogState = $state.raw<AnalogState>();
  let analogProgress = $state("");
  let settings = $state.raw<Record<string, string | null>>({});
  let logs = $state("");
  let controller = $state.raw<Awaited<ReturnType<typeof connectReceiver>>>();
  let reading = $state.raw<Reception>();
  let channel = $state("");
  let standard = $state<keyof typeof modes>("Auto");
  let antenna = $state<keyof typeof antennas>("Auto");
  let busy = $state(false), error = $state(""), message = $state("");
  const bootOn = $derived(!!analogState?.permanent && !analogState.killSwitch);
  let picture = $state<HTMLCanvasElement>();
  let captured = $state(false);
  let timer: ReturnType<typeof setTimeout>;
  let analogTimer: ReturnType<typeof setTimeout>;
  let ended = false;

  export function locked() { return busy || !!decoder || !!controller; }

  function resetAnalog() {
    clearTimeout(analogTimer);
    analogManifest = undefined;
    analogState = undefined;
    analogProgress = "";
    settings = {};
    logs = "";
  }

  function disconnect() {
    clearTimeout(timer);
    resetAnalog();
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

  async function loadAnalog(dev: Receiver) {
    try {
      const res = await fetch((asset as (p: string) => string)(n3AnalogConfig.manifest), { cache: "no-store" });
      if (!res.ok) return;
      const manifest = validateAnalogManifest(await res.json());
      if (ended || receiver !== dev) return;
      analogManifest = manifest;
      analogState = await inspectAnalog(dev, manifest);
      settings = await readAnalogSettings(dev);
      scheduleAnalog();
    } catch { /* older builds or no N3 analog bundle: the section stays hidden */ }
  }

  function scheduleAnalog() {
    clearTimeout(analogTimer);
    if (ended || !receiver || !analogManifest) return;
    analogTimer = setTimeout(async () => {
      const dev = receiver, manifest = analogManifest;
      if (!dev || !manifest) return;
      if (!busy && !analogProgress) {
        try {
          const next = await inspectAnalog(dev, manifest);
          if (receiver === dev && analogManifest === manifest) analogState = next;
        } catch { /* keep the last state while USB settles */ }
      }
      if (receiver === dev && analogManifest === manifest) scheduleAnalog();
    }, 3500);
  }

  function downloadBackup(bytes: Uint8Array) {
    const blob = new Blob([bytes.slice()], { type: "application/octet-stream" });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = "n3-gps.default.so.stock.bak";
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 4000);
  }

  // Install and the power-on switch do what ./tg install and ./tg boot on|off do (host/cli/src/n3.ts).
  async function analogAction(kind: "install" | "boot" | "return" | "remove" | "tune" | "set" | "start" | "stop" | "logs", changes: Record<string, string> = {}) {
    const dev = receiver, manifest = analogManifest;
    if (!dev || !manifest) return;
    error = message = analogProgress = "";
    busy = true;
    try {
      if (kind === "install" || kind === "boot") {
        const on = kind === "boot" && !bootOn;
        const state = analogState ?? await inspectAnalog(dev, manifest);
        const mode = kind === "install" ? installMode(state) : on && !state.permanent ? "permanent" : null;
        if (mode) {
          const root = dev.root;
          if (!root) throw new Error("The N3 log-export interface is unavailable; close other programs using the goggles and reconnect.");
          if (mode === "permanent" && state.gps !== "patched" && !confirm("Patch /vendor/lib64/gps.default.so so the receiver starts at power-on? A backup of your stock file will be downloaded and kept on the goggles. /system is not touched.")) return;
          message = "Installing N3 Analog receiver…";
          await installAnalog(dev, manifest, {
            mode,
            root,
            backup: mode === "permanent" ? downloadBackup : undefined,
            log: (p) => { analogProgress = `${p.step}/${p.total} · ${p.detail}`; },
            fetchBytes: async (entry) => {
              const res = await fetch((asset as (p: string) => string)(`${n3AnalogConfig.bundle}/${entry.path}`), { cache: "no-store" });
              if (!res.ok) throw new Error(`N3 analog file unavailable: ${entry.path}`);
              return new Uint8Array(await res.arrayBuffer());
            },
          });
        }
        if (kind === "boot") await setKillSwitch(dev, !on);
        analogState = await inspectAnalog(dev, manifest);
        const boot = analogState.permanent && !analogState.killSwitch;
        message = kind === "install"
          ? `N3 Analog installed and started. Start at power-on ${boot ? "stays on" : "is off: turn it on to have the receiver start with the goggles"}.`
          : boot ? "Start at power-on is on: the receiver starts with the goggles from the next power-on."
          : "Start at power-on is off: the receiver stays installed, the next power-on is DJI's own.";
      } else if (kind === "return") {
        await returnToDji(dev);
        await new Promise((r) => setTimeout(r, 800));
        analogState = await inspectAnalog(dev, manifest);
        message = "Returned the N3 radio to DJI O4.";
      } else if (kind === "remove") {
        if (!dev.root) throw new Error("The N3 log-export interface is unavailable.");
        if (!confirm("Remove the N3 Analog receiver and restore the stock gps.default.so? The modded UI is closed.")) return;
        await removeAnalog(dev, manifest, {
          root: dev.root,
          log: (p) => { analogProgress = `${p.step}/${p.total} · ${p.detail}`; },
        });
        analogState = await inspectAnalog(dev, manifest);
        message = "N3 Analog removed. The stock radio boot hook is restored; power-cycle if the screen did not come back.";
      } else if (kind === "tune") {
        await setAnalogSettings(dev, { channel });
        await new Promise((r) => setTimeout(r, 900));
        analogState = await inspectAnalog(dev, manifest);
        message = `Tuned ${channel}. The picture locks within a few seconds; the first analog start takes about 45 s.`;
      } else if (kind === "set") {
        await setAnalogSettings(dev, changes);
        message = "Setting applied. The goggles' menu shows it the next time it opens.";
      } else if (kind === "start" || kind === "stop") {
        if (!dev.root) throw new Error("The N3 log-export interface is unavailable.");
        await (kind === "start" ? startAnalog(dev, dev.root) : stopAnalog(dev, dev.root));
        await new Promise((r) => setTimeout(r, 1500));
        analogState = await inspectAnalog(dev, manifest);
        message = kind === "start" ? "Receiver started." : "Receiver stopped: DJI's own UI until it is started again or the next boot.";
      } else if (kind === "logs") {
        logs = await readAnalogLogs(dev, 40);
      }
      if (kind !== "logs" && kind !== "remove") settings = await readAnalogSettings(dev);
    } catch (e) {
      error = (e as Error).message;
    } finally {
      busy = false;
      analogProgress = "";
      scheduleAnalog();
    }
  }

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
          await loadAnalog(dev);
          return;
        }
        const active = await connectReceiver(dev);
        if (ended) return;
        controller = active;
        reading = active.initial;
        channel = channels.find(c => c.mhz === reading?.mhz)?.name ?? "";
        timer = setTimeout(refresh, 1200);
        await loadAnalog(dev);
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
      } else if (action === "capture") {
        show(await controller!.snapshot());
      }
    } catch (e) {
      if (action === "connect" || action === "decoder") disconnect();
      error = (e as Error).message;
    } finally { busy = false; }
  }
</script>

  {#if receiver && analogManifest}
    <div class="analog-card">
      <div class="row between">
        <strong>N3 Analog receiver · v{analogManifest.version}</strong>
        <span class="pill" class:ok={!!analogState?.installed} class:idle={!analogState?.installed}>
          {analogState?.installed ? "Installed" : "Not installed"}
        </span>
      </div>
      {#if analogState}
        <p class="small muted">
          Boot patch: {analogState.gps} · {analogState.running ? "receiver running" : "receiver stopped"}
          {#if analogState.status.link}{`· ${analogState.status.signal_db ?? "—"} dB · ${analogState.status.ant_active ?? "—"}`}{/if}
        </p>
        {#if analogState.installed}
          <div class="row between">
            <div>
              <strong>Start at power-on</strong>
              <p class="small muted">{bootOn ? "On: the receiver starts with the goggles." : "Off: after a power-off the goggles start as usual, without the receiver, until you start it here."}</p>
            </div>
            <label class="switch">
              <span class="sr">Start automatically at power-on</span>
              <!-- a failed USB operation leaves bootOn unchanged, so the browser's own toggle is undone here -->
              <input type="checkbox" role="switch" checked={bootOn} disabled={busy}
                onchange={(e) => { e.currentTarget.checked = bootOn; void analogAction("boot"); }} />
            </label>
          </div>
          <div class="fields">
            <label>Channel
              <select bind:value={channel} disabled={busy}>
                <option value="" disabled>Select</option>
                {#each channels as c}<option value={c.name}>{c.name} · {c.mhz} MHz</option>{/each}
              </select>
            </label>
            {#each Object.entries(analogSettings).filter(([id]) => id !== "mode" && id !== "channel") as [id, s] (id)}
              <label>{s.label}
                <select value={settings[id] ?? ""} disabled={busy} onchange={(e) => analogAction("set", { [id]: e.currentTarget.value })}>
                  {#if !settings[id]}<option value="" disabled>Unknown</option>{/if}
                  {#each Object.keys(s.options) as o}<option>{o}</option>{/each}
                </select>
              </label>
            {/each}
          </div>
          <p class="small muted">A setting applies when you pick it. Bandwidth restarts the radio (about 45 s).</p>
          <div class="row">
            <button class="primary" disabled={busy || !channel} onclick={() => analogAction("tune")}>Tune</button>
            <button disabled={busy} onclick={() => analogAction("return")}>Return to DJI O4</button>
            <button disabled={busy} onclick={() => analogAction(analogState?.running ? "stop" : "start")}>{analogState.running ? "Stop receiver" : "Start receiver"}</button>
            <button disabled={busy} onclick={() => analogAction("logs")}>Logs</button>
            <button disabled={busy} onclick={() => analogAction("remove")}>Remove</button>
          </div>
          <p class="small muted">Press OK or hold Up for about a second. Choose Home → Start Analog. Over the picture, open Band and channel for the quick bar. Back cancels. To return to DJI O4, select Exit Analog and press OK twice.</p>
        {:else}
          <div class="row">
            <button class="primary" disabled={busy} onclick={() => analogAction("install")}>Install</button>
          </div>
        {/if}
      {:else}
        <p class="small muted">Reading receiver state…</p>
      {/if}
      {#if analogProgress}<p class="small muted">{analogProgress}</p>{/if}
      {#if logs}<pre class="small">{logs}</pre>{/if}
      <p class="small muted">Receiver runtime from TamairNV/analog-n3 (GPL-3.0-or-later): volatile Sparrow2 RAM hooks, CP DUAL 2+3 antenna combining, CVBS decoder, in-goggles menu and display. Flat files are written to /vendor; boot auto-start additionally patches /vendor/lib64/gps.default.so after downloading and saving a stock backup. /system is never written.</p>
    </div>
  {/if}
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
        <summary>OpenN3Display or the N3 Analog receiver running?</summary>
        <p class="small muted">Use the live SHM3 receiver to tune channels and take snapshots from the browser.</p>
        <button disabled={busy} onclick={() => run("connect")}>Connect receiver</button>
      </details>
    </div>
  {/if}
  {#if message || busy}<p role="status">{busy && !preview ? (analogProgress || (decoder ? "Working with the decoder…" : "Checking goggles…")) : message}</p>{/if}
  {#if error}<p class="note bad" role="alert">{error}</p>{/if}
  <canvas hidden={!captured} bind:this={picture} aria-label={preview ? "Analog USB preview" : "Last analog snapshot"}></canvas>

<style>
  .fields { display: flex; flex-wrap: wrap; gap: 12px; }
  label { display: grid; font-size: 13px; gap: 6px; flex: 1 0 auto; }
  input { width: 100%; min-width: 0; }
  select { background: var(--surface-2); color: var(--ink); border: 1px solid var(--line); border-radius: 8px; padding: 10px; }
  .analog-card { border: 1px solid var(--line); border-radius: var(--r-sm); padding: 14px; display: grid; gap: 10px; }
  .analog-card .row.between { justify-content: space-between; align-items: center; }
  .analog-card .small { margin: 0; }
  pre { max-height: 18rem; overflow: auto; white-space: pre-wrap; }
  canvas { width: 100%; height: auto; aspect-ratio: 4/3; border-radius: var(--r-sm); }
</style>
