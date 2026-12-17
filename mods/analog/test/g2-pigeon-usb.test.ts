import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { g2AnalogFlags } from "#core/g2analog.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const { test, before, after } = linuxC;
const dir = tmpDir("tw-g2-usb-");
const bin = join(dir, "usb");

before(() => ccSanitized(bin, "mods/analog/test/g2-pigeon-usb.c", [
  "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O2", ...g2AnalogFlags(),
  "mods/analog/g2/pigeon.c", "-Wl,--wrap=open,--wrap=fstat,--wrap=pread,--wrap=ioctl,--wrap=poll,--wrap=close",
]));
after(() => rmSync(dir, { recursive: true, force: true }));

test("G2 accepts only Pigeon bulk IN on the specified USB device", () => {
  execFileSync(bin, ["identify"]);
});

test("G2 drains asynchronous completions in order and borrows each buffer for one read", () => {
  execFileSync(bin, ["stream"]);
});

test("G2 releases the interface and cancels only outstanding reads on USB failures", () => {
  execFileSync(bin, ["errors"]);
});
