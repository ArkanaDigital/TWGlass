import assert from "node:assert/strict";
import { test } from "node:test";
import { connected } from "../src/selinux.ts";
import { FakeGoggles } from "./fake.ts";
import { identify, platform, requireInstaller } from "../src/targets.ts";

test("match whole product IDs, never generic device labels or overlapping names", () => {
  for (const id of ["e3t_zv902", "ZV902", "E3T ZV902"]) requireInstaller(platform(id));
  for (const id of ["zv9020", "zv900", "E3T ZV300", "DJI", "constructor", ""])
    assert.throws(() => requireInstaller(platform(id)), /Goggles 3 only/);
});

test("non-G3 sessions stop after read-only identification", async () => {
  for (const output of ["e3t_zv300\ne3t_zv300\n29024", "zv900", "zv902\nzv300", ""]) {
    const dev = new FakeGoggles("");
    const calls: string[] = [];
    dev.sh = async cmd => { calls.push(cmd); return { code: 0, out: output }; };
    await assert.rejects(connected(dev), /Goggles 3 only|Cannot verify/);
    assert.equal(calls.length, 1);
    assert.match(calls[0], /^getprop /);
  }
  await assert.rejects(identify({ sh: async () => ({ code: 1, out: "zv902" }) }), /Cannot verify/);
});
