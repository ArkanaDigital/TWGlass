# Music (`music`)

Music while you fly: the MP3 files on the goggles' SD card, played to Bluetooth earbuds and
headphones of any make, or to headphones in the USB-C socket. Goggles 3 have no speaker.

Status: beta, Goggles 3 with 01.00.1600. Tried on the bench with one pair of goggles and AirPods Pro;
**not flown with yet**, and no other make tried. What was measured and what is still open is in
[docs/safety.md](../../docs/safety.md#validated-vs-not-yet-validated).

## Use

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

## How it works

`music` is one process that runs while Music is on. However often it is started, a later start hands its word
(`show`, `pair`, `songs`, `toggle`, `stop`, `play`, `next`, `previous`) to the running one over a socket and ends.

| File | |
|---|---|
| [bt_stack.c](src/bt_stack.c) | starts DJI's Bluetooth chip and services, once per power-up: `sprdbt_tty.ko`, `hciattach`, a `dbus-daemon` of its own and `bluetoothd-main` (BlueZ 5.37). They run from a folder in RAM and stay until power-off, about 7 MB, because a second `bluetoothd` finds no adapter: DJI's kernel module does not free the first one's channels. Off only switches the radio off. Pairings are kept in the mod's data folder, not among DJI's |
| [bt_fix.h](src/bt_fix.h) | corrections in a RAM copy of DJI's `bluetoothd-main`, see below. A file it does not know runs as it is |
| [bt.c](src/bt.c), [a2dp.h](src/a2dp.h), [bt_keys.c](src/bt_keys.c) | search, pairing, connection, the headphones' volume and buttons over D-Bus, and the sound: SBC from DJI's `libsbc.so`, about 150 ms ahead of what is heard |
| [bt_charge.c](src/bt_charge.c), [airpods.h](src/airpods.h) | the charge of AirPods and Beats, on a channel of their own. The [LibrePods](https://github.com/librepods-org/librepods/blob/main/docs/AAP%20Definitions.md) project describes its messages |
| [usb.c](src/usb.c) | the USB-C socket, through DJI's `libaudioclient.so` |
| [song.c](src/song.c), [mp3dec.h](src/mp3dec.h) | the list, the tags, the MP3 decoder ([dr_mp3](https://github.com/mackron/dr_libs)) and the conversion to the output's rate |
| [player.c](src/player.c), [screen.c](src/screen.c) | what plays, and the three screens |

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
node --import tsx --test mods/music/test/*.test.ts    # list, decoder, player, screens, program (the last on Linux)
./tg dev push music                                   # RAM install, gone after a reboot
./tg dev open music.1                                 # the player; music.0 the switch, music.2 songs, music.3 pairing
./tg dev shell cat /data/tinkerglass/run/music/music.log
```

On the bench `TG_MUSIC_DEVICE` names another of DJI's outputs than `usb_out`.
