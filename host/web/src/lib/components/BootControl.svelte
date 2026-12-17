<script lang="ts">
  import type { Snippet } from "svelte";
  import Icon from "./Icon.svelte";

  let { title = "Start at power-on", checked, disabled, toggle, summary, action, children }: {
    title?: string;
    checked: boolean;
    disabled: boolean;
    toggle?: (requested: boolean) => void;
    summary: Snippet;
    action?: Snippet;
    children?: Snippet;
  } = $props();
</script>

<div class="boot" class:on={checked}>
  <div class="row between top">
    <div class="title">
      <span class="ico"><Icon name="power" size={22} /></span>
      <div class="stack tight">
        <h3>{title}</h3>
        <span class="small muted">{@render summary()}</span>
      </div>
    </div>
    {#if toggle}
      <label class="switch">
        <span class="sr">Start automatically at power-on</span>
        <input type="checkbox" role="switch" id="boot-start" {checked} {disabled}
          onchange={(e) => {
            // Keep the last confirmed state until the goggles acknowledge the change.
            const requested = e.currentTarget.checked;
            e.currentTarget.checked = checked;
            toggle?.(requested);
          }} />
      </label>
    {:else}
      {@render action?.()}
    {/if}
  </div>
  {@render children?.()}
</div>

<style>
  .boot { display: grid; gap: 14px; padding-top: 18px; border-top: 1px solid var(--line); }
  .top { align-items: flex-start; flex-wrap: nowrap; }
  .title { display: flex; gap: 14px; align-items: flex-start; min-width: 0; }
  .tight { gap: 4px; }
  .ico { display: inline-grid; place-items: center; width: 36px; height: 36px; border-radius: 10px; background: var(--surface-2); color: var(--muted); flex: none; }
  .on .ico { background: var(--accent) var(--grad); color: var(--accent-ink); box-shadow: var(--glow); }
  .sr { position: absolute; width: 1px; height: 1px; overflow: hidden; clip-path: inset(50%); white-space: nowrap; }
</style>
