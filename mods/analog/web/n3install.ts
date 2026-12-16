import { sha256Hex } from "#core/bundle.ts";
import { shq, type Device } from "#core/device.ts";
import { targets } from "#core/targets.ts";
import { checkModel } from "./n3.ts";
import { decodedField, pattern, previewFields, sampleBytes, verifyPattern, type Format } from "./decoder.ts";

const profile = targets.zv300.analog.decoder;
interface DecoderDevice extends Pick<Device, "sh" | "push"> {
  exchange(command: string, input: Uint8Array): Promise<Uint8Array>;
  stream?(command: string, signal: AbortSignal): AsyncIterable<Uint8Array>;
}

async function checkTarget(dev: DecoderDevice) {
  const { abi, firmware } = await checkModel(dev);
  if (abi !== profile.abi) throw new Error("Cannot verify the N3 CPU architecture.");
  return firmware;
}

// Only the exact executable paired with this site can be run or removed.
// No G3 setup, system changes, background processes or boot integration.
export function n3Decoder(dev: DecoderDevice, sha: string) {
  if (!/^[0-9a-f]{64}$/.test(sha)) throw new Error("No N3 decoder in this build.");
  const file = shq(profile.prefix + sha);
  const matches = (path: string) =>
    `test -f ${path} && test ! -L ${path} && test "$(sha256sum < ${path} | cut -c1-64)" = ${sha}`;
  const verify = (path: string) => `${matches(path)} && test -x ${path}`;

  async function status() {
    const firmware = await checkTarget(dev);
    const r = await dev.sh(`if test ! -e ${file} && test ! -L ${file}; then echo absent; else ${verify(file)} && echo verified; fi`);
    if (r.code || !["absent", "verified"].includes(r.out.trim()))
      throw new Error("Could not verify the decoder on this N3. No file was replaced.");
    return { installed: r.out.trim() === "verified", firmware };
  }

  async function decode(path: string, format: Format, input: Uint8Array) {
    if (input.length !== sampleBytes(format)) throw new Error(`Expected ${profile.captureMs} ms of samples.`);
    await checkTarget(dev);
    return decodedField(await dev.exchange(`${verify(path)} && exec ${path} ${format}`, input));
  }

  async function test(path: string) {
    const ntsc = await decode(path, "phase8", pattern(false));
    verifyPattern(ntsc, false);
    const pal = await decode(path, "phase8", pattern(true));
    verifyPattern(pal, true);
    return pal;
  }

  return {
    status,
    async input(installed: boolean) {
      await checkTarget(dev);
      const source = shq(profile.source);
      const r = await dev.sh(`test -c ${source} && test ! -L ${source} && test -r ${source}`);
      if (r.code) {
        const readable = [...new Set([profile.sharedVideo, targets.zv300.analog.frames,
          targets.zv300.analog.n3Analog.frames])].map(shq)
          .map(p => `(test -f ${p} && test ! -L ${p} && test -r ${p})`).join(" || ");
        if ((await dev.sh(readable)).code) return "UNAVAILABLE";
        if (!installed) return "SHARED_CANDIDATE";
        const probe = await dev.sh(`${verify(file)} && ${file} probe-shared`);
        const state = probe.out.trim();
        if (probe.code || !["SHARED", "UNAVAILABLE"].includes(state))
          throw new Error("Cannot verify the N3 video feed.");
        return state;
      }
      if (!installed) return "CANDIDATE";
      const probe = await dev.sh(`${verify(file)} && ${file} probe`);
      const status = probe.out.trim();
      if (probe.code || !["READY", "UNAVAILABLE", "UNSUPPORTED", "RATE", "FORMAT"].includes(status))
        throw new Error("Cannot verify the N3 radio input.");
      return status;
    },
    async *preview(signal: AbortSignal, shared = false) {
      await checkTarget(dev);
      if (signal.aborted) return;
      if (!dev.stream) throw new Error("N3 preview transport unavailable.");
      const stream = dev.stream(`${verify(file)} && exec ${file} ${shared ? "preview-shared" : "preview"}`, signal);
      for await (const frame of previewFields(stream)) {
        if (signal.aborted) return;
        yield frame;
      }
      if (!signal.aborted) throw new Error("Input stopped. Reconnect to check the N3.");
    },
    async install(binary: Uint8Array) {
      if (!binary.length || await sha256Hex(binary) !== sha)
        throw new Error("N3 decoder checksum mismatch. Reload the page.");
      if ((await status()).installed) return test(file);
      const tmp = profile.prefix + crypto.randomUUID() + ".part";
      const stage = shq(tmp);
      try {
        await dev.push(tmp, binary, 0o700);
        // N3 sync can ignore the requested mode. Only make our verified upload executable.
        await checkTarget(dev);
        const ready = await dev.sh(`${matches(stage)} && chmod 700 ${stage} && test -x ${stage}`);
        if (ready.code) throw new Error("Verification failed. Check the N3 decoder transfer and file permissions.");
        const frame = await test(stage);
        await checkTarget(dev);
        // N3 refuses hard links. mv -n also exits successfully when it skips a collision.
        const result = await dev.sh(`${verify(stage)} && test ! -e ${file} && test ! -L ${file} && mv -n ${stage} ${file} && test ! -e ${stage}`);
        if (result.code || !(await status()).installed) throw new Error("N3 decoder installation could not be confirmed.");
        return frame;
      } finally {
        await checkTarget(dev);
        const removed = await dev.sh(`rm -f ${stage}`);
        if (removed.code) throw new Error("Could not clean up the temporary N3 file.");
      }
    },
    test: () => test(file),
    decode: (format: Format, input: Uint8Array) => decode(file, format, input),
    async remove() {
      await checkTarget(dev);
      const result = await dev.sh(`${verify(file)} && rm ${file}`);
      if (result.code || (await status()).installed) throw new Error("Could not confirm removal of this N3 decoder.");
    },
  };
}
