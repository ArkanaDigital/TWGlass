// SPDX-License-Identifier: AGPL-3.0-or-later
import { readFileSync, statSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { prepareAvatar } from "./receiver-source.ts";
import targets from "../../../contract/targets.json" with { type: "json" };

type Chain = { cc: string; target: string; lld: string; objcopy: string; strip: string };

// One flat, checksummed executable in both N3 receiver variants. Neither the G3
// display controller nor unverified radio assets in the writable state directory
// belong in the N3 session.
export function buildAvatar(root: string, tmp: string, tc: Chain, run: (cmd: string, args: string[]) => void, liveFiles: string[]) {
  const dir = prepareAvatar(join(root, "mods/avatar"), tmp);
  const mod = JSON.parse(readFileSync(join(dir, "mod.json"), "utf8"));
  const radio = JSON.parse(readFileSync(join(dir, "contract.json"), "utf8")).avatar_n3;
  const images: Record<string, { src: string; ld: string; max: number }> = mod.build.images;
  for (const [name, image] of Object.entries(images)) {
    const bin = join(dir, "assets", name);
    run(tc.cc, ["--target=armv7em-none-eabi", "-mcpu=cortex-m7", "-mthumb", "-mfloat-abi=soft", "-O2",
      "-ffreestanding", "-fno-builtin", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-c", "-o", bin + ".o", join(dir, image.src)]);
    run(tc.lld, ["-T", join(dir, image.ld), "-o", bin + ".elf", bin + ".o"]);
    run(tc.objcopy, ["-O", "binary", bin + ".elf", bin]);
    const size = statSync(bin).size;
    if (!size || size > image.max) throw new Error("N3 Avatar: invalid image size for " + name);
  }
  const inputs: string[] = [...mod.assets.filter((s: string) => s.endsWith(".bin")), ...Object.keys(images).map(s => "assets/" + s)];
  const embedded = inputs.map(p => {
    const path = join(dir, p).replaceAll("\\", "/");
    return `AV_ASSET(${basename(p, ".bin")}, ${JSON.stringify(path)}, ${statSync(path).size})`;
  });
  writeFileSync(join(dir, "gen/embedded.inc"), embedded.join("\n") + "\n");

  // Adapt only the pinned source copy. N3 has a different stock set and
  // uses its own power sequence. Never toggle the G3 headband's power pins.
  function change(path: string, old: string, adapted: string) {
    const file = join(dir, path);
    const text = readFileSync(file, "utf8");
    if (text.split(old).length !== 2) throw new Error("N3 Avatar: review upstream " + path);
    writeFileSync(file, text.replace(old, adapted));
  }
  change("service/s2_loader.c", "static void ensure_power(", "static __attribute__((unused)) void ensure_power(");
  change("service/s2_loader.c", 'TG_PATH_RADIO_FIRMWARE_SET "/"', 'TG_PATH_RADIO_FIRMWARE "/" TG_AVATAR_N3_FIRMWARE_SET "/"');
  change("service/s2_loader.c", 'CALI_DIR "rf_nvram.bin"', 'SET_DIR "rf_nvram.bin"');
  change("service/s2_loader.c", "    ensure_power(TG_PATH_RADIO_POWER_1);\n    ensure_power(TG_PATH_RADIO_POWER_2);", "");
  change("include/ml_burst.h", 'FILE *f = fopen(path, "rb");',
    'extern FILE *n3_tables(const char *); FILE *f = n3_tables(path);');

  const music = join(root, "mods/music");
  const ui = join(root, "device/lib/ui");
  const receiver: string[] = mod.build.bins.fpvos_view.src.filter((p: string) =>
    !["video_out.c", "panel_out.c", "fpvos_enlarge.c", "fpvos_session.c"].includes(basename(p)));
  const exe = join(tmp, radio.binary);
  const n3 = targets.zv300;
  const cfg = n3.analog.n3Analog;
  run(tc.cc, [tc.target, "-O2", "-mcpu=cortex-a55", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
    "-ffunction-sections", "-fdata-sections", "-fstack-protector-strong", "-D_FORTIFY_SOURCE=2",
    "-Wl,--gc-sections", "-Wl,-z,max-page-size=4096", "-Wl,-z,relro,-z,now", "-Wl,--build-id=none",
    "-DTG_MUSIC_N3", "-DTG_AVATAR_N3", `-DMUSIC_FONTS=${JSON.stringify(join(ui, "font"))}`,
    `-DLIVE_FILES=${liveFiles.map(p => JSON.stringify(p)).join(",")}`,
    `-DN3_BUILD=${JSON.stringify(n3.incremental)}`, `-DN3_DIR=${JSON.stringify(cfg.stateDir)}`,
    `-DN3_RF_LOCK=${JSON.stringify(cfg.radioLock)}`, `-DN3_QUICK_MS=${n3.analog.menu.quickIdleMs}`,
    `-DAVATAR_VERSION=${JSON.stringify(mod.version)}`,
    ...[join(dir, "gen"), join(dir, "include"), join(music, "n3/include"), join(music, "n3"), join(music, "src"),
      join(music, "gen"), join(root, "device/sdk"), join(root, "device/runtime/common"), ui].flatMap(d => ["-I", d]),
    ...[...receiver, "avatar_menu.c", "n3/session.c", "n3/video.c", "n3/radio.c"].map(p => join(dir, p)),
    ...["n3/ui_n3.c", "n3/tgc.c", "src/film_decoder.c", "src/film_picture.c"].map(p => join(music, p)),
    join(ui, "draw.c"), "-ldl", "-lm", "-o", exe]);
  run(tc.strip, ["--strip-all", exe]);
  return exe;
}
