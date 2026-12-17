// Decode recordings or a stream on an already connected N3. No installer or radio access.
import { spawnSync } from "node:child_process";
import { createHash, randomUUID } from "node:crypto";
import { readFileSync, statSync, writeFileSync } from "node:fs";
import { extname, join } from "node:path";
import { shOk, shq } from "../../core/src/device.ts";
import { targets } from "../../core/src/targets.ts";
import { readAnalogStatus } from "../../../mods/analog/web/n3analog.ts";
import { checkModel } from "../../../mods/analog/web/n3.ts";
import { adbDevices, AdbDevice } from "./adb.ts";
import { buildN3HDZero } from "./build.ts";
import { DEV, register, ROOT } from "./registry.ts";

const usage = "tg dev n3-hdzero [<narrow|wide> <rate_hz> <input.cs16|input.s2sym|input.iqp|-> [preview.nv12] [--panel|--probe]]";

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
  summary: "build the N3 decoder, replay a recording or stream Narrow IQP from stdin over ADB",
  usage,
  run: async (a, out) => {
    const panel = a.flags.has("panel");
    const probe = a.flags.has("probe");
    if (probe && (panel || a.flags.get("probe") !== true || a.pos.length !== 3 || !a.pos[2].endsWith(".cs16"))) throw new Error(usage);
    if (panel && (a.flags.get("panel") !== true || !a.pos.length)) throw new Error(usage);
    if ([...a.flags.keys()].some(f => f !== "json" && f !== "serial" && f !== "panel" && f !== "probe")) throw new Error(usage);
    if (!a.pos.length) {
      const path = await buildN3HDZero(ROOT);
      out(path, { ok: true, path });
      return 0;
    }
    const [band, rate, input, preview] = a.pos;
    const stream = input === "-";
    const format = stream ? "iqp" : extname(input ?? "").slice(1);
    const wanted = a.flags.get("serial") ?? process.env.ANDROID_SERIAL;
    if (a.pos.length > 4 || !["narrow", "wide"].includes(band) || !/^\d{8}$/.test(rate) ||
        !["cs16", "s2sym", "iqp"].includes(format) || wanted === true || wanted === "") throw new Error(usage);
    if (format === "iqp" && (band !== "narrow" || rate !== "15360000"))
      throw new Error("N3 IQP replay expects 15.36 MS/s Narrow IQ44.");
    const target = targets.zv300;
    if (stream && process.stdin.isTTY) throw new Error("Pipe IQP packets to stdin.");
    if (!stream) {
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
    const dir = target.analog.decoder.prefix + "hdz-" + randomUUID();
    await shOk(dev, `mkdir -m 700 ${shq(dir)}`);
    try {
      await dev.push(dir + "/decode", exe, 0o700);
      const hash = createHash("sha256").update(exe).digest("hex");
      if (!(await shOk(dev, `sha256sum ${shq(dir + "/decode")}`)).startsWith(hash))
        throw new Error("Decoder verification failed.");
      if (!stream) await dev.push(dir + "/input", readFileSync(input), 0o600);
      if (panel) {
        const state = await readAnalogStatus(dev);
        if (!state.running || state.switching || state.status.die !== "Stock-O4-Digital" || state.status.link !== 0 || state.status.armed !== 0)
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
      await shOk(dev, `cd ${shq(dir)} && rm -f frame input decode && rmdir ${shq(dir)}`);
    }
  },
});
