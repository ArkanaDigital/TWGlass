import targets from "../../../contract/targets.json" with { type: "json" };
import { device } from "./contract.ts";
import type { Device } from "./device.ts";

export { targets };
export type Platform = keyof typeof targets;

/** How a stock unit of this model gets root ADB before any install (contract `root`).
 *  Goggles 3: the firmware's DUML ADB command. N3: the `dji_blackbox` log-export
 *  handler, whose frame values and boot-ADB script this carries. */
export interface RootTarget {
  transport: "duml" | "blackbox";
  /** the USB configuration the unit is switched to once ADB is enabled */
  adb_config: string;
  /** the N3 can keep ADB at every boot through /cache/upgrade_test */
  persist: boolean;
  source?: number;
  destination?: number;
  cmd_set?: number;
  cmd_id?: number;
  type?: number;
  string_max?: number;
  dedup_prefix?: string;
  /** boot-ADB script file name in the cache trigger dir */
  script?: string;
  /** /data/local/tmp dir the host stages the script in */
  scratch?: string;
  log?: string;
}

export function rootTarget(model: Platform | null): RootTarget | null {
  return model ? ((targets[model] as { root?: RootTarget }).root ?? null) : null;
}

// The three products can share USB IDs. Accept only a whole model ID.
export function platform(id: string): Platform | null {
  const key = id.trim().toLowerCase().replace(/^e3t[ _-]/, "");
  return Object.hasOwn(targets, key) ? key as Platform : null;
}

export async function identify(dev: Pick<Device, "sh">) {
  const r = await dev.sh("getprop ro.product.device; getprop ro.product.name; getprop ro.build.version.incremental");
  const [model, name, incremental] = r.out.split(/\r?\n/);
  const ids = [platform(model), platform(name ?? "")].filter(x => x !== null);
  if (r.code || !ids.length || ids[0] !== ids.at(-1)) throw new Error("Cannot verify a single supported goggles model.");
  return { model: ids[0], incremental: incremental?.trim() };
}

export function requireInstaller(model: Platform | null) {
  if (model !== device.platform)
    throw new Error(`${model ? targets[model].name : "Unrecognized goggles"}. The mod installer is for Goggles 3 only. Select your model in Device setup.`);
}
