import { execFileSync } from "node:child_process";
import { readdirSync, rmSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { prepareHDZero } from "../../../host/cli/src/hdzero.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC, linuxC } from "../../../host/testing.ts";

linuxC.test("HDZero CPU tracks fades and identifies 540p90 when VTX status is missing", async t => {
  const dir = fileURLToPath(new URL(".", import.meta.url));
  const tmp = tmpDir("tg-hdz-pilots-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const view = join(await prepareHDZero(join(dir, ".."), tmp), "view");
  const bin = join(tmp, "pilots");
  ccSanitized(bin, join(dir, "pilots_test.c"), ["-O3", "-ffast-math", "-std=gnu11", "-I", view,
    "-ffunction-sections", "-Wl,--gc-sections", join(view, "hdz_tables.c")], ["-lm"]);
  execFileSync(bin, { cwd: tmp, timeout: 5000 });
});

hostC.test("HDZero reports DSP antenna levels and tracks pilots without accumulating timing bias", async () => {
  const dir = fileURLToPath(new URL(".", import.meta.url));
  const tmp = tmpDir("tg-hdz-tracking-");
  try {
    const mod = await prepareHDZero(join(dir, ".."), tmp);
    const bin = join(tmp, "tracking_test");
    ccSanitized(bin, join(dir, "tracking_test.c"), ["-O3", "-std=gnu11", "-I", mod, "-I", join(mod, "hook/s2")], ["-lm"]);
    execFileSync(bin, { cwd: tmp, timeout: 30_000 });
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
});

hostC.test("HDZero CPU removes the radio's own carrier and locks with 32 ppm of crystal error", async t => {
  const dir = fileURLToPath(new URL(".", import.meta.url));
  const tmp = tmpDir("tg-hdz-carrier-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const view = join(await prepareHDZero(join(dir, ".."), tmp), "view");
  const receiver = readdirSync(view).filter(f => /^hdz_\w+\.c$/.test(f)).map(f => join(view, f));
  const bin = join(tmp, "carrier_test");
  ccSanitized(bin, join(dir, "carrier_test.c"), ["-O3", "-ffast-math", "-std=gnu11", "-I", view, ...receiver], ["-lm", "-pthread"]);
  execFileSync(bin, { timeout: 60_000 });
});

hostC.test("HDZero CPU keeps the picture's points in place while the signal changes within milliseconds", async t => {
  const dir = fileURLToPath(new URL(".", import.meta.url));
  const tmp = tmpDir("tg-hdz-strength-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const view = join(await prepareHDZero(join(dir, ".."), tmp), "view");
  const receiver = readdirSync(view).filter(f => /^hdz_\w+\.c$/.test(f)).map(f => join(view, f));
  const bin = join(tmp, "strength_test");
  ccSanitized(bin, join(dir, "strength_test.c"), ["-O3", "-ffast-math", "-std=gnu11", "-I", view, ...receiver], ["-lm", "-pthread"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 60_000 }).trim());
});

hostC.test("HDZero gain keeps up with an aircraft that takes off, in few changes", async t => {
  const dir = fileURLToPath(new URL(".", import.meta.url));
  const tmp = tmpDir("tg-hdz-agc-");
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const view = join(await prepareHDZero(join(dir, ".."), tmp), "view");
  const bin = join(tmp, "agc_test");
  ccSanitized(bin, join(dir, "agc_test.c"), ["-O2", "-Wall", "-Wextra", "-std=gnu11", "-I", view], ["-lm"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 10_000 }).trim());
});
