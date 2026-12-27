A switch to stop UTMTFTM from starting with SteamVR, in its own Settings. Worth updating if you'd rather open it yourself, or if an update has ever switched that back on for you.

**How it works**

- **Start with SteamVR:** it's in Settings, the gear beside Close. Set it to **Off** and UTMTFTM stays closed until you open it: from the **+** menu on a Frame, from the Start menu on Windows. SteamVR has had this switch in its own settings all along, but it's easy to miss there. It's the same one, so either place changes it. Thanks to Meepowski on Reddit for asking.
- **Updates leave it alone:** updating used to switch starting with SteamVR back on. Now it stays the way you set it.
- **In the Start menu on Windows:** the installer puts UTMTFTM there. Before, the only way back after **Close** was restarting SteamVR.
- **No more rough stand-in hands:** if SteamVR's hand model isn't found, the Hands page shows only the controller and says it's looking. The real hands come in by themselves once it's there.

**Tested on:** the Frame on its own, with the test build of this version: I turned the switch off and on again in the headset, and SteamVR took both. With it off, UTMTFTM stayed closed after a SteamVR restart. The hands look right in the headset too. The tests also run it against a simulated SteamVR.

**Caveats, up front**

- I haven't tried this version on Windows yet: not the switch, not the Start menu entry, not the change to the hands.
- With it off, games don't get their hand offsets, macros or live button changes until you open UTMTFTM. Settings says so next to the switch.
- The Windows version is still a beta. Lying down is still Alpha.

More in the [README](https://github.com/RxVreality/UTMTFTM#using-it).

**Updating from 0.6.2 or later:** tap **Update** at the bottom of UTMTFTM's page. On Windows it hands `UTMTFTM-Setup-0.6.10.exe` to your web browser: open it when it's downloaded, and SteamVR can stay open. On a Frame it downloads, checks and installs it while you play. Either way 0.6.10 starts the next time SteamVR does. If the Update button doesn't work for you, download the installer below instead. It isn't code-signed yet, so Windows may show a blue warning: click **More info**, then **Run anyway**.

**Updating from 0.6.1 or earlier on Windows:** download `UTMTFTM-Setup-0.6.10.exe` below with your web browser and run it, rather than using 0.6.1's own Update button, which does it out of sight.

**Installing it fresh on Windows:** close SteamVR, run `UTMTFTM-Setup-0.6.10.exe` from below, and start SteamVR again. No admin rights needed.

**Installing it fresh on a Frame:** turn on Developer Mode in Steam's System settings, open Konsole from the **+** on the bottom bar, and paste this:

```sh
curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
```

It restarts SteamVR at the end, so don't run it mid-game. If you use FrameDrop, the **Install with FrameDrop** link in the [README](https://github.com/RxVreality/UTMTFTM#steam-frame) does the same.

It's the purple hand in the dashboard on Windows and the yellow one on a Frame. Full list of changes in the [changelog](https://github.com/RxVreality/UTMTFTM/blob/main/CHANGELOG.md). If something goes wrong, please open an issue and attach both logs (`utmtftm.log` and `driver.log`).
