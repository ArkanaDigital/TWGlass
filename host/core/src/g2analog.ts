import { targets } from "./targets.ts";

// The Linux fixtures and Android receiver must agree on the Pigeon wire format.
export function g2AnalogFlags(): string[] {
  const model = "zv900";
  const { source, rates, maxBuffer, inputTimeoutMs, signalTimeoutMs, pigeon: p } = targets[model].analog;
  return [
    `-DG2_MODEL=${JSON.stringify(model)}`,
    `-DG2_SOURCE=${JSON.stringify(source)}`, `-DG2_RATES=${rates.join(",")}`, `-DG2_MAX_BUFFER=${maxBuffer}`,
    `-DG2_SIGNAL_MS=${signalTimeoutMs}`, `-DG2_TIMEOUT_MS=${inputTimeoutMs}`,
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
