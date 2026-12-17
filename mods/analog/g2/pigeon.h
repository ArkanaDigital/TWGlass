// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <sys/types.h>

/* One active OpenDJI Pigeon FM-S8 stream. A successful read borrows the
 * samples until the next read or close. Zero means no data, -1 an error. */
int pigeon_open(const char *path);
ssize_t pigeon_read(const int8_t **samples, int timeout_ms);
void pigeon_close(void);
