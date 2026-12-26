# Screen Cast untuk Goggles N3

Status: **jalur host sudah jalan di perangkat** (2026-12-26), belum otomatis saat boot.
Tujuannya menyalurkan video goggles N3 (liveview H.264 + OSD, dan nantinya kamera NV12
tanpa OSD) ke PC, sama seperti Screen Cast di Goggles 3, memakai penerima PC
`ark-goggles` (repo ark-race-monitor) atau `tg screencast --host`.

## Yang sudah jalan

```sh
./tg adb                                   # root ADB sesi ini (kalau belum)
./tg screencast --n3 --out=lv.h264         # build, deploy, jalankan, putar/ rekam, lalu stop
./tg screencast --n3 --serve               # biarkan jembatan + forward 127.0.0.1:47800 untuk ark-goggles
./tg screencast --n3 --stop                # hentikan jembatan N3 dan hapus forward tetap
```

Yang dilakukan `tg screencast --n3`:

- Membangun `screencast_bridge` arm64 lewat NDK (`buildN3Screencast`), sumber yang sama
  dengan mod Goggles 3, lalu memasukkannya juga ke bundle N3 Analog (`/vendor/tw-screencast`).
- Menyimpan biner, `go.sh`, `stop.sh`, dan `sc.conf` di `/data/local/tmp/tw-screencast/`.
- Menyalin biner ke `/vendor/tw-screencast` bila SHA-256 berbeda: `/vendor` di-remount
  rw, `cp` dijalankan lewat handler log-export N3 di `dji_services`, lalu `/vendor`
  dikembalikan read-only dan SHA-256 diverifikasi. Ini perlu karena `dji_services`
  ditolak SELinux saat mengeksekusi binary dari `/data`.
- Menjalankan `screencast_bridge --listen=127.0.0.1:47800` lewat handler log-export N3,
  jadi proses hidup di `u:r:dji_services:s0` tanpa perlu Network mod atau link palsu.
- Membuka `adb forward` ke port itu dan menyambungkan `tg screencast` sebagai penerima
  TCP biasa. Untuk `--serve`, forward lokal tetap di `47800` agar `ark-goggles` bisa
  langsung menyambung ke `127.0.0.1:47800`.

Bridge mendapat mode `--listen[=ADDR:PORT]` (tetap memakai protokol kabel yang sama):
tanpa Network mod, tanpa discovery UDP, hanya listener TCP di alamat itu.

## Yang sudah dipastikan di perangkat

Satu N3 (`01.00.0900`, build `29024`, tanpa aircraft, dengan N3 Analog receiver
terpasang):

- `screencast_bridge` arm64 dari NDK berhasil dijalankan dari `/vendor/tw-screencast`
  setelah diluncurkan handler log-export; log menunjukkan `mode listen`,
  `listening on 127.0.0.1 TCP 47800`.
- PC tersambung lewat `adb forward` dan log jembatan menunjukkan
  `casting the liveview stream, H.264 1920x1080`; pustaka media DJI
  (`libmdcclient.so`, `libmdcbuffer.so`, `libduml_hal.so`) berhasil dimuat dan
  `mdc_connect` / `mdc_service_get_channel` berhasil di domain `dji_services`
  (tidak ada penolakan SELinux).
- Tanpa aircraft tidak ada frame yang dikirim (`no frame within 4 s` di PC). Berbeda dari
  Goggles 3 yang pipeline liveview-nya terus meng-encode layar idle, di N3 pipeline
  `app_liveview_pipe.json` (`zv900_liveview_lcdc_chn` -> encoder -> `zv900_app_liveview_chn`)
  tidak berjalan sampai state machine `app_liveview_sm_controller` di `dji_sys` dinyalakan
  (misalnya oleh tautan aircraft / DJI Fly). Channel-nya ada dan subscribe berhasil, tetapi
  belum ada access unit yang dikirim. Prop pabrik `test.applv.enable`/`test.applv.func.on`
  hanya membuat `dji_sys` membuka receiver-nya sendiri; bridge tetap tidak mendapat frame
  (prop sudah dikembalikan ke 0). Uji gambar dengan drone terhubung / liveview aktif masih
  terbuka.
- `/vendor` kembali read-only dan SHA-256 `/vendor/tw-screencast` sama dengan biner
  yang di-stage. `/system` tidak disentuh.

## Catatan implementasi

- Path N3 ada di `contract/targets.json` (`zv300.screencast`).
- Biner `/data/local/tmp/tw-screencast/screencast_bridge` tidak bisa dieksekusi langsung
  oleh `dji_services` (`Permission denied`), jadi hanya dipakai sebagai staging untuk
  disalin ke `/vendor/tw-screencast`.
- Perintah log-export tidak boleh diakhiri `&` (bisa dijalankan dua kali di sh N3);
  `go.sh` memakai `setsid ... &` di dalam berkas script.
- Akses USB macOS kadang mengembalikan daftar kosong sesaat setelah klaim ditutup;
  `withN3Root` mengulang pembacaan perangkat sebentar.

## Yang masih terbuka

- **Uji gambar dengan drone terhubung**: verifikasi liveview + OSD sampai frame nyata,
  lalu coba `ark-goggles` eksternal lewat `--n3 --serve`.
- **Kamera NV12 (`--source=drone`)**: belum diuji; jembatan memaksa `--scale=4` untuk
  NV12 di mode network/listen, tetapi channel decoder N3 belum diverifikasi.
- **Peluncuran permanen**: belum masuk boot-hook N3 (`/vendor/odji_boot.sh`), jadi
  jembatan hanya hidup saat dijalankan dari host (`--n3` atau `--n3 --serve`).
  Kalau nanti ditambahkan, harus menghormati kill switch `/data/local/tmp/odji/DISABLED`.
- **UI N3**: belum ada tombol di console analog-n3; sementara lewat CLI host.
- `mods/screencast/mod.json` tetap hanya `zv902`: N3 tidak menjalankan runtime mod
  TWGlass/tgd/control link, jadi N3 memakai biner mandiri lewat CLI, bukan paket mod G3.
