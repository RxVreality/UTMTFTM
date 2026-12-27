// UTMTFTM ("use the medium to fix the medium"): grab-to-place controller offsets, per game or global, for SteamVR.
// Grab one hand with the other, place it, let go and it stays; let go beyond the distance limit and it's pulled back.
// All drawing lives in ui.cpp (no VR calls) so every screen is rendered and checked offline.
#include <openvr.h>

#include <csignal>

#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

#include "bindings.h"
#include "controller_vr.h"
#include "controls.h"
#include "ghost3d.h"
#include "glove.h"
#include "overlay_upload.h"
#include "placement.h"
#include "platform.h"
#include "sticks.h"
#include "store.h"
#include "ui.h"
#include "uisound.h"
#include "update.h"
#include "decaf.h"
#include "liedown.h"

static_assert(fh::kDecafMinPct == ::decaf::kMinPct && fh::kDecafMaxPct == ::decaf::kMaxPct, "the slider and the filter agree on its ends");
#include "xform.h"

using namespace fh;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static std::string g_root;  // install dir (contains input/, build/)

constexpr const char* kAppKey = "utmtftm.overlay";  // what SteamVR calls it, from utmtftm.vrmanifest

// Whether SteamVR opens UTMTFTM each time it starts, for the switch in Settings. Asked, never remembered: it can be changed
// in SteamVR's own settings too.
static AutoStart readAutoStart() {
  auto* A = vr::VRApplications();
  if (!A || !A->IsApplicationInstalled(kAppKey)) return AutoStart::Unknown;
  return A->GetApplicationAutoLaunch(kAppKey) ? AutoStart::On : AutoStart::Off;
}

static volatile sig_atomic_t g_stop = 0;  // SIGTERM/SIGINT: shut down cleanly instead of dying mid-upload
static void onSignal(int) { g_stop = 1; }
#ifdef SIGUSR1
static volatile sig_atomic_t g_restart = 0;  // SIGUSR1: the same as tapping Restart, for trying it on a headset nobody's wearing
static void onRestartSignal(int) { g_restart = 1; }
#endif

// SteamVR's Manage Add-ons switches the driver on and off, and safe mode can block it. SteamVR starts this program
// at launch either way, because auto-launch isn't tied to the add-on, so it has to check and leave by itself.
// A setting that isn't there yet counts as on.
static bool addOnEnabled() {
  vr::EVRSettingsError err = vr::VRSettingsError_None;
  bool on = vr::VRSettings()->GetBool("driver_utmtftm", vr::k_pch_Driver_Enable_Bool, &err);
  if (err == vr::VRSettingsError_None && !on) return false;
  bool blocked = vr::VRSettings()->GetBool("driver_utmtftm", vr::k_pch_Driver_BlockedBySafemode_Bool, &err);
  return !(err == vr::VRSettingsError_None && blocked);
}

// ---------------------------------------------------------------- input
struct Hand : ControllerPoses {
  bool grab = false, grabEdge = false, done = false, reset = false, cancel = false;
};

struct Input {
  vr::VRActionSetHandle_t set = 0;
  vr::VRActionHandle_t aGrab = 0, aDone = 0, aReset = 0, aCancel = 0, aRaw = 0, aGrip = 0, aHaptic = 0;
  vr::VRInputValueHandle_t src[2] = {0, 0};
  Hand h[2];
  bool ok = false;

  bool init() {
    std::string manifest = fs::path(g_root + "/input/actions.json").make_preferred().string();
    auto e = vr::VRInput()->SetActionManifestPath(manifest.c_str());
    if (e != vr::VRInputError_None) { logf("SetActionManifestPath(%s) failed: %d", manifest.c_str(), (int)e); return false; }
    auto I = vr::VRInput();
    I->GetActionSetHandle("/actions/fh", &set);
    I->GetActionHandle("/actions/fh/in/grab", &aGrab);
    I->GetActionHandle("/actions/fh/in/done", &aDone);
    I->GetActionHandle("/actions/fh/in/reset", &aReset);
    I->GetActionHandle("/actions/fh/in/cancel", &aCancel);
    I->GetActionHandle("/actions/fh/in/raw", &aRaw);
    I->GetActionHandle("/actions/fh/in/grip", &aGrip);
    I->GetActionHandle("/actions/fh/out/haptic", &aHaptic);
    I->GetInputSourceHandle("/user/hand/left", &src[0]);
    I->GetInputSourceHandle("/user/hand/right", &src[1]);
    return ok = true;
  }

  bool edge(vr::VRActionHandle_t a, int i, bool* state = nullptr) {
    vr::InputDigitalActionData_t d{};
    vr::VRInput()->GetDigitalActionData(a, &d, sizeof d, src[i]);
    if (state) *state = d.bActive && d.bState;
    return d.bActive && d.bChanged && d.bState;
  }

  // exclusive: while placing, from the first grab, the grips, buttons and sticks belong to this tool and the game doesn't
  // see them (so you can't grab a door or walk off mid-placement). Poses still reach the game. Before the first grab the
  // game has them too, so one that paused for the menu can be carried on (PlaceButtons in placement.h).
  // ahead: how far ahead SteamVR predicts the poses a game draws now, so these are the ones the game shows.
  void poll(bool exclusive, float ahead) {
    if (!ok) return;
    vr::VRActiveActionSet_t as{}; as.ulActionSet = set;
    as.nPriority = exclusive ? vr::k_nActionSetOverlayGlobalPriorityMin : 0;
    vr::VRInput()->UpdateActionState(&as, sizeof as, 1);
    for (int i = 0; i < 2; ++i) {
      Hand& H = h[i];
      vr::InputPoseActionData_t pr{}, pg{};
      vr::VRInput()->GetPoseActionDataRelativeToNow(aRaw, vr::TrackingUniverseStanding, ahead, &pr, sizeof pr, src[i]);
      vr::VRInput()->GetPoseActionDataRelativeToNow(aGrip, vr::TrackingUniverseStanding, ahead, &pg, sizeof pg, src[i]);
      H.valid = pr.bActive && pr.pose.bPoseIsValid;
      if (H.valid) {
        H.raw = pr.pose.mDeviceToAbsoluteTracking;
        H.gripValid = pg.bActive && pg.pose.bPoseIsValid;
        H.grip = H.gripValid ? pg.pose.mDeviceToAbsoluteTracking : H.raw;
      }
      H.grabEdge = edge(aGrab, i, &H.grab);
      H.done = edge(aDone, i);
      H.reset = edge(aReset, i);
      H.cancel = edge(aCancel, i);
    }
  }

  // Give the controls back to the game. SteamVR keeps the last active set, so this has to be said.
  void release() {
    if (!ok) return;
    vr::VRActiveActionSet_t as{}; as.ulActionSet = set;
    vr::VRInput()->UpdateActionState(&as, sizeof as, 1);
  }

  void buzz(int i, float amp = 0.5f, float dur = 0.04f) {
    if (ok) vr::VRInput()->TriggerHapticVibrationAction(aHaptic, 0, dur, 160, amp, src[i]);
  }
};

// ---------------------------------------------------------------- app
enum class Mode { Idle, Armed, Placing };
struct Step { int hand; bool match; };

// The dashboard tab's key. SteamVR keeps a tab's icon as an overlay called "<key>.thumb". A Frame streaming the PC over Steam
// Link draws the bar itself and finds the PC's tab icon by that name on the Frame, so when both copies used one key the
// PC's tab showed the Frame's yellow hand. So the PC copy has a key of its own, and the Frame copy
// keeps a hidden purple icon under the PC's name for the bar to find.
static constexpr const char* kDashKeyFrame = "utmtftm.dashboard";
static constexpr const char* kDashKeyPC = "utmtftm.pc.dashboard";
static constexpr const char* kPCThumbKey = "utmtftm.pc.dashboard.thumb";
#ifdef _WIN32
static constexpr const char* kDashKey = kDashKeyPC;
#else
static constexpr const char* kDashKey = kDashKeyFrame;
#endif

static constexpr float kGhostS = 0.36f;    // metres covered by the stereo ghost quad
static constexpr float kPanelHalfH = 0.36f * 300 / 820 / 2;  // half the instruction panel's height: 0.36 m wide, 820 x 300 pixels
static constexpr float kGrabReach = 0.16f; // how close your hand must be to grab the hand being placed
static constexpr float kLostHand = 1.0f;   // an offset this far out is a fault, not a placement: keep the last good one


struct App {
  Store store;
  Input in;
  bool saveForGame = true;
  Mode mode = Mode::Idle;
  PlaceButtons placeButtons;  // while placing: the game keeps the buttons until the first grab (placement.h says why)
  bool quit = false;
  bool restart = false;  // and then open again (the Restart buttons): main() starts the new copy once this one has let go
  bool barClose = false;  // SteamVR's own close button is under the page (the dashboard's control bar)
  Clock::time_point lastDashEvent{};  // the laser was last on the panel
  bool mouseLogged = false;
  std::string modelName[2];  // the render model each hand was last seen on
  bool modelPending[2] = {false, false};
  ModelLoader modelLoader[2];

  std::string sceneKey, sceneName, sceneRaw;
  uint32_t scenePid = 0;

  // The bindings page. It reads nothing until it's opened, or until a game starts when there's a layout saved.
  DashPage page = DashPage::Hands;
  // Lying-down mode (liedown.h): the play space turned to match how you're lying.
  lie::Machine lieMc;
  lie::Input lieIn;                   // the last turn's, for the page
  bool lieRecentered = false;         // SteamVR said the zero poses were reset since the last turn
  Clock::time_point lieActedAt{};     // when we last changed them: SteamVR reports our own change as a reset too
  Clock::time_point lieLastTick{};
  Clock::time_point lieRecenterAt{};  // SteamVR's recenter, asked for once the driver has stopped turning
  uint64_t lieTurnedSeen = 0;         // the driver's count of poses turned, and when it last moved
  Clock::time_point lieTurnedAt{};
  bool lieStuck = false;              // turned, but the headset's poses aren't reaching the driver's hook
  lie::Send lieSend;                  // what the driver's told: the turn, held back while room view shows
  bool lieFrameDashSeen = false;      // the driver said a Steam Frame's dashboard is open (it holds the turn back itself)
  bool fineAdjust = false, fineBig = false;  // the arrows on the Hands page, and how far they go
  bool decafMeter = false;  // the driver's measuring the shake for the Decaf page
  // Stick drift (sticks.h): the Decaf tab's other page. Which controller's in each hand goes by its serial number.
  sticks::Drift stickDrift{platform::dataDir()};
  std::string handSerial[2];
  bool handFrame[2] = {false, false};  // a Steam Frame's controller: magnetic sticks, which don't wear this way
  uint32_t driftStatusSeen = 0;
  Clock::time_point driftPokeAt{};
  bind::Page bindings{bindDirs(), bindSettings()};
  // A newer version from GitHub (14 November): checked at start and every few hours, installed from the Update page.
  update::Updater updater{platform::dataDir()};
  uint32_t updateSeen = 0;
  DashPage beforeUpdate = DashPage::Hands;
  DashPage beforeQuit = DashPage::Hands;  // where Close was tapped, for Keep it open
  AutoStart autoStart = AutoStart::Unknown;
  Clock::time_point autoStartAt{};  // when to ask SteamVR again
  ModelLoader bindLoader;
  std::string bindLoading, bindChecked, bindCheckedRaw, bindCheckedName;
  uint32_t bindStatusSeen = 0;
  // Macros and anything else the driver's button hook does.
  bool inputOn = false, recOn = false;
  // Macros record with the dashboard shut, with a sign in front of you (see pumpRecording).
  bool recWaitLogged = false, signShown = false, messageGoesWithDash = false;
  uint32_t recCursor = 0;
  std::vector<fhlive::InputEvent*> recEvents;
  std::map<std::string, int> recHeard;  // what a take heard, for the log: "R/input/a/touch" and how many reports said it was on
  uint64_t recReports = 0, recLostAtStart = 0;
  uint64_t hookReports = 0, hookTicksSeen = 0, hookUnknown = 0;
  uint32_t hookFeatures = 0;
  bool hookLogged = false;
  Clock::time_point clockStart = Clock::now();
  Clock::time_point dashSettleAt{};
  std::string keyboardFor;
  bool driverOn = false;   // the driver add-on is loaded in SteamVR and can move the hands
  bool driverCounted = false;
  bool driverAlive = false, handsHeard = false;
  uint64_t handCount = 0;
  Clock::time_point handsQuietSince{};  // when a hand was on and the driver had heard nothing from either
  bool askedTrue = false;   // the driver has been asked to report the true controller poses
  bool truePoseSeen[2] = {false, false};
  float poseCheckCm[2] = {0, 0}, poseCheckDeg[2] = {0, 0};
  int badOffsets = 0;       // offsets thrown out during this grab because they were broken or absurdly far off
  uint64_t driverCount = 0;
  Clock::time_point lastSceneCheck{};

  // placement session
  std::vector<Step> steps;
  size_t si = 0;
  HandPair start, work;               // offsets
  Offset startBase[2], workBase[2];   // ghost resting pose
  bool startMatched[2] = {false, false}, workMatched[2] = {false, false};
  bool anyPlace = false, anyMatch = false;
  bool held = false, movedOnce = false;
  bool dragByDriver = false;  // the driver is moving the held hand itself (Store::startDrag)
  uint64_t dragMoved0 = 0;
  M taken = ident();
  bool animating = false;
  Offset animFrom, animTo;
  float animT = 0;
  std::string placingFor;  // app key, or "" = all games
  bool live = false;       // the driver reaches the running game: the real hand moves too

  // overlays
  vr::VROverlayHandle_t dash = 0, thumb = 0, ghost = 0, hint = 0, pcThumb = 0;
  Canvas dashCv{1200, 760}, thumbCv{128, 128}, hintCv{820, 300}, pcThumbCv{128, 128};
  GhostRenderer ghost3d{432, 432};
  Mesh handMesh;
  int handMeshFor = -1, handMeshRev = -1, handLogRev = -1;
  V3 joints[31];
  GhostRenderer::Plane plane{};
  Mesh bubbleMesh, anchorDot = buildSphere(0.012f, 8, 12), centreDot = buildSphere(0.007f, 6, 10);
  float bubbleR = -1, planeSize = kGhostS;
  M planeXf = ident();
  bool planeValid = false;
  double renderMs = 0, presentMs = 0; int renderN = 0;
  // What this program costs, said in the log once a minute while a game runs (14 November: "the last thing you want
  // to do is impact performance with this overlay mod"). images: pictures handed to SteamVR, each one work for the GPU.
  struct Cost { Clock::time_point since = Clock::now(); double cpu0 = platform::cpuSeconds(); uint64_t images = 0; } cost;
  Clock::time_point lastBubble{};
  // While a hand is held: how it's keeping up, for the log when it's let go (14 November: placing lagged badly on
  // Virtual Desktop, and the first guess at why was wrong). seenGrip is what SteamVR says the game draws, offset and all.
  M seenGrip[2] = {ident(), ident()};
  struct DragStats {
    Clock::time_point start{}, last{};
    int loops = 0;
    double worstGapMs = 0, trailSum = 0, trailMax = 0, frameMsSum = 0, frameMsMax = 0;
    uint64_t poses0 = 0;
  } drag;

  // Where each turn of the loop goes, for the log once a minute and when a placed hand is let go. 14 November: in Pavlov
  // the whole UI lagged, and the first two guesses at why (the graphics card, and SteamVR's calls) measured fine in the lab
  // with SteamVR and a busy card. This says whether a slow turn was this program working or waiting for the processor.
  struct LoopStats {
    uint64_t turns = 0;
    double workMs = 0, workMax = 0, cpuMs = 0;  // a turn's work, by the clock, and the processor time this thread got for it
    double worst[5] = {};                       // the slowest turn: events, controllers, placing, menu, everything else
    double napLateMs = 0, napLateMax = 0;       // how much later than asked it woke from its naps
    double sysBusy0 = 0, sysTotal0 = 0;
    uint64_t faults0 = 0;
    Clock::time_point since = Clock::now();
    void start() {
      *this = LoopStats{};
      platform::systemCpu(&sysBusy0, &sysTotal0);
      faults0 = platform::pageFaults();
    }
    void add(double work, double cpu, const double part[5], double late) {
      ++turns;
      workMs += work;
      cpuMs += cpu;
      if (work > workMax) { workMax = work; for (int i = 0; i < 5; ++i) worst[i] = part[i]; }
      napLateMs += late;
      napLateMax = std::max(napLateMax, late);
    }
  } loopMin, loopDrag;
  static std::string loopText(const LoopStats& L) {
    if (!L.turns) return "";
    double busy = 0, total = 0;
    platform::systemCpu(&busy, &total);
    const double pcBusy = total > L.sysTotal0 ? (busy - L.sysBusy0) / (total - L.sysTotal0) * 100 : 0;
    const double secs = std::chrono::duration<double>(Clock::now() - L.since).count();
    char b[600];
    snprintf(b, sizeof b,
             "; the loop: %llu turns (%.0f a second), a turn's work took %.1f ms on average and %.0f ms at worst, and the processor ran this "
             "program for %.0f%% of that time; the slowest turn: events %.0f, controllers %.0f, placing %.0f, menu %.0f, the rest %.0f ms; naps "
             "ended %.1f ms late on average, %.0f ms at worst; the PC's processors were %.0f%% busy; %llu page faults",
             (unsigned long long)L.turns, secs > 0 ? L.turns / secs : 0.0, L.workMs / L.turns, L.workMax, L.workMs > 0 ? L.cpuMs / L.workMs * 100 : 0.0,
             L.worst[0], L.worst[1], L.worst[2], L.worst[3], L.worst[4], L.napLateMs / L.turns, L.napLateMax, pcBusy,
             (unsigned long long)(platform::pageFaults() - L.faults0));
    return b;
  }

  OverlayUploader uploader;
  // How long pictures take to reach SteamVR, and what handing them over costs the loop: per minute and per held hand.
  OverlayUploader::Stats upCost, upDrag;
  static void addUp(OverlayUploader::Stats& to, const OverlayUploader::Stats& s) {
    to.given += s.given; to.replaced += s.replaced; to.calls += s.calls;
    to.lagMsSum += s.lagMsSum; to.lagMsMax = std::max(to.lagMsMax, s.lagMsMax);
    to.callMsSum += s.callMsSum; to.callMsMax = std::max(to.callMsMax, s.callMsMax);
    to.shared = s.shared;
  }
  void takeUploadStats() {
    const OverlayUploader::Stats s = uploader.takeStats();
    addUp(upCost, s);
    addUp(upDrag, s);
  }
  static std::string upText(const OverlayUploader::Stats& s) {
    if (!s.given && !s.calls) return "";
    char b[256];
    snprintf(b, sizeof b, "; pictures reached SteamVR %.1f ms after drawing on average, %.0f ms at worst (%s), %llu replaced by newer ones on the way; "
             "handing them over took %.2f ms of the loop on average, %.1f ms at worst",
             s.given ? s.lagMsSum / s.given : 0.0, s.lagMsMax, s.shared ? "shared textures" : "copied by SteamVR", (unsigned long long)s.replaced,
             s.calls ? s.callMsSum / s.calls : 0.0, s.callMsMax);
    return b;
  }
  Clock::time_point lastRawStream{};
  int uploadFails = 0;

  std::vector<Button> buttons;
  DashFx fx;
  std::string dashDrawn;
  bool dashForce = true, dashPoke = false;
  Clock::time_point lastDashCheck{};
  std::string status;
  bool statusWarn = false, statusGood = false;
  Clock::time_point statusUntil{};
  std::string panelDrawn;
  Clock::time_point messageUntil{};

  const Step& step() const { return steps[si]; }
  int fit() const { return steps[si].hand; }
  int other() const { return 1 - steps[si].hand; }
  Offset& cur() { return fit() == 0 ? work.left : work.right; }

  enum { Info = 0, Good = 1, Warn = 2 };
  void setStatus(const std::string& s, int kind = Info, float secs = 6) {
    status = s; statusWarn = kind == Warn; statusGood = kind == Good;
    statusUntil = Clock::now() + std::chrono::milliseconds(int(secs * 1000));
    logf("status: %s", s.c_str());
  }

  // Overlay images go to SteamVR as GPU textures (see overlay_upload.h for why not SetOverlayRaw).
  // Returns false if SteamVR didn't take the image, so the caller redraws and retries.
  bool put(vr::VROverlayHandle_t o, const uint8_t* px, uint32_t w, uint32_t h, bool stream) {
    ++cost.images;
    vr::EVROverlayError e = vr::VROverlayError_RequestFailed, raw = vr::VROverlayError_None;
    if (uploader.ready()) e = uploader.upload(o, px, w, h);
    if (e != vr::VROverlayError_None) {
      // Fallback only. Raw blocks pile up, so streamed images (bubble/ghost) are held to 10 Hz here.
      if (stream && Clock::now() - lastRawStream < std::chrono::milliseconds(100)) return true;
      if (stream) lastRawStream = Clock::now();
      raw = vr::VROverlay()->SetOverlayRaw(o, (void*)px, w, h, 4);
    }
    bool ok = e == vr::VROverlayError_None || raw == vr::VROverlayError_None;
    if (e != vr::VROverlayError_None && uploader.ready() && (++uploadFails <= 5 || uploadFails % 500 == 0))
      logf("overlay upload: texture %s, raw %s (%d so far)", vr::VROverlay()->GetOverlayErrorNameFromEnum(e),
           vr::VROverlay()->GetOverlayErrorNameFromEnum(raw), uploadFails);
    return ok;
  }
  bool upload(vr::VROverlayHandle_t o, Canvas& cv) {
    const auto& px = cv.toRGBA();
    return put(o, px.data(), cv.w, cv.h, false);
  }

  bool init() {
    if (!store.load()) store.save();
    uisound::setVolume(store.uiVolume);
    store.handWeights = Store::loadHandWeights(g_root + "/input/hand_weights.json");
    in.init();
    std::string gpu;
    logf("%s", platform::raisePriority().c_str());
    loopMin.start();
    if (uploader.init(&gpu)) logf("overlay images via the GPU: %s", gpu.c_str());
    else logf("no GPU path (%s): falling back to SetOverlayRaw", gpu.c_str());
    refreshControllers();
    auto O = vr::VROverlay();
#ifdef _WIN32
    O->CreateDashboardOverlay(kDashKey, "UTMTFTM beta", &dash, &thumb);  // the Windows version is a beta (ui.h, g_betaTag)
#else
    O->CreateDashboardOverlay(kDashKey, "UTMTFTM", &dash, &thumb);
#endif
    O->SetOverlayWidthInMeters(dash, 2.5f);
    O->SetOverlayInputMethod(dash, vr::VROverlayInputMethod_Mouse);
    vr::HmdVector2_t sc{float(dashCv.w), float(dashCv.h)};
    O->SetOverlayMouseScale(dash, &sc);
    addCloseButton();
    O->CreateOverlay("utmtftm.ghost", "UTMTFTM ghost", &ghost);
    O->SetOverlayWidthInMeters(ghost, kGhostS);
    O->SetOverlayFlag(ghost, vr::VROverlayFlags_SideBySide_Parallel, true);
    O->SetOverlaySortOrder(ghost, 10);
    O->CreateOverlay("utmtftm.hint", "UTMTFTM panel", &hint);
    O->SetOverlayWidthInMeters(hint, 0.36f);
    O->SetOverlaySortOrder(hint, 11);
    drawIcon(thumbCv);
#ifdef _WIN32
    // MMeNDtal and I (0.6.x on Windows): SteamVR's dashboard showed a "?" where the yellow hand goes. The icon went over as a
    // GPU texture, the same way as the pages. Now it's the PNG the installer puts beside the program, the way most add-ons set
    // theirs, and SteamVR keeps its own copy. The Frame's icon shows as a texture, so it stays as it is there.
    {
      const std::string png = fs::path(g_root + "/utmtftm.png").make_preferred().string();
      vr::EVROverlayError te = fs::exists(png) ? O->SetOverlayFromFile(thumb, png.c_str()) : vr::VROverlayError_RequestFailed;
      const char* how = "from utmtftm.png";
      if (te != vr::VROverlayError_None) {
        const auto& px = thumbCv.toRGBA();
        te = O->SetOverlayRaw(thumb, (void*)px.data(), thumbCv.w, thumbCv.h, 4);
        how = "drawn, as raw pixels";
      }
      logf("dashboard icon: %s, %s", how, O->GetOverlayErrorNameFromEnum(te));
    }
#else
    upload(thumb, thumbCv);
    // The PC's tab icon, purple, for when this Frame streams the PC (see kDashKeyPC). It's never shown on its own:
    // only the dashboard bar reads it, by name.
    if (O->CreateOverlay(kPCThumbKey, "UTMTFTM beta (Thumb)", &pcThumb) == vr::VROverlayError_None) {
      drawIcon(pcThumbCv, Accent::Purple);
      logf("the PC's dashboard icon, for streaming: %s", upload(pcThumb, pcThumbCv) ? "ready" : "SteamVR didn't take it");
    }
#endif
    Store::inputEnabled(false);
    Store::stopRecording();
    return true;
  }

  // SteamVR's own close button, on the bar under the page, the way Desktop and games have one. Pressing it
  // sends VREvent_OverlayClosed and closing is up to us. The flags are newer than the header in third_party (1.23.7), so they're
  // named here as SteamVR 2.1.0's openvr.h has them: VROverlayFlags_EnableControlBar and VROverlayFlags_EnableControlBarClose.
  // An older SteamVR refuses them, and then there's only our own Close.
  void addCloseButton() {
    auto O = vr::VROverlay();
    const auto kBar = vr::VROverlayFlags(1 << 23), kBarClose = vr::VROverlayFlags(1 << 25);
    const vr::EVROverlayError bar = O->SetOverlayFlag(dash, kBar, true);
    const vr::EVROverlayError close = bar == vr::VROverlayError_None ? O->SetOverlayFlag(dash, kBarClose, true) : bar;
    bool barOn = false, closeOn = false;
    O->GetOverlayFlag(dash, kBar, &barOn);
    O->GetOverlayFlag(dash, kBarClose, &closeOn);
    barClose = close == vr::VROverlayError_None;
    logf("SteamVR's close button: control bar %s, close %s; SteamVR says they're %s and %s", O->GetOverlayErrorNameFromEnum(bar),
         O->GetOverlayErrorNameFromEnum(close), barOn ? "on" : "off", closeOn ? "on" : "off");
    if (bar == vr::VROverlayError_None && !barClose) O->SetOverlayFlag(dash, kBar, false);  // a bar with nothing on it is no use
  }

  // The program file, where it was when this copy started.
  static std::string programFile() {
#ifdef _WIN32
    return g_root + "/utmtftm.exe";
#else
    return g_root + "/utmtftm";
#endif
  }
  void askRestart() {
    if (!fs::exists(fs::u8path(programFile()))) {  // moved or removed since it started: closing would be the end of it
      logf("restart: %s isn't there, so staying open", programFile().c_str());
      setStatus("Can't restart: UTMTFTM's program file has moved. It's still running.", Warn);
      return;
    }
    logf("restarting: asked to");
    restart = quit = true;
  }

  // ---------------- the driver's button hook
  void syncInput() {
    if (!bindings.loaded()) return;
    guarded([&] {
      static fhlive::InputTable table;
      bindings.fillInputTable(table);
      Store::publishInput(table);
    });
  }

  // Once a second: is it there, and has it heard anything? Worth having in the log, because it's the first thing to check.
  void logCost() {
    const auto now = Clock::now();
    const double s = std::chrono::duration<double>(now - cost.since).count();
    if (s < 60) return;
    const double cpu = platform::cpuSeconds();
    if (!sceneKey.empty())
      logf("cost over the last %.0f s: %.2f%% of one processor core, %llu pictures handed to SteamVR (%.1f a second)%s%s", s, (cpu - cost.cpu0) / s * 100,
           (unsigned long long)cost.images, cost.images / s, mode == Mode::Placing ? ", placing a hand" : panelShowing() ? ", menu open" : "",
           (upText(upCost) + loopText(loopMin)).c_str());
    upCost = OverlayUploader::Stats{};
    loopMin.start();
    cost = Cost{};
    cost.since = now;
    cost.cpu0 = cpu;
  }

  void checkUpdate() {
    updater.tick(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - clockStart).count()));
    const update::Status s = updater.status();
    if (s.serial == updateSeen) return;
    updateSeen = s.serial;
    UpdateNote n;
    n.version = s.latest.version;
    switch (s.state) {
      case update::State::Available:
      case update::State::Opened: n.kind = s.needed ? UpdateNote::Needed : UpdateNote::Ready; break;  // not in until you've run it
      case update::State::Downloading:
      case update::State::Installing: n.kind = UpdateNote::Busy; break;
      case update::State::Installed: n.kind = UpdateNote::Installed; break;
      default: break;
    }
    setUpdateNote(n);
    logf("update: %s, this is %s, the newest is %s%s%s", s.state == update::State::Available ? "one's ready" : s.state == update::State::UpToDate ? "up to date"
         : s.state == update::State::Checking ? "checking" : s.state == update::State::Downloading ? "downloading" : s.state == update::State::Installing ? "installing"
         : s.state == update::State::Installed ? "installed" : s.state == update::State::Opened ? ("handed " + s.opened + " to the web browser").c_str()
         : s.state == update::State::Off ? "off" : "couldn't check",
         update::thisVersion(), s.latest.version.empty() ? "unknown" : s.latest.version.c_str(), s.needed ? ", and this one may not work properly any more" : "",
         s.error.empty() ? "" : (" (" + s.error + ")").c_str());
    dashForce = true;
  }

  // The pages that say whether SteamVR opens this: asked when one opens, and every couple of seconds while it's up.
  void syncAutoStart() {
    if (Clock::now() < autoStartAt) return;
    autoStart = readAutoStart();
    autoStartAt = Clock::now() + std::chrono::seconds(2);
  }

  void setAutoStart(bool on) {
    const vr::EVRApplicationError err = vr::VRApplications()->SetApplicationAutoLaunch(kAppKey, on);
    autoStartAt = {};
    syncAutoStart();
    logf("start with SteamVR: asked for %s, error %d, now %s", on ? "on" : "off", int(err), autoStart == AutoStart::On ? "on" : autoStart == AutoStart::Off ? "off" : "unknown");
    if (autoStart == (on ? AutoStart::On : AutoStart::Off))
      setStatus(on ? "UTMTFTM opens with SteamVR from now on." : "UTMTFTM won't open by itself any more. It keeps running until SteamVR closes.", Good);
    else
      setStatus("SteamVR didn't change it. It's also in SteamVR's Settings: Startup / Shutdown, Startup Overlay Apps.", Warn, 12);
  }

  UpdateModel updateModel() {
    const update::Status s = updater.status();
    UpdateModel m;
    m.game = sceneKey.empty() ? "" : sceneName;
    m.live = sceneKey.empty() ? LiveState::NoGame : LiveState::Live;
    m.current = update::thisVersion();
    m.latest = s.latest.version;
    m.summary = s.latest.summary;
    m.needed = s.needed;
    m.why = s.latest.why;
    m.error = s.error;
    m.step = s.state == update::State::Downloading ? UpdateModel::Downloading : s.state == update::State::Installing ? UpdateModel::Installing
           : s.state == update::State::Installed ? UpdateModel::Installed : s.state == update::State::Opened ? UpdateModel::Opened : UpdateModel::Ready;
#ifndef _WIN32
    m.windows = false;
#endif
    m.autoStart = autoStart;
    m.hover = fx.hover;
    m.down = fx.down;
    return m;
  }

  void checkHook() {
    const bool ready = Store::inputReady();
    const uint64_t reports = Store::inputReports(), ticks = Store::inputTicks(), unknown = Store::inputUnknown();
    bindings.setHookState(ready, reports > 0, reports == 0 && unknown > 0);
    const uint32_t features = Store::inputFeatures();
    bindings.setHookFeatures(features);
    if (features != hookFeatures) {  // what can go live depends on it, so the driver's table has to be worked out again
      hookFeatures = features;
      logf("button hook: can do %s", features & fhlive::kFeatureLinks ? "links and stick pushes" : "swaps only, from an older driver");
      syncInput();
    }
    if (!hookLogged && (reports > 0 || unknown > 0)) {
      hookLogged = true;
      logf("button hook: %s, %llu reports recognised, %llu unknown, driver called %llu times", ready ? "ready" : "not the driver this needs",
           (unsigned long long)reports, (unsigned long long)unknown, (unsigned long long)ticks);
    }
    hookReports = reports;
    hookTicksSeen = ticks;
    hookUnknown = unknown;
  }

  void pumpRecording(bool panelUp) {
    const uint32_t clockMs = uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - clockStart).count());
    guarded([&] {
      // It records with the dashboard shut. Steam Link runs the dashboard from the headset and the PC hears no buttons while
      // it's open, and it works better this way on the Frame too. So it waits for the dashboard to shut, a sign
      // in front of you says what's happening, and opening the dashboard again stops it.
      bindings.setRecordShut(true);
      bindings.recordedDashboard(panelUp);
      const bool waiting = bindings.recordedWaitingForShut();
      if (waiting != recWaitLogged) {
        recWaitLogged = waiting;
        if (waiting) logf("macros: waiting for the dashboard to shut");
      }
      const bool listen = bindings.recordedListening();
      if (listen && !recOn) {
        Store::recordingFromHere(recCursor);
        recOn = true;
        recHeard.clear();
        recReports = 0;
        recLostAtStart = Store::recordingLost;
        logf("macros: listening, with the dashboard shut");
      }
      if (!listen && recOn) {
        Store::stopRecording();
        recOn = false;
        dashForce = true;
        // Which buttons it heard pressed and touched, so a take on a real controller can be read back afterwards.
        std::string heard;
        for (const auto& [name, times] : recHeard) heard += " " + name + " x" + std::to_string(times);
        logf("macros: stopped listening, %llu reports, %llu lost,%s", (unsigned long long)recReports, (unsigned long long)(Store::recordingLost - recLostAtStart),
             heard.empty() ? " no presses or touches" : heard.c_str());
      }
      if (listen) {
        Store::keepRecording();
        Store::readRecording(recCursor, recEvents);
        for (const fhlive::InputEvent* e : recEvents) {
          macro::Raw r;
          r.ms = e->ms;
          r.hand = e->hand;
          r.name = e->name;
          r.value = e->value;
          ++recReports;
          const std::string n = r.name;
          if (r.value > 0.5f && n.size() > 6 && (n.compare(n.size() - 6, 6, "/touch") == 0 || n.compare(n.size() - 6, 6, "/click") == 0)) {
            const std::string key = std::string(r.hand ? "R" : "L") + n;
            if (recHeard.size() < 40 || recHeard.count(key)) ++recHeard[key];
          }
          bindings.recordedReport(r);
        }
        if (!recEvents.empty()) dashPoke = true;
      }
      bindings.recordedTick(clockMs, Store::inputNowMs());
      std::string title, sub;
      if (bindings.recordedReopen(&title, &sub)) {
        logf("macros: done with the dashboard shut (%s), opening it again", title.c_str());
        vr::VROverlay()->ShowDashboard(kDashKey);
        page = bindings.guideMacroHere() ? DashPage::Combos : DashPage::Recorded;  // a guided macro comes back to its walkthrough
        dashForce = true;
        // In case SteamVR doesn't open it from here, say where the steps went. It goes as soon as the dashboard's up.
        showMessage(title, sub, title == "Got it");
        messageGoesWithDash = true;
      }
    });
  }

  // ---------------- the bindings page's way to SteamVR
  static bind::Dirs bindDirs() {
    bind::Dirs d;
    d.steamvr = platform::steamvrDir();
    d.steam = platform::steamDir();
    d.data = platform::dataDir();
    d.config = platform::configDirs();
    d.guides = g_root + "/input/game_labels.json";
    return d;
  }

  static bind::Settings bindSettings() {
    bind::Settings s;
    s.get = [](const std::string& section, const std::string& key) {
      char buf[4096] = {0};
      vr::EVRSettingsError e = vr::VRSettingsError_None;
      vr::VRSettings()->GetString(section.c_str(), key.c_str(), buf, sizeof buf, &e);
      return e == vr::VRSettingsError_None ? std::string(buf) : std::string();
    };
    s.set = [](const std::string& section, const std::string& key, const std::string& value) {
      vr::EVRSettingsError e = vr::VRSettingsError_None;
      vr::VRSettings()->SetString(section.c_str(), key.c_str(), value.c_str(), &e);
      logf("bindings: %s %s = %s (%s)", section.c_str(), key.c_str(), value.c_str(), vr::VRSettings()->GetSettingsErrorNameFromEnum(e));
      return e == vr::VRSettingsError_None;
    };
    s.remove = [](const std::string& section, const std::string& key) {
      vr::EVRSettingsError e = vr::VRSettingsError_None;
      vr::VRSettings()->RemoveKeyInSection(section.c_str(), key.c_str(), &e);
      logf("bindings: %s %s removed (%s)", section.c_str(), key.c_str(), vr::VRSettings()->GetSettingsErrorNameFromEnum(e));
    };
    return s;
  }

  void syncBindings() {
    if (!bindings.loaded()) {
      auto t0 = Clock::now();
      bindings.load();
      logf("bindings page: read SteamVR's controller files in %.0f ms", std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
    }
    bindings.setYours(Store::controllerType, modelName[0], modelName[1]);
    bindings.setGame(sceneKey.empty() ? "" : (sceneRaw.empty() ? sceneKey : sceneRaw), sceneKey, sceneKey.empty() ? "" : sceneName);
  }

  // One model at a time, a little on each pass of the loop, and only while the page is on screen.
  void loadBindModels() {
    if (page == DashPage::Hands || !bindings.loaded() || !panelShowing()) return;
    if (bindLoading.empty()) {
      const auto wanted = bindings.modelsWanted();
      if (wanted.empty()) return;
      bindLoading = wanted[0];
      bindLoader = ModelLoader(bindLoading);
    }
    const ModelLoad r = bindLoader.step();
    if (r == ModelLoad::Loading) return;
    logf("bindings page: %s %s, %zu parts", bindLoading.c_str(), r == ModelLoad::Done ? "loaded" : "didn't load", bindLoader.parts.size());
    bindings.give(bindLoading, bindLoader.mesh, bindLoader.parts);
    bindLoader = ModelLoader{};
    bindLoading.clear();
    dashForce = true;
  }

  // A layout saved for this game, or for all games, goes in when it starts, and again when it closes, because a game that's
  // never been run has only just told SteamVR what its bindings are. SteamVR reads it the next time the game launches.
  // Nothing here runs for someone who's never used the page.
  void checkBindings() {
    if (sceneKey.empty() && bindChecked.empty()) return;
    if (!sceneKey.empty() && (bindChecked == sceneKey || Store::controllerType.empty())) return;
    std::error_code ec;
    const bool used = fs::exists(fs::u8path(platform::dataDir()) / "bindings.json", ec);
    guarded([&] {
      if (sceneKey.empty()) {
        if (used) {
          bindings.setGame(bindCheckedRaw.empty() ? bindChecked : bindCheckedRaw, bindChecked, bindCheckedName);
          bindings.gameStarted();
        }
        bindings.setGame("", "", "");
      } else if (used) {
        syncBindings();
        bindings.gameStarted();
      }
    });
    bindChecked = sceneKey;
    bindCheckedRaw = sceneRaw;
    bindCheckedName = sceneName;
    syncInput();
  }

  // The bindings page reads files that belong to games and to SteamVR. If one of them isn't what it should be, that shouldn't
  // take the hand offsets down with it.
  template <class F> bool guarded(F f) {
    try {
      f();
      return true;
    } catch (const std::exception& e) {
      logf("bindings page: %s", e.what());
      page = DashPage::Hands;
      setStatus("The bindings page could not read one of SteamVR's files. See the log.", Warn);
      dashForce = true;
      return false;
    }
  }

  // ---------------- scene app tracking
  void refreshControllerType() {
    auto S = vr::VRSystem();
    for (auto role : {vr::TrackedControllerRole_LeftHand, vr::TrackedControllerRole_RightHand}) {
      auto idx = S->GetTrackedDeviceIndexForControllerRole(role);
      if (idx == vr::k_unTrackedDeviceIndexInvalid) continue;
      char t[64] = {0};
      S->GetStringTrackedDeviceProperty(idx, vr::Prop_ControllerType_String, t, sizeof t);
      if (t[0]) { Store::controllerType = t; return; }
    }
  }

  // Which controller each hand is on. Read once a second, so one that's switched on or swapped is picked up by itself.
  // Where the grip sits comes from SteamVR's own table for that model, which doesn't change with the offsets,
  // unlike anything measured from the poses.
  void refreshControllers() {
    refreshControllerType();
    auto S = vr::VRSystem();
    for (int h = 0; h < 2; ++h) {
      auto idx = S->GetTrackedDeviceIndexForControllerRole(h ? vr::TrackedControllerRole_RightHand : vr::TrackedControllerRole_LeftHand);
      // Stick drift is saved per controller, so a different one in this hand gets its own check.
      std::string serial, type;
      if (idx != vr::k_unTrackedDeviceIndexInvalid) {
        char b[256] = {0};
        S->GetStringTrackedDeviceProperty(idx, vr::Prop_SerialNumber_String, b, sizeof b);
        serial = b;
        b[0] = 0;
        S->GetStringTrackedDeviceProperty(idx, vr::Prop_ControllerType_String, b, sizeof b);
        type = b;
      }
      if (serial != handSerial[h]) {
        handSerial[h] = serial;
        if (!serial.empty()) logf("%s hand: controller %s", h ? "right" : "left", serial.c_str());
      }
      handFrame[h] = type.find("frame") != std::string::npos;
      if (idx == vr::k_unTrackedDeviceIndexInvalid) continue;
      char model[256] = {0};
      S->GetStringTrackedDeviceProperty(idx, vr::Prop_RenderModelName_String, model, sizeof model);
      if (!model[0] || modelName[h] == model) continue;
      modelName[h] = model;
      modelPending[h] = true;
      modelLoader[h] = ModelLoader(model);
    }
  }

  void loadControllerModels() {
    for (int h = 0; h < 2; ++h) {
      if (!modelPending[h]) continue;
      ModelLoad r = modelLoader[h].step();
      if (r == ModelLoad::Loading) continue;
      modelPending[h] = false;
      M grip = ident();
      const char* gripName = gripOnModel(modelName[h], grip);
      store.gripFromRaw[h] = grip;
      const Mesh& mesh = modelLoader[h].mesh;
      logf("%s hand: %s (%s), grip from %s, %zu triangles", h ? "right" : "left", modelName[h].c_str(), Store::controllerType.c_str(), gripName ? gripName : "nowhere: using the controller's own origin", mesh.idx.size() / 3);
      if (r == ModelLoad::Done) setControllerModel(h == 0, mesh, grip);
      modelLoader[h].mesh = Mesh{};
      dashForce = true;
      if (mode == Mode::Idle) store.publishLive();
    }
  }

  // The name a game's offsets are saved under. Steam games use their app id. Anything else uses its
  // exe name. SteamVR's own apps aren't games.
  static std::string gameKey(const std::string& k, uint32_t pid) {
    auto starts = [&](const char* p) { return k.rfind(p, 0) == 0; };
    if (starts("steam.app.")) return k;
    if (starts("system.generated.") || k.empty()) return pid ? platform::processExeKey(pid) : "";
    if (starts("system.") || starts("openvr.") || starts("vrlink.") || starts("steam.")) return "";
    return pid ? platform::processExeKey(pid) : "";
  }

  // The driver counts every pose it sees, so a moving count means it's loaded and working. It stays "on"
  // once seen, because a sleeping headset stops the count for a while.
  // It can only move a controller whose poses come through the call it hooks. If a hand is on and the driver hasn't
  // heard from either hand in 10 seconds, they're reaching SteamVR some other way, so don't claim to be live.
  void refreshDriver() {
    uint64_t n = Store::driverPoseUpdates(), hands = Store::driverHandUpdates();
    if (driverCounted && n != driverCount) driverAlive = true;
    if (driverCounted && hands != handCount) handsHeard = true;
    driverCount = n;
    handCount = hands;
    driverCounted = true;
    uint32_t dev[2];
    dev[0] = vr::VRSystem()->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_LeftHand);
    dev[1] = vr::VRSystem()->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_RightHand);
    for (auto& d : dev) if (d == vr::k_unTrackedDeviceIndexInvalid) d = fhlive::kNoDevice;
    const bool aHandIsOn = dev[0] != fhlive::kNoDevice || dev[1] != fhlive::kNoDevice;
    if (!driverAlive || handsHeard || !aHandIsOn) handsQuietSince = {};
    else if (handsQuietSince == Clock::time_point{}) handsQuietSince = Clock::now();
    const bool bypassed = handsQuietSince != Clock::time_point{} && Clock::now() - handsQuietSince > std::chrono::seconds(10);
    const bool on = driverAlive && !bypassed;
    if (on != driverOn) {
      if (on) logf("driver add-on is running");
      else logf("the driver add-on sees poses, but none from the controllers: offsets can't be live here, so using bindings");
      driverOn = on;
    }
    if (driverOn == store.useDriver && dev[0] == store.device[0] && dev[1] == store.device[1]) return;
    store.useDriver = driverOn;
    store.device[0] = dev[0];
    store.device[1] = dev[1];
    if (mode == Mode::Idle) store.publishLive();
  }

  // How far ahead SteamVR predicts the poses a game draws right now: to when that frame reaches your eyes. The sum is
  // the one openvr.h gives with GetDeviceToAbsoluteTrackingPose.
  static float secondsToPhotons() {
    float since = 0;
    if (!vr::VRSystem()->GetTimeSinceLastVsync(&since, nullptr)) since = 0;
    float hz = vr::VRSystem()->GetFloatTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_DisplayFrequency_Float);
    const float toPhotons = vr::VRSystem()->GetFloatTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_SecondsFromVsyncToPhotons_Float);
    if (!(hz > 1 && hz < 1000)) hz = 90;
    const float s = 1.f / hz - since + (std::isfinite(toPhotons) ? toPhotons : 0.f);
    return std::clamp(s, 0.f, 0.2f);
  }

  // Each hand without its offset, where the game draws it this frame. 14 November, on Virtual Desktop: a hand being
  // placed trailed well behind the one dragging it. It came from the driver's own report, which has no prediction, while
  // the game draws the grabbing hand where SteamVR predicts it'll be, so the dragged one lagged by the whole delay to
  // the eyes, and streaming makes that long. Now both come from the same predicted poses as the game's, with only our
  // offset taken off. The driver's report still says the hand's there, and how far the prediction moved it.
  void truePoses() {
    M standingFromRaw = vr::VRSystem()->GetRawZeroPoseToStandingAbsoluteTrackingPose();
    for (int h = 0; h < 2; ++h) {
      Hand& H = in.h[h];
      M seen = H.raw, report;
      truePoseSeen[h] = store.useDriver && Store::driverTruePose(h, &report);
      if (!store.useDriver) {
        trueControllerPoses(H, store.gripFromRaw[h], false, nullptr, standingFromRaw);
        continue;
      }
      if (!truePoseSeen[h]) { H.valid = false; continue; }
      if (!H.valid) continue;
      seenGrip[h] = H.grip;
      predictedTruePoses(H, store.gripFromRaw[h], seen, Store::appliedDeviceOffset(h));
      // How far the prediction moved the hand from the driver's own report: near zero when still.
      M d = mul(inv(mul(standingFromRaw, report)), H.raw);
      poseCheckCm[h] = dist(d, ident()) * 100;
      poseCheckDeg[h] = std::acos(std::clamp((d.m[0][0] + d.m[1][1] + d.m[2][2] - 1) * 0.5f, -1.f, 1.f)) / kDeg;
    }
  }

  void logDrag() {
    takeUploadStats();
    const double s = std::chrono::duration<double>(Clock::now() - drag.start).count();
    if (s <= 0 || drag.loops < 2) return;
    const uint64_t poses = Store::driverHandUpdates() - drag.poses0;
    logf("while held, %.1f s: %d updates (%.0f a second, longest gap %.0f ms); the hand was drawn %.1f cm from where it was held on average, %.1f cm at worst; "
         "the controllers reported %.0f poses a second between them; drawing the bubble took %.1f ms a frame, %.1f of it handing it over; the driver moved it itself on %llu poses%s",
         s, drag.loops, drag.loops / s, drag.worstGapMs, drag.trailSum / (drag.loops - 1), drag.trailMax, poses / s, renderN ? renderMs / renderN : 0.0,
         renderN ? presentMs / renderN : 0.0, (unsigned long long)(Store::dragMoved() - dragMoved0), (upText(upDrag) + loopText(loopDrag)).c_str());
  }

  void logPlacing(const char* what) {
    logf("%s %s hand, offset %s | true poses L %s R %s, predicted %.0f ms ahead, which moved L %.2f cm %.1f deg, R %.2f cm %.1f deg from the driver's report, bad offsets ignored %d",
         what, fit() ? "right" : "left", cur().zero() ? "none" : friendlyOffset(cur()).c_str(), truePoseSeen[0] ? "yes" : "no", truePoseSeen[1] ? "yes" : "no",
         secondsToPhotons() * 1000, poseCheckCm[0], poseCheckDeg[0], poseCheckCm[1], poseCheckDeg[1], badOffsets);
  }

  void checkScene() {
    if (Clock::now() - lastSceneCheck < std::chrono::seconds(1)) return;
    lastSceneCheck = Clock::now();
    if (!addOnEnabled()) {  // switched off while running: leave now and take the offsets with us
      logf("the add-on was switched off in SteamVR: closing");
      store.useDriver = false;
      quit = true;
      return;
    }
    uint32_t pid = vr::VRApplications()->GetCurrentSceneProcessId();
    char key[256] = {0};
    if (pid) vr::VRApplications()->GetApplicationKeyByProcessId(pid, key, sizeof key);
    static uint32_t lastPid = ~0u;
    std::string k = gameKey(key, pid);
    scenePid = pid;
    sceneRaw = key;
    refreshControllers();
    refreshDriver();
    checkBindings();
    checkHook();
    checkUpdate();
    logCost();
    if (pid != lastPid) {
      logf("scene pid %u key '%s' -> '%s'", pid, key, k.c_str());
      lastPid = pid;
      store.scenePid = pid;
      store.sceneKey = k;
      if (mode == Mode::Idle) store.publishLive();  // reach this exact process, however it's named
    }
    if (k == sceneKey) { checkLive(); return; }
    sceneKey = k; sceneName.clear();
    if (k.empty()) return;
    char name[256] = {0};
    vr::EVRApplicationError e;
    vr::VRApplications()->GetApplicationPropertyString(key, vr::VRApplicationProperty_Name_String, name, sizeof name, &e);
    sceneName = name[0] ? name : k.rfind("exe.", 0) == 0 ? k.substr(4) : k;
    bool isNew = !store.apps.count(k);
    AppProfile& p = store.apps[k];
    p.name = sceneName;
    logf("scene app: %s (%s)%s", k.c_str(), sceneName.c_str(), isNew ? " [new]" : "");
    checkLive();
    // Global default reaches binding-route games we haven't touched (takes effect on their next launch).
    if (!driverOn && !p.live && !p.override_global && !store.global.zero() && !p.managed) {
      std::string err;
      if (!store.apply(k, &err).empty()) setStatus("Default offsets set up for " + sceneName + ". They apply next time it launches.");
    }
    store.save();
  }

  bool sceneLive() const { return !sceneKey.empty() && driverOn; }

  // With the driver running, this game gets live offsets: drop any offset left in its binding.
  void checkLive() {
    if (!sceneLive()) return;
    AppProfile& p = store.apps[sceneKey];
    if (p.live && !p.managed) return;
    p.live = true;
    store.restoreBinding(sceneKey);
    store.publishLive();
    store.save();
    logf("%s: live offsets through the driver add-on", sceneKey.c_str());
  }

  // What the running game is using right now, including a hand that's being moved.
  HandPair appliedNow() const {
    if (mode == Mode::Placing && live) return work;
    return sceneKey.empty() ? store.global : store.effective(sceneKey);
  }

  // ---------------- dashboard
  DashModel dashModel() {
    DashModel m;
    m.game = sceneKey.empty() ? "" : sceneName;
    m.live = sceneKey.empty() ? LiveState::NoGame : sceneLive() ? LiveState::Live : LiveState::NextLaunch;
    HandPair a = appliedNow();
    bool custom = !sceneKey.empty() && store.apps.count(sceneKey) && store.apps.at(sceneKey).override_global;
    Badge badge = sceneKey.empty() ? Badge::AllGamesDefault : custom ? Badge::GameCustom : Badge::GlobalDefault;
    m.cards[0].applied = a.left; m.cards[1].applied = a.right;
    for (int h = 0; h < 2; ++h) {
      m.cards[h].badge = badge;
      m.cards[h].ghostMatched = store.ghostMatched[h];
      m.ghostBase[h] = store.ghostBase(h);
    }
    m.saveForGame = saveForGame && !sceneKey.empty();
    m.gameHasCustom = custom;
    m.needsMatch = m.live != LiveState::Live && !store.ghostMatched[0] && !store.ghostMatched[1];
    m.maxCm = (int)std::lround(store.max_pos * 100);
    if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
    fx.apply(m);
    m.armed = mode == Mode::Armed;
    m.fine = fineAdjust && mode == Mode::Idle;
    m.fineBig = fineBig;
    m.hint = nudgeHint(fx.hover, fineBig);
    return m;
  }

  double secondsSinceStart() const { return std::chrono::duration<double>(Clock::now() - clockStart).count(); }
  void syncDriftStatus() {
    if (stickDrift.statusSerial == driftStatusSeen) return;
    driftStatusSeen = stickDrift.statusSerial;
    if (stickDrift.status.empty()) statusUntil = {};
    else setStatus(stickDrift.status, stickDrift.statusKind == 1 ? Good : stickDrift.statusKind == 2 ? Warn : Info, 8);
  }
  // A step of the stick check, in the log. When it's found something, what it said about each stick and where the check's
  // samples went (0.6.4), so what a real stick did can be read afterwards.
  void logDriftStep() {
    logf("stick drift: step %d", stickDrift.step());
    if (stickDrift.step() != 4) return;
    const DriftModel m = stickDrift.model();
    for (int h = 0; h < 2; ++h) {
      if (!m.sticks[h].checked || !m.sticks[h].present) continue;
      std::string all = m.sticks[h].verdict;
      for (const std::string& l : m.sticks[h].lines) all += " | " + l;
      logf("stick drift: %s stick: %s", h ? "right" : "left", all.c_str());
    }
    if (!stickDrift.lastSamples.empty()) logf("stick drift: samples in %s", stickDrift.lastSamples.c_str());
  }
  // Every loop: the stick drift page's check moves on from what the driver heard, and what's saved reaches the driver.
  void tickDrift() {
#if !UTMTFTM_STICK_DRIFT
    return;  // not in this build (CMakeLists)
#endif
    fhlive::Shared* shm = platform::mapLive();
    const bool showing = page == DashPage::Drift && panelShowing();
    const int stepWas = stickDrift.step();
    stickDrift.tick(shm ? &shm->drift : nullptr, handSerial, handFrame, showing, secondsSinceStart());
    // While it's showing, the sticks move live on it: looked at ten times a second, and redrawn when they've moved (the key
    // says when), rather than the page's usual five.
    if (showing && Clock::now() - driftPokeAt > std::chrono::milliseconds(100)) { driftPokeAt = Clock::now(); dashPoke = true; }
    if (stickDrift.step() != stepWas) {
      logDriftStep();
      dashForce = true;
    }
    syncDriftStatus();
    // On a Frame, with only Frame controllers, the page isn't there to be on.
    if (page == DashPage::Drift && stickDrift.hidden()) { stickDrift.leave(); page = DashPage::Decaf; dashForce = true; }
  }

  // ---------------- lying down
  // A Frame that's streaming from a PC runs Steam Link as its scene app. The PC's copy turns the game there, so this one
  // stands aside, as UTMTFTM's hands already do. (lie-test4 tried it the other way round, the Frame turning and the PC
  // standing aside, so the Frame's dashboard and the PC's would share one turned room. I got the black swinging picture
  // again: while streaming, the Frame's play space kept moving and its copy turned the world anew ten times a second.)
  bool lieStandAside() const {
#ifdef _WIN32
    return false;
#else
    return sceneRaw.rfind("vrlink.", 0) == 0;
#endif
  }

  // The headset as the driver saw it, before any turn, and SteamVR's play space, which it keeps level.
  lie::Input lieInput() {
    lie::Input in;
    in.now = secondsSinceStart();
    in.on = store.lieOn;
    in.standAside = lieStandAside();
    in.driverReady = Store::lieReady();
    in.dashUp = vr::VROverlay()->IsDashboardVisible();
    in.eyeM = store.lieEyeCm() / 100.f;
    vr::TrackedDevicePose_t hmd{};
    vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0, &hmd, 1);
    in.headValid = hmd.bPoseIsValid && hmd.bDeviceIsConnected && hmd.eTrackingResult == vr::TrackingResult_Running_OK && Store::lieHead(in.head);
    const M rawToStanding = vr::VRSystem()->GetRawZeroPoseToStandingAbsoluteTrackingPose();
    const M seatedToStanding = vr::VRSystem()->GetSeatedZeroPoseToStandingAbsoluteTrackingPose();
    in.haveSpace = finite(rawToStanding) && finite(seatedToStanding);
    in.standing = inv(rawToStanding);
    in.seated = mul(in.standing, seatedToStanding);
    in.recentered = lieRecentered;
    lieRecentered = false;
    return in;
  }

  void lieAct(const lie::Action& a) {
    if (!a.any()) return;
    lieActedAt = Clock::now();
    dashPoke = true;
    if (a.setTurn) {
      lieSend.take(a);
      liePublish();
    }
    if (a.setSeated) {
      // Level, so SteamVR keeps it as given: seated games have you at their middle.
      vr::IVRChaperoneSetup* S = vr::VRChaperoneSetup();
      bool ok = false;
      if (S) {
        S->RevertWorkingCopy();
        // The working copy starts from SteamVR's saved file, which on the Frame can be behind the live standing play space.
        // Committing that moved it, the Frame's tracking reset it, and that read as a recenter ten times a second (the
        // Frame, 29 November). So the live one goes back in exactly as it is.
        if (finite(a.standing) && lie::len(lie::col(a.standing, 1)) > 0.5f) S->SetWorkingStandingZeroPoseToRawTrackingPose(&a.standing);
        S->SetWorkingSeatedZeroPoseToRawTrackingPose(&a.seated);
        ok = S->CommitWorkingCopy(vr::EChaperoneConfigFile_Live);
      }
      if (!ok) logf("lying down: SteamVR didn't take the seated play space");
    }
    if (a.recenter) lieRecenterAt = Clock::now() + std::chrono::milliseconds(150);  // once the driver's stopped turning
    if (a.setTurn && a.turnOn) logf("lying down: %s: the world turned %.0f degrees, eyes at %.2f m", a.why, lie::tiltDeg(a.turn), store.lieEyeCm() / 100.0);
    else if (a.setTurn) logf("lying down: %s: the world as it is%s", a.why, a.recenter ? ", and SteamVR recenters from the real head" : "");
    else logf("lying down: %s%s", a.why, a.recenter ? ": SteamVR recenters from the real head" : "");
    if (a.setTurn && lieSend.held()) logf("lying down: room view is showing, so the game stays upright until it closes");
  }

  void liePublish() {
    Store::publishLie(lieSend.driverOn(), lieSend.turn);
    lieTurnedSeen = Store::lieTurnedCount();
    lieTurnedAt = Clock::now();
    lieStuck = false;
  }

  // Room view shows your real room from where SteamVR thinks your head is, so while it shows the game goes back upright
  // (lie::Send). SteamVR's compositor says when it opens and closes.
  void setLieRoomView(bool shown) {
    if (shown == lieSend.roomView) return;
    const bool tell = lieSend.setRoomView(shown);
    if (tell) liePublish();
    dashPoke = true;
    logf("lying down: room view %s%s", shown ? "opened" : "closed",
         !tell ? "" : shown ? ": the game goes upright while it shows" : ": the game turns back");
  }

  void tickLie() {
    Store::lieBeat();  // still here: the driver drops a turn a few seconds after this stops
    if (lieRecenterAt != Clock::time_point{} && Clock::now() >= lieRecenterAt) {
      lieRecenterAt = {};
      if (vr::IVRChaperone* C = vr::VRChaperone()) {
        C->ResetZeroPose(vr::TrackingUniverseStanding);
        C->ResetZeroPose(vr::TrackingUniverseSeated);
      }
      lieActedAt = Clock::now();
    }
    if (Clock::now() - lieLastTick < std::chrono::milliseconds(100)) return;
    lieLastTick = Clock::now();
    lieIn = lieInput();
    lieAct(lieMc.step(lieIn));
    if (store.lieTurned != lieMc.engaged()) {
      store.lieTurned = lieMc.engaged();  // so after a crash the next start knows to recenter once
      store.save();
      dashPoke = true;
    }
    // A Steam Frame's dashboard open over Steam Link: the driver holds the turn back meanwhile (vrlinkdash.h).
    const bool frameDash = Store::lieRemoteDash();
    if (frameDash != lieFrameDashSeen) {
      lieFrameDashSeen = frameDash;
      dashPoke = true;
      if (lieMc.engaged()) logf("lying down: the Frame's dashboard %s", frameDash ? "opened: the game goes upright while it's open" : "shut: the game turns back");
    }
    // Turned, the headset tracking, and the driver's count not moving: its poses reach SteamVR some way the hook can't see.
    if (lieMc.engaged() && !lieSend.held() && !frameDash && lieIn.headValid) {
      const uint64_t n = Store::lieTurnedCount();
      if (n != lieTurnedSeen) { lieTurnedSeen = n; lieTurnedAt = Clock::now(); if (lieStuck) { lieStuck = false; dashPoke = true; } }
      else if (!lieStuck && Clock::now() - lieTurnedAt > std::chrono::seconds(3)) {
        lieStuck = true;
        dashPoke = true;
        logf("lying down: turned, but no headset poses have come through the driver for 3 seconds");
      }
    } else if (lieStuck) {
      lieStuck = false;
      dashPoke = true;
    }
  }

  // Leaving: stop turning before SteamVR or we are gone.
  void lieLeave() {
    if (!lieMc.engaged()) return;
    lieAct(lieMc.leave(lieIn));
    store.lieTurned = false;
    store.save();
  }

  void setLieOn(bool on) {
    if (store.lieOn == on) return;
    store.lieOn = on;
    store.save();
    logf("lying down: switched %s", on ? "on" : "off");
    // Switched on while lying: it turns as soon as the dashboard shuts, so you don't have to recenter as well.
    if (on && lieIn.headValid && lie::lying(lieIn.head, lie::col(lieIn.standing, 1))) lieMc.turnWhenShut();
  }

  LieModel lieModel() {
    LieModel m;
    m.game = sceneKey.empty() ? "" : sceneName;
    m.live = sceneKey.empty() ? LiveState::NoGame : LiveState::Live;
    m.on = store.lieOn;
    switch (lieMc.state(lieIn)) {
      case lie::State::Off: m.show = LieShow::Off; break;
      case lie::State::WaitUpright: m.show = LieShow::WaitUpright; break;
      case lie::State::WaitLying: m.show = LieShow::WaitLying; break;
      case lie::State::On: m.show = LieShow::On; break;
      case lie::State::StandAside: m.show = LieShow::StandAside; break;
      case lie::State::NeedsRestart: m.show = LieShow::NeedsRestart; break;
      case lie::State::NoHead: m.show = LieShow::NoHead; break;
    }
    if (m.show == LieShow::On && lieSend.held()) m.show = LieShow::RoomView;
    if (m.show == LieShow::On && Store::lieRemoteDash()) m.show = LieShow::FrameDash;
    m.standing = store.lieStanding;
    m.eyeCm = store.lieEyeCm();
    m.facePending = lieMc.turnPending();
#ifndef _WIN32
    m.frame = true;
#endif
    if (lieStuck) {
      m.status = "Headset movement does not reach the UTMTFTM driver here, so the game cannot turn. Switch it off.";
      m.statusWarn = true;
    }
    if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
    m.hover = fx.hover;
    m.down = fx.down;
    return m;
  }

  DecafModel decafModel() {
    DecafModel m;
    m.sticksSwitch = !stickDrift.hidden();
    m.game = sceneKey.empty() ? "" : sceneName;
    m.live = sceneKey.empty() ? LiveState::NoGame : LiveState::Live;
    m.level = store.decafLevel(sceneKey);
    m.saveForGame = saveForGame && !sceneKey.empty();
    m.gameHasOwn = !sceneKey.empty() && store.decafOwn(sceneKey);
    m.ready = Store::decafReady();
    m.pointHand = store.dashPointHand;
    m.strength = store.decafPct(sceneKey);
    // A game that weights your hands, or smooths aim, itself (input/hand_weights.json): Decaf adds to it, so the page says so.
    // Solid ones say so plainly; "players" ones say may, with a yellow lamp (my two tiers, 14 November).
    const std::string weight = sceneKey.empty() ? "" : store.handWeight(sceneKey);
    m.weightMaybe = !weight.empty() && !store.handWeightSolid(sceneKey);
    if (weight == "weighted" && !m.weightMaybe)
      m.weightNote = sceneName + " gives your hands weight of its own, and Decaf adds to it." +
                     (store.decafLightStart(sceneKey) ? " It starts at " + std::to_string(m.strength) + "% here." : "");
    else if (weight == "weighted")
      m.weightNote = "Players say " + sceneName + " may add weight to the hands itself. If Decaf feels late here, try a lower strength.";
    else if (weight == "smooths" && !m.weightMaybe)
      m.weightNote = sceneName + " can smooth or steady your aim itself. Both at once can feel late: try one, then the other.";
    else if (weight == "smooths")
      m.weightNote = "Players say " + sceneName + " may smooth the aim itself. If Decaf feels late here, try it off.";
    for (int h = 0; h < 2; ++h) {
      float raw = 0, out = 0;
      if (!sceneKey.empty() && Store::decafShake(h, raw, out)) m.hands[h] = {true, raw, out};
    }
    if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
    m.hover = fx.hover;
    m.down = fx.down;
    return m;
  }

  // A step tapped. Saved the way the page's Save for says, and live straight away.
  void setDecaf(int level) {
    const char* name = decafName(level);
    if (saveForGame && !sceneKey.empty()) {
      AppProfile& p = store.apps[sceneKey];
      if (p.name.empty()) p.name = sceneName;
      p.decaf = level;
    } else {
      store.decafAll = level;
      // "All games" includes the game you're in, the same as offsets.
      if (!sceneKey.empty() && store.apps.count(sceneKey)) store.apps[sceneKey].decaf = -1;
    }
    store.save();
    store.publishDecaf();
    const std::string where = saveForGame && !sceneKey.empty() ? "for " + sceneName : "for every game";
    if (!Store::decafReady()) setStatus(std::string("Saved ") + name + " " + where + ". SteamVR needs restarting once before it works.", Warn, 10);
    else if (level == 0) setStatus("Decaffeinate off " + where + ". Hands are exactly as tracked.", Good);
    else if (sceneKey.empty()) setStatus(std::string(name) + " " + where + ". It starts working once a game is running.", Good);
    else setStatus(std::string(name) + " " + where + ". Your aim steadies straight away.", Good);
  }

  // How much of the step: the Decaf page's slider (MMeNDtal's fine tune idea). While the
  // laser drags it, the hands follow live and nothing's written; letting go saves it, the way Save for says.
  // The UI volume, from the Settings page's slider. While the laser drags it nothing is written; letting go saves it and
  // plays the tick at the new level.
  void setUiVolume(int pct, bool save) {
    store.uiVolume = std::clamp(pct, 0, 100);
    uisound::setVolume(store.uiVolume);
    dashPoke = true;
    if (!save) return;
    store.save();
    uisound::play();
    setStatus(store.uiVolume ? "UI sound at " + std::to_string(store.uiVolume) + "%." : "UI sound off.", Good);
  }

  void setDecafPct(int pct, bool save) {
    store.setDecafPct(sceneKey, sceneName, pct, saveForGame && !sceneKey.empty());
    store.publishDecaf();
    dashPoke = true;
    if (!save) return;
    store.save();
    const std::string where = saveForGame && !sceneKey.empty() ? "for " + sceneName : "for every game";
    setStatus(std::string(decafName(store.decafLevel(sceneKey))) + " at " + std::to_string(pct) + "% " + where +
              (pct < 100 ? ". Small moves come through sooner." : pct > 100 ? ". Steadier, and slow moves a little later." : ", as tested."), Good);
  }

  // With no game running, SteamVR can show this panel without reporting the dashboard as visible, so ask about the panel too.
  bool panelShowing() const { return vr::VROverlay()->IsDashboardVisible() || vr::VROverlay()->IsOverlayVisible(dash); }

  // The first image is drawn straight away, shown or not, so the panel can never open blank. After that only when
  // it's on screen, or the laser is on it.
  void refreshDashboard() {
    // The driver measures the shake only while the Decaf page is up to show it.
    const bool meter = page == DashPage::Decaf && panelShowing();
    if (meter != decafMeter) { decafMeter = meter; Store::decafMeasure(meter); }
    bool first = dashDrawn.empty();
    if (!first && !dashPoke && !panelShowing()) { dashForce = true; return; }
    // SteamVR can take a new image without showing it until the one after, so a change that stops there gets sent twice.
    // Without this, a tap showed nothing until the laser moved.
    if (dashSettleAt != Clock::time_point{} && Clock::now() >= dashSettleAt) {
      dashSettleAt = {};
      upload(dash, dashCv);
    }
    if (!dashForce && !dashPoke && Clock::now() - lastDashCheck < std::chrono::milliseconds(200)) return;
    lastDashCheck = Clock::now();
    dashPoke = false;
    std::string key;
    bool drawn = false;
    if ((page == DashPage::Bindings || page == DashPage::Combos) && bindings.loaded() && bindings.guided(page))
      guarded([&] {
        syncBindings();
        // Flashing buttons: six steps round each 1.2 s, and only while it's on screen with something flashing.
        double phase = 0;
        if (bindings.guideFlashing(page)) {
          const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - clockStart).count();
          phase = double((ms % 1200) / 200) / 6.0;
        }
        GuideModel m = bindings.guideModel(page, fx.hover, fx.down, phase);
        m.live = sceneKey.empty() ? LiveState::NoGame : sceneLive() ? LiveState::Live : LiveState::NextLaunch;
        if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
        key = guideKey(m);
        if (!dashForce && key == dashDrawn) { drawn = true; return; }
        drawGuide(dashCv, m, buttons);
        drawn = true;
      });
    else if (page == DashPage::Bindings)
      guarded([&] {
        syncBindings();
        BindModel m = bindings.model(fx.hover, fx.down);
        m.live = sceneKey.empty() ? LiveState::NoGame : sceneLive() ? LiveState::Live : LiveState::NextLaunch;
        m.status.clear();
        m.statusWarn = m.statusGood = false;
        if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
        key = bindKey(m);
        if (!dashForce && key == dashDrawn) { drawn = true; return; }
        drawBindings(dashCv, m, buttons);
        drawn = true;
      });
    else if (page == DashPage::Combos)
      guarded([&] {
        syncBindings();
        ComboModel m = bindings.comboModel(fx.hover, fx.down);
        m.live = sceneKey.empty() ? LiveState::NoGame : LiveState::NextLaunch;
        m.status.clear();
        m.statusWarn = m.statusGood = false;
        if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
        key = comboKey(m);
        if (!dashForce && key == dashDrawn) { drawn = true; return; }
        drawCombos(dashCv, m, buttons);
        drawn = true;
      });
    else if (page == DashPage::Recorded)
      guarded([&] {
        syncBindings();
        RecordedModel m = bindings.recordedModel(fx.hover, fx.down);
        m.live = sceneKey.empty() ? LiveState::NoGame : LiveState::Live;
        m.status.clear();
        m.statusWarn = m.statusGood = false;
        if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
        key = recordedKey(m);
        if (!dashForce && key == dashDrawn) { drawn = true; return; }
        drawRecorded(dashCv, m, buttons);
        drawn = true;
      });
    else if (page == DashPage::Settings) {
      syncAutoStart();
      SettingsModel m;
      m.autoStart = autoStart;
#ifndef _WIN32
      m.frame = true;
#endif
      m.game = sceneKey.empty() ? "" : sceneName;
      m.live = sceneKey.empty() ? LiveState::NoGame : LiveState::Live;
      m.uiVolume = store.uiVolume;
      if (Clock::now() < statusUntil) { m.status = status; m.statusGood = statusGood; }
      m.hover = fx.hover;
      m.down = fx.down;
      key = settingsKey(m);
      if (!dashForce && key == dashDrawn) return;
      drawSettings(dashCv, m, buttons);
      drawn = true;
    }
    else if (page == DashPage::Quit) {
      syncAutoStart();
      QuitModel m;
      m.autoStart = autoStart;
      m.game = sceneKey.empty() ? "" : sceneName;
      m.live = sceneKey.empty() ? LiveState::NoGame : sceneLive() ? LiveState::Live : LiveState::NextLaunch;
#ifndef _WIN32
      m.frame = true;
#endif
      if (Clock::now() < statusUntil) m.status = status;
      m.hover = fx.hover;
      m.down = fx.down;
      key = quitKey(m);
      if (!dashForce && key == dashDrawn) return;
      drawQuit(dashCv, m, buttons);
      drawn = true;
    }
    else if (page == DashPage::Update) {
      syncAutoStart();
      UpdateModel m = updateModel();
      key = updateKey(m);
      if (!dashForce && key == dashDrawn) return;
      drawUpdate(dashCv, m, buttons);
      drawn = true;
    }
    else if (page == DashPage::Drift) {
      DriftModel m = stickDrift.model();
      m.game = sceneKey.empty() ? "" : sceneName;
      m.live = sceneKey.empty() ? LiveState::NoGame : LiveState::Live;
      if (Clock::now() < statusUntil) { m.status = status; m.statusWarn = statusWarn; m.statusGood = statusGood; }
      m.hover = fx.hover;
      m.down = fx.down;
      key = driftKey(m);
      if (!dashForce && key == dashDrawn) return;
      drawDrift(dashCv, m, buttons);
      drawn = true;
    }
    else if (page == DashPage::Lie) {
      LieModel m = lieModel();
      key = lieKey(m);
      if (!dashForce && key == dashDrawn) return;
      drawLie(dashCv, m, buttons);
      drawn = true;
    }
    else if (page == DashPage::Decaf) {
      DecafModel m = decafModel();
      key = decafKey(m);
      if (!dashForce && key == dashDrawn) return;
      drawDecaf(dashCv, m, buttons);
      drawn = true;
    }
    if (drawn && key == dashDrawn && !dashForce) return;
    if (!drawn) {
      DashModel m = dashModel();
      key = dashKey(m);
      if (handLogRev != gripHandRev()) {
        handLogRev = gripHandRev();
        logf("hands on the page: from %s", gripHandFrom().c_str());
      }
      if (!dashForce && key == dashDrawn) return;
      drawDashboard(dashCv, m, buttons);
    }
    if (!upload(dash, dashCv)) { dashForce = true; return; }  // SteamVR refused it: try again next tick
    if (first) logf("panel image ready");
    dashDrawn = key;
    dashForce = false;
    dashSettleAt = Clock::now() + std::chrono::milliseconds(70);
  }

  // A greyed button was tapped: say why instead of doing nothing.
  void explainGreyed(const std::string& id) {
    if (id == "reset_left" || id == "reset_right")
      setStatus(std::string(id == "reset_left" ? "Left" : "Right") + " hand has no offset, so there's nothing to reset.");
    else if (id == "scope_game") setStatus("Start a game to save offsets for that game only.");
    else if (id == "lie_face") setStatus("Switch it on first.");
    else if (id == "autostart_on" || id == "autostart_off") setStatus("SteamVR doesn't have UTMTFTM on its list. Install UTMTFTM again to add it.");
    else if (id == "lie_cm_m") setStatus("At the lower limit.");
    else if (id == "lie_cm_p") setStatus("At the upper limit.");
    else setStatus("Not available right now.");
  }

  void onClick(double x, double y) {
    fx.release();
    dashPoke = true;
    if (const Button* hb = hitButton(buttons, x, y)) {
      const std::string id = hb->id;  // copy: buttons are rebuilt on the next draw
      logf("click %s%s", id.c_str(), hb->enabled ? "" : " (greyed)");
      if (id != "ui_volume") uisound::play();  // the volume slider plays at its new level, below
      // A newer version: its page, from any page's header, and back to where you were.
      if (id == "update_open") {
        if (page != DashPage::Update) beforeUpdate = page;
        page = DashPage::Update;
        statusUntil = {};
        dashForce = true;
        return;
      }
      if (page == DashPage::Update) {
        if (id == "update_go" && hb->enabled) updater.install();
        else if (id == "update_close") page = beforeUpdate;
        if (id == "update_go" || id == "update_close") { dashForce = true; return; }
      }
      // Close, from any page's header or from Settings: asks once, on a page that has Restart beside it.
      if (id == "close" || id == "settings_close") {
        if (page != DashPage::Quit) beforeQuit = page;
        if (page == DashPage::Drift) stickDrift.leave();  // a check part way through stops, as it does for another tab
        page = DashPage::Quit;
        statusUntil = {};
        dashForce = true;
        return;
      }
      if (id == "settings_restart" || id == "quit_restart") { askRestart(); dashForce = true; return; }
      if (id == "quit_close") { quit = true; logf("closed from the dashboard"); return; }
      if (id == "quit_stay") { page = beforeQuit; statusUntil = {}; dashForce = true; return; }
      // Settings, behind the gear: the UI volume, saved for every game, Restart and Close, and starting with SteamVR.
      if (id == "settings_open") {
        page = DashPage::Settings;
        statusUntil = {};
        dashForce = true;
        return;
      }
      if (page == DashPage::Settings && hb->enabled && (id == "autostart_on" || id == "autostart_off")) {
        setAutoStart(id == "autostart_on");
        dashForce = true;
        return;
      }
      if (page == DashPage::Settings && id == "ui_volume") {
        if (const Button* s = findButton(buttons, id)) setUiVolume(sliderValue(*s, x, 0, 100, 5), true);
        dashForce = true;
        return;
      }
      if (id == "macro_back") {
        page = DashPage::Combos;
        statusUntil = {};
        dashForce = true;
        return;
      }
      // The Decaf tab's two pages, and stick drift's own buttons.
      if (id == "decaf_part_hands" || id == "decaf_part_sticks" || (page == DashPage::Drift && id.rfind("drift_", 0) == 0)) {
        if (id == "decaf_part_hands") { stickDrift.leave(); page = DashPage::Decaf; statusUntil = {}; }
        else if (id == "decaf_part_sticks") { page = DashPage::Drift; statusUntil = {}; }
        else {
          // A tap can move the check on too (Check, Skip, Cancel), and the loop only logs the steps it moves itself.
          const int was = stickDrift.step();
          stickDrift.click(id, secondsSinceStart());
          if (stickDrift.step() != was) logDriftStep();
        }
        syncDriftStatus();
        dashForce = true;
        return;
      }
      if (page == DashPage::Drift && id.rfind("page_", 0) == 0) stickDrift.leave();  // another tab: a check part way through stops
      if (page != DashPage::Hands && page != DashPage::Decaf && page != DashPage::Drift && page != DashPage::Lie && page != DashPage::Settings && page != DashPage::Quit && id.rfind("page_", 0) != 0) {
        const bool combos = page == DashPage::Combos, rec = page == DashPage::Recorded;
        const bool guide = (page == DashPage::Bindings || combos) && bindings.loaded() && bindings.guided(page);
        guarded([&] {
          if (id == "guide_on") bindings.setGuided(page == DashPage::Recorded ? DashPage::Combos : page, true);
          else if (guide) { if (hb->enabled) bindings.guideClick(page, id); }
          else if (rec) { if (hb->enabled) bindings.recordedClick(id); else bindings.recordedClickGreyed(id); }
          else if (combos) { if (hb->enabled) bindings.comboClick(id); else bindings.comboClickGreyed(id); }
          else if (hb->enabled) bindings.click(id);
          else bindings.clickGreyed(id);
        });
        if (bindings.statusSerial != bindStatusSeen) {
          bindStatusSeen = bindings.statusSerial;
          setStatus(bindings.status, bindings.statusKind);
        }
        std::string name;
        if (rec && bindings.recordedWantsName(&name)) {
          bindings.recordedSetName("");
          keyboardFor = name;
          vr::EVROverlayError ke = vr::VROverlay()->ShowKeyboardForOverlay(dash, vr::k_EGamepadTextInputModeNormal, vr::k_EGamepadTextInputLineModeSingleLine, 0, "Name this macro", 40, name.c_str(), 0);
          if (ke != vr::VROverlayError_None) logf("keyboard: %s", vr::VROverlay()->GetOverlayErrorNameFromEnum(ke));
        }
        syncInput();
        dashForce = true;
        return;
      }
      if (!hb->enabled) { explainGreyed(id); return; }
      if (id == "page_hands") { page = DashPage::Hands; statusUntil = {}; guarded([&] { if (bindings.loaded()) bindings.recordedClick("macro_leave"); }); }
      else if (id == "page_bindings") { page = DashPage::Bindings; statusUntil = {}; guarded([&] { syncBindings(); bindings.recordedClick("macro_leave"); }); }
      else if (id == "page_combos") { page = DashPage::Combos; statusUntil = {}; guarded([&] { syncBindings(); bindings.recordedClick("macro_leave"); }); }
      else if (id == "page_recorded") { page = DashPage::Recorded; statusUntil = {}; guarded([&] { syncBindings(); }); }
      else if (id == "page_lie") { page = DashPage::Lie; statusUntil = {}; guarded([&] { if (bindings.loaded()) bindings.recordedClick("macro_leave"); }); }
      else if (id == "lie_on" || id == "lie_off") setLieOn(id == "lie_on");
      else if (id == "lie_sit" || id == "lie_stand") { store.lieStanding = id == "lie_stand"; store.save(); }
      else if (id == "lie_cm_m" || id == "lie_cm_p") {
        int& cm = store.lieStanding ? store.lieStandCm : store.lieSitCm;
        cm = lie::clampCm(cm + (id == "lie_cm_p" ? lie::kStepCm : -lie::kStepCm));
        store.save();
      }
      else if (id == "lie_face") { lieMc.turnWhenShut(); logf("lying down: Face forward, when the dashboard shuts"); }
      else if (id == "page_decaf") { page = DashPage::Decaf; statusUntil = {}; guarded([&] { if (bindings.loaded()) bindings.recordedClick("macro_leave"); }); }
      else if (id.rfind("decaf_", 0) == 0 && id.size() == 7 && id[6] >= '0' && id[6] < '0' + kDecafSteps) setDecaf(id[6] - '0');
      else if (id == "decaf_use_global") {
        if (!sceneKey.empty() && store.apps.count(sceneKey)) store.apps[sceneKey].decaf = store.apps[sceneKey].decafPct = -1;
        store.save();
        store.publishDecaf();
        setStatus(std::string("Back on the all-games step: ") + decafName(store.decafAll) + " at " + std::to_string(store.decafPct(sceneKey)) + "%" +
                  (store.decafLightStart(sceneKey) ? ", the lighter start for a game that weights your hands." : "."), Good);
      }
      else if (id == "decaf_strength") {
        if (const Button* s = findButton(buttons, id)) setDecafPct(sliderValue(*s, x, kDecafMinPct, kDecafMaxPct, 5), true);
      }
      else if (id == "fine_toggle") { fineAdjust = !fineAdjust; statusUntil = {}; }
      else if (id == "fine_small") fineBig = false;
      else if (id == "fine_big") fineBig = true;
      else if (id.rfind("nudge_", 0) == 0) nudge(id);
      else if (id == "scope_game") { saveForGame = true; setStatus("Saving for this game only."); }
      else if (id == "scope_global") { saveForGame = false; setStatus("Saving for all games."); }
      else if (id == "cancel_armed") { mode = Mode::Idle; in.release(); setStatus("Cancelled. Nothing changed."); }
      else if (id == "place_left") beginPlacing({0});
      else if (id == "place_right") beginPlacing({1});
      else if (id == "place_both") beginPlacing({0, 1});
      else if (id == "match") beginMatch();
      else if (id == "reset_left" || id == "reset_right") resetHand(id == "reset_left" ? 0 : 1);
      else if (id.rfind("lim_", 0) == 0) {
        store.max_pos = std::stoi(id.substr(4)) / 100.f; store.save();
        setStatus("Max distance set to " + id.substr(4) + " cm.", Good);
      }
      else if (id == "use_global") {
        store.apps[sceneKey].override_global = false;
        commitOffsets(sceneKey, store.global, false);
      }
      dashForce = true;
    }
  }

  // One tap on a fine adjust arrow, saved to the chosen scope like anything else on this page. The number on the page changes
  // and the hint says what it did, so the only thing worth saying is when it didn't.
  void nudge(const std::string& id) {
    int h = 0, axis = 0, dir = 0;
    if (!parseNudge(id, h, axis, dir)) return;
    HandPair p = appliedNow();
    Offset& o = h == 0 ? p.left : p.right;
    bool limited = false;
    const Offset next = nudged(o, axis, dir, fineBig ? 0.01f : 0.001f, fineBig ? 5.f : 1.f, store.max_pos, &limited);
    if (limited) {
      setStatus("That's the " + std::to_string((int)std::lround(store.max_pos * 100)) + " cm limit. Raise Max distance to go further.", Warn);
      return;
    }
    o = next;
    commitOffsets(saveForGame ? sceneKey : "", p, true);
    if (!statusWarn) statusUntil = {};
    logf("fine adjust %s: %s", h ? "right" : "left", friendlyOffset(o).c_str());
  }

  // Reset one hand of what's applied now, saved to the chosen scope.
  void resetHand(int h) {
    HandPair p = appliedNow();
    (h == 0 ? p.left : p.right) = Offset{};
    commitOffsets(saveForGame ? sceneKey : "", p, true);
    if (!statusWarn) setStatus(std::string(h == 0 ? "Left" : "Right") + " hand reset" + (sceneLive() ? ". Live in game." : "."), Good);
  }

  // Save offsets for this game (app non-empty) or for all games, then apply them.
  void commitOffsets(const std::string& app, const HandPair& hp, bool asOverride) {
    if (!app.empty()) {
      AppProfile& p = store.apps[app];
      if (asOverride) { p.override_global = true; p.hands = hp; }
      if (p.name.empty()) p.name = sceneName;
      if (p.live || driverOn || (app == sceneKey && sceneLive())) {
        p.live = true;
        store.restoreBinding(app);
        store.publishLive();
        setStatus("Saved for " + p.name + ". Live in game.", Good);
      } else {
        std::string err, r = store.apply(app, &err);
        if (err.empty()) setStatus("Saved for " + p.name + ". Applies next time it launches.", Good);
        else setStatus("Could not save: " + err, Warn);
      }
    } else {
      store.global = hp;
      // "All games" includes the game you're in: drop its own offsets so it uses the default too.
      if (!sceneKey.empty() && store.apps.count(sceneKey)) store.apps[sceneKey].override_global = false;
      store.publishLive();
      for (auto& [k, p] : store.apps) {
        if (p.override_global) continue;
        if (p.live || driverOn) { store.restoreBinding(k); continue; }
        if (p.managed || !hp.zero()) { std::string e; store.apply(k, &e); }
      }
      setStatus("Saved as the default for all games.", Good);
    }
    store.save();
  }

  // ---------------- placement / matching session
  void beginSession(std::vector<Step> s) {
    steps = std::move(s); si = 0;
    fineAdjust = false;
    placingFor = (saveForGame && !sceneKey.empty()) ? sceneKey : "";
    live = sceneLive();
    start = work = appliedNow();
    for (int h = 0; h < 2; ++h) { startBase[h] = workBase[h] = store.ghost[h]; startMatched[h] = workMatched[h] = store.ghostMatched[h]; }
    anyPlace = anyMatch = false;
    for (auto& st : steps) (st.match ? anyMatch : anyPlace) = true;
    held = animating = false;
    placeButtons.begin();
    mode = Mode::Armed;
    dashForce = true;
  }

  void beginPlacing(std::vector<int> hands) {
    std::vector<Step> s;
    bool matchQueued = false;
    bool needGhost = !sceneLive() && !sceneKey.empty();  // live games move the real hand; with no game there's no hand to match
    for (int h : hands) {
      // The ghost must start on the game's own hand: match it first if neither hand has been matched.
      if (needGhost && !store.ghostMatched[h] && !store.ghostMatched[1 - h] && !matchQueued) { s.push_back({h, true}); matchQueued = true; }
      s.push_back({h, false});
    }
    beginSession(s);
  }

  void beginMatch() { beginSession({{0, true}, {1, true}}); }

  Offset baseFor(int h) const { return ghostBaseFor(workBase, workMatched, h); }

  void startStep() {
    held = animating = movedOnce = false;
    planeValid = false;
    if (handMeshFor != fit() || handMeshRev != gripHandRev()) {
      handMeshRev = gripHandRev();
      const V3* j = gripHandSkeleton(fit() == 0);
      std::copy(j, j + 31, joints);
      handMesh = gripHandMesh(fit() == 0);
      handMeshFor = fit();
    }
    // a match step starts from the current best guess (mirror of the other hand if that one is matched)
    if (step().match && !workMatched[fit()]) workBase[fit()] = baseFor(fit());
    vr::VROverlay()->ShowOverlay(ghost);
    vr::VROverlay()->ShowOverlay(hint);
    panelDrawn.clear();
  }

  // The first grab or No offset of a session: from here on the game doesn't see the buttons until it ends.
  void takeButtons(const char* how) {
    if (placeButtons.taken) return;
    logf("placing: %s, so the buttons are this tool's until it's locked in or cancelled%s", how,
         placeButtons.triggerLeft ? (", after " + std::to_string(placeButtons.triggerLeft) + " trigger press(es) left to the game").c_str() : "");
  }

  void finishSession(bool save) {
    vr::VROverlay()->HideOverlay(ghost);
    if (dragByDriver) { Store::endDrag(); dragByDriver = false; }
    mode = Mode::Idle;
    dashForce = true;
    in.release();
    if (!save) {
      store.publishLive();
      setStatus("Cancelled. Nothing changed.");
      showMessage("Cancelled", "Nothing changed.", false);
      return;
    }
    if (anyMatch) {
      for (int h = 0; h < 2; ++h) { store.ghost[h] = workBase[h]; store.ghostMatched[h] = workMatched[h]; }
      store.save();
    }
    if (anyPlace) {
      commitOffsets(placingFor, work, true);
      std::string where = placingFor.empty() ? "all games" : sceneName;
      std::string sub = live ? "Offsets are live in the game." : !sceneKey.empty() ? "Applies next time the game launches."
                        : driverOn ? "Every game uses it immediately." : "Games use it from their next launch.";
      showMessage("Saved for " + where, sub, true);
    } else {
      setStatus("Preview hand aligned to the in-game hands.", Good);
      showMessage("Preview hand aligned", "It now starts exactly on the in-game hands.", true);
    }
  }

  void showMessage(const std::string& title, const std::string& sub, bool good) {
    drawMessage(hintCv, title, sub, good);
    panelDrawn = upload(hint, hintCv) ? "#message" : "";
    messageUntil = Clock::now() + std::chrono::seconds(4);
    vr::VROverlay()->ShowOverlay(hint);
    placePanel(nullptr);
  }

  // Where the game will draw this hand's grip with offset o (before the ghost's resting pose).
  M gripWithOffset(int h, const Offset& o) const { return fh::gripWithOffset(live || driverOn, in.h[h].raw, in.h[h].grip, o); }

  void tickSession(float dt) {
    if (mode == Mode::Armed) {
      if (panelShowing()) return;
      mode = Mode::Placing;
      logf("placing: the menu shut; the buttons stay with the game until a grab or No offset, so a game that paused can be carried on");
      startStep();
    }
    // The driver only moves a hand while it's really held, in a placing session.
    if (dragByDriver && !(mode == Mode::Placing && held)) { Store::endDrag(); dragByDriver = false; }
    if (mode != Mode::Placing) return;
    int f = fit(), o = other();
    bool match = step().match;
    Hand& F = in.h[f];
    Hand& Ot = in.h[o];
    if (!F.valid || !Ot.valid) {
      PanelModel p; p.header = "UTMTFTM"; p.text = "Waiting for both controllers"; p.match = match;
      showPanel(p, nullptr);
      return;
    }
    if (in.h[0].cancel || in.h[1].cancel) {
      work = start;
      for (int h = 0; h < 2; ++h) { workBase[h] = startBase[h]; workMatched[h] = startMatched[h]; }
      finishSession(false);
      return;
    }

    Offset& base = workBase[f];
    M G = gripWithOffset(f, cur());
    bool over = false;
    if (held) {
      if (!Ot.grab) {  // let go: it stays; past the distance limit it's pulled back (rotation is never limited)
        held = false; movedOnce = true;
        if (dragByDriver) {
          // Where the driver left it, exactly, as the offset to keep: grip' = grip * O and grip = raw * C, so O = C^-1 * device * C.
          const M C = store.gripFromRaw[f];
          const Offset there = toOffset(mul(mul(inv(C), Store::appliedDeviceOffset(f)), C));
          if (finite(there) && posLen(there) < kLostHand) cur() = there;
          store.publishLive(&work);
          Store::endDrag();
          dragByDriver = false;
        }
        logPlacing("let go of");
        logDrag();
        if (!match && beyond(cur(), store.max_pos, store.max_rot)) {
          animFrom = cur(); animTo = clampOffset(cur(), store.max_pos, store.max_rot); animT = 0; animating = true;
          in.buzz(f, 0.8f, 0.08f);
        } else in.buzz(o, 0.3f);
      } else {
        M W = mul(Ot.grip, taken);  // where the grabbing hand now holds the ghost
        if (match) {
          base = baseFromHeld(G, W);
          workMatched[f] = true;
        } else {
          // live: you hold the in-game hand itself; otherwise the ghost (with its resting pose)
          if (live) {
            // Where the game draws the hand being placed, against where the other hand holds it: the lag you see.
            const auto now = Clock::now();
            const double gapMs = std::chrono::duration<double, std::milli>(now - drag.last).count();
            const double trail = len(pos(seenGrip[f]) - pos(W)) * 100;
            if (drag.loops > 0) {
              drag.worstGapMs = std::max(drag.worstGapMs, gapMs);
              drag.trailSum += trail;
              drag.trailMax = std::max(drag.trailMax, trail);
            }
            drag.last = now;
            ++drag.loops;
          }
          Offset next = offsetFromHeld(live || driverOn, F.raw, F.grip, W, live ? Offset{} : baseFor(f));
          if (finite(next) && posLen(next) < kLostHand) cur() = next;
          else ++badOffsets;
          over = beyond(cur(), store.max_pos, store.max_rot);
        }
        G = gripWithOffset(f, cur());
      }
    } else if (Ot.grabEdge) {
      // live: grab the in-game hand itself (it's drawn at the offset grip); otherwise the ghost
      M W = live ? G : mul(G, fromOffset(baseFor(f)));
      V3 target = live ? pos(G) : xfP(W, (joints[1] + joints[14]) * 0.5f);
      // The grabbing hand may have an offset of its own: reaching with the hand you see counts too.
      V3 seen = pos(gripWithOffset(o, o == 0 ? work.left : work.right));
      if (len(pos(Ot.grip) - target) < kGrabReach || (live && len(seen - target) < kGrabReach)) {
        if (match && !workMatched[f]) { base = baseFor(f); workMatched[f] = true; }
        held = true; animating = false;
        badOffsets = 0;
        drag = DragStats{};
        drag.start = drag.last = Clock::now();
        drag.poses0 = Store::driverHandUpdates();
        takeUploadStats();
        upDrag = OverlayUploader::Stats{};
        renderMs = 0; renderN = 0; presentMs = 0;
        loopDrag.start();
        // The driver moves it from here on, on every pose, whatever this program's drawing is doing.
        if (live && driverOn && !match && Store::dragReady()) {
          Store::startDrag(f, o, Store::appliedDeviceOffset(f));
          dragByDriver = true;
          dragMoved0 = Store::dragMoved();
        }
        taken = mul(inv(Ot.grip), W);
        in.buzz(o, 0.5f);
        takeButtons("grabbed");
        placeButtons.grabbed();
        logPlacing("grabbed");
      }
    }

    if (!held && (F.reset || Ot.reset)) takeButtons("No offset pressed");
    if (!held && placeButtons.reset(F.reset || Ot.reset)) {
      animFrom = match ? base : cur(); animTo = Offset{}; animT = 0; animating = true; movedOnce = true;
      in.buzz(f, 0.4f);
    }
    if (animating) {
      animT = std::min(1.f, animT + dt / 0.18f);
      float e = 1 - (1 - animT) * (1 - animT);
      (match ? base : cur()) = lerp(animFrom, animTo, e);
      if (match) workMatched[f] = true;
      if (animT >= 1) animating = false;
      G = gripWithOffset(f, cur());
    }

    if (!held && !animating && (F.done || Ot.done) && !placeButtons.taken && placeButtons.triggerLeft == 0)
      logf("placing: the trigger before any grab is left to the game (it may be carrying on from a pause), not Lock it in");
    if (!held && !animating && placeButtons.done(F.done || Ot.done)) {
      in.buzz(f, 0.6f, 0.06f);
      if (match) workMatched[f] = true;
      if (si + 1 < steps.size()) { ++si; startStep(); return; }
      finishSession(true);
      return;
    }

    if (live) store.publishLive(&work);  // the in-game hand follows right now

    // Bubble / ghost colour: off-white resting, the accent while held (yellow on the Frame, purple on Windows), red past the limit.
    float acc[3];
    accentRGB(acc);
    if (over) vr::VROverlay()->SetOverlayColor(ghost, 1.0f, 0.33f, 0.20f);
    else if (held) vr::VROverlay()->SetOverlayColor(ghost, acc[0], acc[1], acc[2]);
    else vr::VROverlay()->SetOverlayColor(ghost, 0.925f, 0.925f, 0.905f);
    if (live) {
      // The driver moves the held hand itself, so the bubble only shows where things are: 30 frames a second is plenty, and
      // each one is a picture SteamVR has to take while the game's drawing (43.6 ms a frame of it over Virtual Desktop).
      if (Clock::now() - lastBubble >= std::chrono::milliseconds(33)) {
        renderBubble(F.grip, G);
        lastBubble = Clock::now();
      }
      const V3 c = pos(F.grip);
      showPanel(panelFor(over), &G, &c, store.max_pos);
    } else {
      M W = mul(G, fromOffset(baseFor(f)));
      renderGhost(W, F.grip, !match && !cur().zero());
      showPanel(panelFor(over), &W);
    }
  }

  static std::string resetKey() { return buttonNames(Store::controllerType).reset; }
  static std::string cancelKey() { return buttonNames(Store::controllerType).cancel; }

  PanelModel panelFor(bool over) {
    const char* SIDE[2] = {"LEFT", "RIGHT"};
    const char* side[2] = {"left", "right"};
    int f = fit(), o = other();
    PanelModel p;
    p.match = step().match;
    if (steps.size() > 1) p.progress = std::to_string(si + 1) + " / " + std::to_string(steps.size());
    if (p.match) {
      p.header = std::string("ALIGN PREVIEW  \xC2\xB7  ") + SIDE[f] + " HAND";
      if (held) {
        p.text = std::string("Line it up exactly with the in-game ") + side[f] + " hand, then release";
        p.status = std::string("Keep your ") + side[f] + " hand still and relaxed";
        p.keys = {{cancelKey(), "Cancel"}};
      } else if (movedOnce) {
        p.chip = "TRIGGER"; p.text = "Save the alignment";
        p.status = "Grab again to adjust";
        p.keys = {{"GRIP", "Fine-tune"}, {resetKey(), "Reset ghost"}, {cancelKey(), "Cancel"}};
      } else {
        p.chip = "GRIP"; p.text = std::string("Grab the preview hand with your ") + side[o] + " hand";
        p.status = std::string("Then line it up exactly with the in-game ") + side[f] + " hand";
        p.keys = {{resetKey(), "Reset ghost"}, {cancelKey(), "Cancel"}};
        pauseNote(p);
      }
      return p;
    }
    p.header = std::string(SIDE[f]) + " HAND";
    p.warn = over;
    std::string readout = cur().zero() ? "No offset yet" : friendlyOffset(cur());
    if (held) {
      p.text = live ? std::string("Move it where it should be, then release")
                    : std::string("Move it where the ") + side[f] + " hand should be, then release";
      p.status = over ? "Past the " + std::to_string((int)std::lround(store.max_pos * 100)) + " cm limit. It'll pull back when you let go" : readout;
      p.keys = {{cancelKey(), "Cancel"}};
    } else if (movedOnce) {
      p.chip = "TRIGGER"; p.text = "Lock it in";
      p.status = readout;
      p.keys = {{"GRIP", "Adjust again"}, {resetKey(), "No offset"}, {cancelKey(), "Cancel"}};
    } else {
      p.chip = "GRIP";
      p.text = live ? std::string("Grab your ") + side[f] + " hand with your " + side[o] + " hand"
                    : std::string("Grab the preview hand with your ") + side[o] + " hand";
      p.status = live ? "It can move anywhere inside the bubble" : readout;
      if (live && !cur().zero()) p.status = readout;
      p.keys = {{resetKey(), "No offset"}, {cancelKey(), "Cancel"}};
      pauseNote(p);
    }
    return p;
  }

  // Until the first grab, in a game: a game that paused for SteamVR's menu may still be in its own menu, showing a pointer
  // instead of your hands. The buttons are still the game's then (PlaceButtons), so it can be unpaused.
  // Reported by Nailbunny79 for 0.6.5.
  void pauseNote(PanelModel& p) const {
    if (placeButtons.taken || sceneKey.empty()) return;
    p.status = kPauseNote;
    p.note = true;
  }

  void showPanel(const PanelModel& p, const M* near, const V3* bubble = nullptr, float bubbleR = 0) {
    std::string key = panelKey(p);
    if (key != panelDrawn) {
      drawPanel(hintCv, p);
      if (upload(hint, hintCv)) panelDrawn = key;
    }
    placePanel(near, bubble, bubbleR);
  }

  bool eyePositions(V3 eyes[2], V3* ahead = nullptr) {
    vr::TrackedDevicePose_t hmd{};
    vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0.022f, &hmd, 1);
    if (!hmd.bPoseIsValid) return false;
    for (int e = 0; e < 2; ++e)
      eyes[e] = pos(mul(hmd.mDeviceToAbsoluteTracking, vr::VRSystem()->GetEyeToHeadTransform(e == 0 ? vr::Eye_Left : vr::Eye_Right)));
    if (ahead) {
      const auto& H = hmd.mDeviceToAbsoluteTracking;
      *ahead = {-H.m[0][2], -H.m[1][2], -H.m[2][2]};
    }
    return true;
  }

  // World-fixed drawing plane facing the headset; it only re-centres when the content drifts or
  // the size changes, so a late texture can never shift what's drawn.
  void updatePlane(V3 centre, V3 head, float size, float drift) {
    V3 toHead = norm(head - centre);
    if (planeValid && size == planeSize && len(centre - plane.c) <= drift && dot(toHead, plane.N) >= std::cos(25.f * kDeg)) return;
    if (size != planeSize) { vr::VROverlay()->SetOverlayWidthInMeters(ghost, size); planeSize = size; }
    V3 N = toHead, up{0, 1, 0};
    if (std::fabs(dot(up, N)) > 0.95f) up = {0, 0, -1};
    V3 X = norm(cross(up, N)), Y = cross(N, X);
    plane = {centre, X, Y, N, size};
    planeValid = true;
    M q = ident();
    q.m[0][0] = X.x; q.m[1][0] = X.y; q.m[2][0] = X.z;
    q.m[0][1] = Y.x; q.m[1][1] = Y.y; q.m[2][1] = Y.z;
    q.m[0][2] = N.x; q.m[1][2] = N.y; q.m[2][2] = N.z;
    q.m[0][3] = centre.x; q.m[1][3] = centre.y; q.m[2][3] = centre.z;
    planeXf = q;
  }

  void present() {
    put(ghost, ghost3d.rgba.data(), 2 * ghost3d.W, ghost3d.H, true);
    vr::VROverlay()->SetOverlayTransformAbsolute(ghost, vr::TrackingUniverseStanding, &planeXf);
  }

  // Live games: a glass bubble around the controller showing how far the hand may go,
  // with a dot where the hand is anchored and a faint dot at the controller.
  void renderBubble(const M& controllerGrip, const M& G) {
    V3 eyes[2];
    if (!eyePositions(eyes)) return;
    float r = store.max_pos;
    if (r != bubbleR) { bubbleMesh = buildSphere(r); bubbleR = r; }
    V3 c = pos(controllerGrip);
    updatePlane(c, (eyes[0] + eyes[1]) * 0.5f, bubblePlaneSize(r), 0.04f);
    auto t0 = Clock::now();
    ghost3d.clear();
    ghost3d.drawMesh(centreDot, translate(c.x, c.y, c.z), plane, eyes, 2, 1.6f);
    V3 a = pos(G);
    ghost3d.drawMesh(anchorDot, translate(a.x, a.y, a.z), plane, eyes, 2, 3.0f);
    if (len(a - c) > 0.01f) ghost3d.drawTether(plane, eyes, 2, c, a, 0.6f);
    ghost3d.drawMesh(bubbleMesh, translate(c.x, c.y, c.z), plane, eyes, 2, 0.85f, true);
    const auto t1 = Clock::now();
    present();
    presentMs += std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
    renderMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (++renderN == 600) { logf("bubble render+upload avg %.2f ms", renderMs / renderN); renderN = 0; renderMs = 0; }
  }

  // Stereo 3D ghost: each eye's exact view of the hand, on a world-fixed plane facing the headset.
  void renderGhost(const M& W, const M& controllerGrip, bool tether) {
    V3 eyes[2];
    if (!eyePositions(eyes)) return;
    V3 mid = xfP(W, (joints[1] + joints[14]) * 0.5f);
    updatePlane(mid, (eyes[0] + eyes[1]) * 0.5f, kGhostS, 0.05f);
    auto t0 = Clock::now();
    ghost3d.clear();
    ghost3d.drawMesh(handMesh, W, plane, eyes, 2);
    if (handMesh.p.empty()) ghost3d.drawMesh(anchorDot, translate(mid.x, mid.y, mid.z), plane, eyes, 2, 3.0f);  // no hand to show: where it is
    if (tether) ghost3d.drawTether(plane, eyes, 2, pos(controllerGrip), xfP(W, joints[1]));
    const auto t1 = Clock::now();
    present();
    presentMs += std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
    renderMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (++renderN == 600) { logf("ghost render+upload avg %.2f ms", renderMs / renderN); renderN = 0; renderMs = 0; }
  }

  // Float the panel above the ghost (or in front of the eyes), turned to face the headset.
  // near: above that hand. bubble: and clear of the bubble around it, which is as wide as the distance limit. 14 November:
  // at 30 cm the panel sat inside it, and the bubble hid it.
  void placePanel(const M* near, const V3* bubble = nullptr, float bubbleR = 0) {
    vr::TrackedDevicePose_t hmd{};
    vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0, &hmd, 1);
    if (!hmd.bPoseIsValid) return;
    const auto& H = hmd.mDeviceToAbsoluteTracking;
    float p[3];
    if (near) { for (int i = 0; i < 3; ++i) p[i] = near->m[i][3]; p[1] += 0.22f; }
    if (near && bubble) p[1] = std::max(p[1], bubble->y + bubbleR + kPanelHalfH + 0.03f);
    else for (int i = 0; i < 3; ++i) p[i] = H.m[i][3] - H.m[i][2] * 0.6f;  // 60 cm in front of the eyes
    float z[3] = {H.m[0][3] - p[0], 0, H.m[2][3] - p[2]};
    float zl = std::sqrt(z[0] * z[0] + z[2] * z[2]);
    if (zl < 1e-4f) return;
    z[0] /= zl; z[2] /= zl;
    M m = ident();
    m.m[0][0] = z[2]; m.m[2][0] = -z[0];
    m.m[0][2] = z[0]; m.m[2][2] = z[2];
    for (int i = 0; i < 3; ++i) m.m[i][3] = p[i];
    vr::VROverlay()->SetOverlayTransformAbsolute(hint, vr::TrackingUniverseStanding, &m);
  }

  // ---------------- main loop
  bool events() {
    vr::VREvent_t ev;
    while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev)) {
      if (ev.eventType == vr::VREvent_Quit) { lieLeave(); vr::VRSystem()->AcknowledgeQuit_Exiting(); return false; }
      if ((ev.eventType == vr::VREvent_SeatedZeroPoseReset || ev.eventType == vr::VREvent_StandingZeroPoseReset) &&
          Clock::now() - lieActedAt > std::chrono::milliseconds(1500))
        lieRecentered = true;
      if (ev.eventType == vr::VREvent_DashboardActivated) dashForce = true;
      if (ev.eventType == vr::VREvent_RoomViewShown || ev.eventType == vr::VREvent_RoomViewHidden) setLieRoomView(ev.eventType == vr::VREvent_RoomViewShown);
    }
    while (vr::VROverlay()->PollNextOverlayEvent(dash, &ev, sizeof ev)) {
      double x = ev.data.mouse.x, y = dashCv.h - ev.data.mouse.y;
      const Button* b = nullptr;
      if (ev.eventType == vr::VREvent_MouseMove || ev.eventType == vr::VREvent_MouseButtonDown || ev.eventType == vr::VREvent_MouseButtonUp) {
        lastDashEvent = Clock::now();
        if (!mouseLogged && !vr::VROverlay()->IsDashboardVisible()) {
          logf("the laser is on the panel while SteamVR says the dashboard is shut");
          mouseLogged = true;
        }
      }
      switch (ev.eventType) {
        case vr::VREvent_MouseMove:
          b = hitButton(buttons, x, y);
          fx.move(b ? b->id : "");
          dashPoke = true;
          // Dragging the Decaf slider: the hands follow as it moves, even with the laser off the bar.
          if (fx.down == "decaf_strength" && page == DashPage::Decaf)
            if (const Button* s = findButton(buttons, "decaf_strength")) setDecafPct(sliderValue(*s, x, kDecafMinPct, kDecafMaxPct, 5), false);
          if (fx.down == "ui_volume" && page == DashPage::Settings)
            if (const Button* s = findButton(buttons, "ui_volume")) setUiVolume(sliderValue(*s, x, 0, 100, 5), false);
          break;
        case vr::VREvent_MouseButtonDown: b = hitButton(buttons, x, y); fx.press(b ? b->id : ""); dashPoke = true; break;
        case vr::VREvent_MouseButtonUp:
          // A drag that ends off the bar still lands where the slider is.
          if (fx.down == "decaf_strength" && page == DashPage::Decaf && !(hitButton(buttons, x, y) && hitButton(buttons, x, y)->id == "decaf_strength")) {
            fx.release();
            setDecafPct(store.decafPct(sceneKey), true);
            break;
          }
          if (fx.down == "ui_volume" && page == DashPage::Settings && !(hitButton(buttons, x, y) && hitButton(buttons, x, y)->id == "ui_volume")) {
            fx.release();
            setUiVolume(store.uiVolume, true);
            break;
          }
          onClick(x, y);
          break;
        case vr::VREvent_FocusLeave: fx.leave(); dashPoke = true; break;
        case vr::VREvent_OverlayShown: dashForce = true; break;
        case vr::VREvent_OverlayClosed:  // SteamVR's own close button, under the page: no asking, like any other window's
          if (!barClose) { logf("SteamVR sent OverlayClosed, but it has no close button of ours: staying open"); break; }
          logf("closed with SteamVR's close button");
          quit = true;
          break;
        case vr::VREvent_KeyboardDone: {
          char typed[64] = {0};
          vr::VROverlay()->GetKeyboardText(typed, sizeof typed);
          guarded([&] { bindings.recordedSetName(typed); });
          dashForce = true;
          break;
        }
        default: break;
      }
    }
#ifdef SIGUSR1
    if (g_restart) { g_restart = 0; askRestart(); }
#endif
    // Windows' stand-in for those signals (platform.h, listenOutside).
    const platform::OutsideAsk asked = platform::outsideAsk();
    if (asked == platform::OutsideAsk::Restart) askRestart();
    else if (asked == platform::OutsideAsk::Close) { quit = true; logf("closed: asked to from outside"); }
    return !quit && !g_stop;
  }

  void run() {
    if (store.lieTurned) { lieMc.leftTurned(); logf("lying down: the play space was left turned last time: recentering once from the real head"); }
    auto last = Clock::now();
    double napLate = 0;
    for (;;) {
      const auto turn0 = Clock::now();
      const double cpu0 = platform::threadCpuSeconds();
      double part[5] = {};
      if (!events()) break;
      part[0] = std::chrono::duration<double, std::milli>(Clock::now() - turn0).count();
      auto now = Clock::now();
      float dt = std::chrono::duration<float>(now - last).count();
      last = now;
      bool dashUp = panelShowing();
      bool busy = mode != Mode::Idle || dashUp || !panelDrawn.empty() || recOn || signShown || now - lastDashEvent < std::chrono::seconds(2);
      // While fine adjusting, the hand that isn't pointing can stay moved, so you can watch it go.
      int liveHand = -1;
      if (dashUp && fineAdjust && page == DashPage::Hands && mode == Mode::Idle) {
        const uint32_t pointing = vr::VROverlay()->GetPrimaryDashboardDevice();
        if (pointing == store.device[0]) liveHand = 1;
        else if (pointing == store.device[1]) liveHand = 0;
      }
      // Decaffeinate leaves the laser alone: the hand pointing at the dashboard.
      int pointHand = -1;
      if (dashUp) {
        const uint32_t pointing = vr::VROverlay()->GetPrimaryDashboardDevice();
        pointHand = pointing == store.device[0] ? 0 : pointing == store.device[1] ? 1 : -1;
      }
      // Shut the dashboard on the closing question and it's gone: it isn't waiting there the next time. Not while the laser's
      // still on it, though: SteamVR can call the dashboard shut with the page in front of you (see panelShowing).
      if (!dashUp && page == DashPage::Quit && now - lastDashEvent > std::chrono::seconds(5)) { page = beforeQuit; dashForce = true; }
      if (dashUp != store.dashboardUp || liveHand != store.dashLiveHand || pointHand != store.dashPointHand) {  // the driver moves the controller, and the dashboard's pointers with it
        store.dashboardUp = dashUp;
        store.dashLiveHand = liveHand;
        store.dashPointHand = pointHand;
        if (mode != Mode::Placing) store.publishLive();
        else store.publishDecaf();
      }
      // Macros and rewired buttons are for games, not for the dashboard's laser, and not while a hand's being placed.
      const bool wantInput = !sceneKey.empty() && !dashUp && mode == Mode::Idle;
      if (wantInput != inputOn) {
        inputOn = wantInput;
        Store::inputEnabled(wantInput);
      }
      if (bindings.loaded()) pumpRecording(dashUp);
      // Recording with the dashboard shut: a sign in front of you says what's happening.
      PanelModel sign;
      bool signUp = false;
      if (bindings.loaded() && mode == Mode::Idle && !dashUp) guarded([&] { signUp = bindings.recordedSign(sign); });
      if (signUp) {
        if (!signShown) { vr::VROverlay()->ShowOverlay(hint); signShown = true; panelDrawn.clear(); }
        showPanel(sign, nullptr);
      } else if (signShown) {
        signShown = false;
        if (panelDrawn != "#message") { vr::VROverlay()->HideOverlay(hint); panelDrawn.clear(); }
      }
      if (messageGoesWithDash && dashUp && panelDrawn == "#message") messageUntil = now;
      if (panelDrawn != "#message") messageGoesWithDash = false;
      bool wantTrue = mode != Mode::Idle && store.useDriver;
      if (wantTrue != askedTrue) { Store::askTruePoses(wantTrue); askedTrue = wantTrue; }
      auto p0 = Clock::now();
      // Controllers only matter while placing, and the game keeps the buttons until the first grab (placement.h).
      if (mode != Mode::Idle) { in.poll(mode == Mode::Placing && placeButtons.exclusive(), secondsToPhotons()); truePoses(); }
      part[1] = std::chrono::duration<double, std::milli>(Clock::now() - p0).count();
      checkScene();
      loadControllerModels();
      loadBindModels();
      p0 = Clock::now();
      tickSession(dt);
      part[2] = std::chrono::duration<double, std::milli>(Clock::now() - p0).count();
      if (mode == Mode::Idle && !signUp && !panelDrawn.empty()) {
        if (panelDrawn == "#message" && now < messageUntil) placePanel(nullptr);
        else { vr::VROverlay()->HideOverlay(hint); panelDrawn.clear(); }
      }
      tickDrift();
      tickLie();
      p0 = Clock::now();
      refreshDashboard();
      part[3] = std::chrono::duration<double, std::milli>(Clock::now() - p0).count();
      // A picture on its way goes to SteamVR the moment the card has copied it, so the nap is taken in small steps until then.
      // The pictures never wait for the card (d3dupload.cpp says why), and nor does this loop.
      const auto wake = Clock::now() + std::chrono::milliseconds(busy ? 11 : 100);
      uploader.pump();
      const double work = std::chrono::duration<double, std::milli>(Clock::now() - turn0).count();
      part[4] = std::max(0.0, work - part[0] - part[1] - part[2] - part[3]);
      const double cpu = (platform::threadCpuSeconds() - cpu0) * 1000;
      loopMin.add(work, cpu, part, napLate);
      loopDrag.add(work, cpu, part, napLate);
      while (uploader.waiting() && Clock::now() + std::chrono::milliseconds(1) < wake) {
        platform::sleepMs(1);
        uploader.pump();
      }
      takeUploadStats();
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(wake - Clock::now()).count();
      if (left > 0) platform::sleepMs(int(left));  // in the background (dashboard shut, not placing): 10 wakeups/s
      napLate = std::max(0.0, std::chrono::duration<double, std::milli>(Clock::now() - wake).count());
    }
    // closing: leave the game exactly as saved
    lieLeave();
    Store::endDrag();
    vr::VROverlay()->HideOverlay(ghost);
    vr::VROverlay()->HideOverlay(hint);
    Store::stopRecording();
    Store::inputEnabled(false);  // nobody's left to say the dashboard's opened
    Store::askTruePoses(false);
    store.dashboardUp = false;
    store.dashLiveHand = -1;
    store.publishLive();
    store.save();
    vr::VROverlay()->DestroyOverlay(ghost);
    vr::VROverlay()->DestroyOverlay(hint);
    vr::VROverlay()->DestroyOverlay(dash);
  }
};

// ---------------------------------------------------------------- entry
int main(int argc, char** argv) {
  g_root = platform::exeDir();
  bool install = argc > 1 && !strcmp(argv[1], "--install");
  bool uninstall = argc > 1 && !strcmp(argv[1], "--uninstall");
  bool open = argc > 1 && !strcmp(argv[1], "--open");  // launched by hand (Steam's VR "+" menu): show it
  // --restarted <process id>: the copy a Restart button starts. The old one is on its way out: wait for it, then open the tab.
  const bool restarted = argc > 2 && !strcmp(argv[1], "--restarted");
  if (restarted) {
    open = true;
    const uint32_t old = uint32_t(std::strtoul(argv[2], nullptr, 10));
    const auto t0 = Clock::now();
    const bool gone = platform::waitGone(old, 20000);
    logf("restart: the old copy (%u) %s after %lld ms", old, gone ? "was gone" : "was STILL THERE",
         (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
  }
  if (argc > 2 && !strcmp(argv[1], "--write-icon")) {   // app icon for the launcher / SteamVR manifest
    Canvas cv(256, 256);
    drawIcon(cv);
    return cv.savePNG(argv[2]) ? 0 : 1;
  }

  // Exit codes for the installer and install.cmd / uninstall.cmd: 0 done, 2 SteamVR unreachable, 3 the driver step failed.
  bool regOk = true;
  if (install || uninstall) {
    regOk = platform::setDriverRegistered(install, g_root + "/driver");
    logf("%s: driver %s", install ? "install" : "uninstall", regOk ? "ok" : "FAILED");
  }

  vr::EVRInitError e;
  vr::VR_Init(&e, (install || uninstall) ? vr::VRApplication_Utility : vr::VRApplication_Overlay);
  if (e) { logf("VR_Init: %s", vr::VR_GetVRInitErrorAsEnglishDescription(e)); return (install || uninstall) ? 2 : 1; }

  std::string manifest = fs::path(g_root + "/utmtftm.vrmanifest").make_preferred().string();
  if (install || uninstall) {
    auto A = vr::VRApplications();
    if (install) {
      // It starts with SteamVR unless that's been switched off, here or in SteamVR's settings. Updating installs over the top,
      // and mustn't switch it back on.
      const bool keepOff = readAutoStart() == AutoStart::Off;
      auto r = A->AddApplicationManifest(manifest.c_str(), false);
      auto r2 = A->SetApplicationAutoLaunch(kAppKey, !keepOff);
      logf("install: AddApplicationManifest=%d SetAutoLaunch(%s)=%d", (int)r, keepOff ? "off, as it was" : "on", (int)r2);
    } else {
      // Lying-down mode left the play space turned (a crash): level it while there's still a program to.
      Store left;
      if (left.load() && left.lieTurned && vr::VRChaperone()) {
        vr::VRChaperone()->ResetZeroPose(vr::TrackingUniverseStanding);
        vr::VRChaperone()->ResetZeroPose(vr::TrackingUniverseSeated);
        left.lieTurned = false;
        left.save();
        logf("uninstall: the play space was left turned by lying-down mode: levelled it");
      }
      auto r = A->RemoveApplicationManifest(manifest.c_str());
      logf("uninstall: RemoveApplicationManifest=%d", (int)r);
      // A game's setting mustn't be left pointing at a file that's about to go.
      try {
        bind::Page(App::bindDirs(), App::bindSettings()).restoreAll();
      } catch (const std::exception& ex) {
        logf("uninstall: couldn't restore every game's binding: %s", ex.what());
      }
    }
    vr::VR_Shutdown();
    return regOk ? 0 : 3;
  }

  if (!addOnEnabled()) {
    logf("the add-on is switched off in SteamVR: not starting");
    vr::VR_Shutdown();
    return 0;
  }

  // Already running (it starts with SteamVR): just bring its dashboard tab up, never a second copy.
  vr::VROverlayHandle_t existing = 0;
  auto another = [&] { return vr::VROverlay()->FindOverlay(kDashKey, &existing) == vr::VROverlayError_None && existing; };
  // After a restart, give SteamVR a moment to notice the old copy has gone.
  for (int i = 0; restarted && i < 50 && another(); ++i) platform::sleepMs(100);
  if (another()) {
    if (open) vr::VROverlay()->ShowDashboard(kDashKey);
    logf("already running: %s", open ? "opened its dashboard tab" : "nothing to do");
    vr::VR_Shutdown();
    return 0;
  }

  if (vr::VRApplications()->IsApplicationInstalled(kAppKey))
    vr::VRApplications()->IdentifyApplication(platform::currentPid(), kAppKey);

  signal(SIGTERM, onSignal);
  signal(SIGINT, onSignal);
#ifdef SIGUSR1
  signal(SIGUSR1, onRestartSignal);
#endif
  platform::listenOutside();
  App app;
  app.init();
  app.store.publishLive();
  logf("UTMTFTM running (root %s)", g_root.c_str());
  if (open) vr::VROverlay()->ShowDashboard(kDashKey);
  app.run();
  logf("UTMTFTM closed");
  // The new copy waits for this process to end, so starting it before SteamVR's let go of is safe, and it can't be lost to
  // something going wrong while shutting down.
  if (app.restart)
    logf("restart: %s", platform::startCopy(App::programFile(), {"--restarted", std::to_string(platform::currentPid())}) ? "started the new copy" : "COULDN'T START the new copy");
  vr::VR_Shutdown();   // Valve: before destroying textures handed to SteamVR
  app.uploader.shutdown();
  return 0;
}
