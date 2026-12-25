// The N3 daemon's HDZero session with a simulated radio and decoder (mods/analog/test/n3-radio.c).
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { n3HDZeroSources } from "../../../host/cli/src/hdzero.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { hostC } from "../../../host/testing.ts";
import { buildWithRadio, hdzeroFlags } from "../../analog/test/n3-radio.ts";

// n3-search.test.ts has the real one. Here the radio says what it would hear.
const SEARCH = `#include "radio_iqp.h"
#define HDZ_CAMERA 0.2f
typedef struct { unsigned packets; } hdz_probe_t;
extern float radio_score(void), radio_tilt(void);
static inline void hdz_probe_packet(hdz_probe_t *p, const unsigned char *packet) { (void)packet; p->packets++; }
static inline float hdz_probe_score(const hdz_probe_t *p) { return p->packets == 56 ? radio_score() : 0; }
static inline float hdz_probe_tilt(const hdz_probe_t *p) { return p->packets == 56 ? radio_tilt() : 1; }
`;

const CASES = {
  bench: "the USB bench ends after its time",
  ends: "a decoder that the kernel ends again and again is replaced within 0.1 s",
  hangs: "a decoder that stops reading is replaced",
  never: "without a decoder that runs the session ends",
  menu: "the menu's channel and search find the camera's own channel and save it",
  cancel: "leaving during a search keeps the channel",
  nothing: "a search without a camera returns to the channel",
  skipped: "a channel that the radio does not tune to ends neither the session nor a search",
  busy: "no samples are lost while the daemon is kept waiting",
  slow: "a radio that starts at half the rate is set again",
  narrow: "one that stays there ends the session",
  broken: "one that cannot be set up ends it too",
  deaf: "a gain that could not be read at the start is read later",
  stuck: "a radio that was not given back does not stop the next session",
  near: "the gain follows a camera beside the goggles and one that leaves",
};

hostC.describe("N3 HDZero session", () => {
  let dir: string, bin: string;
  hostC.before(async () => {
    dir = tmpDir("tg-n3-session-");
    await n3HDZeroSources(fileURLToPath(new URL("..", import.meta.url)), dir);
    writeFileSync(join(dir, "search.h"), SEARCH);
    bin = buildWithRadio(dir, "mods/hdzero/test/n3-session.c", [...hdzeroFlags(dir), "-I", join(dir, "hdzero/view"),
      "-I", "device/lib/ui", "-I", "mods/analog"]);
  });
  for (const [name, title] of Object.entries(CASES)) hostC.test(title, t => {
    const r = spawnSync(bin, [dir, name], { encoding: "utf8", timeout: 20_000 });
    assert.equal(r.status, 0, r.stdout.slice(-3000) + r.stderr);
    t.diagnostic(r.stdout.slice(r.stdout.indexOf("session, ms")).trim().replaceAll("\n", ", "));
  });
});
