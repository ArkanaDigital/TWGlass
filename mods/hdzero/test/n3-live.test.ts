import assert from "node:assert/strict";
import { test } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { targets } from "#core/targets.ts";
import { runN3HDZeroLive } from "../web/n3.ts";

const target = targets.zv300;
const exe = Uint8Array.of(1, 2, 3);
const picture = {
  engine: "CPU", band: "Narrow", mode: "540p60", packets: 15000, gaps: 0, resets: 0,
  input_ms: 8000, decode_ms: 8001, locked: true, frames: 12, published: 11, picture_fresh: true,
};

function bench(opts: { abi?: string; noIQ?: boolean; busy?: boolean; badHash?: boolean; code?: number; stale?: boolean } = {}) {
  const events: string[] = [];
  let uploaded = false, reads = 0;
  const dev = {
    async push(path: string, data: Uint8Array, mode?: number) {
      assert.ok(path.startsWith(target.analog.decoder.prefix) && path.endsWith("/decode"));
      assert.equal(mode, 0o700);
      assert.deepEqual(data, exe);
      uploaded = true;
      events.push("push");
    },
    async pull(): Promise<Uint8Array> { throw new Error("Unexpected download"); },
    async sh(cmd: string) {
      const ok = (out = "") => ({ code: 0, out });
      if (cmd.startsWith("getprop ")) return ok(["zv300", "zv300", target.incremental,
        opts.abi ?? target.analog.decoder.abi, target.firmware, "", ""].join("\n"));
      if (cmd.startsWith("cat ")) {
        // First the wrong channel, then two identical heartbeats back on R3.
        const i = reads++;
        events.push("status");
        return ok(`hdz_iqp=${opts.noIQ ? 0 : 1}\ndie=Stock-O4-Digital\nlink=0\narmed=0\nrecording=${+(uploaded && !!opts.busy)}\n` +
          `tuned_band=4\ntuned_ch=${i === 2 ? 1 : 3}\nuptime_s=${i === 4 ? 3 : i}\n`);
      }
      if (cmd.startsWith("if test -d ")) return ok("0");
      if (cmd.startsWith("for f in ")) { events.push("free"); return ok(); }
      if (cmd.startsWith("mkdir ")) return ok();
      if (cmd.startsWith("sha256sum ")) return ok(opts.badHash ? "bad" : await sha256Hex(exe));
      if (cmd.includes("./decode --live")) {
        events.push("live");
        return { code: opts.code ?? 0, out: JSON.stringify({ ...picture, picture_fresh: !opts.stale }) };
      }
      if (cmd.includes("rm -f frame input decode")) { events.push("cleanup"); return ok(); }
      throw new Error("Unexpected command");
    },
  };
  return { run: () => runN3HDZeroLive(dev, exe), events };
}

test("N3 HDZero checks the presenter twice and waits for a new DJI heartbeat on the original channel", async () => {
  const { run, events } = bench();
  assert.deepEqual(await run(), { ...picture, live: true, channelMHz: target.hdzeroReplay.channelMHz, restoredChannel: "R3" });
  assert.deepEqual(events, ["status", "free", "push", "status", "free", "live", "status", "status", "status", "status", "cleanup"]);
});

test("N3 HDZero refuses incompatible firmware, missing IQ, a bad transfer or recording started during upload", async () => {
  const wrong = bench({ abi: "unexpected" }), old = bench({ noIQ: true });
  await assert.rejects(wrong.run, /ARM64/);
  await assert.rejects(old.run, /IQP support/);
  assert.deepEqual(wrong.events, []);
  assert.deepEqual(old.events, ["status"]);
  const broken = bench({ badHash: true }), busy = bench({ busy: true });
  await assert.rejects(broken.run, /verification failed/);
  await assert.rejects(busy.run, /recording/);
  for (const { events } of [broken, busy]) {
    assert.ok(!events.includes("live"));
    assert.equal(events.at(-1), "cleanup");
  }
});

test("N3 HDZero rejects stale pictures and retains the executable on uncertain exit", async () => {
  const stale = bench({ stale: true }), lost = bench({ code: -1 });
  await Promise.all([assert.rejects(stale.run, /No current HDZero picture/), assert.rejects(lost.run, /exit was not confirmed/)]);
  assert.equal(stale.events.at(-1), "cleanup");
  assert.equal(lost.events.at(-1), "status");
  assert.ok(!lost.events.includes("cleanup"));
});
