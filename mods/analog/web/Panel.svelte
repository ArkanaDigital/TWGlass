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

  // The other mod cards stay mounted when hidden, so only poll the visible panel.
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
    let channel = "";
    const refresh = async () => {
      try {
        const next = videoStatus(await g.tail(devPath("analog_dir", "analog.status"), 12));
        if (stopped) return;
        if (!next.live || next.channel !== channel) {
          reader = reportReader();
          report = null;
        }
        channel = next.channel;
        video = next;
        failed = false;
        if (next.live) {
          const tail = await g.tail(devPath("analog_dir", "radio.log"), 8).catch(() => "");
          if (!stopped) report = reader(tail, Date.now());
        }
      } catch {
        if (stopped) return;
        failed = true;
        video = null;
        report = null;
        reader = reportReader();
      }
      if (!stopped) timer = setTimeout(refresh, 3000);
    };
    void refresh();
    return () => { stopped = true; clearTimeout(timer); video = null; report = null; };
  });
</script>

<svelte:document bind:visibilityState />

<section use:observe aria-label="Analog video">
  <div class="row between">
    <strong>Video</strong>
    <span class="pill" class:ok={connected && video?.live} class:idle={!connected || !video?.live}>
      {#if !connected}Offline{:else if failed}Status unavailable{:else if video}
        {video.label}{video.channel ? ` · ${video.channel}` : ""}
      {:else}Checking…{/if}
    </span>
  </div>
  {#if connected && video?.live}
    <dl>
      <div><dt>Signal</dt><dd>{video.signal != null ? `${video.signal} dB` : "—"}</dd></div>
      <div><dt>Sync</dt><dd>{video.sync != null ? `${video.sync}%` : "—"}</dd></div>
      <div title="Estimated mean delay from a line of video to the panel"><dt>Panel delay</dt><dd>{report?.delay != null ? `≈ ${report.delay.toFixed(2)} ms` : "—"}</dd></div>
      <div title="100% is one CPU core"><dt>Viewer CPU</dt><dd>{report?.cpu != null ? `${report.cpu.toFixed(0)}%` : "—"}</dd></div>
    </dl>
    {#if report?.issues.length}
      <p class="small" role="status">Last 10 s · {report.issues.join(" · ")}</p>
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
