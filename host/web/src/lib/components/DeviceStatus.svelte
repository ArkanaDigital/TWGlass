<script lang="ts">
  import type { Snippet } from "svelte";
  import Icon from "./Icon.svelte";

  const titles = { running: "Mods are running", starting: "Mods are starting", paused: "Mods are paused",
    stopped: "Mods are stopped", lost: "Lost the goggles", ready: "Goggles connected" };

  let { phase, busy, adb, usbTitle, disconnect, summary, actions, chips, progress, children }: {
    phase: keyof typeof titles;
    busy: boolean;
    adb: boolean;
    usbTitle?: string;
    disconnect: () => void;
    summary: Snippet;
    actions: Snippet;
    chips: Snippet;
    progress?: Snippet;
    children?: Snippet;
  } = $props();
</script>

<div class="card status {phase}">
  <div class="row between">
    <div class="lead">
      <span class="state"><span class="dot" class:live={phase === "running"}></span></span>
      <div class="stack tight">
        <h2 aria-live="polite">{titles[phase]}</h2>
        <p class="muted">{@render summary()}</p>
      </div>
    </div>
    <div class="row acts">{@render actions()}</div>
  </div>
  {@render progress?.()}
  <div class="chips">
    {@render chips()}
    <span class="chip conn" class:warn={phase === "lost"}
      title={phase === "lost" ? "No answer right now. Check the cable and USB port or close other programs using the goggles."
        : usbTitle ?? (adb ? "Over ADB" : "Over the control link")}>
      <Icon name={phase === "lost" ? "unlink" : "plug"} size={15} /> USB{phase === "lost" ? " · no answer" : adb ? " · ADB" : ""}
      <button class="link" onclick={disconnect} disabled={busy}
        title="Release the USB connection for other programs. Nothing on the goggles changes.">Disconnect</button></span>
  </div>
  {@render children?.()}
</div>

<style>
  /* the phase's colour: a stripe on the left and a wash from the top left corner */
  .status { --tone: var(--line-strong); padding: 24px 24px 24px 29px; gap: 18px; position: relative; overflow: hidden; box-shadow: var(--shadow-lg);
    background: radial-gradient(120% 140% at 0% 0%, color-mix(in srgb, var(--tone) 13%, transparent), transparent 55%), var(--surface); }
  .status::before { content: ""; position: absolute; inset: 0 auto 0 0; width: 3px; background: var(--tone); }
  .status.running { --tone: var(--ok); border-color: color-mix(in srgb, var(--ok) 30%, var(--line)); }
  .status.starting { --tone: var(--accent); border-color: color-mix(in srgb, var(--accent) 30%, var(--line)); }
  .status.starting::before { background: var(--grad); }
  .status.paused, .status.lost { --tone: var(--warn); border-color: color-mix(in srgb, var(--warn) 30%, var(--line)); }
  .lost .state { background: var(--warn-soft); color: var(--warn); }
  .lead { display: flex; gap: 16px; align-items: center; min-width: 0; flex: 1 1 320px; }
  .state { display: inline-grid; place-items: center; width: 48px; height: 48px; border-radius: 50%; flex: none; background: var(--surface-2); color: var(--muted); }
  .running .state { background: var(--ok-soft); color: var(--ok); box-shadow: 0 0 0 6px color-mix(in srgb, var(--ok) 10%, transparent), 0 0 24px color-mix(in srgb, var(--ok) 30%, transparent); }
  .starting .state { background: var(--accent-soft); color: var(--accent); }
  .paused .state { background: var(--warn-soft); color: var(--warn); }
  .state .dot { width: 14px; height: 14px; }
  .starting .dot { animation: blink 1.2s ease-in-out infinite; }
  @keyframes blink { 50% { opacity: 0.35; } }
  .tight { gap: 4px; }
  .acts { gap: 8px; }
  .chips { display: flex; flex-wrap: wrap; gap: 8px; }
  .conn .link { font-size: inherit; margin-left: 2px; }
  .chips :global(.chip) { display: inline-flex; align-items: center; gap: 6px; padding: 5px 11px; border-radius: 6px; font-size: 13px; font-weight: 600; background: var(--surface-2); color: var(--muted); }
  .chips :global(.chip.warn) { background: var(--warn-soft); color: var(--warn); }
  @media (max-width: 600px) {
    .state { width: 36px; height: 36px; }
    .lead { gap: 12px; align-items: flex-start; }
    .acts { width: 100%; }
    .acts :global(button) { flex: 1; }
    .status { padding: 18px 18px 18px 23px; }
  }
</style>
