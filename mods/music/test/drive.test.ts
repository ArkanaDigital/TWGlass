// A USB drive in the socket: which of its partitions is mounted, and what happens when there is none to read or it is
// pulled out. The kernel's list of drives is a folder, and mount(2) the driver's.
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { after, before, beforeEach, test } from "node:test";
import { fileURLToPath } from "node:url";
import { tmpDir } from "../../../host/leftovers.ts";

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "../../..");
const TMP = tmpDir("music-drive-");
const BIN = join(TMP, "drive"), BLOCKS = join(TMP, "block");
before(() => execFileSync("cc", ["-O1", "-Wall", "-Wextra", "-std=gnu11", "-DTG_HOST", "-I", join(HERE, "../gen"), "-I", join(ROOT, "device/sdk"),
  "-I", join(ROOT, "device/runtime/common"), "-o", BIN, join(HERE, "drive_driver.c")]));
beforeEach(() => rmSync(BLOCKS, { recursive: true, force: true }));
after(() => rmSync(TMP, { recursive: true, force: true }));

function plugged(parts: Record<string, number>) {
  rmSync(BLOCKS, { recursive: true, force: true });
  for (const [name, size] of Object.entries({ mmcblk0: 15269888, mmcblk2p1: 62517248, ...parts })) {
    mkdirSync(join(BLOCKS, name), { recursive: true });
    writeFileSync(join(BLOCKS, name, "size"), `${size}\n`);
  }
}
const run = (...script: string[]) => execFileSync(BIN, { env: { ...process.env, TG_BLOCKS: BLOCKS }, input: script.join("\n") + "\n" }).toString().trim().split("\n");
const EXFAT = "iocharset=utf8", FAT = "utf8,shortname=mixed";

test("of a drive from a Mac the partition people use is mounted, not the small one before it", () => {
  plugged({ sda: 60000000, sda1: 409600, sda2: 59500000 });
  assert.deepEqual(run("takes /dev/block/sda2 exfat", "look", "look"), ["unmounted", `/dev/block/sda2 exfat ${EXFAT}: mounted`, "log: drive: sda2, exfat, 29052 MB", "1", "1", "unmounted", "1 0"]);
});

test("a FAT32 drive without partitions; a reader without a card, and the goggles' own card, are none", () => {
  plugged({ sda: 0, sdb: 15000000 });
  assert.deepEqual(run("takes /dev/block/sdb vfat", "look").slice(1, 4), [`/dev/block/sdb exfat ${EXFAT}: refused`, `/dev/block/sdb vfat ${FAT}: mounted`, "log: drive: sdb, vfat, 7324 MB"]);
  plugged({ sda: 0 });
  assert.deepEqual(run("look"), ["unmounted", "0", "1 0"]);
});

test("one that cannot be read is tried for five seconds, then the lists say why", () => {
  plugged({ sda: 1000000, sda1: 999000 });
  const out = run("look", "look", "look", "look", "look", "look");
  assert.equal(out.filter((l) => l.includes("vfat")).length, 5);
  assert.deepEqual(out.slice(-4), ["log: drive: sda1: Invalid argument", ...Array(2).fill("1 The USB drive cannot be read. Format it as exFAT or FAT32."), "1 0"]);
});
