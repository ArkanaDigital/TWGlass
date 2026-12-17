<script lang="ts">
  import "../app.css";
  import { onMount } from "svelte";
  import { resolve } from "$app/paths";
  import { page } from "$app/state";
  import { app } from "#web/app.svelte.ts";
  import Icon from "#web/components/Icon.svelte";
  import UpdateNotice from "#web/components/UpdateNotice.svelte";
  import { connection, standaloneSession } from "#web/connection.svelte.ts";
  import { firmwareWarning } from "#web/firmware.ts";
  import { COLORS, DARK } from "#web/pwa.ts";
  import { IS_DEV, PREVIEW_PR, PREVIEW_TITLE, PREVIEW_URL, REPO_URL, SOURCE, VERSION } from "#web/site.ts";
  import { updates } from "#web/update.svelte.ts";
  let { children } = $props();

  onMount(() => {
    updates.idle = () => !app.dev && !app.busy && !standaloneSession.connected && !standaloneSession.busy;   // nothing connected, nothing running: a switch costs nothing
    void updates.start();
  });
  // phones: the firmware warning stays on screen, its explanation opens on a tap
  let explain = $state(typeof matchMedia === "undefined" || matchMedia("(min-width: 600px)").matches);
  const fwWarn = $derived(firmwareWarning(connection.fw, connection.connected, connection.enforcing));
  const here = (p: string) => page.url.pathname.endsWith(p) ? "page" : undefined;
  // the app's state is in this bundle anyway (UpdateNotice); the header shows whether the mods run
  const running = $derived(standaloneSession.running || (connection.connected && app.running && !app.lost));
</script>

<svelte:head>
  <title>TWGlass</title>
  <!-- browser and installed-app title bar: the page background (app.css --bg; previews: --warn-soft) -->
  <meta name="theme-color" media="(prefers-color-scheme: light)" content={SOURCE === "preview" ? COLORS.warnSoft : COLORS.bg} />
  <meta name="theme-color" media="(prefers-color-scheme: dark)" content={SOURCE === "preview" ? DARK.warnSoft : DARK.bg} />
</svelte:head>

<div class="banners">
  {#if SOURCE === "preview"}
    <div class="preview" role="alert">
      <div class="wrap">
        <div class="pv-top"><Icon name="alert" size={18} /><span class="pv-head">
          {#if IS_DEV}
            <strong>Development build: latest main branch, not a release.</strong>
          {:else}
            <strong>Unchecked code: a preview of
              {#if PREVIEW_URL}<a href={PREVIEW_URL} target="_blank" rel="noopener">pull request #{PREVIEW_PR}</a>{:else}a pull request{PREVIEW_PR ? ` (#${PREVIEW_PR})` : ""}{/if}.</strong>
            {#if PREVIEW_TITLE}<span class="pv-title" title={PREVIEW_TITLE}>{PREVIEW_TITLE}</span>{/if}
          {/if}
        </span></div>
        <span class="pv-body">{IS_DEV ? "This build may be unstable. Use it at your own risk." : "Nobody has reviewed it yet. Use it only if you trust the change."} "Try" runs it until the goggles restart.</span>
      </div>
    </div>
  {/if}
  {#if fwWarn}
    <div class="fw" role="alert" data-testid="fw-warning">
      <details class="wrap fw-in" bind:open={explain}>
        <summary><Icon name="alert" size={24} /><strong>{fwWarn.title}: mods may not work</strong><span class="why">Why?</span></summary>
        <span>{fwWarn.body}</span>
      </details>
    </div>
  {/if}
</div>

<header class="top">
  <div class="wrap bar">
    <a class="brand" href={resolve("/")} aria-label="TWGlass home">
      <svg viewBox="0 0 100 49" width="49" height="25" aria-hidden="true"><path fill="var(--accent)" d="M0 0H100L92 10H56V25L50 33 44 25V10H8ZM12 15H26L36 31 41 24 47 33 36 49ZM88 15H74L64 31 59 24 53 33 64 49Z"/></svg>
      <span>TWGlass</span>
    </a>
    <nav aria-label="Main">
      <a href={resolve("/mods")} aria-current={here("/mods/")}>Mods</a>
      <a href={resolve("/about")} aria-current={here("/about/")}>About</a>
      <a class="source" href={REPO_URL} aria-label="GitHub repository"><Icon name="github" size={19}/></a>
      <a class="app" href={resolve("/app")} aria-current={here("/app/")}>
        <Icon name={connection.connected || standaloneSession.connected ? "monitor" : "plug"} size={16} /> App
        {#if running}<span class="dot live" role="img" aria-label="Mods running"></span>{/if}
      </a>
    </nav>
  </div>
</header>

<main>{@render children()}</main>

<footer>
  <div class="wrap foot">
    <div class="foot-nav">
      <strong>TWGlass <span class="mono">{VERSION}</span></strong>
      <a href={resolve("/about")}>Credits &amp; licenses</a>
      <a href={REPO_URL}>Source</a>
      <a href="{REPO_URL}/issues">Report an issue</a>
    </div>
    <p>Based on <a href="https://github.com/tinkerglass-org/tinkerglass">tinkerglass</a>,
      toolya — <a href="https://toolya.dev">https://toolya.dev</a> and <a href="https://github.com/grom-labs/natartos">natartos</a>.
      Independent software, unaffiliated with DJI.</p>
  </div>
</footer>

<UpdateNotice />

<style>
  /* stay on screen while scrolling, on every page */
  .banners { position: sticky; top: 0; z-index: 10; }
  .preview { background: var(--warn-soft); color: var(--ink); font-size: 15px; padding-block: 8px; border-bottom: 3px solid var(--warn); }
  .preview a { color: inherit; text-decoration: underline; }
  .preview .pv-top { padding-block: 4px; display: flex; gap: 8px; align-items: center; color: var(--ink); }
  .preview .pv-top :global(svg) { color: var(--warn); flex: none; }
  .preview span { display: block; padding-bottom: 4px; }
  /* always shown (the banner does not collapse), lined up with the text next to the icon */
  .preview .pv-body { padding-left: 26px; }
  /* the PR's title on a second line, one line long (the full title on hover and on the PR) */
  .preview .pv-head { display: flex; flex-direction: column; min-width: 0; padding-bottom: 0; }
  .preview .pv-title { padding-bottom: 0; font-size: 0.93em; color: var(--muted); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .fw { background: var(--warn); color: var(--surface); padding-block: 12px; box-shadow: 0 4px 14px rgb(0 0 0 / 0.15); }
  .fw summary { display: flex; gap: 12px; align-items: center; font-weight: inherit; list-style: none; }
  .fw summary::-webkit-details-marker { display: none; }
  .fw summary :global(svg) { flex: none; }
  .fw .why { margin-left: auto; padding: 0 0 0 8px; font-size: 13.5px; text-decoration: underline; }
  .fw details[open] .why { display: none; }
  .fw strong { font-size: 16.5px; }
  .fw span { display: block; font-size: 14px; max-width: 90ch; padding: 4px 0 2px 36px; }
  .top { border-bottom: 1px solid var(--line); background: var(--bg); }
  .bar, .brand, nav, nav a, .foot-nav { display: flex; align-items: center; }
  .bar { min-height: 78px; justify-content: space-between; }
  .brand { gap: 11px; color: var(--ink); font-size: 23px; letter-spacing: -.055em; font-weight: 800; }
  a { text-decoration: none; }
  nav { gap: clamp(16px, 3vw, 40px); font-weight: 650; font-size: 14px; }
  nav a { min-height: 44px; color: #d2d8e1; }
  nav a:hover, nav a[aria-current], footer a:hover { color: var(--accent); }
  nav .app { padding: 0 20px; min-height: 40px; gap: 8px; color: var(--accent); border: 1px solid #efc38180; border-radius: 7px; }
  nav .app:hover, nav .app[aria-current] { background: var(--accent-soft); border-color: var(--accent); }
  .dot { color: var(--ok); }
  main { min-height: 64vh; }
  footer { border-top: 1px solid var(--line); color: var(--muted); }
  .foot { padding-block: 32px; display: grid; gap: 14px; font-size: 13px; }
  .foot-nav { flex-wrap: wrap; gap: 10px 24px; }
  .foot-nav strong { margin-right: auto; color: var(--ink); }
  .foot-nav span { color: var(--muted); font-weight: 400; }
  footer a { color: var(--ink); }
  @media (max-width: 640px) {
    .bar { min-height: 66px; }
    .brand { font-size: 19px; gap: 6px; }
    .brand svg { width: 35px; }
    nav { font-size: 13px; gap: 16px; }
    .source { display: none; }
    nav .app { padding: 0 11px; gap: 5px; min-height: 44px; }
    .foot-nav strong { width: 100%; }
  }
  @media (max-width: 365px) { .brand span { display: none; } }
</style>
