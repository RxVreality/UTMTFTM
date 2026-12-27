The version number now shows beside UTMTFTM's name at the top of every page, so you can see which one you're running without opening a log. That's the only change since 0.6.8, so there's no hurry to update.

On Windows it sits above the Beta tag.

**Tested on:** the page pictures the tests draw for both the Frame and Windows, which check that the number stays in its box and clear of the tabs. I haven't looked at this one in a headset yet.

**Caveats, up front**

- The Windows version is still a beta. Lying down is still Alpha.

More in the [README](https://github.com/RxVreality/UTMTFTM#using-it).

**Updating from 0.6.2 or later:** tap **Update** at the bottom of UTMTFTM's page. On Windows it hands `UTMTFTM-Setup-0.6.9.exe` to your web browser: open it when it's downloaded, and SteamVR can stay open. On a Frame it downloads, checks and installs it while you play. Either way 0.6.9 starts the next time SteamVR does. If the Update button doesn't work for you, download the installer below instead. It isn't code-signed yet, so Windows may show a blue warning: click **More info**, then **Run anyway**.

**Updating from 0.6.1 or earlier on Windows:** download `UTMTFTM-Setup-0.6.9.exe` below with your web browser and run it, rather than using 0.6.1's own Update button, which does it out of sight.

**Installing it fresh on Windows:** close SteamVR, run `UTMTFTM-Setup-0.6.9.exe` from below, and start SteamVR again. No admin rights needed.

**Installing it fresh on a Frame:** turn on Developer Mode in Steam's System settings, open Konsole from the **+** on the bottom bar, and paste this:

```sh
curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
```

It restarts SteamVR at the end, so don't run it mid-game. If you use FrameDrop, the **Install with FrameDrop** link in the [README](https://github.com/RxVreality/UTMTFTM#steam-frame) does the same.

It's the purple hand in the dashboard on Windows and the yellow one on a Frame. Full list of changes in the [changelog](https://github.com/RxVreality/UTMTFTM/blob/main/CHANGELOG.md). If something goes wrong, please open an issue and attach both logs (`utmtftm.log` and `driver.log`).
