import { execFileSync } from "node:child_process";
import { rmSync } from "node:fs";
import { join } from "node:path";
import { tmpDir } from "../../../host/leftovers.ts";
import { ccSanitized, hostC } from "../../../host/testing.ts";

hostC.test("N3 stages analog fields, tracks display cycles and keeps the flight controller's text still", t => {
  const dir = tmpDir("tw-n3-fields-");
  t.after(() => rmSync(dir, { recursive: true, force: true }));
  const bin = join(dir, "fields");
  const src = "mods/analog/n3/analog-n3/sdr/cvbs";
  ccSanitized(bin, "mods/analog/test/n3-field-layer.c", ["-std=gnu11", "-O2", "-Imods/analog"],
    [...["cvbs.c", "cvbs_sync.c", "cvbs_line.c", "cvbs_field.c"].map(file => join(src, file)), "mods/analog/view/picture.c", "-ldl", "-lpthread", "-lm"]);
  t.diagnostic(execFileSync(bin, { encoding: "utf8", timeout: 20_000 }).trim());
});
