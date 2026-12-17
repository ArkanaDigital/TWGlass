<script lang="ts">
  import Icon from "./Icon.svelte";

  type Tab = "mods" | "logs" | "more";
  let { tab, select, disabled = false, showLogs = true }: {
    tab: Tab; select: (tab: Tab) => void; disabled?: boolean; showLogs?: boolean;
  } = $props();
  const items = [["mods", "Mods", "puzzle"], ["logs", "Logs", "log"], ["more", "More", "settings"]] as const;
</script>

<div class="tabs" role="tablist" aria-label="Device">
  {#each items as [id, label, icon] (id)}
    {#if id !== "logs" || showLogs}
      <button role="tab" aria-selected={tab === id} class:active={tab === id} {disabled}
        onclick={() => select(id)}><Icon name={icon} size={17} /> {label}</button>
    {/if}
  {/each}
</div>

<style>
  /* scrolls sideways if it must, never up and down: the line is a shadow, the indicator and the
     focus ring stay inside the bar (overflow-x: auto makes the y axis scroll on any overhang) */
  .tabs { display: flex; gap: 4px; box-shadow: inset 0 -1px var(--line); margin-top: 8px; overflow-x: auto; overflow-y: hidden; scrollbar-width: none; }
  .tabs button { background: none; border: none; border-radius: 10px 10px 0 0; padding: 12px 16px; color: var(--muted); min-height: 46px; position: relative; flex: none; }
  .tabs button:focus-visible { outline-offset: -2px; }
  .tabs button::after { content: ""; position: absolute; inset: auto 8px 0; height: 3px; border-radius: 3px 3px 0 0; background: var(--grad); transform: scaleX(0); transition: transform 0.2s; }
  .tabs button:hover:not(:disabled) { color: var(--ink); background: color-mix(in srgb, var(--accent-soft) 60%, transparent); }
  .tabs button.active { color: var(--accent); }
  .tabs button.active::after { transform: scaleX(1); }
</style>
