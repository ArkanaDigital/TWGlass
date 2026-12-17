// Host adapter for the OpenN3Display SHM3 v1 frame and command interfaces.
// The receiver owns the radio, decoder, in-goggles display and return to DJI.
import { platform, targets } from "#core/targets.ts";
import { shq, sleep, type Device } from "#core/device.ts";

const profile = targets.zv300;
const { frames, commands, bands, tunerMHz } = profile.analog;
export const channels = Object.entries(bands).flatMap(([band, list]) =>
  list.map((mhz, i) => ({ band, ch: i + 1, name: band + (i + 1), mhz })))
  .filter(c => tunerMHz.some(([low, high]) => c.mhz >= low && c.mhz <= high));
export const modes = { Auto: 0, NTSC: 1, PAL: 2 };
export const antennas = { Auto: "auto", "Antenna 2": "ant2", "Antenna 3": "ant3", Dual: "dual" };

export interface Receiver extends Pick<Device, "sh"> {
  bytes(command: string): Promise<Uint8Array>;
  close(): Promise<void>;
}

const block = 512, width = 640, height = 576;
const framePaths = [...new Set([frames, profile.analog.n3Analog.frames])];
const read = (path: string, start: number, length: number) =>
  `dd if=${shq(path)} bs=${block} skip=${start / block} count=${length / block} 2>/dev/null`;
const inactive = "No live N3 receiver. Start the compatible analog receiver on the goggles, then reconnect.";

export function header(bytes: Uint8Array) {
  if (bytes.length !== block) throw new Error(inactive);
  const v = new DataView(bytes.buffer, bytes.byteOffset, block);
  const u32 = (at: number) => v.getUint32(at, true);
  if (![0x53484d33, 1, block, 3, width, height, width, 16].every((n, i) => u32(i * 4) === n) ||
      u32(40) >= 3 || u32(48) > 2) throw new Error("Incompatible N3 frame format.");
  const mode = u32(48), mhz = u32(52), db = v.getInt32(56, true), sync = u32(64);
  const slot = u32(40), at = 128 + slot * 64;
  const rows = u32(at + 8), full = u32(at + 16), flags = u32(at + 20);
  const standard = full === 480 ? "NTSC" : full === 576 ? "PAL" : null;
  const picture = mode === 1 && !!standard && !(flags & 8) && u32(at) !== 0 &&
    u32(at + 4) === width && u32(at + 12) === width && u32(at + 24) === rows &&
    rows * (flags & 1 ? 2 : 1) === full;
  return { sequence: u32(36), mode, mhz, db, sync, slot, generation: u32(at), rows,
    standard: picture ? standard : null, picture };
}

export type Reception = ReturnType<typeof header>;

// Adapted from OpenN3Display's compat.py and wait_for_adb_ready (MIT).
// Only retry read-only identity requests on the selected, authorized session.
const identityQuery = [
  "ro.product.device", "ro.product.name", "ro.build.version.incremental", "ro.product.cpu.abi",
  "dji.prop.external_version", "ro.dji.version", "ro.build.display.id",
].map(key => `getprop ${key}`).join(" && ");

async function readIdentity(dev: Pick<Device, "sh">) {
  const { readyMs, retryMs } = profile.adb;
  let timer: ReturnType<typeof setTimeout> | undefined;
  const deadline = new Promise<never>((_, reject) => {
    timer = setTimeout(() => reject(new Error("N3 USB debugging timed out. Check authorization and reconnect.")), readyMs);
  });
  try {
    for (;;) {
      const r = await Promise.race([dev.sh(identityQuery), deadline]);
      if (r.code > 0) throw new Error("Could not read N3 identity over USB debugging.");
      if (r.code === 0 && r.out.trim()) return r.out.split(/\r?\n/).map(s => s.trim());
      await Promise.race([sleep(retryMs), deadline]);
    }
  } finally {
    clearTimeout(timer);
  }
}

export function firmwareVersions(raw: string) {
  return Array.from(raw.matchAll(/(?<![\w.])(\d{2}\.\d{2}\.\d{2})\.?(\d{2})(?![\w.])/g), m => m[1] + m[2]);
}

export async function checkModel(dev: Pick<Device, "sh">) {
  const [model, name, build, abi, external, dji, display] = await readIdentity(dev);
  const other = platform(name ?? "");
  if (platform(model) !== "zv300" || (other && other !== "zv300") || build !== profile.incremental)
    throw new Error(`N3 Analog requires Goggles N3 ${profile.firmware} (build ${profile.incremental}).`);
  if (display === undefined) throw new Error("Incomplete N3 identity. Reconnect and try again.");
  const versions = [external, dji].flatMap(value => {
    const matches = firmwareVersions(value);
    if (value && !matches.length) throw new Error("Unrecognized N3 firmware version. Check stock firmware.");
    return matches;
  });
  // The Android display ID is a fallback. It can describe a different component.
  if (!versions.length) versions.push(...firmwareVersions(display));
  if (versions.some(v => v !== profile.firmware))
    throw new Error(`Firmware mismatch. N3 Analog requires ${profile.firmware}.`);
  return { abi, firmware: versions[0] ?? null };
}

export function unpackField(data: Uint8Array, rows: number) {
  const size = width * rows * 4;
  if (data.length !== size) throw new Error("Incomplete frame transfer.");
  const rgba = new Uint8ClampedArray(data.buffer, data.byteOffset, size);
  for (let p = 0; p < size; p += 4) {
    const b = rgba[p]; rgba[p] = rgba[p + 2]; rgba[p + 2] = b; rgba[p + 3] = 255;
  }
  return { width, height: rows, rgba };
}

export async function connectReceiver(dev: Receiver) {
  await checkModel(dev);
  let activePath = framePaths[0];
  const status = async () => {
    let last: unknown;
    for (const path of framePaths) {
      try {
        const h = header(await dev.bytes(read(path, 0, block)));
        activePath = path;
        return h;
      } catch (e) { last = e; }
    }
    throw last instanceof Error ? last : new Error(inactive);
  };
  async function live() {
    const first = await status();
    await sleep(120);
    const next = await status();
    if (first.sequence === next.sequence || next.mode !== 1) throw new Error(inactive);
    return next;
  }

  // A stalled writer can leave perfectly valid headers behind after exit.
  const initial = await live();
  return {
    initial, status,
    async tune(name: string, standard: keyof typeof modes, antenna: keyof typeof antennas) {
      const target = channels.find(c => c.name === name);
      if (!target || !Object.hasOwn(modes, standard) || !Object.hasOwn(antennas, antenna))
        throw new Error("Invalid N3 reception settings.");
      await checkModel(dev);
      const before = await live();
      const request = [
        `set-mode analog band ${target.band} ch ${target.ch} freq ${target.mhz}`,
        `set-standard ${modes[standard]}`,
        `set-antenna ${antennas[antenna]}`,
      ].join("\n");
      const file = shq(commands);
      const result = await dev.sh(`test -f ${file} && test ! -L ${file} && printf '%s\\n' ${shq(request)} >> ${file}`);
      if (result.code !== 0) throw new Error("Receiver command interface unavailable.");
      // Confirm the frequency reported by the receiver, never infer signal lock from a write.
      for (let i = 0; i < 10; i++) {
        await sleep(200);
        const state = await status();
        if (state.mode === 1 && state.mhz === target.mhz && state.sequence !== before.sequence) return state;
      }
      throw new Error("The receiver did not confirm the frequency. Check the goggles.");
    },
    async snapshot() {
      // Check the slot generation after transfer. Never present a mixture of two frames.
      for (let i = 0; i < 12; i++) {
        const h = await status();
        if (!h.picture) throw new Error("No complete NTSC or PAL frame.");
        const size = width * h.rows * 4;
        const start = block + 16 * width * 4 + h.slot * width * height * 4;
        const data = await dev.bytes(`${read(activePath, start, size)}; ${read(activePath, 0, block)}`);
        if (data.length !== size + block) throw new Error("Incomplete frame transfer.");
        const after = data.subarray(size);
        header(after);
        if (new DataView(after.buffer, after.byteOffset).getUint32(128 + h.slot * 64, true) !== h.generation) continue;
        return unpackField(data.subarray(0, size), h.rows);
      }
      throw new Error("The frame changed during transfer. Try another snapshot.");
    },
  };
}
