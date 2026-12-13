<script lang="ts">
  import { resolve } from "$app/paths";
  import ModCatalog from "#web/components/ModCatalog.svelte";
  import { PREVIEW_PR } from "#web/site.ts";

  const found = import.meta.glob("../../../../../mods/*/mod.json", { eager: true, import: "default" });
</script>

<svelte:head><title>TWGlass — mods</title></svelte:head>

<section class="wrap stack page">
  <div class="row between intro">
    <div class="stack">
      <span class="eyebrow">DJI Goggles 3</span>
      <h1>Mod library</h1>
      <p class="muted">Choose what you need. Display and menu services are included.</p>
    </div>
    <a class="btn primary" href={resolve("/app")}>Open app →</a>
  </div>
  <ModCatalog {found} showAlpha={PREVIEW_PR !== undefined} />
</section>

<style>
  .page { padding-block: clamp(36px,5vw,74px); }
  .intro { margin-bottom: 22px; gap: 20px; }
</style>
