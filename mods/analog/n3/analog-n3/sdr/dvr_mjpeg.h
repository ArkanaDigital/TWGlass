/*
 * dvr_mjpeg.h — Freestanding zero-libc baseline MJPEG-in-AVI DVR encoder
 * for AnalG3N Analog FPV (640x360 ARGB8888 -> standard .avi on SD card).
 *
 * Designed to compile both in freestanding ARM64 s2_sdr_daemon (-nostdlib
 * -nostdinc) and in standard host C unit tests. Uses integer AAN 8x8 FDCT
 * (zero float in the hot loop), standard Annex K JPEG quantization & Huffman
 * tables (YCbCr 4:2:0), and RIFF AVI 1.0 with periodic header checkpoints and
 * full idx1 seek table on close.
 *
 * License: GPL-3.0-or-later. Original code for AnalG3N (based on OpenDJI).
 */
#ifndef AG3N_DVR_MJPEG_H
#define AG3N_DVR_MJPEG_H

typedef unsigned char      dvr_u8;
typedef unsigned short     dvr_u16;
typedef unsigned int       dvr_u32;
typedef int                dvr_s32;
typedef unsigned long long dvr_u64;

#define DVR_W          640u
#define DVR_H          360u
#define DVR_MAX_FRAMES 36000u  /* ~15 min @ 40 fps per clip */
#define DVR_JPEG_CAP   (256u * 1024u)

/* ---- Standard JPEG Annex K tables (Quality ~80, crisp FPV OSD text) ---- */

static const dvr_u8 DVR_ZIGZAG[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

/* Scaled Annex K luminance & chrominance quant tables (quality ~78) */
static const dvr_u8 DVR_QT_Y[64] = {
     8,  6,  6,  8, 12, 20, 26, 31,
     6,  6,  7, 10, 13, 29, 30, 28,
     7,  7,  8, 12, 20, 29, 35, 28,
     7,  9, 11, 15, 26, 44, 40, 31,
     9, 11, 19, 28, 34, 55, 52, 39,
    12, 18, 28, 32, 41, 52, 57, 46,
    25, 32, 39, 44, 52, 61, 60, 51,
    36, 46, 48, 49, 56, 50, 52, 50
};

static const dvr_u8 DVR_QT_C[64] = {
     9,  9, 12, 24, 50, 50, 50, 50,
     9, 11, 13, 33, 50, 50, 50, 50,
    12, 13, 28, 50, 50, 50, 50, 50,
    24, 33, 50, 50, 50, 50, 50, 50,
    50, 50, 50, 50, 50, 50, 50, 50,
    50, 50, 50, 50, 50, 50, 50, 50,
    50, 50, 50, 50, 50, 50, 50, 50,
    50, 50, 50, 50, 50, 50, 50, 50
};

/* Standard JPEG Annex K Huffman specs */
static const dvr_u8 DVR_DC_Y_BITS[16]  = {0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
static const dvr_u8 DVR_DC_Y_VALS[12]  = {0,1,2,3,4,5,6,7,8,9,10,11};
static const dvr_u8 DVR_DC_C_BITS[16]  = {0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
static const dvr_u8 DVR_DC_C_VALS[12]  = {0,1,2,3,4,5,6,7,8,9,10,11};

static const dvr_u8 DVR_AC_Y_BITS[16]  = {0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d};
static const dvr_u8 DVR_AC_Y_VALS[162] = {
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
    0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
    0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
    0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
    0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa
};

static const dvr_u8 DVR_AC_C_BITS[16]  = {0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77};
static const dvr_u8 DVR_AC_C_VALS[162] = {
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
    0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
    0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
    0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
    0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
    0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
    0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
    0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa
};

typedef struct {
    dvr_u16 code[256];
    dvr_u8  len[256];
} dvr_huff_t;

typedef struct {
    dvr_huff_t dc_y, ac_y, dc_c, ac_c;
    dvr_s32    qinv_y[64]; /* (1 << 16) / (8 * q) for fast shift quant */
    dvr_s32    qinv_c[64];
    int        inited;
} dvr_tables_t;

static dvr_tables_t g_dvr_tbl;

static void dvr_build_huff(dvr_huff_t *h, const dvr_u8 bits[16], const dvr_u8 *vals)
{
    for (int i = 0; i < 256; i++) { h->code[i] = 0; h->len[i] = 0; }
    dvr_u16 code = 0;
    int k = 0;
    for (int len = 1; len <= 16; len++) {
        for (int n = 0; n < bits[len - 1]; n++) {
            dvr_u8 sym = vals[k++];
            h->code[sym] = code++;
            h->len[sym]  = (dvr_u8)len;
        }
        code <<= 1;
    }
}

static void dvr_tables_init(void)
{
    if (g_dvr_tbl.inited) return;
    dvr_build_huff(&g_dvr_tbl.dc_y, DVR_DC_Y_BITS, DVR_DC_Y_VALS);
    dvr_build_huff(&g_dvr_tbl.ac_y, DVR_AC_Y_BITS, DVR_AC_Y_VALS);
    dvr_build_huff(&g_dvr_tbl.dc_c, DVR_DC_C_BITS, DVR_DC_C_VALS);
    dvr_build_huff(&g_dvr_tbl.ac_c, DVR_AC_C_BITS, DVR_AC_C_VALS);
    for (int i = 0; i < 64; i++) {
        /* Input FDCT output is scaled by 8; reciprocal in Q15 */
        g_dvr_tbl.qinv_y[i] = (32768 + (dvr_s32)DVR_QT_Y[i] * 4) / ((dvr_s32)DVR_QT_Y[i] * 8);
        g_dvr_tbl.qinv_c[i] = (32768 + (dvr_s32)DVR_QT_C[i] * 4) / ((dvr_s32)DVR_QT_C[i] * 8);
    }
    g_dvr_tbl.inited = 1;
}

typedef struct {
    dvr_u8 *buf;
    dvr_u32 cap;
    dvr_u32 pos;
    dvr_u64 bitbuf;
    int     bitcnt;
} dvr_bw_t;

static inline void dvr_put_byte(dvr_bw_t *w, dvr_u8 b)
{
    if (w->pos < w->cap) w->buf[w->pos++] = b;
}

static inline void dvr_put_u16be(dvr_bw_t *w, dvr_u16 v)
{
    dvr_put_byte(w, (dvr_u8)(v >> 8));
    dvr_put_byte(w, (dvr_u8)(v & 0xffu));
}

static inline void dvr_emit_bits_flush(dvr_bw_t *w)
{
    dvr_u64 bb = w->bitbuf;
    int bc = w->bitcnt;
    dvr_u8 *buf = w->buf;
    dvr_u32 pos = w->pos;
    dvr_u32 lim = (w->cap > 16u) ? (w->cap - 16u) : 0u;
    if (pos < lim) {
        while (bc >= 8) {
            bc -= 8;
            dvr_u8 b = (dvr_u8)((bb >> bc) & 0xffu);
            buf[pos++] = b;
            if (__builtin_expect(b == 0xffu, 0)) buf[pos++] = 0x00u;
        }
    } else {
        while (bc >= 8) {
            bc -= 8;
            dvr_u8 b = (dvr_u8)((bb >> bc) & 0xffu);
            if (pos < w->cap) buf[pos++] = b;
            if (b == 0xffu && pos < w->cap) buf[pos++] = 0x00u;
        }
    }
    w->pos = pos;
    w->bitbuf = bb;
    w->bitcnt = bc;
}

static inline void dvr_put_bits(dvr_bw_t *w, dvr_u32 code, int nbits)
{
    w->bitbuf = (w->bitbuf << nbits) | ((dvr_u64)code & ((1ULL << nbits) - 1ULL));
    w->bitcnt += nbits;
    if (w->bitcnt >= 32) dvr_emit_bits_flush(w);
}

static inline void dvr_flush_bits(dvr_bw_t *w)
{
    dvr_emit_bits_flush(w);
    if (w->bitcnt > 0) {
        int pad = 8 - w->bitcnt;
        w->bitbuf = (w->bitbuf << pad) | ((1ULL << pad) - 1ULL);
        w->bitcnt += pad;
        dvr_emit_bits_flush(w);
    }
}

static inline int dvr_cat_bits(dvr_s32 v, dvr_u32 *out_bits)
{
    if (v == 0) { *out_bits = 0u; return 0; }
    dvr_u32 a = (v < 0) ? (dvr_u32)(-v) : (dvr_u32)v;
    int n = 32 - __builtin_clz(a);
    *out_bits = (v < 0) ? (dvr_u32)(v + ((1 << n) - 1)) : (dvr_u32)v;
    return n;
}

typedef dvr_s32 dvr_v4s32 __attribute__((vector_size(16)));

/* Vectorized 4-column-at-a-time Loeffler 8-point DCT (exact bit-for-bit match to scalar Q13).
 * Compiles to ARM64 NEON 4x32-bit SIMD with zero headers (-nostdinc safe). */
static inline void dvr_fdct_8v4(dvr_v4s32 *r0, dvr_v4s32 *r1, dvr_v4s32 *r2, dvr_v4s32 *r3,
                                dvr_v4s32 *r4, dvr_v4s32 *r5, dvr_v4s32 *r6, dvr_v4s32 *r7)
{
    dvr_v4s32 x0 = *r0, x1 = *r1, x2 = *r2, x3 = *r3;
    dvr_v4s32 x4 = *r4, x5 = *r5, x6 = *r6, x7 = *r7;

    dvr_v4s32 t0 = x0 + x7, t7 = x0 - x7;
    dvr_v4s32 t1 = x1 + x6, t6 = x1 - x6;
    dvr_v4s32 t2 = x2 + x5, t5 = x2 - x5;
    dvr_v4s32 t3 = x3 + x4, t4 = x3 - x4;

    dvr_v4s32 t10 = t0 + t3, t13 = t0 - t3;
    dvr_v4s32 t11 = t1 + t2, t12 = t1 - t2;

    *r0 = t10 + t11;
    *r4 = t10 - t11;

    dvr_v4s32 z1 = ((t12 + t13) * 4433) >> 13;
    *r2 = z1 + ((t13 * 6270) >> 13);
    *r6 = z1 - ((t12 * 15137) >> 13);

    dvr_v4s32 z2 = t4 + t7;
    dvr_v4s32 z3 = t5 + t6;
    dvr_v4s32 z4 = t4 + t6;
    dvr_v4s32 z5 = t5 + t7;
    dvr_v4s32 z6 = ((z4 + z5) * 9633) >> 13;

    t4 = (t4 * 2446) >> 13;
    t5 = (t5 * 16819) >> 13;
    t6 = (t6 * 25172) >> 13;
    t7 = (t7 * 12299) >> 13;
    z2 = (z2 * (-7373)) >> 13;
    z3 = (z3 * (-20995)) >> 13;
    z4 = (z4 * (-16069)) >> 13;
    z5 = (z5 * (-3196)) >> 13;

    z4 += z6;
    z5 += z6;

    *r7 = t4 + z2 + z4;
    *r5 = t5 + z3 + z5;
    *r3 = t6 + z3 + z4;
    *r1 = t7 + z2 + z5;
}

static inline void dvr_tr4x4(dvr_v4s32 a0, dvr_v4s32 a1, dvr_v4s32 a2, dvr_v4s32 a3,
                             dvr_v4s32 *b0, dvr_v4s32 *b1, dvr_v4s32 *b2, dvr_v4s32 *b3)
{
    dvr_v4s32 t0 = { a0[0], a1[0], a0[2], a1[2] };
    dvr_v4s32 t1 = { a0[1], a1[1], a0[3], a1[3] };
    dvr_v4s32 t2 = { a2[0], a3[0], a2[2], a3[2] };
    dvr_v4s32 t3 = { a2[1], a3[1], a2[3], a3[3] };
    *b0 = (dvr_v4s32){ t0[0], t0[1], t2[0], t2[1] };
    *b1 = (dvr_v4s32){ t1[0], t1[1], t3[0], t3[1] };
    *b2 = (dvr_v4s32){ t0[2], t0[3], t2[2], t2[3] };
    *b3 = (dvr_v4s32){ t1[2], t1[3], t3[2], t3[3] };
}

static inline void dvr_fdct_2d(dvr_s32 blk[64])
{
    dvr_v4s32 *v = (dvr_v4s32 *)blk;
    /* Pass 1: 8 columns (2 groups of 4 columns) */
    dvr_fdct_8v4(&v[0], &v[2], &v[4], &v[6], &v[8], &v[10], &v[12], &v[14]);
    dvr_fdct_8v4(&v[1], &v[3], &v[5], &v[7], &v[9], &v[11], &v[13], &v[15]);
    /* In-register 8x8 transpose via four 4x4 transposes */
    dvr_v4s32 tl0, tl1, tl2, tl3, tr0, tr1, tr2, tr3;
    dvr_v4s32 bl0, bl1, bl2, bl3, br0, br1, br2, br3;
    dvr_tr4x4(v[0], v[2], v[4], v[6], &tl0, &tl1, &tl2, &tl3);
    dvr_tr4x4(v[1], v[3], v[5], v[7], &tr0, &tr1, &tr2, &tr3);
    dvr_tr4x4(v[8], v[10], v[12], v[14], &bl0, &bl1, &bl2, &bl3);
    dvr_tr4x4(v[9], v[11], v[13], v[15], &br0, &br1, &br2, &br3);
    /* Pass 2: 8 rows (now columns of the transposed matrix!) */
    dvr_fdct_8v4(&tl0, &tl1, &tl2, &tl3, &tr0, &tr1, &tr2, &tr3);
    dvr_fdct_8v4(&bl0, &bl1, &bl2, &bl3, &br0, &br1, &br2, &br3);
    /* Transpose back to row-major for standard zigzag */
    dvr_tr4x4(tl0, tl1, tl2, tl3, &v[0], &v[2], &v[4], &v[6]);
    dvr_tr4x4(bl0, bl1, bl2, bl3, &v[1], &v[3], &v[5], &v[7]);
    dvr_tr4x4(tr0, tr1, tr2, tr3, &v[8], &v[10], &v[12], &v[14]);
    dvr_tr4x4(br0, br1, br2, br3, &v[9], &v[11], &v[13], &v[15]);
}

static void dvr_encode_block(dvr_bw_t *w, dvr_s32 blk[64], dvr_s32 *prev_dc,
                             const dvr_s32 qinv[64],
                             const dvr_huff_t *dc_h, const dvr_huff_t *ac_h)
{
    dvr_fdct_2d(blk);

    /* Vectorized symmetric quantization in-place (16 SIMD ops instead of 64 branches!) */
    dvr_v4s32 *bv = (dvr_v4s32 *)blk;
    const dvr_v4s32 *qv = (const dvr_v4s32 *)qinv;
    for (int i = 0; i < 16; i++) {
        dvr_v4s32 x = bv[i];
        dvr_v4s32 neg = x >> 31;                   /* -1 if negative, 0 if >= 0 */
        dvr_v4s32 ax = (x ^ neg) - neg;            /* |x| */
        dvr_v4s32 qx = (ax * qv[i] + 16384) >> 15;
        bv[i] = (qx ^ neg) - neg;                  /* restore sign */
    }

    /* DC coefficient */
    dvr_s32 dc0 = blk[0];
    dvr_s32 diff = dc0 - *prev_dc;
    *prev_dc = dc0;
    dvr_u32 bits = 0;
    int cat = dvr_cat_bits(diff, &bits);
    if (cat > 11) cat = 11;
    dvr_put_bits(w, dc_h->code[cat], dc_h->len[cat]);
    if (cat > 0) dvr_put_bits(w, bits, cat);

    /* AC coefficients (direct zigzag lookup, single pass without zz[] copy!) */
    int last = 63;
    while (last > 0 && blk[DVR_ZIGZAG[last]] == 0) last--;
    if (last == 0) {
        dvr_put_bits(w, ac_h->code[0x00], ac_h->len[0x00]); /* EOB */
        return;
    }
    int zrun = 0;
    for (int i = 1; i <= last; i++) {
        dvr_s32 v = blk[DVR_ZIGZAG[i]];
        if (v == 0) {
            zrun++;
            continue;
        }
        while (zrun >= 16) {
            dvr_put_bits(w, ac_h->code[0xf0], ac_h->len[0xf0]); /* ZRL */
            zrun -= 16;
        }
        cat = dvr_cat_bits(v, &bits);
        if (cat > 10) cat = 10;
        dvr_u8 sym = (dvr_u8)((zrun << 4) | cat);
        dvr_put_bits(w, ac_h->code[sym], ac_h->len[sym]);
        dvr_put_bits(w, bits, cat);
        zrun = 0;
    }
    if (last < 63) {
        dvr_put_bits(w, ac_h->code[0x00], ac_h->len[0x00]); /* EOB */
    }
}

/* Fast-path emitter for a solid-black block (e.g., 4:3 pillarbox bars): DC = target_dc, all AC = 0 */
static inline void dvr_encode_dc_only(dvr_bw_t *w, dvr_s32 dc0, dvr_s32 *prev_dc,
                                      const dvr_huff_t *dc_h, const dvr_huff_t *ac_h)
{
    dvr_s32 diff = dc0 - *prev_dc;
    *prev_dc = dc0;
    dvr_u32 bits = 0;
    int cat = dvr_cat_bits(diff, &bits);
    if (cat > 11) cat = 11;
    dvr_put_bits(w, dc_h->code[cat], dc_h->len[cat]);
    if (cat > 0) dvr_put_bits(w, bits, cat);
    dvr_put_bits(w, ac_h->code[0x00], ac_h->len[0x00]); /* EOB */
}

static void dvr_write_dht(dvr_bw_t *w, dvr_u8 tc_th, const dvr_u8 bits[16],
                          const dvr_u8 *vals, int nvals)
{
    dvr_put_u16be(w, 0xffc4u);
    dvr_put_u16be(w, (dvr_u16)(2 + 1 + 16 + nvals));
    dvr_put_byte(w, tc_th);
    for (int i = 0; i < 16; i++) dvr_put_byte(w, bits[i]);
    for (int i = 0; i < nvals; i++) dvr_put_byte(w, vals[i]);
}

/* Encode 640x360 ARGB8888 framebuffer into a complete baseline YCbCr 4:2:0 JPEG.
 * Returns JPEG byte size (0 on failure). */
static dvr_u32 dvr_encode_jpeg_argb(const dvr_u32 *argb, dvr_u32 width, dvr_u32 height,
                                    dvr_u8 *out, dvr_u32 out_cap)
{
    dvr_tables_init();
    dvr_bw_t w = { out, out_cap, 0u, 0u, 0 };

    /* SOI + APP0 JFIF */
    dvr_put_u16be(&w, 0xffd8u);
    dvr_put_u16be(&w, 0xffe0u);
    dvr_put_u16be(&w, 16u);
    dvr_put_byte(&w, 'J'); dvr_put_byte(&w, 'F'); dvr_put_byte(&w, 'I');
    dvr_put_byte(&w, 'F'); dvr_put_byte(&w, 0u);
    dvr_put_byte(&w, 1u);  dvr_put_byte(&w, 1u);
    dvr_put_byte(&w, 0u);
    dvr_put_u16be(&w, 1u); dvr_put_u16be(&w, 1u);
    dvr_put_byte(&w, 0u);  dvr_put_byte(&w, 0u);

    /* DQT (table 0 = Y, table 1 = C, zigzag order) */
    dvr_put_u16be(&w, 0xffdbu);
    dvr_put_u16be(&w, 2u + 65u + 65u);
    dvr_put_byte(&w, 0u);
    for (int i = 0; i < 64; i++) dvr_put_byte(&w, DVR_QT_Y[DVR_ZIGZAG[i]]);
    dvr_put_byte(&w, 1u);
    for (int i = 0; i < 64; i++) dvr_put_byte(&w, DVR_QT_C[DVR_ZIGZAG[i]]);

    /* SOF0 (Baseline DCT, 8-bit, 3 components, YCbCr 4:2:0) */
    dvr_put_u16be(&w, 0xffc0u);
    dvr_put_u16be(&w, 17u);
    dvr_put_byte(&w, 8u);
    dvr_put_u16be(&w, (dvr_u16)height);
    dvr_put_u16be(&w, (dvr_u16)width);
    dvr_put_byte(&w, 3u);
    dvr_put_byte(&w, 1u); dvr_put_byte(&w, 0x22u); dvr_put_byte(&w, 0u); /* Y: 2x2 */
    dvr_put_byte(&w, 2u); dvr_put_byte(&w, 0x11u); dvr_put_byte(&w, 1u); /* Cb: 1x1 */
    dvr_put_byte(&w, 3u); dvr_put_byte(&w, 0x11u); dvr_put_byte(&w, 1u); /* Cr: 1x1 */

    /* DHT */
    dvr_write_dht(&w, 0x00u, DVR_DC_Y_BITS, DVR_DC_Y_VALS, 12);
    dvr_write_dht(&w, 0x10u, DVR_AC_Y_BITS, DVR_AC_Y_VALS, 162);
    dvr_write_dht(&w, 0x01u, DVR_DC_C_BITS, DVR_DC_C_VALS, 12);
    dvr_write_dht(&w, 0x11u, DVR_AC_C_BITS, DVR_AC_C_VALS, 162);

    /* SOS */
    dvr_put_u16be(&w, 0xffdau);
    dvr_put_u16be(&w, 12u);
    dvr_put_byte(&w, 3u);
    dvr_put_byte(&w, 1u); dvr_put_byte(&w, 0x00u);
    dvr_put_byte(&w, 2u); dvr_put_byte(&w, 0x11u);
    dvr_put_byte(&w, 3u); dvr_put_byte(&w, 0x11u);
    dvr_put_byte(&w, 0u); dvr_put_byte(&w, 63u); dvr_put_byte(&w, 0u);

    /* 16x16 MCUs (Y0, Y1, Y2, Y3, Cb, Cr) */
    dvr_s32 dc_y = 0, dc_cb = 0, dc_cr = 0;
    dvr_s32 yb[4][64] __attribute__((aligned(16)));
    dvr_s32 cb[64]    __attribute__((aligned(16)));
    dvr_s32 cr[64]    __attribute__((aligned(16)));
    /* Quantized DC value of a pure black 8x8 block (all pixels Y=-128 -> FDCT[0]=-8192) */
    const dvr_s32 blk_y_dc = -((8192 * g_dvr_tbl.qinv_y[0] + 16384) >> 15);

    for (dvr_u32 my = 0; my < height; my += 16u) {
        const int full_h = (my + 16u <= height);
        for (dvr_u32 mx = 0; mx < width; mx += 16u) {
            /* Fast skip for solid-black MCUs (4:3 pillarbox bars = 25% of every frame!) */
            if (full_h && mx + 16u <= width) {
                dvr_u32 or_rgb = 0u;
                for (dvr_u32 dy = 0; dy < 16u; dy++) {
                    const dvr_u32 *row = argb + (my + dy) * width + mx;
                    for (dvr_u32 dx = 0; dx < 16u; dx++) or_rgb |= row[dx];
                    if (or_rgb & 0x00ffffffu) break;
                }
                if ((or_rgb & 0x00ffffffu) == 0u) {
                    for (int b = 0; b < 4; b++)
                        dvr_encode_dc_only(&w, blk_y_dc, &dc_y, &g_dvr_tbl.dc_y, &g_dvr_tbl.ac_y);
                    dvr_encode_dc_only(&w, 0, &dc_cb, &g_dvr_tbl.dc_c, &g_dvr_tbl.ac_c);
                    dvr_encode_dc_only(&w, 0, &dc_cr, &g_dvr_tbl.dc_c, &g_dvr_tbl.ac_c);
                    continue;
                }
            }
            /* 2x2 quad RGB -> YCbCr 4:2:0: 4x fewer chroma multiplies, zero cb/cr clear+shift loops */
            for (dvr_u32 dy = 0; dy < 16u; dy += 2u) {
                dvr_u32 py0 = my + dy;
                dvr_u32 py1 = py0 + 1u;
                if (py0 >= height) py0 = height - 1u;
                if (py1 >= height) py1 = height - 1u;
                const dvr_u32 *r0 = argb + py0 * width;
                const dvr_u32 *r1 = argb + py1 * width;
                dvr_u32 by_row = (dy >= 8u) ? 2u : 0u;
                dvr_u32 sy0 = (dy & 7u) * 8u;
                dvr_u32 sy1 = sy0 + 8u;
                dvr_u32 cy_row = (dy >> 1) * 8u;
                for (dvr_u32 dx = 0; dx < 16u; dx += 2u) {
                    dvr_u32 px0 = mx + dx;
                    dvr_u32 px1 = px0 + 1u;
                    if (px0 >= width) px0 = width - 1u;
                    if (px1 >= width) px1 = width - 1u;
                    dvr_u32 p00 = r0[px0], p01 = r0[px1];
                    dvr_u32 p10 = r1[px0], p11 = r1[px1];
                    dvr_s32 r00 = (dvr_s32)((p00 >> 16) & 0xffu), g00 = (dvr_s32)((p00 >> 8) & 0xffu), b00 = (dvr_s32)(p00 & 0xffu);
                    dvr_s32 r01 = (dvr_s32)((p01 >> 16) & 0xffu), g01 = (dvr_s32)((p01 >> 8) & 0xffu), b01 = (dvr_s32)(p01 & 0xffu);
                    dvr_s32 r10 = (dvr_s32)((p10 >> 16) & 0xffu), g10 = (dvr_s32)((p10 >> 8) & 0xffu), b10 = (dvr_s32)(p10 & 0xffu);
                    dvr_s32 r11 = (dvr_s32)((p11 >> 16) & 0xffu), g11 = (dvr_s32)((p11 >> 8) & 0xffu), b11 = (dvr_s32)(p11 & 0xffu);
                    dvr_u32 bi = by_row + ((dx >= 8u) ? 1u : 0u);
                    dvr_u32 sx = dx & 7u;
                    yb[bi][sy0 + sx]      = ((77 * r00 + 150 * g00 + 29 * b00 + 128) >> 8) - 128;
                    yb[bi][sy0 + sx + 1u] = ((77 * r01 + 150 * g01 + 29 * b01 + 128) >> 8) - 128;
                    yb[bi][sy1 + sx]      = ((77 * r10 + 150 * g10 + 29 * b10 + 128) >> 8) - 128;
                    yb[bi][sy1 + sx + 1u] = ((77 * r11 + 150 * g11 + 29 * b11 + 128) >> 8) - 128;
                    dvr_s32 sr = r00 + r01 + r10 + r11;
                    dvr_s32 sg = g00 + g01 + g10 + g11;
                    dvr_s32 sb = b00 + b01 + b10 + b11;
                    dvr_u32 ci = cy_row + (dx >> 1);
                    cb[ci] = (-43 * sr - 85 * sg + 128 * sb + 512) >> 10;
                    cr[ci] = (128 * sr - 107 * sg - 21 * sb + 512) >> 10;
                }
            }
            for (int b = 0; b < 4; b++) {
                dvr_encode_block(&w, yb[b], &dc_y, g_dvr_tbl.qinv_y, &g_dvr_tbl.dc_y, &g_dvr_tbl.ac_y);
            }
            dvr_encode_block(&w, cb, &dc_cb, g_dvr_tbl.qinv_c, &g_dvr_tbl.dc_c, &g_dvr_tbl.ac_c);
            dvr_encode_block(&w, cr, &dc_cr, g_dvr_tbl.qinv_c, &g_dvr_tbl.dc_c, &g_dvr_tbl.ac_c);
        }
    }

    dvr_flush_bits(&w);
    dvr_put_u16be(&w, 0xffd9u); /* EOI */
    return (w.pos < w.cap) ? w.pos : 0u;
}

/* ---- Standard 240-byte RIFF/AVI 1.0 Header Builder --------------------- */

#define DVR_AVI_HDR_SIZE 240u

static inline void dvr_le32(dvr_u8 *p, dvr_u32 v)
{
    p[0] = (dvr_u8)(v & 0xffu);
    p[1] = (dvr_u8)((v >> 8) & 0xffu);
    p[2] = (dvr_u8)((v >> 16) & 0xffu);
    p[3] = (dvr_u8)((v >> 24) & 0xffu);
}

static inline void dvr_le16(dvr_u8 *p, dvr_u16 v)
{
    p[0] = (dvr_u8)(v & 0xffu);
    p[1] = (dvr_u8)((v >> 8) & 0xffu);
}

static inline void dvr_fourcc(dvr_u8 *p, char a, char b, char c, char d)
{
    p[0] = (dvr_u8)a; p[1] = (dvr_u8)b; p[2] = (dvr_u8)c; p[3] = (dvr_u8)d;
}

static void dvr_build_avi_header(dvr_u8 hdr[DVR_AVI_HDR_SIZE],
                                 dvr_u32 w, dvr_u32 h, dvr_u32 fps,
                                 dvr_u32 total_frames, dvr_u32 movi_data_bytes,
                                 dvr_u32 idx1_total_bytes)
{
    for (dvr_u32 i = 0; i < DVR_AVI_HDR_SIZE; i++) hdr[i] = 0;
    if (fps < 1u) fps = 30u;
    if (fps > 120u) fps = 60u;
    dvr_u32 us_per_frame = 1000000u / fps;
    dvr_u32 movi_list_size = 4u + movi_data_bytes;
    dvr_u32 riff_size = (DVR_AVI_HDR_SIZE - 8u) + movi_data_bytes + idx1_total_bytes;

    /* 0..11: RIFF <size> AVI  */
    dvr_fourcc(hdr + 0, 'R','I','F','F');
    dvr_le32(hdr + 4, riff_size);
    dvr_fourcc(hdr + 8, 'A','V','I',' ');

    /* 12..23: LIST 204 hdrl */
    dvr_fourcc(hdr + 12, 'L','I','S','T');
    dvr_le32(hdr + 16, 204u);
    dvr_fourcc(hdr + 20, 'h','d','r','l');

    /* 24..87: avih (56 bytes payload) */
    dvr_fourcc(hdr + 24, 'a','v','i','h');
    dvr_le32(hdr + 28, 56u);
    dvr_le32(hdr + 32, us_per_frame);       /* dwMicroSecPerFrame */
    dvr_le32(hdr + 36, 2000000u);           /* dwMaxBytesPerSec */
    dvr_le32(hdr + 40, 0u);                 /* dwPaddingGranularity */
    dvr_le32(hdr + 44, idx1_total_bytes ? 0x10u : 0u); /* AVIF_HASINDEX */
    dvr_le32(hdr + 48, total_frames);       /* dwTotalFrames */
    dvr_le32(hdr + 52, 0u);                 /* dwInitialFrames */
    dvr_le32(hdr + 56, 1u);                 /* dwStreams */
    dvr_le32(hdr + 60, DVR_JPEG_CAP);       /* dwSuggestedBufferSize */
    dvr_le32(hdr + 64, w);                  /* dwWidth */
    dvr_le32(hdr + 68, h);                  /* dwHeight */

    /* 88..99: LIST 128 strl */
    dvr_fourcc(hdr + 88, 'L','I','S','T');
    dvr_le32(hdr + 92, 128u);
    dvr_fourcc(hdr + 96, 's','t','r','l');

    /* 100..163: strh (56 bytes payload) */
    dvr_fourcc(hdr + 100, 's','t','r','h');
    dvr_le32(hdr + 104, 56u);
    dvr_fourcc(hdr + 108, 'v','i','d','s'); /* fccType */
    dvr_fourcc(hdr + 112, 'M','J','P','G'); /* fccHandler */
    dvr_le32(hdr + 116, 0u);                /* dwFlags */
    dvr_le32(hdr + 120, 0u);                /* wPriority/wLanguage */
    dvr_le32(hdr + 124, 0u);                /* dwInitialFrames */
    dvr_le32(hdr + 128, 1u);                /* dwScale */
    dvr_le32(hdr + 132, fps);               /* dwRate */
    dvr_le32(hdr + 136, 0u);                /* dwStart */
    dvr_le32(hdr + 140, total_frames);      /* dwLength */
    dvr_le32(hdr + 144, DVR_JPEG_CAP);      /* dwSuggestedBufferSize */
    dvr_le32(hdr + 148, 0xffffffffu);       /* dwQuality */
    dvr_le32(hdr + 152, 0u);                /* dwSampleSize */
    dvr_le16(hdr + 156, 0u);                /* rcFrame.left */
    dvr_le16(hdr + 158, 0u);                /* rcFrame.top */
    dvr_le16(hdr + 160, (dvr_u16)w);        /* rcFrame.right */
    dvr_le16(hdr + 162, (dvr_u16)h);        /* rcFrame.bottom */

    /* 164..211: strf BITMAPINFOHEADER (40 bytes payload) */
    dvr_fourcc(hdr + 164, 's','t','r','f');
    dvr_le32(hdr + 168, 40u);
    dvr_le32(hdr + 172, 40u);               /* biSize */
    dvr_le32(hdr + 176, w);                 /* biWidth */
    dvr_le32(hdr + 180, h);                 /* biHeight */
    dvr_le16(hdr + 184, 1u);                /* biPlanes */
    dvr_le16(hdr + 186, 24u);               /* biBitCount */
    dvr_fourcc(hdr + 188, 'M','J','P','G'); /* biCompression */
    dvr_le32(hdr + 192, w * h * 3u);        /* biSizeImage */

    /* 212..227: JUNK (8 bytes payload -> aligns movi cleanly) */
    dvr_fourcc(hdr + 212, 'J','U','N','K');
    dvr_le32(hdr + 216, 8u);
    dvr_fourcc(hdr + 220, 'A','n','a','l');
    dvr_fourcc(hdr + 224, 'G','3','N',' ');

    /* 228..239: LIST <movi_list_size> movi */
    dvr_fourcc(hdr + 228, 'L','I','S','T');
    dvr_le32(hdr + 232, movi_list_size);
    dvr_fourcc(hdr + 236, 'm','o','v','i');
}

typedef struct {
    dvr_u32 offset; /* relative to 'movi' (starts at 4) */
    dvr_u32 size;
} dvr_idx_entry_t;

#endif /* AG3N_DVR_MJPEG_H */
