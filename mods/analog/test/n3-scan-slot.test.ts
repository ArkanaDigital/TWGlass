// The N3 daemon's change between 10 and 20 MHz: with a link that breaks at every command in turn, with a radio that
// never changes and with an unknown radio program.
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";

const { test } = hostC;

const RADIO = `#include <assert.h>
#include <stdint.h>
typedef uint32_t u32;
struct odji_rsp { u32 len; };
enum { CMD_R32 = 2, CMD_W32 = 3 };
static int g_slot2, g_n3_0900;
static u32 pick, slot, writes;
static int cut, stuck;     /* the command that breaks the link; a search that keeps its slot */
static void sleep_ms(u32 ms) { (void)ms; }
static int s2_cmd(int fd, u32 cmd, u32 a, u32 v, u32 b, u32 c, struct odji_rsp *r, void *out, u32 n, u32 ms)
{
    (void)fd; (void)b; (void)c; (void)r; (void)n; (void)ms;
    if (cut && !--cut) return -1;
    if (cmd == CMD_W32) { assert(a == 0x73029da4u); pick = v; writes++; }
    if (!stuck) slot = pick & 1u;
    *(u32 *)out = a == 0x73029da4u ? pick : 0x1000au | slot << 8;
    return 0;
}
`;
const CHECKS = `
static void start(void) { pick = 0xbf002000u; slot = writes = 0; g_slot2 = cut = stuck = 0; }
int main(void)
{
    int done = 0;
    for (int at = 1; !done; at++) {
        start();
        cut = at;
        done = n3_scan_slot(3, 1u) == 1;
        assert(g_slot2 == (done ? 1 : at < 2 ? 0 : -1) && (!done || slot == 1u));
        cut = 0;
        assert(n3_scan_slot(3, 0u) == 1 && !g_slot2 && !slot);
    }
    start(); stuck = 1;
    assert(n3_scan_slot(3, 1u) == -1 && g_slot2 == -1);
    start(); pick = 0xf0f1fbb0u;
    assert(!n3_scan_slot(3, 1u) && !g_slot2 && !writes);
    return 0;
}
`;

test("a change of the N3's scan slot is only reported when it happened", () => {
  const daemon = readFileSync("mods/analog/n3/analog-n3/sdr/s2_sdr_daemon.c", "utf8");
  const from = daemon.indexOf("#define N3_SLOT_PICK"), to = daemon.indexOf("/* 24 KiB USB TX requests", from);
  assert.ok(from > 0 && to > from, "the daemon's slot change has moved");
  const dir = tmpDir("tg-n3-slot-"), c = join(dir, "slot.c"), exe = join(dir, "slot");
  writeFileSync(c, RADIO + daemon.slice(from, to) + CHECKS);
  execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-o", exe, c], { stdio: "inherit" });
  const r = spawnSync(exe, { encoding: "utf8" });
  assert.equal(r.status, 0, r.stderr);
});
