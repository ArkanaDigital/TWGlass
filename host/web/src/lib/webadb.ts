// The goggles over WebUSB: ya-webadb for ADB, implementing the host core's
// Device interface. Also exposes the raw Adb for mod panels (PTY) and the USBDevice (the
// control link and the video interface, claimed per interface next to ADB's).
import { Adb, AdbDaemonTransport } from "@yume-chan/adb";
import AdbWebCredentialStore from "@yume-chan/adb-credential-web";
import { AdbDaemonWebUsbDevice, AdbDaemonWebUsbDeviceManager, type AdbDaemonWebUsbConnection } from "@yume-chan/adb-daemon-webusb";
import { ConcatBufferStream, ReadableStream } from "@yume-chan/stream-extra";
import { device as contract, type FirmwareInfo } from "#core/contract.ts";
import { rootTarget, targets } from "#core/targets.ts";
import { N3Root } from "#core/usb.ts";
import { parseRc, sleep, wrapRc, type Device, type ShellResult } from "#core/device.ts";
import { connected } from "#core/selinux.ts";

const filters = [{ vendorId: contract.usb.vid }];

/** Logical buttons understood by the G2 receiver, independent of physical input devices. */
export type G2Press = (button: "U" | "D" | "L" | "R" | "O" | "B") => void;

function manager() {
  const m = AdbDaemonWebUsbDeviceManager.BROWSER;
  if (!m) throw new Error("WebUSB is not available in this browser (use Chrome or Edge)");
  return m;
}

export function sameUsbDevice(a: USBDevice, b: USBDevice): boolean {
  return a === b || (!!a.serialNumber && a.vendorId === b.vendorId && a.serialNumber === b.serialNumber);
}

export async function grantedAdbDevice(expected?: USBDevice): Promise<AdbDaemonWebUsbDevice | undefined> {
  const devices = await manager().getDevices({ filters });
  if (!expected) return devices[0];
  const same = devices.find((d) => d.raw === expected);
  if (same) return same;
  const matches = devices.filter((d) => sameUsbDevice(d.raw, expected));
  return matches.length === 1 ? matches[0] : undefined;
}

/** How long adbd gets to answer the CNXN (it answers in milliseconds when it answers at all). */
export const HANDSHAKE_MS = 5000;

class HandshakeTimeout extends Error {}

async function claim(d: AdbDaemonWebUsbDevice): Promise<AdbDaemonWebUsbConnection> {
  try {
    return await d.connect();
  } catch (e) {
    if (e instanceof AdbDaemonWebUsbDevice.DeviceBusyError)
      throw new Error("The goggles' ADB is in use by another program; close it, then Connect again:\n" +
        "- an adb server: run adb kill-server (Android Studio and scrcpy start one)\n" +
        "- another tab or window with this app");
    throw e;
  }
}

async function handshake(d: AdbDaemonWebUsbDevice, connection: AdbDaemonWebUsbConnection): Promise<Adb> {
  const auth = AdbDaemonTransport.authenticate({
    serial: d.serial,
    connection,
    credentialStore: new AdbWebCredentialStore("tinkerglass"),
  });
  auth.catch(() => {});   // after a timeout it fails once the device is closed: nobody waits for it
  let timer: ReturnType<typeof setTimeout> | undefined;
  const late = new Promise<never>((_, reject) => { timer = setTimeout(() => reject(new HandshakeTimeout()), HANDSHAKE_MS); });
  try {
    return new Adb(await Promise.race([auth, late]));
  } finally {
    clearTimeout(timer);
  }
}

async function open(d: AdbDaemonWebUsbDevice): Promise<Adb> {
  try {
    return await handshake(d, await claim(d));
  } catch (e) {
    if (!(e instanceof HandshakeTimeout)) throw e;
  }
  // Seen on hardware: after this page closed an ADB session, adbd left the next CNXN
  // unanswered (adb on the PC then showed the goggles offline until `adb reconnect`). Close,
  // open again and clear both endpoints' halt, which also resets their data toggles.
  await d.raw.close().catch(() => {});
  const connection = await claim(d);
  await d.raw.clearHalt("in", connection.inEndpoint.endpointNumber);
  await d.raw.clearHalt("out", connection.outEndpoint.endpointNumber);
  try {
    return await handshake(d, connection);
  } catch (e) {
    if (!(e instanceof HandshakeTimeout)) throw e;
    await d.raw.close().catch(() => {});
    throw new Error("The goggles' ADB did not answer; unplug the goggles, plug them in again, then Connect");
  }
}

export class WebAdbDevice implements Device {
  label: string;
  adb: Adb;
  /** the goggles' USBDevice (ya-webadb has claimed only the ADB interface of it) */
  usb: USBDevice;
  /** set by selinux.ts `connected`; unset again while a reconnect has not finished it */
  firmware?: FirmwareInfo;
  permissive = true;

  private constructor(adb: Adb, serial: string, usb: USBDevice) {
    this.adb = adb;
    this.usb = usb;
    this.label = `USB ${serial}`;
  }

  /** Connect to a granted device, or ask the user to pick one (needs a click). */
  static async connect(pick: boolean, expected?: USBDevice): Promise<WebAdbDevice> {
    let d = await grantedAdbDevice(expected);
    if (!d && pick && !expected) d = await manager().requestDevice({ filters });
    if (!d) throw new Error(expected ? "the connected goggles are not in ADB mode" : "no goggles in ADB mode");
    const dev = new WebAdbDevice(await open(d), d.serial, d.raw);
    try { await connected(dev); } catch (e) { await dev.close(); throw e; }
    return dev;
  }

  /** Explicit choice even if the browser already holds a grant for a different pair.
   * No G3 setup, privilege changes or automatic reconnect. */
  static async pickReceiver(label = "an N3") {
    const d = await manager().requestDevice({ filters });
    if (!d) throw new Error(`Select ${label} with an authorized ADB session.`);
    const adb = await open(d);
    const dev = new WebAdbDevice(adb, d.serial, d.raw);
    let rootSession: N3Root | undefined;
    const root = async (command: string) => {
      if (!rootSession) {
        const target = rootTarget("zv300");
        if (!target || target.transport !== "blackbox") throw new Error("The contract has no N3 log-export handler.");
        rootSession = await N3Root.openShared(dev.usb, target);
      }
      return rootSession.run(command);
    };
    return {
      sh: (cmd: string) => dev.sh(cmd),
      bytes: (cmd: string) => adb.subprocess.noneProtocol.spawnWait(cmd),
      push: (path: string, data: Uint8Array, mode?: number) => dev.push(path, data, mode),
      pull: (path: string) => dev.pull(path),
      root,
      async *stream(cmd: string, signal: AbortSignal, stopMs = 0, attachRemote?: (press?: G2Press) => void) {
        if (signal.aborted) return;
        const proc = await adb.subprocess.noneProtocol.spawn(cmd);
        const reader = proc.output.getReader();
        // One writer keeps Stop behind any button already in flight.
        const writer = stopMs || attachRemote ? proc.stdin.getWriter() : undefined;
        let active = true;
        let deadline: ReturnType<typeof setTimeout> | undefined;
        const cancel = () => { if (active) void reader.cancel().catch(() => {}); };
        const press: G2Press = button => {
          if (active && !signal.aborted && button.length === 1 && "UDLROB".includes(button))
            void writer?.write(Uint8Array.of(button.charCodeAt(0))).catch(cancel);
        };
        // The G2 reader releases VIDEO0 and restores the RF tuner before
        // acknowledging Stop. Keep the output open to read that result.
        const stop = () => {
          if (!stopMs) return cancel();
          deadline = setTimeout(cancel, stopMs);
          void writer?.write(Uint8Array.of(1)).catch(cancel);
        };
        signal.addEventListener("abort", stop, { once: true });
        try {
          if (signal.aborted) stop();
          else attachRemote?.(press);
          while (stopMs || !signal.aborted) {
            const { done, value } = await reader.read();
            if (done || (!stopMs && signal.aborted)) break;
            yield value;
          }
        } finally {
          active = false;
          clearTimeout(deadline);
          signal.removeEventListener("abort", stop);
          writer?.releaseLock();
          reader.releaseLock();
          attachRemote?.(undefined);
          await proc.kill();
        }
      },
      async exchange(cmd: string, input: Uint8Array) {
        const proc = await adb.subprocess.noneProtocol.spawn(cmd);
        const writer = proc.stdin.getWriter();
        // exec: closes both directions together. The decoder reads a fixed window.
        const timer = setTimeout(() => void proc.kill(), 30000);
        try {
          // A single multi-megabyte write can stall on N3, especially for CS16.
          const send = async () => {
            const size = targets.zv300.analog.decoder.usbChunkBytes;
            for (let i = 0; i < input.length; i += size)
              await writer.write(input.subarray(i, i + size));
          };
          const [output] = await Promise.all([proc.output.pipeThrough(new ConcatBufferStream()), send()]);
          return output;
        } finally {
          clearTimeout(timer);
          writer.releaseLock();
          await proc.kill();
        }
      },
      async close() {
        await rootSession?.release();
        rootSession = undefined;
        await dev.close();
      },
    };
  }

  async sh(cmd: string): Promise<ShellResult> {
    return parseRc(await this.adb.subprocess.noneProtocol.spawnWaitText(wrapRc(cmd)));
  }

  async push(path: string, data: Uint8Array, mode = 0o644): Promise<void> {
    const sync = await this.adb.sync();
    try {
      const chunk = targets.zv300.analog.decoder.usbChunkBytes;
      const parts: Uint8Array[] = [];
      if (!data.length) parts.push(data);
      for (let i = 0; i < data.length; i += chunk) parts.push(data.slice(i, i + chunk));
      await sync.write({
        filename: path,
        file: new ReadableStream<Uint8Array>({
          start(c) { for (const p of parts) c.enqueue(p); c.close(); },
        }),
        permission: mode,
      });
    } finally {
      await sync.dispose();
    }
  }

  async pull(path: string): Promise<Uint8Array> {
    const sync = await this.adb.sync();
    try {
      const reader = sync.read(path).getReader();
      const parts: Uint8Array[] = [];
      for (;;) {
        const { done, value } = await reader.read();
        if (done) break;
        parts.push(value);
      }
      const out = new Uint8Array(parts.reduce((s, p) => s + p.length, 0));
      let o = 0;
      for (const p of parts) { out.set(p, o); o += p.length; }
      return out;
    } finally {
      await sync.dispose();
    }
  }

  private reconnecting?: Promise<void>;

  /** After the goggles re-enumerated or rebooted: the device stays granted, so no click.
   *  One at a time: a second caller (the health poll, a refresh) waits for the running one
   *  instead of closing the transport it is setting up. */
  reconnect(): Promise<void> {
    return this.reconnecting ??= this.reopen().finally(() => { this.reconnecting = undefined; });
  }

  private async reopen(): Promise<void> {
    // a new connection's SELinux mode is not known until connected() finished
    this.permissive = false;
    this.firmware = undefined;
    try { await this.adb.close(); } catch { /* already gone */ }
    let last: unknown = new Error("the goggles did not come back over USB");
    for (let i = 0; i < 10; i++) {
      const d = await grantedAdbDevice(this.usb);
      if (d) {
        try {
          this.adb = await open(d);
          this.usb = d.raw;
        } catch (e) { last = e; await sleep(1000); continue; /* still settling */ }
        // a half-set-up connection would pass later status reads and never be set up again:
        // close it and set up a new one (adbd may still be settling)
        try { await connected(this); return; } catch (e) { last = e; await this.close(); }
      }
      await sleep(1000);
    }
    throw last;
  }

  async close(): Promise<void> {
    try { await this.adb.close(); } catch { /* ignore */ }
  }
}
