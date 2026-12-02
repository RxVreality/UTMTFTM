A fix for placing a hand in games that pause when SteamVR's menu opens, and lying down is now marked Alpha. Worth updating if one of your games pauses when you open the SteamVR menu.

**How it works**

- **Buttons while placing:** some games, Into the Radius 2 among them, pause when the SteamVR menu opens and stay paused after it shuts, until you click Resume with the trigger. UTMTFTM took over the controller buttons the moment the menu shut, and the trigger is also what locks a hand in, so that click ended the placing before you'd grabbed anything. Now the buttons stay with the game until you grab your hand (or press No offset), and a trigger pulled before that is left to the game. Thanks to Nailbunny79 for the report ([#6](https://github.com/RxVreality/UTMTFTM/issues/6)).
- **A heads-up on the panel:** until your first grab, the panel next to your hand says **Can't see your hands? Unpause the game first.**
- **Alpha label:** the Lie down page now says Alpha, on Windows and on the Frame. It's new, and so far only I've tried it.
- **Purple tab over Steam Link:** streaming from a Frame to the PC, the PC's tab on the dashboard bar showed the Frame's yellow hand. The Frame looks a tab's icon up by the overlay's name, and both copies used the same name. The PC copy has its own now.

**Tested on:** the Frame streaming to my Windows 11 PC over Steam Link on SteamVR 2.19, placing hands in Into the Radius 2 from its pause menu, and it worked: Resume with the trigger unpaused the game, then I grabbed, moved and locked in the hand as usual. I also ran the real SteamVR 2.19 with no headset and a pretend controller, with a fake game and a fake copy of UTMTFTM, and both got the trigger press before the grab. On the Frame on its own, I built 0.6.6 on the headset, it passed every test there and it's installed, but I haven't played a game on it with this version yet.

**Caveats, up front**

- Until you grab your hand, the game sees your buttons as well, so anything you press then also does what it does in the game.
- One thing I found while testing: once you've grabbed, UTMTFTM asks SteamVR to keep the buttons from the game, but in the no-headset test the fake game still got the trigger. The fake copy of UTMTFTM isn't set up quite like the real one, so I don't know yet whether the real one does better. If your game reacts when you lock a hand in, please tell me.
- Lying down hasn't changed since 0.6.5, apart from the label. Not tried with Virtual Desktop, Quest Link or ALVR: those set the headset up before the add-on loads, so the streaming fix can't reach them, and I expect the picture to swing when you lie down there.
- Still a work in progress: on a Frame on its own with no game running, room view while lying down warps the top of the picture and doesn't show your room. Open room view from inside a game for now.
- The Windows version is still a beta. More can go wrong on a PC (streaming apps, lots of headsets), and I've used it less.
- No other changes.

More in the [README](https://github.com/RxVreality/UTMTFTM#using-it).

**Updating from 0.6.2 or later:** tap **Update** at the bottom of UTMTFTM's page. On Windows it hands `UTMTFTM-Setup-0.6.6.exe` to your web browser: open it when it's downloaded, and SteamVR can stay open. On a Frame it downloads, checks and installs it while you play. Either way 0.6.6 starts the next time SteamVR does. If the Update button doesn't work for you, download the installer below instead. It isn't code-signed yet, so Windows may show a blue warning: click **More info**, then **Run anyway**.

**Updating from 0.6.1 or earlier on Windows:** download `UTMTFTM-Setup-0.6.6.exe` below with your web browser and run it, rather than using 0.6.1's own Update button, which does it out of sight.

**Installing it fresh on Windows:** close SteamVR, run `UTMTFTM-Setup-0.6.6.exe` from below, and start SteamVR again. No admin rights needed.

**Installing it fresh on a Frame:** turn on Developer Mode in Steam's System settings, open Konsole from the **+** on the bottom bar, and paste this:

```sh
curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
```

It restarts SteamVR at the end, so don't run it mid-game. If you use FrameDrop, the **Install with FrameDrop** link in the [README](https://github.com/RxVreality/UTMTFTM#steam-frame) does the same.

It's the purple hand in the dashboard on Windows and the yellow one on a Frame. Full list of changes in the [changelog](https://github.com/RxVreality/UTMTFTM/blob/main/CHANGELOG.md). If something goes wrong, please open an issue and attach both logs (`utmtftm.log` and `driver.log`).
