import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";
import { pattern } from "../web/decoder.ts";

hostC.test("N3 converts combined I/Q to FM-S8 across packet boundaries, precision changes and gaps", t => {
  const dir = tmpDir("tw-n3-iq-fm-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = join(dir, "iq-fm"), src = "mods/analog/test/n3-iq-fm.c", lp = "mods/analog/view/iqlp.c";
  ccSanitized(bin, src, ["-std=gnu11", "-O3", "-DCVBS_NO_NEON"], [lp]);
  const ref = execFileSync(bin);
  assert.equal(ref.length, 64 * 8192);
  if (["aarch64-linux-gnu-gcc", "qemu-aarch64"].every(tool => spawnSync(tool, ["--version"]).status === 0)) {
    execFileSync("aarch64-linux-gnu-gcc", ["-std=gnu11", "-O3", "-static", "-o", bin, src, lp]);
    assert.deepEqual(execFileSync("qemu-aarch64", [bin]), ref);
    t.diagnostic("NEON matches scalar on all 524,288 compared samples");
  }
});

hostC.test("N3 CVBS locks to the original PAL and NTSC bars from combined I/Q", t => {
  const dir = tmpDir("tw-n3-iq-video-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = join(dir, "iq-video"), cvbs = "mods/analog/n3/analog-n3/sdr/cvbs";
  ccSanitized(bin, "mods/analog/test/n3-iq-fm-video.c", ["-std=gnu11", "-O2"],
    ["cvbs.c", "cvbs_sync.c", "cvbs_line.c", "cvbs_field.c"].map(file => join(cvbs, file)).concat("-lm"));
  const sine = Int8Array.from({ length: 256 }, (_, i) => Math.round(96 * Math.sin(i * Math.PI / 128)));
  for (const pal of [false, true]) {
    const p = pattern(pal), iq = Buffer.alloc(2 * p.length);
    for (let k = 0; k < p.length; k++) {
      iq[2*k] = sine[(p[k] + 64) & 255];
      iq[2*k + 1] = sine[p[k]];
    }
    execFileSync(bin, [pal ? "PAL" : "NTSC"], { input: iq, timeout: 15000 });
  }
});
