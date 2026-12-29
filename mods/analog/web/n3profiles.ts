// SPDX-License-Identifier: AGPL-3.0-or-later
import { analogSettings } from "./n3analog.ts";

export type CameraProfile = { name: string; picture: Record<string, string> };
export const cameraProfilesKey = "twglass.n3.cameraProfiles.v1";
export const maxCameraName = 40;

export function cameraPicture(settings: Record<string, string | null>) {
  const picture: Record<string, string> = {};
  const keys = ["picture_shape", "color_sat", "deinterlace", "picture_preset"];
  // Managed presets own these filters. Leave the pilot's manual values alone when recalling one.
  if (settings.picture_preset === "Custom") keys.push("click_filter", "hold_lost_lines", "temporal_filter");
  for (const key of keys) {
    const value = settings[key];
    if (typeof value === "string" && Object.hasOwn(analogSettings[key].options, value)) picture[key] = value;
  }
  return picture;
}

// Validate the entire list before editing it. A partial load could discard saved cameras on the next write.
export function parseCameraProfiles(raw: string | null): CameraProfile[] {
  if (raw === null) return [];
  const list: unknown = JSON.parse(raw);
  const invalid = new Error("Invalid N3 camera profiles.");
  if (!Array.isArray(list)) throw invalid;
  const names = new Set<string>();
  return list.map(entry => {
    const name = entry?.name;
    if (typeof name !== "string" || !name || name !== name.trim() || name.length > maxCameraName ||
        /[\u0000-\u001f\u007f]/.test(name) || names.has(name.toLowerCase())) throw invalid;
    names.add(name.toLowerCase());
    if (!entry.picture || typeof entry.picture !== "object" || Array.isArray(entry.picture)) throw invalid;
    const picture = cameraPicture(entry.picture);
    const count = Object.keys(picture).length;
    if (!count || Object.keys(entry.picture).length !== count) throw invalid;
    return { name, picture };
  });
}

export function saveCameraProfiles(storage: Pick<Storage, "getItem" | "setItem">, source: string | null, next: CameraProfile[]) {
  if (storage.getItem(cameraProfilesKey) !== source) return null;
  const raw = JSON.stringify(next);
  const profiles = parseCameraProfiles(raw);
  storage.setItem(cameraProfilesKey, raw);
  return { profiles, raw };
}

export function cameraChanges(profile: CameraProfile, settings: Record<string, string | null>) {
  return Object.fromEntries(Object.entries(cameraPicture(profile.picture)).filter(([k, v]) => settings[k] !== v));
}
