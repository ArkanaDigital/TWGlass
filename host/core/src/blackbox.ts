// How a stock Goggles N3 is given root ADB before any install: the stock log-export
// handler of `dji_blackbox`. It takes a client string from the request and runs it
// through `busybox df | grep <string>` with system() as root in `dji_services`; the
// string is not quoted, so a `;` ends the grep and the rest is a shell command. The
// open projects use the same handler (OpenDJI's exp_blackbox_rce.py, cited in
// THIRD-PARTY-NOTICES); the frame values come from the contract, not from here.
//
// Replies carry the handler's answer as the one-byte payload:
//   0xe8 the shell ran and grep found nothing, 0x00 system() returned 0,
//   0xd7 the exporter is busy, 0xe0 no handler at that (cmd_set, cmd_id);
//   any other byte is an answer this code does not know, and counts as a failure.
import type { RootTarget } from "./targets.ts";

/** A client string for the handler: the export request's header, the string, a NUL. */
export function clientStringPayload(target: RootTarget, client: string): number[] {
  const bytes = new TextEncoder().encode(client);
  if (bytes.length > (target.string_max ?? 254))
    throw new Error(`the N3 command is ${bytes.length} bytes; the log-export handler takes at most ${target.string_max ?? 254}`);
  return [0x01, 0x02, 0x00, bytes.length & 0xff, ...bytes, 0x00];
}

/** Prefix a command so the handler's `busybox df | grep` has an argument to fail on and
 *  the shell reaches our command. `dedup_prefix` is the contract's "foo;". */
export function prefixed(target: RootTarget, command: string): string {
  return `${target.dedup_prefix ?? "foo;"}${command}`;
}

/** The session command: root adbd, then the gadget back with ADB in the configuration
 *  (`none` first, as DJI's own setup_usb.sh does; the service that runs this is not in
 *  adbd's cgroup, so it survives the stop). */
export function adbCommand(target: RootTarget): string {
  return prefixed(target,
    `setprop service.adb.root 1; setprop sys.usb.config none; sleep 1; setprop sys.usb.config ${target.adb_config}`);
}

export type RootReply = "ran" | "busy" | "absent" | "failed" | "silent";

/** The one-byte reply of the handler as a result. `silent` is no matching frame at all,
 *  which on this handler means the interface stopped answering (see docs/safety.md). */
export function classify(payload: Uint8Array | null): RootReply {
  if (!payload?.length) return "silent";
  switch (payload[0]) {
    case 0xe8: return "ran";
    case 0x00: return "ran";
    case 0xd7: return "busy";
    case 0xe0: return "absent";
    default: return "failed";
  }
}

/** Why a reply is not a success, in the words the caller shows. */
export function replyNote(reply: RootReply): string {
  switch (reply) {
    case "ran": return "the handler ran the command";
    case "busy": return "the log exporter is busy (another export is running); power-cycle the goggles and retry";
    case "absent": return "this firmware has no log-export handler at that command; ADB was not enabled";
    case "failed": return "the handler ran the command but it returned an error";
    case "silent": return "the goggles did not answer on the log-export interface; power-cycle and retry";
  }
}
