# Changelog

What each version of the mod SDK and of the core modules adds, so a mod can require it in its
manifest's `sdk` and `requires` ([docs/mods.md](docs/mods.md)). Newest first.

## Unreleased

### Open Avatar on Goggles N3

- Both N3 receiver packages include [Open Avatar Alpha](mods/avatar) on
  firmware `01.00.0900`. Open it in **Mods** or **Switch Aircraft** and
  confirm on the goggles. The dialog defaults to **Cancel**. Untested on
  hardware. Bench only, with the aircraft off. Sessions interrupt O4 and
  transmit on 5.8 GHz.

### Open Avatar on Goggles 3

- [Open Avatar](mods/avatar) adds Walksnail Avatar video and VTX controls to
  the regular mod picker as an opt-in alpha for firmware `01.00.1600`.
  Bench only. Sessions interrupt O4 and transmit on 5.8 GHz.
- Select Aircraft, the binding guide, receiver menu, quick bar and HUD use
  TWGlass controls and styling. The web app shows live video status.

### Analog on Goggles N3

- **All four (bench)** in the antenna menu receives on all four antennas (build 29024 only). A new
  installation starts with it, an installed one keeps its choice. It is still a bench feature
  ([README](mods/analog/n3/README.md#internal-four-antenna-receiver)).
- Picture presets Auto and Rescue, a live spectrum, a search when analog starts, and camera profiles in
  the web app ([README](mods/analog/n3/README.md#bench-controls-and-picture-settings)).
- Stop and a reinstall wait until DJI has its radio back.

### DJI's menus and recorder over Analog and HDZero on Goggles N3

- **Down** opens DJI's top bar and **Right** its left menu over the picture, with a signal or without.
- **Record** on that bar records Analog and HDZero with DJI's recorder, with a red dot and the time in the
  HUD. The file has the camera's frame rate, and the recording ends with the mode
  ([README](mods/analog/n3/README.md#five-way-controls)).

### Install page on Goggles N3

- The page updates any earlier TWGlass build of Analog or HDZero, whichever computer compiled it. It used to stop with
  "The receiver files could not be verified" at one that did not come from the site.

### Backgrounds on Goggles N3

- N3 Analog bundle ships the G3 background presets (Bromo, Aurora, Stars, Contours) and shows
  them in **Mods → Display → Home wallpaper / Screensaver**. Mount Bromo is the default home
  wallpaper on N3 (existing stock default migrates once); custom JPEGs in
  `/data/local/tmp/odji/bg/` appear in both pickers.
- The screensaver covers the whole screen while DJI's UI slides it, with the presets and with
  pictures of any size. DJI's own screen used to appear along the right edge.

### Screen Cast on Goggles N3

- `tg screencast --n3` streams the N3 screen through an ADB forward: it builds the arm64 bridge,
  installs `/vendor/tw-screencast` and `/vendor/tw-screensrc`, turns on the media server's LCDC
  display source (`stream_source_type=1`) in `dji_services`, launches the bridge through the N3
  log-export handler, and listens on `127.0.0.1:47800` without the Network mod. The capture follows
  the goggles display, so it covers DJI liveview, Analog FPV and HDZero. `--n3 --serve` leaves it
  for `ark-goggles`; `--n3 --stop` ends it.
- N3 console: **Mods → Screen Cast** switches the bridge on/off without `./tg`; the boot hook starts
  it by default and a toggle-off marker persists. The fixed listener stays up until stopped.
- `ark-goggles` detects the N3 over USB by installing its own `adb forward tcp:47800 tcp:47800` and
  lists it as **DJI Goggles N3**. Aircraft/HDZero screen-cast tests, the NV12 camera source and the
  new menu/boot/auto-forward path are not yet verified on hardware
  ([notes](docs/backlog-n3-screencast.md)).

### Music 0.5.0

- Films from a phone stay on a shelf in its browser: they need not be chosen again, the next one follows by itself, and
  the page can be kept as an app that opens without the goggles too ([README](mods/music/README.md#from-a-phone)).
- A phone's film begins sooner.

### Network 0.3.2

- The hotspot is called `twglass` and its password is `twglass1`, unless you set your own.

### Music 0.4.0

- Films from an iPhone or an Android phone, sent by its browser over Wi-Fi while they play, with the Network mod
  ([README](mods/music/README.md#from-a-phone)).
- A film that a phone stored lying or upside down is shown the way it was held.

### Music 0.3.0

- Songs and films from a USB drive in the goggles' socket, exFAT or FAT32 ([README](mods/music/README.md#usb-drive)).

### Music 0.2.0

- Films from the SD card's `Movies` folder: MP4 and MKV with H.264 or H.265, subtitles beside or inside them, three ways
  to fill the screen, a fast search, and each film goes on where it was left ([README](mods/music/README.md#films)).

### Network 0.3.1

- A network that could not be joined: the goggles say whether it was not found, its router does not let them in, or the
  password is wrong.

### Music 0.1.0

- New mod: the SD card's MP3 files on Bluetooth or USB-C headphones, also in flight ([README](mods/music/README.md)).

### SDK 1.2.0

- Manifest: `"key": "left_hold"` on one `menu` entry of a mod: the joystick held left on the home screen opens it.
- The glyph `music` for `home` and `pills`, and `TG_ICON_MUSIC` in the UI toolkit.
- UI toolkit: `tg_ui_held` tells the repeat of a held key from a press.
- UI toolkit: `tg_ui_present_over` lays the canvas of a full-screen app over a moving picture and shows both at a given time.

### core.display 1.2.0

- The console key: with a mod installed whose menu entry has `"key": "left_hold"`, LEFT held for half a second opens
  that entry, and a short push opens the console when it is let go. Without such a mod LEFT opens the console at the
  press, as before.

### TWGlass · 2026-12-14

ArkanaDigital created this derivative from the integrated tinkerglass tree at `eccc27d`.
The TW mark, Bromo artwork, web layout, installable app, goggles menus, analog controls
and CLI identify TWGlass. Existing paths, protocol identifiers and mod data remain compatible.
The earlier SDK and core entries below document the upstream lineage.

The console slides in from the right. Left or OK opens a category or a mod page.
The translucent panels use gold focus outlines. The compact analog reception HUD keeps
the existing channel, antenna and signal colours. See the [interactive preview](https://twglass.arkana.app/#goggles).

The console accepts fresh joystick presses
as soon as it takes input and repaints changed rows during navigation. Confirmation
buttons and picker rows update in place. The channel pickers do the same, and a popup frame
shows as soon as it is published. See the [Goggles 3 measurements](docs/safety.md#console-rendering-under-analog-load).

A stock Goggles N3 can now be put into root ADB from TWGlass: `tg adb` and the site's
**Enable USB debugging** use the unit's log-export handler, and `tg adb --persist` keeps ADB
after every boot through the `/cache/upgrade_test` trigger (`--remove`, `--status` to undo and
read it). Goggles 2 gets root ADB too: `tg adb` and **Enable root ADB** write the marker its
boot reads (`V01.05` only; `--remove` puts it back to stock). Host-tested only; see
[N3 root ADB](docs/safety.md#n3-root-adb-host-only) and
[Goggles 2 root ADB](docs/safety.md#goggles-2-root-adb-host-only).

### SDK 1.1.0

- [tg_request.h](device/sdk/tg_request.h): launch requests, one file each.
- [tg_status.h](device/sdk/tg_status.h): a mod's status file.
- Manifest: the `home` and `page` blocks, and `kind` and `state` on a `menu` entry.
- Manifest: at most 32 settings, at most 6 of them `string` (limits `settings_fields`, `settings_strings`).
- Manifest: `page_label` on any `menu` entry that is not hidden (its row's label on the mod's page). It
  replaces `in_settings`, which was only for an app's row on the Settings page and is now ignored.
- UI toolkit: console panes, icons and the mono font; a pane's `pinned` rows stay at its foot.
- Removed from the UI toolkit: `tg_ui_list`, `tg_ui_note` and `TG_ITEM_LINK` (now `TG_ITEM_SUBMENU`). A
  mod that used them builds again only after porting; mods already built keep working.
- Mod release archives built with an older SDK of the same major are accepted.

### core.settings 1.3.0

- The console: Home with rows, cards and pills from `home`; Mods, in name order, one page per mod that starts with
  its `app`, `toggle` and `action` entries (`hidden` ones are not listed), then its status card (with
  `page`), its settings and, read-only, its `string` settings; Logs. The Apps and Settings categories are gone:
  nothing starts from the list itself.

### core.menu 1.1.0

- Launch requests through tg_request.h: several at once, none replacing another.
- The More menu lists only core entries.
- Requests from core.display's console key start the console as a tap does (`TG_LAUNCHED_BY=menu`).
- The More menu entries stay available during liveview (they no longer copy Wireless Streaming's
  enable rule).

### core.display 1.1.0

- Status pills next to DJI's readouts, from `home.pills`, and the `status_icons` setting.
- The console key: LEFT on the home screen opens the console; LEFT anywhere else stays DJI's. The
  `console_key` setting turns it off.
- Popups slide in from the right edge.
- The `double_tap` setting: off, DJI's double tap no longer opens Real View (it still closes it).

### core.link 1.1.1

- `Launch` writes its request through tg_request.h.
