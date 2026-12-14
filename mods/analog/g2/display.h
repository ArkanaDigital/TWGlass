// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../view/fm_cvbs_demod.h"

int display_open(void);
int display_quit(void);
int display_field(const fm_cvbs_demod_t *field);
void display_clear(void);
void display_close(void);
