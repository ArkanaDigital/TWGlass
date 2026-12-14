import assert from "node:assert/strict";
import { test } from "node:test";
import { connected } from "../src/selinux.ts";
import { FakeGoggles } from "./fake.ts";
import { identify, platform, requireInstaller, rootTarget } from "../src/targets.ts";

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

test("root ADB is one path per model, and the paths cannot be mixed up", () => {
  const models = ["zv902", "zv300", "zv900"] as const;
  assert.deepEqual(models.map((m) => rootTarget(m)?.transport), ["duml", "blackbox", "ssid"]);
  // the structured paths address different modules and command sets
  assert.equal(rootTarget("zv300")?.destination, 0x5d);
  assert.equal(rootTarget("zv300")?.cmd_set, 0x19);
  assert.equal(rootTarget("zv900")?.wireless, 0x1b);
  assert.equal(rootTarget("zv900")?.cmd_set, undefined);
  // only the G2 writes a marker through the network name; only the N3 plants a script
  assert.equal(rootTarget("zv900")?.marker, "/data/enable_uvc");
  assert.equal(rootTarget("zv300")?.marker, undefined);
  assert.equal(rootTarget("zv300")?.script, "persist.sh");
  assert.equal(rootTarget("zv900")?.script, undefined);
  // the installer's own model is the only one that keeps the session ADB command
  assert.equal(rootTarget("zv902")?.persist, false);
});
