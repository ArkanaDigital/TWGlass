// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef N3_FOUR_H
#define N3_FOUR_H
/* The daemon is the sole owner. The sink runs on the receiver thread, with
 * borrowed FM samples. Close joins the reader even after a failed start. */
typedef void (*n3_four_sink)(const unsigned char *, unsigned, unsigned peak, int gain, unsigned long long arrival_us);
int n3_four_open(unsigned mhz, int wide, n3_four_sink sink);
int n3_four_retune(unsigned mhz, int wide);
int n3_four_poll(void); /* 0 waiting for evidence, 1 streaming, -1 leave this backend */
unsigned n3_four_mask(void);
unsigned n3_four_gaps(void);
int n3_four_close(void);
#endif
