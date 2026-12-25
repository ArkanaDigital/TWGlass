# Backlog: Screen Cast untuk Goggles N3

Catatan rencana, bukan jalur yang sudah jalan. Tujuannya menyalurkan video goggles N3
(liveview H.264 + OSD, dan kamera NV12 tanpa OSD) ke PC, sama seperti Screen Cast di
Goggles 3, memakai penerima PC `ark-goggles` (repo ark-race-monitor) yang sudah ada.

## Yang sudah dipastikan di perangkat

- Pipa liveview N3 sama dengan Goggles 3: `app_liveview_pipe.json` menuju
  `zv900_app_liveview_chn` (bitrate 10 Mbit/s di N3, 20 di G3). Pustaka media
  (`libmdcclient.so`, `libmdcbuffer.so`) ada di `/system/lib64`. Jadi biner
  `screencast_bridge` yang sama jalan di N3 dan sudah melayani TCP saat diuji.
- Penghalangnya cuma domain SELinux. N3 yang boot stock **enforcing** dan tidak bisa
  dibuat permissive dari sini (alamat `selinux_state` cuma diketahui untuk firmware
  Goggles 3; `setenforce`, berkas sysfs, dan `runcon` ditolak). Jembatan yang
  diluncurkan dari adb shell (domain `su`) ditolak saat menghubungi layanan media DJI
  ("cannot reach the media data service").

## Mekanisme yang direncanakan

Luncurkan `screencast_bridge` di domain **`dji_services`** — domain yang sama dengan
`dji_media_server` dan penerima analog N3 — lewat handler log-export N3 (jalur root
yang sama dengan `host/core/src/blackbox.ts`). Dari domain itu, jembatan bisa menjadi
penerima channel media seperti di Goggles 3.

`scripts/n3run.ts` adalah peluncur awalnya: membuka jalur root N3 dan menjalankan satu
perintah shell di `dji_services`. Resep ujinya:

```sh
# stage biner + skrip ke /data/local/tmp/tw-sc, lalu:
node_modules/.bin/tsx scripts/n3run.ts 'sh /data/local/tmp/tw-sc/go.sh'
# go.sh: jalankan screencast_bridge --network dengan link palsu (TG_NETWORK_BIN) agar
# melayani TCP 127.0.0.1:47800; lalu adb forward + sambung dari ark-goggles.
```

## Yang masih terbuka

- **Akses antarmuka DUML dari macOS**: membuka pipa log-export lewat paket `usb`
  memberi `LIBUSB_ERROR_ACCESS` saat perangkat sedang dipakai program lain atau saat
  driver CDC-ACM memegang antarmukanya. Perlu cara klaim yang andal di host ini.
- **`mods/screencast/mod.json`**: `platforms` baru memuat `zv902`. Tambahkan `zv300`
  setelah jalur di atas terbukti di perangkat.
- **Peluncuran permanen**: idealnya jembatan ikut diluncurkan lewat boot-hook N3 yang
  sudah ada (seperti penerima analog), bukan perintah sekali jalan.
- **Uji gambar**: belum ada verifikasi dengan drone benar-benar terhubung di N3.
