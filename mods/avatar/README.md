# Open Avatar for Goggles 3

**Alpha, bench only.** Requires DJI Goggles 3 with firmware `01.00.1600`
(build `38460`) and a Walksnail Avatar VTX. Upstream tested Moonlight on
the bench. TWGlass hardware tests are still pending.

Keep the aircraft disarmed. Starting a session interrupts O4 video and
control, transmits a 5.8 GHz beacon and can change settings saved on the VTX.
Use only channels and power permitted at your location. Stop Analog or
HDZero before switching. See [safety notes](../../docs/safety.md#open-avatar-on-goggles-3).

1. In the [TWGlass app](https://twglass.arkana.app/app/), select **Open Avatar**
   in the regular mod list and install the selection. The mod starts off.
2. On the goggles, choose **Select Aircraft → OPEN AVATAR** or open
   **Open Avatar → Start** in the TWGlass console.
3. To bind, power only the intended VTX. Press the joystick, open
   **Channel → BIND** and confirm. Press the bind button on the VTX when
   prompted. Wait for **Bound**. Bindings persist across sessions.
4. Push up for the quick bar. Press the joystick for channels, camera,
   recording and display settings. The web app also exposes the mod settings.
5. Hold **Back** for 1.5 seconds to exit. Wait for O4 to return before
   selecting another receiver. If recovery fails, power-cycle the goggles.

## Source and build

TWGlass builds [open-avatar 0.9.4](https://github.com/Rockthecasbahh/open-avatar/tree/234f181db17df51622f63b30d0c200c6a4f7f9df)
from the pinned source ZIP in `third_party/`. The ZIP contains the original
sources, DSP asset generators, tests and licenses. The build verifies its
SHA-256, extracts sources and assets into a temporary directory, then copies
this directory over them. The TWGlass version uses the shared radio lock,
requires fresh O4 status, and adapts the overlays to the TWGlass display API.

`./tg dev build --only=avatar` builds the receiver and core components.
`./tg web` includes it in the normal bundle. Neither command starts a radio
session. See [NOTICE](NOTICE) and [third-party notices](THIRD-PARTY-NOTICES).
