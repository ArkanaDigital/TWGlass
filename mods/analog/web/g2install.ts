import { sha256Hex } from "#core/bundle.ts";
import { shq, type Device } from "#core/device.ts";
import { platform, targets } from "#core/targets.ts";

const { receiver, rates, pigeon } = targets.zv900.analog;
export function radioInputs(text: string) {
  const m = /^PIGEON=(FOUND|MULTIPLE|NONE) SDR=(READY|UNAVAILABLE|UNSUPPORTED|FORMAT|RATE) RATE=(\d+) RF=(\d+)-(\d+)$/.exec(text.trim());
  if (!m) throw new Error("Could not read the G2 radio status.");
  const rate = Number(m[3]), min = Number(m[4]), max = Number(m[5]);
  const sdr = m[2] === "READY";
  if ((sdr && !rates.includes(rate)) || ((min || max) &&
      (!sdr || min > max || min < pigeon.frequencyMHz[0] || max > pigeon.frequencyMHz[1])))
    throw new Error("Unexpected G2 radio limits.");
  return { pigeon: m[1] === "FOUND", ambiguous: m[1] === "MULTIPLE", sdr, rate, min, max };
}

type View = "preview" | "screen" | "display";
export type G2Command = readonly ["radio" | "screen-test" | "pattern" | "console" | View]
  | readonly [View, "--pigeon", "auto"] | readonly [View, "--pigeon", "auto", "--7m68"]
  | readonly [View, "--tune", string];

function allowed(args: readonly string[]) {
  const [mode, option, value, low] = args;
  if (mode === "radio" || mode === "screen-test" || mode === "pattern" || mode === "console") return args.length === 1;
  if (mode !== "preview" && mode !== "screen" && mode !== "display") return false;
  if (args.length === 1) return true;
  if (option === "--pigeon") return value === "auto" && (args.length === 3 || (args.length === 4 && low === "--7m68"));
  const [min, max] = pigeon.frequencyMHz;
  return option === "--tune" && args.length === 3 && typeof value === "string" &&
    /^[0-9]{4}$/.test(value) && Number(value) >= min && Number(value) <= max;
}

// Connect only through the user's authorized ADB session. No model setup or reconnect.
export async function g2Target(dev: Pick<Device, "sh">, requireIncremental?: string) {
  const r = await dev.sh("getprop ro.product.device && getprop ro.product.name && getprop ro.build.version.incremental" +
    " && getprop ro.product.cpu.abi && getprop ro.build.version.sdk");
  const parts = r.out.trimEnd().split(/\r?\n/);
  const [model, name, incremental, abi, sdk] = parts;
  if (r.code || parts.length !== 5 || platform(model) !== "zv900" || platform(name) !== "zv900" || !incremental.trim())
    throw new Error("Cannot verify Goggles 2 identity and build.");
  if (abi !== receiver.abi || !/^\d+$/.test(sdk) || Number(sdk) < receiver.minSdk)
    throw new Error(`G2 Analog requires ${receiver.abi} and Android API ${receiver.minSdk} or later.`);
  const build = incremental.trim();
  if (requireIncremental && build !== requireIncremental)
    throw new Error(`G2 internal radio requires Android build ${requireIncremental}; this Goggles 2 reports ${build}.`);
  return { incremental: build, abi, sdk: Number(sdk) };
}

export async function g2LockTool(dev: Pick<Device, "sh">) {
  const r = await dev.sh("if command -v flock >/dev/null 2>&1; then echo flock; elif busybox --list 2>/dev/null | grep -qx flock; then echo busybox; fi");
  const tool = r.out.trim();
  if (r.code || (tool !== "flock" && tool !== "busybox"))
    throw new Error("G2 Analog needs flock or BusyBox with flock to protect the running receiver.");
  return tool === "busybox" ? "busybox flock" : "flock";
}

export function g2Installer(dev: Pick<Device, "sh" | "push">, sha: string) {
  if (!/^[0-9a-f]{64}$/.test(sha)) throw new Error("No G2 receiver in this build.");
  const file = shq(receiver.prefix + sha);
  const regular = (p: string) => `test -f ${p} && test ! -L ${p} && test "$(stat -c %h ${p})" = 1`;
  const matches = (p: string) => `${regular(p)} && test "$(sha256sum < ${p} | cut -c1-64)" = ${sha}`;
  const verify = (p: string) => `${matches(p)} && test -x ${p}`;

  async function checkTarget() {
    return (await g2Target(dev)).incremental;
  }

  async function inspect() {
    const incremental = await checkTarget();
    const r = await dev.sh(`if test ! -e ${file} && test ! -L ${file}; then echo absent; else ${verify(file)} && echo verified; fi && ` +
      "if command -v flock >/dev/null 2>&1; then echo flock; elif busybox --list 2>/dev/null | grep -qx flock; then echo busybox; fi");
    const [state, tool] = r.out.trim().split(/\r?\n/);
    if (r.code || (state !== "absent" && state !== "verified"))
      throw new Error("Cannot verify the G2 receiver. No file was replaced.");
    if (tool !== "flock" && tool !== "busybox")
      throw new Error("G2 Analog needs flock or BusyBox with flock to protect the running receiver.");
    return { installed: state === "verified", incremental, lock: tool === "busybox" ? "busybox flock" : "flock" };
  }

  // FD 9 survives exec. An exclusive change must hold the same inode as the
  // path, even if another tab replaced the file between open and flock.
  function locked(p: string, lock: string, exclusive: boolean, action: string) {
    return `(${regular(p)} && exec 9<${p} && ${lock} -${exclusive ? "x" : "s"} -n 9 && test ${p} -ef /proc/self/fd/9 && ${action})`;
  }

  async function bench(path: string, lock: string) {
    const result = await dev.sh(locked(path, lock, false, `${verify(path)} && exec ${path} bench`));
    const lines = result.out.trim().split(/\r?\n/);
    if (result.code || lines.length !== rates.length || !rates.every((rate, i) => {
      const m = /^SYNTHETIC rate=(\d+) PAL=(\d+) decode_ms=\d+ input_ms=1000$/.exec(lines[i]);
      return m && Number(m[1]) === rate && Number(m[2]) >= 40;
    })) throw new Error("G2 synthetic video test failed.");
  }

  return {
    async status() {
      const { installed, incremental } = await inspect();
      return { installed, incremental };
    },
    async install(binary: Uint8Array) {
      if (!binary.length || await sha256Hex(binary) !== sha) throw new Error("G2 receiver checksum mismatch. Reload the page.");
      const { installed, lock } = await inspect();
      if (installed) return bench(file, lock);
      const tmp = receiver.prefix + crypto.randomUUID() + ".part";
      const stage = shq(tmp);
      let published = false;
      try {
        await dev.push(tmp, binary, 0o600);
        await checkTarget();
        if ((await dev.sh(`${matches(stage)} && chmod 700 ${stage} && test -x ${stage}`)).code)
          throw new Error("G2 upload verification failed.");
        await bench(stage, lock);
        await checkTarget();
        // mv -n can report success when a concurrent install won the race.
        const r = await dev.sh(locked(stage, lock, true, `${verify(stage)} && test ! -e ${file} && test ! -L ${file} && ` +
          `mv -n ${stage} ${file} && test ! -e ${stage}`));
        published = !r.code && (await inspect()).installed;
        if (!published) throw new Error("Could not confirm G2 receiver installation.");
      } finally {
        if (!published) {
          await checkTarget();
          const cleanup = locked(stage, lock, true, `rm ${stage}`);
          if ((await dev.sh(`if test -e ${stage}; then ${cleanup}; fi`)).code)
            throw new Error("Could not remove the temporary G2 file.");
        }
      }
    },
    async command(args: G2Command) {
      if (!allowed(args)) throw new Error("Unsupported G2 receiver command.");
      const options = args.map(shq).join(" ");
      const { installed, lock } = await inspect();
      if (!installed) throw new Error("Install the G2 receiver first.");
      return locked(file, lock, false, `${verify(file)} && exec ${file} ${options}`);
    },
    async remove() {
      const { installed, lock } = await inspect();
      if (!installed) return;
      // A manually launched copy of this exact file may not hold our lock.
      const idle = `for p in /proc/[0-9]*/exe; do if test "$p" -ef ${file}; then exit 1; fi; done`;
      const r = await dev.sh(locked(file, lock, true, `${verify(file)} && ${idle} && rm ${file}`));
      if (r.code || (await inspect()).installed)
        throw new Error("Could not remove the G2 receiver. Stop any running session and retry.");
    },
  };
}
