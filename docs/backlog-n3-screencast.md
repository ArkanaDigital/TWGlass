# Screen Cast untuk Goggles N3

Status: **jalur host dan capture layar sudah jalan di perangkat** (2026-12-26).
Tujuannya menyalurkan tampilan goggles N3 (liveview H.264 dari display capture: DJI O4/drone
dengan OSD, Analog FPV, HDZero, dan UI) ke PC, memakai penerima PC `ark-goggles`
(repo ark-race-monitor) atau `tg screencast --host`.

## Yang sudah jalan

Tanpa perintah host (setelah N3 Analog terpasang permanen dan root ADB aktif):

- **Mods → Screen Cast** di console TWGlass N3 menyalakan/mematikan jembatan. Sakelar
  tersimpan lewat `/data/local/tmp/odji/screencast.off`.
- Boot hook N3 menyalakan display capture (`tw-screensrc 1`) setelah UI mod selesai start,
  menjalankan bridge `--listen=127.0.0.1:47800` secara default bila belum dimatikan dari menu,
  dan menjaga root ADB aktif di USB (sama seperti `tg adb --persist`) agar PC langsung menemukan N3.
- `ark-goggles` (Ark Race Monitor) mendeteksi N3 di USB, memasang `adb forward tcp:47800
  tcp:47800` sendiri, lalu menemukan **DJI Goggles N3** sebagai sumber Screen Cast.

```sh
./tg adb --persist                         # sekali: root ADB tetap ada setelah reboot
./tg screencast --n3 --out=lv.h264         # rekam liveview/screen capture lewat ADB
./tg screencast --n3 --serve               # fallback: bridge + forward 127.0.0.1:47800 untuk ark-goggles
./tg screencast --n3 --stop                # hentikan jembatan N3 dan hapus forward tetap
```

Yang dilakukan `tg screencast --n3`:

- Membangun dua biner arm64 lewat NDK:
  - `screencast_bridge` — sumber yang sama dengan mod Goggles 3, dengan mode
    `--listen=127.0.0.1:47800` (tanpa Network mod/discovery, tetap hidup sampai dimatikan).
  - `tw-screensrc` — helper kecil yang memanggil `libmediabinder.so`
    (`IMediaBinderService.setParameter("stream_source_type", 1)`) di domain `dji_services`.
- Keduanya disalin ke `/vendor/tw-screencast` dan `/vendor/tw-screensrc` (karena
  `dji_services` ditolak SELinux saat mengeksekusi `/data`), dengan remount `/vendor` rw,
  SHA-256 diverifikasi, lalu `/vendor` dikembalikan read-only.
- Script dan config ada di `/data/local/tmp/odji/screencast/`.
- `tw-screensrc 1` dijalankan dulu sebelum bridge start, lalu bridge diluncurkan lewat
  handler log-export N3 di `u:r:dji_services:s0` (atau langsung oleh menu/boot hook di domain
  yang sama).
- `tg screencast --n3` membuka `adb forward` acak dan menyambung sebagai penerima TCP;
  `--n3 --serve` memakai forward lokal tetap `47800` untuk `ark-goggles`.

## Temuan: kenapa sebelumnya tanpa drone tidak ada frame

Di N3, `/system/etc/app_liveview_pipe.json` membaca display dari `zv900_liveview_lcdc_chn`
lewat `LiveviewObjectLcdc` lalu meng-encode ke `zv900_app_liveview_chn`. Namun
`dji_media_server` boot dengan `stream_source_type=0`, sehingga pipeline tidak punya sumber
LCDC dan channel tidak mengirim frame walaupun `mdc_connect`/`create_receiver` sukses.
Goggles 3 menyalakan sumber ini secara default; N3 tidak punya pilihan UI-nya.

`stream_source_type=1` menyalakan sumber LCDC display. Karena itu yang ditangkap adalah
komposisi layar goggles, bukan hanya feed drone: DJI O4 (idle/drone + OSD), Analog FPV, dan
HDZero yang digambar ke layar semuanya masuk ke stream H.264 yang sama.

Helper `tw-screensrc` juga dipanggil dari boot hook N3 (`/vendor/odji_boot.sh`, setelah
kill switch `DISABLED` dicek), jadi setelah boot default-nya capture sudah aktif. Perintah
`tg screencast --n3` tetap memanggilnya lagi supaya tetap jalan walau boot hook belum
diperbarui atau media server restart.

## Yang sudah dipastikan di perangkat

Satu N3 (`01.00.0900`, build `29024`, tanpa aircraft):

- Sebelum `stream_source_type=1`: `mdc_connect`/`get_channel`/`create_receiver` sukses,
  tetapi 0 frame (`no frame within 4 s`), dan `logcat` tidak menunjukkan pipeline LCDC
  berjalan.
- Setelah `tw-screensrc 1`: bridge mengirim H.264 1920x1080; satu sesi 5 detik mencatat
  301 frame, ~13 Mbit/s, 0 dropped. Rekaman 7 detik menghasilkan 229 frame yang dibaca
  ffprobe.
- Mode Analog (N3 Analog receiver di R1, tanpa VTX): rekaman `tg screencast --n3` tetap
  mengalir (164 frame dalam ~3 detik; status `die=Sparrow2-Analog-RX`).
- `tg screencast --n3` dari `stream_source_type=0` menyalakan source lewat helper dan
  langsung mendapat frame; `--n3 --stop` menghentikan bridge dan forward.
- Boot hook (`/vendor/odji_boot.sh` dan salinannya di `/data/local/tmp/odji/`) sudah
  memanggil `/vendor/tw-screensrc 1` bila ada.
- `/vendor` kembali read-only, SHA-256 kedua biner cocok, `/system` tidak disentuh.

## Tombol menu dan deteksi race monitor (validated di perangkat, 2026-12-26)

- Menu N3: baris **Mods → Screen Cast** (sakelar ON/OFF) menjalankan `/vendor/tw-screensrc 1`
  lalu `/vendor/tw-screencast --listen=127.0.0.1:47800`, atau `--stop`, langsung dari
  `dji_glasses` di domain `dji_services`. Status dibaca dari kunci `bridge.lock`.
- Boot hook menjalankan bridge secara default (`screencast.off` mencegahnya setelah dimatikan
  dari menu). Bridge mode `--listen` tidak lagi keluar sendiri setelah 30 menit tanpa PC.
- `ark-goggles` menjalankan `adb forward tcp:47800 tcp:47800` sendiri saat N3 terlihat di ADB,
  lalu menambahkan `127.0.0.1:47800` sebagai **DJI Goggles N3** tanpa `./tg`.
- **Tervalidasi di perangkat (satu N3, 2026-12-26):** install bundle baru; boot hook menyalakan
  bridge `127.0.0.1:47800`; `ark-goggles` memasang forward otomatis dan menemukan **DJI Goggles
  N3**; tombol **Mods → Screen Cast** ON/OFF dari tombol fisik (ON menyalakan helper + bridge,
  OFF menulis `screencast.off` dan menghentikan bridge); rekaman H.264 1920x1080 mengalir lewat
  forward (193–247 frame per 4–5 detik).
- **Belum tervalidasi:** auto-start setelah power-cycle penuh, re-arm ADB otomatis setelah
  power-cycle, dan sakelar OFF bertahan setelah reboot.

## Yang masih terbuka

- **Dengan drone**: cek liveview + OSD DJI O4 langsung dari drone.
- **HDZero**: cek frame dengan kamera HDZero terhubung (secara desain sama-sama lewat
  display capture, belum diuji dengan kamera).
- **Kamera NV12 (`--source=drone`)**: belum diuji di N3.
- **`ark-goggles` eksternal**: receiver PC eksternal lewat forward otomatis maupun `--n3 --serve` belum diuji.
- **UI N3**: tombol ada di console analog-n3; verifikasi tombol di layar N3 fisik masih terbuka.
- `mods/screencast/mod.json` tetap hanya `zv902`: N3 tidak menjalankan runtime mod
  TWGlass/tgd/control link, jadi N3 memakai biner mandiri lewat CLI.
