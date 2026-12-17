// Check every luma and chroma sample, with tight rows and the G3 display strides.
import { execFileSync, spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

const { after, test } = hostC;
const dir = fileURLToPath(new URL(".", import.meta.url));
const tmp = tmpDir("tg-hdz-scale-");
const src = join(dir, "scale_test.c");
const flags = ["-O3", "-Wall", "-Wextra", "-std=c11", "-I", join(dir, "../../../device/sdk"), join(dir, "../view/scale.c")];
after(() => rmSync(tmp, { recursive: true, force: true }));

test("HDZero 4:3, 16:9 and Native 2x scale both NV12 planes and leave padding alone", () => {
  const bin = join(tmp, "scale_test");
  ccSanitized(bin, src, flags);
  execFileSync(bin, { timeout: 30000 });
});

const cross = ["aarch64-linux-gnu-gcc", "qemu-aarch64"].every(t => spawnSync(t, ["--version"]).status === 0);
test("HDZero NEON matches the scalar reference on every channel resolution", {
  skip: cross ? false : "needs aarch64-linux-gnu-gcc and qemu-aarch64",
}, () => {
  const bin = join(tmp, "scale_test_a64");
  execFileSync("aarch64-linux-gnu-gcc", ["-static", ...flags, src, "-o", bin]);
  execFileSync("qemu-aarch64", [bin], { timeout: 120000 });
});
