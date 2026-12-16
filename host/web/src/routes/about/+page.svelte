<script lang="ts">
  import { asset } from "$app/paths";
  import { SOURCE_URL } from "#web/site.ts";
</script>

<svelte:head><title>TWGlass — about</title></svelte:head>

<section class="wrap stack page">
  <span class="eyebrow">About TWGlass</span>
  <h1>Throttle Warriors Glass</h1>
  <p>
    TWGlass is a mod platform for the DJI Goggles 3: it installs small modules next to the stock
    software, starts them, and gives the goggles back their stock state when asked.
  </p>

  <h2>Credits</h2>
  <p>ArkanaDigital develops TWGlass independently from <a href="https://github.com/tinkerglass-org/tinkerglass">tinkerglass</a> by Zuim and contributors. Both projects build on work by grom-labs.</p>
  <ul>
    <li><strong>toolya</strong> — <a href="https://toolya.dev">https://toolya.dev</a>, by grom-labs (AGPL-3.0)</li>
    <li><strong>natartos</strong>, by grom-labs (AGPL-3.0)</li>
    <li><a href="https://github.com/TamairNV/analog-n3">TamairNV/analog-n3</a>
      — N3 Analog receiver runtime (Sparrow2 hooks, CVBS daemon, in-goggles menu/display and boot hook)
      and reference for BBD1 recordings and SHM3 video (GPL-3.0-or-later; source and license in
      <code>mods/analog/n3/analog-n3</code>)</li>
    <li><a href="https://github.com/nitinbngowda/OpenN3Display">OpenN3Display</a> contributors
      — USB debugging readiness, firmware checks, N3 receiver control and preview color conversion
      (<a href={asset("OpenN3Display-MIT.txt")}>MIT license</a>)</li>
  </ul>
  <p class="small muted">Their copyright notices are kept in the NOTICE file that comes with the source.
    The libraries and fonts TWGlass ships are listed in <a href="{SOURCE_URL}/blob/main/THIRD-PARTY-NOTICES">THIRD-PARTY-NOTICES</a>.</p>

  <h2>License</h2>
  <p>
    TWGlass is free software: you can redistribute it and/or modify it under the terms of the GNU
    Affero General Public License, version 3 or (at your option) any later version.
    It comes with <strong>no warranty</strong>, to the extent permitted by law; see the
    <a href="https://www.gnu.org/licenses/agpl-3.0.html">GNU AGPL</a> for details.
  </p>
  <p>
    <a href={SOURCE_URL}>View source on GitHub</a>
  </p>

  <h2>Trademarks</h2>
  <p class="small muted">Not affiliated with, authorized, or endorsed by DJI. DJI, Goggles 3, and related
    product names are trademarks of SZ DJI Technology Co., Ltd.</p>
</section>

<style>
  .page { max-width: 850px; padding-block: clamp(40px, 7vw, 88px); }
  h2 { padding-top: 24px; margin-top: 12px; border-top: 1px solid var(--line); }
  ul { margin: 0; padding-left: 20px; }
  li::marker { color: var(--accent); }
  p { color: #c4cfde; }
</style>
