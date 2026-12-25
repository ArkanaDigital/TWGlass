/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* What AirPods, and Beats with the same chip, tell of their charge on a channel of their own, to any device they are
 * paired with. The messages are described by the LibrePods project:
 * https://github.com/librepods-org/librepods/blob/main/docs/AAP%20Definitions.md */
#ifndef MUSIC_AIRPODS_H
#define MUSIC_AIRPODS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define AIRPODS_UUID "74ec2172-0bad-4d01-8f77-997b2be0722a"    /* in the list of services of those that have it */
#define AIRPODS_PSM 0x1001

static const uint8_t AIRPODS_HELLO[] = { 0, 0, 4, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
/* to be told of everything: with the mask ff ff fe ff AirPods Pro left the charge out */
static const uint8_t AIRPODS_TELL[] = { 4, 0, 4, 0, 0x0f, 0, 0xff, 0xff, 0xff, 0xff };

enum { CHARGE_LEFT, CHARGE_RIGHT, CHARGE_CASE, CHARGES };

/* 1 when the message was about the charge: percent of each part, 0 for one that is not there */
static inline int airpods_charge(const uint8_t *m, size_t n, int percent[CHARGES]) {
    static const uint8_t head[] = { 4, 0, 4, 0, 4, 0 };
    if (n < 7 || memcmp(m, head, sizeof head) || n < 7 + 5 * (size_t)m[6]) return 0;
    for (const uint8_t *p = m + 7; p < m + 7 + 5 * m[6]; p += 5) {     /* part, 1, percent, state, 1 */
        const int v = p[3] == 4 || p[2] > 100 ? 0 : p[2];
        if (p[0] == 4 || p[0] == 1) percent[CHARGE_LEFT] = v;           /* 1: headphones, in one piece */
        if (p[0] == 2 || p[0] == 1) percent[CHARGE_RIGHT] = v;
        if (p[0] == 8) percent[CHARGE_CASE] = v;
    }
    return 1;
}
#endif
