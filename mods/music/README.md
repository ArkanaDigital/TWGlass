# Music (`music`)

Music while you fly, films while you don't: the MP3 files and the films on the goggles' SD card or a
[USB drive](#usb-drive), and films [from a phone](#from-a-phone), played to Bluetooth earbuds and
headphones of any make, or to headphones in the USB-C socket. Goggles 3 have no speaker.

Status: beta, Goggles 3 with 01.00.1600. Tried on the bench with one pair of goggles and AirPods Pro;
**not flown with yet**, and no other make tried. What was measured and what is still open is in
[docs/safety.md](../../docs/safety.md#validated-vs-not-yet-validated).

On Goggles N3 (`01.00.0900`) the same program runs as `/vendor/tw-music`, part of the N3 bundle: the player, the
songs and the films from the goggles' own storage, with the keys and the choices below. What differs there:

- Headphones go into the USB-C socket. The N3 has neither Bluetooth nor Wi-Fi, so films from a phone are missing as well.
- **Music**, **Songs** and **Movies** are rows of the TWGlass menu (stick left on the home screen, then Mods).
- Its screens lie over DJI's through the N3's display-hook, and a film's pictures on the display's video layer below
  them ([music_view.c](n3/music_view.c), [ui_n3.c](n3/ui_n3.c)). How that behaves on the goggles is
  [not looked at yet](../../docs/safety.md#n3-analog-receiver); the version before it left traces and could stop.

## Music

1. Copy MP3 files into a folder named `Music` on the SD card. Folders inside it are read too (four deep,
   500 songs at most). A `Music` folder in the goggles' internal storage works the same way.
2. More → TWGlass → Mods → Music → **Pair headphones**. Put the headphones in pairing mode (earbuds
   mostly: open the case, hold its button until the light blinks), choose them with the stick, press OK.
   Next time they connect by themselves when Music is switched on, also after the goggles were off.
3. **Hold the stick left** for half a second, on the home screen or over the live picture. The player opens at the
   edge of the picture. A short push to the left still opens the TWGlass console.

| Stick | In the player |
|---|---|
| OK | plays, pauses. Without headphones it tries the USB-C socket, then opens the pairing card |
| left, right | the song before, the next one. More than 3 s into a song, left starts it anew |
| up, down | volume; hold to go on |
| BACK | closes the player |

The player closes by itself 6 s after the last key and the music goes on. The buttons of the headphones play,
pause and skip as well. The **Music** switch on the mod's page starts playing, and off ends everything: the
music, the connection and the radio.

| Setting | Default | |
|---|---|---|
| Player position | Bottom | the edge the player opens at: Bottom, Left or Right |
| Shuffle | off | off: by file name, "2" before "10" |
| Volume at start | 40 % | each time Music is switched on; the last volume is not kept |

Headphones with a volume of their own (most) are set to it and followed when it is changed on them. For the
others, and on USB-C, the sound itself is made louder or softer.

The charge of AirPods and Beats stands by their name: the lower of the two sides in the player, each side
and the case in the pairing card.

## Films

[![A paused film with a subtitle, and the list of films, drawn on a PC over a made-up scene](../../docs/images/screenshots/goggles-films.jpg)](../../docs/images/screenshots/goggles-films.jpg)

1. Copy films into a folder named `Movies` on the SD card or in the goggles' internal storage. Folders inside it are
   read as with `Music`. A subtitle file goes beside its film and begins with the film's name (`Ridge.mkv`,
   `Ridge.en.srt`); any name will do when the film is the only one in its folder.
2. Leave your aircraft off and close Analog, HDZero and PC Display: they and a film need the same layer of the screen.
3. More → TWGlass → Mods → Music → **Movies**. OK plays a film from where you left it, the stick to the right from
   its start. A film you left within its first minute or its last moments starts anew.

**Close the film before you switch your aircraft on.** What DJI's live view does when an aircraft connects during a
film has not been tried.

| Stick | During a film |
|---|---|
| OK | pauses, plays |
| left, right | 10 s back or on. Held: a fast search, in larger steps the longer it is held |
| up, down | volume. While paused, up goes to the choices |
| BACK | puts the bar away, then closes the film. While paused, it closes the film at once |

| Choice | |
|---|---|
| Subtitles | off, or any that came with the film |
| Picture | the whole picture; wide, without black edges, which cuts off its sides or its top and foot; or stretched. A film higher than wide is always whole |
| Sound timing | the sound up to half a second earlier or later, for headphones that lag |

The choices are kept for the next film. The headphones' buttons pause, and jump 10 s. A film waits a moment for
headphones that are being connected, runs without any, and pauses when they are taken away. The goggles stay on while
a film runs. After ten minutes of pause it closes, because a still picture burns into the panels. If a film's
process hangs, the player ends it after ten seconds and gives you the list back.

| | Plays | Does not play |
|---|---|---|
| File | MP4, M4V, MOV, MKV | AVI, TS, WebM, MP4 in fragments |
| Picture | H.264 with 8 bits, H.265 with 8 or 10, up to 4096 × 2304 | AV1, VP9, DivX and Xvid, H.264 with 10 bits |
| Sound | AAC and MP3, 5.1 mixed to stereo | AC-3, E-AC-3, DTS, Opus, FLAC: the film runs without sound and says so |
| Subtitles | `.srt` and `.vtt` beside the film; SRT, ASS and MP4 text inside it; Latin letters | PGS and VobSub (pictures), other scripts |

This gives a film a sound it can play, and leaves its picture as it is:

```sh
ffmpeg -i film.mkv -map 0 -c copy -c:a aac -ac 2 film-aac.mkv
```

## USB drive

Plug a drive into the goggles' USB-C socket, with an adapter if its plug is the large one. Its songs and films join the
lists, whatever folder they are in (four deep), and **Movies** goes to them. No folder needs a certain name.

- It has to be formatted as exFAT or FAT32. NTFS and the Mac's own formats cannot be read, and the lists say so.
- The mod only reads it, so it can be pulled out at any time. A film from it then ends, and goes on from there the next
  time.
- The socket is taken, so the headphones have to be Bluetooth ones, and the goggles run on their battery.
- Of several partitions the largest is read.

**Not tried with a real drive yet**: whether the goggles give it enough power is open.

## From a phone

Films on an iPhone or an Android phone play on the goggles without an app from a store: the phone's browser sends them
over Wi-Fi while they play.

1. Put the [Network mod](../network/README.md) on the goggles as well. It brings their Wi-Fi.
2. More → TWGlass → Mods → Music → **Movies from phone**. The goggles join the network you chose for them, or open their
   own, `twglass`, when none is set or it refuses them. The card shows the network's name and an address.
3. On the phone, join the same Wi-Fi, open the address in the browser and choose your films. For subtitles, choose the
   `.srt` or `.vtt` files together with them.

**On an iPhone set this once**, or its own recordings take minutes to begin: iPhones convert them before a page gets
them, although the goggles play them as they are. In the photo picker open Options (it may be behind the three dots) and
choose **Current** under Format. The iPhone remembers it, in Safari and in the app below each for itself. It does not
convert films from Files.

The page has a shelf of your films, and is the remote control of the one that runs: pause, 10 s back or on, any place in
the film, the volume, the next film. The stick does what it does during [any film](#films), and the table of what plays
goes for these films too.

- 5 s after a film was seen to its end the next one on the shelf follows, unless you say **Not now**. **Edit** changes
  their order and removes them.
- The phone keeps copies of the films, so the shelf is still there next time. They are the same files once more, 8 GB
  at most; the one not watched the longest goes first. **Edit** → **Keep copies on this phone** switches them off: each
  film then has to be chosen again when the page was closed. A private window keeps nothing.
- As an app: on an iPhone tap Share, then **Add to Home Screen**; on Android it is in the browser's menu. It belongs to
  the address, which is always the same in the goggles' own Wi-Fi. On an iPhone it has a shelf of its own, which stays;
  Safari may empty the page's shelf after a week without a visit. Once it has been open for half a minute it opens
  without the goggles too, and finds them by itself when they show the card.
- Leave the page in front. It keeps the phone's screen on while a film runs, as a locked phone may stop sending. The film
  then waits for it and closes after a minute and a half, or after 8 s if it had not begun yet. BACK closes it at once.
- The phone may warn that this Wi-Fi has no internet. Stay in it all the same.
- The film is not kept on the goggles, only its name and the place where you left it.
- Whoever is in the same Wi-Fi can open the page, stop your film or send another, and the password of the goggles' own
  Wi-Fi is the same on all of them until you change it. The page is there only while the card is open or a phone's film
  runs. Choose a password of yours where strangers are near.
- Other devices use the address `192.168.4.1` too, the settings of many radios for one. In their Wi-Fi the browser shows
  their page, and the app waits for the goggles. Such a page could read the copies, as they belong to that address.

## Before you fly with it

- **Bluetooth is a 2.4 GHz radio next to the goggles' receiver.** O4 uses 2.4 and 5.8 GHz. What it costs in
  range or delay has not been measured: try it close by first, or use USB-C headphones. Analog and
  HDZero are on 5.8 GHz.
- You hear less of the aircraft and of the people around you.
- DJI's own phone link uses the same Bluetooth chip. After Music has used it, the phone link may not work
  until the goggles have been switched off and on.

## What it does not do

- M4A/AAC, FLAC, WAV and OGG files are not listed.
- Titles are shown in Latin letters. A title in another script is replaced by the file's name.
- No jump within a song, and it does not remember where you stopped.
- One pair of headphones at a time, and no list of pairings to delete one from.
- No charge of other makes: they tell it on a kind of channel DJI's kernel does not have (RFCOMM).
- It does not pause while you watch a recording on the goggles.
- HDR films look pale, as their brightness is not converted.
- It does not mirror a phone, and films of streaming apps do not play: the page can only send a file the phone holds.
- A film with several sound tracks plays the first one it can decode.
- A film whose file has no index plays from its start to its end, without jumps.

## How it works

`music` is one process that runs while Music is on. However often it is started, a later start hands its word
(`show`, `pair`, `songs`, `films`, `phone`, `toggle`, `stop`, `play`, `next`, `previous`) to the running one over a socket and
ends. A film is a process of its own (`music film`), because DJI's decoder library cannot let go of the decoder. It
puts its sound into memory it shares with `music`, which plays it and tells how far it has been heard; the pictures go
by that.

| File | |
|---|---|
| [bt_stack.c](src/bt_stack.c) | starts DJI's Bluetooth chip and services, once per power-up: `sprdbt_tty.ko`, `hciattach`, a `dbus-daemon` of its own and `bluetoothd-main` (BlueZ 5.37). They run from a folder in RAM and stay until power-off, about 7 MB, because a second `bluetoothd` finds no adapter: DJI's kernel module does not free the first one's channels. Off only switches the radio off. Pairings are kept in the mod's data folder, not among DJI's |
| [bt_fix.h](src/bt_fix.h) | corrections in a RAM copy of DJI's `bluetoothd-main`, see below. A file it does not know runs as it is |
| [bt.c](src/bt.c), [a2dp.h](src/a2dp.h), [bt_keys.c](src/bt_keys.c) | search, pairing, connection, the headphones' volume and buttons over D-Bus, and the sound: SBC from DJI's `libsbc.so`, about 150 ms ahead of what is heard |
| [bt_charge.c](src/bt_charge.c), [airpods.h](src/airpods.h) | the charge of AirPods and Beats, on a channel of their own. The [LibrePods](https://github.com/librepods-org/librepods/blob/main/docs/AAP%20Definitions.md) project describes its messages |
| [usb.c](src/usb.c) | the USB-C socket, through DJI's `libaudioclient.so` |
| [song.c](src/song.c), [mp3dec.h](src/mp3dec.h) | the list, the tags, the MP3 decoder ([dr_mp3](https://github.com/mackron/dr_libs)) and the conversion to the output's rate |
| [drive.c](src/drive.c) | a USB drive: found in the kernel's list of drives once a second, mounted read-only in RAM's `/tmp`, let go of when it is pulled out or Music ends |
| [player.c](src/player.c), [screen.c](src/screen.c), [films.c](src/films.c), [parts.c](src/parts.c) | what plays, its screens, the card with the films, and what all of them are drawn with |
| [film.c](src/film.c), [film_notes.c](src/film_notes.c) | a film's screen and process; where each film was left, and the choices |
| [film_play.c](src/film_play.c), [film_link.h](src/film_link.h) | a film from its file to the eye: reading, decoding, jumps, each picture at its time |
| [film_file.c](src/film_file.c), [subtitles.c](src/subtitles.c) | MP4 and Matroska files, and the subtitles in and beside them |
| [phone.c](src/phone.c), [phone.html](assets/phone.html) | a small web server and the page it serves. The page asks which part of the film is wanted next and sends that, 512 KB at a time, into memory the reader above takes it from; 16 parts are kept |
| [phone_card.c](src/phone_card.c), [wifi.c](src/wifi.c) | the card with the address, and the Network mod asked for a link, which is given back at the end if it was brought up for this |
| [film_decoder.c](src/film_decoder.c), [film_sound.c](src/film_sound.c), [film_picture.c](src/film_picture.c) | H.264 and H.265 through DJI's `libduml_vcodec.so`, AAC through `libAACdec.so`, and a picture brought to the panel's size (the decoder makes larger ones smaller itself) |
| [awake.c](awake.c) | runs in DJI's UI: holds its idle manager busy while a film runs |

`/system` is not written to, and names and addresses of headphones do not go into the log
(`run/music/music.log`) or the status on Home.

What `bt_fix.h` corrects in BlueZ 5.37:

- **Formats.** It kept a headset's formats as a pointer into its receive buffer and dropped the last one of each
  answer. Headphones that offer more than one, as most do, could not be connected.
- **Off and on.** When the last player leaves, it closes the channel it waits for headsets on, and DJI's kernel
  does not free that: the next player was refused until the goggles had been off. It stays open now.
- **Volume.** It only asked headsets that call themselves a player for their volume, and could set it on no
  other. AirPods do not, keep one volume per source, and start at 0 with a new one: everything ran and nothing
  was heard. Every headset is asked and set now, and what it answers or changes itself reaches the player.

The hold is core.display's: a menu entry with `"key": "left_hold"` ([docs/mods.md](../../docs/mods.md#home)).

## Test

```sh
node --import tsx --test mods/music/test/*.test.ts    # lists, decoder, player, screens, films, program (the last on Linux)
./tg dev push music                                   # RAM install, gone after a reboot
./tg dev open music.1                                 # the player; music.0 the switch, .2 songs, .3 films, .4 from a phone, .5 pairing
./tg dev shell cat /data/tinkerglass/run/music/music.log
```

On the bench `TG_MUSIC_DEVICE` names another of DJI's outputs than `usb_out`.
