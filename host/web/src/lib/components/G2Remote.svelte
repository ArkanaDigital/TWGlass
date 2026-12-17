<script lang="ts">
  import type { G2Press } from "#web/webadb.ts";
  import Icon from "./Icon.svelte";

  let { press }: { press: G2Press } = $props();
  const buttons = [
    ["U", "Up", "ArrowUp"], ["L", "Left", "ArrowLeft"], ["O", "OK", "Enter"],
    ["R", "Right", "ArrowRight"], ["D", "Down", "ArrowDown"], ["B", "Back", "Escape"],
  ] as const;

  // Only a focused remote button owns shortcuts. Space still clicks that button.
  function shortcut(event: KeyboardEvent) {
    if (event.altKey || event.ctrlKey || event.metaKey || event.isComposing) return;
    const key = event.key === "Backspace" ? "Escape" : event.key;
    const button = buttons.find(([, , binding]) => binding === key);
    if (!button) return;
    event.preventDefault();
    if (!event.repeat) press(button[0]);
  }
</script>

<div class="remote">
  <div class="stack">
    <h3>Goggles controls</h3>
    <p class="muted">With the menu closed, press Left for TWGlass, Up for the quick bar or OK for the channel grid.</p>
    <p class="small muted">With a control focused, use the arrow keys to move, Enter to select and Esc to go back.</p>
  </div>
  <div class="pad" role="group" aria-label="Goggles menu controls">
    {#each buttons as [code, name, key] (code)}
      <button style:grid-area={name} class:primary={code === "O"} aria-label={name} aria-keyshortcuts={key}
        onkeydown={shortcut} onclick={() => press(code)}>
        {#if code === "B" || code === "O"}{name}{:else}<Icon name="chevron" />{/if}
      </button>
    {/each}
  </div>
</div>

<style>
  .remote { display: flex; flex-wrap: wrap; align-items: center; gap: 16px 32px; }
  .stack { flex: 1 1 250px; gap: 8px; max-width: 50ch; }
  .pad {
    display: grid; gap: 6px; margin: 0 auto;
    grid-template-areas: ". . Up ." "Back Left OK Right" ". . Down .";
    grid-template-columns: 56px repeat(3, 46px);
  }
  button { padding: 0; min-height: 46px; }
  [aria-label="Up"] :global(svg) { transform: rotate(-90deg); }
  [aria-label="Down"] :global(svg) { transform: rotate(90deg); }
  [aria-label="Left"] :global(svg) { transform: rotate(180deg); }
</style>
