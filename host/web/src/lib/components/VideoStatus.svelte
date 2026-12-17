<script lang="ts">
  let {
    name, label, channel, live, metrics, warning, connected = true, failed = false, visible = $bindable(),
  }: {
    name: string;
    label?: string;
    channel?: string;
    live: boolean;
    metrics?: { label: string; value: string; title?: string }[];
    warning?: string;
    connected?: boolean;
    failed?: boolean;
    visible?: boolean;
  } = $props();

  // Hidden mod cards stay mounted. Only panels that bind visible need to gate their polling.
  function observe(node: HTMLElement) {
    if (visible === undefined) return;
    const observer = new IntersectionObserver(([entry]) => { visible = entry.isIntersecting; });
    observer.observe(node);
    return { destroy: () => observer.disconnect() };
  }

  const ok = $derived(connected && !failed && live);
</script>

<section use:observe aria-label="{name} video">
  <div class="row between">
    <strong>Video</strong>
    <span class="pill" class:ok class:idle={!ok && !failed} class:warn={failed} role="status">
      {#if !connected}Offline{:else if failed}Status unavailable{:else if label}
        {label}{channel ? ` · ${channel}` : ""}
      {:else}Checking…{/if}
    </span>
  </div>
  {#if connected && !failed && metrics?.length}
    <dl>
      {#each metrics as metric (metric.label)}
        <div title={metric.title}><dt>{metric.label}</dt><dd>{metric.value}</dd></div>
      {/each}
    </dl>
    {#if warning}<p class="small" role="status">{warning}</p>{/if}
  {/if}
</section>

<style>
  section { container-type: inline-size; border: 1px solid var(--line); border-radius: var(--r-sm); padding: 12px 16px; }
  .pill { white-space: normal; }
  dl { display: grid; grid-auto-flow: column; grid-auto-columns: minmax(0, 1fr); gap: 10px; margin: 12px 0 0; }
  @container (max-width: 450px) { dl { grid-auto-flow: row; grid-template-columns: repeat(2, minmax(0, 1fr)); } }
  dt { color: var(--muted); font-size: 13px; }
  dd { margin: 0; font-size: 18px; font-weight: 650; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }
  p { color: var(--warn); margin: 8px 0 0; }
</style>
