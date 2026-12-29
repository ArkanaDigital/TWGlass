// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../n3/analog-n3/sdr/n3_iq_fm.h"
#include "../n3/analog-n3/sdr/cvbs/cvbs_int.h"
#include <assert.h>
#include <stdio.h>

static n3_iq_fm_t radio;
static cvbs_t picture;
static uint8_t samples[1 << 22];

int main(int argc, char **argv)
{
    assert(argc == 2);
    const int pal = argv[1][0] == 'P';
    cvbs_init(&picture, &(cvbs_cfg_t){.fs = 15360000, .std = CVBS_AUTO});
    int8_t iq[2*2016];
    unsigned at = 0, fields = 0;
    for (;;) {
        const unsigned n = (unsigned)fread(iq, 2, 2016, stdin);
        if (!n) break;
        assert(at + n <= sizeof samples);
        assert(!n3_iq_fm_process(&radio, iq, n, 1, (int8_t *)samples + at));
        at += n;
        const cvbs_view_t v = { .buf = samples, .mask = sizeof samples - 1, .wr = at };
        cvbs_out_t o;
        cvbs_step(&picture, &v, &o);
        if (!o.field_done || !o.locked) continue;
        int rows, parity;
        const uint32_t *p = cvbs_field(&picture, &rows, &parity);
        assert(cvbs_stats(&picture)->std == (pal ? CVBS_PAL : CVBS_NTSC));
        assert(rows == (pal ? 288 : 240));
        const int mid = rows / 2 * CVBS_W;
        assert((p[mid + 120] & 255) > (p[mid + 480] & 255) + 100);
        fields++;
    }
    assert(fields >= 6);
    return 0;
}
