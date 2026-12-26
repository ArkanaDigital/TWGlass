/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Corrections to DJI's bluetoothd (BlueZ 5.37), most of them as BlueZ made them later. bt_stack.c runs a corrected copy
 * of the goggles' own file from RAM; the one on /system is not touched. What each is for: README.md. */
#ifndef MUSIC_BT_FIX_H
#define MUSIC_BT_FIX_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const struct { size_t at; uint32_t was, is; } BT_FIX[] = {
    /* formats: caps_to_list() keeps a pointer into the receive buffer instead of to its copy, and drops an answer's last
     * entry (">=" where ">" is right). Headphones with more than one format, as most, could not be used. */
    { 0x4cc04, 0x54000442, 0x54000448 },        /* b.hs -> b.hi */
    { 0x4cc6c, 0xf90002b7, 0xf90002b8 },        /* str x23, [x21] -> str x24, [x21] */
    /* listener: a2dp_unregister_sep() closes it with the last endpoint, but DJI's kernel does not free its address
     * (bt_stack.c): the next player was refused, and bluetoothd crashed */
    { 0x519b0, 0x36000120, 0x14000009 },        /* tbz w0, #0, end -> b end */
    /* volume: the headset's own, for headsets that are no player (most; AirPods start at 0). Volume is always there,
     * 0xffff until the headset told one, */
    { 0x44244, 0x1a9f27e0, 0x52800020 },        /* volume_exists(): cset w0, lo -> mov w0, #1 */
    { 0x441f4, 0x790016e1, 0xd503201f },        /* set_volume(): what is asked for is not yet what it is */
    /* its answer to ours goes to the transport, not to a player registered here, */
    { 0x55a24, 0xb4000148, 0xd503201f },        /* avrcp_handle_set_volume(): cbz x8, end -> nop */
    { 0x55a30, 0xa9450909, 0xd503201f },        /* ldp x9, x2, [x8, #0x50] -> nop */
    { 0x55a38, 0xf9402928, 0xd503201f },        /* ldr x8, [x9, #0x50] -> nop */
    { 0x55a3c, 0xf94008a1, 0xf94008a0 },        /* ldr x1, [x5, #0x10] -> ldr x0, [x5, #0x10] */
    { 0x55a40, 0x12001940, 0x12001941 },        /* and w0, w10, #0x7f -> and w1, w10, #0x7f */
    { 0x55a44, 0xd63f0100, 0x97ffb53d },        /* blr x8 -> bl media_transport_update_device_volume */
    /* and so does a change made on the headset */
    { 0x593dc, 0xf9400e68, 0x14000005 },        /* avrcp_handle_event(): past the player */
    { 0x593f4, 0xf9402928, 0xd503201f },
    { 0x593f8, 0xf9400a61, 0xf9400a60 },
    { 0x593fc, 0x12001940, 0x12001941 },
    { 0x59400, 0xd63f0100, 0x97ffa6ce },
    /* for which every headset is asked what it tells, and then for the volume alone */
    { 0x564e0, 0x36001188, 0x360000a8 },        /* state_changed(): no player: skip its creation, not the question */
    { 0x58f18, 0x5283a4da, 0x5280001a },        /* avrcp_get_capabilities_resp(): mov w26, #0x1d26 -> #0 */
    { 0x58fc8, 0xb4fff6e8, 0x17ffffb7 },        /* cbz x8, end -> b end */
    { 0x590a4, 0xb5fff948, 0xd503201f },        /* cbnz x8, ... -> nop */
};

/* 0 and all changed, or -1 and nothing changed: another firmware's file */
static inline int bt_fix(uint8_t *elf, size_t n) {
    for (size_t i = 0; i < sizeof BT_FIX / sizeof *BT_FIX; i++)
        if (BT_FIX[i].at + 4 > n || memcmp(elf + BT_FIX[i].at, &BT_FIX[i].was, 4)) return -1;
    for (size_t i = 0; i < sizeof BT_FIX / sizeof *BT_FIX; i++) memcpy(elf + BT_FIX[i].at, &BT_FIX[i].is, 4);
    return 0;
}
#endif
