// Installable app: the web app manifest and its icons. Both are prerendered endpoints
// (routes/manifest.webmanifest, routes/icons/[file]), generated at build time, so a preview can
// say so in its name and colour, and the PNGs need no image tool: the mark is drawn here.
import { encodePng } from "#core/png.ts";

/** Tokens from app.css (:root, light scheme) and its dark scheme; a test keeps them equal. */
export const COLORS = {
  bg: "#0a0f17",
  accent: "#efc381",
  accentInk: "#141820",
  warn: "#ffae65",
  warnSoft: "#392618",
} as const;
export const DARK = { bg: "#0a0f17", warnSoft: "#392618" } as const;

/** What Chrome needs to install (a 192 and a 512 px icon) plus a maskable one for Android's
 *  icon shapes. PNG, not SVG: Android's installed apps (WebAPKs) want bitmaps. */
export const ICONS = [
  { file: "icon-192.png", size: 192, purpose: "any" },
  { file: "icon-512.png", size: 512, purpose: "any" },
  { file: "maskable-512.png", size: 512, purpose: "maskable" },
] as const;
export type Icon = (typeof ICONS)[number];

export interface SiteKind {
  preview: boolean;
  pr?: string;
  dev?: boolean;
}

export interface WebManifest {
  name: string;
  short_name: string;
  description: string;
  start_url: string;
  scope: string;
  display: "standalone";
  background_color: string;
  theme_color: string;
  icons: { src: string; sizes: string; type: "image/png"; purpose: Icon["purpose"] }[];
}

/** The manifest. Its URLs are relative to the manifest itself (`<base>/manifest.webmanifest`),
 *  so one file works under any base path (TG_BASE, `tg web --base`). No `id`: it defaults to
 *  start_url, so each base path (and each preview origin) is an app of its own. */
export function webManifest(site: SiteKind): WebManifest {
  const pr = site.pr ? ` #${site.pr}` : "";
  return {
    name: site.preview ? site.dev ? "TWGlass development (unstable)" : `TWGlass preview${pr} (unchecked code)` : "TWGlass",
    short_name: site.preview ? site.dev ? "TWGlass dev" : `TWGlass preview${pr}` : "TWGlass",
    description: "Install and manage mods on DJI Goggles 3 over USB.",
    start_url: "app/",
    scope: "./",
    display: "standalone",
    background_color: COLORS.bg,
    theme_color: site.preview ? COLORS.warnSoft : COLORS.bg,
    icons: ICONS.map((i) => ({ src: `icons/${i.file}`, sizes: `${i.size}x${i.size}`, type: "image/png", purpose: i.purpose })),
  };
}

const rgb = (hex: string) => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16));
/** coverage of a pixel by a shape, from the signed distance (px) to its edge: 1 px anti-aliasing */
const cover = (sd: number) => Math.min(1, Math.max(0, 0.5 - sd));

/** docs/images/mark.svg in a 100 × 49 box, symmetric about the vertical axis. */
function wing(x: number, y: number): boolean {
  x = Math.abs(x);
  if (y < 0 || y >= 49) return false;
  if (y < 10) return x <= 50 - 0.8 * y;
  if (x <= 6 && y <= 33 - 4 * x / 3) return true;
  if (y < 15 || x > 38 - 12 * (y - 15) / 17) return false;
  if (y <= 31 && x >= 24 - 5 * (y - 15) / 8) return true;
  return y >= 24 && x <= 9 + 5 * (y - 24) / 7 &&
    x >= (y < 33 ? 9 - 2 * (y - 24) / 3 : 3 + 11 * (y - 33) / 16);
}

export function iconRgba(size: number, purpose: Icon["purpose"], preview = false): Uint8Array {
  const [fr, fg, fb] = rgb(preview ? COLORS.warnSoft : COLORS.bg);
  const [mr, mg, mb] = rgb(preview ? COLORS.warn : COLORS.accent);
  // Even the wing tips stay within the 40% maskable safe radius.
  const k = 100 / ((purpose === "maskable" ? 0.70 : 0.80) * size);
  const c = size / 2, corner = 0.19 * size, inner = c - corner;
  const out = new Uint8Array(size * size * 4);
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      const px = x + 0.5 - c, py = y + 0.5 - c;
      const qx = Math.abs(px) - inner, qy = Math.abs(py) - inner;
      const square = purpose === "maskable" ? 1
        : cover(Math.hypot(Math.max(qx, 0), Math.max(qy, 0)) + Math.min(Math.max(qx, qy), 0) - corner);
      const u = px * k, v = py * k + 24.5, d = k / 4;
      const mark = (+wing(u - d, v - d) + +wing(u + d, v - d) + +wing(u - d, v + d) + +wing(u + d, v + d)) / 4;
      const o = (y * size + x) * 4;
      out[o] = Math.round(fr + (mr - fr) * mark);
      out[o + 1] = Math.round(fg + (mg - fg) * mark);
      out[o + 2] = Math.round(fb + (mb - fb) * mark);
      out[o + 3] = Math.round(255 * square);
    }
  }
  return out;
}

export const iconPng = (icon: Icon, preview = false) => encodePng(icon.size, icon.size, iconRgba(icon.size, icon.purpose, preview));
