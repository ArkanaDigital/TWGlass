import assert from "node:assert/strict";
import { test } from "node:test";
import { channels, connectReceiver, header } from "../web/n3.ts";

function sample(sequence: number, rows = 480, mhz = 5658) {
  const data = new Uint8Array(512);
  const v = new DataView(data.buffer);
  [0x53484d33, 1, 512, 3, 640, 576, 640, 16, 0, sequence, 0, 1, 1, mhz, -54, 2, 93]
    .forEach((value, i) => v.setUint32(i * 4, value, true));
  [sequence, 640, rows, 640, rows, 0, rows].forEach((value, i) => v.setUint32(128 + i * 4, value, true));
  return data;
}

function fake() {
  return {
    seq: 1, model: "e3t_zv300", build: "29024", stale: false, torn: false, writes: [] as string[],
    async close() {},
    async sh(cmd: string) {
      if (cmd.startsWith("getprop")) return { code: 0, out: [this.model, this.model, this.build, "arm64-v8a", "", "", ""].join("\n") };
      this.writes.push(cmd);
      return { code: 0, out: "" };
    },
    async bytes(cmd: string): Promise<Uint8Array> {
      if (!this.stale && (!cmd.includes(";") || this.torn)) this.seq++;
      const h = sample(this.seq, 480, this.writes.length ? 5805 : 5658);
      if (!cmd.includes(";")) return h;
      assert.match(cmd, /skip=81 count=2400/);
      const data = new Uint8Array(640 * 480 * 4 + h.length);
      data.set([1, 2, 3, 0]); data.set(h, data.length - h.length);
      return data;
    },
  };
}

test("SHM3: PAL, NTSC, fields, incomplete frames, invalid headers and slot bounds", () => {
  assert.equal(header(sample(2, 576)).standard, "PAL");
  const b = sample(8, 240);
  assert.equal(header(b).picture, false);
  new DataView(b.buffer).setUint32(144, 480, true);
  b[148] = 1;
  assert.equal(header(b).standard, "NTSC");
  b[152] = 0;
  assert.equal(header(b).picture, false);
  b[40] = 3;
  assert.throws(() => header(b), /Incompatible/);
  assert.throws(() => header(new Uint8Array(512)), /Incompatible/);
  assert.throws(() => header(b.subarray(1)), /No live/);
});

test("N3 requires the expected build and advancing sequence, even when a valid file remains", async () => {
  for (const changes of [{ model: "e3t_zv902" }, { build: "290240" }, { stale: true }]) {
    const dev = fake(); Object.assign(dev, changes);
    await assert.rejects(connectReceiver(dev), /requires|No live/);
    assert.equal(dev.writes.length, 0);
  }
});

test("N3: verify frequency on readback, whitelist controls and never write across a device swap", async () => {
  const dev = fake(), live = await connectReceiver(dev);
  assert.equal(channels.length, 68);
  assert.equal(channels.find(c => c.name === "D4")?.mhz, 5473);
  for (const name of ["L4", "D3", "U7", "H8", "X5"])
    await assert.rejects(live.tune(name, "Auto", "Dual"), /Invalid/);
  assert.equal(live.initial.db, -54);
  assert.equal((await live.tune("A4", "NTSC", "Dual")).mhz, 5805);
  assert.match(dev.writes[0], /set-mode analog band A ch 4 freq 5805\nset-standard 1\nset-antenna dual/);
  await assert.rejects(live.tune("R1\nextra", "Auto", "Dual"), /Invalid/);
  dev.model = "zv900";
  await assert.rejects(live.tune("R1", "Auto", "Auto"), /requires/);
  assert.equal(dev.writes.length, 1);
});

test("snapshot converts ARGB and rejects slots recycled during a read", async () => {
  const dev = fake(), live = await connectReceiver(dev);
  assert.deepEqual([...(await live.snapshot()).rgba.slice(0, 4)], [3, 2, 1, 255]);
  dev.torn = true;
  await assert.rejects(live.snapshot(), /changed/);
});
