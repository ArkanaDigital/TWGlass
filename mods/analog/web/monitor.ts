// analog.status is replaced by the service. A search or a stopped viewer has no video statistics.
const states: Record<string, string> = {
  digital: "Analog off", starting: "Starting analog…", paused: "Video paused",
  searching: "Searching for video…", searched: "Select a channel", failed: "Viewer stopped",
};

export function videoStatus(text: string) {
  const values = Object.fromEntries(text.trim().split(/\s+/).map((s) => s.split("=")));
  const viewing = values.state === "viewing";
  const live = viewing && values.video === "1" && values.link === "1";
  const standard = /^(NTSC|PAL)$/.test(values.standard) ? values.standard : "";
  const channel = viewing ? values.channel ?? "" : "";
  const label = live ? standard || "Video" : viewing ? "No video" : states[values.state] ?? "Analog off";
  const signal = Number(values.signal_db), sync = Number(values.sync);
  return {
    label, live, channel,
    signal: live && values.signal_db && Number.isFinite(signal) ? signal : null,
    sync: live && values.sync && sync >= 0 && sync <= 100 ? sync : null,
  };
}

export type Report = { cpu: number | null; delay: number | null; issues: string[] };

// radio.log survives viewer restarts. Wait for a fresh 10 s report instead of showing the
// previous session, even when the goggles and the computer have different clocks.
export function reportReader() {
  let previous: string | undefined;
  let received: number | undefined;
  return (tail: string, now: number): Report | null => {
    const lines = tail.split("picture starts:").at(-1)!.split("\n");
    const line = lines.findLast((s) => /\bperf t=\d+\s/.test(s)) ?? "";
    if (previous !== line) {
      received = previous === undefined ? undefined : now;
      previous = line;
    }
    if (!line || received === undefined || now - received > 15_000) return null;
    const fields = Object.fromEntries(line.split(/\s+/).filter((s) => s.includes("=")).map((s) => s.split("=")));
    const cpu = Number(fields.process_cpu_pct), delay = Number(fields.line_panel_mean_ms);
    const radio = lines.findLast((s) => s.includes(`t=${fields.t} `) && s.includes("fields/s="));
    const loss = radio?.match(/lost: decoder ([\d.]+)% ring ([\d.]+)%/);
    const issues: string[] = [];
    if (Number(fields.no_buffer) > 0 || Number(fields.late_fields) > 0) issues.push("Dropped fields");
    if (Number(fields.missed_groups) > 0 || Number(fields.missed_fields) > 0) issues.push("Late rows");
    if (loss && (+loss[1] > 0 || +loss[2] > 0)) issues.push("Sample loss");
    return {
      cpu: cpu >= 0 && Number.isFinite(cpu) ? cpu : null,
      delay: Number(fields.line_groups) > 0 && delay >= 0 && Number.isFinite(delay) ? delay : null,
      issues,
    };
  };
}
