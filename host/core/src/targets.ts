import targets from "../../../contract/targets.json" with { type: "json" };
import { device } from "./contract.ts";
import type { Device } from "./device.ts";

export { targets };
export type Platform = keyof typeof targets;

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
