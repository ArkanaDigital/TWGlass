// Run with Node, librsvg and ImageMagick to regenerate the two G3 menu images.
import { execFileSync } from "node:child_process";
import { writeFileSync } from "node:fs";
import { fileURLToPath } from "node:url";

for (const [name, w, h] of [["icon", 104, 104], ["tile", 200, 120]]) {
  const svg = fileURLToPath(new URL(name + ".svg", import.meta.url));
  const png = execFileSync("rsvg-convert", ["-w", String(w * 4), "-h", String(h * 4), svg]);
  const rgba = execFileSync("magick", ["png:-", "-filter", "Lanczos", "-resize", `${w}x${h}!`, "-depth", "8", "rgba:-"], { input: png });
  if (rgba.length !== w * h * 4) throw new Error("unexpected " + name + " size");
  const header = Buffer.alloc(12);
  header.write("NC01");
  header.writeUInt32LE(w, 4);
  header.writeUInt32LE(h, 8);
  writeFileSync(new URL(name + ".rgba", import.meta.url), Buffer.concat([header, rgba]));
}
