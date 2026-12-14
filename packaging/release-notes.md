Cleaner text in the app, a Settings page with optional UI sound on Windows, and a closer match to SteamVR's own button translation for the Frame. Nothing changes in how hands, bindings or Decaf work in a game.

**How it works**

- **Text that fits:** words in the dashboard no longer run into the edge of a button or sit under its hover highlight. While the tests draw every page (several hundred pictures), they record each piece of text and each button and check the gap: at least 7 px to the border, text no smaller than 12 px, nothing squeezed to fit. A build fails if any spot breaks that. The first run flagged over 8,000 spots, and tabs, controller labels and some buttons got wider or taller to clear them.
- **Wording:** the text in the app now reads like the README. It names the real thing (input, action, binding, driver, preview hand) and says why when something can't be done. "Rewired" is now "Remapped", "jobs" are "actions", the ghost is the "preview hand".
- **Settings and UI sound:** the gear beside Close opens Settings. On Windows it has a volume slider for a short tick when you tap something in the dashboard. It's off by default. At Off nothing is built or loaded. When it's on, nothing runs between taps, and a tap costs about 8 ms of processor time, counting Windows' own audio service. The tick is a few lines of maths, not a sound file, and plays through Windows' default audio device. The Frame has no UI sound yet, and its Settings page says so.
- **Button translation:** the bindings page starts from the layout SteamVR itself makes when a game has nothing for the Frame. Two of SteamVR's rules were read wrong: a grip-click rule that SteamVR applies as a move (the old part stops) was treated as a copy, and a game's `application_menu` got renamed to View where SteamVR leaves it as written. Found by comparing with the translation SteamVR wrote on my Frame for Another Fisherman's Tale. Against every translation SteamVR has written on my Frame, it now matches 67 of 67 (0.6.6 got 66).

**Tested on:** the Frame streaming to my Windows 11 PC over Steam Link, with the test build of this version: the pages, the new Settings page and the volume slider at a few levels, and the sound in the headset. On the Frame on its own, the test build was built on the headset, passed every test there and is installed. The translation fix was checked offline against SteamVR's own files from my Frame, not in a game.

**Caveats, up front**

- UI sound is Windows only for now, and I've only heard it through Steam Link. Not tried with Virtual Desktop, Quest Link or ALVR, so I don't know yet whether the tick comes out of the headset or the PC's speakers there.
- The new text is a lot of small changes (about 460 lines of it). If a word or label reads wrong somewhere, please tell me.
- The Windows version is still a beta. More can go wrong on a PC (streaming apps, lots of headsets), and I've used it less.
- Lying down is still Alpha and hasn't changed apart from the picture's frame.

More in the [README](https://github.com/RxVreality/UTMTFTM#using-it).

**Updating from 0.6.2 or later:** tap **Update** at the bottom of UTMTFTM's page. On Windows it hands `UTMTFTM-Setup-0.6.7.exe` to your web browser: open it when it's downloaded, and SteamVR can stay open. On a Frame it downloads, checks and installs it while you play. Either way 0.6.7 starts the next time SteamVR does. If the Update button doesn't work for you, download the installer below instead. It isn't code-signed yet, so Windows may show a blue warning: click **More info**, then **Run anyway**.

**Updating from 0.6.1 or earlier on Windows:** download `UTMTFTM-Setup-0.6.7.exe` below with your web browser and run it, rather than using 0.6.1's own Update button, which does it out of sight.

**Installing it fresh on Windows:** close SteamVR, run `UTMTFTM-Setup-0.6.7.exe` from below, and start SteamVR again. No admin rights needed.

**Installing it fresh on a Frame:** turn on Developer Mode in Steam's System settings, open Konsole from the **+** on the bottom bar, and paste this:

```sh
curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
```

It restarts SteamVR at the end, so don't run it mid-game. If you use FrameDrop, the **Install with FrameDrop** link in the [README](https://github.com/RxVreality/UTMTFTM#steam-frame) does the same.

It's the purple hand in the dashboard on Windows and the yellow one on a Frame. Full list of changes in the [changelog](https://github.com/RxVreality/UTMTFTM/blob/main/CHANGELOG.md). If something goes wrong, please open an issue and attach both logs (`utmtftm.log` and `driver.log`).
