Lying down, for playing on your back.

- **Lying down.** On the new **Lie down** tab, switch it on, lie down the way you'll play and recenter (hold the Steam button on a Frame). Your view and controllers turn so the game is the right way up, with the floor below your chin. To go back, sit up and recenter, or switch it off. While room view is open the game turns back to normal, and the same goes for the dashboard when a Frame streams from a PC over Steam Link. There's more in the [README](https://github.com/RxVreality/UTMTFTM#lying-down).

**Updating from 0.6.2 or later:** tap **Update** at the bottom of UTMTFTM's page. On Windows it hands `UTMTFTM-Setup-0.6.5.exe` to your web browser: open it when it's downloaded, and SteamVR can stay open. On a Frame it installs with one tap, while you play. Either way 0.6.5 starts the next time SteamVR does. If the Update button doesn't work for you, download the installer below instead. It isn't code-signed, so Windows may show a blue warning: click **More info**, then **Run anyway**.

**Updating from 0.6.1 or earlier on Windows:** download `UTMTFTM-Setup-0.6.5.exe` below with your web browser and run it, rather than using 0.6.1's own Update button, which does it out of sight.

**Installing it fresh on Windows:** close SteamVR, run `UTMTFTM-Setup-0.6.5.exe` from below, and start SteamVR again. It doesn't need admin rights.

**Installing it fresh on a Frame:** turn on Developer Mode in Steam's System settings, open Konsole from the **+** on the bottom bar, and paste this:

```sh
curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
```

It restarts SteamVR at the end, so don't run it in the middle of a game. If you use FrameDrop, the **Install with FrameDrop** link in the [README](https://github.com/RxVreality/UTMTFTM#steam-frame) does the same.

What I've tried this version on: lying down on my Steam Frame on its own, and on the Frame streaming to my PC on Windows over Steam Link, with room view in a game both ways. I haven't tried lying down with Virtual Desktop, Quest Link or ALVR. Those set the headset up before the add-on starts, so I expect the picture to swing when you lie down there. I didn't change anything else on purpose.

**Still a work in progress:** on a Frame on its own, with no game running, opening room view while you're lying down warps the top of the picture and doesn't show your room. In a game it works, so for now open room view from inside a game.

**Hands dropping to the floor ([#5](https://github.com/RxVreality/UTMTFTM/issues/5), [#3](https://github.com/RxVreality/UTMTFTM/issues/3)).** I played Half-Life: Alyx on this version, on my Frame streaming to my PC, to check the hands don't drop through the floor, and they stayed put. Nothing in 0.6.5 is aimed at that, so both issues stay open until the people who reported them have tried it.

The Windows version stays a beta. There's more in between on a PC than on the Frame, like streaming apps and lots of different headsets, and I've used it less.

It's the purple hand in the dashboard on Windows, and the yellow one on a Frame. The full list of changes is in the [changelog](https://github.com/RxVreality/UTMTFTM/blob/main/CHANGELOG.md). If something goes wrong, please open an issue and attach the logs.
