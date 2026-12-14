<script lang="ts">
  import { asset, resolve } from "$app/paths";
  import Icon from "#web/components/Icon.svelte";
  import firmware from "../../../../contract/firmware.json";

  const screens = [
    { name: "Menu", image: asset("goggles/rail.png"), alt: "TWGlass category rail with Mods highlighted",
      tip: "Push the joystick left from the home screen. Move up or down to choose a category." },
    { name: "Mods", image: asset("goggles/mods.png"), alt: "Mods list open to the left of the category rail",
      tip: "Push left or press the joystick to open a category. Press Back to return to the menu." },
    { name: "Analog FPV", image: asset("goggles/analog.png"), alt: "Analog FPV settings with bandwidth highlighted",
      tip: "Adjust a value with left or right. Settings marked live take effect immediately." },
    { name: "HUD", image: asset("goggles/signal.png"), alt: "R1 reception with four antenna readings and a signal level of −52 dB",
      tip: "Check the channel and antenna levels beside a 4:3 picture. A widescreen picture puts them along the bottom." },
  ];
  let selected = $state(1);
  let screen = $derived(screens[selected]);

  const features = [
    { icon: "goggles", name: "Analog FPV", text: "Scan the band, pick a channel and tune the picture from the goggles." },
    { icon: "monitor", name: "PC Display", text: "Use your goggles as a private monitor with optional head tracking." },
    { icon: "image", name: "Backgrounds", text: "Wake up to Bromo at dawn, or bring your own home screen." },
  ] as const;
</script>

<svelte:head>
  <title>TWGlass — Throttle Warriors Glass</title>
  <meta name="description" content="Manage DJI Goggles 3 mods over USB with TWGlass. Explore analog FPV, PC Display and custom backgrounds." />
</svelte:head>

<section class="hero">
  <img class="landscape" src={asset("bromo.webp")} fetchpriority="high" alt="" width="1862" height="845" />
  <div class="wrap inside">
    <div class="copy">
      <span class="eyebrow">Throttle Warriors Glass</span>
      <h1>TW<span>Glass</span></h1>
      <p>Make DJI Goggles 3 your own. Set up analog FPV, stream from your PC and manage mods over USB.</p>
      <div class="actions">
        <a class="btn primary big" href={resolve("/app")}>Open app <span aria-hidden="true">→</span></a>
        <a class="explore" href={resolve("/mods")}>Explore mods <Icon name="chevron" size={16}/></a>
      </div>
    </div>
    <div class="legend">
      <span><Icon name="chip" size={16}/> Firmware {firmware.latest}</span>
      <span class="location"><i></i>Bromo &nbsp; / &nbsp; East Java</span>
    </div>
  </div>
</section>

<section class="wrap collection" aria-label="Featured mods">
  {#each features as f (f.name)}
    <article>
      <div class="title"><Icon name={f.icon} size={25}/><h2>{f.name}</h2></div>
      <p>{f.text}</p>
    </article>
  {/each}
</section>

<section class="wrap" id="goggles" aria-labelledby="goggles-title">
  <div class="preview">
    <div>
      <span class="eyebrow">Goggles 3</span>
      <h2 id="goggles-title">Inside the goggles</h2>
      <div class="views" role="group" aria-label="Simulated goggles view">
        {#each screens as choice, i}
          <button aria-pressed={selected === i} onclick={() => selected = i}>{choice.name}</button>
        {/each}
      </div>
      <p aria-live="polite">{screen.tip}</p>
    </div>
    <figure>
      <div class="display" class:hud={screen.name === "HUD"}>
        <img class="scene" src={asset("bromo.webp")} alt="" loading="lazy" />
        <img class="osd" src={screen.image} alt={screen.alt} />
      </div>
      <figcaption>Simulated view · <a href={screen.image}>Open overlay at full size</a></figcaption>
    </figure>
  </div>
</section>

<section class="wrap">
  <div class="guide">
    <div><span class="eyebrow">Before you connect</span><h2>Start on the bench.</h2></div>
    <div class="stack">
      <p>Use Chrome or Edge and a USB-C data cable. Keep the aircraft disarmed during setup. Video can cut out when the goggles restart.</p>
      <p>Choose <strong>Try</strong> for one session, or <strong>Install</strong> to keep the mods. You decide whether they start at power-on.</p>
    </div>
  </div>
</section>

<style>
  .hero { position: relative; isolation: isolate; background: #080f18; }
  .landscape, .hero::after { position: absolute; inset: 0; width: 100%; height: 100%; z-index: -2; object-fit: cover; object-position: 64% 44%; }
  .hero::after { content: ""; z-index: -1; background: linear-gradient(90deg,#050b14eb 0%, #060d179c 32%, transparent 66%), linear-gradient(0deg,#080e17e8, transparent 34%); }
  .inside { min-height: clamp(570px, 70svh, 850px); display: grid; grid-template-rows: 1fr auto; }
  .copy { align-self: center; padding: 78px 0 50px; }
  .eyebrow { font-size: 12px; letter-spacing: .24em; }
  .eyebrow::before { width: 38px; height: 1px; }
  h1 { font-size: clamp(88px, 9.3vw, 152px); font-weight: 800; line-height: 1; letter-spacing: -.076em; margin: 18px 0 26px -.045em; }
  h1 span { font-weight: 530; letter-spacing: -.07em; }
  .copy p { max-width: 455px; font-size: clamp(17px,1.38vw,21px); color: #e0e5eb; line-height: 1.65; font-weight: 480; text-wrap: pretty; }
  .actions, .explore, .legend, .legend span, .title { display: flex; align-items: center; }
  .actions { margin-top: 36px; gap: 30px; flex-wrap: wrap; }
  .primary { min-width: 166px; gap: 22px; font-weight: 770; }
  .primary span { font: 24px/20px system-ui; }
  .explore { text-decoration: none; font-weight: 680; min-height: 46px; gap: 6px; color: var(--ink); }
  .explore:hover { color: var(--accent); }
  .legend { padding: 24px 0 30px; justify-content: space-between; color: #d0d6dc; font: 12px/1.4 var(--f-mono); }
  .legend span { gap: 10px; }
  .location { font-size: 11px; text-transform: uppercase; letter-spacing: .16em; }
  .location i { border: 1px solid var(--accent); width: 9px; height: 9px; transform: rotate(45deg); }
  .collection { display: grid; grid-template-columns: repeat(3,1fr); padding-block: clamp(40px,4vw,72px); }
  article { padding-inline: clamp(24px,3.8vw,64px); }
  article:first-child { padding-left: 0; }
  article:last-child { padding-right: 0; }
  article + article { border-left: 1px solid var(--line); }
  .title { gap: 14px; color: var(--accent); margin-bottom: 12px; }
  .title h2 { color: var(--ink); font-size: 21px; }
  article p, .guide p { color: var(--muted); max-width: 40ch; }
  .preview { display: grid; align-items: center; grid-template-columns: 2fr 3fr; gap: 6%; padding-block: 54px; border-top: 1px solid var(--line); }
  .preview h2 { margin: 12px 0 26px; font-size: clamp(32px, 3.2vw, 46px); letter-spacing: -.05em; line-height: 1.08; }
  .preview p { color: var(--muted); max-width: 42ch; margin-top: 18px; min-height: 5em; }
  .views { display: flex; gap: 6px; flex-wrap: wrap; }
  .views button { min-height: 44px; font-size: 14px; padding: 8px 14px; }
  .views button[aria-pressed="true"] { background: var(--grad); color: var(--accent-ink); border-color: transparent; }
  figure { min-width: 0; margin: 0; }
  .display { position: relative; aspect-ratio: 16/9; border-radius: 14px; overflow: hidden; background: #020407; }
  .scene { width: 100%; height: 100%; object-fit: cover; display: block; margin-inline: auto; }
  .osd { position: absolute; top: 8.3333%; right: 6.6667%; width: 47.1875%; }
  .hud .scene { width: 75%; }
  .hud .osd { top: 42.1296%; left: 89.1146%; width: 6.40625%; }
  figcaption { text-align: right; margin-top: 10px; font-size: 13px; color: var(--muted); }
  .guide { display: grid; grid-template-columns: 1fr 1fr; gap: 30px; border-top: 1px solid var(--line); padding-block: 64px; }
  .guide h2 { font-size: clamp(32px, 4vw, 56px); letter-spacing: -.055em; margin-top: 14px; }
  .guide p { max-width: 60ch; }
  strong { color: var(--ink); }
  @media (max-width: 760px) {
    .landscape { object-position: 76% 50%; height: 68%; }
    .hero::after { background: linear-gradient(0deg,#080f18 33%,#080f18cb 51%, transparent 83%); }
    .inside { min-height: 0; padding-inline: 23px; }
    .copy { padding: clamp(205px, 30svh, 315px) 0 12px; }
    .eyebrow { font-size: 10px; letter-spacing: .18em; }
    h1 { font-size: clamp(62px,18vw,100px); margin: 11px 0 18px -.045em; }
    .copy p { font-size: 16px; }
    .actions { margin-top: 24px; gap: 16px; font-size: 14px; }
    .primary { font-size: 14px; min-width: 0; padding: 12px 17px; min-height: 48px; gap: 12px; }
    .legend { font-size: 11px; padding-block: 16px 24px; }
    .legend .location { display: none; }
    .collection, .guide { grid-template-columns: 1fr; padding-block: 18px 32px; }
    .collection { padding-inline: 23px; }
    article { padding: 25px 0; }
    article + article { border-left: none; border-top: 1px solid var(--line); }
    .preview { grid-template-columns: 1fr; gap: 12px; padding-block: 36px; }
    .preview h2 { margin-bottom: 18px; }
    .preview p { margin-top: 14px; }
    .views button { padding-inline: 10px; }
    .guide { padding-block: 36px; }
  }
</style>
