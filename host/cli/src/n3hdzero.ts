// The installed receiver owns live radio setup and the return to DJI mode.
import { spawnSync } from "node:child_process";
import { createHash, randomUUID } from "node:crypto";
import { readFileSync, statSync, writeFileSync } from "node:fs";
import { extname, join } from "node:path";
import { shOk, shq, sleep } from "../../core/src/device.ts";
import { targets } from "../../core/src/targets.ts";
import { readAnalogStatus, tunedChannel } from "../../../mods/analog/web/n3analog.ts";
import { checkModel } from "../../../mods/analog/web/n3.ts";
import { adbDevices, AdbDevice } from "./adb.ts";
import { buildN3HDZero } from "./build.ts";
import { DEV, register, ROOT } from "./registry.ts";

const usage = "tg dev n3-hdzero [--receiver] | <narrow|wide> <rate_hz> <input.cs16|input.s2sym|input.iqp|-> [preview.nv12] [--panel|--probe] | --live --bench";
const target = targets.zv300;
type Receiver = Awaited<ReturnType<typeof readAnalogStatus>>;

function idle({ running, switching, status }: Receiver) {
  return running && !switching && status.die === "Stock-O4-Digital" && status.link === 0 && status.armed === 0;
}

async function liveReady(dev: AdbDevice) {
  const state = await readAnalogStatus(dev);
  if (!/^hdz_iqp=1$/m.test(state.text))
    throw new Error("The installed N3 receiver does not advertise HDZero IQP support.");
  const channel = tunedChannel(state.status);
  if (!idle(state) || state.status.recording !== 0 || !channel || state.status.uptime_s == null)
    throw new Error("Live HDZero needs an idle DJI receiver, a known channel and no recording in progress.");
  // The daemon refuses a taken presenter without a word, and a leftover FIFO stops the decoder.
  const taken = await shOk(dev, `for f in ${shq(target.analog.n3Analog.frames)} ${shq(target.hdzeroReplay.fifo)}; do ` +
    `if test -e "$f" || test -L "$f"; then echo "$f"; fi; done`);
  if (taken.trim()) throw new Error(`Live HDZero needs a free presenter and stream: ${taken.trim().split(/\s+/).join(", ")} exists on the goggles.`);
  return channel;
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

export function checkLivePicture(r: LiveStats) {
  const minimum = target.analog.decoder.panel.benchMs - target.hdzeroReplay.idleMs;
  if (!(r.decode_ms >= minimum && r.input_ms >= minimum))
    throw new Error(`Incomplete N3 HDZero bench interval. ${liveDiagnosis(r)}`);
  if (typeof r.picture_fresh !== "boolean")
    throw new Error("Rebuild the N3 decoder with ./tg dev n3-hdzero to check the final picture.");
  if (!(r.frames > 0 && r.published > 0 && r.locked && r.picture_fresh))
    throw new Error(`No current HDZero picture at the end of the bench run. ${liveDiagnosis(r)}`);
}

// Require a new heartbeat after seeing the original channel again. The last
// status before a radio switch can still be present after the decoder exits.
async function waitForDji(dev: AdbDevice, channel: string) {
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

// Let adb consume the producer directly. No terminal transformations, buffering
// a complete recording on the host or storing the input on the goggles.
function pipeIQ(serial: string, command: string): string {
  const proc = spawnSync(process.env.ADB ?? "adb", ["-s", serial, "shell", "-T", command], {
    stdio: ["inherit", "pipe", "pipe"], encoding: "utf8",
    timeout: targets.zv300.analog.decoder.panel.benchMs + targets.zv300.adb.readyMs,
  });
  if (proc.error || proc.status !== 0) {
    const error = proc.stderr?.split("\n").find(line => line.startsWith("HDZero replay:"));
    throw new Error(error || "N3 IQP stream failed or timed out.");
  }
  return proc.stdout.trim();
}
register(`${DEV}n3-hdzero`, {
  summary: "build the N3 decoder, replay a recording, stream Narrow IQP over ADB or test L4 on a disarmed bench",
  usage,
  run: async (a, out) => {
    const panel = a.flags.has("panel");
    const probe = a.flags.has("probe");
    const live = a.flags.has("live");
    const receiver = a.flags.has("receiver");
    if (receiver && (a.flags.get("receiver") !== true || live || a.pos.length)) throw new Error(usage);
    // The N3 daemon reports a constant zero for armed. Require a bench attestation.
    if (live && a.flags.get("bench") !== true)
      throw new Error("Add --bench to confirm the flight controller is disarmed. Live HDZero interrupts DJI video and control.");
    if (live ? a.flags.get("live") !== true || a.pos.length || panel || probe : a.flags.has("bench"))
      throw new Error(usage);
    if (probe && (panel || a.flags.get("probe") !== true || a.pos.length !== 3 || !a.pos[2].endsWith(".cs16"))) throw new Error(usage);
    if (panel && (a.flags.get("panel") !== true || !a.pos.length)) throw new Error(usage);
    if ([...a.flags.keys()].some(f => !["json", "serial", "panel", "probe", "live", "bench", "receiver"].includes(f))) throw new Error(usage);
    if (!live && !a.pos.length) {
      const path = await buildN3HDZero(ROOT, receiver);
      const bundle = receiver ? join(ROOT, "out/n3/hdzero-receiver") : undefined;
      out(bundle ? `${path}\n${bundle}` : path, { ok: true, path, bundle });
      return 0;
    }
    const [band, rate, input, preview] = a.pos;
    const stream = input === "-";
    const format = stream ? "iqp" : extname(input ?? "").slice(1);
    const wanted = a.flags.get("serial") ?? process.env.ANDROID_SERIAL;
    if (wanted === true || wanted === "") throw new Error(usage);
    if (!live && (a.pos.length > 4 || !["narrow", "wide"].includes(band) || !/^\d{8}$/.test(rate) ||
        !["cs16", "s2sym", "iqp"].includes(format))) throw new Error(usage);
    if (format === "iqp" && (band !== "narrow" || rate !== "15360000"))
      throw new Error("N3 IQP replay expects 15.36 MS/s Narrow IQ44.");
    if (stream && process.stdin.isTTY) throw new Error("Pipe IQP packets to stdin.");
    if (!live && !stream) {
      const file = statSync(input);
      const unit = format === "cs16" ? 4 : format === "s2sym" ? 480 : 1;
      if (!file.isFile() || !file.size || file.size > target.hdzeroReplay.maxBytes || file.size % unit)
        throw new Error("Expected a recording within the size limit with complete samples or packets.");
    }
    const exe = readFileSync(join(ROOT, "out/n3/hdzero-decode"));
    const list = (await adbDevices()).filter(d => d.state === "device" && (!wanted || d.serial === wanted));
    if (list.length !== 1) throw new Error("Connect one Goggles N3 over ADB or select it with --serial.");
    const dev = new AdbDevice(list[0].serial);
    const { abi, firmware } = await checkModel(dev);
    if (abi !== target.analog.decoder.abi || firmware !== target.firmware)
      throw new Error("The N3 replay decoder needs a verified ARM64 firmware.");
    if (live) await liveReady(dev);
    const dir = target.analog.decoder.prefix + "hdz-" + randomUUID();
    await shOk(dev, `mkdir -m 700 ${shq(dir)}`);
    let cleanup = true;
    try {
      await dev.push(dir + "/decode", exe, 0o700);
      const hash = createHash("sha256").update(exe).digest("hex");
      if (!(await shOk(dev, `sha256sum ${shq(dir + "/decode")}`)).startsWith(hash))
        throw new Error("Decoder verification failed.");
      if (live) {
        const channel = await liveReady(dev);
        // Only a remote exit marker proves that the executable is no longer mapped.
        cleanup = false;
        const reply = await dev.sh(`cd ${shq(dir)} && ./decode --live 2>&1`).catch(() => ({ code: -1, out: "" }));
        cleanup = reply.code >= 0;
        await waitForDji(dev, channel);
        if (!cleanup) throw new Error("Decoder exit was not confirmed. The temporary executable was retained.");
        const lines = reply.out.split("\n").map(line => line.trim()).filter(Boolean);
        const json = lines.findLast(line => line.startsWith("{"));
        // The report says how far the stream got, the decoder's own words why it stopped.
        if (reply.code !== 0 && json)
          throw new Error([liveDiagnosis(JSON.parse(json)), ...lines.filter(line => !line.startsWith("{"))].join(" "));
        if (reply.code !== 0 || !json) throw new Error(reply.out.trim() || "N3 HDZero bench run failed.");
        const result = JSON.parse(json);
        checkLivePicture(result);
        const report = { ...result, live: true, channelMHz: target.hdzeroReplay.channelMHz, restoredChannel: channel };
        out(JSON.stringify(report), { ...report, ok: true });
        return 0;
      }
      if (!stream) await dev.push(dir + "/input", readFileSync(input), 0o600);
      if (panel) {
        const state = await readAnalogStatus(dev);
        if (!idle(state))
          throw new Error("Preview needs an idle N3 TWGlass presenter in DJI mode with the aircraft off.");
      }
      const cmd = `cd ${shq(dir)} && ./decode ${band} ${format} ${rate} ${stream ? "-" : "input"} ${preview ? "frame" : "-"}${panel ? " --panel" : probe ? " --probe" : ""}`;
      const reply = stream ? pipeIQ(list[0].serial, cmd) : await shOk(dev, cmd);
      const result = JSON.parse(reply);
      if (preview) {
        const frame = await dev.pull(dir + "/frame");
        if (frame.length !== result.width * result.height * 3 / 2) throw new Error("Incomplete NV12 frame.");
        writeFileSync(preview, frame, { flag: "wx", mode: 0o600 });
      }
      out(JSON.stringify(result), { ok: true, ...result });
      return 0;
    } finally {
      if (cleanup) await shOk(dev, `cd ${shq(dir)} && rm -f frame input decode && rmdir ${shq(dir)}`);
    }
  },
});
