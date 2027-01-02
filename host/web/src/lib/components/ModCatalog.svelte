<script lang="ts">
  import { isDeveloperOnly, modMaturity, validateManifest } from "#core/mod/manifest.ts";

  let { found, showAlpha = false }: { found: Record<string, unknown>; showAlpha?: boolean } = $props();
  const catalog = $derived.by(() => {
    try {
      return {
        mods: Object.entries(found).map(([path, value]) => validateManifest(value, path))
          .filter((m) => showAlpha || !isDeveloperOnly(m)).sort((a, b) => a.name.localeCompare(b.name)),
        error: null,
      };
    } catch (error) {
      return { mods: [], error: error instanceof Error ? error.message : String(error) };
    }
  });
</script>

{#if catalog.error}
  <div class="note bad" role="alert">{catalog.error}</div>
{:else}
  <div class="grid">
    {#each catalog.mods as m, i (m.id)}
      <article class="card">
        <div class="row between meta">
          <span>MOD &nbsp; {String(i + 1).padStart(2, "0")}</span>
          {#if modMaturity(m) !== "stable"}<span class="pill warn">{modMaturity(m).toUpperCase()}</span>{/if}
        </div>
        <h2>{m.name}</h2>
        <p class="muted">{m.summary}</p>
        <details>
          <summary>Details <span class="mono">v{m.version}</span></summary>
          {#if m.description}<p class="small">{m.description}</p>{/if}
          {#if m.capabilities?.length}<p class="small muted">{m.capabilities.join(" · ")}</p>{/if}
          {#if m.schema === 2 && m.firmware}<p class="small muted">Tested firmware {m.firmware.join(", ")}</p>{/if}
          <div class="row small links">
            {#if m.links?.source}<a href={m.links.source}>Source</a>{/if}
            {#each m.links?.companions ?? [] as c (c.url)}<a href={c.url}>{c.label}</a>{/each}
          </div>
        </details>
      </article>
    {/each}
  </div>
{/if}

<style>
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(min(300px, 100%), 1fr)); gap: 16px; }
  .card { grid-template-rows: auto auto 1fr auto; gap: 12px; padding: 24px; }
  .card:has(details[open]) { border-color: var(--line-strong); }
  .meta { color: var(--accent); font: 11px var(--f-mono); letter-spacing: .13em; min-height: 25px; }
  details { padding-top: 14px; border-top: 1px solid var(--line); margin-top: 10px; }
  summary { color: var(--ink); }
  summary:hover { color: var(--accent); }
  summary span { float: right; color: var(--muted); font-weight: 400; }
  details p, .links { padding-top: 12px; }
  @media (pointer: coarse), (max-width: 600px) { .links a { display: inline-flex; align-items: center; min-height: 44px; min-width: 44px; } }
</style>
