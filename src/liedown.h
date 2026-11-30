// Lying-down mode: turn the whole world so that playing lying on your back is like playing sitting or standing up.
// Recenter while lying and the way your face points becomes straight ahead, the top of your head becomes up, and the
// floor ends up below your chin (29 November, after Meta's "Use apps while lying down").
//
// SteamVR won't do it with its play space: it keeps the standing and seated zero poses level, and drops any tilt it's
// given (measured on the real SteamVR, 29 November: 85 degrees of pitch in, 0 out, position and yaw kept). So the driver
// add-on turns every device's pose instead, the headset included (live.h, LieChannel): world' = turn * world. SteamVR's
// play space stays exactly as SteamVR keeps it, and this works out the turn against it.
//
// What the Steam Frame does, from its own SteamVR log (29 November): holding the button to recenter logs "Recenter
// action triggered" and resets both zero poses, level, where you are. When the headset finds its room again, or wakes,
// its driver puts back the zero poses it saved with that room. Either way the play space changes under us, and step()
// watches for that: changed while lying with the switch on, it turns the world again from where your face points now.
//
// Pure logic, no VR calls, so all of it is tested offline (tests/test_liedown.cpp). main.cpp reads the headset (as the
// driver saw it, before the turn) and the live play space each turn, and does what step() returns.
#pragma once
#include <algorithm>
#include <cmath>

#include "xform.h"

namespace fh {
namespace lie {

constexpr float kLyingDeg = 30.f;  // the top of the head this far or more from straight up counts as lying (or reclined)
constexpr float kSameM = 0.002f;   // two play spaces this close are the same one
constexpr float kSameDeg = 0.25f;
constexpr int kSitCm = 120, kStandCm = 160;  // eye height in games: sitting on a chair, standing
constexpr int kMinCm = 90, kMaxCm = 200, kStepCm = 5;
// After we change SteamVR's play space, it moving again for this long is SteamVR answering us, not you recentering. On the
// Frame, writing the seated play space made SteamVR say both had changed and have the headset's tracking reset them; read as
// recenters, that turned the world anew ten times a second and the picture glitched (the Frame, 29 November). The
// tracking answers within about 35 ms.
constexpr double kQuietSecs = 1.0;

struct Vec { float x, y, z; };
inline Vec col(const M& m, int c) { return {m.m[0][c], m.m[1][c], m.m[2][c]}; }
inline float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float len(Vec a) { return std::sqrt(dot(a, a)); }
inline float angleDeg(Vec a, Vec b) {
  const float n = len(a) * len(b);
  if (!(n > 1e-6f)) return 0;
  return std::acos(std::clamp(dot(a, b) / n, -1.f, 1.f)) / kDeg;
}

// How far the top of the head is from straight up. `up` is the real up: SteamVR's standing play space is always level,
// so its Y axis is it.
inline float headTiltDeg(const M& head, Vec up) { return angleDeg(col(head, 1), up); }
inline bool lying(const M& head, Vec up) { return headTiltDeg(head, up) >= kLyingDeg; }
inline float tiltDeg(const M& m, Vec up = {0, 1, 0}) { return angleDeg(col(m, 1), up); }

inline bool same(const M& a, const M& b) {
  if (dist(a, b) > kSameM) return false;
  for (int c = 0; c < 3; ++c)
    if (angleDeg(col(a, c), col(b, c)) > kSameDeg) return false;
  return true;
}

// The turn that puts the head, as tracked, at eye height above the middle of the standing play space, looking straight
// ahead and level: turn * head = standing * (0, eye, 0), so turn = standing * (0, eye, 0) * head^-1.
inline M turnFor(const M& headRaw, const M& standingToRaw, float eyeM) { return mul(mul(standingToRaw, translate(0, eyeM, 0)), inv(headRaw)); }

inline int clampCm(int cm) { return std::clamp(cm, kMinCm, kMaxCm); }
// What the page says about it.
enum class State {
  Off,           // the switch is off
  WaitUpright,   // on, sitting or standing up: nothing to do until you lie down and recenter
  WaitLying,     // on, lying down, not turned yet: recenter (or Face forward)
  On,            // turned
  StandAside,    // a Frame streaming from a PC: the PC's copy does it there
  NeedsRestart,  // the driver SteamVR has loaded is older and can't turn the world
  NoHead,        // the headset isn't tracking
};

struct Input {
  double now = 0;           // seconds, steady
  bool on = false;          // the switch
  bool standAside = false;  // this copy runs on a Frame that's streaming from a PC
  bool driverReady = false; // the driver that's loaded can turn the world
  bool headValid = false;   // the headset is tracking
  M head{};                 // the headset as tracked, before any turn: raw tracking space
  bool haveSpace = false;   // the live play space could be read
  M standing{}, seated{};   // the live play space: standing / seated zero pose to raw. SteamVR keeps both level
  bool dashUp = false;      // the dashboard is showing
  float eyeM = 1.6f;        // the height setting, eye height in metres
  bool recentered = false;  // SteamVR said the zero poses were reset since the last turn (not by us)
};

struct Action {
  bool setTurn = false;     // hand the driver a new turn
  bool turnOn = false;      // on with `turn`, or off
  M turn{};
  bool setSeated = false;   // set the seated play space to `seated` (level, so SteamVR keeps it)
  M seated{};
  // With it, the standing play space exactly as it is live. SteamVR's working copy starts from its saved file, which on the
  // Frame can be behind the live one, and writing that back moved the standing play space and started the loop above.
  M standing{};
  bool recenter = false;    // then, once the driver has stopped turning, have SteamVR recenter from the real head
  const char* why = "";
  bool any() const { return setTurn || setSeated || recenter; }
};

class Machine {
 public:
  // Face forward as soon as the dashboard shuts (switched on while lying, or the page's Face forward).
  void turnWhenShut() { wantOnShut_ = true; }
  bool turnPending() const { return wantOnShut_; }
  bool engaged() const { return engaged_; }
  const M& turn() const { return turn_; }
  int turns() const { return turns_; }
  // The world was left turned when this program last stopped (from the saved settings). The driver has dropped the turn
  // by itself since, but SteamVR's play space may have been recentered while it was on: recenter once from the real head.
  void leftTurned() { leftTurned_ = true; }

  State state(const Input& in) const {
    if (!in.on) return engaged_ ? State::On : State::Off;
    if (in.standAside) return State::StandAside;
    if (!in.driverReady) return State::NeedsRestart;
    if (engaged_) return State::On;
    if (!in.headValid) return State::NoHead;
    return lying(in.head, col(in.standing, 1)) ? State::WaitLying : State::WaitUpright;
  }

  Action step(const Input& given) {
    Input in = given;
    now_ = in.now;
    if (!finite(in.head)) in.headValid = false;  // never build a turn out of a broken pose
    if (!finite(in.standing) || !finite(in.seated) || std::fabs(len(col(in.standing, 1)) - 1.f) > 0.01f) in.haveSpace = false;
    in.eyeM = float(clampCm(int(std::lround((std::isfinite(in.eyeM) ? in.eyeM : 1.6f) * 100)))) / 100;
    if (!in.haveSpace) return {};
    const bool wanted = in.on && !in.standAside && in.driverReady;

    // Switched off, a Frame that's now streaming, or the driver's gone: stop turning.
    if (engaged_ && !wanted) return off(in, !in.on ? "switched off" : in.standAside ? "streaming from a PC, which does it there" : "the driver can't turn any more");

    const bool changedNow = haveSeen_ && !same(in.standing, seen_);
    seen_ = in.standing;
    live_ = in.standing;
    haveSeen_ = true;
    // Just after we changed SteamVR's play space, a move is SteamVR answering that (kQuietSecs), not a recenter.
    const bool quiet = in.now < quietUntil_;
    if (changedNow && quiet) settling_ = true;
    const bool changed = changedNow && !quiet;
    if (!in.headValid) {  // asleep, or tracking lost: wait until we can see which way the head is
      if (changed || in.recentered) unseen_ = true;
      return {};
    }
    const bool moved = changed || unseen_ || in.recentered;
    unseen_ = false;
    const bool lyingNow = lying(in.head, col(in.standing, 1));

    if (leftTurned_) {
      leftTurned_ = false;
      if (!engaged_) {
        Action a;
        a.recenter = true;
        a.why = "the world was left turned last time";
        return a;
      }
    }

    if (engaged_) {
      // A recenter, the headset finding its room again, Room Setup, or waking up.
      if (moved) return lyingNow ? engage(in, "recentered while lying down") : off(in, "recentered sitting or standing up");
      // SteamVR moved the play space in answer to our own change: keep the same way round and height against where it is
      // now, and leave SteamVR's play space alone this time, so nothing it does about it comes back to us.
      if (settling_ && !quiet) {
        settling_ = false;
        if (!same(in.standing, standingAt_)) {
          standingAt_ = in.standing;
          turn_ = turnFor(headAt_, standingAt_, eyeM_);
          Action a;
          a.setTurn = true;
          a.turnOn = true;
          a.turn = turn_;
          a.why = "SteamVR moved the play space after ours changed: lined up with it again";
          return a;
        }
      }
      if (wantOnShut_ && !in.dashUp) {
        wantOnShut_ = false;
        return lyingNow ? engage(in, "faced forward again") : off(in, "faced forward sitting up");
      }
      // A new height: the same way round, the floor somewhere else.
      if (std::fabs(in.eyeM - eyeM_) > 0.004f) {
        eyeM_ = in.eyeM;
        turn_ = turnFor(headAt_, standingAt_, eyeM_);
        return send(true, "new height");
      }
      return {};
    }

    baseSeated_ = in.seated;
    haveBaseSeated_ = true;
    // Recentered while lying down with the switch on: turn the world from where the face points.
    if (wanted && moved && lyingNow) return engage(in, "recentered while lying down");
    if (wantOnShut_ && !in.dashUp) {
      wantOnShut_ = false;
      if (wanted && lyingNow) return engage(in, "the dashboard shut, lying down");
    }
    return {};
  }

  // Leaving (SteamVR is closing, or the program is): stop turning, so nothing stays turned without us.
  Action leave(const Input& in) {
    if (!engaged_) return {};
    now_ = in.now;
    return off(in, "closing");
  }

 private:
  Action engage(const Input& in, const char* why) {
    headAt_ = in.head;
    standingAt_ = in.standing;
    eyeM_ = in.eyeM;
    turn_ = turnFor(headAt_, standingAt_, eyeM_);
    engaged_ = true;
    wantOnShut_ = false;
    ++turns_;
    return send(true, why);
  }

  // The turn to the driver, and the seated play space to the turned head, level, so seated games have you at their middle.
  Action send(bool on, const char* why) {
    Action a;
    a.setTurn = true;
    a.turnOn = on;
    a.turn = turn_;
    a.setSeated = true;
    a.seated = mul(standingAt_, translate(0, eyeM_, 0));
    a.standing = live_;
    a.why = why;
    quiet();
    return a;
  }

  // We're about to change SteamVR's play space: what it does about that in the next moment isn't a recenter.
  void quiet() {
    quietUntil_ = now_ + kQuietSecs;
    settling_ = false;
  }

  // Stop turning. If SteamVR's play space is as it was when we turned, put the seated one back too, and it's all exactly as
  // before. If anything moved it meanwhile (a recenter worked out from the turned head), have SteamVR recenter again from
  // the real head once the turn is gone.
  Action off(const Input& in, const char* why) {
    engaged_ = false;
    wantOnShut_ = false;
    Action a;
    a.setTurn = true;
    a.turnOn = false;
    a.turn = ident();
    a.why = why;
    if (same(in.standing, standingAt_) && haveBaseSeated_) {
      a.setSeated = true;
      a.seated = baseSeated_;
      a.standing = in.standing;
    } else {
      a.recenter = true;
    }
    quiet();
    return a;
  }

  bool engaged_ = false, leftTurned_ = false, wantOnShut_ = false;
  bool haveBaseSeated_ = false, haveSeen_ = false, unseen_ = false;
  bool settling_ = false;    // the play space moved while quiet: line the turn up with it once it's done
  double quietUntil_ = -1, now_ = 0;
  M turn_ = ident(), headAt_{}, standingAt_{}, baseSeated_{}, seen_{}, live_{};
  float eyeM_ = 1.6f;
  int turns_ = 0;
};

// What the driver is told: the machine's turn, held back while room view shows. Room view draws your real room from where
// SteamVR thinks your head is, the turn moves that, and the picture bends (in the Frame, 29 November: "very warpy").
// The Frame lays the camera picture over a scan of the room that its own driver hands the compositor, out of our reach.
// So while room view shows, the game goes back upright, and the same turn comes back when it closes. The machine
// carries on as it was: a recenter meanwhile turns the world anew, ready for when room view closes.
struct Send {
  bool on = false;        // what the machine last sent
  M turn = ident();
  bool roomView = false;  // SteamVR said room view is showing
  void take(const Action& a) {
    if (!a.setTurn) return;
    on = a.turnOn;
    turn = a.turnOn ? a.turn : ident();
  }
  bool driverOn() const { return on && !roomView; }
  bool held() const { return on && roomView; }
  // Room view opened or closed. True when the driver has to be told again.
  bool setRoomView(bool shown) {
    if (shown == roomView) return false;
    roomView = shown;
    return on;
  }
};

}  // namespace lie
}  // namespace fh
