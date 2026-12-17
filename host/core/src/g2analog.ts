import { targets } from "./targets.ts";

const model = "zv900";
const { receiver } = targets[model].analog;

// Relative paths inside the web's bundle/g2-pigeon directory.
export const G2_BUNDLE_PATHS = {
  receiver: "pigeon_sdr_daemon",
  hook: "pigeon_rta7_hook.bin",
  pigeonAdb: "pigeon_adb",
  pigeonIqTx: "pigeon_iq_tx",
  dieProbe: "die_probe",
  loader: "display/libodji_loader.so",
  hookLib: "display/mod_display_hook.so",
  view: "display/mod_sdr_view.so",
  video0: "display/mod_g2_video0.so",
} as const;

// The Linux fixtures and Android receiver must agree on the Pigeon wire format.
export function g2AnalogFlags(): string[] {
  const { source, rates, maxBuffer, inputTimeoutMs, signalTimeoutMs, pigeon: p } = targets[model].analog;
  return [
    `-DG2_MODEL=${JSON.stringify(model)}`,
    `-DG2_SOURCE=${JSON.stringify(source)}`, `-DG2_RATES=${rates.join(",")}`, `-DG2_MAX_BUFFER=${maxBuffer}`,
    `-DG2_SIGNAL_MS=${signalTimeoutMs}`, `-DG2_TIMEOUT_MS=${inputTimeoutMs}`,
    `-DG2_PREVIEW_MS=${receiver.previewMs}`, `-DG2_RF_TUNER=${receiver.rfTuner}`, `-DG2_BENCH_MS=${receiver.panel.benchMs}`,
    `-DG2_USB_SYS=${JSON.stringify(p.sysfs)}`,
    `-DG2_USB_ROOT=${JSON.stringify(p.usbRoot)}`, `-DG2_PIGEON_VID=${p.vid}`, `-DG2_PIGEON_PID=${p.pid}`,
    `-DG2_PIGEON_IFACE=${p.interface}`, `-DG2_PIGEON_EP=${p.endpoint}`,
    `-DG2_PIGEON_BYTES=${p.transferBytes}`, `-DG2_PIGEON_URBS=${p.transfers}`,
    `-DG2_FM_RATE=${p.rate}`, `-DG2_LUMA_RATE=${p.lumaRate}`, `-DG2_GAP_MS=${p.gapMs}`,
    `-DG2_STARTUP_MS=${p.startupMs}`,
    `-DG2_MIN_MHZ=${p.frequencyMHz[0]}`, `-DG2_MAX_MHZ=${p.frequencyMHz[1]}`,
    `-DG2_DIR=${JSON.stringify(p.dir)}`,
    `-DG2_CANVAS=${JSON.stringify(p.canvas)}`, `-DG2_COMMAND=${JSON.stringify(p.command)}`,
    `-DG2_STATUS=${JSON.stringify(p.status)}`,
  ];
}

// The two receivers use the same VIDEO0 client with separate device profiles.
export function g2ScreenFlags(): string[] {
  const p = receiver.panel;
  return [
    "-DG2_SCREEN", `-DG2_MODEL=${JSON.stringify(model)}`, `-DG2_BUILD=${JSON.stringify(p.incremental)}`,
    `-DN3_ION=${JSON.stringify(p.ion)}`, `-DN3_DISPLAY=${JSON.stringify(p.display)}`,
    `-DN3_WIDTH=${p.width}`, `-DN3_HEIGHT=${p.height}`, `-DN3_PLANE=${p.plane}`,
    `-DN3_BENCH_MS=${p.benchMs}`, `-DN3_CAPTURE_MS=${receiver.previewMs}`,
  ];
}
