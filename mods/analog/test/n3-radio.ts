// Builds the N3 daemon's own code around a test, with n3-radio.c in place of the system calls and the radio.
import { execFileSync } from "node:child_process";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { targets } from "../../../host/core/src/targets.ts";
import { ccSanitized } from "../../../host/testing.ts";

const SDR = "mods/analog/n3/analog-n3/sdr";

/** @param test C file with main(int, char **), compiled behind the daemon's functions */
export function buildWithRadio(dir: string, test: string, flags: string[] = []): string {
  const daemon = readFileSync(join(SDR, "s2_sdr_daemon.c"), "utf8");
  const swap = (s: string, from: string | RegExp, to: string) => {
    const next = s.replace(from, to);
    if (next === s) throw new Error(`the N3 daemon no longer has ${from}`);
    return next;
  };
  let c = daemon.slice(0, daemon.indexOf("/* ---- Main entry point ---- */"));
  c = swap(c, /static inline s64 sc6\([^)]*\)\n\{[\s\S]*?\n\}\n/, "s64 sc6(u64, u64, u64, u64, u64, u64, u64);\n#include \"n3-radio.h\"\n");
  c = swap(c, /__asm__ volatile\s*\((?:[^()"]|"(?:[^"\\]|\\.)*"|\([^()]*\))*\);/g, ";");
  c = swap(c, /naked, |, section\("[^"]*"\)/g, "");
  c = swap(c, "static int run_rf_switch(const char *action)\n{", "static int run_rf_switch(const char *action)\n{\n    return radio_switch(action);\n}\nint unused_switch(const char *action)\n{");
  c = swap(c, "static int ensure_analog_rf(int *fdp)\n{", "static int ensure_analog_rf(int *fdp)\n{\n    g_n3_0900 = 1;\n    return radio_setup(fdp);\n}\nint unused_setup(int *fdp)\n{");
  c = c.replaceAll("/data/local/tmp/odji", dir).replaceAll("/tmp/odji-sdr-shm.bin", join(dir, "shm"));
  const src = join(dir, "daemon.c"), radio = join(dir, "radio.o"), bin = join(dir, "daemon");
  // The daemon has its own struct timespec, and glibc's stdlib.h brings another.
  writeFileSync(src, `${c}\n#define timespec host_timespec\n#include ${JSON.stringify(join(process.cwd(), test))}\n`);
  const cvbs = ["cvbs", "cvbs_sync", "cvbs_line", "cvbs_field"].map(f => join(SDR, "cvbs", `${f}.c`));
  execFileSync("cc", ["-c", "-O1", "-std=gnu11", "-Wall", "-Wextra", "-o", radio, "mods/analog/test/n3-radio.c"], { stdio: "inherit" });
  ccSanitized(bin, src, ["-O1", "-std=gnu11", "-w", "-fno-builtin", `-DN3_SPECTRUM_MS=${targets.zv300.analog.menu.spectrumMs}`, ...flags, "-I", "mods/analog/test", "-I", SDR], [...cvbs, radio, "-lm"]);
  return bin;
}

const { fifo, channelMHz, setupMs, stalledMs } = targets.zv300.hdzeroReplay;
/** The receiver build's flags. A stub of search.h and the channels come from `dir`. */
export const hdzeroFlags = (dir: string) => ["-DN3_HDZERO_IQP", "-I", dir, "-I", "mods/hdzero/n3",
  `-DN3_IQP_FIFO=${JSON.stringify(join(dir, "fifo"))}`, `-DN3_CHANNEL_MHZ=${channelMHz}`, `-DN3_SETUP_MS=${setupMs}`,
  `-DN3_BENCH_MS=${targets.zv300.analog.decoder.panel.benchMs}`, `-DN3_STALLED_MS=${stalledMs}`];
