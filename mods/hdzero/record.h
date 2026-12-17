// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_RECORD_H
#define HDZ_RECORD_H

/* The preload worker owns the recorder. Only this flag crosses to the UI. */
void hdz_record_init(const char *run, int indicator);
void hdz_record_step(int viewing);
int hdz_record_visible(void);

#endif
