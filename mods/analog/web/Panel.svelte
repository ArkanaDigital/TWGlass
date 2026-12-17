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
    return () => { stopped = true; clearTimeout(timer); video = null; report = null; failed = false; };
  });
</script>

<svelte:document bind:visibilityState />

<VideoStatus name="Analog" bind:visible {connected} {failed}
  label={video?.label} channel={video?.channel} live={!!video?.live}
  metrics={video?.live ? [
    { label: "Signal", value: video.signal != null ? `${video.signal} dB` : "—" },
    { label: "Sync", value: video.sync != null ? `${video.sync}%` : "—" },
    { label: "Panel delay", value: report?.delay != null ? `≈ ${report.delay.toFixed(2)} ms` : "—",
      title: "Estimated mean delay from a line of video to the panel" },
    { label: "Viewer CPU", value: report?.cpu != null ? `${report.cpu.toFixed(0)}%` : "—", title: "100% is one CPU core" },
  ] : undefined}
  warning={report?.issues.length ? `Last 10 s · ${report.issues.join(" · ")}` : undefined} />
