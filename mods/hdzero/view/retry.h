// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>

typedef enum { HDZ_STAY, HDZ_RESTART, HDZ_ALTERNATE } hdz_retry;

/* A picture may reach the screen after the most recent lock sample, even
 * after the caller sampled its clock. Give either a full three seconds. */
static inline hdz_retry hdz_retry_after_loss(int automatic, uint64_t now,
                                             uint64_t last_lock, uint64_t last_picture) {
    uint64_t last = last_lock > last_picture ? last_lock : last_picture;
    if (now < last || now - last < 3000000u) return HDZ_STAY;
    return automatic ? HDZ_ALTERNATE : HDZ_RESTART;
}
