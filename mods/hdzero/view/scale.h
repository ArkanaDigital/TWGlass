// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_SCALE_H
#define HDZ_SCALE_H

#include <stdint.h>

enum { HDZ_SHAPE_43, HDZ_SHAPE_169, HDZ_SHAPE_2X };

void hdz_dimensions(int sw, int sh, int shape, int *dw, int *dh);

/* Separate NV12 frames. Strides are in bytes, shared by the two planes of each frame.
 * Use the decoder's source dimensions and hdz_dimensions() for the destination.
 * Writes one of `parts` bands of lines, so that two threads can share a frame. */
void hdz_scale_nv12(const uint8_t *sy, const uint8_t *suv, int ss, int sw, int sh,
                    uint8_t *dy, uint8_t *duv, int ds, int dw, int dh, int part, int parts);

#endif
