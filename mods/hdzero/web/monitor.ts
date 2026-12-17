// SPDX-License-Identifier: AGPL-3.0-or-later
// The status file and radio log may outlive the viewer. Keep only known labels and counters.
export function videoStatus(text: string) {
  const state = /^short=(\w+)$/m.exec(text)?.[1];
  const tune = /^detail=([RLEF][1-8]) (\d{4}) MHz \([^)]*\)$/m.exec(text);
  const watch = state === "Live" && !!tune;
  const label = watch ? "Waiting for frames…" : state === "Start" ? "Starting HDZero…"
    : state === "Search" || state === "Wait" ? "Searching for video…"
    : state === "Busy" ? "Radio unavailable" : state === "Error" ? "Viewer stopped" : "HDZero off";
  const channel = watch || state === "Start" || state === "Search" || state === "Wait" ? tune?.[1] ?? "" : "";
  const pid = /^pid=(\d+)$/m.exec(text)?.[1];
  const start = /^start=(\d+)$/m.exec(text)?.[1];
  return { watch, label, channel, mhz: tune?.[2], dsp: tune?.[0].endsWith(" S2)") ?? false, session: `${pid}/${start}` };
}

function sample(line: string) {
  const prefix = /^hdzero( \(s2\))?: (\d+)MHz /.exec(line);
  const frame = / mode=(540p90(?: crop)?|540p60|720p60|960x720p60|1080p30) frames=(\d+) shown=(\d+) rep=(\d+) /.exec(line);
  const evm = / evm=(-?\d+(?:\.\d+)?)dB\b/.exec(line);
  const drop = / drop=(\d+)\b/.exec(line);
  if (!prefix || !frame || !evm || !drop || !line.includes(" locked=1 ")) return null;
  return { dsp: !!prefix[1], mhz: prefix[2], mode: frame[1], frames: +frame[2], shown: +frame[3],
    replaced: +frame[4], evm: +evm[1], dropped: +drop[1] };
}

export type Report = { mode: string; evm: number; decoded: number; submitted: number; issues: string[] };

export function reportReader() {
  let key = "", shown = 0, fresh = -Infinity;
  return (status: ReturnType<typeof videoStatus>, log: string, now: number): Report | null => {
    const lines = log.split("\n").filter(s => /^hdzero(?: \(s2\))?: \d+MHz /.test(s));
    const a = sample(lines.at(-2) ?? ""), b = sample(lines.at(-1) ?? "");
    if (!status.watch || !b || b.mhz !== status.mhz || b.dsp !== status.dsp) {
      key = "";
      return null;
    }

    // Observe progress on this connection before trusting even a complete pair of log lines.
    const run = `${status.session}/${b.mhz}/${b.dsp}/${b.mode}`;
    if (key !== run || b.shown < shown) fresh = -Infinity;
    else if (b.shown > shown) fresh = now;
    key = run;
    shown = b.shown;
    if (now - fresh > 5000 || !a || a.mhz !== b.mhz || a.dsp !== b.dsp || a.mode !== b.mode ||
        a.shown >= b.shown || a.frames >= b.frames || a.dropped > b.dropped || a.replaced > b.replaced) return null;

    // Both engines log cumulative counters every two seconds, independent of USB polling.
    const issues: string[] = [];
    if (b.dropped > a.dropped) issues.push("Dropped frames");
    if (b.replaced > a.replaced) issues.push("Frames replaced before display");
    return { mode: b.mode, evm: b.evm, decoded: (b.frames - a.frames) / 2, submitted: (b.shown - a.shown) / 2, issues };
  };
}
