// The bindings page: what SteamVR knows about each controller, what a game has bound on each one, and how to translate
// one controller's bindings onto another. No VR calls, so all of it runs in the tests. main.cpp hands it the settings
// calls and the loaded models.
//
// Everything comes from files SteamVR already keeps:
//   <steamvr>/drivers/*/resources/input/*_profile.json    a controller's buttons
//   <steamvr>/drivers/*/resources/input/*_remapping.json  how SteamVR itself translates between controllers
//   <config>/openxr/<app>_<controller>_<n>_binding.json   what an OpenXR game asked for, written at each launch
//   <steam>/config/steamapps.vrmanifest                   where a SteamVR Input game keeps its action file
// A layout goes live by pointing SteamVR's per-game CurrentURL setting at a binding file of ours, which the game picks up
// the next time it launches. Switching it mid-game would need SteamVR's web API, and this stays away from that.
#pragma once
#include <json/json.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ghost3d.h"
#include "macro.h"
#include "ui.h"

namespace fh {
namespace bind {

// dafaithz81, 0.6.7 (#7): up to this many macros on one button, all going off on the same press. The driver has always played
// each macro on its own, so it needs nothing new.
constexpr size_t kMacrosPerButton = 4;  // four, so there's room to spare
// False (what ships): saving onto a button that already plays a macro adds it, and they play together.
// True: an unused layout where Save becomes Play both and Replace there. Only the tests switch it, for comparison pictures.
extern bool g_stackAskDraft;

struct Input {
  std::string key;   // "/input/a"
  std::string name;  // "A"
  std::string kind;  // button, trigger, joystick, trackpad, pinch
  std::string side;  // "", left, right
  bool click = false, touch = false, value = false, force = false;
  bool shown = false;  // worth a row on the page. The system button isn't, for instance: it belongs to SteamVR
  bool touchOnly = false;  // a sensor with nothing to press, like the Quest's thumb rest. No use for bindings, but a combo can use it
  int order = 50;
};

struct Profile {
  std::string type;
  std::string dir;  // the folder it's in
  std::vector<Input> inputs;
  std::map<std::string, std::string> mirror;  // right/input/a <-> left/input/dpad_down, as written in the profile
  std::vector<std::string> poses;             // "/pose/raw", ...
  Json::Value defaultBindings;
  // SteamVR's remapping table to this controller, one layout per controller it translates from ("oculus_touch" -> its layout).
  std::map<std::string, Json::Value> layouts;

  const Input* find(const std::string& hand, const std::string& key) const;
  // "left/input/menu" -> the row it belongs to, which isn't always the same name. Empty if there's no such input.
  std::string rowOf(const std::string& path) const;
};

// A controller people would call by name. Quest 2 and Quest 3 are the same controller_type with different models.
struct Headset {
  std::string name;   // "Quest 3"
  std::string type;   // "oculus_touch"
  std::string model[2];  // left, right
};

struct Dirs {
  std::string steamvr, steam, data;
  std::vector<std::string> config;  // SteamVR's config folders, from openvrpaths.vrpath
  std::string guides;               // input/game_labels.json
};

struct Library {
  std::map<std::string, Profile> profiles;
  std::map<std::string, Json::Value> remaps;  // by to_controller_type
  std::vector<Headset> headsets;              // those this SteamVR can draw
  void load(const Dirs& d);
  const Profile* profile(const std::string& type) const;
};

// A game's binding for one kind of controller.
struct Found {
  bool ok = false;
  Json::Value json;
  std::string path;
  std::string category;  // openxr, steamvr_input, legacy
  std::map<std::string, std::string> names;  // action -> what the game calls it, when it says
  std::vector<std::string> onOff;            // the on-or-off actions the game's action file lists, when it has one
};

struct Settings {
  std::function<std::string(const std::string& section, const std::string& key)> get;
  std::function<bool(const std::string& section, const std::string& key, const std::string& value)> set;
  std::function<void(const std::string& section, const std::string& key)> remove;
};

// SteamVR's per-game setting that picks a binding, by category.
std::string currentUrlKey(const std::string& controllerType, const std::string& category);

Found findBinding(const Dirs& d, const Library& lib, const Settings& s, const std::vector<std::string>& appKeys, const std::string& controllerType);

// Which of their inputs each of yours acts as. Keys and values are "left/input/x". A value of "" means nothing.
// Either side can also name one part of a control, after a '#': "left/input/thumbstick#east" is pushing the left stick
// right, "#click" is pressing it in and "#touch" is resting a thumb on it. A part of yours with a job of its own stops
// doing what the rest of that control does. Directions are named the way SteamVR's own d-pad mode names them: north is
// up (Y+), east is right (X+), south is down (Y-), west is left (X-).
using Wiring = std::map<std::string, std::string>;
std::string partOf(const std::string& id);  // "east", or "" for all of it
std::string baseOf(const std::string& id);  // "left/input/thumbstick"
bool isDirection(const std::string& part);

// SteamVR's own translation when it has one, the reverse of the other direction's if not, and same-named inputs after that.
Wiring defaultWiring(const Library& lib, const std::string& theirs, const std::string& yours);

// Their binding, rewritten to run on your controller. It still drives the same actions in the game, and an OpenXR game
// goes on being told it's holding the other controller. hits, if given, counts what each part route put in it, by its
// wiring key: none means the game's binding has nothing that part could set off.
Json::Value translate(const Json::Value& from, const Wiring& wiring, const Profile& theirs, const Profile& yours, std::map<std::string, int>* hits = nullptr);

// What an action is called on the page. passThrough: the name only says which button it came from, as in Unreal's
// "oculustouch_right_a_click", so the game's meaning for it can't be known. hide: it isn't a separate thing to show.
std::string actionLabel(const std::string& output, const std::map<std::string, std::string>& names, bool* passThrough, bool* hide);

// A row for each button on one hand, with what the binding has on it.
struct RowText {
  std::string id, name, action;
  bool bound = false, passThrough = false, unused = false;
  std::vector<std::string> actions;  // what the game calls the things on it, most important first. Empty if it doesn't say
};
// group: only the controls in that group of action sets (see controlGroups). Empty, or one this binding doesn't have: all of it.
std::vector<RowText> rowsOn(const Profile& p, const char* hand, const Found* binding, const std::string& group = "");

// Games split their controls into sets: on foot, in a ship, in the menus. On Foot and its left- and right-handed versions
// count as one group here. They come back in the game's own order if it says, and each has what the game calls it.
struct ControlGroup { std::string id, name; int labelled = 0; };
std::vector<ControlGroup> controlGroups(const Found& binding);

// What a game's buttons do when the game doesn't tell SteamVR: input/game_labels.json, written from researched sources.
// Each entry says which controller its source described. A stick's press is kept apart as "<row>/click", since it's a
// separate action from pushing the stick.
struct GameGuide {
  std::string game;
  std::string from;                 // finishes "What Pavlov does by default, from ...": "the game's own files", "guides and reviews"
  std::vector<std::string> keys;    // SteamVR's names for it, like "steam.app.555160"
  std::vector<std::string> names;   // what it's called, for a copy that isn't on Steam
  std::map<std::string, std::map<std::string, std::string>> on;  // controller type -> "right/input/a" -> "Reload"
  bool overGamesWords = false;  // the game's names are for its developers ("Udon Trigger Axis"), and this says it better
};
std::vector<GameGuide> loadGuides(const std::string& path);
const GameGuide* findGuide(const std::vector<GameGuide>& guides, const std::string& key, const std::string& alt, const std::string& name);

// What each row on this controller does in that game. A controller the guide describes uses its words as they stand. Any
// other gets them only if the game's own bindings prove it's the same action: the action on your button has to be on a
// button of a controller the guide does describe. Games can and do give another controller a different layout, and most
// name their actions per controller, so a button with the same name proves nothing and stays blank.
// translated: SteamVR is running this controller on another's bindings, so the game doesn't know it's this controller and
// whatever a source says about it doesn't apply. Only the actions count then. clickOnly: a stick's press alone.
struct GuideRoute { std::string type; const Found* binding; const Profile* profile; };
std::map<std::string, std::string> guideLabels(const GameGuide& g, const Profile& p, const Found* shown, const std::vector<GuideRoute>& routes, bool translated, bool clickOnly = false);

// Which of a model's parts an input is. The picture's lines end there.
std::vector<std::string> partsFor(const std::string& key);

// A combo: controls held together that do one thing in one game. SteamVR does the work: it goes in the game's binding as a
// chord, the same thing its own binding screen makes, so nothing runs for it at all while you play. A single control goes in
// as an ordinary binding of its touch or press. A stick or pad can also be pushed one way, which SteamVR reads off a d-pad on it.
struct ComboInput { std::string path, state; };  // "right/input/a", and "touch", "click", or "north" "east" "south" "west"
struct Combo {
  std::vector<ComboInput> inputs;
  std::string output;  // "/actions/main/in/Jump"
  std::string label;   // what the page called it when it was picked
};
void addCombos(Json::Value& binding, const std::vector<Combo>& combos, const Profile& yours);

// "Touch A + Press Right Grip + Push left Thumbstick North". A control that's only on one hand doesn't need to say which.
// axes: directions read Y+ Y- X+ X-.
std::string comboText(const std::vector<ComboInput>& inputs, const Profile& yours, bool axes = false);
// "North" or "Y+", for a direction. Anything else comes back as it was.
std::string wayName(const std::string& part, bool axes);

// Everything in a binding a combo could set off: what's on a button now first, in the file's order, then anything else in the
// game's action file. Sticks and half-pulls aren't on or off, so they aren't in it.
struct GameAction {
  std::string output, group, label, where;
  std::string row;  // the button it's on now, if it's on one
  bool nameless = false;  // its name only says which button it came from, so the game's meaning for it can't be known
};
std::vector<GameAction> comboActions(const Found& binding, const Profile& yours);

// What changed between the binding a game launched with and the one it would load now, as parts of your controller doing
// what other parts did at launch. The driver can do that with no restart. Parts are "click", "touch", "value" (how far a
// trigger's pulled), "move" (a whole stick's movement) and "north" "east" "south" "west" (a stick pushed one way). to empty:
// that part does nothing now. allOfIt: false when something changed that no part of the launch binding did, like a job
// the game had on no button, so that waits for the next launch.
struct LiveLink { std::string from, fromPart, to, toPart; float amount = 1; };
std::vector<LiveLink> liveLinks(const Json::Value& launched, const Json::Value& now, bool* allOfIt);

class Page {
 public:
  Page(Dirs dirs, Settings settings) : d_(std::move(dirs)), s_(std::move(settings)) {}

  void load();  // the first time the page opens
  bool loaded() const { return loaded_; }

  void setYours(const std::string& controllerType, const std::string& modelLeft, const std::string& modelRight);
  // key: SteamVR's name for the running game, alt: any other name it might be filed under. Both empty for no game.
  void setGame(const std::string& key, const std::string& alt, const std::string& name);
  void gameStarted();  // puts this game on the layout it should be on, so it's right the next time it launches
  void restoreAll();   // being removed: every game goes back to the binding it had

  std::vector<std::string> modelsWanted() const;
  void give(const std::string& model, const Mesh& mesh, const std::vector<ModelPart>& parts);

  BindModel model(const std::string& hover, const std::string& down);
  void click(const std::string& id);
  void clickGreyed(const std::string& id);

  ComboModel comboModel(const std::string& hover, const std::string& down);
  void comboClick(const std::string& id);
  void comboClickGreyed(const std::string& id);

  // Macros. The driver does the playing, and main.cpp carries things between the two.
  RecordedModel recordedModel(const std::string& hover, const std::string& down);
  void recordedClick(const std::string& id);
  void recordedClickGreyed(const std::string& id);
  bool recordedListening() const;  // what the controllers report is wanted, and the dashboard shouldn't get it
  void recordedReport(const macro::Raw& r);
  void recordedTick(uint32_t clockMs, uint32_t driverMs);
  // Steam Link runs the dashboard from the headset, and while it's open the PC hears nothing from the buttons. Then recording
  // and choosing the button happen with the dashboard shut, with a small sign in front of you instead.
  void setRecordShut(bool shut) { recShutMode_ = shut; }
  bool recordShut() const { return recShutMode_; }
  void recordedDashboard(bool up);           // every tick: whether the dashboard's showing
  bool recordedSign(PanelModel& p) const;    // the sign to float in front of you now, with the dashboard shut. False: none
  // A take or a choice just finished with the dashboard shut: open it again (once). What to say meanwhile, too.
  bool recordedReopen(std::string* title = nullptr, std::string* sub = nullptr);
  bool recordedWaitingForShut() const { return recWaitShut_; }
  // hookOk: the driver can do this at all. heard: it's heard this controller's buttons. late: it's hearing buttons it never
  // saw being set up, so it can't tell which is which. Any of those says why on the page.
  void setHookState(bool hookOk, bool heard, bool late = false) { hookOk_ = hookOk; hookHeard_ = heard; hookLate_ = late; }
  // fhlive::kFeature bits from the driver that's loaded. With links, almost any change works with no restart.
  void setHookFeatures(uint32_t f) { hookFeatures_ = f; }
  // Everything for the driver about the game that's running: macros, plus whatever's changed since it launched that
  // can work now. Empty with no game.
  void fillInputTable(fhlive::InputTable& t);
  bool recordedWantsName(std::string* current) const;  // Rename was tapped: show a keyboard
  void recordedSetName(const std::string& name);

  // The guided walkthroughs (guide.cpp): what the Bindings and Combos tabs open on. Advanced goes to the full pages.
  bool guided(DashPage tab) const { return tab == DashPage::Bindings ? guideBind_ : tab == DashPage::Combos ? guideCombo_ : false; }
  void setGuided(DashPage tab, bool on);
  GuideModel guideModel(DashPage tab, const std::string& hover, const std::string& down, double phase);
  void guideClick(DashPage tab, const std::string& id);
  bool guideFlashing(DashPage tab) const;  // something on it flashes, so it wants drawing again now and then
  // The walkthrough started the recording that just finished, so the dashboard comes back to it. One made on the Macros page
  // goes back there, even after a walkthrough macro earlier (MMeNDtal, 0.6.0: it landed on Combos with New combo instead).
  bool guideMacroHere() const { return recForGuide_ && guideCombo_ && gcStep_ >= 12 && gcStep_ <= 14; }

  std::map<std::string, std::vector<macro::Recorded>> recorded;  // "<game>|<your controller_type>"
  bool macroTouches = false;    // resting a thumb on something can count, as well as pressing it. Off, only presses do
  bool macroInterview = false;  // Record new asks one question at a time, instead of going straight to the one page of options
  bool stickAxes = false;       // stick directions read Y+ Y- X+ X- instead of North East South West. Each player's own choice
  std::string directionName(const std::string& part) const;  // "North" or "Y+", "press", "touch"

  std::string status;
  int statusKind = 0;  // 0 info, 1 good, 2 warning
  uint32_t statusSerial = 0;  // goes up each time status is set, so the caller can time it out

  const Headset& reference() const { return ref_; }
  void setReference(const std::string& name);

  // What's saved. Public so the tests can look.
  struct GameChoice {
    std::string from;      // the controller_type to take bindings from. "" = as the developer set it
    bool explicitly = false;  // chosen for this game rather than following the all-games default
    std::string settingKey, originalUrl;
    bool managed = false;  // SteamVR's setting points at our file
  };
  std::map<std::string, std::string> defaults;   // your controller_type -> from
  std::map<std::string, GameChoice> games;       // "<game>|<your controller_type>"
  std::map<std::string, Wiring> wiringChanges;   // "<their type>><your type>" -> only what's been changed
  std::map<std::string, std::vector<Combo>> combos;  // "<game>|<your controller_type>"
  // Buttons swapped on the guided page: "<game>|<your controller_type>" -> your control -> the one of yours it presses as.
  // The driver does these for that game every time, not the binding file, because many games tie a job to a hand: Titan Isles
  // jumps on the right hand's bottom face button, and a left-hand button in a binding file only ever says left (13 Nov).
  std::map<std::string, std::map<std::string, std::string>> swaps;
  std::string fileFor(const std::string& game, const std::string& yourType) const;
  // Which of their inputs each of yours acts as: SteamVR's translation, then your rewiring for every game, then this game's own.
  Wiring wiring(const std::string& theirs, const std::string& yours) const;

 private:
  void say(const std::string& text, int kind = 0);
  void loadPrefs();
  void savePrefs() const;
  const Found& binding(const std::string& type);
  std::string effectiveFrom() const;  // which controller's bindings this game is on, "" = the developer's
  bool applyNow(const std::string& from);
  void revertNow();
  bool reapply();
  std::vector<GameAction> namedActions(const Found& binding, const Profile& yours);  // comboActions, with the guide's words
  bool guideOn(std::vector<RowText> rows[2], const Profile& p, const Found* shown);  // true if it labelled anything
  const GameGuide* guide() const;
  std::vector<GuideRoute> guideRoutes(const GameGuide& g);
  std::string autoFrom();    // what SteamVR would translate this game from, for a controller it has nothing for
  std::string comboBase();   // the controller's binding to add combos to, when this game isn't on a layout. Empty: there's none
  Found activeBinding();     // what this game runs on now, or would on its next launch, before any combos
  const std::vector<Combo>& combosHere() const;
  // What the running game loaded when it started. A change since then can work right away if it only means sending one
  // button's press as another's. Anything else waits for the next launch, as it always has.
  void noteLaunch();
  struct LiveRoute { std::string from, to; };  // "right/input/a", "right/input/b". to empty: as nothing
  std::vector<LiveRoute> liveRoutes(bool* allOfIt) const;
  std::vector<LiveLink> linksNow(bool* allOfIt);  // liveLinks, from what the game launched with to what it would load now
  // Your stick's ways set to do nothing, in the layout this game's on: "left/input/thumbstick#north" -> "north". The driver holds
  // them at the middle, so only one that says it can (kFeatureHold) gets them.
  std::vector<std::pair<std::string, std::string>> heldWays() const;
  bool linking() const { return (hookFeatures_ & fhlive::kFeatureLinks) != 0 && launchJsonOk_; }
  std::vector<Combo> liveCombos(bool* allOfIt);
  std::string afterChange();  // how to finish "It takes effect...": right now, or the next launch
  std::string controlName(int hand, const std::string& path) const;
  std::string playsOn(const macro::Recorded& m) const;
  // dafaithz81, 0.6.7 (#7): the other macros saved on the button this one plays from, which all go off together. The one being
  // edited isn't one of them. In words: "Reload", "Reload and Jump".
  std::vector<std::string> sharingButton(const macro::Recorded& m) const;
  static std::string namesTogether(const std::vector<std::string>& names);
  std::vector<RecordedTile> tilesFor(const std::vector<macro::Step>& steps, bool select) const;
  bool isControl(int hand, const std::string& path, const std::string& part) const;  // the controller's description lists it
  std::string feltNow() const;  // what it can feel right now, in words
  void backFromListening();
  void stopListening();  // the dashboard got in the way: keep what there is, and go back
  void finishTake();     // what was recorded becomes the steps
  struct ComboIdeaOf { std::string name; std::vector<ComboInput> inputs; };
  std::vector<ComboIdeaOf> comboIdeas(const Profile& p) const;
  void bake(const std::string& model);
  void fillRows(BindSide& side, const std::string& prefix, const Headset& h, const std::vector<RowText> rows[2]);
  const Headset* byModel(const std::string& model) const;
  std::string choiceKey() const { return gameKey_ + "|" + yours_.type; }
  // Rewiring made on the guided pages is this game's alone, kept under "<their>><your>|<game>".
  std::string gameWiringKey(const std::string& from) const { return from + ">" + yours_.type + "|" + gameKey_; }
  bool rewired(const std::string& from) const;  // anything rewired from that controller's bindings, for this game or all of them
  static std::string shortName(const Headset& h);

  Dirs d_;
  Settings s_;
  Library lib_;
  bool loaded_ = false;
  Headset yours_, ref_;
  std::string gameKey_, gameAlt_, gameName_;
  bool saveForGame_ = true;
  std::string armed_;   // your row being rewired, or one part of it: "left/input/thumbstick#east"
  std::string target_;  // their stick that was tapped, waiting to be told which part of it
  // Saves one change to the wiring and puts it in the game's file. False if it was turned down, with the reason said.
  bool wire(std::string mine, std::string their);  // copies: it clears what was picked as it goes
  std::string yourWords(const std::string& id) const;   // "your Y", "pushing your left Stick North"
  std::string theirWords(const std::string& id) const;  // "the Quest 3's B", "the Quest 3's right Stick North"
  std::string handedName(const Profile& p, const std::string& id, bool always) const;  // "left Stick", "Y"
  std::string group_;  // which of the game's sets of controls is showing
  int comboStep_ = 0;  // 0 what's saved, 1 what you do, 2 what it does
  std::map<std::string, std::string> picked_;  // the combo being made: "right/input/a" -> "touch", "click" or a direction
  std::string comboStick_;  // the stick or pad last tapped while making one, whose parts are offered under it
  bool launchKnown_ = false;
  std::string launchFrom_;
  Wiring launchWiring_;
  std::vector<Combo> launchCombos_;
  Json::Value launchJson_;  // the binding it launched with, before combos
  bool launchJsonOk_ = false;
  uint32_t hookFeatures_ = 0;
  int recStep_ = 0;  // 0 what's saved, 1 get ready, 2 recording, 3 checking the steps, 4 choosing the button, 5 the interview
  int recAsk_ = 0;   // which question the interview is on
  bool recGuided_ = false;  // this one's being made by interview
  bool recForGuide_ = false;  // the Combos walkthrough started this recording, not the Macros page
  int recFirstTile_ = 0;
  std::map<std::string, float> felt_;  // while listening: the last thing each part of each control said
  uint32_t recPhaseStart_ = 0;
  bool recPhaseStarted_ = false;
  bool recShutMode_ = false;  // buttons only reach UTMTFTM with the dashboard shut (Steam Link)
  bool recWaitShut_ = false;  // waiting for the dashboard to shut before the countdown or the choosing starts
  bool recReopen_ = false;    // finished with it shut: the dashboard should open again
  bool recWasShutPhase_ = false;  // last tick, it was counting down, recording or choosing with the dashboard shut
  int recShutStep_ = 0;           // which of those
  std::string recReopenTitle_, recReopenSub_;
  int recCountdown_ = 3;
  macro::Recorder recorder_;
  macro::TriggerPicker picker_;
  macro::Recorded editing_;
  int editingAt_ = -1;  // which saved one it replaces. -1: it's new
  std::string recAutoName_;  // the name it came up with, which recording again can replace. A name you gave it stays
  int recSelected_ = -1;
  bool recWantsName_ = false;
  bool hookOk_ = false, hookHeard_ = false, hookLate_ = false;
  int recCount_ = 0;  // what number the next unnamed one gets
  std::string comboGroup_;
  int comboPage_ = 0;
  std::map<std::string, Found> found_;
  std::vector<GameGuide> guides_;
  struct Held { Mesh mesh; std::vector<ModelPart> parts; bool have = false; std::shared_ptr<ControllerPicture> pic, big; };
  std::map<std::string, Held> models_;
  std::string savedRef_;

  // ---- the guided walkthroughs (guide.cpp)
  bool guideBind_ = true, guideCombo_ = true;  // which way each tab's showing. They open guided
  int gbStep_ = 1;            // bindings: 1 which button, 2 what it should do, 3 done, 4 jobs on no button
  std::string gbButton_;      // your control being changed, "right/input/a"
  std::string gbDoneTitle_, gbDoneSub_;
  std::vector<std::string> gbChanged_;  // the controls the last change moved, lit on the done page
  int gbListPage_ = 0;
  struct GuideUndo {
    bool have = false;
    std::map<std::string, Wiring> wiring;
    std::map<std::string, GameChoice> games;
    std::map<std::string, std::vector<Combo>> combos;
    std::map<std::string, std::vector<macro::Recorded>> recorded;
    std::map<std::string, std::map<std::string, std::string>> swaps;
  } gUndo_;
  bool gbByDriver_ = false;  // the last guided change is one the driver does, so it works now whatever the game launched with
  bool swapByDriver(const std::string& a, const std::string& b) const;  // two controls the driver can trade, report for report
  int gcStep_ = 0;  // combos: 0 combo or macro, 1 what it should do, 2 which controls, 3 done, 4 jobs on no button,
                    // 11 which button plays the macro, 12 ready to record, 13 recording, 14 keep it, 15 done
  std::string gcJob_, gcJobName_;  // the action a combo sets off, and what it's called
  std::string gcDoneTitle_, gcDoneSub_;
  int gcListPage_ = 0;
  std::string gmButton_;     // the control that plays the macro being made
  void guideRemember();      // keeps everything a guided change touches, for its Undo
  void guideUndo();
  std::string guideBase();   // the binding the guided pages change: the one the game's on
  BindSide guideSide();      // your controller as the game has it now
  void guideRows(GuideModel& m, const std::function<void(GuideRow&, const BindRow&)>& look);
  std::vector<GameAction> guideJobs();       // what this game can do, in the set of controls it's mostly in
  std::string jobOn(const std::string& control);  // what a control of yours does, in words
  void guideBindModel(GuideModel& m);
  void guideComboModel(GuideModel& m);
  void guideBindClick(const std::string& id);
  void guideComboClick(const std::string& id);
  std::string liveWords();   // how a change just made takes effect, for the bottom of a done page
  bool liveNow();
};

}  // namespace bind
}  // namespace fh
