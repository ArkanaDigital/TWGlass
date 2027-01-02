<script lang="ts">
  import type { Snippet } from "svelte";
  import Icon, { type IconName } from "./Icon.svelte";

  let { name, version, summary, icon = "puzzle", alpha = false, children }: {
    name: string;
    version: string;
    summary?: string;
    icon?: IconName;
    alpha?: boolean;
    children: Snippet;
  } = $props();
</script>

<header class="mod-head">
  <div class="mod-title-row">
    <span class="mod-badge"><Icon name={icon} size={22} /></span>
    <div class="stack tight">
      <div class="row title-line">
        <h3>{name}</h3>
        <span class="muted small">{version}</span>
        {#if alpha}<span class="pill warn">ALPHA</span>{/if}
      </div>
      {#if summary}<p class="muted">{summary}</p>{/if}
    </div>
  </div>
  <div class="save-pill">{@render children()}</div>
</header>

<style>
  .mod-head { display: flex; flex-wrap: wrap; justify-content: space-between; align-items: flex-start; gap: 12px 16px;
    padding-bottom: 14px; border-bottom: 1px solid var(--line); }
  .mod-title-row { display: flex; gap: 12px; align-items: flex-start; min-width: 0; flex: 1 1 280px; }
  .mod-badge { display: inline-grid; place-items: center; width: 40px; height: 40px; border-radius: 10px; flex: none;
    background: var(--accent-soft); color: var(--accent); }
  .title-line { gap: 8px; align-items: baseline; }
  h3 { font-size: 18px; }
  h3 + .muted { font-weight: 500; }
  .tight { gap: 5px; }
  /* the save state swaps text in place: the pill keeps its width, so nothing moves */
  .save-pill { display: flex; justify-content: flex-end; }
  .save-pill :global(.pill) { min-width: 8em; justify-content: center; }
</style>
