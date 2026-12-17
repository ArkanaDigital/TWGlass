// Run with Node, librsvg and ImageMagick to regenerate the Select Aircraft tile.
import { execFileSync } from "node:child_process";
import { writeFileSync } from "node:fs";
import { fileURLToPath } from "node:url";

const svg = fileURLToPath(new URL("tile.svg", import.meta.url));
const png = execFileSync("rsvg-convert", ["-w", "800", "-h", "480", svg]);
const rgba = execFileSync("magick", ["png:-", "-filter", "Lanczos", "-resize", "200x120!", "-depth", "8", "rgba:-"], { input: png });
if (rgba.length !== 200 * 120 * 4) throw new Error("unexpected tile size");
const header = Buffer.alloc(12);
header.write("NC01");
header.writeUInt32LE(200, 4);
header.writeUInt32LE(120, 8);
writeFileSync(new URL("tile.rgba", import.meta.url), Buffer.concat([header, rgba]));
