// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "hdz_mode.h"
#include "radio.h"

/* The radio's samples arrive centred on the channel (measured on L4, 2026-12-24). Its +500 kHz shift moves them off
 * and puts the leak of its own carrier, which the resampler removes at 0 Hz, on data carriers.
 * Search, probe and live view must agree, or the radio restarts its receiver in between. */
#define HDZ_CPU_FLAGS(flags) ((flags) & ~IQP_F_NCO_500K)

/* Live pictures. Diversity combines four antennas into 6 bits of I and Q at 27 MS/s: 4 bits alone cost an EVM of -19 to
 * -15 dB, seen as speckles at any signal strength. One antenna gets 4 bits at 30.72 MS/s: on firmware 01.00.1600 the
 * radio's own 27 MS/s never starts, and its second core alone loses 23 % of the samples (2026-12-24).
 * Narrow keeps the radio's 20 MHz filters, which hold off the neighbouring channels. */
static inline uint32_t hdz_live_flags(hdz_band_t band, int diversity) {
    const uint32_t flags = diversity ? RADIO_FLAGS_HDZ27_CP | IQP_F_FOUR | IQP_F_ANT_SLOW : RADIO_FLAGS_HDZ30;
    return HDZ_CPU_FLAGS(flags) & (band == HDZ_BAND_NARROW ? ~IQP_F_WIDE_RF : ~0u);
}
