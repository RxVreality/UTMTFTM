A lying-down mode, for playing on your back.

**How it works**

- **Lie down tab:** switch it on, lie down the way you'll play and recenter (hold the Steam button on a Frame). Your view and controllers turn so the game is the right way up, with the floor below your chin. Sitting or standing height and eye height are adjustable. To go back, sit up and recenter, or switch it off.
- **Pose turn:** SteamVR flattens any tilt you give its play space (I gave the real SteamVR a play space tilted 85 degrees and it came back level), so the add-on turns every tracked pose, headset included, on its way into SteamVR. About 60 ns per pose.
- **Streaming (Steam Link):** the headset corrects each frame at the last moment against its own tracking, which knows nothing about the turn, and that showed up as a black, swinging picture. The add-on now takes the turn back out of the head pose that goes out with each frame.
- **Room view and the Frame's dashboard:** room view draws your real room from where SteamVR thinks your head is, and over Steam Link the Frame places the PC's dashboard panels in your real room. So the game turns back upright while either is open, and turns again when it closes.

More in the [README](https://github.com/RxVreality/UTMTFTM#lying-down).

**Tested on:** a Steam Frame on its own, and the Frame streaming to my Windows 11 PC over Steam Link (SteamVR 2.18), with room view in a game both ways. I also played Half-Life: Alyx over Steam Link to check the hands don't drop through the floor ([#5](https://github.com/RxVreality/UTMTFTM/issues/5), [#3](https://github.com/RxVreality/UTMTFTM/issues/3)), and they didn't. That's one session on one setup and nothing in 0.6.5 targets it, so both issues stay open until the people who reported them have tried it.

**Caveats, up front**

- Not tried with Virtual Desktop, Quest Link or ALVR. Those set the headset up before the add-on loads, so the streaming fix can't reach them, and I expect the picture to swing when you lie down there.
- Still a work in progress: on a Frame on its own with no game running, room view while lying down warps the top of the picture and doesn't show your room. Open room view from inside a game for now.
- The Windows version is still a beta. More can go wrong on a PC (streaming apps, lots of headsets), and I've used it less.
- No other changes.

**Updating from 0.6.2 or later:** tap **Update** at the bottom of UTMTFTM's page. On Windows it hands `UTMTFTM-Setup-0.6.5.exe` to your web browser: open it when it's downloaded, and SteamVR can stay open. On a Frame it downloads, checks and installs it while you play. Either way 0.6.5 starts the next time SteamVR does. If the Update button doesn't work for you, download the installer below instead. It isn't code-signed yet, so Windows may show a blue warning: click **More info**, then **Run anyway**.

**Updating from 0.6.1 or earlier on Windows:** download `UTMTFTM-Setup-0.6.5.exe` below with your web browser and run it, rather than using 0.6.1's own Update button, which does it out of sight.

**Installing it fresh on Windows:** close SteamVR, run `UTMTFTM-Setup-0.6.5.exe` from below, and start SteamVR again. No admin rights needed.

**Installing it fresh on a Frame:** turn on Developer Mode in Steam's System settings, open Konsole from the **+** on the bottom bar, and paste this:

```sh
curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
```

It restarts SteamVR at the end, so don't run it mid-game. If you use FrameDrop, the **Install with FrameDrop** link in the [README](https://github.com/RxVreality/UTMTFTM#steam-frame) does the same.

It's the purple hand in the dashboard on Windows and the yellow one on a Frame. Full list of changes in the [changelog](https://github.com/RxVreality/UTMTFTM/blob/main/CHANGELOG.md). If something goes wrong, please open an issue and attach both logs (`utmtftm.log` and `driver.log`).
