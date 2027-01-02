<script lang="ts">
  import { onDestroy } from "svelte";
  import { beforeNavigate } from "$app/navigation";
  import { asset } from "$app/paths";
  import { holdBusyLock } from "#web/app.svelte.ts";
  import { standaloneSession } from "#web/connection.svelte.ts";
  import { WebAdbDevice } from "#web/webadb.ts";
  import { targets } from "#core/targets.ts";
  import { sha256Hex } from "#core/bundle.ts";
  import { VERSION } from "#web/site.ts";
  import avatarConfig from "#mods/avatar/contract.json" with { type: "json" };
  import { startN3HDZero, runN3HDZeroLive, validateHDZeroManifest, type HDZeroManifest } from "#mods/hdzero/web/n3.ts";
  import { device } from "#core/contract.ts";
  import { stockIdentity, enableAdb } from "#core/usb.ts";
  import { antennas, channels, checkModel, connectReceiver, firmwareVersions, modes, type Reception } from "#mods/analog/web/n3.ts";
  import { n3Decoder } from "#mods/analog/web/n3install.ts";
  import {
    activeAntenna, allFour, analogSettings, canRequestFour, fourNotice, inspectAnalog, installAnalog, installMode,
    n3AnalogConfig, n3AvatarBlock, n3AvatarStatus, n3RuntimeBlock, n3VideoStatus, readAnalogLogs, readAnalogSettings, readAnalogStatus, removeAnalog,
    returnToDji, setAnalogSettings, setKillSwitch, startAnalog, stopAnalog, validateAnalogManifest,
    type AnalogManifest, type AnalogState,
  } from "#mods/analog/web/n3analog.ts";
  import { recording } from "#mods/analog/web/decoder.ts";
  import Icon from "./Icon.svelte";
  import BootControl from "./BootControl.svelte";
  import DeviceStatus from "./DeviceStatus.svelte";
  import ModHeader from "./ModHeader.svelte";
  import N3CameraProfiles from "./N3CameraProfiles.svelte";
  import OverviewTabs from "./OverviewTabs.svelte";
  import VideoStatus from "./VideoStatus.svelte";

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
  let standardManifest = $state.raw<AnalogManifest>();
  let hdManifest = $state.raw<HDZeroManifest>();
  let wantHDZero = $state(false);
  let analogState = $state.raw<AnalogState>();
  const hdInstalled = $derived(!!analogState?.installed && !!hdManifest && analogManifest === hdManifest);
  const hd = targets.zv300.hdzeroReplay;
  let analogProgress = $state("");
  let settings = $state.raw<Record<string, string | null>>({});
  let logs = $state("");
  let saved = $state(false);
  let tab = $state<"mods" | "logs" | "more">("mods");
  let confirmRemove = $state(false);
  let lost = $state(false);
  const phase = $derived(lost ? "lost" : analogState?.installed && !analogState.switching ? analogState.running ? "running" : "stopped" : "ready");
  const video = $derived(analogState && n3VideoStatus(analogState));
  const onboard = $derived(analogState?.status.die === "Sparrow2-HDZero-RX" && /^hdz_onboard=1$/m.test(analogState.statusText));
  const avatarBlock = $derived(analogState && n3AvatarBlock(analogState));
  const avatarActive = $derived(video?.mode === "Avatar");
  const receiverBusy = $derived(!!avatarBlock || video?.mode === "HDZero");
  const runtimeBlock = $derived(analogState && n3RuntimeBlock(analogState));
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
  let writing = false;

  // The receiver needs the USB session through verification and cleanup.
  // SvelteKit also invokes this hook on reload and when leaving the site.
  beforeNavigate(({ cancel }) => {
    if (writing) cancel();
  });

  export function connected() { return !!analogState || !!decoder || !!controller; }
  export function locked() { return busy || connected(); }

  $effect(() => {
    standaloneSession.connected = connected();
    standaloneSession.running = phase === "running";
    standaloneSession.busy = busy;
  });

  function selectTab(next: typeof tab) {
    if (busy || next === tab) return;
    tab = next;
    confirmRemove = captured = false;
    message = "";
    if (next === "logs") void analogAction("logs");
    if (next === "more" && decoder && !avatarBlock) void run("probe");
  }

  function resetAnalog() {
    clearTimeout(analogTimer);
    analogManifest = undefined;
    standardManifest = hdManifest = undefined;
    wantHDZero = false;
    analogState = undefined;
    analogProgress = "";
    settings = {};
    saved = false;
    logs = "";
  }

  function disconnect() {
    clearTimeout(timer);
    resetAnalog();
    tab = "mods";
    lost = confirmRemove = false;
    channel = "";
    standard = antenna = "Auto";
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
  onDestroy(() => {
    ended = true;
    if (!writing) disconnect();
    standaloneSession.connected = standaloneSession.running = standaloneSession.busy = false;
  });

  function finishAction() {
    writing = busy = false;
    if (ended) disconnect();
  }

  async function loadAnalog(dev: Receiver) {
    const res = await fetch((asset as (p: string) => string)(n3AnalogConfig.manifest), { cache: "no-store" });
    if (!res.ok) return; // Older sites may only have the standalone USB decoder.
    const standard = validateAnalogManifest(await res.json());
    const alt = await fetch((asset as (p: string) => string)(hd.manifest), { cache: "no-store" });
    const bench = alt.ok ? validateHDZeroManifest(await alt.json(), standard) : undefined;
    let manifest = standard;
    let state = await inspectAnalog(dev, standard);
    if (bench && state.installState === "different") {
      const next = await inspectAnalog(dev, bench);
      if (next.installed) { manifest = bench; state = next; }
    }
    const config = state.installed ? await readAnalogSettings(dev, state) : {};
    if (ended || receiver !== dev) return;
    standardManifest = standard;
    hdManifest = bench;
    wantHDZero = !!bench && (manifest === bench || state.previousHDZero);
    analogManifest = manifest;
    analogState = state;
    settings = config;
    scheduleAnalog();
  }

  function scheduleAnalog() {
    clearTimeout(analogTimer);
    if (ended || !receiver || !analogManifest) return;
    const poll = setTimeout(async () => {
      const dev = receiver, manifest = analogManifest;
      if (!dev || !manifest) return;
      if (!busy && !document.hidden) {
        try {
          const next = await inspectAnalog(dev, manifest);
          const config = next.installed ? await readAnalogSettings(dev, next) : {};
          // A write or a different USB session may have superseded this request.
          if (receiver !== dev || busy || poll !== analogTimer) return;
          if (hdManifest && next.previousHDZero && !analogState?.previousHDZero) wantHDZero = true;
          analogState = next;
          settings = config;
          saved = false;
          lost = false;
        } catch {
          if (receiver === dev && !busy && poll === analogTimer) lost = true;
        }
      }
      if (receiver === dev && poll === analogTimer) scheduleAnalog();
    }, 3500);
    analogTimer = poll;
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
  type AnalogAction = "install" | "boot" | "return" | "remove" | "set" | "start" | "stop" | "logs" | "hdzero" | "hdzero-live";
  function analogAction(kind: AnalogAction, changes: Record<string, string> = {}) {
    return holdBusyLock(() => applyAnalog(kind, changes));
  }

  async function applyAnalog(kind: AnalogAction, changes: Record<string, string>) {
    const dev = receiver;
    const manifest = kind === "install" ? (wantHDZero ? hdManifest : standardManifest) : analogManifest;
    if (!dev || !manifest || !analogState || busy || lost || ended) return;
    if (kind !== "logs" && analogState.switching) return;
    if (receiverBusy && kind !== "return" && kind !== "logs") return;
    if (avatarBlock && !avatarActive && kind === "return") return;
    const isHDZero = kind === "hdzero" || kind === "hdzero-live";
    if (kind === "install") {
      if (analogState.installState === "unknown") return;
      if (analogState.installState !== "missing" && !confirm("Replace the N3 receiver with " +
          (wantHDZero ? "Analog + HDZero" : "Analog FPV") + " and restart it? Keep the aircraft off.")) return;
    } else if (isHDZero) {
      const session = kind === "hdzero-live" ? "The goggles will continue receiving after USB disconnects. Exit with Back, then OK twice." : "Keep USB connected until DJI mode returns.";
      if (!hdInstalled || video?.mode !== "DJI" || !confirm("Confirm the aircraft is disarmed and on the bench. HDZero interrupts DJI video and control. " + session + " Start now?")) return;
    } else if (kind !== "logs" && !analogState.installed) return;
    if (kind === "set" && changes.antennas === allFour && !confirm(fourNotice + " Request all four?")) return;
    clearTimeout(analogTimer);
    error = message = analogProgress = "";
    saved = false;
    busy = true;
    writing = kind !== "logs";
    try {
      if (kind === "install" || kind === "boot") {
        const on = kind === "boot" && !bootOn;
        const state = analogState;
        const mode = kind === "install" ? installMode(state) : on && !state.permanent ? "permanent" : null;
        if (mode) {
          const root = dev.root;
          if (!root) throw new Error("The N3 log-export interface is unavailable; close other programs using the goggles and reconnect.");
          if (mode === "permanent" && state.gps !== "patched" && !confirm("Patch /vendor/lib64/gps.default.so so the receiver starts at power-on? A backup of your stock file will be downloaded and kept on the goggles. /system is not touched.")) return;
          const bundle = manifest === hdManifest ? hd.bundle : n3AnalogConfig.bundle;
          message = "Installing N3 receiver…";
          await installAnalog(dev, manifest, {
            mode,
            root,
            backup: mode === "permanent" ? downloadBackup : undefined,
            log: (p) => { analogProgress = `${p.step}/${p.total} · ${p.detail}`; },
            fetchBytes: async (entry) => {
              const res = await fetch((asset as (p: string) => string)(`${bundle}/${entry.path}`), { cache: "no-store" });
              if (!res.ok) throw new Error(`N3 analog file unavailable: ${entry.path}`);
              return new Uint8Array(await res.arrayBuffer());
            },
          });
        }
        if (kind === "boot") await setKillSwitch(dev, !on);
        analogState = await inspectAnalog(dev, manifest);
        if (!analogState.installed) throw new Error("Could not verify the installed receiver files.");
        analogManifest = manifest;
        const boot = analogState.permanent && !analogState.killSwitch;
        if (kind === "boot" && boot !== on) throw new Error("Could not verify start at power-on. Check the receiver status.");
        message = kind === "install" ? manifest === hdManifest ? "Analog and HDZero installed. You can start HDZero from Mods on the goggles." : "Analog FPV installed." : "";
      } else if (kind === "hdzero-live") {
        message = "Starting HDZero on the goggles…";
        await startN3HDZero(dev);
        analogState = await inspectAnalog(dev, manifest);
        message = "N3 accepted the request. Check the picture in the goggles.";
      } else if (kind === "hdzero" && hdManifest) {
        const { decoder } = hdManifest;
        message = "Checking the HDZero decoder…";
        const res = await fetch((asset as (p: string) => string)(`${hd.bundle}/hdzero-decode`), { cache: "no-store" });
        if (!res.ok) throw new Error("N3 HDZero decoder unavailable. Reload the site.");
        const exe = new Uint8Array(await res.arrayBuffer());
        if (exe.length !== decoder.size || await sha256Hex(exe) !== decoder.sha256)
          throw new Error("N3 HDZero decoder checksum mismatch. Reload the site.");
        message = "Starting HDZero on L4. Keep USB connected until DJI mode returns.";
        const r = await runN3HDZeroLive(dev, exe);
        message = `HDZero ${r.live ? r.mode : "stopped"} · ${r.published} frames submitted · ${r.gaps} gaps. DJI mode restored on ${r.restoredChannel}.`;
      } else if (kind === "return") {
        const exitingAvatar = avatarActive;
        await returnToDji(dev);
        await new Promise((r) => setTimeout(r, 800));
        analogState = await inspectAnalog(dev, manifest);
        message = exitingAvatar ? "" : "DJI O4 requested. The receiver stays running.";
      } else if (kind === "remove") {
        if (!dev.root) throw new Error("The N3 log-export interface is unavailable.");
        if (!confirmRemove) return;
        await removeAnalog(dev, manifest, {
          root: dev.root,
          log: (p) => { analogProgress = `${p.step}/${p.total} · ${p.detail}`; },
        });
        confirmRemove = false;
        analogState = await inspectAnalog(dev, manifest);
        if (analogState.gps !== "stock" || analogState.installState !== "missing")
          throw new Error("Could not verify receiver removal and stock boot restoration. Reconnect and check the receiver status.");
        message = "N3 Analog removed. The stock boot library is restored. Power-cycle the goggles if the screen stays blank.";
        analogManifest = standardManifest;
        wantHDZero = false;
        tab = "mods";
      } else if (kind === "set") {
        await setAnalogSettings(dev, changes);
        if (changes.channel || changes.mode || changes.antennas) {
          await new Promise((resolve) => setTimeout(resolve, 900));
          const { status, text, running, switching } = await readAnalogStatus(dev);
          analogState = { ...analogState, status, statusText: text, running, switching };
          message = changes.antennas ? "Antenna setting requested. Check the active antenna during video." :
            changes.channel ? `Requested channel ${changes.channel}.` : "Analog mode requested.";
        }
      } else if (kind === "start" || kind === "stop") {
        if (!dev.root) throw new Error("The N3 log-export interface is unavailable.");
        // The goggles may have started a radio switch since the last poll.
        analogState = await inspectAnalog(dev, manifest);
        if (!analogState.installed || analogState.running !== (kind === "stop") || n3RuntimeBlock(analogState)) return;
        await (kind === "start" ? startAnalog(dev, dev.root) : stopAnalog(dev, dev.root));
        await new Promise((r) => setTimeout(r, 1500));
        analogState = await inspectAnalog(dev, manifest);
        message = kind === "start" ? "Start requested." : "Stop requested. The receiver status can take a few seconds to update.";
      } else if (kind === "logs") {
        logs = await readAnalogLogs(dev, 40);
      }
      if (kind !== "logs" && analogState.installed) settings = await readAnalogSettings(dev, analogState);
      if (kind === "set" && !changes.channel && !changes.mode) {
        if (Object.entries(changes).some(([id, value]) => settings[id] !== value))
          throw new Error("The goggles did not confirm the new setting.");
        saved = true;
      }
    } catch (e) {
      message = "";
      error = (e as Error).message;
    } finally {
      finishAction();
      analogProgress = "";
      scheduleAnalog();
    }
  }

  async function refresh() {
    const active = controller;
    if (!active) return;
    const previous = reading;
    try {
      if (!busy) {
        const next = await active.status();
        if (active !== controller) return;
        if (!busy && reading === previous) {
          if (next.mode !== 1 || next.sequence === previous?.sequence) throw new Error("Analog feed stopped. Reconnect when the receiver is running.");
          reading = next;
        }
      }
    } catch (e) {
      // An earlier poll must not close the USB session during or after a retune.
      if (active === controller && !busy && reading === previous) {
        disconnect();
        error = (e as Error).message;
        return;
      }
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

  async function probeDecoder(dev: Receiver) {
    if (typeof VideoFrame === "undefined")
      throw new Error("USB preview needs WebCodecs. Use a recent Chrome or Edge.");
    const local = n3Decoder(dev, sha);
    const status = await local.status();
    const source = await local.input(status.installed);
    if (ended || receiver !== dev) return;
    installed = status.installed;
    input = source;
    decoder = local;
  }

  type UsbAction = "check" | "enable" | "connect" | "apply" | "capture" | "manage" | "probe" | "install" | "test" | "recording" | "remove";
  function run(action: UsbAction, file?: File) {
    return holdBusyLock(() => runUsb(action, file));
  }

  async function runUsb(action: UsbAction, file?: File) {
    if (busy || ended) return;
    error = message = "";
    busy = true;
    writing = action === "enable" || action === "apply" || action === "install" || action === "remove";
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
          ? "USB debugging is already on. Choose Connect."
          : "USB debugging enabled for this session; it ends at power-off. Choose Connect.";
      } else if (action === "manage" || action === "connect") {
        const dev = await WebAdbDevice.pickReceiver();
        if (ended) { await dev.close(); return; }
        receiver = dev;
        if (action === "manage") {
          firmware = (await checkModel(dev)).firmware;
          await loadAnalog(dev);
          if (!ended && !analogState) await probeDecoder(dev);
          return;
        }
        // The optional SHM3 client uses its own receiver. Do not offer two sets of tuning controls.
        const active = await connectReceiver(dev);
        if (ended) return;
        controller = active;
        reading = active.initial;
        channel = channels.find(c => c.mhz === reading?.mhz)?.name ?? "";
        timer = setTimeout(refresh, 1200);
      } else if (action === "probe") {
        decoder = undefined;
        await probeDecoder(receiver!);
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
      if (action === "connect" || action === "manage") disconnect();
      error = (e as Error).message;
    } finally { finishAction(); }
  }
</script>

{#if connected()}
  <div class="stack">
    <DeviceStatus {phase} {busy} adb disconnect={() => {
      disconnect();
      message = "Disconnected. The mods and settings on the goggles are unchanged.";
    }}>
      {#snippet summary()}
        {#if lost}The goggles stopped responding. Check the USB cable. TWGlass will retry automatically.
        {:else if analogState?.switching}{runtimeBlock}
        {:else if avatarBlock}{avatarBlock}
        {:else if onboard && /^hdz_tuning=1$/m.test(analogState?.statusText ?? "")}Starting HDZero. Wait for the receiver to finish.
        {:else if onboard && !analogState?.running}Waiting for the HDZero receiver to respond.
        {:else if onboard}HDZero runs on the goggles. Check the picture before disconnecting USB.
        {:else if video?.mode === "HDZero"}USB diagnostic active. Keep USB connected until DJI mode returns.
        {:else if controller}Connected to the live receiver for snapshots and tuning.
        {:else if !analogManifest}USB preview only. This build has no N3 Analog bundle.
        {:else if runtimeBlock && analogState?.installed}{runtimeBlock}
        {:else if phase === "running"}On the goggles, press Left for TWGlass{video?.mode === "Analog" ? " or OK for Analog FPV" : ""}.
        {:else if phase === "stopped"}The goggles show their normal menu. Start the mods to use Analog FPV.
        {:else}Choose your N3 mods. Keep the aircraft disarmed.{/if}
      {/snippet}
      {#snippet actions()}
        {#if lost}
          <button class="primary" disabled={busy} onclick={() => { disconnect(); void run("manage"); }}><Icon name="plug" size={18} /> Reconnect</button>
        {:else if phase === "running" && !onboard && !receiverBusy}
          <button disabled={busy || !!runtimeBlock} onclick={() => analogAction("stop")}><Icon name="stop" size={18} /> Stop</button>
        {:else if phase === "stopped"}
          <button class="primary" disabled={busy || !!runtimeBlock} onclick={() => analogAction("start")}><Icon name="play" size={18} /> Start mods</button>
        {/if}
      {/snippet}
      {#snippet chips()}
        <span class="chip"><Icon name="goggles" size={15} /> Goggles N3</span>
        {#if !controller}
          <span class="chip" class:warn={!firmware}><Icon name={firmware ? "check" : "alert"} size={15} /> Firmware {firmware ?? "unknown"}</span>
        {/if}
        <span class="chip"><Icon name="chip" size={15} /> TWGlass {VERSION}</span>
      {/snippet}
      {#if analogState?.installed && !lost}
        <BootControl checked={bootOn} disabled={busy || analogState.switching || receiverBusy} toggle={() => analogAction("boot")}>
          {#snippet summary()}
            {bootOn ? "On. The receiver starts with the goggles." : analogState?.killSwitch ? "Off. The N3 launcher also blocks manual starts." : "Off. The goggles start in DJI mode until you start the mods here."}
          {/snippet}
        </BootControl>
      {/if}
    </DeviceStatus>
    {@render feedback()}
    {#if analogManifest && analogState}
      <OverviewTabs {tab} select={selectTab} disabled={busy || lost} />
      {#if !lost}
        {#if tab === "logs"}
          <div class="card">
            <div class="row between">
              <h3>Analog FPV logs</h3>
              <button disabled={busy} onclick={() => analogAction("logs")}><Icon name="refresh" size={18} /> Refresh</button>
            </div>
            <pre class="log">{logs || (busy ? "Reading logs…" : "No logs yet.")}</pre>
          </div>
        {:else if tab === "more"}
          {#if sha && !avatarBlock}
            <div class="card">
              {#if decoder}
                {@render usbDecoder()}
              {:else}
                <h3>USB preview</h3>
                <p class="small muted">Check the video input, test the decoder or preview a recording. Bench use only.</p>
                <div><button disabled={busy} onclick={() => run("probe")}>Check video input</button></div>
              {/if}
            </div>
          {/if}
          <div class="card">
            <h3>Receiver details</h3>
            <p class="small muted">Build {targets.zv300.incremental} · Boot patch {analogState.gps}</p>
            {@render details()}
          </div>
          {#if analogState.installed && !analogState.switching && !receiverBusy}
            <div class="card danger-zone">
              <h3>Uninstall</h3>
              <p class="muted">Stop the N3 receiver, remove its mods and restore the stock boot hook.</p>
              {#if confirmRemove}
                <div class="row">
                  <button class="danger" disabled={busy} onclick={() => analogAction("remove")}>Uninstall N3 mods</button>
                  <button class="ghost" disabled={busy} onclick={() => (confirmRemove = false)}>Cancel</button>
                </div>
              {:else}
                <div><button class="danger" disabled={busy} onclick={() => (confirmRemove = true)}><Icon name="trash" size={18} /> Uninstall…</button></div>
              {/if}
            </div>
          {/if}
        {:else}
          {@const unverified = analogState.installState === "unknown"}
          {#if firmware === targets.zv300.firmware && (avatarBlock || analogManifest.entries.some(e => e.role === "vendor" && e.path === avatarConfig.avatar_n3.binary))}
            {@const status = n3AvatarStatus(analogState)}
            {@const ok = avatarActive || status === "Ready"}
            <div class="card mod">
              <ModHeader name="Open Avatar" version="N3" alpha summary="Walksnail Avatar · 5.8 GHz · Bench only">
                <span class="pill" class:ok class:idle={!ok} role="status">{status}</span>
              </ModHeader>
              {#if analogState.switching}
                <p class="small muted">Wait for the goggles to finish switching video sources.</p>
              {:else if avatarBlock && !avatarActive}
                <p class="note warn" role="alert">{avatarBlock}</p>
              {:else if unverified && !avatarActive}
                <p class="small muted">Reconnect the goggles to verify the receiver files before using Open Avatar.</p>
              {:else}
                <p class="note warn">Keep the aircraft off. Open Avatar stops DJI O4 video and control and transmits on 5.8 GHz.</p>
                {#if avatarActive}
                  <p class="small muted">Confirm Start on the goggles. Press OK → Bind VTX to pair. Press Up for the quick bar. Hold Back to exit and wait for DJI O4.</p>
                  {#if analogState.installed}
                    <div class="row">
                      <button class="primary" disabled={busy} onclick={() => analogAction("return")}>
                        <Icon name="stop" size={18} /> Exit Open Avatar
                      </button>
                    </div>
                  {/if}
                {:else if !analogState.installed}
                  <p class="small muted">{analogState.installState === "different" ? "Update" : "Install"} the receiver under <strong>Analog FPV</strong> below. Both packages include Open Avatar. It starts only when you confirm on the goggles.</p>
                {:else if !analogState.running}
                  <p class="small muted">Start the mods above to use Open Avatar on the goggles.</p>
                {:else if status === "Unavailable"}
                  <p class="small muted">The receiver does not report Open Avatar support. Restart the goggles and reconnect.</p>
                {:else if status === "Paused"}
                  <p class="small muted">Return to DJI O4, turn off the aircraft and stop recording before opening Open Avatar.</p>
                {:else}
                  <p class="small muted">On the goggles, open <strong>Left → Mods → Open Avatar</strong> or <strong>Switch Aircraft → OPEN AVATAR</strong>. The prompt defaults to Cancel. Confirm to start.</p>
                {/if}
              {/if}
            </div>
          {/if}
          {#if hdManifest}
            <div class="card mod">
              <ModHeader name="HDZero FPV" version="Beta" summary="N3 · 17 channels · CPU · 540p60 Narrow">
                <span class="pill" class:ok={hdInstalled} class:idle={!hdInstalled}>{unverified ? "Unavailable" : hdInstalled ? "Installed" : analogState.previousHDZero ? "Update available" : "Optional"}</span>
              </ModHeader>
              {#if unverified}
                <p class="small muted">TWGlass couldn't verify the receiver shared with Analog FPV. Reconnect the goggles to check again.</p>
              {:else if avatarBlock}
                <p class="small muted">HDZero controls are paused until DJI O4 returns.</p>
              {:else if analogState.switching}
                <p class="small muted" role="status">HDZero controls are paused while the goggles switch video sources.</p>
              {:else}
                <p class="small muted">After installation, unplug USB and open <strong>Left → Mods → HDZero FPV</strong> on the goggles. Press OK twice to start. Up opens the channels and Search, Back the exit. Bench only: the N3 does not report an armed aircraft.</p>
                <label class="check">
                  <input type="checkbox" bind:checked={wantHDZero} disabled={busy || analogState.switching || video?.mode === "HDZero"} />
                  Include HDZero with Analog FPV
                </label>
                {#if onboard || video?.mode === "HDZero"}
                  {#if analogState.installed}
                    <div class="row">
                      <button class="primary" disabled={busy || analogState.switching} onclick={() => analogAction("return")}>
                        <Icon name="stop" size={18} /> Stop HDZero
                      </button>
                    </div>
                  {/if}
                  <p class="small muted">To exit from the goggles, tap Back, then press OK twice.</p>
                {:else if analogState.installed && wantHDZero !== hdInstalled}
                  <button class="primary" disabled={busy || analogState.switching || video?.mode === "Analog"} onclick={() => analogAction("install")}>
                    {wantHDZero ? "Add HDZero" : "Remove HDZero"}
                  </button>
                {:else if hdInstalled}
                  <div class="row">
                    <button class="primary" disabled={busy || video?.mode !== "DJI"} onclick={() => analogAction("hdzero-live")}>
                      <Icon name="play" size={18} /> Start HDZero
                    </button>
                    <button disabled={busy || video?.mode !== "DJI"} onclick={() => analogAction("hdzero")}>
                      USB test · {targets.zv300.analog.decoder.panel.benchMs / 1000} seconds
                    </button>
                  </div>
                {/if}
                {#if analogState.installed && !onboard && video?.mode !== "DJI" && video?.mode !== "HDZero" && (wantHDZero || hdInstalled)}
                  <p class="small muted">{analogState.running ? "Return to DJI O4 below before changing or testing HDZero." : "Start the mods to test HDZero."}</p>
                {/if}
              {/if}
            </div>
          {/if}
          <div class="card mod">
            <ModHeader name="Analog FPV" version={analogManifest.version} summary="Tune the receiver and adjust the picture in the goggles.">
              {#if saved && analogState.running}
                <span class="pill ok" role="status"><Icon name="check" size={14} /> Saved</span>
              {:else if onboard || receiverBusy}
                <span class="pill idle">{analogState.switching ? "Switching" : "Paused"}</span>
              {:else if analogState.installed}
                <span class="pill" class:ok={analogState.running} class:idle={!analogState.running}>{analogState.switching ? "Switching" : analogState.running ? "Auto-saves" : "Stopped"}</span>
              {/if}
            </ModHeader>
            {#if avatarBlock}
              <p class="small muted">Analog controls are paused until DJI O4 returns.</p>
            {:else if onboard || video?.mode === "HDZero"}
              <p class="small muted">{analogState.switching ? "Analog controls are paused during the switch." : "Stop HDZero to use Analog FPV."}</p>
            {:else if analogState.installed && video}
              {@const status = analogState.status}
              <VideoStatus name="N3 Analog" live={video.live} label={video.label} channel={video.channel}
                metrics={video.live ? [
                  { label: "Signal", value: status.signal_db != null ? `${status.signal_db} dB` : "—" },
                  { label: "Antenna", value: activeAntenna(status) },
                  { label: "Bandwidth", value: status.rx_mhz ? `${status.rx_mhz} MHz` : "—" },
                  { label: "Decode time", value: status.dec_us != null ? `${(status.dec_us / 1000).toFixed(2)} ms` : "—",
                    title: "Mean decoder time per field" },
                  { label: "Frame rate", value: status.fps != null ? `${status.fps} fps` : "—" },
                ] : undefined} />
              {#if analogState.running}
                <div class="row">
                  <button class="primary" disabled={busy || video.mode === "Analog"} onclick={() => analogAction("set", { mode: "Analog" })}>Start Analog</button>
                  <button disabled={busy || video.mode === "DJI"} onclick={() => analogAction("return")}>Return to DJI O4</button>
                </div>
                <p class="small muted">Picking a channel starts Analog, which takes about 5 seconds.</p>
                <N3CameraProfiles {settings} disabled={busy || analogState.switching}
                  apply={(changes) => analogAction("set", changes)} />
                <div class="fields">
                  {#each Object.entries(analogSettings).filter(([id]) => id !== "mode") as [id, setting] (id)}
                    {@const current = settings[id] ?? ""}
                    {#if current && setting.options.On && setting.options.Off}
                      <label class="check"><input type="checkbox" checked={current === "On"} disabled={busy} onchange={(e) => {
                        const value = e.currentTarget.checked ? "On" : "Off";
                        e.currentTarget.checked = current === "On";
                        void analogAction("set", { [id]: value });
                      }} /> {setting.label}</label>
                    {:else}
                      <label class="small control">{setting.label}
                        <select value={current} disabled={busy || (id === "antennas" && current === allFour && status.recording === 1)} onchange={(e) => {
                          const value = e.currentTarget.value;
                          e.currentTarget.value = current;
                          void analogAction("set", { [id]: value });
                        }}>
                          {#if !current || !setting.options[current]}
                            <option value={current} disabled>{current || (id === "channel" ? "Select" : "Not set")}</option>
                          {/if}
                          {#if id === "channel"}
                            {#each channels as c (c.name)}<option value={c.name}>{c.name} · {c.mhz} MHz</option>{/each}
                          {:else}
                            {#each Object.keys(setting.options) as option (option)}
                              {@const four = id === "antennas" && option === allFour}
                              <option value={option} disabled={four && !canRequestFour(status)}>{four ? "All four (bench)" : option}</option>
                            {/each}
                          {/if}
                        </select>
                      </label>
                    {/if}
                  {/each}
                </div>
                {#if settings.antennas === allFour}
                  <p class="small muted">{fourNotice}</p>
                {/if}
                <p class="small muted save-hint">Changes are saved to the goggles immediately. During video, tap Up for the quick bar or Back for Exit Analog. Press OK twice to confirm exit.</p>
              {/if}
            {:else if analogState.installState === "unknown"}
              <p class="note warn">The receiver files could not be verified. Reconnect and check the goggles before changing them.</p>
            {:else}
              {@const update = analogState.installState === "different"}
              {#if update}<p class="note warn">{analogState.previousHDZero ? "A different build of Analog + HDZero is installed." : "A different receiver build is installed."} Updating replaces its files and restarts the receiver.</p>{/if}
              {@render details()}
              <div><button class="primary" disabled={busy || analogState.switching} onclick={() => analogAction("install")}><Icon name="download" size={18} /> {update ? "Update" : "Install"} {wantHDZero ? "Analog + HDZero" : "Analog FPV"}</button></div>
            {/if}
          </div>
        {/if}
      {/if}
    {:else if controller && reading}
      <div class="card">
        <VideoStatus name="Internal receiver" label={reading.standard ?? "No video"}
          channel={`${reading.mhz} MHz`} live={reading.picture} metrics={[
            { label: "Signal", value: `${reading.db} dB` },
            { label: "Sync", value: `${reading.sync}%` },
          ]} />
        <div class="fields">
          <label class="small control">Channel
            <select bind:value={channel} disabled={busy}>
              <option value="" disabled>Select</option>
              {#each channels as c}<option value={c.name}>{c.name} · {c.mhz} MHz</option>{/each}
            </select>
          </label>
          <label class="small control">Standard
            <select bind:value={standard} disabled={busy}>
              {#each Object.keys(modes) as m}<option>{m}</option>{/each}
            </select>
          </label>
          <label class="small control">Antenna
            <select bind:value={antenna} disabled={busy}>
              {#each Object.keys(antennas) as a}<option>{a}</option>{/each}
            </select>
          </label>
        </div>
        <p class="small muted">Apply sends all three settings and may interrupt video. Keep the aircraft disarmed. Use the goggles to return to DJI.</p>
        <div class="row">
          <button class="primary" disabled={busy || !channel} onclick={() => run("apply")}>Apply</button>
          <button disabled={busy || !reading.picture} onclick={() => run("capture")}>Snapshot</button>
        </div>
      </div>
    {:else if decoder}
      <div class="card">{@render usbDecoder()}</div>
    {/if}
    <canvas hidden={!captured} bind:this={picture} aria-label={preview ? "Analog USB preview" : "Last analog snapshot"}></canvas>
  </div>
{:else}
  <ol class="how">
    <li>Switch the goggles on and connect a USB data cable.</li>
    <li>Check build {targets.zv300.incremental} and authorize USB debugging.</li>
    <li>Choose <strong>Connect</strong> for Analog FPV, Open Avatar (alpha) and optional HDZero video.</li>
  </ol>
  <button class="primary big" disabled={busy} onclick={() => run("manage")}><Icon name="plug" /> {busy ? "Connecting…" : "Connect"}</button>
  {@render feedback()}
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

{#snippet feedback()}
  {#if message || busy}
    <p role="status" class="note info">{analogProgress || message || "Working with the goggles…"}</p>
  {/if}
  {#if error}<p class="note bad" role="alert">{error}</p>{/if}
{/snippet}

{#snippet details()}
  <p class="small muted">Analog FPV uses the TamairNV/analog-n3 receiver (GPL-3.0-or-later). Installing writes receiver files to /vendor. Enabling start at power-on backs up and patches /vendor/lib64/gps.default.so. The installer leaves /system unchanged.</p>
{/snippet}

{#snippet usbDecoder()}
  <div class="row between">
    <strong>TWGlass decoder</strong>
    <span class="pill" class:ok={installed} class:idle={!installed}>{installed ? "Installed" : "Not installed"}</span>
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
    <label class="small control">Recording (.bbd, .cs16, .iq8x4 or .phase8)
      <input type="file" disabled={busy} accept=".bbd,.cs16,.iq8x4,.phase8" onchange={(e) => {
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
  </div>
{/snippet}

<style>
  .fields { display: grid; grid-template-columns: repeat(auto-fit, minmax(min(190px, 100%), 1fr)); }
  .fields label, select { min-width: 0; }
  canvas { width: 100%; height: auto; aspect-ratio: 4/3; border-radius: var(--r-sm); }
</style>
