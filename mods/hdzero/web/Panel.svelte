<script lang="ts">
  import { app } from "#web/app.svelte.ts";
  import { devPath } from "#core/contract.ts";
  import { reportReader, videoStatus, type Report } from "./monitor.ts";

  let visible = $state(false);
  let visibilityState = $state<DocumentVisibilityState>();
  let video = $state<ReturnType<typeof videoStatus> | null>(null);
  let report = $state<Report | null>(null);
  let failed = $state(false);
  const connected = $derived(!!app.g && !app.lost && app.running);

  function observe(node: HTMLElement) {
    const observer = new IntersectionObserver(([entry]) => { visible = entry.isIntersecting; });
    observer.observe(node);
    return { destroy: () => observer.disconnect() };
  }

  $effect(() => {
    const g = app.g;
    if (!g || !connected || !visible || visibilityState !== "visible") return;
    let stopped = false;
    let timer: ReturnType<typeof setTimeout>;
    let reader = reportReader();
    const refresh = async () => {
      try {
        const next = videoStatus(await g.tail(devPath("run", "hdzero/status"), 12));
        if (stopped) return;
        const log = next.watch ? await g.tail(devPath("run", "hdzero/hdzero.log"), 12) : "";
        if (stopped) return;
        video = next;
        report = reader(next, log, Date.now());
        failed = false;
      } catch {
        if (stopped) return;
        failed = true;
        video = null;
        report = null;
        reader = reportReader();
      }
      if (!stopped) timer = setTimeout(refresh, 2000);
    };
    void refresh();
    return () => { stopped = true; clearTimeout(timer); video = null; report = null; failed = false; };
  });
</script>

<svelte:document bind:visibilityState />

<section use:observe aria-label="HDZero video">
  <div class="row between">
    <strong>Video</strong>
    <span class="pill" class:ok={connected && !!report} class:idle={!connected || !report}>
      {#if !connected}Offline{:else if failed}Status unavailable{:else if video}
        {report?.mode ?? video.label}{video.channel ? ` · ${video.channel}` : ""}
      {:else}Checking…{/if}
    </span>
  </div>
  {#if connected && video && report}
    <dl>
      <div><dt>Receiver</dt><dd>{video.dsp ? "DSP" : "CPU"}</dd></div>
      <div title="Error vector magnitude. More negative values indicate a cleaner signal."><dt>Link EVM</dt><dd>{report.evm.toFixed(1)} dB</dd></div>
      <div title="Estimated receiver frame rate"><dt>Decoded</dt><dd>≈ {report.decoded} fps</dd></div>
      <div title="Frames the viewer submits for display per second"><dt>Submitted</dt><dd>≈ {report.submitted} fps</dd></div>
    </dl>
    {#if report.issues.length}
      <p class="small" role="status">Last 2 s · {report.issues.join(" · ")}</p>
    {/if}
  {/if}
</section>

<style>
  section { container-type: inline-size; border: 1px solid var(--line); border-radius: var(--r-sm); padding: 12px 16px; }
  dl { display: grid; grid-template-columns: repeat(4, 1fr); gap: 10px; margin: 12px 0 0; }
  @container (max-width: 450px) { dl { grid-template-columns: repeat(2, 1fr); } }
  dt { color: var(--muted); font-size: 13px; }
  dd { margin: 0; font-size: 18px; font-weight: 650; font-variant-numeric: tabular-nums; }
  p { color: var(--warn); margin: 8px 0 0; }
</style>
