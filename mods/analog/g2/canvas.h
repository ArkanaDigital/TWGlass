// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../view/fm_cvbs_demod.h"

/* Returns the pinned IPC directory, valid until canvas_close(). */
int canvas_open(unsigned mhz);
void canvas_publish(const fm_cvbs_demod_t *field); /* NULL clears the display */
void canvas_close(void);
