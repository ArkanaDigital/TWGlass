import assert from "node:assert/strict";
import { test } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { n3Decoder } from "#mods/analog/web/n3install.ts";
import { previewFields } from "#mods/analog/web/decoder.ts";
import { targets } from "#core/targets.ts";
import { checkModel } from "#mods/analog/web/n3.ts";

const binary = Uint8Array.of(1, 2, 3);
const sha = await sha256Hex(binary);

const identity = ["e3t_zv300", "zv300", "29024", "arm64-v8a"];
test("N3 reads identity in one request and accepts both DJI version formats", async () => {
  for (const versions of [["01.00.0900", "", ""], ["", "01.00.09.00", ""],
    ["01.00.0900", "01.00.09.00", ""], ["", "", "build 01.00.0900 release"], ["", "", ""]]) {
    let queries = 0;
    const result = await checkModel({ async sh(cmd) {
      queries++;
      assert.ok(cmd.split(" && ").every(p => /^getprop [a-z0-9._]+$/.test(p)));
      assert.ok(cmd.includes("getprop ro.product.cpu.abi") && cmd.includes("getprop dji.prop.external_version"));
      return { code: 0, out: [...identity, ...versions].join("\r\n") };
    } });
    assert.equal(queries, 1);
    assert.equal(result.abi, "arm64-v8a");
    assert.equal(result.firmware, versions.some(Boolean) ? "01.00.0900" : null);
  }
});

test("N3 stops before any file access on missing IDs, partial replies or conflicting versions", async () => {
  for (const props of [
    ["", "zv300", "29024", "arm64-v8a", "", "", ""],
    ["zv300", "zv902", "29024", "arm64-v8a", "", "", ""],
    [...identity, "01.00.0900"],
    [...identity, "01.00.0900", "01.00.1000", ""],
    [...identity, "01.00.09000", "", ""],
    [...identity, "", "", "01.00.0800"],
  ]) {
    let reads = 0;
    const d = device();
    d.sh = async cmd => {
      reads++;
      assert.match(cmd, /^getprop /);
      return { code: 0, out: props.join("\n") };
    };
    await assert.rejects(n3Decoder(d, sha).install(binary), /requires|Incomplete|Unrecognized/);
    assert.equal(reads, 1);
    assert.equal(d.writes, 0);
  }
});

test("N3 waits for a settling session and retries only the identity read", async () => {
  let reads = 0;
  const result = await checkModel({ async sh(cmd) {
    assert.match(cmd, /^getprop /);
    return ++reads === 1 ? { code: -1, out: "" } :
      { code: 0, out: [...identity, "", "", "01.00.09.00"].join("\n") };
  } });
  assert.equal(reads, 2);
  assert.equal(result.firmware, "01.00.0900");
});

test("N3 times out on an unresponsive authorized session without starting a second query", async t => {
  t.mock.timers.enable({ apis: ["setTimeout"] });
  let reads = 0;
  const check = checkModel({ sh: () => { reads++; return new Promise(() => {}); } });
  const rejected = assert.rejects(check, /timed out/);
  t.mock.timers.tick(targets.zv300.adb.readyMs);
  await rejected;
  assert.equal(reads, 1);
});

function device() {
  return {
    model: "zv300", build: "29024", abi: "arm64-v8a", writes: 0,
    async sh(cmd: string) {
      if (cmd.startsWith("getprop")) return { code: 0, out: [this.model, this.model, this.build, this.abi, "", "", ""].join("\n") };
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

test("N3 checks the uploaded digest before chmod and stops before decoding on failure", async () => {
  const d = device(), sh = d.sh.bind(d);
  const calls: string[] = [];
  d.sh = async cmd => {
    if (cmd.startsWith("getprop")) return sh(cmd);
    calls.push(cmd);
    if (cmd.startsWith("if test")) return { code: 0, out: "absent" };
    return { code: cmd.startsWith("rm -f ") ? 0 : 1, out: "" };
  };
  await assert.rejects(n3Decoder(d, sha).install(binary), /Verification failed/);
  assert.equal(d.writes, 1); // upload only
  assert.equal(calls.length, 3);
  const stage = calls[2].slice("rm -f ".length);
  assert.ok(stage.includes(".part") && !stage.includes(sha));
  assert.ok(calls[1].includes(`test ! -L ${stage} && test "$(sha256sum < ${stage} | cut -c1-64)" = ${sha} && chmod 700 ${stage} && test -x ${stage}`));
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
      if (cmd.startsWith("(test -f ")) return { code: 1, out: "" };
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

test("N3 can watch an existing SHM3 producer without radio control or a V4L2 node", async () => {
  const d = device(), sh = d.sh.bind(d);
  let probes = 0;
  const decoder = n3Decoder({
    ...d,
    async sh(cmd) {
      if (cmd.startsWith("getprop")) return sh(cmd);
      if (cmd.startsWith("test -c ")) return { code: 1, out: "" };
      if (cmd.startsWith("(test -f ")) {
        assert.ok(cmd.includes(targets.zv300.analog.decoder.sharedVideo) && cmd.includes(targets.zv300.analog.frames));
        return { code: 0, out: "" };
      }
      assert.ok(cmd.includes(sha) && cmd.endsWith(" probe-shared"));
      probes++;
      return { code: 0, out: "SHARED" };
    },
    async *stream(cmd) {
      assert.ok(cmd.includes(sha) && cmd.endsWith(" preview-shared"));
      yield Buffer.from("NONE");
    },
  }, sha);
  assert.equal(await decoder.input(false), "SHARED_CANDIDATE");
  assert.equal(probes, 0);
  assert.equal(await decoder.input(true), "SHARED");
  assert.equal(probes, 1);
  const frames = decoder.preview(new AbortController().signal, true);
  assert.equal((await frames.next()).value, null);
  await assert.rejects(frames.next(), /Input stopped/);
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
