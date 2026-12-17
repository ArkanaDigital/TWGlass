<script lang="ts">
  import VideoStatus from "#web/components/VideoStatus.svelte";
  import { app } from "#web/app.svelte.ts";
  import { devPath } from "#core/contract.ts";
  import { reportReader, videoStatus, type Report } from "./monitor.ts";

  let visible = $state(false);
  let visibilityState = $state<DocumentVisibilityState>();
  let video = $state<ReturnType<typeof videoStatus> | null>(null);
  let report = $state<Report | null>(null);
  let failed = $state(false);
  const connected = $derived(!!app.g && !app.lost && app.running);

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

<VideoStatus name="HDZero" bind:visible {connected} {failed}
  label={report?.mode ?? video?.label} channel={video?.channel} live={!!report}
  metrics={video && report ? [
    { label: "Active receiver", value: video.dsp ? "DSP" : "CPU" },
    { label: "Link EVM", value: `${report.evm.toFixed(1)} dB`,
      title: "Error vector magnitude. More negative values indicate a cleaner signal." },
    { label: "Decoded", value: `≈ ${report.decoded} fps`, title: "Estimated receiver frame rate" },
    { label: "Submitted", value: `≈ ${report.submitted} fps`, title: "Frames the viewer submits for display per second" },
  ] : undefined}
  warning={report?.issues.length ? `Last 2 s · ${report.issues.join(" · ")}` : undefined} />
