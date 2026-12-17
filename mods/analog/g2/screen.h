// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../view/fm_cvbs_demod.h"

/* A null field clears the picture without acquiring a new display plane. */
int screen_show(const fm_cvbs_demod_t *field);
int screen_close(int status);
