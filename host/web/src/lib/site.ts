// What this build of the site is, fixed at build time: where it comes from (CI sets the VITE_TG_*
// variables) and which mod bundle belongs to it (vite.config.ts hashes static/bundle/).
import type { Source } from "#core/bundle.ts";

/** package.json's version plus the build's suffix, as the mod bundle gets it (vite.config.ts) */
export const VERSION: string = import.meta.env.VITE_TG_VERSION;

/** "official" on the production site, "preview" on PR and explicit development previews. */
export const SOURCE: Source = import.meta.env.VITE_TG_SOURCE === "preview" ? "preview" : "official";
export const IS_DEV = SOURCE === "preview" && import.meta.env.VITE_TG_DEV === "1";
export const PREVIEW_PR: string | undefined = import.meta.env.VITE_TG_PR || undefined;
/** the pull request's title when the preview was built (shown in the preview banner) */
export const PREVIEW_TITLE: string | undefined = import.meta.env.VITE_TG_PR_TITLE?.trim() || undefined;
/** this site's source repository (CI sets it) */
export const REPO_URL = "https://github.com/ArkanaDigital/TWGlass";
export const SOURCE_URL = import.meta.env.VITE_TG_REPO || REPO_URL;
/** the pull request a preview was built from */
export const PREVIEW_URL: string | undefined = PREVIEW_PR && SOURCE_URL ? `${SOURCE_URL}/pull/${PREVIEW_PR}` : undefined;

/** the mod bundle, relative to the base path (copied into static/ by `tg web` and CI) */
export const BUNDLE_PATH = "bundle/twglass.zip";
/** sha256 of the bundle this build was made with; null when it was built without one */
export const BUNDLE_SHA256: string | null = import.meta.env.VITE_TG_BUNDLE_SHA256 || null;
