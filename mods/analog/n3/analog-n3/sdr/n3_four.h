// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef N3_FOUR_H
#define N3_FOUR_H
/* The daemon is the sole owner. The sink runs on the receiver thread, with
 * borrowed FM samples, or with NULL for n samples that were lost on the way.
 * Close joins the reader even after a failed start. */
typedef void (*n3_four_sink)(const unsigned char *, unsigned, unsigned peak, int gain, unsigned long long arrival_us);
int n3_four_open(unsigned mhz, int wide, n3_four_sink sink);
int n3_four_retune(unsigned mhz, int wide);
int n3_four_poll(void); /* 0 waiting for evidence, 1 streaming, -1 leave this backend */
const char *n3_four_error(void); /* why it left, once poll or a start says -1 */
unsigned n3_four_mask(void);
unsigned n3_four_gaps(void);
int n3_four_close(void);
#endif
