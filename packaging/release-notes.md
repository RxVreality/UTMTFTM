Close and Restart buttons, and up to four macros on one button. Worth updating if you'd like to restart UTMTFTM without restarting SteamVR, or want more than one macro on a button.

**How it works**

- **Close and Restart:** **Close** in the header asks first, on its own page: what stops while it's closed, how to open it again, and **Restart** beside it. Restart is on the Settings page too. Close shuts it down the way SteamVR does when it quits. Hand offsets stay applied in the next game, and macros, live button changes and lying down stop. Restart starts a new copy that waits for the old one to end, so you don't get two. The page also asks SteamVR for its own close button on the bar underneath, which SteamVR 2.1 and later can show. An older SteamVR refuses it, and then there's only the Close in the header.
- **Four macros on one button:** the add-on could already play several macros on one button. The app was replacing the old macro when you saved a new one. Now Save puts it beside the others, the page says what the button already plays before you save, and a fifth is refused with the reason. One press starts all of them on the same frame, and a button that two of them hold stays down until the last one lets go. Thanks to [dafaithz81](https://github.com/dafaithz81) for asking ([#7](https://github.com/RxVreality/UTMTFTM/issues/7)).
- **Text no longer runs under boxes:** lines that can grow (button names, "with 3 others") now have a width and get cut short with "...". The tests now fail a build if any text is cut by a box, or if buttons or words overlap. The header's Close button no longer changes size, which is what pushed the gear onto the Lie down tab, and the R and L in the macros list's step tiles no longer sit on the button names.

**Tested on:** the Frame on its own, with the test build of this version: I closed and restarted it in the headset, from the app and from SteamVR's close button. With nobody wearing the Frame, a script restarted it twice, closed it, and opened it again from the **+** menu, and it didn't close when the dashboard was opened and shut. I've played three macros on one button in Titan Isles on my Frame. On my Windows 11 PC, Close and Restart were checked against the real SteamVR with its test headset, not a real one: SteamVR took the close-button request, both restarts were back in about 0.6 s with one copy running, and after Close it didn't come back.

**Caveats, up front**

- On Windows I haven't used Close and Restart in a headset yet, only with SteamVR's test headset. Streaming from a Frame over Steam Link, I don't know yet whether the Frame's dashboard shows SteamVR's close button under the PC's tab. UTMTFTM's own Close button is in the header either way.
- On Windows the only way to open it again after Close is restarting SteamVR. If you just want it fresh, use Restart.
- After Close, the add-on keeps using the offsets it had until SteamVR restarts, even in a different game. The Close page says so.
- I've used three macros on one button in a game, not four yet. Four uses the same code, and the tests play four from one press.
- The Windows version is still a beta. Lying down is still Alpha.

More in the [README](https://github.com/RxVreality/UTMTFTM#using-it).

**Updating from 0.6.2 or later:** tap **Update** at the bottom of UTMTFTM's page. On Windows it hands `UTMTFTM-Setup-0.6.8.exe` to your web browser: open it when it's downloaded, and SteamVR can stay open. On a Frame it downloads, checks and installs it while you play. Either way 0.6.8 starts the next time SteamVR does. If the Update button doesn't work for you, download the installer below instead. It isn't code-signed yet, so Windows may show a blue warning: click **More info**, then **Run anyway**.

**Updating from 0.6.1 or earlier on Windows:** download `UTMTFTM-Setup-0.6.8.exe` below with your web browser and run it, rather than using 0.6.1's own Update button, which does it out of sight.

**Installing it fresh on Windows:** close SteamVR, run `UTMTFTM-Setup-0.6.8.exe` from below, and start SteamVR again. No admin rights needed.

**Installing it fresh on a Frame:** turn on Developer Mode in Steam's System settings, open Konsole from the **+** on the bottom bar, and paste this:

```sh
curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
```

It restarts SteamVR at the end, so don't run it mid-game. If you use FrameDrop, the **Install with FrameDrop** link in the [README](https://github.com/RxVreality/UTMTFTM#steam-frame) does the same.

It's the purple hand in the dashboard on Windows and the yellow one on a Frame. Full list of changes in the [changelog](https://github.com/RxVreality/UTMTFTM/blob/main/CHANGELOG.md). If something goes wrong, please open an issue and attach both logs (`utmtftm.log` and `driver.log`).
