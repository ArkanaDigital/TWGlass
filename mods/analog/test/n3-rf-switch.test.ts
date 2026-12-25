import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { chmodSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { test } from "node:test";
import { tmpDir } from "../../../host/leftovers.ts";

// The goggles' shell (mksh) reads its console with a time limit in fractions of a second; bash can since version 4.
const skip = spawnSync("bash", ["-c", "((BASH_VERSINFO[0] >= 4))"]).status !== 0 && "needs bash 4 or later";

// The radio's words as its loader has them after the images
const STOCK: Record<string, string> = {
  "0x88c": "00028781", "0x71047e3c": "0a8009eb", "0x73029da4": "f0f1fbb0", "0x73029d94": "09122217",
  "0x73052e1c": "f0084620", "0x70003bc4": "bf30ff2b", "0x70003bc8": "0000e7fd",
};

// Echoes every command, answers it, then a new line and "] ". Answers to dw come late.
const loaderScript = (dir: string, words: Record<string, string>) => `exec 3<>${dir}/out 4<>${dir}/in
declare -A m=(${Object.entries(words).map(([a, w]) => `[${a}]=${w}`).join(" ")})
printf 'welcome to lk [ok]\\r\\n\\r\\n] ' >&4
while IFS= read -r -d $'\\r' c <&3; do
  printf '%s\\r\\n' "$c" >&4
  set -- $c
  case "\${1-}" in
    dw) sleep 0.03; line="$2:"
        for ((i = 0; i < $3; i += 4)); do printf -v a '0x%x' $(($2 + i)); line+=" \${m[$a]-00000000}"; done
        printf '%s \\r\\n' "$line" >&4 ;;
    mw) printf -v a '0x%x' $(($2)); m[$a]=\${3#0x}; echo "$a \${3#0x}" >> ${dir}/written ;;
    mb|mc) echo "$c" >> ${dir}/written ;;
  esac
  printf '] ' >&4
done
`;

function goggles(words: Record<string, string>) {
  const dir = tmpDir("tg-n3-switch-"), at = (p: string) => join(dir, p);
  for (const d of ["bin", "usb/1-1", "gpio0", "data", "o", "vendor/modem_firmware/sparrow2"]) mkdirSync(at(d), { recursive: true });
  spawnSync("mkfifo", [at("in"), at("out")]);
  const program = (name: string, body: string) => {
    writeFileSync(at(name), `#!/usr/bin/env bash
usb() { cd ${dir}/usb/1-1; echo $1 > idVendor; echo $2 > idProduct; echo 1 > busnum; echo 7 > devnum; }
[ ! -e ${dir}/o/rfpu ] || head -n 1 ${dir}/o/rfpu >> ${dir}/boxes
${body}
`);
    chmodSync(at(name), 0o755);
  };
  program("bin/setprop", `echo "$1=$2" >> ${dir}/props; if [ "$2" = 0 ]; then usb 2ca3 0040; else usb 2ca3 1020; fi`);
  program("bin/getprop", `case "$1" in ro.product.device) echo e3t_zv300 ;; init.svc.dji_sdrs_agent) echo stopped ;; esac`);
  program("bin/usleep", "sleep 0.01");
  program("bin/stty", "");
  program("bin/stat", `wc -c < "\${@: -1}" | tr -d ' '`);
  program("vendor/s2_usb3_ctl", `[ -e ${dir}/hooked ]`);
  // The loader's own messages arrive between two commands. The first image sent again starts the program.
  program("vendor/die_probe", `case "$2" in
  brload) usb 18d1 d00d; echo "brload OK" ;;
  *) printf '\\r\\nflash [%s] done\\r\\n' "$3" > ${dir}/in; echo "$2 $3" >> ${dir}/sent; echo OKAY
     if [ "$(grep -c "flash modem-sparrow-dsp" ${dir}/sent)" = 2 ]; then touch ${dir}/hooked; usb 2ca3 1020; fi ;;
esac`);
  for (const f of ["n3_cp", "n3_zero_seize"]) writeFileSync(at(`data/${f}`), "");
  writeFileSync(at("data/s2_ap_hook_cp.bin"), Buffer.alloc(24000));
  writeFileSync(at("data/s2_cp_hook_n3.bin"), Buffer.alloc(6000));
  writeFileSync(at("gpio0/value"), "1");
  // Two pipes in place of the console, folders of this test in place of the goggles'
  let script = readFileSync("mods/analog/n3/analog-n3/sdr/s2_rf_switch.sh", "utf8");
  for (const [from, to] of [["exec 3<>/dev/ttyS1", `exec 3<>${dir}/in 4<>${dir}/out`], [`"$1$CR" >&3`, `"$1$CR" >&4`],
    ["/data/local/tmp/odji", at("data")], ["/data/local/tmp/o", at("o")], ["/sys/bus/usb/devices", at("usb")],
    ["/sys/class/gpio", dir], ["/vendor/", `${dir}/vendor/`]]) {
    assert.ok(script.includes(from!), `the script no longer has ${from}`);
    script = script.replaceAll(from!, to!);
  }
  writeFileSync(at("switch.sh"), script);
  const loader = spawn("bash", ["-c", loaderScript(dir, words)], { stdio: "ignore" });
  const run = (...action: string[]) => {
    const r = spawnSync("bash", [at("switch.sh"), ...action], { encoding: "utf8", timeout: 60_000,
      env: { ...process.env, PATH: `${at("bin")}:${process.env.PATH}` } });
    return { status: r.status, log: r.stdout + r.stderr };
  };
  const lines = (f: string) => existsSync(at(f)) ? readFileSync(at(f), "utf8").trim().split("\n") : [];
  return { run, lines, at, there: (f: string) => existsSync(at(f)), stop: () => loader.kill() };
}

test("the N3 radio start waits for the loader's answers and writes every word", { skip }, () => {
  const g = goggles(STOCK);
  try {
    const { status, log } = g.run("setup");
    assert.equal(status, 0, log);
    const written = g.lines("written");
    for (const w of ["0x890 00051001", "0x71047e3c 0adf08ec", "0x71047e40 00537924", "0x73029da4 bf002000", "0x73029d94 22012217", "0x73068000 c024f8df",
      "0x7306802c 73200000", "0x73052e1c f0154620", "0x73052e20 b015f8ef", "0x70003bc4 f06aff2b", "0x70003bc8 0000bc9b",
      "mb 0x6110bcc9 0x57", "mb 0x6110bcd1 0x06", "mc 0x61128000 0x51000 0x6000", "mc 0x61128000 0x7006e500 0x1780"])
      assert.ok(written.includes(w), `not written: ${w}\n${written.join("\n")}\n${log}`);
    assert.match(log, /search_slot applied[^]*search_gain applied/);
    assert.match(log, /idle readback: .*f06aff2b/);
    assert.equal(g.lines("sent").length, 15);      // 12 images, two add-ons, and the image that starts the program
    for (const box of g.lines("boxes")) assert.match(box, /^SETUP\|\d+\|Starting Analog\|[^|]+\|Analog FPV$/);
    assert.ok(!g.there("o/rfpu") && !g.there("o/rf-switch.lock"));
  } finally { g.stop(); }
});

test("the N3 radio start writes nothing to an unknown radio program and goes back to DJI's", { skip }, () => {
  const g = goggles({ ...STOCK, "0x88c": "deadbeef" });
  try {
    const { status, log } = g.run("setup", "HDZero");
    assert.equal(status, 1, log);
    assert.match(g.lines("boxes")[0]!, /^SETUP\|8\|Starting HDZero\|[^|]+\|HDZero FPV$/);
    assert.equal(g.lines("boxes").at(-1), "ERROR|0|HDZero could not start|Returning to DJI video|HDZero FPV");
    assert.match(log, /OMC slot check failed[^]*stock 2ca3:1020 is back/);
    assert.deepEqual(g.lines("written"), ["mb 0x6110bcc9 0x57"]);
    assert.equal(g.lines("props").at(-1), "dji.sdrs_agent_service=1");
  } finally { g.stop(); }
});

test("the N3 radio's return to DJI fails when the radio did not reset, and DJI's service starts all the same", { skip }, () => {
  const g = goggles(STOCK);
  try {
    assert.equal(g.run("setup", "HDZero").status, 0);
    assert.ok(g.lines("written").includes("0x71047e40 005376ee"), "HDZero tunes as Analog does");
    rmSync(g.at("gpio0/value"));
    mkdirSync(g.at("gpio0/value"));      // cannot be written
    const { status, log } = g.run("revert");
    assert.equal(status, 1, log);
    assert.match(log, /the radio did not reset/);
    assert.equal(g.lines("props").at(-1), "dji.sdrs_agent_service=1");
    assert.ok(!g.there("o/rfpu") && !g.there("o/rf-switch.lock"));
  } finally { g.stop(); }
});
