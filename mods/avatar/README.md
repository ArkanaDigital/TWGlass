# Open Avatar for Goggles 3 and N3

## Goggles N3

**Alpha for bench tests only.** Requires N3 firmware `01.00.0900` (build
`29024`). No hardware testing has been performed on N3. Keep the aircraft
powered off. A session interrupts DJI O4 video and control and transmits on
5.8 GHz. Use only permitted frequencies and power. Read the
[N3 safety notes](../../docs/safety.md#open-avatar-on-goggles-n3) before starting.

1. Connect in the [TWGlass app](https://twglass.arkana.app/app/). Under
   **Analog FPV**, install or update the receiver. Both the standard and
   HDZero packages include **Open Avatar**. Start the mods in DJI mode.
2. With no recording or other receiver active, choose **Left → Mods → Open
   Avatar** or **Switch Aircraft → OPEN AVATAR** on the goggles. The start
   dialog defaults to **Cancel**. Confirm with **Left**, then **OK**.
3. Power the intended VTX on the bench. Press **OK → Receiver → Bind VTX**
   and confirm. Press the VTX bind button once when prompted. Wait for
   **VTX bound**. **Back** cancels the attempt.
4. **OK** opens the settings, **Up** shows the quick bar and holding
   **Back** exits. Wait for DJI O4 to return before switching receivers.

The N3 viewer uses the existing 60 Hz display path. The camera frame rate
controls the VTX. Recording is on the VTX only. The N3 port omits FCC
mode, Betaflight OSD and recording on the goggles.

## Goggles 3

**Alpha, bench only.** Requires DJI Goggles 3 with firmware `01.00.1600`
(build `38460`) and a Walksnail Avatar VTX. Upstream tested Moonlight on
the bench. TWGlass hardware tests are still pending.

Keep the aircraft disarmed. Starting a session interrupts O4 video and
control, transmits a 5.8 GHz beacon and can change settings saved on the VTX.
Use only channels and power permitted at your location. Stop Analog or
HDZero before switching. See [safety notes](../../docs/safety.md#open-avatar-on-goggles-3).

1. In the [TWGlass app](https://twglass.arkana.app/app/), select **Open Avatar**
   in the regular mod list and install the selection. On an existing install,
   use **Add Open Avatar** or **Add or remove mods** and tick **Open Avatar**.
   Updating alone keeps the previous selection.
2. On the goggles, choose **Select Aircraft → OPEN AVATAR** or open
   **Open Avatar → Start** in the TWGlass console.
3. To bind, power only the intended VTX. Press **OK** in the viewer and
   choose **Receiver → Bind VTX**. The dialog starts on **Cancel**. Press
   **Left**, then **OK** to bind. Press the VTX bind button once when
   prompted. Follow the steps until **VTX bound**. If binding fails,
   choose **Try again** or press **Back**. Bindings persist across sessions.
4. Press **OK** to open the menu. **Back** takes you to the categories.
   Use **Up** and **Down** to select one, then **OK** to open it. Adjust
   values with **Left** and **Right**, then **OK** to apply or **Back** to
   cancel. The web app shows video status and mod settings.
5. Push **Up** for the quick bar or tap **Back** in the viewer to select
   **Exit Avatar**. On the quick bar, press **OK** twice within five seconds
   to confirm **Search** or **Exit Avatar**.
6. Hold **Back** for 1.5 seconds to exit. Wait for O4 to return before
   selecting another receiver. If recovery fails, power-cycle the goggles.

## Source and build

TWGlass builds [open-avatar 0.9.4](https://github.com/Rockthecasbahh/open-avatar/tree/234f181db17df51622f63b30d0c200c6a4f7f9df)
from the pinned source ZIP in `third_party/`. The ZIP contains the original
sources, DSP asset generators, tests and licenses. The build verifies its
SHA-256, extracts sources and assets into a temporary directory, then copies
this directory over them. The TWGlass version uses the shared radio lock,
checks O4 status on Goggles 3 and uses TWGlass controls on both models.
The N3 build packages the receiver and embedded radio assets as a single
executable. Build it with `./tg dev n3-hdzero --receiver` or build both N3
variants with `./tg web --build`.

`./tg dev build --only=avatar` builds the receiver and core components.
`./tg web` includes it in the normal bundle. Neither command starts a radio
session. See [NOTICE](NOTICE) and [third-party notices](THIRD-PARTY-NOTICES).
