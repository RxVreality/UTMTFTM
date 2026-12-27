// UTMTFTM UI: pure drawing (cairo), no VR calls, so every screen can be rendered and checked offline.
#pragma once
#include <cairo.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "ghost3d.h"
#include "xform.h"

namespace fh {

struct Canvas {
  int w, h;
  cairo_surface_t* s;
  cairo_t* c;
  std::vector<uint8_t> rgba;
  Canvas(int W, int H);
  ~Canvas();
  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;
  void clear();
  const std::vector<uint8_t>& toRGBA();  // straight-alpha RGBA for SetOverlayRaw
  bool savePNG(const std::string& path);
};

// Test hook (see fitcheck.h): turn on, draw and save pictures, then ask how many words didn't fit their borders.
void fitCheckOn(bool on, bool fatal = true);
int fitViolations();
int fitPictures();

// The one colour that means "do this". Hi-vis yellow on the Steam Frame, electric purple (#bf00ff, with white on it) on
// Windows, so the two copies can't be mixed up when a Frame streams from a PC (16 November). Each build starts with its
// own; the tests set it to picture either.
enum class Accent { Yellow, Purple };
void setAccent(Accent a);
Accent accent();
void accentRGB(float rgb[3]);  // the fill colour, for SteamVR's tint on the held ghost

// enabled=false: drawn greyed; tapping it explains why instead of doing nothing.
struct Button { double x, y, w, h; std::string id; bool enabled = true; };
const Button* hitButton(const std::vector<Button>& b, double x, double y);
const Button* findButton(const std::vector<Button>& b, const std::string& id);
// Where along a slider's bar x falls, from lo to hi in whole steps. Off either end is the end.
int sliderValue(const Button& bar, double x, int lo, int hi, int step);

// ---------------------------------------------------------------- dashboard
enum class Badge { None, GameCustom, GlobalDefault, AllGamesDefault };
enum class LiveState { NoGame, Live, NextLaunch };

struct HandCard {
  Offset applied;        // what the game is using right now
  Badge badge = Badge::None;
  bool ghostMatched = false;
};

struct DashModel {
  std::string game;           // "" = no game running
  LiveState live = LiveState::NoGame;
  HandCard cards[2];
  Offset ghostBase[2];        // for the previews
  bool saveForGame = true;    // "Save for: This game" vs "All games"
  bool gameHasCustom = false;
  bool needsMatch = false;    // ghost not matched to a game hand yet
  int maxCm = 15;
  std::string status;         // one line; empty -> contextual hint
  bool statusWarn = false;
  bool statusGood = false;    // a confirmation (green check) rather than plain info
  bool armed = false;         // waiting for the dashboard to close
  bool fine = false;          // fine adjust: arrows either side of each number
  bool fineBig = false;       // and they go 1 cm and 5 degrees a tap, rather than 1 mm and 1 degree
  std::string hint;           // what's under the laser would do, when it isn't obvious

  // press feedback (static states, no animation): button under the laser / button held down
  std::string hover, down;
};

// The pages share the dashboard panel. This says which one's showing.
enum class DashPage { Hands, Bindings, Combos, Recorded, Decaf, Update, Drift, Lie, Settings, Quit };

// The Windows version is a beta, the Frame's isn't: the Windows build is still a work in progress next to the native
// ARM64 Linux one that goes on the Steam Frame. Every page's header then has a BETA tag after the
// name, rather than a line under the name. On by itself on Windows; tests switch it.
extern bool g_betaTag;
// This build's version, "0.6.9", in a small box after the name on every page's header. Tests change it.
extern std::string g_versionTag;

// ---------------------------------------------------------------- a newer version (src/update.h)
// Every page's header says when there's one, and tapping it ("update_open") opens the Update page (14 November).
struct UpdateNote {
  enum Kind { None, Ready, Needed, Busy, Installed } kind = None;
  std::string version;  // the new one, "0.6.2"
};
void setUpdateNote(const UpdateNote& n);  // every page shows it from its next draw
std::string updateNoteKey();              // goes in each page's redraw key

// Whether SteamVR opens UTMTFTM each time it starts. SteamVR keeps this itself (it's the same switch as Startup Overlay
// Apps in its own settings), so it's asked rather than saved here. Unknown: SteamVR doesn't have UTMTFTM on its list, like
// a copy run straight from a build folder.
enum class AutoStart { Unknown, On, Off };

struct UpdateModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  std::string current, latest;  // "0.6.1", "0.6.2"
  std::string summary;          // the release notes' first paragraph
  bool needed = false;          // the release says this version may not work properly any more
  std::string why;              // and why, in its words
  // Opened: Windows only. UTMTFTM handed the download to your web browser, and you open the installer yourself.
  enum Step { Ready, Downloading, Installing, Installed, Opened } step = Ready;
  std::string error;            // the last try failed, in words
  // On Windows UTMTFTM only asks GitHub what's newest. Getting it is your web browser's job, and you open the installer
  // yourself, as the first time (15 November): a program that fetches an installer and runs it out of sight is what
  // antivirus programs warn about, and MMeNDtal got a Trojan warning on 0.6.1. The Frame still updates itself.
  bool windows = true;
  AutoStart autoStart = AutoStart::On;  // off: the new version is opened by hand after SteamVR restarts, like this one
  std::string hover, down;
};
std::string updateKey(const UpdateModel& m);
void drawUpdate(Canvas& cv, const UpdateModel& m, std::vector<Button>& buttons);

// Settings: what applies everywhere, behind the gear in the header: the UI volume (off by default), and
// Restart and Close for UTMTFTM itself.
struct SettingsModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  int uiVolume = 0;  // 0 Off to 100 percent
  AutoStart autoStart = AutoStart::On;
  bool frame = false;  // as in QuitModel: how it's opened by hand
  std::string status;
  bool statusGood = false;
  std::string hover, down;
};
std::string settingsKey(const SettingsModel& m);
void drawSettings(Canvas& cv, const SettingsModel& m, std::vector<Button>& buttons);

// Close asks here once, from any page's header or from Settings, with Restart beside it. It says what stops while it's
// closed and how to open it again. It used to be the header's own button growing into "Tap again to close", which pushed
// the gear on top of the Lie down tab.
struct QuitModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  bool frame = false;  // the Steam Frame's own copy: it's in the dashboard's + menu there, and in the Start menu on Windows
  AutoStart autoStart = AutoStart::On;
  std::string status;  // a restart that couldn't start, in words
  std::string hover, down;
};
std::string quitKey(const QuitModel& m);
void drawQuit(Canvas& cv, const QuitModel& m, std::vector<Button>& buttons);

// A fine adjust arrow: "nudge_<hand>_<axis>_<p or m>". axis as in nudged(), in placement.h.
bool parseNudge(const std::string& id, int& hand, int& axis, int& dir);
// What it would do, in words, for the line along the bottom of the page. Empty for anything else.
std::string nudgeHint(const std::string& id, bool big);

// Dashboard press feedback as plain state, testable without VR. Static states only (the user
// doesn't want motion in a settings UI): highlighted under the laser, pushed in while held.
// What a tap DID is shown by the screen itself (values, selected chip, greyed Reset) plus one
// confirmation line; tapping a greyed button explains why it's greyed.
struct DashFx {
  std::string hover, down;
  void move(const std::string& id) { hover = id; }
  void leave() { hover.clear(); down.clear(); }
  void press(const std::string& id) { down = id; }
  void release() { down.clear(); }
  void apply(DashModel& m) const { m.hover = hover; m.down = down; }
};

// Stable text form of everything the dashboard shows: redraw whenever it changes.
std::string dashKey(const DashModel& m);
void drawDashboard(Canvas& cv, const DashModel& m, std::vector<Button>& buttons);

// ---------------------------------------------------------------- bindings page
// A controller drawn once and kept: the image, and how to find a point on it.
class ControllerPicture {
 public:
  struct Spot { double x, y; bool behind; };
  ControllerPicture(std::shared_ptr<cairo_surface_t> image, std::vector<float> nearest, std::map<std::string, Spot> spots, int sizePx, V3 centre, V3 x, V3 y, V3 n, V3 eye, float span);
  cairo_surface_t* image() const { return image_.get(); }
  int size() const { return size_; }
  // Where a point on the controller lands, as 0..1 of the picture, and whether the body's in front of it from here.
  void place(V3 p, double& x, double& y, bool& behind) const;
  // Where a part is on the picture: the middle of as much of it as shows.
  const Spot* spot(const std::string& part) const;

 private:
  std::shared_ptr<cairo_surface_t> image_;
  std::vector<float> nearest_;  // how far away the nearest surface is at each pixel. 0: nothing there
  std::map<std::string, Spot> spots_;
  int size_;
  V3 c_, x_, y_, n_, eye_;
  float span_;
};
ControllerPicture bakeController(const Mesh& mesh, const std::vector<ModelPart>& parts, bool left, int sizePx);

struct BindRow {
  std::string id;       // "y:left/input/a", "t:right/input/b"
  std::string name;     // "A"
  std::string action;   // what it does, "" = its own name says it all
  bool unused = false;  // a game's binding is showing, and this button isn't on it
  double x = -1, y = -1;  // where it sits on the picture, 0..1. Negative: nowhere known
  bool behind = false;    // it's round the back from this angle, so the mark is drawn hollow
  int mark = 0;           // part of a combo: 1 touch, 2 press, or pushed one way
  std::string markText;   // what it says while marked, when that isn't "Press" or "Touch" and its name: "Thumbstick North"
};
struct BindSide {
  std::string title, note;
  const ControllerPicture* pic[2] = {nullptr, nullptr};
  std::vector<BindRow> rows[2];
};
struct BindModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  bool hasGame = false;
  bool canGuide = false;  // there's a walkthrough to go back to
  std::vector<std::string> refs;  // every controller there is to compare with
  std::string ref;
  std::string controls;  // which of the game's sets of controls is showing, when it has several
  BindSide theirs, yours;
  std::string layoutName;       // "Quest layout"
  bool layoutOn = false;        // this game's on it
  bool layoutOther = false;     // on another controller's layout
  bool layoutOk = false;        // there's something to translate
  bool saveForGame = true;
  bool wiringChanged = false;
  std::string armed, armedName;  // the button of yours being rewired
  std::string prompt;            // what to do next while rewiring
  bool picking = false;          // choosing which part of their control, where Nothing doesn't apply
  std::string target;            // "t:right/input/joystick", their control that was tapped, while picking
  // Under the prompt: one part of a control to pick, like one way of pushing a stick. Empty when there's no choice.
  struct Chip { std::string id, text; bool on = false; };
  std::string chipsLabel;
  std::vector<Chip> chips;
  bool directions = false;  // some of them are stick directions, so the switch for how they're named shows
  bool stickAxes = false;   // Y+ Y- X+ X-, not North East South West
  std::set<std::string> lit;    // rows lit up because the laser is on them or their match
  std::string status;
  bool statusWarn = false, statusGood = false;
  std::string hover, down;
};
std::string bindKey(const BindModel& m);
void drawBindings(Canvas& cv, const BindModel& m, std::vector<Button>& buttons);

// ---------------------------------------------------------------- combos page
struct ComboEntry { std::string inputs, action; };
struct ComboChoice { std::string id, name, where; };
struct ComboIdea { std::string id, name; };
struct ComboModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  int step = 0;          // 0 what's saved, 1 what you do, 2 what it does
  bool canMake = false;  // there's a game, and bindings for it to add to
  bool canGuide = false;  // there's a walkthrough to go back to
  std::string why;       // why not, when it can't
  BindSide yours;
  std::vector<ComboEntry> saved;
  std::vector<ComboIdea> ideas;
  std::string picked;    // "Touch A + Touch B"
  std::string note;      // anything worth knowing about what's picked
  // Under what's picked: the parts of the stick last tapped, touch, press and each way of pushing it. Empty otherwise.
  std::string chipsLabel;  // "Right Thumbstick"
  std::vector<BindModel::Chip> chips;
  bool stickAxes = false;  // Y+ Y- X+ X-, not North East South West
  std::string controls;  // which of the game's sets of controls the list is from, when it has several
  std::vector<ComboChoice> choices;  // this page of them
  int pageNo = 0, pages = 1;
  std::string status;
  bool statusWarn = false, statusGood = false;
  std::string hover, down;
};
std::string comboKey(const ComboModel& m);
void drawCombos(Canvas& cv, const ComboModel& m, std::vector<Button>& buttons);

// ---------------------------------------------------------------- macros page
// One step of a sequence, as a tile: which control, and whether it went down or came back up. Going by G HUB, which shows
// its steps as a strip with a little arrow on each.
struct RecordedTile {
  std::string id, name, hand;  // "macro_tile_2", "Trigger", "R"
  int kind = 0;                // macro::Kind, for the first of its steps
  int x = 0, y = 0;            // a stick's direction
  bool both = false;           // a press and its let-go, with nothing between them
};
struct RecordedRow {
  std::string name, plays;     // "Reload", "Press B to play"
  std::vector<RecordedTile> tiles;
};
constexpr int kRecordedTilesPerPage = 24;  // two rows of them, which is all the room the page has before its options start
constexpr int kRecordedQuestions = 6;
struct RecordedModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  int step = 0;          // 0 what's saved, 1 get ready, 2 recording, 3 checking the steps, 4 choosing the button, 5 the interview
  int ask = 0;           // which question the interview is on
  bool interview = false;    // this one's being made by interview
  bool interviewOn = false;  // the Interview option
  bool touchesOn = false;    // the Capacitive touches option
  std::string feeling;       // what it can feel right now, while listening
  int tileFirst = 0;         // the first tile showing, when there are more than fit
  bool canRecord = false;
  std::string why;       // why not, when it can't
  std::vector<RecordedRow> saved;
  int countdown = 0;
  bool waitShut = false;  // Steam Link: it can only hear your buttons with the dashboard shut, so it's waiting for that
  std::vector<RecordedTile> tiles;
  int selected = -1;
  std::string name;
  std::string plays;     // "Right B", empty until there is one
  std::string note;      // what it takes over from
  bool noteWarn = false; // and that's a warning, so it's red
  int sharing = 0;       // dafaithz81, 0.6.7 (#7): other macros already on that button, which this one would play alongside
  bool onTouch = false, repeat = false, asRecorded = false, withTouches = false, hasBareTouches = false;
  int touches = 0;       // the Capacitive touches row: 0 not there, 1 none in this take, 2 a choice, 3 it's only touches
  std::string status;
  bool statusWarn = false, statusGood = false;
  std::string hover, down;
};
std::string recordedKey(const RecordedModel& m);
void drawRecorded(Canvas& cv, const RecordedModel& m, std::vector<Button>& buttons);
void setRecordedAskDraft(bool on);  // the unused layout (bindings.h, g_stackAskDraft): Play both and Replace in place of Save

// ---------------------------------------------------------------- Decaffeinate page
// Smoothing the shake out of a held-still hand (decaf.h): four steps, and how much each hand shakes, live.
constexpr int kDecafSteps = 4;
constexpr int kDecafMinPct = 25, kDecafMaxPct = 150;  // the strength slider's ends: decaf::kMinPct and kMaxPct
const char* decafName(int level);  // "Off", "Tuned", "Strong", "Maximum"
struct DecafHand {
  bool measured = false;
  float raw = 0, out = 0;  // degrees of shake while held still, as tracked and after
};
struct DecafModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  int level = 0;
  bool saveForGame = true;
  bool gameHasOwn = false;  // this game has a step of its own, not the all-games one
  bool ready = true;        // the driver that's loaded can smooth. If not, SteamVR needs a restart
  DecafHand hands[2];
  int pointHand = -1;       // the hand pointing at the dashboard, which is left as tracked so the laser stays sharp. -1: neither
  int strength = 100;       // how much of the step, 25 to 150 percent: the slider (MMeNDtal's fine tune idea, my slider)
  // This game weights your hands, or smooths aim, itself (input/hand_weights.json), in words. Empty: not that we know of.
  std::string weightNote;
  bool weightMaybe = false;  // only players say so: a yellow lamp, and it says "may"
  bool sticksSwitch = false; // the Hands / Sticks switch to the stick drift page. Not on a Frame, whose sticks don't drift
  std::string status;
  bool statusWarn = false, statusGood = false;
  std::string hover, down;
};
std::string decafKey(const DecafModel& m);
void drawDecaf(Canvas& cv, const DecafModel& m, std::vector<Button>& buttons);

// ---------------------------------------------------------------- lying-down page
// Turn the whole game so lying on your back plays like sitting or standing up (liedown.h). Its own tab, and the full page
// with the picture: my pick of two drafts, 29 November (the other was Quest's one row with a switch).
// lie::State, for the page. RoomView: turned, and held upright while room view shows (lie::Send). FrameDash: turned, and
// held upright by the driver while a Steam Frame's dashboard is open over Steam Link (vrlinkdash.h).
enum class LieShow { Off, WaitUpright, WaitLying, On, StandAside, NeedsRestart, NoHead, RoomView, FrameDash };
struct LieModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  bool on = false;          // the switch
  LieShow show = LieShow::Off;
  bool standing = true;     // your height in the game: standing or sitting
  int eyeCm = 160;          // that one's eye height
  bool facePending = false; // Face forward was tapped: it happens when the dashboard shuts
  bool frame = false;       // the Steam Frame's own copy: "hold the Steam button" is what recenters there
  std::string status;
  bool statusWarn = false, statusGood = false;
  std::string hover, down;
};
std::string lieKey(const LieModel& m);
void drawLie(Canvas& cv, const LieModel& m, std::vector<Button>& buttons);

// ---------------------------------------------------------------- stick drift page
// A worn stick that doesn't come back to the middle when you let go (14 November). The page checks each stick in three
// steps, then the driver hides the drift from the game in the button hook. It's in the Decaf tab, behind a Hands / Sticks
// switch: my pick of two drafts (the other was a tab of its own).
struct DriftDot { float x, y; };  // a stick position, -1..1, y up
struct DriftStick {
  bool present = true;            // this hand's controller has a stick
  bool checked = false;           // it's been through the check
  bool drifts = false;            // and the check found drift
  bool hasTouch = true;           // the controller feels a thumb on the stick
  bool touched = false;           // and there's one on it now
  DriftDot raw{0, 0};             // where the controller says it is now
  DriftDot out{0, 0};             // what the game gets
  DriftDot rest{0, 0};            // where it rests, as measured
  float dead = 0;                 // how far round that reads as the middle. 0: none drawn
  std::vector<DriftDot> trail;    // where it's been lately, faint
  std::vector<DriftDot> landed;   // where it came to rest after each let-go
  std::vector<DriftDot> flickAt;  // where the check saw it jump and come straight back (0.6.4), as reported
  std::vector<float> reach;       // while rolling round the edge: how far it got in each of 32 directions. 0: not yet
  float progress = -1;            // this step, 0..1. Negative: no bar
  int countdown = 0;              // step 1: this stick's seconds still to go
  std::string verdict;            // "Drifts up and to the left"
  std::vector<std::string> lines; // what the check found, a line each
  bool verdictWarn = false;
};
struct DriftModel {
  std::string game;
  LiveState live = LiveState::NoGame;
  int step = 0;          // 0 the page, 1 leave them alone, 2 roll round the edge, 3 flick and let go, 4 what it found
  int countdown = 0;     // step 1's seconds left
  bool fixOn = false;    // the Off / On switch, once there's been a check
  bool flickMarks = false;  // draw where each stick jumps on its picture (draft B, 0.6.4), not only say so
  bool explainJumps = false;  // say along the bottom that the ring shows every jump and the solid dot is what games get (draft, 20 Nov)
  bool ready = true;     // the driver that's loaded can do it. If not, SteamVR needs a restart
  DriftStick sticks[2];
  std::string status;
  bool statusWarn = false, statusGood = false;
  std::string hover, down;
};
std::string driftKey(const DriftModel& m);
void drawDrift(Canvas& cv, const DriftModel& m, std::vector<Button>& buttons);

// ---------------------------------------------------------------- guided walkthroughs
// The Bindings and Combos tabs open on these: one question a step, on a big picture of your own controllers, and only what
// that step needs (13 November). The full pages are behind Advanced.
enum class GuideLook { Plain, Pulse, Armed, Tag, TagPulse, Changed, Faded, Held, Touched };
struct GuideRow {
  std::string id, name, job;  // "g:right/input/a", "A", "Jump". job empty: the name alone
  GuideLook look = GuideLook::Plain;
  std::string badge;          // a macro's step numbers, on the controller by the button: "2 3"
  double x = -1, y = -1;      // where it sits on the picture, 0..1. Negative: nowhere known
  bool behind = false;
};
struct GuideButton { std::string id, text; bool primary = false; bool enabled = true; };
struct GuideChoice { std::string id, name, where; };
struct GuideModel {
  DashPage tab = DashPage::Bindings;
  std::string game;
  LiveState live = LiveState::NoGame;
  std::string title, sub, step;  // step: "Step 1 of 3"
  bool subWarn = false;          // the line under the title is a warning, so it's red
  bool pictures = true;          // your controllers. False: whatever else this step shows takes the room
  const ControllerPicture* pic[2] = {nullptr, nullptr};
  std::vector<GuideRow> rows[2];
  std::vector<GuideChoice> cards;    // a few big choices, each with a line under it
  std::vector<GuideChoice> choices;  // a list to pick from, a page at a time
  int pageNo = 0, pages = 1;
  std::vector<RecordedTile> tiles;   // a macro's steps
  int playing = -1;                  // the one lit up as it plays back
  std::string chipsLabel;            // the parts of the control last tapped, under the picture
  std::vector<BindModel::Chip> chips;
  bool stickAxes = false;
  std::string bar;                   // what's picked so far, on a yellow bar. Empty: no bar
  std::vector<GuideButton> buttons;  // along the bottom, the first on the right
  std::string foot;                  // the line along the bottom
  bool footLive = false;             // and it says it works in the game now
  double phase = 0;                  // how far through its flash everything flashing is, 0..1
  bool advanced = true;              // the way to the full page
  std::string status;
  bool statusWarn = false, statusGood = false;
  std::string hover, down;
};
std::string guideKey(const GuideModel& m);
void drawGuide(Canvas& cv, const GuideModel& m, std::vector<Button>& buttons);

// ---------------------------------------------------------------- in-headset instruction panel
struct PanelModel {
  std::string header;     // "LEFT HAND" / "MATCH GHOST · LEFT HAND"
  std::string progress;   // "1 / 2" or ""
  std::string chip;       // controller input to use now: "GRIP", "TRIGGER" or ""
  std::string text;       // the one instruction
  std::string status;     // offset readout / warning
  bool warn = false;
  bool note = false;      // the status line is a heads-up: bold, in the accent colour
  bool match = false;     // match-ghost mode (different accent)
  std::vector<std::pair<std::string, std::string>> keys;  // footer: {"A / X", "No offset"}, ...
};
// Shown before the first grab while a game runs: some games stay paused in their own menu after SteamVR's shuts.
inline constexpr const char* kPauseNote = "Hands not visible? Unpause the game first.";
std::string panelKey(const PanelModel& m);
void drawPanel(Canvas& cv, const PanelModel& m);
void drawMessage(Canvas& cv, const std::string& title, const std::string& sub, bool good);

void drawIcon(Canvas& cv);
void drawIcon(Canvas& cv, Accent a);  // in that colour, whichever this build uses

// Human wording for an offset: "3.2 cm forward, 1.0 cm up, turned 12°" / "No offset".
std::string friendlyOffset(const Offset& o);

// Which controller the preview shows on each hand: its mesh in the device's own frame, and where the grip sits on it.
void setControllerModel(bool left, const Mesh& inDeviceFrame, const M& gripFromRaw);

// 3D preview of a hand at an offset next to its controller, composited into the canvas.
void drawHandPreview(Canvas& cv, double x, double y, double size, bool left, const Offset& applied,
                     const Offset& ghostBase, double r, double g, double b);

}  // namespace fh
