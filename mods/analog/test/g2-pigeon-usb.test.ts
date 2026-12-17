import { execFileSync } from "node:child_process";
import { mkdirSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { g2AnalogFlags } from "#core/g2analog.ts";
import { targets } from "#core/targets.ts";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, linuxC } from "../../../host/testing.ts";

const { test, before, after } = linuxC;
const dir = tmpDir("tw-g2-usb-");
const bin = join(dir, "usb");
const sys = join(dir, "devices");

before(() => ccSanitized(bin, "mods/analog/test/g2-pigeon-usb.c", [
  "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O2", ...g2AnalogFlags(),
  "-UG2_USB_SYS", `-DG2_USB_SYS=${JSON.stringify(sys)}`,
  "mods/analog/g2/pigeon.c", "-Wl,--wrap=open,--wrap=fstat,--wrap=pread,--wrap=ioctl,--wrap=poll,--wrap=close",
]));
after(() => rmSync(dir, { recursive: true, force: true }));

test("G2 finds only one exact Pigeon identity in sysfs without claiming a USB interface", () => {
  const { vid, pid } = targets.zv900.analog.pigeon;
  const idVendor = vid.toString(16).padStart(4, "0"), idProduct = pid.toString(16).padStart(4, "0");
  const device = (name: string, devnum: string, overrides: Record<string, string> = {}) => {
    const path = join(dir, name);
    mkdirSync(path);
    for (const [key, value] of Object.entries({ idVendor, idProduct, busnum: "2", devnum, ...overrides }))
      writeFileSync(join(path, key), value + "\n");
    symlinkSync(path, join(sys, name));
  };
  mkdirSync(sys);
  device("2-1:1.0", "1");
  device("2-2", "2", { idVendor: idVendor + "0" });
  device("2-3", "3", { idProduct: "0000" });
  device("2-4", "000");
  device("2-5", "1000");
  device("2-6", "7x");
  device("2-7", "7", { busnum: "-1" });
  execFileSync(bin, ["find-none"]);
  device("2-8", "123");
  execFileSync(bin, ["find-one"]);
  device("2-9", "124");
  execFileSync(bin, ["find-many"]);
});

test("G2 accepts only Pigeon bulk IN on the specified USB device", () => {
  execFileSync(bin, ["identify"]);
});

test("G2 drains asynchronous completions in order and borrows each buffer for one read", () => {
  execFileSync(bin, ["stream"]);
});

test("G2 releases the interface and cancels only outstanding reads on USB failures", () => {
  execFileSync(bin, ["errors"]);
});
