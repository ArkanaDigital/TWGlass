// SPDX-License-Identifier: AGPL-3.0-or-later
// Build the pinned receiver library offline. Keep its contract and objects
// private to the N3 build, separate from the in-tree G3 analog mod.
import { createHash } from "node:crypto";
import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { unzipSync } from "fflate";
import { genModHeader } from "./gen.ts";

const rev = "61d6bfc07f896860a367a3fcf7b8e7de86102eac";
const checksum = "324c45f47ae6f2bd633f2ee7c88e122d185b4ff7e38661b9712293a985eca98e";
const name = `tinkerglass-mod-analog-${rev}`;

export function prepareN3Four(tmp: string) {
  const bytes = readFileSync(new URL(`../../../third_party/${name}.zip`, import.meta.url));
  if (createHash("sha256").update(bytes).digest("hex") !== checksum)
    throw new Error("N3 receiver source checksum mismatch in third_party");

  const dir = join(tmp, "four");
  for (const [path, data] of Object.entries(unzipSync(bytes))) {
    const rel = path.slice(name.length + 1);
    if (!path.startsWith(name + "/") || !/^(?:(view|hook)\/[\w-]+\.(?:h|c|ld)|(?:contract|mod)\.json)$/.test(rel)) continue;
    mkdirSync(dirname(join(dir, rel)), { recursive: true });
    writeFileSync(join(dir, rel), data);
  }
  // Scalar and array entries are shared. Platform maps must explicitly
  // support zv300. Never fall back to the Goggles 3 generated header.
  const contract: Record<string, Record<string, unknown>> = JSON.parse(readFileSync(join(dir, "contract.json"), "utf8"));
  for (const [block, values] of Object.entries(contract)) {
    if (block.startsWith("$")) continue;
    for (const [key, value] of Object.entries(values)) {
      if (key.startsWith("$") || !value || typeof value !== "object" || Array.isArray(value)) continue;
      if (!("zv300" in value)) throw new Error(`Missing N3 value for ${block}.${key}`);
      values[key] = value.zv300;
    }
  }
  mkdirSync(join(dir, "gen"), { recursive: true });
  writeFileSync(join(dir, "gen/tg_analog_contract.h"), genModHeader("analog", contract));
  const images: Record<string, { src: string; ld: string; max: number; cflags?: string[] }> =
    JSON.parse(readFileSync(join(dir, "mod.json"), "utf8")).build.images;
  return { dir, images };
}
