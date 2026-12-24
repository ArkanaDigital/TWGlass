// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "radio.h"

/* The radio's LO sits 500 kHz above the channel and leaks into the samples. Left unshifted, the leak is at 0 Hz,
 * where the CPU receiver's resampler removes it. The radio's +500 kHz shift would put it on data carriers.
 * Search, probe and live view must agree, or the radio restarts its receiver in between. */
#define HDZ_CPU_FLAGS(flags) ((flags) & ~IQP_F_NCO_500K)
