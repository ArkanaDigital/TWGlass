// SvelteKit (static output via adapter-static): every page is prerendered; the
// /app route runs client-only (WebUSB). TG_BASE sets the base path, e.g.
// /tinkerglass for a GitHub project page or /pr-42 for a preview.
import adapter from "@sveltejs/adapter-static";
import { sveltekit } from "@sveltejs/kit/vite";
import { createHash } from "node:crypto";
import { existsSync, readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { defineConfig } from "vite";
import { buildVersion } from "../cli/src/build.ts";
import { modProxy } from "../cli/src/proxy-dev.ts";
import { targets } from "../core/src/targets.ts";

const repo = fileURLToPath(new URL("../..", import.meta.url));
// the mod bundle `tg web` / CI copied in: the app and the service worker accept only this one
// (site.ts BUNDLE_SHA256), so a page never installs a bundle from another deploy
function assetSha256(path: string) {
  const file = fileURLToPath(new URL(`static/${path}`, import.meta.url));
  return existsSync(file) ? createHash("sha256").update(readFileSync(file)).digest("hex") : "";
}

function g2BundleDigests() {
  const file = fileURLToPath(new URL(`static/${targets.zv900.analog.pigeonNative.manifest}`, import.meta.url));
  if (!existsSync(file)) return { manifest: "", receiver: "" };
  const raw = readFileSync(file);
  const manifest = JSON.parse(raw.toString()) as { entries?: { role: string; sha256: string }[] };
  return {
    manifest: createHash("sha256").update(raw).digest("hex"),
    receiver: manifest.entries?.find((e) => e.role === "receiver")?.sha256 ?? "",
  };
}

export default defineConfig({
  plugins: [
    modProxy(),
    sveltekit({
      adapter: adapter({ strict: true }),
      paths: { base: (process.env.TG_BASE ?? "") as "" | `/${string}` },
      // registered by the page (lib/update.svelte.ts): production builds only, with an update prompt
      serviceWorker: { register: false },
    }),
  ],
  define: {
    "import.meta.env.VITE_TG_BUNDLE_SHA256": JSON.stringify(assetSha256("bundle/twglass.zip")),
    "import.meta.env.VITE_TG_N3_SHA256": JSON.stringify(assetSha256("bundle/n3-decoder")),
    "import.meta.env.VITE_TG_G2_SHA256": JSON.stringify(g2BundleDigests().receiver),
    "import.meta.env.VITE_TG_G2_MANIFEST_SHA256": JSON.stringify(g2BundleDigests().manifest),
    // the mod bundle's version rule (buildVersion: -dev-/-pr- suffixes), so the footer matches it
    "import.meta.env.VITE_TG_VERSION": JSON.stringify(buildVersion(repo)),
  },
  // host/core, contract/ and mods/*/web live outside host/web
  server: { fs: { allow: [repo] }, port: 5173 },
});
