# UTMTFTM

Use The Medium To Fix The Medium. A SteamVR add-on that offsets your controllers live: open the dashboard, click Move, grab the hand with your other hand and drag it where it belongs. The game sees the change as you drag, and it's saved per game or for all games.

![The UTMTFTM page in the SteamVR dashboard](docs/dashboard.png)

SteamVR has its own controller offsets (Options > Controller Offsets in each game's binding), and the game picks those up straight away. But they're sliders, and you can't see your hand while the dashboard is open, so it's move a slider, close the dashboard, look, repeat. UTMTFTM moves the controller pose itself, so you place the hand where you can see it.

![Moving my left hand in Bonelab with Quest 3 controllers, then resetting it](docs/demo.gif)

It runs on Windows for PC VR and natively on the Steam Frame (SteamOS, ARM64) for games on the headset. It also does hand smoothing, a stick drift fix, a simpler bindings page, combos and macros, and a lying-down mode.

## How it works

- **Two parts.** A driver add-on that runs inside SteamVR and has no devices of its own, and an overlay program for the dashboard page. They talk through a small shared-memory file, `live.shm`.
- **Hand offsets:** the driver hooks the call every SteamVR driver reports controller positions through (`TrackedDevicePoseUpdated`) and shifts the two controllers before anything else sees them. Nothing is injected into the game, so OpenVR and OpenXR games both get the moved controller. The offset is measured from the controller's grip point, which SteamVR's own controller model defines, so it lines up with how games hold your hand. About 10 to 45 ns per pose update.
- **Decaf** (hand smoothing): a One Euro filter, a smoother whose strength follows hand speed: firm while you hold still, loose as soon as you move. It runs on each hand's position, rotation and the velocity SteamVR predicts from, before the offset goes on. About 160 ns per pose.
- **Stick drift** (Windows only): the driver also hooks `IVRDriverInput`, the call controller drivers report buttons and sticks through. A half-minute check finds each stick's real rest point, how far it reaches each way and whether it flicks, and the driver remaps every report from that. A flick is held for at most about 50 ms.
- **Bindings, combos and macros:** read from and written as ordinary SteamVR binding files, using SteamVR's own controller translation as the starting point. Changes mid-game work by having the driver send your new button's reports as the old button's, which the running game is already listening for. Macros play back through the same hook.
- **Lying down:** the driver turns every tracked pose, headset included, because SteamVR flattens any tilt you give its play space. When the headset is streamed (Steam Link), the turn is also taken back out of the head pose that goes out with each frame, so the headset's own last-moment correction of the picture doesn't fight it.
- **UI sound** (Windows only, off by default): one short tick each time you tap something in the dashboard. Turn it on with the volume slider in Settings (the gear beside Close). There are no sound files: the tick is built from a few lines of maths and played through Windows' default audio device. At Off nothing is built or loaded; when on, nothing runs between taps, and a tap costs about 8 ms of processor time, counting Windows' own audio service.
- **Overlay:** draws only while the dashboard is open or you're placing a hand. In a game with the menu shut it sits at about 0.2 to 0.5% of one CPU core in my logs.

There's more detail and the test setup in [docs/how-it-works.md](docs/how-it-works.md).

## Tested on

- **Steam Frame, native:** hand offsets, bindings, combos and macros, Decaf, lying down. Mostly Pavlov Shack, Forefront and Titan Isles.
- **Steam Frame streaming to a Windows 11 PC over Steam Link (SteamVR 2.18, and 2.19 for hand offsets):** hand offsets, macros, lying down. Pavlov, Forefront, The Light Brigade, VRChat, Half-Life: Alyx, Into the Radius 2.
- **Quest 3 over Virtual Desktop to the same PC:** hand offsets (Bonelab, Pavlov) and the stick drift fix, on my own worn sticks.

Every push is built and tested automatically on GitHub, including an ARM64 run of the Frame build against a simulated SteamVR. None of the tests need a headset.

## Caveats, up front

- The add-on hooks a part of SteamVR that Valve doesn't officially offer for this, so a SteamVR update could break it. If that happens, switch it off in **Manage Add-ons** and SteamVR is back to normal. UTMTFTM checks for fixed versions by itself.
- The Windows version is a beta. More can go wrong on a PC (streaming apps, lots of headsets and controllers), and I've used it less.
- Games that skip SteamVR aren't affected: native Oculus PC games, and games on Virtual Desktop's own OpenXR runtime.
- Hand tracking isn't supported.
- Offsets pause while the dashboard is open and when no game is running, so SteamVR's laser comes from where the controller really is.
- It doesn't load anything into games. Pavlov has been fine with it, but I can't speak for every anti-cheat.
- I'm not a programmer. This was vibe-coded with [Claude Code](https://claude.com/claude-code) while I tested builds in the headset. It's MIT and all the source is here, but nobody experienced has reviewed it yet. Code review and pull requests are very welcome.

## Install

### Windows (beta)

For PC VR, including streaming to a Steam Frame.

1. Close SteamVR.
2. Download `UTMTFTM-Setup` from the [latest release](../../releases/latest) and run it. No admin rights needed. It isn't code-signed yet, so Windows may show a blue warning: click **More info**, then **Run anyway**.
3. Start SteamVR.

The release also has a zip if you'd rather skip the installer: unpack it somewhere permanent and double-click `install.cmd`.

The Windows version is purple and the Frame version is yellow, so you can tell them apart. While a Frame streams from your PC, the Frame's own copy doesn't move your hands, so place them with the purple one.

### Steam Frame

For games running on the headset. Two ways to install:

**With FrameDrop** (if you already use [FrameDrop](https://framedropvr.com) on a Windows PC):

1. Click **[Install with FrameDrop](https://framedropvr.com/install/?manifest=https%3A%2F%2Fgithub.com%2FRxVreality%2FUTMTFTM%2Freleases%2Flatest%2Fdownload%2Futmtftm.framedrop.json)** and accept in FrameDrop.
2. On the headset, find **UTMTFTM** in your Steam library and press **Play**. After a few seconds SteamVR restarts to load the add-on, which closes anything running, so not mid-game.

After that, **Play** on UTMTFTM opens its page. For a new version, click the button again and press **Play** once more.

**With Konsole:**

1. In Steam, **Settings > System**, turn on **Enable Developer Mode** (Konsole is hidden without it).
2. Open **Konsole** from the **+** on the bottom bar.
3. Paste this and press Enter:

   ```sh
   curl -fsSL https://github.com/RxVreality/UTMTFTM/releases/latest/download/install-frame.sh | sh
   ```

It installs into your home folder without sudo, then restarts SteamVR to load the add-on (closing anything running, Konsole included). When it's back, the yellow hand is in the dashboard.

### Updates

UTMTFTM checks GitHub for a newer release at start and every six hours. When there is one, the line along the bottom of the page says so, with an **Update** button.

- **Windows:** the Update page hands the installer to your web browser and you open it yourself, like the first time. SteamVR can stay open: the new version goes in beside the running one, and SteamVR uses it from its next start. UTMTFTM never downloads or runs an installer on its own. 0.6.1 did that out of sight, and an antivirus flagged it.
- **Steam Frame:** the button downloads the new version, checks it matches the file on the release page byte for byte, and installs it while you play. SteamVR uses it from its next start.

Offsets, layouts, combos and macros are kept either way. If a SteamVR update breaks a version and a fixed one is out, the line turns red and says so.

The check is one request to GitHub's public API, the same as opening the releases page. On Windows it goes through Windows' own web library, without starting another program. No account, nothing else sent. To turn it off, set the environment variable `UTMTFTM_NO_UPDATE_CHECK=1`.

0.6.1 itself has to be installed by hand. On Windows, so does 0.6.2 if you're coming from 0.6.1, because 0.6.1's Update button still works the old way.

### Closing and restarting

**Close** sits at the top right of every page. It asks first, on a page that says what stops while UTMTFTM is closed and how to open it again, with **Restart** beside it. Restart is also on the Settings page (the gear). It brings UTMTFTM back in a few seconds with everything as it was, without restarting SteamVR or your game.

While it's closed, the hand offsets in use stay on in whatever you play next, until SteamVR restarts. Macros, live button changes and lying down stop.

To open it again on a Frame, tap **+** on the dashboard's bar and choose UTMTFTM. On Windows, choose UTMTFTM in the Start menu, or run `utmtftm.exe` if you used the zip.

It also starts by itself whenever SteamVR does. To stop that, open Settings (the gear) and set **Start with SteamVR** to **Off**. Then it stays closed until you open it, and until you do, games don't get their hand offsets, macros or live button changes. Updating keeps whichever you chose. It's the same switch as the one in SteamVR's own settings, so it doesn't matter which one you use.

SteamVR 2.1 and later can also show its own close button on the bar under UTMTFTM's page, as it does for Desktop and games. That one closes it the same way. I've used it on the Frame. On Windows SteamVR accepts it, but I haven't seen it in a headset yet. An older SteamVR doesn't have it, and the Close in the header is the only one.

## Using it

Start your game first, then:

1. Open the SteamVR dashboard and click the yellow hand (purple on Windows). The top right should say **Live in game**.
2. Click **Move** under the hand to fix, or **Move both hands**.
3. Close the dashboard. If the game paused and you see its menu or just a pointer instead of your hands, unpause it first: your buttons stay with the game until you grab.
4. Reach over with your other hand, squeeze grip and drag the hand into place. A bubble shows how far it can go (15 cm unless you change it). Let go outside it and the hand is pulled back. Rotation isn't limited.
5. Pull the trigger to lock it in.

A small panel next to your hand shows which buttons do what on your controller. On a Frame the page is also in the **+** menu on the bottom bar.

**Save for** switches between this game and all games. **Reset** clears a hand. With no game running you can still set the all-games default; you'll see it when a game starts.

**Fine adjust** puts arrows next to each number for small corrections: 1 mm and 1 degree per tap, or 1 cm and 5 degrees. The hand you aren't pointing with moves as you tap, if the game still draws it behind the dashboard. This one hasn't had much use yet.

## Decaf

Decaffeinate smooths out small hand shake while you hold still, which mostly shows when aiming at something far away. The filter's strength follows hand speed, so it lets go as soon as you move, and turning or flicking to a new target should feel the same as before.

On the **Decaf** tab, pick **Off**, **Tuned**, **Strong** or **Maximum**, and save it for this game or all games like on the Hands tab. **Use the all-games step** puts a game back on the shared setting. It's off until you turn it on, and changes apply immediately. If unsure, start with **Tuned**, and turn it **Off** for competitive play.

**Strength** scales the chosen step from 25% to 150% (100% is the step as tuned), live as you drag. If Tuned feels like it resists small aiming corrections, try 50%: in the tests, slow moves trail half as far behind and most of the shake still goes.

While the dashboard is open, the hand you point with isn't smoothed, so the laser stays where you aim. The other hand stays smoothed so you can see the effect. Smoothing is applied before the hand offset, so offsets don't change.

Some games add weight or aim smoothing of their own, and Decaf stacks on top. `input/hand_weights.json` lists these games, sourced from developer notes, reviews and players, and the Decaf page says when you're in one. Where the sources are solid, the game starts at 50% strength until you set your own. Where only players say it might, the page says "may" and changes nothing. Corrections welcome as issues.

The per-step figures (how much less shake, and so on) come from a simulated trembling hand in the tests, not a headset. I've had a quick try of Maximum in Pavlov Shack and Titan Isles on my Frame and it felt good, but I haven't played the other steps, so feedback is very welcome.

### Stick drift

A worn stick either doesn't return to center when you let go, so your character creeps or your view slowly turns, or its reading jumps away and straight back as you move it, so movement stutters. Quest controllers are known for it.

Tap **Sticks** at the top right of the Decaf tab, then **Check my sticks**. It takes about half a minute:

1. Let go of both sticks and keep still until it says **Got it**.
2. Roll each stick slowly round its edge, all the way out, through any spots where it jitters.
3. Flick each stick all the way up, right, down and left, letting it spring back, until it says **That's enough**.

From that it works out, per stick: where it really rests, how far off it lands each time you let go, how far it reaches in each direction, and whether it flicks (the reading leaps much faster than a thumb can move and comes straight back a few hundredths of a second later). The page reports what it found, like **Jumps away and straight back, 6 times in this check.**

With **Fix drift** on, the game sees center whenever you let go, a full push still reaches 100% on a side that's worn short, and a flick is held at the last good reading until the stick is back. Real pushes and let-gos go straight through, and nothing is held for more than about 50 ms. On the Sticks page the ring shows every raw jump and the solid dot shows what games get. While your thumb is off the stick it keeps learning the rest point, and one-off spikes are ignored.

It's saved per controller and works in every game and in SteamVR's own menus. A stick that rests and lands in the middle and doesn't flick is left alone. Windows only for now: the Steam Frame's sticks use magnetic (TMR) sensors, which shouldn't wear this way.

I've run the check on my own Quest 3 over Virtual Desktop, and the flick hold was tuned on recordings of those checks plus made-up worn sticks in the tests. I haven't had a stick that rests off-center yet, so reports from one are very welcome.

## Lying down

**Alpha.** This one is new and has only been tried on my own setups, so expect rough edges and tell me what breaks.

For playing on your back, in bed or on the sofa. Switch it on, lie down and recenter, and your view and controllers turn so the game is the right way up: where your face points becomes straight ahead, and the floor ends up below your chin instead of behind your head.

![The Lie down tab on a Steam Frame](docs/lie-down.png)

1. On the **Lie down** tab, switch it **On**.
2. Lie down the way you'll play.
3. Recenter (on a Frame, hold the Steam button). Or tap **Face forward**, and the game turns once you close the dashboard.

**Height in the game** sets sitting or standing, and the arrows next to **Eye height** set how high your eyes are. To go back, sit up and recenter, or switch it off. It suits games you play without walking around, and a game that tracks your body may think you're standing still.

SteamVR flattens any tilt you give its play space, so the add-on turns every pose on its way into SteamVR instead. While it's on:

- **Room view** draws your real room from where SteamVR thinks your head is, so the game turns back upright while room view is open, and turns again when you close it.
- **Steam Link from a Frame:** the Frame places the PC's dashboard panels in your real room, so the game also turns back upright while the dashboard is open, which keeps those panels in front of you.

Tested on my Steam Frame on its own and streaming to my PC over Steam Link, with room view in a game both ways. Not tried with Virtual Desktop, Quest Link or ALVR: they set the headset up before the add-on loads, so the streamed-frame fix can't reach them and I expect the picture to swing. A Quest over Steam Link might be fine, but I haven't tried one.

Still a work in progress: on a Frame on its own with no game running, opening room view while lying down warps the top of the picture and doesn't show your room. In a game it works as above, so for now open room view from inside a game.

## Bindings

A simpler alternative to Steam's binding screen. With a game running, the **Bindings** tab opens on your own controllers with every button flashing and asks which one to change. Point at it and tap, then tap the job you want it to have from another button. The two swap, and it works in the game straight away.

![Picking a new action for A in No Man's Sky on a Steam Frame](docs/guided-bindings.png)

**Other actions** lists what the game has that isn't on any button, and **Nothing** switches a button off. Those two are written into the game's binding, so they apply the next time the game starts, and the page says so. **Undo** takes back the last change, and **Reset to the game's bindings** on the first screen takes back everything for that game.

Lots of games tie a job to one hand (Titan Isles only jumps from the right hand's A), and a binding file can't move that to the other hand. So swaps made here are done by the driver instead: it sends one button's reports as the other's whenever that game runs. Changes are saved for the game you're in only.

### Advanced

**Advanced**, at the top right, opens the full page, and **Guided** brings you back. It shows your controllers at the bottom and any controller you pick at the top. Every button has a line to its spot on the model. Point the laser at one and its line lights up along with its match on the other controller. If the game names its actions, the match is whichever button does the same thing.

![Steam Frame controllers on the Quest layout in Pavlov, with the laser on X](docs/bindings.png)

Pick what to compare with from the row of names. With a game running, each button says what it does in that game, either because the game tells SteamVR or because I looked it up. No Man's Sky names everything, so with Quest 3 picked the page shows the Quest's B is Jump, and that Jump is A on your Frame. Games with lots of controls split them into sets like On Foot and Flight, and the arrows at the top right switch between them.

![Steam Frame controllers under Quest 3 in No Man's Sky, with every button named](docs/bindings-names.png)

### Using another controller's layout

1. Pick the controller whose layout you'd rather have.
2. Next to **This game uses**, tap its layout, like **Quest layout**. **Developer's** puts it back.

It's live straight away if everything on the new layout was already on a button in the old one. Otherwise the page says to restart the game.

This starts from the same translation SteamVR uses when a game has no bindings for your controller. The difference is that you can see it, choose it, and use it even when the game does have bindings for your controller.

### Changing one button

Tap the button on your own controller, and a yellow bar (purple on Windows) asks what it should do. Tap that on the controller above, or **Nothing** to switch it off. To swap your own buttons around, compare with your own controller. **Reset remaps** takes it all back.

You can also change one part of a control, which [MMeNDtal](https://github.com/MMeNDtal) asked for. Tap one of yours and pick under **Or one part**: one direction of the stick, its press or its touch. Tap a stick on the other controller and it asks which part, so a button can push a stick one way. If a game wants the stick pushed forward to jump, your Y can do it instead. A stick direction can press a button too, and the stick still moves as before. Set one direction to **Nothing** and it stops reaching the game while the other directions still work. Directions read as North, East, South and West, or as Y+, Y-, X+ and X-, switched with **Names** at the end of that row.

**Save for** picks between this game and all games. With **All games**, any game that has bindings for the other controller picks up the layout once you've played it and started it again.

### What to expect

- Many games don't tell SteamVR what their buttons do, because Unity and Unreal usually only pass along the input's name. For 47 of them I looked up the controls, from the game's own files where I could and otherwise from developer guides and reviews, and the page header says which. Games with nothing solid only show how the buttons match up. The list and sources are in [input/game_labels.json](input/game_labels.json). I've checked Pavlov and Titan Isles in the game on my Frame; the rest are straight from those sources.
- These are default controls, so a setting, a left-handed mode or a game update can change them. If you spot a wrong one, please tell me.
- Some blanks are on purpose. Games can give each controller its own layout, so a button only gets a label if the game's bindings prove it's the same action.
- A game's bindings are only known once you've played it on that machine, unless the game ships them with its files.
- Most changes work mid-game. The add-on compares the binding the game started with to the one it would load now, and makes up the difference by sending your presses and stick pushes as the ones the game is listening for, until the next launch. A job that wasn't on any button at launch has to wait, since there's no press to send, and so does changing what a stick push already did. The page always says whether a change is live or needs a restart. I've tried swaps and stick directions on my Frame, but not a layout or a stick-push combo mid-game, so if one doesn't take, restart the game.
- A layout is an ordinary SteamVR binding, so it stays in place if you switch the add-on off in Manage Add-ons. Removing the add-on puts everything back.
- What the page writes matches SteamVR's own translation, but I haven't played a game on a translated layout yet. If one misbehaves, tap **Developer's**, restart the game, and please tell me.

More on how it finds all this in [docs/how-it-works.md](docs/how-it-works.md#the-bindings-page).

### Why some changes still need a game restart

SteamVR can tell a running game to reload its bindings, and its own binding screen does that. But it's behind a secret key SteamVR only hands to its own screens, and there's no supported way for other programs to get it. The only routes I know of mean reading it out of SteamVR's memory, which any update could break, and the lock is there on purpose, so I've left it alone.

So the add-on works around it: when you move a job to another button, it sends your press of the new button as a press of the old one, which the game is already listening for, until the game restarts. That covers most changes. A job like jump that wasn't on any button at launch has no old button to press, so for those the page says to restart the game. Same on Windows and the Frame. If Valve ever offers a public way, I'll switch to it.

## Combos

A combo is two or more controls held together that do one thing in the game. Touches count without pressing, so your thumb resting on A and B can be its own action without setting off A or B. VRChat players build these by hand in Steam's binding screen; this does the same thing without the binding screen.

![Making thumb on A and B show the HUD in No Man's Sky](docs/guided-combos.png)

1. With a game running, open the **Combos** tab and tap **A combo**.
2. Tap the action it should trigger on your controller, or pick one from **Other actions**.
3. Tap the buttons you'll hold. Once is a press, twice makes it a light touch, a third time drops it. Tap a stick and a row underneath offers one direction.
4. Tap **Done**. If the job is already on a button, it works straight away. Otherwise it starts with the next launch, and the page says which.

**Undo** takes it back. Saved combos are under **Yours** on the first screen, which opens the Advanced page, where **Remove** deletes one. Each game can have six.

Under the hood a combo is a chord in the game's binding file, the same thing Steam's binding screen writes, so SteamVR does all the work while you play. I've used combos and macros in games on my Frame, and macros from my PC over Steam Link. I'm least sure how chords behave in OpenXR games. SteamVR doesn't say whether a chord stops its buttons doing their normal job, so pressing something already in use might do both, and the Combos tab warns about that. If one misbehaves, tap **Remove** on the Advanced page, restart the game and please [open an issue](../../issues/new) with the game's name.

### Macros

The other way round from a combo: one button plays a whole sequence. For example, B holds A, pulls the trigger, then lets go of both.

1. With a game running, open **Combos** and tap **A macro**.
2. Tap the button that should play it. That button stops doing its default action in that game while the macro is saved, and the page says so in red.
3. Tap **Start** and close the dashboard. A sign counts down, then do what the button should do. The game doesn't get your presses while it records. It stops 2 seconds after your last press and the dashboard opens again.
4. It plays your steps back on the controller, numbered, so you can see what it heard. **Keep** saves it, **Do it again** re-records. No game restart needed.

**Advanced** has the full page: **Record new** records first and asks for the button after, and you can move or delete steps, rename it, or change the timing.

Recording happens with the dashboard shut because over Steam Link the headset runs the dashboard, and while it's open the PC receives none of your buttons. It works the same way on the headset, since recording in the game is easier. Opening the dashboard partway through stops it and keeps what it heard.

Playback runs at the pace you recorded, or with **Quick** on the full page, 50 ms between steps. It plays once per press, or repeats while you hold the button.

Holding the controller the way you play doesn't add steps: anything already held when recording starts is left out, and a grip or trigger you keep squeezing doesn't keep it running. Only controls in SteamVR's input profile for your controller count, so the Frame's raw hand sensor, which no game can bind, stays out.

Two switches at the bottom of the full page's list:

- **Guided** asks one question at a time instead: what the button should do, whether that's right, which button, what holding it does, how fast, and a name.
- **Capacitive touches** lets resting a thumb on something count as well as pressing it, both for steps and for the button that plays the macro. Checking the steps then always shows a Capacitive touches row, where you keep or drop touches that didn't end in a press. It's off by default because thumbs brush past a lot.

A button can play up to four macros, all started by the same press. Saving one onto a button that already plays a macro puts it beside the others, and the page says what's already there before you save. A fifth is refused, with the reason. **Remove** says what the button still plays.

Macros don't run while the dashboard is open or while you're placing a hand.

## Controllers

The controller picture and the grip position come from SteamVR, so offsets should follow whatever controller you hold. The buttons need a binding per controller type, and these are included:

| Controller | Status |
| --- | --- |
| Steam Frame, on the headset | Tested in Pavlov and Forefront |
| Steam Frame, streaming from a PC | Tested in Pavlov, Forefront and The Light Brigade |
| Quest 3 | Tested in Bonelab |
| Quest 1, 2 and Pro, Rift, Rift S | Set up, not tried yet |
| Valve Index | Set up, not tried yet |
| Vive wands | Set up, not tried yet |
| Pico 4, Vive Focus 3 | Set up, not tried yet |
| Windows Mixed Reality, HP Reverb, Vive Cosmos | Set up, not tried yet, and I couldn't check the button names against SteamVR because their drivers aren't on my PC |

If you try one that isn't marked tested, please [file a controller report](../../issues/new?template=controller_report.yml), even if it just worked.

Anything else, like PSVR2, depends on SteamVR mapping one of these bindings across by itself, and the panel will call the buttons A and B.

## Problems

**The page says "Applies next launch" instead of "Live in game".** The add-on isn't running, so UTMTFTM has fallen back to SteamVR's own offsets, which apply at the next launch. In SteamVR go to **Settings > Startup/Shutdown > Manage Add-ons**, make sure UTMTFTM is on, and restart SteamVR.

**No yellow hand (purple on Windows) in the dashboard.** Same fix. The program closes itself on purpose when the add-on is switched off.

**A game's buttons stopped working after picking a layout.** Tap **Developer's** on the Bindings tab and restart the game. Please tell me which game and layout.

**A change didn't take in the game.** Restart the game. If it works after that and not before, please tell me which game, because the page should have said it needed a restart.

Logs are `utmtftm.log` (the overlay) and `driver.log` (the add-on), in `%LOCALAPPDATA%\UTMTFTM` on Windows and `~/.local/share/UTMTFTM` on a Frame. Please attach both to bug reports.

## Removing it

**On Windows:** **Settings > Apps > Installed apps > UTMTFTM > Uninstall**, with SteamVR closed. It asks whether to delete your saved offsets too.

**On a Frame:** run this in Konsole. It restarts SteamVR when done. Add `--purge` to delete saved offsets too.

```sh
sh ~/.local/share/UTMTFTM/app/uninstall.sh
```

If you installed it with FrameDrop, there's also a UTMTFTM shortcut in your Steam library, which you can remove like any other.

To just turn it off for a while, switch it off in Manage Add-ons.

## Building

**Windows:** Visual Studio 2022 or its Build Tools, with the C++ workload and CMake, plus [vcpkg](https://vcpkg.io/).

```bat
vcpkg install --triplet x64-windows-static
build.cmd
```

`packaging\make-release.ps1` makes the installer and zip, and `packaging\check-release.ps1` checks them: every Windows file of ours has the same product name and version, and the installer and zip hold exactly the files that were signed.

**Steam Frame:** build on ARM64 Linux with CMake, Ninja, g++, and the development files for cairo, FreeType and Vulkan. The Frame has all of those itself.

```sh
sh build.sh
```

`packaging/linux/make-release.sh` makes the download, and `tests/test_frame_run.sh` installs it and runs it against a simulated SteamVR.

Both build into `dist` and run the tests, none of which need a headset or SteamVR.

To add a controller, add a binding file to `input/` and list it in `input/actions.json`. `test_controllers` checks it against SteamVR's own description of that controller.

## Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io), certificate by [SignPath Foundation](https://signpath.org).

This is so Windows and some antivirus scanners stop treating the installer as suspicious. Signing starts with the first release after SignPath Foundation accepts UTMTFTM. Until then the Windows files aren't signed.

- Committers and reviewers: [RxVreality](https://github.com/RxVreality). Changes from anyone else come in as pull requests, and I review each one before it goes in.
- Approvers: [RxVreality](https://github.com/RxVreality). Every release is approved by hand on SignPath before it's signed.

What gets signed: `utmtftm.exe`, `driver_utmtftm.dll`, the installer and its uninstaller, all built by GitHub Actions straight from this repository ([build.yml](.github/workflows/build.yml), and [packaging/signpath](packaging/signpath) for exactly which files). `openvr_api.dll` is Valve's and ships the way Valve publishes it. The Steam Frame download isn't signed, because Linux doesn't use Windows code signing.

### Privacy

UTMTFTM doesn't collect anything about you. The one thing it sends over the internet is the update check described under [Updates](#updates): it asks GitHub's public API which UTMTFTM release is newest, with no account and nothing about you or your computer except which version you have. Like any web request, it reaches GitHub from your internet address, and [GitHub's privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) covers that. To turn it off, set the environment variable `UTMTFTM_NO_UPDATE_CHECK=1`.

Everything else stays on your own computer or headset: your offsets, layouts, combos, macros and logs, in `%LOCALAPPDATA%\UTMTFTM` on Windows and `~/.local/share/UTMTFTM` on the Steam Frame.

## Credits

Built with [Claude Code](https://claude.com/claude-code). I came up with the ideas, tested every build in the headset and told it what was wrong.

[MMeNDtal](https://github.com/MMeNDtal) (u/MMeNDtal on Reddit) co-authored the Combos tab, both combos and macros. They asked for macros, explained what they should do using a Logitech mouse's macros as the example, and found the bug where tapping on the page didn't show until the laser moved. Stick directions on the Bindings tab and the idea for Decaffeinate came from them too, as did the bug reports and the strength slider idea that 0.6.1 is built around.

## License

MIT, see [LICENSE](LICENSE). The libraries it uses are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Not made by or connected with Valve. The hand and controller models you see are read from your own SteamVR install while it runs, and aren't included here.
