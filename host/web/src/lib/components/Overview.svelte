<script lang="ts">
  // Installed: what runs, start at power-on, the mods with their settings; logs and the rest
  // (developer, uninstall) one tab away. No pause switch: Stop plus start at power-on off does the
  // same; the kill switch (`tg boot never`) still shows here, with Resume, when it is on.
  import { tick } from "svelte";
  import { app } from "#web/app.svelte.ts";
  import DeviceStatus from "./DeviceStatus.svelte";
  import OverviewTabs from "./OverviewTabs.svelte";
  import BootStart from "./BootStart.svelte";
  import Developer from "./Developer.svelte";
  import Icon, { type IconName } from "./Icon.svelte";
  import Logs from "./Logs.svelte";
  import SystemStats from "./SystemStats.svelte";
  import ModCard from "./ModCard.svelte";
  import Working from "./Working.svelte";
  import { device } from "#core/contract.ts";
  import { isAlpha, supportsFirmware, type Manifest } from "#core/mod/manifest.ts";
  import { formatKb, sdCard, type SystemInfo } from "#core/sysinfo.ts";
  import { IS_DEV } from "#web/site.ts";

  const s = $derived(app.status);
  // lost: the page has no connection (what `s` says is the last sighting); the goggles keep going
  const phase = $derived(
    app.lost ? "lost" : !s?.session.running ? (s?.disabled ? "paused" : "stopped") : app.running ? "running" : "starting",
  );
  const installedMods = $derived(
    (s?.mods ?? []).filter((m) => m.kind !== "core").map((m) => ({
      ...m, manifest: app.bundle?.meta.mods.find((b) => b.manifest.id === m.id)?.manifest,
    })),
  );
  let selectedId = $state<string | null>(null);
  let dirtyMods = $state<Record<string, boolean>>({});
  $effect(() => {
    if (!installedMods.length) { selectedId = null; return; }
    if (!selectedId || !installedMods.some((m) => m.id === selectedId)) selectedId = installedMods[0].id;
  });
  const modIcon = (id: string, m?: Manifest): IconName =>
    (m?.id ?? id) === "pcdisplay" ? "monitor" : (m?.id ?? id) === "background" ? "image" : (m?.id ?? id) === "sounds" ? "bolt" : "puzzle";
  // #logs / #more open that tab (links, screenshots)
  const hash = typeof location !== "undefined" ? location.hash.slice(1) : "";
  let tab = $state<"mods" | "logs" | "more">(hash === "logs" || hash === "more" ? hash : "mods");
  let confirmRemove = $state(false);
  const fwOk = $derived(app.fw?.status === "supported");
  const avatar = $derived.by(() => {
    if (!s?.installed || app.lost || !fwOk || !app.fw?.version || installedMods.some((m) => m.id === "avatar")) return null;
    const mod = app.bundle?.meta.mods.find((m) => m.manifest.id === "avatar")?.manifest;
    return mod && supportsFirmware(mod, device.platform, app.fw.version) ? mod : null;
  });
  async function showAvatar() {
    app.screen = "install";
    await tick();
    const choice = document.getElementById("mod-choice-avatar");
    choice?.focus({ preventScroll: true });
    choice?.closest("label")?.scrollIntoView({ block: "center" });
  }

  const without = (id: string) => app.install(installedMods.map((m) => m.id).filter((x) => x !== id), { ram: false });
  const update = (ram: boolean) => app.install(app.update?.selection ?? app.selection(), { ram });
  const upd = $derived(app.update);
  const down = $derived(upd ? null : app.downgrade);
  const downgrade = (ram: boolean) => app.install(app.downgrade?.selection ?? app.selection(), { ram, downgrade: true });
  // a crash notice can be dismissed; it comes back only for a different crash
  const dismissedKey = "tg.crash.dismissed";
  let dismissed = $state((() => { try { return localStorage.getItem(dismissedKey); } catch { return null; } })());
  const dismissCrash = () => { dismissed = s?.last_crash ?? null; try { localStorage.setItem(dismissedKey, dismissed ?? ""); } catch { /* private window */ } };
  // memory and storage (More), the SD card's free space (here); read again with every status
  let info = $state<SystemInfo | null>(null);
  $effect(() => {
    void app.status;
    const g = app.g;
    if (!g) { info = null; return; }
    let live = true;
    g.systemInfo().then((i) => { if (live) info = i; }, () => {});
    return () => { live = false; };
  });
  const sd = $derived(info ? sdCard(info.disks) : null);
</script>

{#snippet modActions()}
  {#if avatar}
    <button class="ghost" onclick={showAvatar} disabled={!!app.busy}>
      <Icon name="sparkle" size={17} /> Add {avatar.name}
      {#if isAlpha(avatar)}<span class="pill warn">Alpha</span>{/if}
    </button>
  {/if}
  <button onclick={() => (app.screen = "install")} disabled={!!app.busy}>
    <Icon name="puzzle" size={17} /> Add or remove mods
  </button>
{/snippet}

<div class="stack">
  <DeviceStatus {phase} busy={!!app.busy} adb={!app.link && !!app.dev} disconnect={app.disconnect}>
    {#snippet summary()}
      {#if phase === "lost"}The page lost its connection to the goggles (the cable, the USB port,
      or another program took them over). The mods keep running on them, and this page picks
      them up again by itself once they are back.
      {:else if phase === "running"}Open More → TWGlass on the goggles{s?.ram ? " until the goggles restart (this is a try)" : app.bootState === "on" ? ", now and after every power-on" : " until you switch the goggles off"}.
      {:else if phase === "starting"}The goggles' menu is restarting with the mods.
      {:else if phase === "paused"}Start at power-on is set to never (<code>tg boot never</code>): no mods start, here or at power-on.
      {:else}The goggles show their normal menu. Start the mods to use them.{/if}
    {/snippet}
    {#snippet actions()}
      {#if phase === "lost"}
        <button class="primary" onclick={app.reconnect} disabled={!!app.busy}><Icon name="plug" size={18} /> Reconnect</button>
      {:else if phase === "paused"}
        <button class="primary" onclick={() => app.safeMode(false)} disabled={!!app.busy}><Icon name="play" size={18} /> Resume mods</button>
      {:else if phase === "stopped"}
        <button class="primary" onclick={app.start} disabled={!!app.busy}><Icon name="play" size={18} /> Start mods</button>
      {:else}
        <button onclick={app.restart} disabled={!!app.busy}><Icon name="refresh" size={18} /> Restart</button>
        <button onclick={app.stop} disabled={!!app.busy}><Icon name="stop" size={18} /> Stop</button>
      {/if}
    {/snippet}
    {#snippet progress()}
      {#if app.finalCheck && app.progress}<Working slim />{/if}
    {/snippet}
    {#snippet chips()}
      <span class="chip" class:warn={!fwOk}><Icon name={fwOk ? "check" : "alert"} size={15} /> Firmware {app.fw?.version ?? "unknown"}{fwOk ? "" : " · untested"}</span>
      <span class="chip"><Icon name="chip" size={15} /> TWGlass {s?.version ?? ""}{s?.ram ? " · try" : ""}</span>
      {#if s?.battery}
        {@const b = s.battery}
        {@const temp = (b.temp_c10 / 10).toFixed(1)}
        <span class="chip" class:warn={b.soc <= 15 && !b.charging}
          title="The goggles' own battery: {b.soc} %{b.charging ? ", charging" : ""}, {temp} °C (the pack's MCU report)"><Icon name={b.charging ? "bolt" : "goggles"} size={15} /> {b.soc} %{b.charging ? " · charging" : ""}</span>
      {/if}
      {#if sd}
        {@const low = sd.freeKb < sd.totalKb * 0.05}
        <span class="chip" class:warn={low} title="SD card: {formatKb(sd.freeKb)} free of {formatKb(sd.totalKb)}"><Icon name={low ? "alert" : "check"} size={15} /> SD {formatKb(sd.freeKb)} free</span>
      {/if}
      {#if app.usbStock}
        <span class="chip warn" title="PC apps (eyepiece-pc, the PC Display panel) need the TWGlass USB mode. A power-on start enters it by itself; this does it now, until the goggles restart."><Icon name="alert" size={15} /> DJI USB mode
          <button class="link" onclick={app.switchUsb} disabled={!!app.busy}>Switch for PC apps</button></span>
      {/if}
    {/snippet}
    <BootStart />
  </DeviceStatus>

  {#if app.progress && app.op && (app.op.kind === "restart" || app.op.kind === "save")}<Working compact />{/if}

  {#if s?.last_crash && s.last_crash !== dismissed && !app.running && !app.busy}
    <div class="note bad">
      <Icon name="alert" />
      <strong>The mods stopped after a crash.</strong>
      <span class="small mono">{s.last_crash}</span>
      {#if app.suspect && !app.suspect.startsWith("core") && app.suspect !== "loader"}
        <div class="row">
          <span>Most likely cause: <strong>{app.suspect}</strong>.</span>
          <button onclick={() => without(app.suspect!)} disabled={!!app.busy}>Reinstall without it</button>
        </div>
      {/if}
      <div><button class="ghost" onclick={dismissCrash}>Dismiss</button></div>
    </div>
  {/if}

  {#if upd}
    <div class="note info upd">
      <Icon name="sparkle" />
      <strong>Update available{upd.from !== upd.to ? `: ${upd.from} → ${upd.to}` : ""}</strong>
      {#if upd.changed.length || upd.core}
        <ul class="small">
          {#each upd.changed as c (c.id)}<li>{c.name} {c.from} → {c.to}</li>{/each}
          {#if upd.core}<li>TWGlass' core</li>{/if}
        </ul>
      {/if}
      {#if upd.gone.length}<span>Not in this version any more{IS_DEV ? "" : ", so the update removes it"}: <strong>{upd.gone.join(", ")}</strong>.</span>{/if}
      {#if IS_DEV}
        <span>Try runs this version until the goggles restart; the installed version comes back afterwards. A persistent update replaces the installed version{app.bootState === "on" ? " and keeps start at power-on" : ""}.</span>
        <div class="row">
          <button class="primary" onclick={() => update(false)} disabled={!!app.busy}><Icon name="download" size={18} /> Update permanently</button>
          <button onclick={() => update(true)} disabled={!!app.busy}><Icon name="play" size={18} /> Try until restart</button>
        </div>
      {:else}
        <span>Everything is installed anew, as one piece. Your settings{app.bootState === "on" ? " and start at power-on" : ""} stay as they are.</span>
        <div><button class="primary" onclick={() => update(false)} disabled={!!app.busy}><Icon name="download" size={18} /> Update</button></div>
      {/if}
    </div>
  {/if}

  {#if down}
    <div class="note warn down">
      <Icon name="alert" />
      <strong>This site has an older version: {down.from} → {down.to}</strong>
      {#if down.changed.length || down.core}
        <ul class="small">
          {#each down.changed as c (c.id)}<li>{c.name} {c.from} → {c.to}</li>{/each}
          {#if down.core}<li>TWGlass' core</li>{/if}
        </ul>
      {/if}
      {#if down.gone.length}<span>Not in this version: <strong>{down.gone.join(", ")}</strong>. It is left out; its settings stay on the goggles.</span>{/if}
      <span>Developer mode only. Installed like an update (a new version directory, checked and switched as a whole). A permanent downgrade that fails its health check is rolled back to the installed version. A try until restart returns to the installed version after restart. Newer settings that the older version does not know are ignored.</span>
      <div class="row">
        <button onclick={() => downgrade(true)} disabled={!!app.busy}><Icon name="play" size={18} /> Try until restart</button>
        <button class="danger" onclick={() => downgrade(false)} disabled={!!app.busy}><Icon name="download" size={18} /> Downgrade permanently</button>
      </div>
    </div>
  {/if}

  <OverviewTabs {tab} select={(next) => (tab = next)} />

  {#if tab === "mods"}
    {#if installedMods.length}
      <div class="mods-layout">
        <aside class="mods-rail">
          <div class="mods-list" role="listbox" aria-label="Installed mods">
            {#each installedMods as m (m.id)}
              {@const active = m.id === selectedId}
              <button type="button" class="mod-item" class:active role="option" aria-selected={active}
                onclick={() => (selectedId = m.id)}>
                <span class="mod-ico"><Icon name={modIcon(m.id, m.manifest)} size={18} /></span>
                <span class="mod-meta">
                  <span class="mod-name">{m.manifest?.name ?? m.id}</span>
                  <span class="mod-ver muted">{m.version}</span>
                </span>
                {#if dirtyMods[m.id]}
                  <span class="unsaved-dot" title="Unsaved changes" aria-label="Unsaved changes"></span>
                {/if}
              </button>
            {/each}
          </div>
          {@render modActions()}
        </aside>
        <div class="mods-detail">
          {#each installedMods as m (m.id)}
            <div class="mods-pane" class:hidden={m.id !== selectedId}>
              <ModCard id={m.id} version={m.version} manifest={m.manifest}
                ondirty={(d) => { if (!!dirtyMods[m.id] !== d) dirtyMods[m.id] = d; }} />
            </div>
          {/each}
        </div>
      </div>
    {:else}
      <div class="card empty">
        <span class="ico"><Icon name="puzzle" size={24} /></span>
        <h3>No mods yet</h3>
        <p class="muted">Only the core services are installed. Add a mod to see it here.</p>
      </div>
      <div class="row">{@render modActions()}</div>
    {/if}
  {:else if tab === "logs"}
    <Logs />
  {:else}
    <div class="stack">
      <div class="card">
        <div class="row between">
          <div class="stack tight">
            <h3>Developer mode</h3>
            <p class="muted small">A root terminal, the goggles' screen with remote buttons, raw status, experimental mods.</p>
          </div>
          <label class="switch"><input type="checkbox" role="switch" checked={app.devMode} onchange={(e) => app.setDevMode(e.currentTarget.checked)} /> <span class="small">{app.devMode ? "On" : "Off"}</span></label>
        </div>
      </div>
      {#if app.devMode}<Developer />{/if}
      <SystemStats {info} />
      <div class="card danger-zone">
        <h3>Uninstall</h3>
        <p class="muted small">Removes TWGlass from the goggles and brings back their normal menu. Settings and pictures stay unless you remove them too.</p>
        {#if !confirmRemove}
          <div><button class="danger" onclick={() => (confirmRemove = true)} disabled={!!app.busy}><Icon name="trash" size={18} /> Uninstall…</button></div>
        {:else}
          <div class="row">
            <button class="danger" onclick={() => app.remove(false)} disabled={!!app.busy}>Uninstall, keep settings</button>
            <button class="danger" onclick={() => app.remove(true)} disabled={!!app.busy}>Uninstall and remove settings</button>
            <button class="ghost" onclick={() => (confirmRemove = false)}>Cancel</button>
          </div>
        {/if}
      </div>
    </div>
  {/if}
</div>

<style>
  .tight { gap: 4px; }
  .mods-layout { display: grid; grid-template-columns: 250px minmax(0, 1fr); gap: 18px; align-items: start; }
  .mods-rail { display: grid; gap: 10px; }
  .mods-list { display: grid; gap: 4px; max-height: 62vh; overflow-y: auto; padding: 6px; border-radius: var(--r);
    background: var(--surface); border: 1px solid var(--line); box-shadow: var(--shadow); }
  .mod-item { display: flex; align-items: center; gap: 10px; width: 100%; text-align: left; padding: 10px 12px;
    border-radius: 9px; border: 1px solid transparent; background: transparent; color: var(--ink); min-height: 44px; justify-content: flex-start; }
  .mod-item:hover:not(:disabled) { background: var(--surface-2); border-color: transparent; color: var(--ink); }
  .mod-item.active { background: var(--accent-soft); border-color: color-mix(in srgb, var(--accent) 30%, transparent); color: var(--accent); }
  .mod-ico { display: inline-grid; place-items: center; width: 32px; height: 32px; border-radius: 8px; flex: none;
    background: var(--surface-2); color: var(--muted); }
  .mod-item.active .mod-ico { background: var(--surface); color: var(--accent); }
  .mod-meta { display: grid; min-width: 0; flex: 1; gap: 1px; }
  .mod-name { font-weight: 640; font-size: 14px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .mod-ver { font-size: 12px; font-weight: 500; }
  .unsaved-dot { width: 8px; height: 8px; border-radius: 50%; background: var(--warn); flex: none; }
  .mods-detail { min-width: 0; }
  .mods-pane.hidden { display: none; }
  @media (max-width: 760px) {
    .mods-layout { grid-template-columns: 1fr; }
    .mods-list { max-height: 220px; }
  }
  .empty { justify-items: center; text-align: center; padding: 32px; }
  .empty .ico { display: inline-grid; place-items: center; width: 48px; height: 48px; border-radius: 14px; background: var(--surface-2); color: var(--muted); }
  .upd ul, .down ul { margin: 0; padding-left: 20px; }
</style>
