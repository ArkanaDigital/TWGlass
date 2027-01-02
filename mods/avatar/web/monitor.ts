// SPDX-License-Identifier: AGPL-3.0-or-later
import contract from "../contract.json" with { type: "json" };

export const reportMs = contract.avatar.video_report_ms;

function idleLabel(state: string) {
  switch (state) {
    case "Starting": case "Again": return "Starting Open Avatar…";
    case "Beacon": case "Linked": return "Searching for video…";
    case "Video": return "Waiting for frames…";
    case "Lost": return "No signal";
    case "Leaving": return "Restoring O4…";
    case "Error": case "Failed": return "Viewer stopped";
    case "Radio NOT restored": return "O4 not restored. Restart the goggles.";
    default: return "Open Avatar off";
  }
}

// The Home status can survive a crash. Only a progressing receiver timestamp in
// the same session and mode proves the picture is current. Ignore free-form events.
export function videoReader() {
  let previous = "", stamp = 0, fresh = -Infinity;
  return (text: string, now: number) => {
    const state = /^short=([^\r\n]+)$/m.exec(text)?.[1] ?? "";
    const writer = /^pid=\d+(?:\nstart=\d+)?$/m.exec(text)?.[0];
    const row = /^video=(\d{1,15}) (5\d{3}) (\d{1,4}) (\d{1,3}) ([1-9]\d{0,2}) (\d{1,6}) (-1|\d{1,4}) ([0-4]) ([0-2])$/m.exec(text);
    if (!row || !writer || !["Video", "Linked", "Beacon"].includes(state)) {
      previous = "";
      return { live: false, label: idleLabel(state) };
    }
    const [, time, mhz, height, camera, fps, kbps, ms, bars, heat] = row;
    const key = `${writer}/${mhz}/${height}/${camera}`;
    if (key !== previous || +time < stamp) fresh = -Infinity;
    else if (+time > stamp) fresh = now;
    previous = key;
    stamp = +time;
    if (now - fresh > reportMs * 2) return { live: false, label: "Waiting for frames…" };
    return {
      live: true, label: +height ? `${height}p${+camera ? camera : ""}` : "Video", channel: `${mhz} MHz`,
      metrics: [
        { label: "Signal", value: `${bars}/4` },
        { label: "Bitrate", value: `${(+kbps / 1000).toFixed(1)} Mbps` },
        { label: "Frame rate", value: `${fps} fps` },
        { label: "Latency", value: +ms > 0 ? `≈ ${ms} ms` : "—", title: "Estimated camera-to-panel delay" },
      ],
      warning: heat === "2" ? "Radio overheating. Stop the bench session." : heat === "1" ? "Radio hot" : undefined,
    };
  };
}
