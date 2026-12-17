import { spawnSync } from "node:child_process";
import { readFileSync, statSync, writeFileSync } from "node:fs";
import { extname, join } from "node:path";
import { shOk, shq } from "../../core/src/device.ts";
import { targets } from "../../core/src/targets.ts";
import { readAnalogStatus } from "../../../mods/analog/web/n3analog.ts";
import { idle, runN3HDZeroLive, stageN3Decoder } from "../../../mods/hdzero/web/n3.ts";
import { adbDevices, AdbDevice } from "./adb.ts";
import { buildN3HDZero } from "./build.ts";
import { DEV, register, ROOT } from "./registry.ts";

export { checkLivePicture, liveDiagnosis } from "../../../mods/hdzero/web/n3.ts";

const usage = "tg dev n3-hdzero [--receiver] | <narrow|wide> <rate_hz> <input.cs16|input.s2sym|input.iqp|-> [preview.nv12] [--panel|--probe] [--symbols] | --live --bench [--continuous]";
const target = targets.zv300;

// Let adb consume the producer directly. No terminal transformations, buffering
// a complete recording on the host or storing the input on the goggles.
function pipeStream(serial: string, command: string, symbols: boolean): string {
  const proc = spawnSync(process.env.ADB ?? "adb", ["-s", serial, "shell", "-T", command], {
    stdio: ["inherit", "pipe", "pipe"], encoding: "utf8",
    timeout: symbols ? 0 : targets.zv300.analog.decoder.panel.benchMs + targets.zv300.adb.readyMs,
  });
  if (proc.error || proc.status !== 0) {
    const error = proc.stderr?.split("\n").find(line => line.startsWith("HDZero replay:"));
    throw new Error(error || "N3 HDZero stream failed or timed out.");
  }
  return proc.stdout.trim();
}
register(`${DEV}n3-hdzero`, {
  summary: "build the N3 decoder, replay a recording, stream DSP symbols or Narrow IQP or test L4 on a disarmed bench (CPU, Narrow)",
  usage,
  run: async (a, out) => {
    const panel = a.flags.has("panel");
    const probe = a.flags.has("probe");
    const live = a.flags.has("live");
    const continuous = a.flags.has("continuous");
    const symbols = a.flags.has("symbols");
    if (continuous && (!live || a.flags.get("continuous") !== true)) throw new Error(usage);
    if (symbols && (a.flags.get("symbols") !== true || live || a.pos[2] !== "-")) throw new Error(usage);
    const receiver = a.flags.has("receiver");
    if (receiver && (a.flags.get("receiver") !== true || live || a.pos.length)) throw new Error(usage);
    // The N3 daemon reports a constant zero for armed. Require a bench attestation.
    if (live && a.flags.get("bench") !== true)
      throw new Error("Add --bench to confirm the flight controller is disarmed. Live HDZero interrupts DJI video and control.");
    if (live ? a.flags.get("live") !== true || a.pos.length || panel || probe : a.flags.has("bench"))
      throw new Error(usage);
    if (probe && (panel || a.flags.get("probe") !== true || a.pos.length !== 3 || !a.pos[2].endsWith(".cs16"))) throw new Error(usage);
    if (panel && (a.flags.get("panel") !== true || !a.pos.length)) throw new Error(usage);
    if ([...a.flags.keys()].some(f => !["json", "serial", "panel", "probe", "live", "bench", "receiver", "continuous", "symbols"].includes(f))) throw new Error(usage);
    if (!live && !a.pos.length) {
      const path = await buildN3HDZero(ROOT, receiver);
      const bundle = receiver ? join(ROOT, "out/n3/hdzero-receiver") : undefined;
      out(bundle ? `${path}\n${bundle}` : path, { ok: true, path, bundle });
      return 0;
    }
    const [band, rate, input, preview] = a.pos;
    const stream = input === "-";
    const format = stream ? (symbols ? "s2sym" : "iqp") : extname(input ?? "").slice(1);
    const wanted = a.flags.get("serial") ?? process.env.ANDROID_SERIAL;
    if (wanted === true || wanted === "") throw new Error(usage);
    if (!live && (a.pos.length > 4 || !["narrow", "wide"].includes(band) || !/^\d{8}$/.test(rate) ||
        !["cs16", "s2sym", "iqp"].includes(format))) throw new Error(usage);
    if (format === "iqp" && (band !== "narrow" || rate !== "15360000"))
      throw new Error("N3 IQP replay expects 15.36 MS/s Narrow IQ44.");
    if (format === "s2sym" && rate !== (band === "narrow" ? "17000000" : "27000000"))
      throw new Error("N3 DSP symbols expect 17 MS/s Narrow or 27 MS/s Wide.");
    if (stream && process.stdin.isTTY) throw new Error("Pipe packets to stdin.");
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
    if (live) {
      let stop: (() => Promise<void>) | undefined;
      const interrupt = () => { void stop?.().catch(e => console.error(e.message)); };
      try {
        const report = await runN3HDZeroLive(dev, exe, continuous ? {
          run: cmd => dev.supervisedShell(cmd),
          onStop(request) {
            stop = request;
            if (request) {
              process.on("SIGINT", interrupt);
              console.error("HDZero L4 · Press Ctrl+C to stop. Keep USB connected until DJI mode returns.");
            }
          },
        } : undefined);
        out(JSON.stringify(report), { ...report, ok: true });
      } finally {
        process.off("SIGINT", interrupt);
      }
      return 0;
    }
    const { dir, cleanup } = await stageN3Decoder(dev, exe, false);
    try {
      if (!stream) await dev.push(dir + "/input", readFileSync(input), 0o600);
      if (panel) {
        const state = await readAnalogStatus(dev);
        if (!idle(state))
          throw new Error("Preview needs an idle N3 TWGlass presenter in DJI mode with the aircraft off.");
      }
      const cmd = `cd ${shq(dir)} && ./decode ${band} ${format} ${rate} ${stream ? "-" : "input"} ${preview ? "frame" : "-"}${panel ? " --panel" : probe ? " --probe" : ""}`;
      const reply = stream ? pipeStream(list[0].serial, cmd, symbols) : await shOk(dev, cmd);
      const result = JSON.parse(reply);
      if (preview) {
        const frame = await dev.pull(dir + "/frame");
        if (frame.length !== result.width * result.height * 3 / 2) throw new Error("Incomplete NV12 frame.");
        writeFileSync(preview, frame, { flag: "wx", mode: 0o600 });
      }
      out(JSON.stringify(result), { ok: true, ...result });
      return 0;
    } finally {
      await cleanup();
    }
  },
});
