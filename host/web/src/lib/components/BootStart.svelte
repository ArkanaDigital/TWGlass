<script lang="ts">
  // "Start automatically at power-on": the one switch that makes the mods persistent, with
  // when it turns itself off, the last boot and the failed-start counter. The text is
  // host/core's (the CLI prints the same). It sits inside the status card ("Mods are running").
  import { app } from "#web/app.svelte.ts";
  import { bootStartNote, bootStartPause, lastBoot, stateUnreadable } from "#core/bootstart.ts";
  import BootControl from "./BootControl.svelte";
  import Icon from "./Icon.svelte";

  const note = bootStartNote("here");
  const s = $derived(app.status);
  const bs = $derived(app.bootState);
  const pause = $derived(bootStartPause(s));
  const lb = $derived(lastBoot(s));
  const ram = $derived(!!s?.ram);
  const fmt = (d: Date) => d.toLocaleString(undefined, { dateStyle: "medium", timeStyle: "short" });
  let more = $state(false);
  // a try can't start at power-on (a restart ends it): offer what makes it possible instead
  const keep = () => app.install((s?.mods ?? []).filter((m) => m.kind !== "core").map((m) => m.id), { ram: false });
</script>

<BootControl title={ram ? "This is a try" : "Start at power-on"} checked={!ram && bs === "on"}
  disabled={!!app.busy && !(app.finalCheck && bs === "on")}
  toggle={ram || bs === "unavailable" || bs === "unknown" ? undefined : app.bootStart}>
  {#snippet summary()}
    {#if ram}It runs until the goggles restart. Install it to keep it and enable start at power-on.
    {:else}
      {#if bs === "unavailable"}Not possible on firmware {app.fw?.version ?? "unknown"}: start the mods from this app after each power-on.
      {:else if bs === "on"}On: {note.what.replace(/^The mods/, "the mods")}
      {:else if bs === "unknown"}Unknown: the goggles don't let this connection read it ({stateUnreadable(s)}).
      {:else if bs === "paused"}Turned itself off. It stays off until you turn it on again.
      {:else}Off: after a power-off the goggles start as usual, without mods, until you start them here.{/if}
    {/if}
  {/snippet}
  {#snippet action()}
    {#if ram}
      <button class="primary" onclick={keep} disabled={!!app.busy}><Icon name="download" size={18} /> Install to keep it</button>
    {/if}
  {/snippet}
  {#if !ram && bs === "paused"}
    <div class="note warn">
      <Icon name="alert" />
      <strong>It turned itself off: {pause}.</strong>
      <span>Turn it on again when you have checked that the mods run fine.</span>
      <div><button class="primary" onclick={() => app.bootStart(true)} disabled={!!app.busy}>Turn on again</button></div>
    </div>
  {/if}

  {#if !ram && bs !== "unavailable" && bs !== "unknown"}
    {#if lb || (s?.armed && s.attempts > 0)}
      <div class="facts">
        {#if lb}
          <div><span class="k">Last boot</span><span class="v"><span class="pill {lb.tone}">{lb.text}</span>{#if lb.at}<span class="small muted">{fmt(lb.at)}</span>{/if}</span></div>
        {/if}
        {#if s?.armed && s.attempts > 0}
          <div><span class="k">Failed starts</span><span class="v"><strong>{s.attempts}</strong><span class="small muted">of {s.attempts_max} before it pauses</span></span></div>
        {/if}
      </div>
    {/if}

    <button class="link small" onclick={() => (more = !more)} aria-expanded={more}>
      {more ? "Hide the details" : "When does it turn itself off?"}
    </button>
    {#if more}
      <div class="rules">
        <div>
          <h4>{note.oneBoot.title}</h4>
          <ul>{#each note.oneBoot.items as it (it)}<li>{it}</li>{/each}</ul>
        </div>
        <div>
          <h4>{note.untilOn.title}</h4>
          <ul>{#each note.untilOn.items as it (it)}<li>{it}</li>{/each}</ul>
        </div>
      </div>
    {/if}
  {/if}
</BootControl>

<style>
  .facts { display: flex; flex-wrap: wrap; gap: 10px 32px; padding: 12px 14px; background: var(--surface-2); border-radius: var(--r-sm); }
  .facts > div { display: grid; gap: 4px; }
  .k { font-size: 12px; text-transform: uppercase; letter-spacing: 0.08em; color: var(--muted); font-weight: 650; }
  .v { display: flex; gap: 8px; align-items: baseline; flex-wrap: wrap; }
  .rules { display: grid; grid-template-columns: repeat(auto-fit, minmax(min(260px, 100%), 1fr)); gap: 12px 24px; font-size: 14px; }
  h4 { margin: 0 0 4px; font-size: 13.5px; font-weight: 680; }
  ul { margin: 0; padding-left: 18px; display: grid; gap: 3px; color: var(--muted); }
  .link { justify-self: start; }
</style>
