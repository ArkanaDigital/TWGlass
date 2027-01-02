<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/logo-dark.svg">
    <img alt="TWGlass" src="docs/images/logo-light.svg" width="328">
  </picture>

**Throttle Warriors Glass** · An independent mod platform for DJI Goggles 3

[Website](https://twglass.arkana.app/) · [Open app](https://twglass.arkana.app/app/) · [Get started](#get-started) · [Screenshots](#screenshots) · [Development](docs/dev.md) · [Safety](docs/safety.md) · [Issues](https://github.com/ArkanaDigital/TWGlass/issues)

</div>

![TWGlass home page with the Bromo sunrise artwork](docs/images/screenshots/home.png)

TWGlass brings analog FPV controls, PC Display and personal backgrounds to the goggles.
Use a browser to manage the installed mods over USB. On the goggles, open **More → TWGlass**
or push the joystick left from the home screen. [Preview the menu and reception HUD](https://twglass.arkana.app/#goggles).

## Choose your goggles

| Device setup | What runs | Requirements |
|---|---|---|
| Goggles 3 | TWGlass installer and on-device mods | Firmware `01.00.1600` |
| [Goggles N3](docs/images/screenshots/n3.png) · beta | Firmware check, USB debugging, internal analog receiver, [TWGlass console](mods/analog/n3/README.md), boot auto-start, standalone decoder and USB preview, [Screen Cast over ADB](docs/backlog-n3-screencast.md) with **Mods → Screen Cast** on/off and automatic detection in Ark Race Monitor, G3 background presets (**Bromo** default) and custom screensaver picker | Build `29024` (`01.00.0900`). Analog on 45 channels, an HDZero camera on L4, Screen Cast display capture (no aircraft) and Bromo home wallpaper have been shown on one N3 on the bench; aircraft/HDZero screen-cast tests are still open. |
| [Goggles 2](docs/images/screenshots/g2.png) · experimental | Root ADB, PC Display over stock DJI Virtual Flight, [TWGlass console and native analog receiver](mods/analog/g2/README.md) | USB debugging from the site or `tg adb` writes the marker the boot reads (V01.05 only; DJI's updater then does not see the goggles). PC Display needs desktop Chrome or Edge, H.264 encoding and a USB data cable. The console requires Android build `19109`. Analog also needs stock radio image `10.00.81.84` and the public o-gs TBIE key. Host tests only. |

On a stock N3 open **Firmware and USB debugging**. **Enable USB debugging** switches it
to root ADB until power-off. `tg adb --persist` keeps it after every boot and `tg adb --remove` undoes that.
**Check stock firmware** only reads the model and version. With USB debugging on, choose **Connect**
to check the build, firmware and receiver. Use **Mods** for Analog FPV, **Logs** for diagnostics
and **More** for USB preview and removal. **Install & test decoder** installs
the decoder in temporary storage and checks synthetic NTSC and PAL signals. Test a 15.36 MS/s
`.cs16`, `.phase8` or [external four-input `.iq8x4`](mods/analog/n3/README.md#four-input-bench-decoder)
recording, or a 10.24 or 15.36 MS/s [analog-n3](https://github.com/TamairNV/analog-n3) `.bbd` capture.
These tests run without installing OpenN3Display. Leave the aircraft off for these checks.

[All four (bench)](mods/analog/n3/README.md#internal-four-antenna-receiver) requests
four internal N3 antennas with combining on the radio. A new installation starts
with it, an installed one keeps its antenna setting. Keep the aircraft off. Signal contribution, camera-to-eye latency and temperature
still need [measurement on N3 hardware](docs/n3-bench.md).

**Include HDZero with Analog FPV** adds the [standalone N3 bench receiver](mods/hdzero/README.md#n3-live-receiver-bench-test)
for 540p60 Narrow on 17 channels, decoded on the CPU. Finish installation before unplugging USB.
With the aircraft disarmed and DJI idle, press **Left → Mods → HDZero FPV → OK → OK**
on N3. Press **Back → OK → OK** to exit. This interrupts DJI video and control.
The separate eight-second diagnostic requires USB.
The separate [HDZero replay tool](mods/hdzero/README.md#n3-bench-replay)
decodes recorded samples on N3 and can show the first frame through TWGlass.
A camera on L4 has run for 45 s on the bench. [What is still open](docs/hdzero-n3-backlog.md).

### N3 Analog receiver

On **Mods → Analog FPV**, **Install** adds the internal analog receiver
from the vendored [TamairNV/analog-n3](https://github.com/TamairNV/analog-n3) stack: the volatile
Sparrow2 AP/CP RAM hooks (rx-only; both Fusion antennas, `DUAL 2+3`), the ARM64 CVBS/display
daemon, the TWGlass console and the Switch Aircraft display mods.

Push **Left** for the TWGlass menu and choose **Home → Start Analog**. Over video, tap **Up**
for the quick bar, hold **Up** for the console or press **OK** for Analog FPV settings.
Use **Left / Right** to select a control and **Up / Down** to change it. **OK** tunes.
**Back** cancels pending edits. From video, **Back** selects **Exit Analog** on the bar.
Press **OK twice** within five seconds to confirm the return to DJI O4.

![N3 quick bar over a simulated analog picture](docs/images/screenshots/n3-quick.png)

[N3 screenshots, G3 feature comparison and host timings](mods/analog/n3/README.md)

- **Install** (`./tg install`) writes the flat runtime files to `/vendor` and state to
  `/data/local/tmp/odji` and starts the modded UI and daemon now. Start at power-on stays as it
  was; while it is off, a power-cycle returns to the stock boot and radio.
- **Start at power-on** (`./tg boot on`) also installs `/vendor/b.so` and `/vendor/odji_boot.sh`
  and patches `/vendor/lib64/gps.default.so` (14 bytes, MD5-gated on the stock `01.00.0900` file).
  The stock file is downloaded to your computer and kept on the goggles. Turning the switch off
  (`./tg boot off`) sets the boot kill switch: the boot hook does nothing and everything stays
  installed. **Remove** restores the stock file. `/system` is never written.
- The decoder and browser preview also read the receiver's SHM3 feed at `/data/local/tmp/o/shm`.
  [N3 Analog safety and limits](docs/safety.md#n3-analog-receiver).

**Start preview** needs a preconfigured V4L2 SDR or an active SHM3 video source such as analog-n3.
The read-only bench preview uses WebCodecs in Chrome or Edge. The stand-alone bench decoder does
not tune the radio or put video on the goggles display; use the N3 Analog receiver for those.
[Bench limits and removal](docs/safety.md#n3-decoder).

Under **OpenN3Display or the N3 Analog receiver running?**, **Connect receiver** uses an active
[OpenN3Display](https://github.com/nitinbngowda/OpenN3Display) or N3 Analog SHM3 session.
**Apply** requests the selected channel, video standard and antenna for that session.
**Snapshot** reads a single frame into the page. Disconnecting leaves the receiver running.

Choose **Goggles 2 → PC Display** in the app and open **More → DJI Virtual Flight** on the goggles.
On a Mac use USB-A to USB-C.
Choose **Connect display → Test picture**. If the moving bar is visible, choose **Stop video → Share screen**.
The 720p stream has no audio or head tracking. Both new paths have [simulation coverage only](docs/safety.md#multi-device-web-preview).

In an NDK build choose **Goggles 2 → TWGlass → Connect → Install TWGlass**.
Run **Test display** and confirm the result. **Open console** starts the
[in-goggles menu](mods/analog/g2/README.md#twglass-console) with USB controls, a channel
grid and a scanner demo. This works without starting the radio.

For **Start analog**, TWGlass patches the unit's own stock images in the page, loads
them through volatile LK mode 0, starts the receive-only radio producer and restores stock on Stop.
It requires Android build `19109`, stock radio image `10.00.81.84` and the public o-gs TBIE key
(not embedded); an active Pigeon stream or platform SDR remains a bench input. Physical-unit
checks remain on the [G2 hardware backlog](docs/analog-g2-backlog.md).

For the Goggles 2 standalone tools, **Enable root ADB** writes the marker the goggles read at
boot (`V01.05` only), then power-cycle them; **Return to stock mode** removes it and restarts
them. Root ADB is permanent until removed, and DJI's updater does not see the goggles while it
is on ([Goggles 2 root ADB](docs/safety.md#goggles-2-root-adb-host-only)).

> [!WARNING]
> Experimental software for **DJI Goggles 3, firmware 01.00.1600**. Video can stop during setup.
> Keep the aircraft disarmed on the bench. The runtime uses privileged device access and can
> leave SELinux permissive until reboot. Read [safety and hardware test coverage](docs/safety.md)
> before connecting. TWGlass is independent of DJI.

## Get started

Open [TWGlass](https://twglass.arkana.app/app/) in Chrome or Edge to use the latest passing build from
`main`. Each build includes the matching device bundle. Updates to the website leave the goggles
unchanged until you choose to install an update.

### Run locally

Use Node.js 24 or newer, pnpm and Git.
Building the device bundle requires the Android NDK, and building the N3 Analog receiver bundle
also requires `arm-none-eabi-gcc` (Arm GNU Toolchain). With an authenticated GitHub CLI,
the launcher can fetch a matching CI bundle when one is available.

```sh
git clone https://github.com/ArkanaDigital/TWGlass.git
cd TWGlass
pnpm install --frozen-lockfile
./tg web
```

Open [the local app](http://localhost:5173/app/) in Chrome or Edge. Use a USB-C data cable.
Choose **Try** for a temporary session or **Install** to keep the mods on the goggles.

- **Start at power-on** controls whether TWGlass starts after a reboot.
- **Remember last mode** in **Mods → Analog FPV** controls whether analog resumes.
- To return to DJI from analog, press **Up → Left → Left**, then **OK** twice within five seconds on **Exit Analog**.

TWGlass and tinkerglass share an installation slot and configuration paths. Installing one replaces
the active version of the other. Keep a copy of the build you want to return to.

## On the goggles

The translucent TWGlass menu slides in from the right. Gold marks the selection.
Push **Up** or **Down** to choose a category, then **Left** or **OK** to open it.
In **Mods**, use **Left** or **OK** again to open a page. **Back** returns one level
and closes the menu from the category rail. **Right** also leaves the Mods list.

Inside a settings page, **Left** and **Right** change a value. Live changes take effect
immediately. **Back** applies staged changes when you leave the page.

Under **Mods → Analog FPV**, choose a side and size for the reception HUD. The compact
goggles icon and antenna bars sit beside a 4:3 picture or below the main view in widescreen.
The signal colours and antenna markings stay the same.

### Temperature advisories

Open **TWGlass → Home** on Goggles 3 for CPU, radio, RF, left and right display and battery
temperatures. It can take a few seconds for reports to arrive. The analog HUD shows the CPU
by default and switches to a sensor with a higher alert level. Blue, amber **WARM** and
red **HOT** apply to the thermometer independently of signal strength.

![Simulated TWGlass temperature indicators for CPU, warm CPU and hot battery](docs/images/screenshots/temperature-hud.png)

[Home with a simulated battery alert](docs/images/screenshots/temperature-home.png) ·
[TWGlass advisory levels and limits](docs/safety.md#goggles-3-temperature-advisories)

## Screenshots

[Try all four previews](https://twglass.arkana.app/#goggles) or open any image for the full view.
These 1920 × 1080 simulations use the console and HUD renderers with sample readings over Bromo.

| Category rail | Mods |
|---|---|
| [![Right-hand category rail](docs/images/screenshots/goggles-rail.jpg)](docs/images/screenshots/goggles-rail.jpg) | [![Mods opening to the left](docs/images/screenshots/goggles-mods.jpg)](docs/images/screenshots/goggles-mods.jpg) |
| **Analog FPV** | **Reception HUD** |
| [![Analog settings](docs/images/screenshots/goggles-analog.jpg)](docs/images/screenshots/goggles-analog.jpg) | [![Reception HUD beside a simulated 4:3 picture](docs/images/screenshots/goggles-hud.jpg)](docs/images/screenshots/goggles-hud.jpg) |

The web dashboard below uses demo data. The [full home page](docs/images/screenshots/gallery.png)
includes the interactive preview. See the [mod library](docs/images/screenshots/library.png),
[mobile home page](docs/images/screenshots/phone.png) and [mobile dashboard](docs/images/screenshots/phone-overview.png).

| Connect over USB | Manage mods |
|---|---|
| [![Device setup](docs/images/screenshots/connect.png)](docs/images/screenshots/connect.png) | [![Dashboard with simulated device data](docs/images/screenshots/overview.png)](docs/images/screenshots/overview.png) |

## Included mods

| Mod | Description |
|---|---|
| [PC Display](mods/pcdisplay) | Stream a PC monitor to the goggles over USB with hardware decoding and head tracking (pairs with [eyepiece-pc](https://github.com/tinkerglass-org/eyepiece-pc)). |
| [Background](mods/background) | Replace the home screen background with bundled presets (`Bromo`, `Aurora`, `Stars`, `Contours`) or a custom image. |
| [OSD Fonts](mods/osd_fonts) | Choose the typeface and the symbols of a Betaflight or INAV OSD overlay, and the typeface of the goggles' own readouts (voltage, battery, timer, bitrate; spacing and icons stay DJI's): INAV's and Betaflight's own sets, Atkinson Hyperlegible, or your own font converted in the app. |
| [Sounds](mods/sounds) | Customize the button clicks (soft clicks, chimes, bubbles, wood, tick, or off) and the buzzer volume, for the clicks only or for every sound including warnings *(beta)*. |
| [Music](mods/music) | Plays the MP3 files and the films on the SD card or a USB drive, and films from a phone's browser, to Bluetooth earbuds and headphones of any make, or to USB-C headphones. Hold the stick left for the player at the edge of the live picture; films (MP4, MKV, with subtitles) have the whole screen, for when you are not flying *(beta)*. |
| [Aircraft List](mods/aircraft_list) | Hide aircraft you don't fly from the goggles' Select Aircraft list; pairing and switching stay as they are. |
| [Analog FPV](mods/analog) | Analog 5.8 GHz video, received by the goggles' own radio: no receiver module, no PC *(beta)*. |
| [Open Avatar](mods/avatar) | Walksnail Avatar (Moonlight) on Goggles 3 build 38460 only. Opt-in alpha for bench tests. Interrupts O4 and transmits on 5.8 GHz during a session. |
| [HDZero FPV](mods/hdzero) | Beta, bench only. Goggles 3 build 38460 tested on L4 at 540p60 Narrow on CPU and 540p90 Wide on CPU and Sparrow2 DSP. CPU had fewer picture errors. N3 build 29024 has a standalone bench receiver for 540p60 Narrow on CPU, tested with a camera on L4. |
| [Screen Cast](mods/screencast) | Share the goggles' video with a PC over USB or a network, or on Goggles N3 over ADB (beta). |
| [Network](mods/network) | Set up a Wi-Fi connection for supported mods (beta). |
| [template](mods/template) | Minimal starter template for authoring new mods. |
| Core ([display](device/core/display), [menu](device/core/menu)) | Always installed: *More* menu integration, the console on joystick left from the home screen, UI-hide lease, and health monitoring. |

## Development

[Build and test](docs/dev.md) · [Write a mod](docs/mods.md) · [Architecture](docs/architecture.md) · [CI](https://github.com/ArkanaDigital/TWGlass/actions/workflows/ci.yml)

<details>
<summary><b>Repository layout</b></summary>

```text
contract/        Single source of truth for device paths, labels, limits, and firmware matrix
device/sdk/      Mod SDK (tg.h) and shared hardware hub interface (tg_hub.h)
device/runtime/  tgd (launcher, supervisor, installer), preload loader, init .rc
device/core/     core.display, core.menu, core.settings, core.hub
mods/<id>/       Mod manifest (mod.json), C sources, assets, and optional web/Panel.svelte
host/core/       Shared TypeScript core used by both the web app and CLI
host/cli/        ./tg CLI
host/web/        SvelteKit static web app
```

</details>

## Origins and license

ArkanaDigital maintains TWGlass as a derivative of [tinkerglass](https://github.com/tinkerglass-org/tinkerglass)
by Zuim and contributors. The shared work proposed upstream includes
[viewer performance](https://github.com/tinkerglass-org/tinkerglass/pull/156),
[the channel grid](https://github.com/tinkerglass-org/tinkerglass/pull/162) and
[picture presets](https://github.com/tinkerglass-org/tinkerglass/pull/163).

The original authors retain their copyrights. TWGlass is distributed under
[AGPL-3.0-or-later](LICENSE) with the original [NOTICE](NOTICE) and
[third-party notices](THIRD-PARTY-NOTICES). It builds on toolya — https://toolya.dev
and [natartos](https://github.com/grom-labs/natartos) by grom-labs.
