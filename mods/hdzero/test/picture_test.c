// SPDX-License-Identifier: AGPL-3.0-or-later
#include <assert.h>
#include "../view/picture.h"

int main(void)
{
    picture_queue_t q = {0};
    uint64_t replaced = 0;
    unsigned frames[PIC_SLOTS] = {0};
    assert(!q.pending);
    frames[picture_offer(&q, &replaced)] = 1;
    assert(q.pending);
    unsigned active = picture_take(&q);
    assert(frames[active] == 1 && !q.pending && !replaced);
    for (unsigned i = 2; i <= 100; i++) {
        frames[picture_offer(&q, &replaced)] = i;
        assert(q.pending && frames[active] == 1 && replaced == i - 2);
    }
    active = picture_take(&q);
    assert(frames[active] == 100 && !q.pending && replaced == 98);
    frames[picture_offer(&q, &replaced)] = 101;
    assert(frames[active] == 100 && frames[picture_take(&q)] == 101 && replaced == 98);
    assert(!picture_live(1, 100, 0, 50));
    assert(!picture_live(0, 100, 90, 50));
    assert(!picture_live(1, 100, 50, 50));
    assert(picture_live(1, 100, 51, 50));
    assert(picture_live(1, 100, 101, 50));
    return 0;
}
