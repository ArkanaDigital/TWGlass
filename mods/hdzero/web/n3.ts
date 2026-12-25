// SPDX-License-Identifier: AGPL-3.0-or-later
// The installed receiver owns live radio setup and the return to DJI mode.
import { sha256Hex } from "#core/bundle.ts";
import { shOk, shq, sleep } from "#core/device.ts";
import { targets } from "#core/targets.ts";
import { checkModel } from "../../analog/web/n3.ts";
import { appendAnalogCommands, readAnalogStatus, tunedChannel, validateAnalogManifest, type AnalogDevice, type AnalogManifest } from "../../analog/web/n3analog.ts";

const target = targets.zv300;
type Receiver = Awaited<ReturnType<typeof readAnalogStatus>>;

export type HDZeroManifest = AnalogManifest & { decoder: { size: number; sha256: string } };

// Changing receivers must leave the set of installed files unchanged. The
// HDZero decoder is staged separately for the duration of the bench test.
export function validateHDZeroManifest(value: unknown, base: AnalogManifest): HDZeroManifest {
  const m = validateAnalogManifest(value) as HDZeroManifest;
  if (m.version !== base.version || m.entries.length !== base.entries.length ||
      !m.entries.some(e => e.role === "vendor" && base.entries.find(b => b.id === e.id)?.sha256 !== e.sha256) ||
      m.entries.some(e => !base.entries.some(b => b.id === e.id && b.remote === e.remote &&
        b.path === e.path && b.role === e.role && b.mode === e.mode)) ||
      !Number.isSafeInteger(m.decoder?.size) || m.decoder.size <= 0 ||
      typeof m.decoder.sha256 !== "string" || !/^[a-f0-9]{64}$/.test(m.decoder.sha256))
    throw new Error("Incompatible N3 HDZero package. Reload the site.");
  return m;
}

export function idle({ running, switching, status }: Receiver) {
  return running && !switching && status.die === "Stock-O4-Digital" && status.link === 0 && status.armed === 0;
}

async function liveReady(dev: AnalogDevice, continuous: boolean, onboard = false) {
  const state = await readAnalogStatus(dev);
  // 2: 8+8-bit packets. The staged decoder reads no others.
  if (!/^hdz_iqp=2$/m.test(state.text))
    throw new Error("The installed N3 receiver does not advertise this version's HDZero IQP support. Update it.");
  if (continuous && !/^hdz_continuous=1$/m.test(state.text))
    throw new Error("Update the N3 HDZero receiver to use continuous video.");
  if (onboard && !/^hdz_standalone=1$/m.test(state.text))
    throw new Error("Update the N3 receiver to run HDZero without USB.");
  const channel = tunedChannel(state.status);
  if (!idle(state) || state.status.recording !== 0 || !channel || state.status.uptime_s == null)
    throw new Error("Live HDZero needs an idle DJI receiver, a known channel and no recording in progress.");
  // The daemon refuses a taken presenter without a word, and a leftover FIFO stops the decoder.
  const taken = await shOk(dev, `for f in ${shq(target.analog.n3Analog.frames)} ${shq(target.hdzeroReplay.fifo)}; do ` +
    `if test -e "$f" || test -L "$f"; then echo "$f"; fi; done`);
  if (taken.trim()) throw new Error(`Live HDZero needs a free presenter and stream: ${taken.trim().split(/\s+/).join(", ")} exists on the goggles.`);
  return channel;
}

// A single local request leaves the radio and decoder under the goggles'
// control. A status acknowledgement confirms ownership, not a video lock.
export async function startN3HDZero(dev: AnalogDevice) {
  await liveReady(dev, true, true);
  await appendAnalogCommands(dev, ["hdzero-start"]);
  const deadline = performance.now() + target.adb.readyMs;
  do {
    await sleep(target.adb.retryMs);
    const state = await readAnalogStatus(dev);
    if (state.status.die === "Sparrow2-HDZero-RX" && /^hdz_onboard=1$/m.test(state.text) &&
        (state.running || state.switching)) return;
  } while (performance.now() < deadline);
  throw new Error("N3 did not confirm a local HDZero session. Check the goggles before trying again.");
}

type LiveStats = {
  packets: number; gaps: number; resets: number; locked: boolean; input_ms: number; decode_ms: number;
  cp: number; pilots: number; frames: number; published: number; picture_fresh: boolean;
};

export function liveDiagnosis(r: LiveStats) {
  if (!r.packets) return "No packets arrived from the radio.";
  const flow = `${r.packets} packets carried ${Math.round(r.input_ms)} ms of samples in ${Math.round(r.decode_ms)} ms, ${r.gaps} gaps, ${r.resets} resets`;
  if (r.frames) return `${r.frames} decoded, ${r.published} submitted, final lock ${r.locked ? "yes" : "no"}. ${flow}.`;
  return r.locked ? `Locked without a complete picture: ${flow}.`
    : `No lock (prefix ${r.cp.toFixed(2)}, pilots ${r.pilots.toFixed(2)}): ${flow}.`;
}

export function checkLivePicture(r: LiveStats, continuous = false) {
  const minimum = target.analog.decoder.panel.benchMs - target.hdzeroReplay.idleMs;
  if (!continuous && !(r.decode_ms >= minimum && r.input_ms >= minimum))
    throw new Error(`Incomplete N3 HDZero bench interval. ${liveDiagnosis(r)}`);
  if (typeof r.picture_fresh !== "boolean")
    throw new Error("Rebuild the N3 decoder with ./tg dev n3-hdzero to check the final picture.");
  if (!(r.frames > 0 && r.published > 0 && r.locked && r.picture_fresh))
    throw new Error(`No current HDZero picture at the end of the bench run. ${liveDiagnosis(r)}`);
}

// Require a new heartbeat after seeing the original channel again. The last
// status before a radio switch can still be present after the decoder exits.
async function waitForDji(dev: AnalogDevice, channel: string) {
  const deadline = performance.now() + target.hdzeroReplay.restoreMs;
  let timer: ReturnType<typeof setTimeout> | undefined;
  const timeout = new Promise<null>(resolve => { timer = setTimeout(() => resolve(null), target.hdzeroReplay.restoreMs); });
  let heartbeat: number | undefined;
  try {
    while (performance.now() < deadline) {
      const state = await Promise.race([readAnalogStatus(dev).catch(() => null), timeout]);
      if (state && idle(state) && state.status.recording === 0 && tunedChannel(state.status) === channel &&
          state.status.uptime_s != null) {
        if (heartbeat != null && state.status.uptime_s > heartbeat) return;
        heartbeat = state.status.uptime_s;
      } else heartbeat = undefined;
      await sleep(Math.min(target.adb.retryMs, deadline - performance.now()));
    }
  } finally {
    clearTimeout(timer);
  }
  throw new Error(`Could not confirm DJI mode and channel ${channel} after the HDZero bench run. Check the goggles.`);
}

export async function stageN3Decoder(dev: AnalogDevice, exe: Uint8Array, live: boolean, continuous = false) {
  const { abi, firmware } = await checkModel(dev);
  if (abi !== target.analog.decoder.abi || firmware !== target.firmware)
    throw new Error("The N3 replay decoder needs a verified ARM64 firmware.");
  if (live) await liveReady(dev, continuous);
  const dir = target.analog.decoder.prefix + "hdz-" + crypto.randomUUID();
  await shOk(dev, `mkdir -m 700 ${shq(dir)}`);
  const cleanup = () => shOk(dev, `cd ${shq(dir)} && rm -f frame input decode ${shq(target.hdzeroReplay.stopFile)} && rmdir ${shq(dir)}`);
  try {
    await dev.push(dir + "/decode", exe, 0o700);
    const hash = await sha256Hex(exe);
    if (!(await shOk(dev, `sha256sum ${shq(dir + "/decode")}`)).startsWith(hash))
      throw new Error("Decoder verification failed.");
    // On N3, ADB sync can create the requested 0700 file as 0644.
    await shOk(dev, `chmod 700 ${shq(dir + "/decode")}`);
    return { dir, cleanup };
  } catch (e) {
    await cleanup();
    throw e;
  }
}

export type N3LiveReport = LiveStats & {
  live: true; channelMHz: number; restoredChannel: string; engine: "CPU"; band: "Narrow";
  mode: string; width: number; height: number; dropped: number; evm_db: number | null;
};

interface ContinuousSession {
  onStop: (stop: (() => Promise<void>) | undefined) => void;
  run?: AnalogDevice["sh"];
}
type Stopped = { live: false; restoredChannel: string; published: number; gaps: number };

// The caller must confirm a disarmed bench session. N3's armed field is always zero.
export async function runN3HDZeroLive(dev: AnalogDevice, exe: Uint8Array, session?: ContinuousSession): Promise<N3LiveReport | Stopped> {
  const { dir, cleanup } = await stageN3Decoder(dev, exe, true, !!session);
  let confirmed = true;
  let stopping: Promise<void> | undefined;
  try {
    const channel = await liveReady(dev, !!session);
    const command = `cd ${shq(dir)} && ./decode --live${session ? " --continuous" : ""} 2>&1`;
    let active = true;
    session?.onStop(async () => {
      if (!active) return;
      stopping ??= shOk(dev, `cd ${shq(dir)} && touch ${shq(target.hdzeroReplay.stopFile)}`)
        .then(() => {}).catch(e => { stopping = undefined; throw e; });
      await stopping;
    });
    // Only a remote exit marker proves that the executable is no longer mapped.
    confirmed = false;
    const reply = await (session?.run ? session.run(command) : dev.sh(command)).catch(() => ({ code: -1, out: "" }));
    active = false;
    session?.onStop(undefined);
    confirmed = reply.code >= 0;
    await waitForDji(dev, channel);
    if (!confirmed) throw new Error("Decoder exit was not confirmed. The temporary executable was retained.");
    const lines = reply.out.split("\n").map(line => line.trim()).filter(Boolean);
    const json = lines.findLast(line => line.startsWith("{"));
    // The report says how far the stream got, the decoder's own words why it stopped.
    if (reply.code !== 0 && json)
      throw new Error([liveDiagnosis(JSON.parse(json)), ...lines.filter(line => !line.startsWith("{"))].join(" "));
    if (reply.code !== 0 || !json) throw new Error(reply.out.trim() || "N3 HDZero bench run failed.");
    const result = JSON.parse(json);
    if (session && result.stopped === true)
      return { live: false, restoredChannel: channel, published: result.published ?? 0, gaps: result.gaps ?? 0 };
    checkLivePicture(result, !!session);
    if (result.engine !== "CPU" || result.band !== "Narrow")
      throw new Error("Unexpected N3 HDZero receiver or bandwidth.");
    return { ...result, live: true, channelMHz: target.hdzeroReplay.channelMHz, restoredChannel: channel };
  } finally {
    await stopping?.catch(() => {});
    if (confirmed) await cleanup();
  }
}
