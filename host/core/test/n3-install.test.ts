import assert from "node:assert/strict";
import { test } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { n3Decoder } from "#mods/analog/web/n3install.ts";
import { previewFields } from "#mods/analog/web/decoder.ts";
import { targets } from "#core/targets.ts";

const binary = Uint8Array.of(1, 2, 3);
const sha = await sha256Hex(binary);

function device() {
  return {
    model: "zv300", build: "29024", abi: "arm64-v8a", writes: 0,
    async sh(cmd: string) {
      if (cmd === "getprop ro.product.cpu.abi") return { code: 0, out: this.abi };
      if (cmd.startsWith("getprop")) return { code: 0, out: [this.model, this.model, this.build].join("\n") };
      this.writes++;
      throw new Error("Unexpected file access");
    },
    async push() { this.writes++; },
    async exchange(): Promise<Uint8Array> { this.writes++; throw new Error("Unexpected execution"); },
  };
}

test("N3 install, removal and tests reject another device, build or ABI before touching files", async () => {
  const d = device(), decoder = n3Decoder(d, sha);
  for (const other of [{ model: "zv902" }, { model: "zv900" }, { build: "290240" }, { abi: "armeabi-v7a" }]) {
    Object.assign(d, device(), other);
    await assert.rejects(decoder.install(binary), /requires|CPU/);
    await assert.rejects(decoder.test(), /requires|CPU/);
    await assert.rejects(decoder.remove(), /requires|CPU/);
    await assert.rejects(decoder.input(false), /requires|CPU/);
    await assert.rejects(decoder.preview(new AbortController().signal).next(), /requires|CPU/);
    assert.equal(d.writes, 0);
  }
});

test("N3 checks access before install and gates the input probe and stream by digest", async () => {
  const d = device(), sh = d.sh.bind(d);
  let available = false, status = "READY", probes = 0, closed = false;
  const decoder = n3Decoder({
    ...d,
    async sh(cmd) {
      if (cmd.startsWith("getprop")) return sh(cmd);
      if (cmd.startsWith("test -c ")) {
        assert.ok(cmd.includes(targets.zv300.analog.decoder.source));
        return { code: available ? 0 : 1, out: "" };
      }
      assert.ok(cmd.includes("sha256sum") && cmd.includes(sha) && cmd.endsWith(" probe"));
      probes++;
      return { code: 0, out: status };
    },
    async *stream(cmd) {
      assert.ok(cmd.includes("sha256sum") && cmd.includes(sha) && cmd.endsWith(" preview"));
      try { yield Buffer.from("NONENONE"); } finally { closed = true; }
    },
  }, sha);
  assert.equal(await decoder.input(false), "UNAVAILABLE");
  available = true;
  assert.equal(await decoder.input(false), "CANDIDATE");
  assert.equal(probes, 0);
  assert.equal(await decoder.input(true), "READY");
  status = "unknown";
  await assert.rejects(decoder.input(true), /Cannot verify/);
  const stop = new AbortController();
  const frames = decoder.preview(stop.signal);
  assert.deepEqual(await frames.next(), { done: false, value: null });
  stop.abort();
  assert.equal((await frames.next()).done, true);
  assert.ok(closed);
  assert.equal(d.writes, 0);
});

test("N3 preview rejects unknown and truncated packets", async () => {
  for (const tag of ["N", "NTSC", "PAL x", "FAIL"]) {
    async function* chunks() { yield Buffer.from(tag); }
    await assert.rejects(previewFields(chunks()).next(), /Incomplete|did not return/);
  }
});

test("N3 rejects a different site build and invalid sample inputs before touching files", async () => {
  const d = device(), decoder = n3Decoder(d, sha);
  assert.throws(() => n3Decoder(d, ""), /No N3 decoder/);
  await assert.rejects(decoder.install(Uint8Array.of(1, 2)), /checksum/);
  await assert.rejects(decoder.decode("phase8", binary), /Expected/);
  await assert.rejects(decoder.decode("cs16; exit" as "cs16", binary), /Unsupported/);
  assert.equal(d.writes, 0);
});
