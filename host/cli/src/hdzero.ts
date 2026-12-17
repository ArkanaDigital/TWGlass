// Only experimental HDZero builds need the upstream receiver. Compile against
// its pinned sources in the temporary build tree, with TWGlass's own viewer.
import { createHash } from "node:crypto";
import { cpSync, existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { dirname, join } from "node:path";
import { unzipSync } from "fflate";

const rev = "2fe579a2b441f63706706b657ecc95fc0a518a08";
const checksum = "627f26f10ee48af4ed9422ed03b511b948685b4601137f39e7216145f0c4bf35";
const url = `https://codeload.github.com/0x796935/tinkerglass-mod-hdzero/zip/${rev}`;
export const hdZeroArchive = join(homedir(), ".cache", "twglass", `hdzero-${rev}.zip`);

export async function prepareHDZero(local: string, tmp: string): Promise<string> {
  const cache = hdZeroArchive;
  const cached = existsSync(cache);
  let bytes: Uint8Array;
  if (cached) bytes = readFileSync(cache);
  else {
    const response = await fetch(url, { signal: AbortSignal.timeout(60_000) });
    if (!response.ok) throw new Error(`HDZero sources: ${response.status} from ${url}`);
    bytes = new Uint8Array(await response.arrayBuffer());
  }
  if (createHash("sha256").update(bytes).digest("hex") !== checksum)
    throw new Error(`HDZero source checksum mismatch: ${cached ? cache : url}`);
  if (!cached) {
    mkdirSync(dirname(cache), { recursive: true });
    writeFileSync(cache, bytes);
  }

  const dir = join(tmp, "hdzero");
  const prefix = `tinkerglass-mod-hdzero-${rev}/`;
  for (const [name, data] of Object.entries(unzipSync(bytes))) {
    const rel = name.slice(prefix.length);
    if (!name.startsWith(prefix) || !/^(view|hook|assets)\/[\w./-]+$/.test(rel) ||
        rel.includes("..") || rel.endsWith("/")) continue;
    const file = join(dir, rel);
    mkdirSync(dirname(file), { recursive: true });
    writeFileSync(file, data);
  }
  cpSync(local, dir, { recursive: true });
  cpSync(join(local, "..", "analog", "view", "g3_analog_hud.h"), join(dir, "view", "g3_analog_hud.h"));
  return dir;
}
