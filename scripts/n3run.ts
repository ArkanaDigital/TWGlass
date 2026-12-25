// Jalankan satu perintah shell di domain dji_services pada Goggles N3, lewat handler log-export
// (jalur root N3 yang sama dengan alat N3 lain). Dipakai untuk meluncurkan screencast_bridge agar
// bisa membaca layanan media DJI; adb shell biasa (domain su) ditolak SELinux enforcing.
//   node_modules/.bin/tsx scripts/n3run.ts "<perintah shell>"
import { N3Root } from "../host/core/src/usb.ts";
import { rootTarget } from "../host/core/src/targets.ts";
import { device } from "../host/core/src/contract.ts";

const cmd = process.argv[2];
if (!cmd) {
  console.error("usage: n3run.ts \"<shell command>\"");
  process.exit(2);
}
const usbMod = await import("usb");
const all = await new usbMod.WebUSB({ allowAllDevices: true }).getDevices();
const dji = all.filter((x) => x.vendorId === device.usb.vid);
const d = dji.find((x) => /goggle/i.test(x.productName ?? "")) ?? dji[0];
if (!d) {
  console.error("no DJI device on USB (another program may hold it)");
  process.exit(1);
}
const root = rootTarget("zv300");
if (!root) {
  console.error("the contract has no N3 log-export handler");
  process.exit(1);
}
const h = await N3Root.open(d, root, { verify: false, log: (s) => console.error(s) });
try {
  const reply = await h.run(cmd);
  console.log(`reply: ${reply}`);
  process.exit(reply === "ran" ? 0 : 1);
} finally {
  await h.close();
}
