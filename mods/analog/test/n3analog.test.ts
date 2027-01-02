import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, symlinkSync, utimesSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { sha256Hex } from "#core/bundle.ts";
import { device } from "#core/contract.ts";
import type { RootReply } from "#core/blackbox.ts";
import { targets } from "#core/targets.ts";
import avatarConfig from "#mods/avatar/contract.json" with { type: "json" };
import {
  activeAntenna, allFour, currentAnalogSettings, n3RuntimeBlock, n3VideoStatus, tunedChannel, appendAnalogCommands, inspectAnalog, installAnalog, installMode, n3AnalogConfig as cfg, readAnalogSettings, readAnalogStatus, removeAnalog,
  returnToDji, setAnalogSettings, setKillSwitch, startAnalog, stopAnalog, tuneAnalog, validateAnalogManifest, type AnalogEntry, type AnalogManifest,
} from "../web/n3analog.ts";
import { md5Hex, patchGpsDefaultSoWith } from "../web/n3gps.ts";
import { cameraChanges, cameraPicture, cameraProfilesKey, parseCameraProfiles, saveCameraProfiles } from "../web/n3profiles.ts";

const sha256 = (b: Uint8Array) => createHash("sha256").update(b).digest("hex");

test("N3 reports the daemon's band order and ignores unknown channels", () => {
  for (const [band, name] of ["A1", "B1", "E1", "F1", "R1", "L5", "D4", "U8", "O1", "H1", "X6"].entries())
    assert.equal(tunedChannel({ tuned_band: band, tuned_ch: Number(name[1]) }), name);
  assert.equal(tunedChannel({ tuned_band: 5, tuned_ch: 4 }), undefined);
  assert.equal(tunedChannel({ tuned_band: 4, tuned_ch: 8 }), "R8");
  assert.equal(tunedChannel({ tuned_band: 4, tuned_ch: 0 }), undefined);
  assert.equal(tunedChannel({ tuned_band: 4, tuned_ch: 9 }), undefined);
  assert.equal(tunedChannel({ tuned_band: 11, tuned_ch: 1 }), undefined);
  assert.equal(tunedChannel({ tuned_ch: 1 }), undefined);
});

test("N3 hides stale video after Stop and return to DJI, but keeps the channel on signal loss", () => {
  const status = { die: "Sparrow2-Analog-RX", link: 1, tuned_band: 4, tuned_ch: 5, ant_active: "DUAL2+3" };
  const state = { running: true, status };
  assert.equal(n3VideoStatus(state).live, true);
  const lost = n3VideoStatus({ ...state, status: { ...status, link: 0 } });
  assert.equal(lost.live, false);
  assert.equal(lost.channel, "R5");
  assert.equal(lost.mode, "Analog");
  const stock = n3VideoStatus({ ...state, status: { ...status, die: "Stock-O4-Digital" } });
  assert.equal(stock.live, false);
  assert.equal(stock.channel, undefined);
  assert.equal(stock.mode, "DJI");
  const hd = { ...state, switching: false, killSwitch: false, status: { ...status, die: "Sparrow2-HDZero-RX" } };
  assert.deepEqual(n3VideoStatus(hd), { label: "HDZero", mode: "HDZero", live: false, channel: undefined });
  assert.match(n3RuntimeBlock(hd), /Stop HDZero/);
  const stopped = n3VideoStatus({ running: false, status });
  assert.equal(stopped.live, false);
  assert.equal(stopped.channel, undefined);
  assert.equal(stopped.mode, null);
});

test("N3 Open Avatar blocks receiver changes until the goggles restore DJI O4", async t => {
  const dev = makeFake();
  t.after(() => rmSync(dev.dir, { recursive: true, force: true }));
  const file = join(dev.dir, cfg.status.slice(1)), commands = join(dev.dir, cfg.commands.slice(1));
  const lock = join(dev.dir, cfg.radioLock.slice(1));
  mkdirSync(lock, { recursive: true });
  mkdirSync(join(file, ".."), { recursive: true });
  writeFileSync(commands, "");
  const report = (die: string) => writeFileSync(file, `die=${die}\nversion=9.2.0\navatar_available=1\nlink=1\ntuned_band=0\ntuned_ch=1\n`);
  const read = async () => ({ ...await readAnalogStatus(dev), killSwitch: false });
  const root = async () => assert.fail("must leave receiver processes alone");
  const gate = { stock: md5Hex(await dev.pull(cfg.gps)), patched: "unused" };
  const blocked = async (why: RegExp) => {
    assert.match(n3RuntimeBlock(await read()), why);
    await assert.rejects(startAnalog(dev, root), why);
    await assert.rejects(setAnalogSettings(dev, { channel: "A1" }), why);
    await assert.rejects(setAnalogSettings(dev, { mode: "DJI", bandwidth: "10 MHz" }), why);
    await assert.rejects(stopAnalog(dev, root, 0), why);
    await assert.rejects(installAnalog(dev, testManifest(), {
      mode: "ram", root, stopWaitMs: 0, fetchBytes: async () => assert.fail("must not start an upload"),
    }), why);
    await assert.rejects(removeAnalog(dev, testManifest(), { root, gate, settleMs: 0 }), why);
    assert.deepEqual(dev.pushes, []);
  };
  report("Sparrow2-Avatar");
  const receiver = await read();
  assert.equal(receiver.status.avatar_available, 1);
  assert.deepEqual(n3VideoStatus(receiver), { mode: "Avatar", label: "Open Avatar", live: false, channel: undefined });
  await blocked(/Exit Open Avatar/);
  assert.equal(readFileSync(commands, "utf8"), "");
  await setAnalogSettings(dev, { mode: "DJI" });
  const old = Date.now() / 1000 - 60;
  utimesSync(file, old, old);
  assert.equal(n3VideoStatus(await read()).mode, null);
  await blocked(/Restart the goggles/);
  report("Avatar-Recovery-Failed");
  assert.match(n3VideoStatus(await read()).label, /Restart the goggles/);
  await assert.rejects(setAnalogSettings(dev, { mode: "DJI" }), /Restart the goggles/);
  await blocked(/Restart the goggles/);
  assert.equal(readFileSync(commands, "utf8"), "set-mode digital\n");
  rmSync(lock, { recursive: true });
  report("Stock-O4-Digital");
  assert.equal(n3RuntimeBlock(await read()), "");
});

test("N3 manual start requires a new boot to discard old Avatar recovery state", async t => {
  const dev = makeFake();
  t.after(() => rmSync(dev.dir, { recursive: true, force: true }));
  const file = join(dev.dir, cfg.status.slice(1)), marker = join(dev.dir, cfg.bootId.slice(1));
  const kernel = join(dev.dir, avatarConfig.avatar.boot_id.slice(1));
  const first = "00000000-0000-0000-0000-000000000001\n", next = first.replace("1", "2");
  mkdirSync(join(kernel, ".."), { recursive: true });
  mkdirSync(join(file, ".."), { recursive: true });
  writeFileSync(kernel, first);
  writeFileSync(file, "die=Avatar-Recovery-Failed\nversion=9.2.0\n");
  let launches = 0;
  const start = () => startAnalog(dev, async () => { launches++; return "ran"; });
  for (const saved of ["", "damaged", first]) {
    writeFileSync(marker, saved);
    await assert.rejects(start(), /Restart the goggles/);
  }
  assert.equal(launches, 0);
  writeFileSync(kernel, next);
  assert.equal(n3RuntimeBlock({ ...await readAnalogStatus(dev), killSwitch: false }), "");
  await start();
  assert.equal(launches, 1);
});

test("N3 launcher leaves the active session alone and cleans up after a power cycle", t => {
  const dev = makeFake();
  t.after(() => rmSync(dev.dir, { recursive: true, force: true }));
  const boot = readFileSync(new URL("../n3/analog-n3/n3boot/odji_boot.sh", import.meta.url), "utf8");
  const end = boot.indexOf("# Wait for the stock UI");
  assert.ok(end > 0);
  const init = boot.slice(0, end).replaceAll("/data/local/tmp", "./data").replaceAll("/proc/", "./proc/").replaceAll("/sys/devices", "./sys/devices");
  const run = (live: string) => {
    const script = 'pidof() { test "$1" = "$LIVE"; }\n' + init + '\nexit 0';
    const result = spawnSync("sh", ["-c", script], { cwd: dev.dir, env: { PATH: "/bin:/usr/bin", LIVE: live } });
    assert.equal(result.status, 0, result.stderr.toString());
  };
  const state = join(dev.dir, "data/odji"), lock = join(dev.dir, "data/o/rf-switch.lock");
  const kernel = join(dev.dir, avatarConfig.avatar.boot_id.slice(1));
  for (const dir of [state, lock, join(kernel, "..")]) mkdirSync(dir, { recursive: true });
  writeFileSync(kernel, "new boot\n");
  writeFileSync(join(state, "analog.cmd"), "pending");
  writeFileSync(join(state, "analog.status"), "die=Avatar-Recovery-Failed\n");
  for (const process of ["s2_sdr_daemon", avatarConfig.avatar_n3.binary]) {
    run(process);
    assert.equal(readFileSync(join(state, "analog.cmd"), "utf8"), "pending");
    assert.ok(existsSync(lock) && existsSync(join(state, "analog.status")));
  }
  run("");
  assert.equal(readFileSync(join(state, "analog.cmd"), "utf8"), "");
  assert.equal(readFileSync(join(state, ".boot_id"), "utf8"), "new boot\n");
  assert.ok(!existsSync(lock) && !existsSync(join(state, "analog.status")));
});

test("N3 analog bundle validation rejects another target, firmware or unsafe paths", () => {
  assert.throws(() => validateAnalogManifest(null), /compatible/);
  assert.throws(() => validateAnalogManifest({ format: 1, version: "9", target: "zv902", firmware: "01.00.0900", entries: [] }), /compatible/);
  const entry = { id: "vendor:/vendor/x", path: "x", remote: "/vendor/x", role: "vendor", mode: 0o644, size: 1, sha256: "0".repeat(64) };
  assert.throws(() => validateAnalogManifest({ format: 1, version: "9", target: "zv300", firmware: "01.00.0900", entries: [{ ...entry, path: "../x" }] }), /Invalid/);
  assert.throws(() => validateAnalogManifest({ format: 1, version: "9", target: "zv300", firmware: "01.00.0900", entries: [{ ...entry, remote: "/system/x" }] }), /Invalid/);
  assert.throws(() => validateAnalogManifest({ format: 1, version: "9", target: "zv300", firmware: "01.00.0900", entries: [{ ...entry, role: "state", remote: "/vendor/x" }] }), /Invalid/);
  assert.throws(() => validateAnalogManifest({ format: 1, version: "9", target: "zv300", firmware: "01.00.0900", entries: [{ ...entry, id: "x", sha256: "bad" }] }), /Invalid/);
  assert.ok(validateAnalogManifest({ format: 1, version: "9", target: "zv300", firmware: "01.00.0900", entries: [entry] }).entries.length);
});

test("N3 gps.default.so 14-byte boot hook patch is gated and reversible", () => {
  assert.equal(md5Hex(new TextEncoder().encode("")), "d41d8cd98f00b204e9800998ecf8427e");
  assert.equal(md5Hex(new TextEncoder().encode("abc")), "900150983cd24fb0d6963f7d28e17f72");
  const stock = syntheticGpsElf();
  const patched = syntheticGpsElf("add");
  const gates = { stock: md5Hex(stock), patched: md5Hex(patched) };
  const add = patchGpsDefaultSoWith(stock, "add", gates.stock, gates.patched);
  assert.equal(md5Hex(add.out), gates.patched);
  assert.deepEqual([...add.out], [...patched]);
  const back = patchGpsDefaultSoWith(add.out, "remove", gates.stock, gates.patched);
  assert.equal(md5Hex(back.out), gates.stock);
  assert.deepEqual([...back.out], [...stock]);
  assert.throws(() => patchGpsDefaultSoWith(new Uint8Array(32), "add", gates.stock, gates.patched), /MD5 mismatch/);
});

test("N3 Analog RAM install stages, verifies, tunes, returns to DJI and removes", async () => {
  const fake = makeFake();
  const gate = { stock: md5Hex(readFileSync(join(fake.dir, cfg.gps.slice(1)))), patched: "unused" };
  const manifest = testManifest();
  const fetched: string[] = [];
  const progress: number[] = [];
  await installAnalog(fake, manifest, {
    mode: "ram", launch: false,
    root: fake.root,
    fetchBytes: async (entry) => { fetched.push(entry.path); return fake.bundle[entry.path]; },
    log: (p) => progress.push(p.step),
  });
  assert.deepEqual([...new Set(fetched)].sort(), manifest.entries.filter((e) => e.role !== "boot").map((e) => e.path).sort().filter((v, i, a) => a.indexOf(v) === i));
  assert.equal(readFileSync(join(fake.dir, "vendor/s2_sdr_daemon"), "utf8"), "daemon");
  assert.equal(statSync(join(fake.dir, "vendor/s2_sdr_daemon")).mode & 0o777, 0o755);
  assert.equal(readFileSync(join(fake.dir, "vendor/mod_analog_menu.so"), "utf8"), "menu");
  assert.equal(existsSync(join(fake.dir, "vendor/b.so")), false);
  assert.equal(existsSync(join(fake.dir, "vendor/odji_boot.sh")), false);
  assert.equal(readFileSync(join(fake.dir, cfg.stateDir.slice(1), "ui_preload"), "utf8"), cfg.uiPreload);
  assert.equal(existsSync(join(fake.dir, "data/local/tmp/odji/screencast/run")), true);
  assert.equal(readFileSync(join(fake.dir, cfg.config.slice(1)), "utf8"), cfg.defaultConfig);
  assert.equal((await readAnalogSettings(fake)).antennas, allFour);
  for (const flag of cfg.flags) assert.equal(existsSync(join(fake.dir, cfg.stateDir.slice(1), flag)), true);
  assert.equal(existsSync(join(fake.dir, cfg.stateDir.slice(1), "themes/brutal/theme.json")), true);
  assert.equal(existsSync(join(fake.dir, cfg.stateDir.slice(1), "bg/bromo.jpg")), true);
  assert.equal(existsSync(join(fake.dir, cfg.stageDir.slice(1))), false);
  assert.match(readFileSync(join(fake.dir, "proc/mounts"), "utf8"), /\sro[,\s]/);
  assert.ok(progress.length > 0 && progress.every((s) => s >= 0));
  assert.ok(fake.rootCommands.every((c) => new TextEncoder().encode(`foo;${c}`).length <= 254));

  let state = await inspectAnalog(fake, manifest, gate);
  assert.equal(state.installed, true);
  assert.equal(state.permanent, false);
  assert.equal(state.running, false);
  assert.equal(state.version, manifest.version);
  const target = await tuneAnalog(fake, "R1", "NTSC", "Dual");
  assert.equal(target.mhz, 5658);
  assert.equal(readFileSync(join(fake.dir, cfg.commands.slice(1)), "utf8"),
    "set-mode analog band R ch 1 freq 5658\nset-standard 1\nset-antenna dual\n");
  await returnToDji(fake);
  assert.match(readFileSync(join(fake.dir, cfg.commands.slice(1)), "utf8"), /set-mode digital\n$/);
  await assert.rejects(appendAnalogCommands(fake, ["bad\nline"]), /Invalid/);
  await assert.rejects(tuneAnalog(fake, "R1\nextra", "Auto", "Dual"), /Invalid/);

  await setKillSwitch(fake, true);
  state = await inspectAnalog(fake, manifest, gate);
  assert.equal(state.killSwitch, true);
  await setKillSwitch(fake, false);
  assert.equal((await inspectAnalog(fake, manifest, gate)).killSwitch, false);

  writeFileSync(join(fake.dir, cfg.status.slice(1)), "die=Sparrow2-HDZero-RX\nlink=0\nhdz_onboard=1\nversion=9.2.0\n");
  const before = fake.rootCommands.length;
  await assert.rejects(installAnalog(fake, manifest, {
    mode: "ram", root: fake.root, fetchBytes: async () => assert.fail("active decoder"),
  }), /Exit HDZero/);
  await assert.rejects(removeAnalog(fake, manifest, { root: fake.root, settleMs: 0, gate }), /Exit HDZero/);
  assert.equal(fake.rootCommands.length, before);

  writeFileSync(join(fake.dir, cfg.status.slice(1)), "link=1\nsignal_db=-54\ntemp_c=42\nframes=99\nuptime_s=3\nversion=9.2.0\nant_active=DUAL2+3\nrx_mhz=20\ntuned_band=4\ntuned_ch=1\n");
  state = await inspectAnalog(fake, manifest, gate);
  assert.equal(state.status.link, 1);
  assert.equal(state.status.signal_db, -54);
  assert.equal(state.status.ant_active, "DUAL2+3");
  assert.equal(state.status.rx_mhz, 20);
  assert.equal(state.running, true);

  await removeAnalog(fake, manifest, { root: fake.root, settleMs: 0, gate });
  state = await inspectAnalog(fake, manifest, gate);
  assert.equal(state.installed, false);
  assert.equal(state.permanent, false);
  assert.equal(existsSync(join(fake.dir, "vendor/s2_sdr_daemon")), false);
  assert.equal(existsSync(join(fake.dir, cfg.stateDir.slice(1))), false);
  assert.match(readFileSync(join(fake.dir, "proc/mounts"), "utf8"), /\sro[,\s]/);
});

test("N3 Analog opens /data/local/tmp where Android's label shuts the ADB shell out", async t => {
  const fake = makeFake();
  t.after(() => rmSync(fake.dir, { recursive: true, force: true }));
  const gate = { stock: md5Hex(readFileSync(join(fake.dir, cfg.gps.slice(1)))), patched: "unused" };
  const manifest = testManifest();
  const relabels = () => fake.rootCommands.filter(c => c.includes("chcon")).length;
  fake.sealed = true;
  assert.equal((await inspectAnalog(fake, manifest, gate)).installState, "missing");
  assert.equal(relabels(), 0, "looking at goggles without the receiver changes nothing");
  await installAnalog(fake, manifest, {
    mode: "ram", launch: false, root: fake.root, stopWaitMs: 0, fetchBytes: async e => fake.bundle[e.path],
  });
  assert.equal(relabels(), 1);
  const launcher = readFileSync(join(fake.dir, cfg.stateDir.slice(1), cfg.launch), "utf8");
  assert.match(launcher, /pidof s2_sdr_daemon.*pidof 'tw-avatar'.*exit 0; fi\nsetprop dji.glasses_service 1\nsetsid sh /);
  assert.ok(fake.rootCommands.every(c => new TextEncoder().encode(`foo;${c}`).length <= 254));

  // relabelled again at a later boot: the installed receiver's status is read all the same
  writeFileSync(join(fake.dir, cfg.status.slice(1)), "die=Stock-O4-Digital\nlink=0\nversion=9.2.0\n");
  fake.sealed = true;
  assert.equal((await inspectAnalog(fake, manifest, gate)).running, true);
  fake.sealed = true;
  await removeAnalog(fake, manifest, { root: fake.root, settleMs: 0, gate });
  assert.equal(existsSync(join(fake.dir, cfg.stateDir.slice(1))), false);
});

test("N3 Analog refuses another model, build, ABI and checksum before writing files", async () => {
  for (const change of [
    { identity: ["zv902", "zv902", "29024", "arm64-v8a", "01.00.0900", "", ""] },
    { identity: ["e3t_zv300", "zv300", "290240", "arm64-v8a", "01.00.0900", "", ""] },
    { identity: ["e3t_zv300", "zv300", "29024", "armeabi-v7a", "01.00.0900", "", ""] },
  ]) {
    const fake = makeFake(change.identity);
    await assert.rejects(installAnalog(fake, testManifest(), { mode: "ram", root: fake.root, fetchBytes: async () => new Uint8Array() }), /requires|CPU/);
    assert.equal(fake.pushes.length, 0);
    assert.equal(fake.rootCommands.length, 0);
  }
  const fake = makeFake();
  const manifest = testManifest();
  manifest.entries[0].sha256 = "f".repeat(64);
  await assert.rejects(installAnalog(fake, manifest, { mode: "ram", root: fake.root, fetchBytes: async (e) => fake.bundle[e.path] }), /Checksum/);
  assert.equal(fake.pushes.length, 0); // the checksum is checked before the upload
  assert.equal(existsSync(join(fake.dir, "vendor/s2_sdr_daemon")), false);
});

test("N3 adds the HDZero receiver and returns to Analog without changing saved settings", async t => {
  const { validateHDZeroManifest } = await import("../../hdzero/web/n3.ts");
  const fake = makeFake();
  t.after(() => rmSync(fake.dir, { recursive: true, force: true }));
  const gate = { stock: md5Hex(readFileSync(join(fake.dir, cfg.gps.slice(1)))), patched: "unused" };
  const analog = testManifest();
  const hd = { ...testManifest(), decoder: { sha256: "a".repeat(64), size: 128 } };
  hd.entries = hd.entries.map(e => ["s2_sdr_daemon", "s2_ap_hook_cp.bin"].includes(e.path)
    ? entry(e.role, e.path, e.data + "-iqp", e.mode) : e);
  validateHDZeroManifest(hd, analog);
  assert.throws(() => validateHDZeroManifest({ ...hd, decoder: undefined }, analog), /Incompatible/);
  assert.throws(() => validateHDZeroManifest({ ...hd, entries: hd.entries.slice(1) }, analog), /Incompatible/);
  const config = join(fake.dir, cfg.config.slice(1));
  for (const [i, selected] of [analog, hd, analog].entries()) {
    await installAnalog(fake, selected, {
      mode: "ram", launch: false, root: fake.root,
      fetchBytes: async e => new TextEncoder().encode(selected.entries.find(x => x.id === e.id)!.data),
    });
    assert.ok((await inspectAnalog(fake, selected, gate)).installed);
    assert.equal((await inspectAnalog(fake, selected === hd ? analog : hd, gate)).installState, "different");
    if (!i) writeFileSync(config, "band=R\n");
    else assert.equal(readFileSync(config, "utf8"), "band=R\n");
  }
});

test("N3 distinguishes an empty receiver, a different complete bundle, and unverified files", async () => {
  const fake = makeFake();
  try {
    const gate = { stock: md5Hex(readFileSync(join(fake.dir, cfg.gps.slice(1)))), patched: "unused" };
    const manifest = testManifest();
    const inspect = () => inspectAnalog(fake, manifest, gate);
    assert.equal((await inspect()).installState, "missing");
    assert.equal((await inspectAnalog(fake, manifest)).installState, "unknown"); // unfamiliar GPS
    const vendor = manifest.entries.filter(e => e.role === "vendor");
    for (const e of vendor) writeFileSync(join(fake.dir, e.remote.slice(1)), "other");
    assert.equal((await inspect()).installState, "unknown");
    for (const e of vendor) writeFileSync(join(fake.dir, e.remote.slice(1)), e.data);
    assert.equal((await inspect()).installState, "installed");
    assert.equal((await inspectAnalog(fake, manifest)).installState, "unknown");
    await assert.rejects(removeAnalog(fake, manifest, { root: fake.root, settleMs: 0 }), /verify the GPS/);
    const unreadable = { ...fake, pull: async () => { throw new Error("disconnected"); } };
    await assert.rejects(removeAnalog(unreadable, manifest, { root: fake.root, settleMs: 0, gate }), /disconnected/);
    const first = join(fake.dir, vendor[0].remote.slice(1));
    writeFileSync(first, "other");
    const different = await inspect();
    assert.equal(different.installState, "different");
    assert.equal(different.installed, false);
    assert.equal(different.version, null);
    rmSync(first);
    assert.equal((await inspect()).installState, "unknown");
    assert.deepEqual(fake.pushes, []);
    assert.deepEqual(fake.rootCommands, []);
  } finally {
    rmSync(fake.dir, { recursive: true, force: true });
  }
});

test("N3 Analog permanent install backs up, patches gps.default.so and restores it on removal", async () => {
  const fake = makeFake();
  const stock = syntheticGpsElf();
  const patched = syntheticGpsElf("add");
  const gate = { stock: md5Hex(stock), patched: md5Hex(patched) };
  writeFileSync(join(fake.dir, cfg.gps.slice(1)), stock);
  const manifest = testManifest();
  let backup: Uint8Array | undefined;
  await installAnalog(fake, manifest, {
    mode: "permanent", launch: false, root: fake.root, gate,
    fetchBytes: async (e) => fake.bundle[e.path],
    backup: (b) => { backup = b; },
  });
  assert.ok(backup && Buffer.from(backup).equals(Buffer.from(stock)));
  assert.equal(md5Hex(readFileSync(join(fake.dir, cfg.gps.slice(1)))), gate.patched);
  assert.equal(readFileSync(join(fake.dir, "vendor/b.so"), "utf8"), "bso");
  assert.equal(readFileSync(join(fake.dir, "vendor/odji_boot.sh"), "utf8"), "#!/system/bin/sh\nboot\n");
  assert.equal(md5Hex(readFileSync(join(fake.dir, "data/dji/n3analog-backup/gps.default.so.stock"))), gate.stock);
  let state = await inspectAnalog(fake, manifest, gate);
  assert.equal(state.installed, true);
  assert.equal(state.permanent, true);
  assert.equal(state.gps, "patched");

  // an update keeps boot start as it is: the hook's files are renewed, the kill switch stays
  await setKillSwitch(fake, true);
  const next = testManifest();
  next.entries[3] = entry("boot", "b.so", "bso2", 0o755);
  const prior = await inspectAnalog(fake, next, gate);
  assert.equal(prior.installState, "different");
  assert.equal(prior.installed, false);
  const mode = installMode(prior);
  assert.equal(mode, "permanent");
  await installAnalog(fake, next, {
    mode, launch: false, root: fake.root, gate,
    fetchBytes: async (e) => e.path === "b.so" ? new TextEncoder().encode("bso2") : fake.bundle[e.path],
  });
  state = await inspectAnalog(fake, next, gate);
  assert.equal(state.permanent, true);
  assert.equal(state.killSwitch, true);
  assert.equal(readFileSync(join(fake.dir, "vendor/b.so"), "utf8"), "bso2");

  // A copy command can return before the expected file is visible. Do not
  // delete the boot files or backup while readback still shows the hook.
  const stale = { ...fake, pull: async () => patched };
  await assert.rejects(removeAnalog(stale, manifest, { root: fake.root, settleMs: 0, gate }), /verify the restored GPS/);
  assert.equal(existsSync(join(fake.dir, "vendor/b.so")), true);
  assert.equal(existsSync(join(fake.dir, cfg.backupDir.slice(1), "gps.default.so.stock")), true);
  writeFileSync(join(fake.dir, cfg.gps.slice(1)), patched);
  await removeAnalog(fake, manifest, { root: fake.root, settleMs: 0, gate });
  state = await inspectAnalog(fake, manifest, gate);
  assert.equal(state.installed, false);
  assert.equal(state.permanent, false);
  assert.equal(state.gps, "stock");
  assert.equal(installMode(state), "ram");
  assert.deepEqual([...readFileSync(join(fake.dir, cfg.gps.slice(1)))], [...stock]);
  assert.equal(existsSync(join(fake.dir, "vendor/b.so")), false);
});

test("N3 Analog permanent install rejects an unexpected gps.default.so and leaves /vendor ro", async () => {
  const fake = makeFake();
  writeFileSync(join(fake.dir, cfg.gps.slice(1)), new TextEncoder().encode("not the stock file"));
  await assert.rejects(installAnalog(fake, testManifest(), {
    mode: "permanent", launch: false, root: fake.root,
    fetchBytes: async (e) => fake.bundle[e.path],
  }), /Unexpected/);
  assert.match(readFileSync(join(fake.dir, "proc/mounts"), "utf8"), /\sro[,\s]/);
  assert.equal(existsSync(join(fake.dir, "vendor/s2_sdr_daemon")), false);
  assert.equal(existsSync(join(fake.dir, cfg.stageDir.slice(1))), false);
});

for (const hd of [false, true]) test(`N3 recognizes the complete macOS ${hd ? "HDZero" : "Analog"} build across toolchains`, async () => {
  const fake = makeFake();
  const gate = { stock: "unused", patched: md5Hex(readFileSync(join(fake.dir, cfg.gps.slice(1)))) };
  const manifest = testManifest();
  const key = hd ? "legacyHDZero920Sha256" : "legacyAnalog920Sha256";
  const previous = cfg[key];
  try {
    mkdirSync(join(fake.dir, cfg.stateDir.slice(1)), { recursive: true });
    const extra = entry("vendor", "tw-music", "music");
    if (hd) manifest.entries.push(extra);
    const entries = manifest.entries.filter(e => e.role !== "theme");
    for (const e of entries) writeFileSync(join(fake.dir, e.remote.slice(1)), e.data);
    cfg[key] = sha256(Buffer.from(entries.map(e => `${e.remote} ${e.sha256}`).sort().join("\n")));
    manifest.entries.push(entry("state", cfg.four.radio, "radio"), entry("state", cfg.four.cp, "cp"));
    if (!hd) manifest.entries.push(extra); // Music first shipped after this Analog build.
    for (const e of entries) if (e.role === "vendor") e.sha256 = "f".repeat(64);
    manifest.entries.reverse();
    const state = await inspectAnalog(fake, manifest, gate);
    assert.equal(state.installState, "different");
    assert.equal(state.previousHDZero, hd);
    assert.equal(state.installed, false);
    assert.equal((await inspectAnalog(fake, manifest)).installState, "unknown");
    const missingImage = join(fake.dir, cfg.stateDir.slice(1), cfg.four.radio);
    symlinkSync("missing", missingImage);
    assert.equal((await inspectAnalog(fake, manifest, gate)).installState, "unknown");
    rmSync(missingImage);
    if (!hd) {
      const file = join(fake.dir, extra.remote.slice(1));
      writeFileSync(file, "unknown");
      assert.equal((await inspectAnalog(fake, manifest, gate)).installState, "unknown");
      rmSync(file);
      symlinkSync("missing", file);
      assert.equal((await inspectAnalog(fake, manifest, gate)).installState, "unknown");
      rmSync(file);
    }
    for (const e of entries) {
      const file = join(fake.dir, e.remote.slice(1));
      writeFileSync(file, "unrecognized");
      assert.equal((await inspectAnalog(fake, manifest, gate)).installState, "unknown", e.path);
      writeFileSync(file, e.data);
    }
    rmSync(join(fake.dir, cfg.stateDir.slice(1), "s2_ap_hook_cp.bin"));
    assert.equal((await inspectAnalog(fake, manifest, gate)).installState, "unknown");
    assert.deepEqual(fake.pushes, []);
    assert.deepEqual(fake.rootCommands, []);
  } finally {
    cfg[key] = previous;
    rmSync(fake.dir, { recursive: true, force: true });
  }
});

for (const hd of [false, true]) test(`N3 can update any other ${hd ? "HDZero" : "Analog"} build of ours, whatever compiled it`, async () => {
  const fake = makeFake();
  const gate = { stock: "unused", patched: md5Hex(readFileSync(join(fake.dir, cfg.gps.slice(1)))) };
  const manifest = testManifest();
  const put = (file: string, text: string) => writeFileSync(join(fake.dir, "vendor", file), text);
  try {
    for (const e of manifest.entries) if (e.role === "vendor") put(e.path, "compiled elsewhere");
    put("s2_sdr_daemon", `\x7fELF\0${hd ? "Sparrow2-HDZero-RX" : "Sparrow2-Analog-RX"}\0`);
    assert.equal((await inspectAnalog(fake, manifest, gate)).installState, "unknown"); // our file names alone
    put("mod_analog_menu.so", "\x7fELF\n\0\xff\0TWGlass\0");
    manifest.entries.push(entry("vendor", "tw-music", "music")); // a file that build did not have yet
    const state = await inspectAnalog(fake, manifest, gate);
    assert.equal(state.installState, "different");
    assert.equal(state.previousHDZero, hd);
    assert.equal(state.installed, false);
    assert.deepEqual(fake.pushes, []);
    assert.deepEqual(fake.rootCommands, []);
  } finally {
    rmSync(fake.dir, { recursive: true, force: true });
  }
});

function entry(role: AnalogEntry["role"], path: string, data: string, mode = 0o644): AnalogEntry & { data: string } {
  const bytes = new TextEncoder().encode(data);
  const remote = role === "vendor" || role === "boot" ? `/vendor/${path}`
    : role === "theme" ? `${cfg.stateDir}/${path}` : `${cfg.stateDir}/${path}`;
  return { id: `${role}:${remote}:${path}`, path, remote, role, mode, size: bytes.length, sha256: sha256(bytes), data };
}

interface TestManifest extends Omit<AnalogManifest, "entries"> { entries: (AnalogEntry & { data: string })[] }

function testManifest(): TestManifest {
  const boot = "#!/system/bin/sh\nboot\n";
  return {
    format: 1, version: "9.2.0", target: "zv300", firmware: "01.00.0900",
    entries: [
      entry("vendor", "s2_sdr_daemon", "daemon", 0o755),
      entry("vendor", "libodji_loader.so", "loader"),
      entry("vendor", "mod_analog_menu.so", "menu"),
      entry("boot", "b.so", "bso", 0o755),
      entry("boot", "odji_boot.sh", boot, 0o755),
      entry("state", "odji_boot.sh", boot, 0o755),
      entry("state", "s2_rf_switch.sh", "#!/system/bin/sh\n", 0o755),
      entry("state", "s2_ap_hook_cp.bin", "ap-hook"),
      entry("state", "s2_cp_hook_n3.bin", "cp-hook"),
      entry("theme", "themes/brutal/theme.json", "{}"),
      entry("theme", "bg/bromo.jpg", "bromo-jpg"),
    ],
  };
}

/** A minimal ELF64 with PT_LOAD + PT_DYNAMIC, DT_STRTAB and DT_SONAME "gps.default.so". */
function syntheticGpsElf(patch?: "add"): Uint8Array {
  const b = new Uint8Array(0x300);
  const v = new DataView(b.buffer);
  b.set([0x7f, 0x45, 0x4c, 0x46, 2, 1, 1], 0);
  v.setBigUint64(0x20, 0x40n, true); // e_phoff
  v.setUint16(0x36, 56, true); // e_phentsize
  v.setUint16(0x38, 2, true); // e_phnum
  // PT_LOAD: file 0x100..0x300 maps vaddr 0x1000..0x1200
  v.setUint32(0x40, 1, true);
  v.setBigUint64(0x48, 0x100n, true);
  v.setBigUint64(0x50, 0x1000n, true);
  v.setBigUint64(0x60, 0x200n, true);
  // PT_DYNAMIC at file 0x180 (vaddr 0x1080), 3 entries
  const ph = 0x40 + 56;
  v.setUint32(ph, 2, true);
  v.setBigUint64(ph + 8, 0x180n, true);
  v.setBigUint64(ph + 16, 0x1080n, true);
  v.setBigUint64(ph + 32, 48n, true);
  // strings at file 0x200 (vaddr 0x1100)
  const oldStr = new TextEncoder().encode("gps.default.so\0");
  const newStr = new TextEncoder().encode("/vendor/b.so\0\0\0");
  b.set(oldStr, 0x200);
  if (patch) b.set(newStr, 0x200);
  // dynamic entries
  v.setBigInt64(0x180, 5n, true); v.setBigUint64(0x188, 0x1100n, true); // DT_STRTAB
  v.setBigInt64(0x190, patch ? 1n : 14n, true); v.setBigUint64(0x198, 0n, true); // DT_SONAME / DT_NEEDED
  v.setBigInt64(0x1a0, 0n, true);
  return b;
}

function makeFake(identity = ["e3t_zv300", "zv300", "29024", "arm64-v8a", "01.00.0900", "", ""]) {
  const root = mkdtempSync(join(tmpdir(), "tg-n3a-"));
  mkdirSync(join(root, "proc"), { recursive: true });
  mkdirSync(join(root, "vendor/lib64"), { recursive: true });
  writeFileSync(join(root, "proc/mounts"), "tmpfs /vendor ext4 ro,seclabel 0 0\n");
  writeFileSync(join(root, "vendor/lib64/gps.default.so"), "stock-placeholder");
  const mount = (rw: boolean) => writeFileSync(join(root, "proc/mounts"), `tmpfs /vendor ext4 ${rw ? "rw" : "ro"},seclabel 0 0\n`);
  const local = (cmd: string) => cmd
    .replaceAll("/proc/mounts", join(root, "proc/mounts"))
    .replaceAll(avatarConfig.avatar.boot_id, join(root, avatarConfig.avatar.boot_id.slice(1)))
    .replaceAll("/data/local/tmp", join(root, "data/local/tmp"))
    .replaceAll("/data/dji", join(root, "data/dji"))
    .replaceAll("/vendor", join(root, "vendor"));
  const pushes: string[] = [], rootCommands: string[] = [];
  const fake = {
    dir: root, pushes, rootCommands,
    running: false,
    /** /data/local/tmp under Android's own label: the ADB shell gets nothing there until the handler relabels it */
    sealed: false,
    bundle: Object.fromEntries(testManifest().entries.map((e) => [e.path, new TextEncoder().encode(e.data)])),
    async push(path: string, data: Uint8Array) {
      pushes.push(path);
      const p = local(path);
      mkdirSync(join(p, ".."), { recursive: true });
      writeFileSync(p, data, { mode: 0o644 });
    },
    async pull(path: string) {
      return new Uint8Array(readFileSync(local(path)));
    },
    async sh(cmd: string) {
      if (fake.sealed && cmd.includes("/data/local/tmp") && !cmd.startsWith("sha256sum "))
        return cmd.startsWith("if test") ? { code: 0, out: "" }
          : { code: 1, out: cmd.endsWith("2>/dev/null") ? "" : "mkdir: '/data/local/tmp/odji': Permission denied" };
      if (cmd.startsWith("getprop")) return { code: 0, out: identity.join("\n") };
      if (cmd === "mount -o remount,rw /vendor") { mount(true); return { code: 0, out: "" }; }
      if (cmd === "mount -o remount,ro /vendor") { mount(false); return { code: 0, out: "" }; }
      if (cmd.startsWith("pidof s2_sdr_daemon")) return { code: 0, out: fake.running ? "1" : "0" };
      const m = cmd.match(/^test "\$\(sha256sum < '(.+)' \| cut -c1-64\)" = ([0-9a-f]{64})$/);
      if (m) {
        const p = local(m[1]);
        const got = existsSync(p) ? sha256(new Uint8Array(readFileSync(p))) : "";
        return { code: got === m[2] ? 0 : 1, out: "" };
      }
      if (cmd.startsWith("md5sum ")) {
        const paths = [...cmd.matchAll(/'([^']+)'/g)].map((x) => x[1]);
        const list = paths.length ? paths : cmd.slice(7).trim().split(/\s+/);
        const out = list.flatMap((path) => {
          const p = local(path);
          return existsSync(p) ? [`${md5Hex(new Uint8Array(readFileSync(p)))}  ${path}`] : [];
        }).join("\n");
        return { code: out ? 0 : 1, out };
      }
      if (cmd.startsWith("sha256sum ")) {
        const paths = [...cmd.matchAll(/'([^']+)'/g)].map((x) => x[1]);
        const list = paths.length ? paths : cmd.slice(10).trim().split(/\s+/);
        const out = list.flatMap((path) => {
          const p = local(path);
          return existsSync(p) ? [`${sha256(new Uint8Array(readFileSync(p)))}  ${path}`] : [];
        }).join("\n");
        return { code: 0, out };
      }
      if (cmd.startsWith("stat -c '%a %n' ")) {
        const list = [...cmd.matchAll(/'([^']+)'/g)].map((x) => x[1]);
        const out = list.flatMap((path) => {
          const p = local(path);
          return existsSync(p) ? [`${(statSync(p).mode & 0o777).toString(8)} ${path}`] : [];
        }).join("\n");
        return { code: out ? 0 : 1, out };
      }
      const withMtime = cmd.replaceAll(/\$\(stat -c %Y '([^']+)'(?: 2>\/dev\/null \|\| echo 0)?\)/g, (_, path: string) => {
        const p = local(path);
        return existsSync(p) ? String(Math.floor(statSync(p).mtimeMs / 1000)) : "0";
      });
      const r = spawnSync("sh", ["-c", local(withMtime)], { encoding: "utf8" });
      return { code: r.status ?? -1, out: r.stdout ?? "" };
    },
    async root(cmd: string): Promise<RootReply> {
      rootCommands.push(cmd);
      if (cmd.startsWith("(sh ") || cmd.startsWith("pkill ") || cmd.startsWith("setprop ")) return "ran";
      if (cmd === "sync") return "ran";
      if (cmd.includes("chcon ")) {   // the last command's result is the handler's answer
        if (cmd.endsWith("chcon u:object_r:system_data_file:s0 /data/local/tmp")) fake.sealed = false;
        return "ran";
      }
      const mapped = local(cmd);
      const r = spawnSync("sh", ["-c", mapped], { encoding: "utf8" });
      return r.status === 0 ? "ran" : "failed";
    },
  };
  return fake;
}

test("N3 CLI and web require a compatible idle receiver or live Analog to opt into all four", async t => {
  const fake = makeFake();
  t.after(() => rmSync(fake.dir, { recursive: true, force: true }));
  const conf = join(fake.dir, cfg.config.slice(1)), cmd = join(fake.dir, cfg.commands.slice(1));
  const file = join(fake.dir, cfg.status.slice(1));
  mkdirSync(join(conf, ".."), { recursive: true });
  const initial = "antenna=0\ngain=0\nhud_side=1\n";
  writeFileSync(conf, initial);
  writeFileSync(cmd, "");
  assert.equal(currentAnalogSettings(initial).antennas, "Best one");
  for (const legacy of [5, 6, 7, 8]) assert.equal(currentAnalogSettings("antenna=" + legacy).antennas, "Both combined");
  const idle = "die=Stock-O4-Digital\narmed=0\nlink=0\nrecording=0\nfour_capable=1\n";
  const live = idle.replace("Stock-O4-Digital", "Sparrow2-Analog-RX").replace("link=0", "link=1");
  const request = () => setAnalogSettings(fake, { antennas: allFour });
  for (const blocked of [
    idle.replace("four_capable=1", ""), idle.replace("four_capable=1", "four_capable=1extra"),
    idle.replace("link=0", "link=1"), idle.replace("armed=0", "armed=1"),
    live.replace("Sparrow2-Analog-RX", "Sparrow2-HDZero-RX"), live.replace("recording=0", "recording=1"),
    live.replace("recording=0", ""), live + "temp_c=" + device.temperature.chip_hot + "\n",
  ]) {
    writeFileSync(file, blocked);
    await assert.rejects(request(), /compatible receiver/);
  }
  writeFileSync(file, idle);
  const old = Math.floor(Date.now() / 1000) - 60;
  utimesSync(file, old, old);
  await assert.rejects(request(), /compatible receiver/);
  const unverified = { ...fake, sh: (command: string) => command.startsWith("getprop") ?
    Promise.resolve({ code: 0, out: "e3t_zv300\nzv300\n29024\narm64-v8a\n\n\n" }) : fake.sh(command) };
  await assert.rejects(setAnalogSettings(unverified, { antennas: allFour }), /Cannot verify/);
  assert.equal(readFileSync(conf, "utf8"), initial);
  assert.equal(readFileSync(cmd, "utf8"), "");
  writeFileSync(file, idle);
  await request();
  assert.equal((await readAnalogSettings(fake)).antennas, "All four");
  assert.equal(readFileSync(conf, "utf8"), initial.replace("antenna=0", "antenna=9"));
  assert.equal(readFileSync(cmd, "utf8"), "set-antenna four\n");
  writeFileSync(file, live.replace("recording=0", "recording=1"));
  await assert.rejects(setAnalogSettings(fake, { antennas: "Both combined" }), /stop DVR/);
  assert.equal((await readAnalogSettings(fake)).antennas, allFour);
  writeFileSync(file, live);
  await setAnalogSettings(fake, { antennas: "Both combined" });
  await request();
  await setAnalogSettings(fake, { antennas: "Best one" });
  assert.equal(readFileSync(conf, "utf8"), initial);
  assert.equal(readFileSync(cmd, "utf8"), "set-antenna four\nset-antenna dual\nset-antenna four\nset-antenna auto\n");
  assert.deepEqual(fake.rootCommands, []);
});

test("N3 reports all four only with a complete live mask, and shows the actual fallback", async t => {
  const fake = makeFake();
  t.after(() => rmSync(fake.dir, { recursive: true, force: true }));
  const file = join(fake.dir, cfg.status.slice(1));
  mkdirSync(join(file, ".."), { recursive: true });
  const live = "die=Sparrow2-Analog-RX\nlink=1\n";
  writeFileSync(file, live + "ant_active=DUAL2+3\n");
  const legacy = (await readAnalogStatus(fake)).status;
  assert.equal(activeAntenna(legacy), "DUAL2+3");
  assert.equal(legacy.four_gaps, undefined);
  assert.equal(legacy.four_mask, undefined);
  writeFileSync(file, live + "ant_active=FOUR\nfour_capable=1\nfour_fallback=0\nfour_mask=15\nfour_gaps=0\n");
  const { status } = await readAnalogStatus(fake);
  assert.deepEqual([status.four_capable, status.four_fallback, status.four_mask, status.four_gaps], [1, 0, 15, 0]);
  assert.equal(activeAntenna(status), "All four");
  for (const changed of [{ link: 0 }, { die: "Stock-O4-Digital" }, { die: "Sparrow2-HDZero-RX" },
    { four_mask: 3 }, { four_mask: undefined }, { four_fallback: 1 }, { dual_fallback: 1 }, { four_capable: 0 }])
    assert.equal(activeAntenna({ ...status, ...changed }), "—");
  for (const active of ["DUAL2+3", "ANT2"])
    assert.equal(activeAntenna({ ...status, ant_active: active, four_fallback: 1 }), active + " (fallback)");
  writeFileSync(file, live + "ant_active=DUAL2+3\nfour_capable=1\nfour_fallback=1\nfour_reason=samples lost\nfour_mask=0\nfour_gaps=0\n");
  assert.equal(activeAntenna((await readAnalogStatus(fake)).status), "DUAL2+3 (fallback: samples lost)");
});

test("N3 settings: a choice rewrites its analog.conf keys in place and sends the receiver its lines", async () => {
  const fake = makeFake();
  try {
    const conf = join(fake.dir, cfg.config.slice(1)), cmd = join(fake.dir, cfg.commands.slice(1));
    mkdirSync(join(conf, ".."), { recursive: true });
    await assert.rejects(setAnalogSettings(fake, { bandwidth: "10 MHz" }), /Install and start/);
    writeFileSync(conf, "theme=it's mine\nrx_bw=20\naspect=1\nscale_mode=0\ntemporal_filter=1\n", { mode: 0o600 });
    writeFileSync(cmd, "");
    const before = await readAnalogSettings(fake);
    assert.deepEqual([before.bandwidth, before.picture_shape, before.temporal_filter, before.click_filter, before.channel],
      ["20 MHz", "16:9", "On", null, null]);

    await setAnalogSettings(fake, { bandwidth: "10 MHz", picture_shape: "Native", click_filter: "Median 3", channel: "R1" });
    assert.equal(readFileSync(conf, "utf8"), "theme=it's mine\nrx_bw=10\naspect=1\nscale_mode=1\ntemporal_filter=1\nclick_filter=2\n");
    assert.equal(statSync(conf).mode & 0o777, 0o600);
    assert.equal(readFileSync(cmd, "utf8"), "set-rxbw 10\nset-scale 1\nset-clickmed 3\nset-mode analog band R ch 1 freq 5658\n");
    assert.equal((await readAnalogSettings(fake)).picture_shape, "Native");

    await assert.rejects(setAnalogSettings(fake, { temporal_filter: "Off", bandwidth: "40 MHz" }), /Unknown N3 setting bandwidth=40 MHz/);
    assert.match(readFileSync(conf, "utf8"), /temporal_filter=1/);   // a refused change writes nothing
  } finally {
    rmSync(fake.dir, { recursive: true, force: true });
  }
});

test("N3 camera profiles keep only known picture controls and preserve a managed preset's manual filters", () => {
  const settings = { picture_shape: "16:9", picture_preset: "Custom", color_sat: "80%", click_filter: "Median 3",
    hold_lost_lines: "Off", temporal_filter: "On", deinterlace: "Bob",
    channel: "R1", mode: "Analog", antennas: "Both combined", hud_color: "Cyan", bandwidth: "10 MHz", standard: "PAL" };
  const custom = cameraPicture(settings);
  assert.deepEqual(custom, { picture_shape: "16:9", picture_preset: "Custom", color_sat: "80%", click_filter: "Median 3",
    hold_lost_lines: "Off", temporal_filter: "On", deinterlace: "Bob" });
  const managed = cameraPicture({ ...settings, picture_preset: "Rescue", color_sat: null });
  assert.deepEqual(managed, { picture_shape: "16:9", picture_preset: "Rescue", deinterlace: "Bob" });
  const profiles = [{ name: "Whoop", picture: custom }, { name: "Garaż", picture: managed }];
  assert.deepEqual(parseCameraProfiles(JSON.stringify(profiles)), profiles);
  assert.deepEqual(cameraChanges(profiles[0], settings), {});
  assert.deepEqual(cameraChanges(profiles[1], settings), { picture_preset: "Rescue" });
});

test("N3 rejects malformed storage, duplicate camera names and commands disguised as picture settings", () => {
  const p = { name: "Pilot", picture: { picture_shape: "Native" } };
  assert.deepEqual(parseCameraProfiles(null), []);
  assert.throws(() => parseCameraProfiles("{"));
  for (const value of [null, {}, [null], [{ name: "", picture: p.picture }], [p, { ...p, name: "PILOT" }],
    [{ name: "Empty", picture: {} }], [{ name: "Damaged", picture: { picture_shape: "toString" } }],
    [{ name: "Damaged", picture: { picture_preset: "Rescue", temporal_filter: "Off" } }],
    [{ name: "Unsafe", picture: { ...p.picture, channel: "R1" } }],
    [{ name: "Unsafe", picture: { color_sat: "80%\nset-mode digital" } }]])
    assert.throws(() => parseCameraProfiles(JSON.stringify(value)), /Invalid N3 camera/);
});

test("N3 camera profiles protect edits in other tabs and report blocked storage", () => {
  const values = new Map<string, string>();
  const storage = {
    getItem(key: string) { return values.get(key) ?? null; },
    setItem(key: string, value: string) { values.set(key, value); },
  };
  const next = [{ name: "Cam", picture: { color_sat: "80%" } }];
  const created = saveCameraProfiles(storage, null, next);
  assert.ok(created);
  assert.deepEqual(parseCameraProfiles(storage.getItem(cameraProfilesKey)), next);
  assert.equal(saveCameraProfiles(storage, null, []), null);
  assert.equal(storage.getItem(cameraProfilesKey), created.raw);
  assert.throws(() => saveCameraProfiles(storage, created.raw, [...next, ...next]), /Invalid/);
  assert.throws(() => saveCameraProfiles({ ...storage, setItem() { throw Error("Quota"); } }, created.raw, []), /Quota/);
  assert.equal(storage.getItem(cameraProfilesKey), created.raw);
  assert.deepEqual(saveCameraProfiles(storage, created.raw, [])?.profiles, []);
});

test("N3 recalling a camera profile updates only changed picture keys and honors the saturation migration", async () => {
  const fake = makeFake();
  try {
    const conf = join(fake.dir, cfg.config.slice(1)), cmd = join(fake.dir, cfg.commands.slice(1));
    mkdirSync(join(conf, ".."), { recursive: true });
    writeFileSync(conf, "antenna=5\nrx_bw=20\nhud_side=2\ncolor_sat=60\naspect=1\nscale_mode=0\npicture_preset=0\ntemporal_filter=1\n");
    writeFileSync(cmd, "");
    const before = await readAnalogSettings(fake);
    assert.equal(before.color_sat, "100%");
    const profile = { name: "Night", picture: { color_sat: "60%", picture_shape: "16:9", picture_preset: "Sharp" } };
    await setAnalogSettings(fake, cameraChanges(profile, before));
    assert.equal(readFileSync(cmd, "utf8"), "set-sat 60\nset-preset 2\n");
    const after = await readAnalogSettings(fake);
    assert.deepEqual(after, { ...before, color_sat: "60%", picture_preset: "Sharp" });
    assert.deepEqual(cameraChanges(profile, after), {});
  } finally {
    rmSync(fake.dir, { recursive: true, force: true });
  }
});

test("N3 blocks manual start during a radio switch or with the launcher disabled, and Stop on lost Analog", async () => {
  const fake = makeFake();
  try {
    const file = join(fake.dir, cfg.status.slice(1));
    const lock = join(fake.dir, cfg.radioLock.slice(1));
    mkdirSync(join(file, ".."), { recursive: true });
    writeFileSync(file, "die=Stock-O4-Digital\nlink=0\n");
    const old = Math.floor(Date.now() / 1000) - 60;
    utimesSync(file, old, old);
    const read = async () => ({ ...await readAnalogStatus(fake), killSwitch: false });
    assert.equal(n3RuntimeBlock(await read()), "");
    assert.match(n3RuntimeBlock({ ...await read(), killSwitch: true }), /Start at power-on/);
    mkdirSync(lock, { recursive: true });
    assert.match(n3RuntimeBlock(await read()), /Switching/);
    writeFileSync(file, "die=Sparrow2-Analog-RX\nlink=1\n");
    assert.equal(n3VideoStatus(await read()).live, false);
    writeFileSync(join(lock, "live"), "");
    assert.equal((await read()).switching, false);
    assert.equal((await read()).running, true);
    rmSync(lock, { recursive: true });
    assert.equal(n3RuntimeBlock(await read()), "");
    writeFileSync(file, "die=Sparrow2-Analog-RX\nlink=0\n");
    assert.match(n3RuntimeBlock(await read()), /Return to DJI/);
    writeFileSync(file, "die=Stock-O4-Digital\nlink=0\n");
    assert.equal(n3RuntimeBlock(await read()), "");
    assert.deepEqual(fake.rootCommands, []);
  } finally {
    rmSync(fake.dir, { recursive: true, force: true });
  }
});

/** All four on the goggles: the receiver holds the lock until it has restarted DJI's radio, `handBackMs` after the command. */
function allFourRunning(t: { after(f: () => void): void }, link: 0 | 1, handBackMs: number) {
  const fake = makeFake(), events: string[] = [];
  const file = join(fake.dir, cfg.status.slice(1)), lock = join(fake.dir, cfg.radioLock.slice(1));
  mkdirSync(join(file, ".."), { recursive: true });
  mkdirSync(lock, { recursive: true });
  writeFileSync(join(lock, "live"), "");
  writeFileSync(join(fake.dir, cfg.commands.slice(1)), "");
  const status = (die: string, on: number) => writeFileSync(file, `die=${die}\nlink=${on}\nversion=9.2.0\n`);
  status("Sparrow2-Analog-RX", link);
  let timer: NodeJS.Timeout | undefined;
  t.after(() => { clearTimeout(timer); rmSync(fake.dir, { recursive: true, force: true }); });
  const dev = { ...fake, async sh(cmd: string) {
    const r = await fake.sh(cmd);
    if (!cmd.includes("set-mode digital")) return r;
    events.push("asked");
    rmSync(join(lock, "live"));
    timer = setTimeout(() => { events.push("handed back"); rmSync(lock, { recursive: true }); status("Stock-O4-Digital", 0); }, handBackMs);
    return r;
  } };
  const root = async (cmd: string) => { if (cmd.includes("pkill -x s2_sdr_daemon")) events.push("ended"); return "ran" as const; };
  return { dev, root, events, file, lock };
}

test("N3 Stop ends the receiver only after it has given the radio back, also without a picture", async t => {
  for (const link of [1, 0] as const) {
    const n3 = allFourRunning(t, link, 900);
    await stopAnalog(n3.dev, n3.root, 10_000);
    assert.deepEqual(n3.events, ["asked", "handed back", "ended"], `link=${link}`);
    assert.equal(n3RuntimeBlock({ ...await readAnalogStatus(n3.dev), killSwitch: false }), "");
  }
});

test("N3 Stop never cuts a slow return to DJI short", async t => {
  const n3 = allFourRunning(t, 1, 60_000);
  await assert.rejects(stopAnalog(n3.dev, n3.root, 1200), /still returning the radio/);
  assert.deepEqual(n3.events, ["asked"]);
});

test("N3 Stop leaves the receiver running if Avatar recovery fails during the wait", async t => {
  const n3 = allFourRunning(t, 0, 60_000);
  const dev = { ...n3.dev, async sh(cmd: string) {
    const result = await n3.dev.sh(cmd);
    if (cmd.includes("set-mode digital")) writeFileSync(n3.file, "die=Avatar-Recovery-Failed\nversion=9.2.0\n");
    return result;
  } };
  await assert.rejects(stopAnalog(dev, n3.root, 5000), /Restart the goggles/);
  assert.deepEqual(n3.events, ["asked"]);
});

test("N3 Stop does not wait for a receiver that is idle or has already ended", async t => {
  const n3 = allFourRunning(t, 1, 60_000);
  const old = Date.now() / 1000 - 60;
  utimesSync(n3.file, old, old);
  await stopAnalog(n3.dev, n3.root, 10_000);
  assert.deepEqual(n3.events, ["ended"]);
  rmSync(n3.lock, { recursive: true });
  writeFileSync(n3.file, "die=Stock-O4-Digital\nlink=0\nversion=9.2.0\n");
  await stopAnalog(n3.dev, n3.root, 10_000);
  assert.deepEqual(n3.events, ["ended", "ended"]);
});

test("N3 a lock left by a crash or a power cut does not block the page for good", async t => {
  const n3 = allFourRunning(t, 0, 60_000);
  rmSync(join(n3.lock, "live"));
  const at = (path: string, ago: number) => utimesSync(path, Date.now() / 1000 - ago, Date.now() / 1000 - ago);
  at(n3.file, 3600);
  const block = async () => n3RuntimeBlock({ ...await readAnalogStatus(n3.dev), killSwitch: false });
  for (const ago of [0, 60]) { at(n3.lock, ago); assert.match(await block(), /Switching/, `${ago} s`); }
  // The goggles' clock can also start again after the battery was off: then the lock is from the future.
  for (const ago of [300, 86_400, -3600]) { at(n3.lock, ago); assert.equal(await block(), "", `${ago} s`); }
});

test("N3 settings use the live mode and tuned channel, ignoring stale, empty and malformed status", async () => {
  const fake = makeFake();
  try {
    const status = join(fake.dir, cfg.status.slice(1));
    mkdirSync(join(status, ".."), { recursive: true });
    writeFileSync(join(fake.dir, cfg.config.slice(1)), "mode=1\nband=R\nchannel=0\nrx_bw=10\n");
    const read = async () => {
      const s = await readAnalogSettings(fake);
      assert.equal(s.bandwidth, "10 MHz");
      return [s.mode, s.channel];
    };
    assert.deepEqual(await read(), [null, null]);
    writeFileSync(status, "");
    assert.deepEqual(await read(), [null, null]);
    writeFileSync(status, "die=Sparrow2-Analog-RX\nlink=0\ntuned_band=0\ntuned_ch=8\n");
    assert.deepEqual(await read(), ["Analog", "A8"]);
    const old = Math.floor(Date.now() / 1000) - 60;
    utimesSync(status, old, old);
    assert.deepEqual(await read(), [null, null]);
    writeFileSync(status, "die=Sparrow2-Analog-RX\ntuned_band=4\ntuned_ch=8x\n");
    assert.deepEqual(await read(), ["Analog", null]);
    writeFileSync(status, "die=Stock-O4-Digital\nlink=1\ntuned_band=4\ntuned_ch=3\nant_active=DUAL2+3\n");
    assert.deepEqual(await read(), ["DJI", null]);
    const snapshot = await readAnalogSettings(fake, { running: false, status: { link: 1 } });
    assert.equal(snapshot.mode, null);
  } finally {
    rmSync(fake.dir, { recursive: true, force: true });
  }
});

test("N3 HUD changes send one complete command and preserve the other settings", async () => {
  const fake = makeFake();
  try {
    const conf = join(fake.dir, cfg.config.slice(1)), cmd = join(fake.dir, cfg.commands.slice(1));
    mkdirSync(join(conf, ".."), { recursive: true });
    writeFileSync(conf, "rx_bw=10\nhud_color=2\nhud_font=1\n");
    writeFileSync(cmd, "");
    await setAnalogSettings(fake, { hud_side: "Left", hud_size: "Large" });
    assert.equal(readFileSync(cmd, "utf8"), "set-hud-cfg 2 1 1 2 2\n");
    await setAnalogSettings(fake, { hud_color: "Violet", hud_layout: "Bottom bar", hud_font: "Tactical" });
    const s = await readAnalogSettings(fake);
    assert.deepEqual([s.hud_side, s.hud_layout, s.hud_font, s.hud_size, s.hud_color, s.bandwidth],
      ["Left", "Bottom bar", "Tactical", "Large", "Violet", "10 MHz"]);
    const sent = "set-hud-cfg 2 1 1 2 2\nset-hud-cfg 2 0 2 2 7\n";
    assert.equal(readFileSync(cmd, "utf8"), sent);
    writeFileSync(conf, "hud_font=9\n");
    await assert.rejects(setAnalogSettings(fake, { hud_side: "Off" }), /Invalid N3 hud_font/);
    await assert.rejects(setAnalogSettings(fake, { hud_color: "Not available" }), /Unknown N3 setting/);
    const unverified = { ...fake, sh: async (cmd: string) => cmd.startsWith("getprop")
      ? { code: 0, out: "e3t_zv300\nzv300\n29024\narm64-v8a\n\n\nunknown" }
      : fake.sh(cmd) };
    await assert.rejects(setAnalogSettings(unverified, { hud_font: "Tactical", bandwidth: "20 MHz" }), /Cannot verify/);
    assert.equal(readFileSync(conf, "utf8"), "hud_font=9\n");
    assert.equal(readFileSync(cmd, "utf8"), sent);
  } finally {
    rmSync(fake.dir, { recursive: true, force: true });
  }
});
