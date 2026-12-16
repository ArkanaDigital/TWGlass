/* cvbs_render.inc - the row renderer, written once over the compute type CF and included twice by cvbs_line.c:
 * CF = float (any CPU), and CF = _Float16 on AArch64 CPUs with half-precision arithmetic (the G3's Cortex-A55),
 * where every vector op does 8 pixels instead of 4 (the renderer is compute-bound there). Lines stay float in
 * memory; each chunk converts once on the way in. Half precision is plenty for 8-bit video: inputs are int8
 * codes, the largest intermediate is ~4x that, and the rounding error stays below 0.1 code (~0.3 output levels).
 *
 * Needs: CF, RNAME (function name), RATTR (function attributes), RSUF (suffix for the helpers). */
#define RCAT2(a, b) a##b
#define RCAT(a, b) RCAT2(a, b)
#define soften_ RCAT(soften, RSUF)
#define CABS(x) ((x) < (CF)0 ? -(x) : (x))
#define CCLAMP(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))

/* Luma softening: FM noise rises with frequency (triangular), so the top of the luma band is mostly noise on
 * real links; [1 4 1] / 6 (-3 dB at 3.9 MHz) matches the edge sharpness of the original decoder. y[-3 .. CH+2]. */
/* Sharpness (cfg.sharp_pct) blends it with a 5-tap mid-band boost [k2 k1 k0 k1 k2]: +1.7 dB at 2..3 MHz, 0 dB at
 * DC and ~-2 dB at Nyquist (6 MHz on the 640 px grid), so detail gains without lifting the top-octave noise. The
 * 2 guard pixels each side (only the chroma step test reads them) keep the 3-tap filter: y[-3 .. CH+2] as before. */
RATTR static inline void soften_(const CF *y, CF *Y, const float *sk)
{
    const CF n = (CF)(1.0f / (LUMA_C + 2.0f)), c = (CF)LUMA_C;
    Y[-2] = n * (y[-3] + c * y[-2] + y[-1]);
    Y[-1] = n * (y[-2] + c * y[-1] + y[0]);
    Y[CH] = n * (y[CH - 1] + c * y[CH] + y[CH + 1]);
    Y[CH + 1] = n * (y[CH] + c * y[CH + 1] + y[CH + 2]);
    const CF k0 = (CF)sk[0], k1 = (CF)sk[1], k2 = (CF)sk[2];
    for (int i = 0; i < CH; i++) Y[i] = k0 * y[i] + k1 * (y[i - 1] + y[i + 1]) + k2 * (y[i - 2] + y[i + 2]);
}

RATTR static void RNAME(const cvbs_t *d, int64_t lam, const cvbs_rowc_t *rc, uint32_t *dst, uint8_t *yh, int tnr)
{
    const cvbs_std_t *S = d->std;
    const cvbs_aline_t *a = slot(d, lam), *up = slot(d, lam - S->comb_d), *dn = slot(d, lam + S->comb_d);
    if (!a) return;
    const float spanf = (float)S->span_ratio * d->sync_h;
    /* NTSC black sits at 7.5 IRE above blanking (setup): without it blacks rendered as a milky +19/255 grey and the
     * whole picture lost 7.5 % contrast (G3 tinkerglass SETUP = 0.075 NTSC, 0 PAL) */
    const float setup = S->id == CVBS_PAL ? 0.0f : 0.075f;
    const CF inv = (CF)(1.0f / ((1.0f - setup) * spanf)), bl = (CF)(d->blank + setup * spanf);
    const int color = rc->color;
    float sk[3];
    {   /* luma kernel: t = 0 -> [1 4 1]/6, t = 1 -> mid-band boost (see soften_) */
        const float t = (float)d->cfg.sharp_pct * 0.01f;
        sk[0] = (1.0f - t) * (4.0f / 6.0f) + t * 1.079f;
        sk[1] = (1.0f - t) * (1.0f / 6.0f) + t * 0.050f;
        sk[2] = t * -0.0895f;
    }
    /* comb: 3-line where both neighbours match, else the matching 2-line, else 1-D (band-pass alone). Match: the
     * line difference with the subcarrier notched out, over 3 px. Missing neighbour: an infinite mismatch. */
    const float *u = up ? up->px + PXO : a->px + PXO, *w = dn ? dn->px + PXO : a->px + PXO;
    const CF huge = (CF)60000.0f;
    const CF bu = up ? (CF)0 : huge, bd = dn ? (CF)0 : huge;
    const int both_lines = up && dn;
    const CF T = (CF)(0.05f * spanf), iT2 = (CF)(1.0f / (0.10f * spanf));
    const CF m0 = (CF)d->mk[0], m1 = (CF)d->mk[1], m2 = (CF)d->mk[2], m3 = (CF)d->mk[3];
    const CF b0 = (CF)d->bp[0], b1 = (CF)d->bp[1], b2 = (CF)d->bp[2];
    const CF c0 = (CF)0, c1 = (CF)1, chalf = (CF)0.5f, cq = (CF)0.25f;
    /* demodulation reference, rotated to pixel 0's carrier phase on this line */
    const float rre = color ? rc->rre * a->cth - rc->rim * a->sth : 0.0f, rim = color ? rc->rre * a->sth + rc->rim * a->cth : 0.0f;
    const float gu = color ? rc->gu : 0.0f, gv = color ? rc->gv : 0.0f;
    /* TNR (luma): blend with the last field of the same parity (itself filtered: a first-order recursive filter)
     * where the picture has not changed. The change is averaged over 5 px [1 2 2 2 1]/8 (as tinkerglass calm()),
     * so FM noise passes as still while real motion / edges stay live. Still: 50/50 (noise x0.58 at steady state);
     * fades to the live value between 8 and 16 codes of change. yh keeps the result in codes. */
    const CF k = (CF)(255.0f / spanf), ik = (CF)(spanf / 255.0f);
    CF dprev = c0, dprev2 = c0;                             /* TNR change at x0 - 1, x0 - 2 (before yh updated) */

    for (int x0 = 0; x0 < CVBS_W; x0 += CH) {
        const float *sf = a->px + PXO + x0, *uu0 = u + x0, *ww0 = w + x0;   /* index i = x - x0 */
        CF sb[CH + 16], *s = sb + 8;                        /* this line, s[-8 .. CH+8) */
        for (int i = -8; i < CH + 8; i++) s[i] = (CF)sf[i];
        CF Yb[CH + 4], U[CH], V[CH], *Y = Yb + 2;           /* Y[-2 .. CH+1] */
        if (color) {
            CF cbuf[CH + 10], kwb[CH + 10], wrb[CH + 6], wib[CH + 6], yrb[CH + 6];
            CF *c = cbuf + 5, *kw = kwb + 5, *wr = wrb + 3, *wi = wib + 3, *yr = yrb + 3;
            CF dub[CH + 16], dwb[CH + 16], *du = dub + 8, *dw = dwb + 8;
            for (int i = -8; i < CH + 8; i++) { du[i] = s[i] - (CF)uu0[i]; dw[i] = s[i] - (CF)ww0[i]; }
            for (int i = -5; i < CH + 5; i++) {
                CF du_ = du[i], dw_ = dw[i];
                CF fu = m0 * du[i] + m1 * (du[i - 1] + du[i + 1]) + m2 * (du[i - 2] + du[i + 2]) + m3 * (du[i - 3] + du[i + 3]);
                CF fd = m0 * dw[i] + m1 * (dw[i - 1] + dw[i + 1]) + m2 * (dw[i - 2] + dw[i + 2]) + m3 * (dw[i - 3] + dw[i + 3]);
                CF eu = CABS(fu) + bu, ed = CABS(fd) + bd;
                CF c3 = cq * (du_ + dw_), cu = chalf * du_, cd = chalf * dw_;
                int both = (eu < T) & (ed < T) & both_lines;
                CF c2 = eu <= ed ? cu : cd, e2 = eu <= ed ? eu : ed;
                CF cm = both ? c3 : c2, e = both ? (eu > ed ? eu : ed) : e2;
                CF al = (e - T) * iT2;
                al = CCLAMP(al, c0, c1);
                c[i] = cm + al * (s[i] - cm);
                kw[i] = al;
            }
            /* band-pass at fsc, luma = rest; demodulate by the carrier table (the line's phase is in rre / rim).
             * Luma: where the lines match (kw -> 0) the whole comb output, which also averages the luma over the
             * matching lines ([1 2 1] / 4 vertically, or 2 lines): FM noise down by ~1.6x, vertical detail kept
             * (the lines are equal there by the match test). */
            const float *lc = d->lo_c + PXO + x0, *ls = d->lo_s + PXO + x0;
            for (int i = -3; i < CH + 3; i++) {
                CF v = b0 * c[i] + b1 * (c[i - 1] + c[i + 1]) + b2 * (c[i - 2] + c[i + 2]);
                wr[i] = v * (CF)lc[i];
                wi[i] = -v * (CF)ls[i];
                yr[i] = s[i] - v - (c1 - kw[i]) * (c[i] - v);
            }
            soften_(yr, Y, sk);
            if (x0 == 0) Y[-2] = Y[-1] = huge;               /* no chroma in the 2 edge pixels (step test below) */
            if (x0 + CH == CVBS_W) Y[CH] = Y[CH + 1] = huge;
            /* chroma low-pass [1 2 3 4 3 2 1] / 16 (kills the 2 fsc image, which the pixel rate folds to 3.5..5 MHz),
             * attenuated where it is mostly cross-colour (luma leaking into the chroma band): at sharp horizontal
             * luma steps (OSD glyph sides, fine detail) and where the comb found the lines disagreeing (vertical luma
             * steps: glyph tops and bottoms). Real colour loses ~1 px at such edges, below the chroma bandwidth. */
            const CF c2f = (CF)2, c3f = (CF)3, c4f = (CF)4, c08 = (CF)XC_KM, c015 = (CF)XC_E0, c16 = (CF)(1.0f / 16.0f);
            for (int i = 0; i < CH; i++) {
                CF km = kw[i - 2] > kw[i - 1] ? kw[i - 2] : kw[i - 1];   /* comb fallback, max over i-2 .. i+2 */
                km = km > kw[i] ? km : kw[i];
                km = km > kw[i + 1] ? km : kw[i + 1];
                km = km > kw[i + 2] ? km : kw[i + 2];
                CF dy = Y[i + 2] - Y[i - 2];
                CF e = CABS(dy) * inv;                       /* luma step over 4 px */
                CF st = c1 - (e - c015) * c3f;
                st = CCLAMP(st, c0, c1);
                CF at = (c1 - c08 * km) * st * c16;
                U[i] = at * (wr[i - 3] + wr[i + 3] + c2f * (wr[i - 2] + wr[i + 2]) + c3f * (wr[i - 1] + wr[i + 1]) + c4f * wr[i]);
                V[i] = at * (wi[i - 3] + wi[i + 3] + c2f * (wi[i - 2] + wi[i + 2]) + c3f * (wi[i - 1] + wi[i + 1]) + c4f * wi[i]);
            }
        } else {
            soften_(s, Y, sk);
            for (int i = 0; i < CH; i++) U[i] = V[i] = c0;
        }
        if (yh) {
            uint8_t *yc = yh + x0;
            if (tnr) {
                CF ddb[CH + 4], *dd = ddb + 2;              /* dd[-2 .. CH+1] */
                dd[-2] = dprev2;
                dd[-1] = dprev;
                for (int i = 0; i < CH; i++) dd[i] = (Y[i] - bl) * k - (CF)yc[i];
                dd[CH]     = x0 + CH     < CVBS_W ? (Y[CH]     - bl) * k - (CF)yc[CH]     : dd[CH - 1];
                dd[CH + 1] = x0 + CH + 1 < CVBS_W ? (Y[CH + 1] - bl) * k - (CF)yc[CH + 1] : dd[CH];
                dprev2 = dd[CH - 2];
                dprev  = dd[CH - 1];
                if (x0 == 0) { dd[-2] = dd[-1] = dd[0]; }
                const CF c2w = (CF)2, c18 = (CF)(1.0f / 8.0f), c16t = (CF)16, ci16 = (CF)(1.0f / 16.0f);
                for (int i = 0; i < CH; i++) {
                    CF s5 = c2w * (dd[i - 1] + dd[i] + dd[i + 1]) + dd[i - 2] + dd[i + 2];
                    s5 = CABS(s5) * c18;
                    CF wt = (c16t - s5) * ci16;               /* 8 -> 0.5 .. 16 -> 0 */
                    wt = CCLAMP(wt, c0, chalf);
                    Y[i] -= wt * dd[i] * ik;
                }
            }
            const CF c255 = (CF)255, ch5 = (CF)0.5f;
            for (int i = 0; i < CH; i++) {
                CF q = (Y[i] - bl) * k + ch5;
                q = CCLAMP(q, c0, c255);
                yc[i] = (uint8_t)q;
            }
        }

        /* YUV -> ARGB. Soft chroma coring: weak chroma (a camera's tint on grey walls, residual noise) x m^2/(m^2+t^2),
         * t = 0.03 (U/V units, white = 1); strong colour almost untouched (0.15 -> x0.96). No colour in clipped
         * highlights (super-white OSD, sky) or at black (noise, and the receiver's I/Q-imbalance spur at 2 x f_inst
         * sits in the chroma band there; the real fix is radio side). */
        uint32_t *o = dst + x0;
        int i = 0;
        RENDER_YUV_NEON
        for (; i < CH; i++) {
            float yv = ((float)Y[i] - (float)bl) * (float)inv;
            float sat = clampf((1.10f - yv) * (1.0f / 0.12f), 0.0f, 1.0f) * clampf(yv * (1.0f / 0.05f), 0.0f, 1.0f);
            float r0 = (float)U[i], i0 = (float)V[i];
            float uu = gu * sat * (r0 * rre + i0 * rim), vv = gv * sat * (i0 * rre - r0 * rim);
            float m2v = uu * uu + vv * vv, cr = m2v / (m2v + CORE2);
            uu *= cr;
            vv *= cr;
            float R = yv + 1.1403f * vv, B = yv + 2.0325f * uu, G = yv - 0.3947f * uu - 0.5806f * vv;
            int ri = (int)(clampf(R, 0.0f, 1.0f) * 255.0f + 0.5f);
            int gi = (int)(clampf(G, 0.0f, 1.0f) * 255.0f + 0.5f);
            int bi = (int)(clampf(B, 0.0f, 1.0f) * 255.0f + 0.5f);
            o[i] = 0xff000000u | (uint32_t)(ri << 16) | (uint32_t)(gi << 8) | (uint32_t)bi;
        }
    }
}

#undef soften_
#undef CABS
#undef CCLAMP
#undef RCAT
#undef RCAT2
