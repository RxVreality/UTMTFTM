// Lying-down mode against the real SteamVR with no headset. SteamVR keeps its play space level whatever it's given, so the
// driver add-on turns every pose instead (live.h, LieChannel). This checks that against the real thing: does a turn the
// driver puts on the headset reach games as it is, not flattened; does the driver still report the headset as tracked;
// does SteamVR keep a level seated play space set the way main.cpp sets it; and does the turn stop by itself when the
// overlay's beat stops? It connects as an overlay, the way UTMTFTM does, with SteamVR's null headset and UTMTFTM's driver
// loaded. See run.ps1 -Check real_lie_check.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <openvr.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "../../src/liedown.h"
#include "../../src/live.h"
#include "../../src/vrlinkdash.h"

using namespace fh;

static int fails = 0, checks = 0;
static void check(bool ok, const std::string& what) {
  ++checks;
  printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  fflush(stdout);
  if (!ok) ++fails;
}
// Waiting the way an overlay does, reading SteamVR's events: the play space it hands a program is only brought up to date
// as that program reads them.
static void wait(int ms) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    vr::VREvent_t ev;
    if (vr::VRSystem()) while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev)) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}
static void sleepOnly(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void show(const char* name, const M& m) {
  printf("     %s: pos %.3f %.3f %.3f, %.1f deg from upright\n", name, m.m[0][3], m.m[1][3], m.m[2][3], lie::tiltDeg(m));
  fflush(stdout);
}

static fhlive::Shared* mapShared() {
  char dir[MAX_PATH];
  GetEnvironmentVariableA("LOCALAPPDATA", dir, MAX_PATH);
  const std::string path = std::string(dir) + "\\UTMTFTM\\live.shm";
  HANDLE f = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return nullptr;
  HANDLE map = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, sizeof(fhlive::Shared), nullptr);
  CloseHandle(f);
  return map ? static_cast<fhlive::Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(fhlive::Shared))) : nullptr;
}

static M headIn(vr::ETrackingUniverseOrigin u, bool* valid = nullptr) {
  vr::TrackedDevicePose_t p{};
  vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(u, 0, &p, 1);
  if (valid) *valid = p.bPoseIsValid;
  return p.mDeviceToAbsoluteTracking;
}
static M liveStanding() { return inv(vr::VRSystem()->GetRawZeroPoseToStandingAbsoluteTrackingPose()); }
static M liveSeated() { return mul(liveStanding(), vr::VRSystem()->GetSeatedZeroPoseToStandingAbsoluteTrackingPose()); }

// What Store::publishLie does.
static void setTurn(fhlive::LieChannel& l, bool on, const M& turn) {
  float q[4];
  toQuat(turn, q);
  fhlive::seqWriteBegin(l.seq);
  l.on = on ? 1 : 0;
  for (int i = 0; i < 3; ++i) l.pos[i] = turn.m[i][3];
  for (int i = 0; i < 4; ++i) l.rot[i] = q[i];
  fhlive::seqWriteEnd(l.seq);
}
// What Store::lieHead does.
static bool driverHead(const fhlive::LieChannel& l, M& head) {
  for (int tries = 0; tries < 8; ++tries) {
    const uint32_t s0 = l.headSeq.load(std::memory_order_acquire);
    if (s0 == 0) return false;
    if (s0 & 1) continue;
    float p[3], q[4];
    memcpy(p, l.headPos, sizeof p);
    memcpy(q, l.headRot, sizeof q);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (l.headSeq.load(std::memory_order_acquire) != s0) continue;
    head = fromPosQuat(p, q);
    return true;
  }
  return false;
}
static bool close(const M& a, const M& b, float m = 0.002f, float deg = 0.3f) {
  if (dist(a, b) > m) return false;
  for (int c = 0; c < 3; ++c)
    if (lie::angleDeg(lie::col(a, c), lie::col(b, c)) > deg) return false;
  return true;
}

int main() {
  vr::EVRInitError e = vr::VRInitError_None;
  for (int i = 0; i < 30; ++i) {
    vr::VR_Init(&e, vr::VRApplication_Overlay);
    if (e == vr::VRInitError_None) break;
    sleepOnly(1000);
  }
  check(e == vr::VRInitError_None, std::string("connected to SteamVR: ") + vr::VR_GetVRInitErrorAsEnglishDescription(e));
  if (e) { printf("FAILED: %d checks, %d failures\n", checks, fails); return 1; }

  bool valid = false;
  for (int i = 0; i < 300 && !valid; ++i) {
    headIn(vr::TrackingUniverseRawAndUncalibrated, &valid);
    if (!valid) wait(100);
  }
  check(valid, "the null headset has a pose");
  fhlive::Shared* shm = nullptr;
  for (int i = 0; i < 100 && !shm; ++i) { shm = mapShared(); if (!shm) wait(100); }
  check(shm != nullptr, "UTMTFTM's driver made live.shm");
  if (!shm) { vr::VR_Shutdown(); printf("FAILED: %d checks, %d failures\n", checks, fails); return 1; }
  fhlive::LieChannel& l = shm->lie;
  for (int i = 0; i < 100 && l.magic.load() != fhlive::kLieMagic; ++i) wait(100);
  check(l.magic.load() == fhlive::kLieMagic, "the driver SteamVR loaded can turn the world");

  // The overlay's beat, the way main.cpp counts it: every 100 ms while it's running.
  std::atomic<bool> beating{true}, stop{false};
  std::thread beat([&] {
    while (!stop) {
      if (beating) l.beat.fetch_add(1);
      sleepOnly(100);
    }
  });

  // A new settings folder has no room, and SteamVR takes no play space until there is one (as on every set-up headset).
  if (vr::VRChaperone()->GetCalibrationState() >= vr::ChaperoneCalibrationState_Error) {
    vr::IVRChaperoneSetup* S = vr::VRChaperoneSetup();
    S->RevertWorkingCopy();
    S->SetWorkingPlayAreaSize(2.0f, 2.0f);
    vr::HmdQuad_t q[4];
    const float c[5][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
    for (int i = 0; i < 4; ++i) {
      q[i].vCorners[0] = {c[i][0], 0, c[i][1]};
      q[i].vCorners[1] = {c[i][0], 2.43f, c[i][1]};
      q[i].vCorners[2] = {c[i + 1][0], 2.43f, c[i + 1][1]};
      q[i].vCorners[3] = {c[i + 1][0], 0, c[i + 1][1]};
    }
    S->SetWorkingCollisionBoundsInfo(q, 4);
    const M standing = mul(translate(0.3f, 0, -0.2f), rotX(0)), seated = mul(standing, translate(0, 1.2f, 0));
    S->SetWorkingStandingZeroPoseToRawTrackingPose(&standing);
    S->SetWorkingSeatedZeroPoseToRawTrackingPose(&seated);
    const bool ok = S->CommitWorkingCopy(vr::EChaperoneConfigFile_Live);
    wait(800);
    check(ok && vr::VRChaperone()->GetCalibrationState() < vr::ChaperoneCalibrationState_Error, "made a 2 x 2 m room");
  }
  wait(1000);
  const M raw0 = headIn(vr::TrackingUniverseRawAndUncalibrated);
  M reported{};
  check(driverHead(l, reported), "the driver reports the headset");
  show("headset, as SteamVR has it", raw0);
  show("headset, as the driver reports it", reported);
  check(close(reported, raw0), "the driver reports the headset where SteamVR has it, while nothing's turned");
  const M room = liveStanding(), roomSeated = liveSeated();
  show("play space", room);

  // A pretend lying head at the null headset's spot, looking at the ceiling: the turn main.cpp would hand the driver for it.
  // The null headset itself is upright, so what SteamVR should then show is that same turn put on it.
  const M lying = mul(translate(raw0.m[0][3], 0.55f, raw0.m[2][3]), rotX(90));
  const M turn = lie::turnFor(lying, room, 1.6f);
  const uint64_t turned0 = l.turned.load();
  setTurn(l, true, turn);
  wait(800);
  const M rawTurned = headIn(vr::TrackingUniverseRawAndUncalibrated), standingTurned = headIn(vr::TrackingUniverseStanding);
  show("headset, turned, as SteamVR has it", rawTurned);
  check(l.turned.load() > turned0, "the driver is turning poses (" + std::to_string(l.turned.load() - turned0) + " so far)");
  show("headset, turned, as the maths says", mul(turn, raw0));
  check(close(rawTurned, mul(turn, raw0)), "SteamVR has the headset turned exactly as the driver turned it: not flattened");
  check(close(standingTurned, mul(inv(room), mul(turn, raw0))), "and a standing game sees the same turn");
  check(close(mul(inv(room), mul(turn, lying)), translate(0, 1.6f, 0)), "(so a head lying looking up would be level at 1.6 m)");
  check(driverHead(l, reported) && close(reported, raw0), "the driver still reports the headset as tracked, before the turn");
  check(close(liveStanding(), room), "SteamVR's play space hasn't moved");

  // The seated play space, level, the way main.cpp sets it with the turn.
  {
    const M seated = mul(room, translate(0, 1.6f, 0));
    vr::IVRChaperoneSetup* S = vr::VRChaperoneSetup();
    bool ok = false;
    if (S) {
      S->RevertWorkingCopy();
      S->SetWorkingSeatedZeroPoseToRawTrackingPose(&seated);
      ok = S->CommitWorkingCopy(vr::EChaperoneConfigFile_Live);
    }
    wait(800);
    show("seated play space, set", seated);
    show("seated play space, as SteamVR has it", liveSeated());
    check(ok && close(liveSeated(), seated), "SteamVR keeps a level seated play space as it's given");
    check(close(liveStanding(), room), "and setting it doesn't move the standing one");
  }

  // The overlay's beat stops: the turn stops by itself a few seconds later.
  beating = false;
  wait(int(fhlive::kLieBeatSecs * 1000) + 1200);
  check(close(headIn(vr::TrackingUniverseRawAndUncalibrated), raw0), "the beat stopped: the turn's gone by itself, the headset back as tracked");
  beating = true;
  wait(600);
  check(close(headIn(vr::TrackingUniverseRawAndUncalibrated), mul(turn, raw0)), "the beat back: turned again");

  // lie-test3 over Steam Link (29 November): the PC's dashboard panel above my head, upside down. A Steam Frame keeps
  // the dashboard and has the PC draw its panels in the real room, so the add-on leaves the world unturned while the
  // Frame's dashboard is open. Steam Link says so in a path property: the test driver writes it here, as Steam Link would,
  // through the same IVRPaths_001 layout the add-on reads it with (src/driver/vrpaths.h, read out of vrserver.exe).
  {
    uint32_t ctl = vr::k_unTrackedDeviceIndexInvalid;
    for (int i = 0; i < 100 && ctl == vr::k_unTrackedDeviceIndexInvalid; ++i) {
      ctl = vr::VRSystem()->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_RightHand);
      if (ctl == vr::k_unTrackedDeviceIndexInvalid) wait(100);
    }
    check(ctl != vr::k_unTrackedDeviceIndexInvalid, "the test driver's controller is there to ask");
    auto ask = [&](const std::string& req) {
      static char out[16384];
      out[0] = 0;
      vr::VRDebug()->DriverDebugRequest(ctl, req.c_str(), out, sizeof out);
      return std::string(out);
    };
    // SteamVR's own path properties read through that layout: the paths the dashboard keeps its state in.
    const std::string version = ask("path-get /vrgamepadui/steamvr/version_info");
    printf("     SteamVR's version_info, read through IVRPaths_001: %.120s\n", version.c_str());
    check(version.rfind("ERR", 0) != 0 && !version.empty(), "SteamVR's own version_info reads through IVRPaths_001 at the global root: the layout's right");
    const std::string at = fh::vrlinkdash::kStatePath;
    check(ask("path-set " + at + " OAE=") == "OK", "the test driver wrote the Frame's dashboard state: open");
    check(ask("path-get " + at) == "OAE=", "and it reads back the same");
    wait(500);
    check(l.remoteDash.load() == 1, "lie-test3 over Steam Link: the add-on saw the Frame's dashboard open on the real SteamVR");
    check(close(headIn(vr::TrackingUniverseRawAndUncalibrated), raw0), "lie-test3 over Steam Link: nothing turned while it's open, the headset as tracked");
    check(ask("path-set " + at + " ") == "OK", "the Frame's dashboard state written as shut (empty)");
    wait(500);
    check(l.remoteDash.load() == 0 && close(headIn(vr::TrackingUniverseRawAndUncalibrated), mul(turn, raw0)), "shut: turned again");
  }

  // Off, and the seated play space put back.
  setTurn(l, false, ident());
  {
    vr::IVRChaperoneSetup* S = vr::VRChaperoneSetup();
    if (S) {
      S->RevertWorkingCopy();
      S->SetWorkingSeatedZeroPoseToRawTrackingPose(&roomSeated);
      S->CommitWorkingCopy(vr::EChaperoneConfigFile_Live);
    }
  }
  wait(800);
  check(close(headIn(vr::TrackingUniverseRawAndUncalibrated), raw0), "switched off: the headset as tracked");
  check(close(liveSeated(), roomSeated) && close(liveStanding(), room), "the play space exactly as it was");

  stop = true;
  beat.join();
  vr::VR_Shutdown();
  printf("%s: %d checks, %d failures\n", fails ? "FAILED" : "PASSED", checks, fails);
  return fails ? 1 : 0;
}
