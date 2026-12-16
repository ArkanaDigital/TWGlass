// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <stdint.h>

int panel_present(const uint8_t *nv12, unsigned rows, int live);
int panel_finish(int status, int live);
