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


## Camera-only 60 fps & switch sumber otomatis (validated di perangkat, 2026-12-27)

`stream_source_type` di N3 hanya menyalurkan satu sumber pada satu waktu:

- `1` (bawaan boot hook): app_liveview mengambil komposisi layar LCDC (H.264 1920x1080
  dengan OSD). Channel NV12 kamera bersih tidak terkirim.
- `0`: media server menyalurkan gambar bersih wireless decoder (NV12 1440x1080, tanpa OSD)
  lewat `zv900_liveview_lcdc_chn`/`zv900_liveview_pigeon_chn`; channel H.264 LCDC tidak terisi.

Bridge `tw-screencast` sekarang menjalankan `/vendor/tw-screensrc 1` untuk permintaan H.264
(**With OSD**) dan `/vendor/tw-screensrc 0` untuk permintaan NV12 (**Camera only**) sebelum
membuka sumber, lalu menunggu sebentar agar media server berpindah pipeline. Di G3 helper itu
tidak ada, jadi langkah ini dilewati.

- **Tervalidasi (drone O4 menyala, belum arm):** Camera-only NV12 mengalir (360x270 karena
  `--scale=4` loopback; `--fps=60` diterima bridge setelah batas `screencast_fps_max` naik ke
  60); With OSD H.264 1920x1080 dengan OSD mengalir setelah sesi sebelumnya memakai Camera-only,
  dan sebaliknya. Latensi frame pertama setelah pindah sumber sekitar 1-2 detik (With OSD)
  dan 4-5 detik (Camera-only, setelah channel wlvdec lalu fallback pigeon).
- **Belum tervalidasi:** 60 fps saat drone di-arm (sekarang 30 fps karena O4 belum arm).
- **Jalur 60 Mbps (`tw-hi60` + `mod_hi60.so`, port 47802):** encoder VENC kedua berjalan di
  samping Graph1 (app_liveview/recorder) dan baru mencapai ~10-13 fps 1920x1080 H.264 saat
  Graph1 aktif; `stopRecord`/`stopBgRecord` tidak menghentikan Graph1. Disimpan sebagai jalur
  bench/eksperimental, belum dipakai Race Monitor.

## Yang masih terbuka

- **Dengan drone**: cek liveview + OSD DJI O4 langsung dari drone dan 60 fps saat arm.
- **HDZero**: cek frame dengan kamera HDZero terhubung (secara desain sama-sama lewat
  display capture, belum diuji dengan kamera).
- **Kamera NV12 (`--source=drone`)**: tervalidasi dengan drone O4 menyala 2026-12-27 (30 fps,
  belum arm); 60 fps saat arm belum divalidasi.
- **Jalur 60 Mbps With OSD**: perlu cara menghentikan Graph1 agar encoder VENC kedua bisa 60 fps.
- **`ark-goggles` eksternal**: receiver PC eksternal lewat forward otomatis maupun `--n3 --serve` belum diuji.
- **UI N3**: tombol ada di console analog-n3; verifikasi tombol di layar N3 fisik masih terbuka.
- `mods/screencast/mod.json` tetap hanya `zv902`: N3 tidak menjalankan runtime mod
  TWGlass/tgd/control link, jadi N3 memakai biner mandiri lewat CLI.
