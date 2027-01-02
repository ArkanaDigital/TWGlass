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
requires fresh O4 status, and adapts the overlays to the TWGlass display API.

`./tg dev build --only=avatar` builds the receiver and core components.
`./tg web` includes it in the normal bundle. Neither command starts a radio
session. See [NOTICE](NOTICE) and [third-party notices](THIRD-PARTY-NOTICES).
