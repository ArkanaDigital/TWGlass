<script lang="ts">
  import { app, type ConnectStage } from "#web/app.svelte.ts";
  import { firmware } from "#core/contract.ts";
  import Icon from "./Icon.svelte";
  import N3 from "./N3.svelte";
  import G2 from "./G2.svelte";
  import { targets, type Platform } from "#core/targets.ts";

  const models: Platform[] = ["zv902", "zv300", "zv900"];
  let model = $state<Platform>("zv902");
  let session = $state<{ locked(): boolean; connected?(): boolean }>();
  const overview = $derived(!!session?.connected?.());
  const locked = $derived(!!app.busy || !!session?.locked());

  function select(id: Platform) {
    if (locked || id === model) return;
    model = id;
    app.lost = app.needClick = false;
    app.error = app.claimError = null;
  }

  function navigate(event: KeyboardEvent) {
    if (locked) return;
    const i = models.indexOf(model);
    const n = models.length;
    const next = event.key === "ArrowRight" ? (i + 1) % n : event.key === "ArrowLeft" ? (i + n - 1) % n
      : event.key === "Home" ? 0 : event.key === "End" ? n - 1 : -1;
    if (next < 0) return;
    event.preventDefault();
    select(models[next]);
    document.getElementById(`tab-${model}`)?.focus();
  }

  const ua = typeof navigator !== "undefined" ? navigator.userAgent : "";
  const mobile = /iPhone|iPad|iPod|Android/.test(ua);
  const tap = mobile ? "tap" : "click";
  const stages: [ConnectStage, string][] = [
    ["usb", "Unlocking the goggles' USB access"],
    ["waiting", "Waiting for the goggles to reconnect"],
    ["reading", "Reading what's on the goggles"],
  ];
  const at = $derived(stages.findIndex(([k]) => k === app.stage));
  const connecting = $derived(app.screen === "connecting");
</script>

<div class="setup" class:overview>
  <div class="art" aria-hidden="true">
    <svg viewBox="0 0 480 370" fill="none" stroke-linejoin="round" stroke-linecap="round">
      <defs>
        <linearGradient id="metal" x2=".9" y2=".9">
          <stop stop-color="#ffe4b6" /><stop offset=".6" stop-color="#dfac67"/><stop offset="1" stop-color="#87603f"/>
        </linearGradient>
        <linearGradient id="visor" x2=".36" y2="1">
          <stop stop-color="#2e3b4f"/><stop offset="1" stop-color="#0a0f17"/>
        </linearGradient>
      </defs>
      <g stroke="#efc381" opacity=".25">
        <circle cx="240" cy="190" r="170" stroke-dasharray="1 8"/>
        <circle cx="240" cy="190" r="149" stroke-dasharray="75 24 8 10"/>
        <path d="M240 10v20m0 320v20M18 190h45m354 0h45"/>
      </g>
      <g stroke="url(#metal)" stroke-width="2" fill="#0e1520">
        <path d="M117 153 95 64q-2-10 8-14t15 8l32 81m213 14 22-89q2-10-8-14t-15 8l-32 81"/>
        <path d="M106 141q-30 2-30 24v54l27 15m271-93q30 2 30 24v54l-27 15"/>
        <path d="M104 133Q240 88 376 133q17 6 17 27l-10 78q-2 21-27 25l-64 12q-16 3-25-9l-16-21q-11-14-22 0l-16 21q-9 12-25 9l-64-12q-25-4-27-25l-10-78q0-21 17-27Z" fill="url(#visor)"/>
        <path d="M119 146q121-38 242 0 18 5 16 23l-10 52q-2 13-15 16l-55 11q-12 2-24-10-33-35-66 0-12 12-24 10l-55-11q-13-3-15-16l-10-52q-2-18 16-23Z"/>
        {#each [141,339] as x (x)}
          <circle cx={x} cy="181" r="22"/><circle cx={x} cy="181" r="13" fill="url(#visor)"/>
        {/each}
        <path d="M167 126h146M168 225l26-5m118 5-26-5"/>
      </g>
      <path transform="translate(209 164) scale(.62)" fill="url(#metal)" d="M0 0H100L92 10H56V25L50 33 44 25V10H8ZM12 15H26L36 31 41 24 47 33 36 49ZM88 15H74L64 31 59 24 53 33 64 49Z"/>
    </svg>
    <span>DJI {targets[model].name} &nbsp; / &nbsp; USB</span>
  </div>
  <div class="connect">
    <div class="models" role="tablist" aria-label="Goggles model">
      {#each models as id (id)}
        <button id="tab-{id}" role="tab" aria-selected={model === id} aria-controls="setup-panel"
          tabindex={model === id ? 0 : -1} disabled={locked && model !== id}
          onkeydown={navigate} onclick={() => select(id)}>{targets[id].name}</button>
      {/each}
    </div>
    <div class="panel" role="tabpanel" id="setup-panel" aria-labelledby="tab-{model}" tabindex={overview ? -1 : 0}>
      <div class="head">
        <span class="badge"><Icon name={model === "zv902" ? "goggles" : model === "zv300" ? "image" : "monitor"} size={30} /></span>
        <div class="stack tight">
          {#if model === "zv902"}
            <span class="context">Device setup · {firmware.latest}</span>
            <h2>{app.needClick ? "Choose your goggles again" : connecting ? "Connecting…" : "Connect your goggles"}</h2>
          {:else if model === "zv300"}
            <span class="context">Beta · {targets.zv300.firmware}</span>
            <h2>{locked ? "Connecting…" : "Connect your goggles"}</h2>
          {:else}
            <span class="context">Experimental · USB</span>
            <h2>{locked ? "Connecting…" : "Connect your goggles"}</h2>
          {/if}
        </div>
      </div>
      {#if model === "zv300"}
        <N3 bind:this={session} />
      {:else if model === "zv900"}
        <G2 bind:this={session} />
      {:else}
        {@render goggles3()}
      {/if}
    </div>
  </div>
</div>

{#snippet goggles3()}
  {#if app.disconnected && !connecting && !app.needClick}
    <div class="note info" role="status">
      <Icon name="unlink" />
      <strong>Disconnected</strong>
      <span>This page let go of the USB connection, nothing else. Nothing on the goggles changed: the mods, start at
        power-on and every setting are as they were. Other programs (adb, ./tg, eyepiece-pc) can use the connection now.
        Connect again any time.</span>
    </div>
  {/if}

  {#if app.needClick}
    <p>The goggles restarted their USB connection in a new mode. {mobile ? "Tap" : "Click"} below and choose them in the list once more
      (they may show up under a different name).</p>
  {:else if connecting}
    <ol class="stages" aria-live="polite">
      {#each stages as [key, label], i (key)}
        <li class:done={i < at} class:now={i === at}>
          <span class="mark">{#if i < at}<Icon name="check" size={14} />{/if}</span>{label}
        </li>
      {/each}
    </ol>
  {:else}
    <ol class="how">
      <li>Switch the goggles on and wait for their menu.</li>
      <li>Use a USB-C data cable to connect them to this {mobile ? "phone" : "computer"}.</li>
      <li>{mobile ? "Tap" : "Click"} <strong>Connect</strong> and choose the goggles from the list.</li>
    </ol>
  {/if}

  <div class="row">
    {#if app.needClick}
      <button class="primary big" onclick={app.pickDevice} disabled={!!app.busy}><Icon name="plug" /> Choose the goggles</button>
    {:else}
      <button class="primary big" onclick={app.connect} disabled={!!app.busy}>
        <Icon name="plug" /> {connecting ? "Connecting…" : "Connect"}
      </button>
    {/if}
  </div>

  {#if app.claimError !== null && !connecting}
    <div class="note bad" role="alert">
      <Icon name="alert" />
      <strong>Could not access the goggles over USB</strong>
      {#if app.claimError}<span class="small muted">{app.claimError}</span>{/if}
      <ul class="claim-list small">
        {#if !mobile}
          <li><strong>Windows:</strong> Interface 4 needs the <b>WinUSB</b> driver. Open <a href="https://zadig.akeo.ie" target="_blank" rel="noopener">Zadig</a>,
            <b>Options → List All Devices</b>, select <b>BULK Interface (Interface 4)</b> (<code>2CA3 0020 04</code>), choose <b>WinUSB</b>, click <b>Replace Driver</b>, then replug.
            Also close DJI Assistant, any running <code>adb</code> (<code>adb kill-server</code>), or another tab using the goggles.</li>
          <li><strong>Linux:</strong> Run these two commands, then replug the goggles:
            <pre class="cmd">echo 'SUBSYSTEM=="usb", ATTR&#123;idVendor&#125;=="2ca3", MODE="0660", TAG+="uaccess"' | sudo tee /etc/udev/rules.d/51-dji-goggles.rules
sudo udevadm control --reload</pre></li>
        {:else}
          <li>Another app on this phone may be holding the USB connection, or USB access was denied. Unplug and replug the goggles and try again.</li>
        {/if}
      </ul>
      <div><button class="link" onclick={() => (app.claimError = null)}>Dismiss</button></div>
    </div>
  {/if}

  {#if !connecting}
    <div class="help">
      {#if !mobile && app.claimError === null}
        <details>
          <summary>Windows: the goggles don't show up in the list</summary>
          <p class="small">Install the WinUSB driver once: open <a href="https://zadig.akeo.ie">Zadig</a>, Options → List All Devices, choose
            <b>BULK Interface (Interface 4)</b> (USB ID 2CA3 0020 04), WinUSB, Install or Replace Driver. Only interface 4 is needed.
            Then replug the goggles and reload this page.</p>
          <p class="small">Still missing after Connect? Close other programs that use the goggles, e.g. a running <code>adb</code>
            (<code>adb kill-server</code>): on Windows only one program can use them at a time.</p>
        </details>
        <details>
          <summary>Linux: permission denied or goggles don't connect</summary>
          <p class="small">Run these two commands, then replug the goggles:</p>
          <pre class="cmd">echo 'SUBSYSTEM=="usb", ATTR&#123;idVendor&#125;=="2ca3", MODE="0660", TAG+="uaccess"' | sudo tee /etc/udev/rules.d/51-dji-goggles.rules
sudo udevadm control --reload</pre>
        </details>
      {/if}
      <details>
        <summary>What does connecting do?</summary>
        <p class="small">TWGlass reads device status over USB. Connecting through ADB can enable developer access and relax
          SELinux until reboot. Mods are installed only when you {tap} Install.</p>
      </details>
    </div>
  {/if}

  {#if app.lines.length && (app.needClick || app.error)}
    <details><summary>Details</summary><pre class="log">{app.lines.join("\n")}</pre></details>
  {/if}
{/snippet}

<style>
  .models { display: grid; grid-template-columns: repeat(3, minmax(0,1fr)); background: var(--surface-2); padding: 4px; border-radius: 12px; gap: 4px; }
  .models button { padding: 9px 2px; font-size: 13px; color: var(--muted); background: none; border-color: transparent; }
  .models button[aria-selected="true"] { background: var(--accent-soft); border-color: var(--accent); color: var(--accent); }
  @media (max-width: 400px) { .models { gap: 0; } .models button { font-size: 12px; } }
  .setup { border: 1px solid var(--line); border-radius: var(--r); overflow: hidden; background: var(--surface); display: grid; grid-template-columns: 45% 1fr; max-width: 1080px; width: 100%; margin: 24px auto; }
  .art { display: grid; place-items: center; align-content: center; gap: 32px; background: radial-gradient(ellipse at 50% 42%, #263248, #0b131f 72%); border-right: 1px solid var(--line); }
  .art svg { width: 92%; }
  .art span { font: 11px var(--f-mono); letter-spacing: .18em; color: var(--accent); text-transform: uppercase; }
  .connect { display: grid; min-width: 0; align-content: start; padding: clamp(26px,4vw,52px); gap: 28px; }
  .panel { display: grid; grid-template-columns: minmax(0,1fr); gap: 22px; min-width: 0; overflow-wrap: anywhere; }
  .panel:focus-visible { outline-offset: 6px; }
  .panel :global(.big) { width: 100%; }
  .context { font-size: 13px; font-weight: 650; color: var(--accent); }
  .connect h2 { font-size: clamp(23px, 2.4vw, 32px); letter-spacing: -.045em; }
  @media (max-width: 850px) {
    .setup { grid-template-columns: 1fr; margin: 0 auto; max-width: 600px; }
    .art { padding-block: 12px; border: 0; border-bottom: 1px solid var(--line); }
    .art svg { width: 156px; }
    .art span { display: none; }
  }
  .head { display: flex; gap: 16px; align-items: center; }
  .badge { display: inline-grid; place-items: center; width: 58px; height: 58px; border-radius: 10px; background: var(--accent-soft); color: var(--accent); flex: none; }
  .tight { gap: 4px; }
  .panel :global(.how) { margin: 0; padding-left: 22px; display: grid; gap: 10px; color: var(--muted); }
  .panel :global(.how li)::marker { color: var(--accent); font-weight: 700; }
  .panel :global(.how strong) { color: var(--ink); }
  .stages { list-style: none; margin: 0; padding: 0; display: grid; gap: 10px; color: var(--muted); }
  .stages li { display: flex; gap: 12px; align-items: center; }
  .mark { width: 22px; height: 22px; border-radius: 50%; border: 2px solid var(--line-strong); display: inline-grid; place-items: center; flex: none; }
  .done { color: var(--ink); }
  .done .mark { background: var(--ok); border-color: var(--ok); color: var(--surface); }
  .now { color: var(--ink); font-weight: 620; }
  .now .mark { border-color: var(--accent); border-top-color: transparent; animation: spin 0.9s linear infinite; }
  @keyframes spin { to { transform: rotate(360deg); } }
  .panel :global(.help) { display: grid; gap: 4px; border-top: 1px solid var(--line); padding-top: 12px; font-size: 14px; }
  .panel :global(.help summary) { padding-block: 5px; }
  .panel :global(.help p) { padding: 6px 0 4px; }
  .panel :global(.help button) { margin-top: 8px; }
  .claim-list { margin: 4px 0 0; padding-left: 18px; display: grid; gap: 6px; min-width: 0; }
  .claim-list li { min-width: 0; }
  .cmd { margin: 6px 0 2px; padding: 8px 10px; border: 1px solid var(--line); border-radius: 8px; background: var(--surface-2); font-size: 12px; line-height: 1.5; white-space: pre-wrap; overflow-wrap: anywhere; max-width: 100%; }
  @media (max-width: 600px) {
    .connect { padding: clamp(12px, 5vw, 20px); gap: 20px; }
    .panel { gap: 18px; }
    .badge { width: 46px; height: 46px; }
    .head { gap: 12px; }
  }
  /* Keep the USB session mounted while leaving the setup screen. */
  .setup.overview, .overview .connect, .overview .panel { display: contents; }
  .overview .art, .overview .models, .overview .head { display: none; }
</style>
