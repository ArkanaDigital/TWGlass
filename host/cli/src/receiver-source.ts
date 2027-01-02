// Pinned sources keep both receivers buildable offline. Only unpack the build inputs.
import { createHash } from "node:crypto";
import { cpSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { unzipSync } from "fflate";

export function extractReceiver(dir: string, name: string, checksum: string, inputs: RegExp) {
  const bytes = readFileSync(new URL(`../../../third_party/${name}.zip`, import.meta.url));
  if (createHash("sha256").update(bytes).digest("hex") !== checksum)
    throw new Error(`Source checksum mismatch in third_party/${name}.zip`);

  const prefix = name + "/";
  for (const [path, data] of Object.entries(unzipSync(bytes))) {
    const rel = path.slice(prefix.length);
    if (!path.startsWith(prefix) || !inputs.test(rel) || rel.includes("..") || rel.endsWith("/")) continue;
    const file = join(dir, rel);
    mkdirSync(dirname(file), { recursive: true });
    writeFileSync(file, data);
  }
}

export function prepareAvatar(local: string, tmp: string): string {
  const dir = join(tmp, "avatar");
  extractReceiver(dir, "open-avatar-234f181db17df51622f63b30d0c200c6a4f7f9df",
    "4a96fa143c100057e68c6c651ccd8aa8760cff5b158eff4584b23763fe4e0150",
    /^((assets|dsp\/m7|include|preload|service)\/[\w./-]+|avatar_menu\.c|test\/aircraft_test\.c)$/);
  cpSync(local, dir, { recursive: true });
  // The upstream DSP and service still include the old fpvOS header by name.
  writeFileSync(join(dir, "gen/tg_fpvos_contract.h"), '#include "tg_avatar_contract.h"\n');
  return dir;
}
