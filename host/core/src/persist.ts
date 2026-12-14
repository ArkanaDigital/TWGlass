// Keeping root ADB on a Goggles N3 after a reboot, without touching a partition.
//
// init runs `upgrade_test load_cmd` on every boot: it reads a saved command line from
// /cache/upgrade_test, deletes the two files and runs the string as root in
// u:r:start_dji_system:s0 (docs/safety.md, "Boot start"). TWGlass's own boot start plants
// a fixed command there from `tgd`; the N3 has no tgd install, so this writes a small
// script in the same directory that re-arms the trigger itself and switches the USB
// gadget to the ADB configuration. Everything it writes stays under /cache/upgrade_test
// (derived state) plus its log in /data/local/tmp.
//
// The saved command carries the marker tgd looks for, which is not TWGlass's own payload:
// `tgd arm` therefore leaves this trigger alone instead of overwriting or removing it.
import { device, devPath } from "./contract.ts";
import { shOk, shq, type Device } from "./device.ts";
import type { RootTarget } from "./targets.ts";
import { replyNote, type RootReply } from "./blackbox.ts";

/** The saved command the stock reader runs, before its first `;`-free line ends. */
export function savedCommand(root: RootTarget): string {
  if (!root.script) throw new Error("the contract's N3 root entry has no persistence script name");
  return `${device.paths.shell} ${devPath("cache_dir", root.script)} # ${device.init.payload_marker}`;
}

/** The two trigger files: the tag names the block's length, the block holds the command. */
export function triggerFiles(root: RootTarget): { block: Uint8Array; tag: Uint8Array } {
  const cmd = savedCommand(root);
  const block = new TextEncoder().encode(cmd);
  const tag = new TextEncoder().encode(`upgrade_tag:${device.init.cache_tag_key}\nvalue:0x${block.length.toString(16)}\n`);
  return { block, tag };
}

/** The script the trigger runs. Re-arm must wait until the stock reader has deleted the
 *  pair (it does that before running this); ADB is set after setup_usb.sh's own one-shot
 *  configuration of this boot. Both run in the background so the reader returns at once. */
export function bootScript(root: RootTarget): string {
  const cache = device.paths.cache_dir;
  const cmd = savedCommand(root);
  return `#!/system/bin/sh
# Root ADB after a normal boot, planted by \`tg adb --persist\`; \`tg adb --remove\` deletes it.
# Re-arms the /cache/upgrade_test trigger the stock reader consumed and switches the
# USB gadget to the ADB configuration. No partition is written.

LOG=${shq(root.log ?? "/data/local/tmp/twglass-boot.log")}
log() { echo "$(date +%s) $1" >> "$LOG" 2>/dev/null; }

# 1) The stock reader deleted both files before running this: put them back.
(
  sleep 8
  CMD=${shq(cmd)}
  LEN=$(printf '%s' "$CMD" | busybox wc -c | tr -d '[:space:]')
  printf '%s' "$CMD" > ${cache}/${device.files.cache_block}
  printf 'upgrade_tag:%s\\nvalue:0x%x\\n' ${shq(device.init.cache_tag_key)} "$LEN" > ${cache}/${device.files.cache_tag}
  sync
  log rearmed
) </dev/null >/dev/null 2>&1 &

# 2) ADB, unless this boot already has it.
(
  sleep 6
  case "$(getprop sys.usb.config)" in
    *adb*) log "adb already on: $(getprop sys.usb.config)" ;;
    *)
      setprop service.adb.root 1
      setprop sys.usb.config none
      sleep 1
      setprop sys.usb.config ${root.adb_config}
      sleep 1
      log "adb $(getprop sys.usb.config)"
      ;;
  esac
) </dev/null >/dev/null 2>&1 &
`;
}

const cachePath = (name: string) => `${device.paths.cache_dir}/${name}`;

/** Where the host stages the three files before the handler copies them into /cache. */
const scratchPath = (root: RootTarget, name: string) => `${root.scratch}/${name}`;

function scratch(root: RootTarget): string {
  if (!root.scratch) throw new Error("the contract's N3 root entry has no scratch directory");
  return root.scratch;
}

/** What is installed now, as the goggles report it. */
export interface PersistState {
  script: boolean;
  /** the block holds our command, so the next boot re-arms and enables ADB */
  trigger: boolean;
  /** a saved command that is not ours is pending (a DJI upgrade_test resume) */
  foreign: boolean;
  log: string;
}

export async function persistState(dev: Device, root: RootTarget): Promise<PersistState> {
  const cmd = savedCommand(root);
  const want = triggerFiles(root).tag;
  const blockPath = cachePath(device.files.cache_block), tagPath = cachePath(device.files.cache_tag);
  const exists = async (p: string) => (await dev.sh(`[ -f ${shq(p)} ] && echo yes`)).out.trim() === "yes";
  const read = async (p: string) => (await dev.sh(`cat ${shq(p)} 2>/dev/null`)).out;
  const block = (await exists(blockPath)) ? await read(blockPath) : "";
  const tag = (await exists(tagPath)) ? await read(tagPath) : "";
  const ours = block === cmd && tag === new TextDecoder().decode(want);
  const tail = await dev.sh(`tail -n 3 ${shq(root.log ?? "/data/local/tmp/twglass-boot.log")} 2>/dev/null`).catch(() => null);
  return {
    script: await exists(cachePath(root.script!)),
    trigger: ours,
    foreign: block.length > 0 && !ours,
    log: (tail?.out ?? "").trim(),
  };
}

export interface PersistOpts {
  dev: Device;
  /** run a command through the N3 log-export handler (N3Root.run) */
  run: (command: string) => Promise<RootReply>;
  log: (s: string) => void;
}

/** Stage the script and the tag pair, then let the handler copy them into place. The
 *  handler's command line is one frame, so the copies are split over two short commands. */
export async function installPersist(opts: PersistOpts, root: RootTarget): Promise<PersistState> {
  const { dev, run, log } = opts;
  const dir = scratch(root);
  const files = triggerFiles(root);
  log(`staging in ${dir}`);
  await shOk(dev, `umask 022; mkdir -p ${shq(dir)} && [ ! -L ${shq(dir)} ]`);
  await dev.push(scratchPath(root, root.script!), new TextEncoder().encode(bootScript(root)), 0o755);
  await dev.push(scratchPath(root, "block"), files.block, 0o644);
  await dev.push(scratchPath(root, "tag"), files.tag, 0o644);

  const cache = device.paths.cache_dir;
  const script = cachePath(root.script!);
  log("installing the boot-ADB script and trigger through the log-export handler");
  let reply = await run(`mkdir -p ${cache}; cp ${scratchPath(root, root.script!)} ${script}; chmod 755 ${script}`);
  if (reply !== "ran") throw new Error(`the handler did not install the script: ${replyNote(reply)}`);
  reply = await run(`cp ${scratchPath(root, "block")} ${cachePath(device.files.cache_block)}; cp ${scratchPath(root, "tag")} ${cachePath(device.files.cache_tag)}; sync`);
  if (reply !== "ran") throw new Error(`the handler did not arm the trigger: ${replyNote(reply)}`);

  const syntax = await dev.sh(`${device.paths.shell} -n ${shq(script)}`);
  if (syntax.code !== 0) throw new Error(`the installed script does not parse: ${syntax.out.trim().slice(-300)}`);
  const state = await persistState(dev, root);
  if (!state.script || !state.trigger)
    throw new Error(`the trigger did not land (script ${state.script ? "ok" : "missing"}, trigger ${state.trigger ? "ok" : "missing; another saved command may be pending"})`);
  log(`armed: ${script}`);
  return state;
}

/** Remove what installPersist wrote. A saved command that is not ours is left alone
 *  (it belongs to DJI's upgrade_test resume), as `tgd` does. */
export async function removePersist(opts: PersistOpts, root: RootTarget): Promise<PersistState> {
  const { dev, run, log } = opts;
  const cache = device.paths.cache_dir;
  const state = await persistState(dev, root);
  const script = cachePath(root.script!);
  if (state.foreign) {
    log("a saved command that is not ours is pending; leaving the trigger alone");
    const reply = await run(`rm -f ${script}`);
    if (reply !== "ran") throw new Error(`the handler did not remove the script: ${replyNote(reply)}`);
  } else {
    const reply = await run(`rm -f ${script} ${cachePath(device.files.cache_block)} ${cachePath(device.files.cache_tag)}; sync`);
    if (reply !== "ran") throw new Error(`the handler did not remove the trigger: ${replyNote(reply)}`);
  }
  const after = await persistState(dev, root);
  if (after.script || after.trigger) throw new Error("the boot-ADB files are still there");
  log("removed");
  return after;
}
