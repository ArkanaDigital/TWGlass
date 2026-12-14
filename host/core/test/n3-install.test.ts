import assert from "node:assert/strict";
import { test } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { n3Decoder } from "#mods/analog/web/n3install.ts";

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
    assert.equal(d.writes, 0);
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
