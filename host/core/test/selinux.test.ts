// The host SELinux switch is the Goggles 3's (its kernel addresses). The root tools connect
// to an N3 or a Goggles 2 with the installer gate off; those must never get that write.
import assert from "node:assert/strict";
import { mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { connected } from "../src/selinux.ts";
import { FakeGoggles } from "./fake.ts";

const goggles = (model: string) => {
  const dev = new FakeGoggles(mkdtempSync(join(tmpdir(), "tg-sel-")));
  dev.model = model;
  return dev;
};

test("a root-tool connection leaves the other models' kernels alone", async () => {
  for (const model of ["e3t_zv300", "e3t_zv900"]) {
    const dev = goggles(model);
    await connected(dev, { requireInstaller: false });
    assert.equal(dev.selinux, "Enforcing", `${model}: no kernel write`);
    assert.equal(dev.permissive, true, `${model}: the root shell needs no switch`);
    assert.ok(!dev.commands.some((c) => /busybox devmem/.test(c)), `${model}: no address probed`);
  }
});

test("the installer's connection still switches SElinux on Goggles 3", async () => {
  const dev = goggles("e3t_zv902");
  await connected(dev);
  assert.equal(dev.selinux, "Permissive");
  assert.ok(dev.commands.some((c) => /busybox devmem/.test(c)));
});

test("a non-G3 connection still needs the installer path", async () => {
  const dev = goggles("e3t_zv300");
  await assert.rejects(connected(dev), /Goggles 3 only/);
});
