# Changelog

## 0.6.10

New:

- **Start with SteamVR**, in Settings (the gear beside Close). Set it to **Off** and UTMTFTM stays closed until you open it. SteamVR already had this switch in its own settings, but few people found it there. It's the same one, so either place changes it.
- On Windows the installer puts UTMTFTM in the Start menu, so you can open it by hand. Before, the only way back after **Close** was restarting SteamVR.

Changed:

- Updating no longer switches starting with SteamVR back on if you had turned it off.
- **No stand-in hands.** If SteamVR's hand model can't be found or read, the Hands page used to draw a rough hand of its own. Now it shows only the controller and says it's looking for SteamVR's hand model, and the hands come in by themselves once it's there.

## 0.6.9

New:

- **The version number is on every page**, in a small box beside the name at the top. On Windows it sits above the Beta tag.

## 0.6.8

New:

- **Close and Restart.** **Close** in the header opens a page that asks once, says what stops while UTMTFTM is closed and how to open it again, and has **Restart** beside it. Restart is on Settings too, and brings it back without restarting SteamVR. SteamVR 2.1 and later can also show its own close button under the page, which closes it the same way.
- **Up to four macros on one button**, all started by the same press. Saving one onto a button that already plays a macro puts it beside the others instead of replacing it, the page says what's already there, and a fifth is refused with the reason. Thanks to [dafaithz81](https://github.com/dafaithz81) for asking ([#7](https://github.com/RxVreality/UTMTFTM/issues/7)).

Changed:

- **Close** in the header no longer grows into "Tap again to close". It used to push the gear on top of the Lie down tab.

Fixed:

- A long line in the macros list, like "Press Right Bumper to play, with 2 others", could run under its row of step tiles. Lines that can grow are now cut short with "...", and the tests fail any text that sits half inside a box, buttons on top of buttons, and anything off the page.
- The last step of making a macro said "Done. right Bumper plays ...". It starts with a capital now.
- The R and L in the macros list's small step tiles sat on top of the button names ("TR R IGGER"), worst in the Windows font.

## 0.6.7

New:

- **Settings**, behind the gear beside Close. On Windows it has a volume slider for UI sound: one short tick each time you tap something in the dashboard. It's off by default, and at Off nothing is built or loaded. The Frame's Settings page says it has no UI sound.

Changed:

- The text inside the app is reworded to read like the README: it names the real thing (input, action, binding, driver, preview hand) and gives the cause when something can't be done. "Rewired" is now "Remapped", "jobs" are "actions", the ghost is the "preview hand" and the interview is "Guided".
- Words no longer run into the edge of their button or under its hover highlight. Every page picture the tests draw is now checked for that, and a build fails if any text is closer than 7 px to its border, smaller than 12 px or squeezed to fit. Tabs, controller labels and a few buttons got wider or taller for it.
- The game name and **Live in game** sit on their own line under the tabs.
- The Lying down picture no longer has a frame round it.

Fixed:

- The bindings page's starting layout for Quest-style games could differ from SteamVR's own translation for the Frame in two ways. A grip-click rule that SteamVR applies as a move (the old part stops working) was treated as a copy, and a game's `application_menu` was renamed to View where SteamVR leaves it as written. Found by comparing with the translation SteamVR wrote for Another Fisherman's Tale. It now matches SteamVR's in every game I've checked.

## 0.6.6

Changed:

- Lying down is marked **Alpha** on its page, on both the Windows and the Steam Frame versions. It's new, and so far only I've tried it.

Fixed:

- Placing a hand in a game that pauses when SteamVR's menu opens, like Into the Radius 2. The game stays paused after the menu shuts until you press Resume with the trigger, and UTMTFTM took that trigger press as **Lock it in**, so the placing ended before you could grab anything and the game never got the click. Now your buttons stay with the game until you grab your hand (or press No offset), so you can unpause first, and the trigger only locks it in after that. Thanks to [Nailbunny79](https://github.com/Nailbunny79) for the report.
- Streaming from a Steam Frame to the PC over Steam Link, the PC's tab on the dashboard bar showed the Frame's yellow hand. It shows the purple one now.

## 0.6.5

New:

- Lying down, on its own **Lie down** tab, for playing on your back: lie down, recenter, and your view and controllers turn so the game is the right way up. The [README](README.md#lying-down) says how to use it. I've tried it on a Steam Frame on its own and streaming to my PC over Steam Link. Not sorted yet: on a Frame with no game running, room view while lying down is warped, so open room view from a game for now.

## 0.6.4

New:

- Stick drift now catches sticks that flick (Windows). Some worn Quest sticks, mine included, rest in the middle, but as you move them the reading leaps a long way, faster than a thumb can move, and comes straight back a few hundredths of a second later. It looks like jitter, and it's why some directions never read 100%. 0.6.3's check only looked at where a stick rests, lands and reaches, so it missed this. Now the check counts those jumps while you roll and flick, and the page says how many it saw, like **Jumps away and straight back, 6 times in this check.** With **Fix drift** on, a jump like that is held at the last good reading wherever it starts, and let go the moment the stick is back, so the game doesn't see it. A real push or let-go goes straight through, and nothing is held for more than about a twentieth of a second. On the Sticks page the ring still shows every jump, and the solid dot is what games get. Run the check again to get it: on the Decaf tab, tap **Sticks**, then **Check again**.

Changed:

- One clean flick in a check is enough to call a stick worn, since one slow roll may only catch it once. A small one-off still isn't.
- A way the stick falls short only counts from an earlier check if it fell short there by about as much again, and a one-off spike while you flick can't make a stick look like it reaches further than it does.

## 0.6.3

New:

- Stick drift fix, on the Decaf tab under Sticks. A worn stick that doesn't come back to the middle when you let go (Quest controllers are known for it) gets checked in about half a minute: leave the sticks alone, roll them round the edge, then flick each one and let it spring back. UTMTFTM works out where each stick really rests, how far off it lands each time, and how far it still reaches, and from then on the game sees the middle when you let go while a full push still goes all the way. With your thumb off the stick it keeps learning where it rests, and the odd one-off spike from a worn stick is ignored. It's saved per controller, works in every game and in SteamVR's menus, and changes nothing until you run the check. A stick that rests and lands in the middle is left alone, so a stick that rests there but flicks fast at certain spots isn't fully caught yet. I'm working on that for 0.6.4. It's in the Windows version only: the Steam Frame's sticks use magnets and don't wear like this.
- On Windows, UTMTFTM is now purple instead of yellow: its pages, its icon, and the hand you're placing while you hold it. The Steam Frame version stays yellow. If you have both and stream from your PC to a Frame, you can tell at a glance which one you're in. I tried that setup with both running: while the Frame streams, its own copy doesn't move your hands, so use the purple one there. One thing I haven't sorted yet: streaming from a Frame over Steam Link, the dashboard bar still showed a yellow hand for it.

Fixed:

- On Windows, SteamVR's dashboard showed a question mark where UTMTFTM's hand should be. Thanks to [MMeNDtal](https://github.com/MMeNDtal) for spotting it.

## 0.6.2

The Steam Frame version came out first, on 16 November, and the Windows beta the same evening, once I'd tried it on my PC: a Quest 3 over Virtual Desktop, in Half-Life: Alyx.

Fixed:

- On Windows, 0.6.1's Update button downloaded the new version and ran its installer out of sight, and every check for a new version started a hidden copy of curl. That's how a Trojan downloader behaves, and [MMeNDtal](https://github.com/MMeNDtal) got a Trojan warning on 0.6.1. UTMTFTM now only asks GitHub which version is newest, through Windows' own web library, without starting any other program. The Update page hands the download to your web browser and you open the installer yourself, as you did the first time. The installer now updates in place when SteamVR is open, so you don't have to quit it. Nothing changes on the Frame.
- On a Steam Frame, UTMTFTM starts as the headset boots, before its Wi-Fi is back, so its first look for a new version failed and the next one was six hours later. A look that fails now tries again a minute later, then after 2, 5, 15 and every 30 minutes until it gets through.

## 0.6.1

Mostly fixes, from [MMeNDtal](https://github.com/MMeNDtal)'s testing of 0.6.0 on PC VR ([issue #2](https://github.com/RxVreality/UTMTFTM/issues/2)). Thank you.

Fixed:

- Placing a hand while streaming to the headset, like with Virtual Desktop, the hand you were dragging trailed behind your other hand. Streaming adds a delay that SteamVR makes up for by predicting where your hands will be, and placing now uses those same predicted positions, so the two stay together.
- With a large distance limit, the bubble around your hand hid the instructions. They now sit above the bubble.
- On Windows, in a heavy game like Pavlov, the whole menu lagged, and after placing a hand it could stay stuck to the other one for a second or two after you let go. UTMTFTM now asks Windows for a little more priority, and stops waiting on the graphics card when it sends its pictures to SteamVR. Processor use is about the same as before: under 8% of one core with the menu open, and next to nothing with it shut. I never saw this on my Frame.
- On the Steam Frame's pictures, the lines for D-pad left and D-pad right pointed at each other's arm.
- On the advanced Bindings page, the **Guided** button sat on top of the last controller, Focus 3. The controller names now make room for it, and if a SteamVR ever lists more controllers than fit, the rest go behind a **More** button.
- Setting one way of a stick to **Nothing** said it worked and didn't. A game that reads the stick as a stick can't have one way taken out by its bindings, so the add-on now holds that way at the middle while you play. The dashboard still gets the whole stick.
- After making a macro with the guided steps, a macro recorded on the advanced Macros page sent you to the Combos page instead of back to choose its button.
- On the Decaf tab it looked like only one hand was being steadied. That's on purpose: the hand pointing at the menu isn't, so the laser stays sharp. Its side of the page now says so.

Still the same: a few changes only reach a game the next time it starts, like giving a button a job no button had when the game started. Making those live too would mean going through a part of SteamVR that's locked on purpose, behind a password SteamVR only gives its own screens, so for now the page keeps saying when a restart is needed. [The README](README.md#why-some-changes-still-need-a-game-restart) explains why.

The Windows version is now called a beta: in the installer, in Windows' list of apps and at the top of every page. It has more to deal with than the Frame version, which runs natively on the headset, and I've used it less. [The README](README.md#windows-beta) says more.

**Strength** on the Decaf tab, also MMeNDtal's idea: a slider that makes the step you picked lighter or heavier, from 25% to 150%. If Tuned pushes back on small aiming corrections, try 50%. In the tests, slow moves trail half as far behind there and most of the shake still goes.

Some games give your hands weight of their own, or smooth your aim themselves, and Decaf adds to that. There's now a list of these games, and the bottom of the Decaf page says when you're in one. Where developer notes, reviews or my own play say a game weights your hands, Decaf starts at 50% strength there until you set your own. Where only players say a game may, the note says "may" in yellow and nothing changes by itself. Corrections to the list are welcome.

UTMTFTM now checks GitHub for a newer version, at start and every six hours, and the bottom of the page shows an **Update** button when there is one. It installs while you play, without closing SteamVR, and the new version starts with SteamVR next time. This version you'll install by hand, the way you did before.

The add-on changed, so it needs one SteamVR restart after installing.

## 0.6.0

The Bindings and Combos tabs now start with a simple mode that asks one thing at a time, on a picture of your own controllers. On Bindings every button flashes: tap the one you want to change, then tap the job you'd like it to have on another button, and the two swap. Combos asks whether you want a combo or a macro and takes you through either, and a macro plays back on the controller, numbered, before you keep it. **Advanced**, at the top right, opens the full pages from before.

Lots of games tie a job to a hand. Titan Isles only jumps from the right A, and a binding file can't move that to the left hand, so a swap made this way is done by the add-on, for that game, every time it runs. Rewiring in the simple mode is saved for the game you're in. Before, rewiring for one game could carry over to another on the same controller.

Most changes should now work without restarting the game, including swaps, stick directions and combos. The add-on compares the bindings the game started with against the ones it would start with now, and makes up the difference until the next launch. A job that wasn't on any button when the game started still waits for the next launch, and the page says when that's the case. I've tried swaps and stick directions this way on my Frame, but not another controller's layout or a combo with a stick push.

Decaffeinate is new in this version, on its own **Decaf** tab, from an idea of [MMeNDtal](https://github.com/MMeNDtal)'s. It takes the little shakes out of your hands while you hold them still, which is mostly what you notice aiming at something far away, and it should let go the moment you move. There are four steps, Off, Tuned, Strong and Maximum, set for one game or for all of them, and it changes with no game restart. It's off until you turn it on. If a game has its own smoothing or steadying option, try one at a time, because two at once can feel late. I've only had a quick try of Maximum in Pavlov Shack and Titan Isles on my Frame. It felt good, but I haven't tried the other steps in a game, so I'd really like to hear how it feels for you.

Stick directions on the Bindings tab, which [MMeNDtal](https://github.com/MMeNDtal) asked for. Under **Advanced**, tap one of your controls and pick "Or one part" underneath: one way of pushing the stick, its press, or its touch, then tap what that should do. Tap a stick on the other controller and it asks which part of it, so a button can push a stick one way. If a game wants the stick pushed forward to jump, your Y can do it instead. Pushing a stick one way can press a button too, and the stick still moves as before. Directions read as North, East, South and West, or as Y+, Y-, X+ and X-, and the Names switch changes it. Combos can push a stick one way too.

A button's press and its touch can do different things now, or one of them nothing. Things that can't work in the game you're in, like a stick push onto a stick the game reads as a stick, are refused, and the page says why.

Fixed: a game that binds X or Y on a Quest's right hand, which has no X or Y, lost those on the Frame's layout. Budget Cuts 2 does this, and the Frame's right X lost Inventory. SteamVR keeps them on your buttons of the same name, and now so does this.

I've tried this version on my Frame. I haven't tried it on PC VR yet. The add-on changed, so it needs one SteamVR restart after installing.

## 0.5.0

Macros, under Advanced on the Combos tab: one button plays back a sequence you record yourself, the way a Logitech mouse macro does. Tap Record new, close the dashboard, do it, then pick the button. Each press is one tile, which you can move around or delete, and it works with no game restart. It plays at the pace you did it unless you pick Quick. There's an Interview switch that asks one question at a time instead, and a Capacitive touches switch for when resting a thumb should count too. [MMeNDtal](https://github.com/MMeNDtal) co-authored the Combos tab, both combos and macros, and asked for macros in the first place.

Recording happens with the dashboard shut, with a sign in front of you that counts down and says what it's heard, and the dashboard opens again when it's done. Streaming a Frame from a PC over Steam Link, the headset runs the dashboard and the PC hears none of your buttons while it's open, so that's the only way it can work there. It works that way on the headset too, because recording in the game is easier.

Rewiring a button now works straight away in the game you're playing, when it only means sending one button's press as another's. So does a new combo, when what it sets off is already on a button. Anything else, like switching to another controller's layout, still waits for the next launch, and the page says which you got. I haven't tried this in a game yet.

Fixed: tapping something on the page often showed nothing until the laser moved or you tapped again, and pointing at a button could light up the one you'd been on before.

The driver add-on has to be there from the moment SteamVR starts to hear your buttons, so this version needs one SteamVR restart after installing.

## 0.4.0

A Combos tab: pick controls on a picture of your controllers, tap once for touch or twice for press, then pick what they set off in the game you're in. It's what SteamVR's own binding screen makes, without the binding screen. Touching doesn't press, so a combo of touches won't set off what's already on those buttons. New combos start working the next time the game launches. This is the newest part and it hasn't had much testing, so please tell me how it goes.

Fine adjust on the Hands tab: arrows either side of each number, for when a hand's nearly right and you'd like it 1 degree to the left. They go 1 mm and 1 degree a tap, or 1 cm and 5 degrees. The hand you aren't pointing with moves in the game as you tap, with the dashboard still open. It's new and hasn't had much use yet.

Yaw and roll now read positive to the right, so all six numbers go the way their names say. Saved offsets don't change, only how they read.

On the Bindings tab, pointing at a button now lights up the one that does the same thing on the other controller, in games that name their buttons. In No Man's Sky, Jump on your Frame's A used to light up the Quest's A, and now it lights up the Quest's B.

The Bindings tab now says what buttons do in 47 games that don't tell SteamVR, like Pavlov, Forefront and Titan Isles. I looked them up, from the game's own files where I could and otherwise from developers' guides and reviews, and the top of the page says which. A label only moves to another controller if the game's own bindings prove it's the same action, so you'll see some blanks on purpose. The Combos tab uses the same words. I've checked Pavlov and Titan Isles in the game on my Frame, and the rest haven't been confirmed in a headset.

## 0.3.0

A Bindings tab: your controllers under any other one you pick, with where each button is and what it does in the game you're in. You can put a game on another controller's layout, rewire single buttons, and set either as the default for all games. It reads and writes SteamVR's own binding files, and changes apply the next time the game launches.

Changes on the Steam Frame:

- The hand on the page looks like the one on Windows now, with a smooth skin around SteamVR's own bones. It used to come out mangled.

Fixed in the fallback for games the add-on can't reach:

- It was spelling SteamVR's setting wrong for SteamVR Input games.
- On a Frame it wrote and read file paths with a slash too many or too few.

## 0.2.0

Runs on the Steam Frame itself now, for games running on the headset, as well as on Windows.

Changes on both:

- Offsets only apply in games. They used to also apply in other SteamVR scenes, like SteamVR Home, and on a Frame that would have included Steam Link.
- If the add-on is running but can't see your controllers, the page says "Applies next launch" instead of wrongly saying "Live in game".

## 0.1.0

First public version. Windows only.
