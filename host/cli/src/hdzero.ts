// Build from the original, unmodified source archive even when the upstream URL is offline.
import { createHash } from "node:crypto";
import { cpSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { targets } from "../../core/src/targets.ts";
import { unzipSync } from "fflate";

const rev = "2fe579a2b441f63706706b657ecc95fc0a518a08";
const checksum = "627f26f10ee48af4ed9422ed03b511b948685b4601137f39e7216145f0c4bf35";
const archive = new URL(`../../../third_party/tinkerglass-mod-hdzero-${rev}.zip`, import.meta.url);

// Keep local fixes scoped to the verified source archive. Require an unambiguous
// match so a future pin cannot silently reinstate the old startup sequence.
function patch(file: string, before: string, after: string) {
  const source = readFileSync(file, "utf8");
  if (!source.includes(before) || source.indexOf(before) !== source.lastIndexOf(before))
    throw new Error(`Unexpected HDZero source in ${file}`);
  writeFileSync(file, source.replace(before, after));
}

export async function prepareHDZero(local: string, tmp: string): Promise<string> {
  const bytes = readFileSync(archive);
  if (createHash("sha256").update(bytes).digest("hex") !== checksum)
    throw new Error("HDZero source checksum mismatch in third_party");

  const dir = join(tmp, "hdzero");
  const prefix = `tinkerglass-mod-hdzero-${rev}/`;
  for (const [name, data] of Object.entries(unzipSync(bytes))) {
    const rel = name.slice(prefix.length);
    if (!name.startsWith(prefix) || !/^(view|hook|assets)\/[\w./-]+$/.test(rel) ||
        rel.includes("..") || rel.endsWith("/")) continue;
    const file = join(dir, rel);
    mkdirSync(dirname(file), { recursive: true });
    writeFileSync(file, data);
  }
  // start_s2 already started CP. Resetting it again clears the transmit
  // acknowledgement that stock L1C wrote into the channel 20 descriptor.
  const ap = join(dir, "hook/ap_hdz.c");
  patch(ap, "if ((cp_sp & 0xff000000u)",
    "if (cp_mbox()->magic != S2_CP_MAILBOX_MAGIC && (cp_sp & 0xff000000u)");
  // The pilot rotation feeds back into the reference. Even a small bias
  // accumulates over successive symbols and moves the FFT window.
  patch(join(dir, "hook/s2/s2_hdz_demod.h"), "s2_sincosf_coarse(ang, &sn, &cs);",
    "s2_sincosf_wrapped(ang, &sn, &cs);");
  // A stale pilot lock must not discard the new read position during reacquisition.
  // The start of a 32-symbol USB chunk is already 33,792 samples behind the
  // writer, beyond the half-ring limit of the acquisition routine. Use its middle.
  patch(ap, "!ring_lapped && g_hdz_dem.locked", "!ring_lapped && fe.state == 2u && g_hdz_dem.locked");
  patch(join(dir, "hook/s2/s2_auto_fe.h"), "ring_mask, chunk_start_samp, rd_samp, wr_samp);",
    "ring_mask, (chunk_start_samp + 16u * S2_HDZ_TSYM) & ring_mask, rd_samp, wr_samp);");
  // During streaming the telemetry RPC is unavailable. Carry AGC and both
  // antenna peaks in reserved words of the completed chunk before USB takes it.
  const demod = '#include "s2/s2_hdz_demod.h"';
  patch(ap, demod, `${demod}\n#include "../s2_levels.h"`);
  const tx = "if (s2_dwc3_bulk_tx_start(&g_usb, tx_buf[(k - 1u) % 3u], tx_chunk_sz)";
  patch(ap, tx, `if (do_auto_fe) {
                        hdz_write_levels((volatile struct s2_hdz_sym_pkt *)(uintptr_t)tx_buf[(k - 1u) % 3u],
                                         fe.agc_a2.gain_db, fe.peak_a2, fe.peak_a3);
                        cm7_dsb();
                    }
                    ${tx}`);
  cpSync(local, dir, { recursive: true });
  cpSync(join(local, "..", "analog", "view", "g3_analog_hud.h"), join(dir, "view", "g3_analog_hud.h"));
  return dir;
}

// The N3 decoder links only the portable input, demodulation and picture code.
// Never include the G3 radio loader, hooks, viewer or runtime.
export async function n3HDZeroSources(local: string, tmp: string) {
  const dir = await prepareHDZero(local, tmp);
  const view = join(dir, "view");
  // A 64-symbol prefix already locked the short N3 Narrow capture. Limit
  // catch-up after acquisition to 4 ms while keeping the full pilot search.
  const fe = join(view, "hdz_frontend.c");
  patch(fe, "#define ACQ_SYMS     200", "#define ACQ_SYMS     64");
  // G3's fixed priorities do not fit N3's kernel. The N3 decoder counts, raises
  // and budgets the frontend's two threads itself (n3/decode.c).
  patch(fe, "static void fe_pin_core(int core) {",
    "void hdz_n3_thread(int core);\nvoid hdz_n3_tick(void);\nstatic void fe_pin_core(int core) {\n    hdz_n3_thread(core);");
  patch(fe, "const eq_msg_t m = fe->rot_q[t % EQ_Q];", "hdz_n3_tick();\n            const eq_msg_t m = fe->rot_q[t % EQ_Q];");
  patch(fe, "eq_run(fe, &fe->q[t % EQ_Q]);", "hdz_n3_tick();\n            eq_run(fe, &fe->q[t % EQ_Q]);");
  // Reuse the four-output NEON kernel for CS16 as well as packed radio IQ.
  // Its phase table wraps once per batch, so short periods use the scalar path.
  const rs = join(view, "hdz_resample.c");
  patch(rs, "size_t hdz_resampler_process(", "static size_t rs_polyphase_flush(hdz_resampler_t *, hdz_cf_t *, size_t);\nsize_t hdz_resampler_process(");
  patch(rs, "int b = (int)(rs->t / up);",
    "if (up >= 4) { n_out = rs_polyphase_flush(rs, out, n_out); continue; }\n        int b = (int)(rs->t / up);");
  const units = ["blocks", "channel", "datalink", "fft", "frontend", "resample", "tables"];
  const { panel } = targets.zv300.analog.decoder;
  return ["-I", join(local, "../analog/n3/analog-n3/mods/mods/sdr-view"),
    `-DN3_BENCH_MS=${panel.benchMs}`, `-DN3_IDLE_MS=${targets.zv300.hdzeroReplay.idleMs}`,
    `-DN3_HOLD_MS=${targets.zv300.hdzeroReplay.holdMs}`, `-DN3_CHANNEL_MHZ=${targets.zv300.hdzeroReplay.channelMHz}`,
    `-DN3_STOP_FILE=${JSON.stringify(targets.zv300.hdzeroReplay.stopFile)}`,
    `-DN3_IQP_FIFO=${JSON.stringify(targets.zv300.hdzeroReplay.fifo)}`,
    `-DN3_COMMANDS=${JSON.stringify(targets.zv300.analog.n3Analog.commands)}`,
    `-DN3_SETUP_MS=${targets.zv300.hdzeroReplay.setupMs}`,
    `-DN3_ANALOG_VIDEO=${JSON.stringify(targets.zv300.analog.n3Analog.frames)}`,
    `-DHDZ_MAX_INPUT=${targets.zv300.hdzeroReplay.maxBytes}`, "-I", view, "-I", join(dir, "hook/s2"), join(dir, "n3/decode.c"),
    ...units.map(unit => join(view, `hdz_${unit}.c`))];
}
