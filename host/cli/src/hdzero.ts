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
  // One sample in 256 gives the peak of the four combined antennas. It reads about a third
  // low, and the scale chosen from it clipped the 6-bit samples.
  patch(join(dir, "hook/hook.c"), "shift = iqp_pick_shift(fmt, g_pk_peak, shift);",
    "shift = iqp_pick_shift(fmt, g_pk_peak * 3u / 2u, shift);");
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
  prepareCpuTracking(join(dir, "view"));
  return dir;
}

function prepareCpuTracking(view: string) {
  // Keep the pinned FFT, scalar/NEON pilot gathering and recovery state machine.
  // Both CPU paths use the same weighted fit between gathering and recovery.
  const fe = join(view, "hdz_frontend.c");
  const track = "static void fe_track(hdz_frontend_t *fe) {";
  patch(fe, track, '#include "pilots.h"\n' + track);
  patch(fe, "float g0, c0, coherence, g1, c1;", "double c, g;");
  patch(fe, "eps = vdupq_n_f32(1e-30f), wph_v =", "wph_v =");
  patch(fe, `const float32x4_t pp = vfmaq_f32(vmulq_f32(pr, pr), pi, pi);
            const float32x4_t mgv = fe_neon_div1(fe_neon_sqrt1(vfmaq_f32(vmulq_f32(zr, zr), zi, zi)), vaddq_f32(pp, eps));`,
    "const float32x4_t mgv = fe_neon_sqrt1(vfmaq_f32(vmulq_f32(zr, zr), zi, zi));");
  patch(fe, `float pp = pr * pr + pi * pi;
            mg[i] = sqrtf(zr * zr + zi * zi) / (pp + 1e-30f);`, "mg[i] = sqrtf(zr * zr + zi * zi);");
  const source = readFileSync(fe, "utf8");
  const start = source.indexOf("        float num = 0.0f;", source.indexOf(track));
  const scalar = source.indexOf("#else", start);
  const end = source.indexOf("        float num = 0.0f;", scalar);
  const recovery = source.indexOf("        fe->bad = good ?", end);
  if (start < 0 || scalar < start || end < scalar || recovery < end) throw new Error("Unexpected HDZero pilot fit");
  patch(fe, source.slice(start, recovery), source.slice(scalar, end) + `#endif
        int good = hdz_pilot_fit(g_lay.pil_k, phi, mg, &c, &g), was_good = (fe->bad == 0);
`);
  patch(fe, "alpha = vdupq_n_f32(1.0f / 64.0f)", "alpha = vdupq_n_f32(HDZ_PILOT_ALPHA)");
  for (const part of ["re", "im"]) {
    const ref = `- fe->pref[i].${part}) * `;
    patch(fe, ref + "(1.0f / 64.0f)", ref + "HDZ_PILOT_ALPHA");
  }

  // Leave room for 32 ppm of crystal error even with the signal 500 kHz, 30 Narrow
  // carriers, off centre. On Goggles 3 it arrives centred (docs/safety.md).
  patch(fe, "d in [-36..+36]", "d in [-44..+44]");
  patch(fe, "int d = -36; d <= 36;", "int d = -44; d <= 44;");

  // Bring every symbol to one strength before the channel is averaged. In
  // flight the strength changes within milliseconds.
  const fit = "int good = hdz_pilot_fit(g_lay.pil_k, phi, mg, &c, &g), was_good = (fe->bad == 0);";
  patch(fe, '#include "pilots.h"', '#include "pilots.h"\n#include "level.h"');
  patch(fe, fit, `${fit}\n        if (good) fe->level = hdz_level(fe, mg);`);
  patch(fe, "int        have_ref, bad;", "int        have_ref, bad;\n    float      level;");
  patch(fe, "float     dc, bp, hole_pw;", "float     dc, bp, hole_pw, level;");
  patch(fe, "in->good = (uint8_t)good;", "in->good = (uint8_t)good;\n        in->level = fe->level > 0 ? fe->level : 1;");
  patch(fe, "hdz_ramp(fe->rot_cr, fe->rot_ci, HDZ_EQ_NB, in->A + in->B * B0, in->B);",
    `hdz_ramp(fe->rot_cr, fe->rot_ci, HDZ_EQ_NB, in->A + in->B * B0, in->B);
    for (int k = 0; k < HDZ_EQ_NB; k++) { fe->rot_cr[k] *= in->level; fe->rot_ci[k] *= in->level; }`);
  const turn = `static float turn_to_ramp_f16(const float16_t *restrict xr, const float16_t *restrict xi,
                                       float16_t *restrict yr, float16_t *restrict yi, int n, double a, double b) {
    float sa, ca, sb, cb;
    sincos_fast(wrap_fast((float)a), &sa, &ca);
    sincos_fast(wrap_fast((float)b), &sb, &cb);
    double cr = (double)ca, ci = (double)sa;`;
  patch(fe, turn, turn.replace("double b)", "double b, float level)").replace("(double)ca, ci = (double)sa", "(double)ca * level, ci = (double)sa * level"));
  patch(fe, "lo, in->A + in->B * B0, in->B);\n    bp +=", "lo, in->A + in->B * B0, in->B, in->level);\n    bp +=");
  patch(fe, "in->A + in->B * (B0 + lo), in->B);", "in->A + in->B * (B0 + lo), in->B, in->level);");
  // The transmitter puts symbols of another kind between those of the picture. One of the
  // picture's taken for such shifts all that follows: a picture broken down to its bottom edge.
  // In a fade the points still keep off the axes, where the others have theirs.
  patch(fe, "    if (c.axes < SK_AXES_QAM) return 1;", "    if (c.axes < 0.1f) return 1;");
  // The DSP's symbols come without that share: at the line, the rules after it decide as before.
  patch(fe, "const shares_t sh = { inner, 0.0f };", "const shares_t sh = { inner, 0.1f };");

  // Average the channel over 16 symbols, renewed every fourth, and anchor its
  // signs to the continual pilots of the symbol being equalized. Two symbols
  // further ahead, the 16 stand around the four that use them.
  patch(join(view, "hdz_frontend.h"), "typedef struct hdz_frontend hdz_frontend_t;",
    "typedef struct hdz_frontend hdz_frontend_t;\n#define HDZ_AVERAGE 4 /* avg_cycles: comb cycles of four symbols */");
  patch(fe, "#define GAIN_EVERY   32", "#define GAIN_EVERY   4");
  patch(fe, "fe->look = fe->avg / 2 - 1;", "fe->look = fe->avg / 2 + 1;");
  patch(fe, "hdz_channel_gain(h2r, h2i, cnt, dc,", `float pilots[24][2];
        for (int i = 0; i < 24; ++i) {
            hdz_cf_t p = in_band_at(then, g_lay.pil[i] - B0);
            pilots[i][0] = p.re * HDZ_PILOT_SIGNS[i];
            pilots[i][1] = p.im * HDZ_PILOT_SIGNS[i];
        }
        hdz_channel_gain(h2r, h2i, cnt, pilots, dc,`);
  const channel = join(view, "hdz_channel.c");
  for (const file of [channel, join(view, "hdz_channel.h")])
    patch(file, "float dc, hdz_band_t band,", "const float pilots[][2], float dc, hdz_band_t band,");
  const gain = readFileSync(channel, "utf8");
  const first = gain.indexOf("static void unwrap_half(");
  const rot = gain.indexOf("static void unwrap_rot(", first);
  const last = gain.indexOf("\n}", rot);
  if (first < 0 || rot < first || last < rot) throw new Error("Unexpected HDZero channel estimator");
  patch(channel, gain.slice(first, last + 2), '#include "pilot_signs.h"');
  patch(channel, "unwrap_rot(ur, ui, turn);", "pilot_signs(amp, ur, ui, turn, pilots);");

  // With no status packet, 540p90 and 1080p30 look alike at symbols 43–50.
  // Vote only on real header gaps. Keep the original vote count and VTX priority.
  const frame = "uint64_t frame = (uint64_t)said->frame;";
  patch(fe, frame, `const uint64_t fast = HDZ_MODE_540P90.frame;
    if (said == &HDZ_MODE_1080P30 && (gap == fast || gap == fast + 1)) said = &HDZ_MODE_540P90;
    ${frame}`);
  patch(fe, "vm->agreed = (said == vm_mode(vm)) ||", `vm->agreed = (said == vm_mode(vm)) ||
                 (said == &HDZ_MODE_1080P30 && vm_mode(vm) == &HDZ_MODE_540P90) ||`);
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
