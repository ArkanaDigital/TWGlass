<script lang="ts">
  import { onMount } from "svelte";
  import { analogSettings } from "#mods/analog/web/n3analog.ts";
  import {
    cameraChanges, cameraPicture, cameraProfilesKey, maxCameraName, parseCameraProfiles, saveCameraProfiles, type CameraProfile,
  } from "#mods/analog/web/n3profiles.ts";

  let { settings, disabled, apply }: {
    settings: Record<string, string | null>;
    disabled: boolean;
    apply: (changes: Record<string, string>) => void;
  } = $props();

  let profiles = $state.raw<CameraProfile[]>([]);
  let selected = $state(""), name = $state(""), error = $state(""), notice = $state("");
  let available = $state(false);
  let source: string | null;
  const current = $derived(cameraPicture(settings));
  const profile = $derived(profiles.find(p => p.name === selected));
  const changes = $derived(profile ? cameraChanges(profile, settings) : {});
  const different = $derived(Object.keys(changes).length > 0);
  const duplicate = $derived(profiles.some(p => p.name.toLowerCase() === name.trim().toLowerCase()));

  function load() {
    error = notice = selected = "";
    try {
      source = localStorage.getItem(cameraProfilesKey);
      profiles = parseCameraProfiles(source);
      available = true;
    } catch {
      available = false;
      error = "Could not read camera profiles in this browser. The goggles’ settings are still available.";
    }
  }
  onMount(load);

  function save(next: CameraProfile[], select: string, message: string) {
    notice = error = "";
    try {
      const saved = saveCameraProfiles(localStorage, source, next);
      if (!saved) {
        load();
        if (available) error = "Profiles changed in another tab. Review the list and try again.";
        return;
      }
      source = saved.raw;
      profiles = saved.profiles;
      selected = select;
      name = "";
      notice = message;
    } catch {
      error = "Could not save camera profiles. Check the name and browser storage.";
    }
  }

  function update(p: CameraProfile) {
    if (confirm(`Replace “${p.name}” with the current picture settings?`))
      save(profiles.map(old => old === p ? { name: p.name, picture: current } : old), p.name, "Updated in this browser.");
  }
  function remove(p: CameraProfile) {
    if (confirm(`Delete “${p.name}” from this browser?`))
      save(profiles.filter(old => old !== p), "", "Profile deleted.");
  }
</script>

<details>
  <summary>Camera profiles{profiles.length ? ` (${profiles.length})` : ""}</summary>
  <div class="stack">
    {#if available}
      <p class="small muted">Profiles stay in this browser. Choose a camera and press Apply to change the highlighted picture settings. Channel, antennas and HUD stay as they are.</p>
      {#if profiles.length}
        <div class="row">
          <label class="control small">Saved profile
            <select bind:value={selected} {disabled} onchange={() => { notice = error = ""; }}>
              <option value="">Select a camera</option>
              {#each profiles as p (p.name)}<option value={p.name}>{p.name}</option>{/each}
            </select>
          </label>
          {#if profile}
            <button class="primary" disabled={disabled || !different} onclick={() => {
              notice = error = "";
              apply(changes);
            }}>Apply</button>
            <button disabled={disabled || !Object.keys(current).length} onclick={() => update(profile)}>Update</button>
            <button class="danger" {disabled} onclick={() => remove(profile)}>Delete</button>
          {/if}
        </div>
        {#if profile}
          <div class="preview small" aria-live="polite">
            {#each Object.entries(profile.picture) as [key, value] (key)}
              <span class:changed={changes[key]}>{analogSettings[key].label} · {changes[key] ? `${settings[key] ?? "Not set"} → ` : ""}{value}</span>
            {/each}
            {#if !different}<span class="pill ok">Matches goggles</span>{/if}
          </div>
        {/if}
      {/if}
      <div class="row">
        <label class="control small">New profile name
          <input type="text" bind:value={name} placeholder="Camera name" maxlength={maxCameraName} {disabled} />
        </label>
        <button disabled={disabled || !name.trim() || duplicate || !Object.keys(current).length}
          onclick={() => save([...profiles, { name: name.trim(), picture: current }], name.trim(), "Saved in this browser.")}>
          Save current picture
        </button>
      </div>
      {#if duplicate}
        <p class="small muted">This name is taken. Select the saved profile to update it.</p>
      {:else if !Object.keys(current).length}
        <p class="small muted">Choose a picture setting below before saving a profile.</p>
      {/if}
    {/if}
    {#if notice}<p class="small" role="status">{notice}</p>{/if}
    {#if error}<p class="note warn" role="alert">{error}</p>{/if}
  </div>
</details>

<style>
  details { border-block: 1px solid var(--line); padding-block: 10px; min-width: 0; }
  .stack { margin-top: 10px; gap: 12px; }
  .row { align-items: end; }
  label { flex: 1 1 15rem; max-width: 26rem; min-width: 0; }
  select, input { min-width: 0; width: 100%; }
  .preview { display: flex; flex-wrap: wrap; gap: 6px 16px; color: var(--muted); }
  .changed { color: var(--accent); }
</style>
