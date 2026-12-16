/*
 * s2_dsp_offload.h — Shared AP (Cortex-M7) <-> CEVA-X PHY DSP Offload Contract.
 * Copyright (C) 2026 TamairNV (GPL-3.0-or-later).
 *
 * Volatile RAM-only layout on Sparrow2 (DJI Goggles N3 e3t_zv300, fw 01.00.0900):
 *   - Stage-0 loader (ext SHARERAM): 0x733B7000..0x733B73FF (256 B, PDMA -> PTCM 0x29100)
 *   - Stage-1 kernel (ext SHARERAM): 0x733B7400..0x733BDFFF (up to 27 KiB staged once)
 *   - Stage-1 PTCM (DSP internal)  : 0x29100..0x3FFFF (92 KiB free above stock 0x290E0)
 *   - DSP DTCM work buffers        : 0x60000..0x70FFF (clear of live RXDFE 0x40000..0x5C200)
 *   - Control block (AP MPU R7 NC) : 0x7207F000 (DSP local 0x7F000)
 */
#ifndef S2_DSP_OFFLOAD_H
#define S2_DSP_OFFLOAD_H

#include <stdint.h>

#define DSP_CTRL_ADDR       0x7207F000u  /* AP view of DSP DTCM 0x7F000 (MPU R7 Non-Cacheable) */
#define DSP_READY_MAGIC     0x33564E54u  /* "TNV3" written by DSP kernel once alive in PTCM    */
#define DSP_STAGE0_ADDR     0x733B7000u  /* SHARERAM external-fetch Stage-0 Program-DMA loader */
#define DSP_STAGE1_ADDR     0x733B7400u  /* SHARERAM Stage-1 kernel staging buffer             */

/* L1C2 volatile 1 ms DSP-reset trampoline (N3 01.00.0900 SHARERAM) */
#define DSP_L1C_TRAMP_ADDR  0x73068080u
#define DSP_L1C_HOOK_ADDR   0x73029EBCu
#define DSP_L1C_HOOK_ORIG   0xFCFDF028u  /* bl 0x730528ba */
#define DSP_L1C_HOOK_PATCH  0xF8E0F03Eu  /* bl 0x73068080 */
#define DSP_L1C_TRIG_ADDR   0x7124FFF4u  /* AP writes DSP_STAGE0_ADDR; L1C pulses reset & clears */
#define DSP_L1C_TICK_ADDR   0x7124FFF8u  /* L1C trampoline tick counter */
#define DSP_L1C_BOOTS_ADDR  0x7124FFFCu  /* L1C DSP boot counter */

#define DSP_OP_DEMOD        1u           /* Vector DC-sub + VA.vmpyxp + MRC + 7-iter CORDIC */
#define DSP_OP_RESET_STATE  2u           /* Clear prev-sample seam state */
#define DSP_OP_HOT_RELOAD   3u           /* Jump back to 0x733B7000 to Program-DMA new kernel */

#define DSP_FLG_DUAL_MRC    (1u << 0)    /* Coherent 2-antenna MRC (P_A + P_B) */
#define DSP_FLG_ANT_B_ONLY  (1u << 1)    /* Single-antenna ANT3 (word 1) */

#define DSP_MAX_CHUNK       2048u        /* Max samples/job (fits 0x60000..0x70FFF clean DTCM) */

typedef struct {
    volatile uint32_t magic;       /* +0x00: DSP_READY_MAGIC once alive in PTCM 0x29100 */
    volatile uint32_t build_id;    /* +0x04: kernel build ID (e.g. 0x00020001)          */
    volatile uint32_t heartbeat;   /* +0x08: increments in poll_loop                    */
    volatile uint32_t req_seq;     /* +0x0C: AP increments after writing job fields     */
    volatile uint32_t done_seq;    /* +0x10: DSP writes req_seq after Data DMA OUT done */
    volatile uint32_t op;          /* +0x14: DSP_OP_*                                   */
    volatile uint32_t flags;       /* +0x18: DSP_FLG_*                                  */
    volatile uint32_t src_ext;     /* +0x1C: SHARERAM I/Q ring chunk address (8B/pair)  */
    volatile uint32_t dst_ext;     /* +0x20: LK-SRAM g_fm_field output address (1B/s)   */
    volatile uint32_t n_samps;     /* +0x24: multiple of 16, 16..DSP_MAX_CHUNK          */
    volatile uint32_t dc_a;        /* +0x28: packed [dc_q:s16, dc_i:s16] ANT2           */
    volatile uint32_t dc_b;        /* +0x2C: packed [dc_q:s16, dc_i:s16] ANT3           */
    volatile uint32_t pre_sh;      /* +0x30: 0..5 left-shift before VA.vmpyxp           */
    volatile uint32_t vps0_idx;    /* +0x34: 0..12 into [0,1,3,4,5,8,9,10,11,12,13,14,15] */
    volatile uint32_t jobs_done;   /* +0x38: completed demod jobs                       */
    volatile uint32_t last_stat;   /* +0x3C: last Data DMA OUT status word              */
} dsp_ctrl_t;

#endif /* S2_DSP_OFFLOAD_H */
