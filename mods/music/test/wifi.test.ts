// The way to the goggles' Wi-Fi (src/wifi.c) with a stand-in for the Network mod's program, which does and says what
// mods/network/README.md ("Asking for a link") promises.
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { hostC, linuxC } from "../../../host/testing.ts";
import { tmpDir } from "../../../host/leftovers.ts";

const { after, before, test } = hostC;

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "../../..");
const TMP = tmpDir("music-wifi-"), BIN = join(TMP, "wifi"), NETWORK = join(TMP, "network");
before(() => {
  execFileSync("cc", [...process.env.TG_ASAN === "1" ? ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] : [], "-O1", "-Wall", "-Wextra", "-std=gnu11", "-DTG_HOST",
    "-I", join(HERE, "../gen"), "-I", join(ROOT, "device/sdk"), "-I", join(ROOT, "device/runtime/common"), "-o", BIN, join(HERE, "wifi_driver.c"), join(HERE, "../src/wifi.c"),
    join(ROOT, "device/runtime/common/tgc.c"), "-lm"]);
  // $JOIN and $HOTSPOT: what `up` and `up hotspot` do: up, there (someone else's), slow, or the reason they fail for
  writeFileSync(NETWORK, `#!/bin/sh
echo "$*" "$TG_MOD_ID" "\${TG_RUN_DIR##*/}" "\${TG_CONFIG_FILE##*/}" >> "$CALLS"
state="$TG_RUN_DIR/network.state"
its() { sed -n "s/^$1=//p" "$state"; }
keep() {
  sleep 30 </dev/null >/dev/null 2>&1 & holder=$!
  start=$(sed 's/.*) //' /proc/$holder/stat | cut -d' ' -f20)
  printf 'state=%s\\nmode=%s\\npid=%s\\nstart=%s\\nssid=%s\\naddress=%s\\n' $1 $mode $holder $start $name $address > "$state"
}
[ "$1" = down ] && { [ "$2" = "--holder=$(its pid):$(its start)" ] && kill $(its pid) && rm "$state"; exit 0; }
[ "$2" = hotspot ] && does="$HOTSPOT" mode=hotspot name=tinkerglass address=192.168.4.1 || { does="$JOIN" mode=join name=Home address=192.168.1.7; }
# not asked by Music: what its keeper does when its settings change, and what someone else may do
[ "$1" = anew ] && { [ -f "$state" ] && kill $(its pid); [ "$2" = off ] && rm "$state" || keep "$2"; exit 0; }
case "$does" in
up|there)
  keep up
  cat "$state"
  [ "$does" = up ] && echo changed=1 || echo changed=0;;
slow)
  trap 'echo undone >> "$CALLS"; exit 1' TERM
  sleep 30 & wait;;
*)
  sleep 0.1
  echo "network: starting" >&2
  echo "network: $does" >&2
  exit 1;;
esac
`, { mode: 0o755 });
});
after(() => rmSync(TMP, { recursive: true, force: true }));

function goggles(does: { join?: string; hotspot?: string; without?: boolean }, ...steps: string[]) {
  const dir = mkdtempSync(join(TMP, "g-")), calls = join(dir, "calls"), config = join(dir, "data/tinkerglass/config");
  for (const its of [config, join(dir, "run/music"), join(dir, "run/network")]) mkdirSync(its, { recursive: true });
  writeFileSync(join(config, "network.conf"), "ap_psk=a word of its own\n");
  const said = execFileSync(BIN, steps, { env: { PATH: process.env.PATH, CALLS: calls, JOIN: does.join ?? "", HOTSPOT: does.hotspot ?? "", TG_MOD_ID: "music",
    TG_ROOT: dir, TG_RUN_DIR: join(dir, "run/music"), TG_CONFIG_FILE: join(config, "music.conf"), TG_NETWORK_BIN: does.without ? join(dir, "nothing") : NETWORK } }).toString().trimEnd().split("\n");
  return { said, calls: existsSync(calls) ? readFileSync(calls, "utf8").trimEnd().split("\n").map((l) => l.replace(/=\d+:\d+/, "=its holder")) : [] };
}
const ASKED = " network network network.conf";

test("neither the set network nor the goggles' own Wi-Fi: both are tried once, and OK begins anew", () => {
  const g = goggles({ join: "\"Home\" did not take the password", hotspot: "the radio does not answer" }, "on", "settled", "on", "settled");
  assert.deepEqual(g.said, ["starting|||||", "starting|||||\"Home\" did not take the password", "failed|||||The radio does not answer",
    "starting|||||", "starting|||||\"Home\" did not take the password", "failed|||||The radio does not answer"]);
  assert.deepEqual(g.calls, [`up${ASKED}`, `up hotspot${ASKED}`, `up${ASKED}`, `up hotspot${ASKED}`]);
});

test("without the Network mod it is told what to install; closed while it starts, that is undone", () => {
  assert.deepEqual(goggles({ without: true }, "on", "settled").said, ["starting|||||", "failed|||||Install the Network mod too: it brings the goggles' Wi-Fi."]);
  assert.deepEqual(goggles({ join: "slow", hotspot: "up" }, "on", "wait=500", "off", "settled"), { said: ["off|||||"], calls: [`up${ASKED}`, "undone"] });
});

linuxC.test("a link it has brought up is given back, someone else's is left", () => {
  assert.deepEqual(goggles({ join: "up" }, "on", "settled", "off", "settled"), { said: ["starting|||||", "on||Home||192.168.1.7|", "off|||||"], calls: [`up${ASKED}`, `down --holder=its holder${ASKED}`] });
  assert.deepEqual(goggles({ join: "there" }, "on", "settled", "off"), { said: ["starting|||||", "on||Home||192.168.1.7|"], calls: [`up${ASKED}`] });
});

linuxC.test("its settings are changed meanwhile, so that another process keeps it: that one is ours too; what comes up after it was off is not", () => {
  const begins = ["starting|||||", "on||Home||192.168.1.7|"];
  assert.deepEqual(goggles({ join: "up" }, "on", "settled", "anew=starting", "look", "anew=up", "look", "off", "look"), { said: [...begins, ...begins, "off|||||"],
    calls: [`up${ASKED}`, `anew starting${ASKED}`, `anew up${ASKED}`, `down --holder=its holder${ASKED}`] });
  assert.deepEqual(goggles({ join: "up" }, "on", "settled", "anew=off", "look", "anew=up", "look", "off", "look").said, [...begins, "off|||||", begins[1]]);
});

linuxC.test("a network that does not take the goggles: their own Wi-Fi, with its name and password", () => {
  const g = goggles({ join: "\"Home\" is there, but its router does not let the goggles in", hotspot: "up" }, "on", "settled", "off");
  assert.deepEqual(g.said, ["starting|||||", "starting|||||\"Home\" is there, but its router does not let the goggles in", "on|its own|tinkerglass|a word of its own|192.168.4.1|"]);
  assert.deepEqual(g.calls, [`up${ASKED}`, `up hotspot${ASKED}`, `down --holder=its holder${ASKED}`]);
});
