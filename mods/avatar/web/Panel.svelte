<script lang="ts">
  import VideoStatus from "#web/components/VideoStatus.svelte";
  import { app } from "#web/app.svelte.ts";
  import { device, devPath } from "#core/contract.ts";
  import type { Manifest } from "#core/mod/manifest.ts";
  import { reportMs, videoReader } from "./monitor.ts";

  let { manifest }: { manifest: Manifest } = $props();
  const path = $derived(devPath("run", `${manifest.id}/${manifest.home?.status ?? device.home.status}`));
  let visible = $state(false);
  let visibilityState = $state<DocumentVisibilityState>();
  let video = $state<ReturnType<ReturnType<typeof videoReader>>>();
  let failed = $state(false);
  const connected = $derived(!!app.g && !app.lost && app.running);

  $effect(() => {
    const g = app.g;
    if (!g || !connected || !visible || visibilityState !== "visible") return;
    let stopped = false;
    let timer: ReturnType<typeof setTimeout>;
    let read = videoReader();
    const refresh = async () => {
      try {
        const text = await g.tail(path, 12);
        if (stopped) return;
        video = read(text, performance.now());
        failed = false;
      } catch {
        if (stopped) return;
        failed = true;
        video = undefined;
        read = videoReader();
      }
      timer = setTimeout(refresh, reportMs);
    };
    void refresh();
    return () => { stopped = true; clearTimeout(timer); video = undefined; failed = false; };
  });
</script>

<svelte:document bind:visibilityState />

<VideoStatus name="Open Avatar" bind:visible {connected} {failed}
  label={video?.label} channel={video?.channel} live={!!video?.live}
  metrics={video?.metrics} warning={video?.warning} />
