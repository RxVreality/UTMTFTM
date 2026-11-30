// Lying-down mode (src/liedown.h), on a pretend SteamVR and a pretend driver: the maths of the turned world, and every way
// SteamVR or the headset can change things under it. The pretend SteamVR behaves the way the real ones were seen to
// (29 November): it keeps its play space level and flattens any tilt it's given (the PC's SteamVR, measured), a recenter
// levels the play space where the headset it sees is (the Frame's log), and the headset puts back a saved play space
// when it wakes or finds its room again. The pretend driver turns every pose the way driver_main.cpp does:
// world' = turn * world.
#include <cmath>
#include <cstdio>
#include <string>

#include "../src/liedown.h"
#include "../src/vrlinkdash.h"

using namespace fh;
using namespace fh::lie;

namespace {

int g_fail = 0, g_checks = 0;
void check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) { std::printf("  FAIL  %s\n", what.c_str()); ++g_fail; }
}

M rotY(float deg) {
  M m = ident();
  const float c = std::cos(deg * kDeg), s = std::sin(deg * kDeg);
  m.m[0][0] = c; m.m[0][2] = s; m.m[2][0] = -s; m.m[2][2] = c;
  return m;
}
M rotZ(float deg) {
  M m = ident();
  const float c = std::cos(deg * kDeg), s = std::sin(deg * kDeg);
  m.m[0][0] = c; m.m[0][1] = -s; m.m[1][0] = s; m.m[1][1] = c;
  return m;
}
Vec pos(const M& m) { return col(m, 3); }
Vec apply(const M& m, Vec p) {
  return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3], m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
          m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}
bool near(float a, float b, float tol = 0.002f) { return std::fabs(a - b) <= tol; }
// Only the turn about the vertical, the way SteamVR keeps a play space.
float yawOf(const M& m) {
  const Vec back = col(m, 2);
  if (std::fabs(back.x) + std::fabs(back.z) > 0.05f) return std::atan2(back.x, back.z) / kDeg;
  const Vec u = col(m, 1);  // looking straight up or down: the top of the head says which way
  return std::atan2(-u.x, -u.z) / kDeg;
}
M levelled(const M& m) { return mul(translate(m.m[0][3], m.m[1][3], m.m[2][3]), rotY(yawOf(m))); }

// A game's view is level and at eye height when the head it sees has no turn and sits at (0, eye, 0).
bool levelAt(const M& seen, float eye, float tolM = 0.003f) {
  return near(seen.m[0][3], 0, tolM) && near(seen.m[1][3], eye, tolM) && near(seen.m[2][3], 0, tolM) && same(seen, translate(0, eye, 0));
}

// Lying on your back on a bed, the head 0.55 m above the floor, looking at the ceiling. Turned `yaw` about the room first
// (which way your feet point), then rolled `roll` (head turned to one side on the pillow).
M lyingHead(float yaw = 0, float roll = 0, float x = 1.0f, float z = -0.5f) {
  return mul(translate(x, 0.55f, z), mul(rotY(yaw), mul(rotX(90), rotZ(roll))));
}
M sittingHead(float yaw = 0, float x = 1.0f, float z = -0.5f) { return mul(translate(x, 1.2f, z), mul(rotY(yaw), rotX(-8))); }

// The pretend SteamVR and driver.
struct FakeVR {
  M standing = mul(translate(0.3f, 0, 0.2f), rotY(10)), seated = mul(translate(0.3f, 1.2f, 0.2f), rotY(10));  // a level room, a bit off raw
  bool turning = false;
  M turn = ident();
  double t = 0;
  bool recenterPending = false;
  double recenterAt = 0;
  int turnsSent = 0, seatedSent = 0, recenters = 0;
  float worstSeatedTilt = 0;
  // The Frame (its SteamVR log, 29 November): a recenter changes the live play space but not SteamVR's saved file, which a
  // write starts from. A write that changes the standing play space makes SteamVR tell the headset's tracking to reset it,
  // and the tracking does, from the real head, about 35 ms later. `resetsAlways`: the worst case, it resets on every write.
  bool frameTracking = false, resetsAlways = false, ignoreLiveStanding = false;
  M fileStanding = standing;
  M realHead{};
  bool resetPending = false;
  double resetAt = 0;
  int trackingResets = 0;

  // What SteamVR sees of the headset: the driver's turn on it.
  M seenHead(const M& head) const { return turning ? mul(turn, head) : head; }
  // SteamVR's own recenter, from the headset it sees: level, facing the way it faces, the middle under it, the floor kept.
  void recenter(const M& head) {
    const M h = seenHead(head);
    standing = mul(translate(h.m[0][3], standing.m[1][3], h.m[2][3]), rotY(yawOf(h)));
    seated = mul(translate(h.m[0][3], h.m[1][3], h.m[2][3]), rotY(yawOf(h)));
    if (!frameTracking) fileStanding = standing;
  }
  // main.cpp tells the driver through lie::Send, which holds the turn back while room view shows.
  Send send;
  void tell() {
    turning = send.driverOn();
    turn = turning ? send.turn : ident();
  }
  void roomView(bool shown) { if (send.setRoomView(shown)) tell(); }
  void act(const Action& a) {
    if (a.setTurn) {
      ++turnsSent;
      check(finite(a.turn), "only whole numbers go to the driver");
      send.take(a);
      tell();
    }
    if (a.setSeated) {
      ++seatedSent;
      worstSeatedTilt = std::max(worstSeatedTilt, tiltDeg(a.seated));
      seated = levelled(a.seated);  // what the real SteamVR does with whatever it's given
      // main.cpp writes the standing play space it's handed; without one, SteamVR's working copy keeps the file's.
      const bool given = !ignoreLiveStanding && finite(a.standing) && len(col(a.standing, 1)) > 0.5f;
      const M written = given ? levelled(a.standing) : fileStanding;
      const bool moved = !same(written, standing);
      standing = written;
      fileStanding = written;
      if (frameTracking && (moved || resetsAlways)) { resetPending = true; resetAt = t + 0.035; }
    }
    if (a.recenter) { recenterPending = true; recenterAt = t + 0.15; }  // main.cpp waits for the driver to stop turning
  }
  void tick(double dt, const M& head) {
    // The tracking's reset lands between the overlay's looks, as on the Frame.
    if (resetPending && t + dt >= resetAt) {
      resetPending = false;
      ++trackingResets;
      // From the real head, which way it faces worked out from a face looking near enough straight up, so a little
      // different every time (on the Frame my turn came out 75, then 76 degrees, and so on).
      standing = mul(translate(head.m[0][3], standing.m[1][3], head.m[2][3]), rotY(yawOf(head) + float(8 * std::sin(t * 7.3))));
    }
    t += dt;
    if (recenterPending && t >= recenterAt) { recenterPending = false; ++recenters; recenter(head); }
  }
};

struct Rig {
  FakeVR vr;
  Machine mc;
  Input in;
  M head = sittingHead();  // the real head
  bool valid = true;
  bool recenterSaid = false;
  std::string log;
  Rig() { in.on = false; in.driverReady = true; in.eyeM = kStandCm / 100.f; }
  // Hold the button: SteamVR levels the play space where the headset it sees is, and says so.
  void hold() { vr.recenter(head); recenterSaid = true; }
  Action turn(double dt = 0.1) {
    vr.tick(dt, head);
    in.now = vr.t;
    in.head = head;
    in.headValid = valid;
    in.haveSpace = true;
    in.standing = vr.standing;
    in.seated = vr.seated;
    in.recentered = recenterSaid;
    recenterSaid = false;
    Action a = mc.step(in);
    if (a.any()) log += std::string(a.why) + "; ";
    vr.act(a);
    return a;
  }
  void run(double secs) { for (double s = 0; s < secs; s += 0.1) turn(); }
  // The head the way a standing game sees it, and a seated game.
  M seen() const { return mul(inv(vr.standing), vr.seenHead(head)); }
  M seenSeated() const { return mul(inv(vr.seated), vr.seenHead(head)); }
  State state() const { return mc.state(in); }
};

}  // namespace

int main() {
  std::printf("lying-down mode\n");

  // ---- the maths
  {
    const M head = lyingHead(30, 0), room = mul(translate(0.4f, 0, -0.3f), rotY(-20));
    const M t = turnFor(head, room, 1.6f);
    const M seen = mul(inv(room), mul(t, head));
    check(levelAt(seen, 1.6f), "turned, the head lands level at eye height, straight above the middle");
    // In the room: the game's floor is 1.6 m from the head the other way from the top of the head (beyond the feet), and
    // faces the head.
    const M roomInRaw = mul(inv(t), room);  // the game's play space, put back where it is in the real room
    const Vec floorMid = apply(roomInRaw, {0, 0, 0}), h = pos(head), top = col(head, 1);
    check(near(floorMid.x, h.x - top.x * 1.6f) && near(floorMid.y, h.y - top.y * 1.6f) && near(floorMid.z, h.z - top.z * 1.6f),
          "the game's floor is 1.6 m beyond the chin, towards the feet");
    check(angleDeg(col(roomInRaw, 1), top) < 0.1f, "and it faces the head");
    // A hand resting on the chest, 30 cm towards the feet and 12 cm up off the body, shows in front of you and lower:
    // where a hand held at the waist would be, sitting up.
    const Vec chest = apply(head, {0, -0.30f, -0.12f});
    const Vec inGame = apply(mul(inv(room), t), chest);
    check(near(inGame.y, 1.6f - 0.30f) && near(inGame.z, -0.12f) && near(inGame.x, 0), "a hand on the chest shows in front of you, 30 cm down");
    check(!lying(sittingHead(), {0, 1, 0}) && lying(head, {0, 1, 0}), "sitting up isn't lying; lying is");
    check(lying(mul(translate(0, 1, 0), rotX(35)), {0, 1, 0}) && !lying(mul(translate(0, 1, 0), rotX(25)), {0, 1, 0}),
          "reclined 35 degrees counts as lying, a 25 degree nod doesn't");
    check(lying(mul(translate(0, 0.4f, 0), rotZ(90)), {0, 1, 0}), "lying on your side counts");
    const M rolled = lyingHead(-60, 25);
    check(levelAt(mul(inv(room), mul(turnFor(rolled, room, 1.2f), rolled)), 1.2f), "a head turned on the pillow still lands level");
  }

  // ---- switched on sitting: nothing; lie down and recenter: turned; looking around; height; off
  {
    Rig r;
    r.run(1);
    check(r.state() == State::Off && r.vr.turnsSent == 0 && r.vr.seatedSent == 0, "off: never touches anything");
    r.in.on = true;
    r.run(2);
    check(r.state() == State::WaitUpright && r.vr.turnsSent == 0, "on, sitting up: waits");
    r.head = lyingHead(40, 0);
    r.run(2);
    check(r.state() == State::WaitLying && r.vr.turnsSent == 0, "lying down alone doesn't turn it: you recenter, as on Quest");
    r.hold();
    const M roomAfterRecenter = r.vr.standing, seatedAfterRecenter = r.vr.seated;
    r.run(1);
    check(r.mc.engaged() && r.vr.turnsSent == 1, "a recenter while lying turns the world, once");
    check(levelAt(r.seen(), 1.6f), "and a game sees you level, at standing height");
    check(same(r.seenSeated(), ident()), "a seated game has you at its middle, level");
    check(r.vr.worstSeatedTilt < 0.5f, "the seated play space it sets is level, so SteamVR keeps it as it is");
    check(r.state() == State::On, "the page says it's on");
    r.head = mul(r.head, rotY(20));  // looking around: the view follows the head as normal, nothing more is sent
    r.run(3);
    check(r.vr.turnsSent == 1, "looking around sends nothing");
    r.head = lyingHead(40, 0);
    r.in.eyeM = kSitCm / 100.f;
    r.run(1);
    check(r.vr.turnsSent == 2 && levelAt(r.seen(), 1.2f), "a new height moves the floor, nothing else");
    r.in.on = false;
    r.run(1);
    check(!r.mc.engaged() && !r.vr.turning, "switched off: the driver stops turning");
    check(same(r.vr.standing, roomAfterRecenter) && r.vr.recenters == 0, "SteamVR's standing play space was never touched");
    check(same(r.vr.seated, seatedAfterRecenter), "and the seated one is put back as it was");
  }

  // ---- recentering again, lying another way; then sitting up
  {
    Rig r;
    r.in.on = true;
    r.head = lyingHead(0, 0);
    r.run(1);
    r.hold();
    r.run(2);
    check(r.mc.engaged(), "turned");
    const int t0 = r.vr.turnsSent;
    r.head = lyingHead(90, 35, 1.3f, 0.1f);  // rolled onto one side a bit, somewhere else on the bed
    r.run(1);
    check(!levelAt(r.seen(), 1.6f), "(moving on the bed tips the view, until you recenter)");
    r.hold();  // SteamVR recenters from the turned head it sees
    r.run(2);
    check(r.mc.engaged() && r.vr.turnsSent == t0 + 1 && levelAt(r.seen(), 1.6f), "recentered lying another way: level again, from there");
    r.head = sittingHead(10);
    r.hold();
    r.run(1);
    check(!r.mc.engaged() && !r.vr.turning, "recentered sitting up: the turn's gone");
    check(r.vr.recenters == 1, "and SteamVR recentered again, from the real head this time");
    const M s = r.seen();
    check(near(s.m[0][3], 0, 0.01f) && near(s.m[2][3], 0, 0.01f) && near(s.m[1][3], 1.2f, 0.01f), "a game sees you sitting where you are, 1.2 m up");
    check(dist(r.seenSeated(), ident()) < 0.01f, "seated games have you at their middle");
    check(r.state() == State::WaitUpright, "and the page says it's waiting");
  }

  // ---- recentering twice in the same spot: the second one still counts
  {
    Rig r;
    r.head = lyingHead(5);
    r.run(1);
    r.hold();  // switched off: a recenter does nothing of ours
    r.run(2);
    r.in.on = true;
    r.run(1);
    check(!r.mc.engaged(), "switched on lying down: waits for a recenter");
    r.hold();  // lands exactly where the last one did
    r.run(1);
    check(r.mc.engaged() && levelAt(r.seen(), 1.6f), "a recenter that changes nothing still turns it, because SteamVR says it happened");
  }

  // ---- the page: switched on while lying, Face forward
  {
    Rig r;
    r.head = lyingHead(-20);
    r.in.dashUp = true;
    r.run(1);
    r.in.on = true;
    r.mc.turnWhenShut();
    r.run(1);
    check(!r.mc.engaged() && r.vr.turnsSent == 0, "nothing while the dashboard's up");
    r.in.dashUp = false;
    r.run(1);
    check(r.mc.engaged() && levelAt(r.seen(), 1.6f), "the dashboard shut: turned, level");
    r.head = lyingHead(-50, 10);
    r.in.dashUp = true;
    r.run(0.5);
    r.mc.turnWhenShut();
    r.in.dashUp = false;
    r.run(1);
    check(levelAt(r.seen(), 1.6f), "Face forward from the page: level from the new way round");
    const M room = r.vr.standing;
    r.head = sittingHead();
    r.in.dashUp = true;
    r.run(0.5);
    r.mc.turnWhenShut();
    r.in.dashUp = false;
    r.run(1);
    check(!r.mc.engaged() && !r.vr.turning && same(r.vr.standing, room) && r.vr.recenters == 0, "Face forward sitting up: the room as it was");
    Rig s;
    s.in.on = true;
    s.mc.turnWhenShut();
    s.run(1);
    check(!s.mc.engaged() && s.vr.turnsSent == 0 && !s.mc.turnPending(), "switched on sitting up: nothing turns, nothing stays pending");
  }

  // ---- the headset sleeps and wakes, or finds its room again
  {
    Rig r;
    r.in.on = true;
    r.head = lyingHead(10);
    r.run(1);
    r.hold();
    r.run(1);
    const M room = r.vr.standing;
    // asleep: no tracking, and the Frame switches to a stand-in play space
    r.valid = false;
    r.vr.standing = ident();
    r.run(3);
    check(r.vr.turnsSent == 1 && r.mc.engaged(), "asleep: nothing is sent");
    // wakes, the room put back as it was, lying the same way
    r.vr.standing = room;
    r.valid = true;
    r.run(1);
    check(r.mc.engaged() && levelAt(r.seen(), 1.6f), "woke lying down: level");
    // finds its room again: a play space somewhere else
    r.vr.standing = mul(translate(-2, 0, 1), rotY(70));
    r.run(1);
    check(r.mc.engaged() && levelAt(r.seen(), 1.6f), "the room found again while lying: turned again from here, level");
    // put the headset down while asleep, wake it sitting up
    r.valid = false;
    r.vr.standing = ident();
    r.run(1);
    r.head = sittingHead();
    r.vr.standing = room;
    r.valid = true;
    r.run(1);
    check(!r.mc.engaged() && !r.vr.turning, "woke sitting up: the turn's gone");
  }

  // ---- the driver: an older one can't, and a gone one stops it
  {
    Rig r;
    r.in.driverReady = false;
    r.in.on = true;
    r.head = lyingHead();
    r.run(1);
    r.hold();
    r.run(1);
    check(!r.mc.engaged() && r.vr.turnsSent == 0 && r.state() == State::NeedsRestart, "an older driver: nothing sent, the page says restart SteamVR");
    r.in.driverReady = true;
    r.run(0.5);
    r.hold();
    r.run(1);
    check(r.mc.engaged(), "the new one loaded: works");
    r.in.driverReady = false;
    r.run(1);
    check(!r.mc.engaged() && !r.vr.turning, "the driver gone: stops");
  }

  // ---- left turned by a crash
  {
    Rig r;
    r.mc.leftTurned();
    r.head = sittingHead();
    r.run(1);
    check(r.vr.recenters == 1 && r.vr.turnsSent == 0, "left turned last time, sitting up: one recenter from the real head");
    Rig l;
    l.mc.leftTurned();
    l.in.on = true;
    l.head = lyingHead(-30);
    l.run(2);
    check(l.vr.recenters == 1 && l.mc.engaged() && levelAt(l.seen(), 1.6f), "left turned last time, lying with it on: recentered, then turned from here");
  }

  // ---- a Frame streaming from a PC
  {
    Rig r;
    r.in.on = true;
    r.head = lyingHead();
    r.run(1);
    r.hold();
    r.run(1);
    check(r.mc.engaged(), "turned on the Frame");
    r.in.standAside = true;
    r.run(1);
    check(!r.mc.engaged() && !r.vr.turning && r.state() == State::StandAside, "streaming starts: stops, and says the PC does it");
    r.hold();
    r.run(2);
    check(!r.mc.engaged() && !r.vr.turning, "recentering while streaming leaves it to the PC");
  }

  // ---- lie-test3 over Steam Link (29 November): the PC's dashboard panel came out above my head, upside down. The
  // Frame places the PC's panels in the real room, so the driver holds the turn back while the Frame's dashboard is open,
  // and reads that from the message the Frame sends (vrlinkdash.h).
  {
    using namespace fh::vrlinkdash;
    std::string b;
    check(base64("OAE=", 4, b) && b == std::string("\x38\x01", 2), "base64: field 7 = 1");
    check(base64("OAE", 3, b) && b == std::string("\x38\x01", 2), "base64 with its padding left off");
    check(!base64("OA*E", 4, b), "base64: a character that isn't one is refused");
    check(open("OAE=", 4), "lie-test3 over Steam Link: the Frame says its dashboard is open (state 1): hold the turn");
    check(open("OAI=", 4), "dimmed behind a docked panel (state 2) still shows the panel: hold");
    check(!open("", 0), "an empty message: shut (proto leaves out a 0)");
    check(!open("OAA=", 4), "state 0 written out: shut");
    check(open("EAE=", 4), "an older Frame that only sends the old visible flag: open");
    check(!open("EAE4AA==", 8), "the old flag says open, the new state says shut: the new one wins");
    // A whole message as the Frame's dashboard builds it: dock entries (field 1, nested), the active panel (3), the scale
    // (4, a float), focus (5), the state (7).
    std::string msg;
    msg += std::string("\x0a\x06\x08\x2a\x10\x01\x18\x00", 8);  // dock_entries { frame_id 42, dock_location 1, 0 }
    msg += std::string("\x18\x2a", 2);          // active_dashboard_frame_id 42
    msg += std::string("\x25\x00\x00\x80\x3f", 5);  // dashboard_scale 1.0
    msg += std::string("\x28\x01", 2);          // bar focused
    msg += std::string("\x38\x01", 2);          // dashboard_visibility_state 1
    check(visibility(msg) == 1, "a whole message: open");
    msg[msg.size() - 1] = 0;
    check(visibility(msg) == 0, "the same, shut");
    check(visibility(std::string("\x0a\x7f\x01", 3)) == -1, "a nested message longer than what's there: not a message");
    check(visibility(std::string("\x3b\x01", 2)) == -1, "a wire type proto doesn't use any more: not a message");
    check(visibility(std::string("\x38\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\x01", 12)) == -1, "a varint that never ends: not a message");
    check(!open("////", 4), "garbage that decodes: not open");
  }

  // ---- the Frame, 29 November: "heavy glitching and instability when changing the point of view to laying down".
  // Its log: lying down recentered ten times a second. Writing the seated play space wrote the saved file's standing one
  // too, which had fallen behind the live one; SteamVR told the tracking, which reset it from the real head; that read as
  // another recenter, and the world turned anew from wherever the head had drifted. The head drifts a little here, as a
  // real one does lying still.
  {
    auto frameRun = [](bool resetsAlways, bool stale, double secs, Rig& r) {
      r.vr.frameTracking = true;
      r.vr.resetsAlways = resetsAlways;
      r.in.on = true;
      r.head = lyingHead(20, 5);
      r.run(1);
      if (stale) r.vr.fileStanding = mul(translate(-0.8f, 0, 1.1f), rotY(-35));  // where a recenter long ago left the file
      r.hold();
      for (double s = 0; s < secs; s += 0.1) {
        const float d = float(std::sin(r.vr.t * 3.0));  // breathing, a little nod
        r.head = mul(lyingHead(20, 5), mul(translate(0.002f * d, 0.003f * d, 0), rotX(0.4f * d)));
        r.turn();
      }
    };
    Rig r;
    frameRun(false, true, 5, r);
    check(r.mc.engaged() && r.mc.turns() == 1, "the Frame: lying down and recentered with the saved play space behind: the world turns once, not ten times a second (" +
                                                     std::to_string(r.mc.turns()) + ")");
    check(r.vr.turnsSent <= 2 && r.vr.seatedSent == 1, "the Frame: SteamVR's play space written once, the driver told at most twice (" +
                                                           std::to_string(r.vr.turnsSent) + " turns, " + std::to_string(r.vr.seatedSent) + " writes)");
    check(r.vr.trackingResets == 0, "the Frame: the live standing play space goes back as it is, so SteamVR never has the tracking reset it");
    Rig w;
    frameRun(true, true, 5, w);  // the worst case: the tracking resets it after every write anyway
    check(w.mc.engaged() && w.mc.turns() == 1 && w.vr.seatedSent == 1 && w.vr.turnsSent <= 2,
          "the Frame, even if the tracking resets the play space after every write: one turn, one write, then still (" + std::to_string(w.mc.turns()) + " turns, " +
              std::to_string(w.vr.seatedSent) + " writes, " + std::to_string(w.vr.turnsSent) + " to the driver)");
    {
      const M s = w.seen();  // the head only nods and breathes a little: within a degree and a couple of centimetres
      check(near(s.m[0][3], 0, 0.02f) && near(s.m[1][3], 1.6f, 0.02f) && near(s.m[2][3], 0, 0.02f) && tiltDeg(s) < 1.5f,
            "and the game still sees you level at eye height, lined up with where the play space ended up");
    }
    Rig old;
    old.vr.ignoreLiveStanding = true;  // how test 2 wrote it: the saved file's standing play space
    frameRun(false, true, 5, old);
    check(old.mc.turns() == 1 && old.vr.seatedSent == 1, "the old way of writing it (the file's standing play space) can't loop any more either (" +
                                                             std::to_string(old.mc.turns()) + " turns)");
    // You recentering on purpose a while later still counts.
    w.hold();
    w.run(0.5);
    check(w.mc.turns() == 2, "recentering on purpose two seconds on: turned again from there");
    // Sitting up and recentering: back to normal, and the recenter SteamVR does from the real head doesn't turn it again.
    w.head = sittingHead(15);
    w.hold();
    w.run(3);
    check(!w.mc.engaged() && w.mc.turns() == 2 && !w.vr.turning, "sat up and recentered: off, and it stays off");
  }

  // ---- room view: the game goes upright while it shows, so the room looks as it is, and the same turn comes back after
  {
    Rig r;
    r.in.on = true;
    r.head = lyingHead(25, 10);
    r.run(1);
    r.hold();
    r.run(1);
    check(r.mc.engaged() && levelAt(r.seen(), 1.6f), "room view: turned first");
    const M before = r.vr.turn;
    const int sent = r.vr.turnsSent;
    r.vr.roomView(true);
    check(!r.vr.turning && same(r.vr.seenHead(r.head), r.head) && r.vr.send.held(), "room view opens: SteamVR sees the real head, so the room view is right");
    r.run(3);
    check(r.vr.turnsSent == sent && r.mc.engaged() && r.state() == State::On && !r.vr.turning, "while it shows, nothing else changes, and lying-down mode is still on");
    r.head = lyingHead(25, 30);  // looking around the room meanwhile
    r.run(1);
    r.vr.roomView(false);
    check(r.vr.turning && same(r.vr.turn, before) && !r.vr.send.held(), "room view closes: the very same turn comes back");
    r.head = lyingHead(25, 10);
    check(levelAt(r.seen(), 1.6f), "and the game is just as it was");

    // Recentering while room view shows: SteamVR recenters from the real head, and the world turns anew from it, ready.
    r.vr.roomView(true);
    r.head = lyingHead(-40);
    r.run(1);
    r.hold();
    r.run(1);
    check(r.mc.turns() == 2 && !r.vr.turning, "recentered during room view: a new turn, held back while it shows");
    r.vr.roomView(false);
    r.run(1);
    check(r.vr.turning && levelAt(r.seen(), 1.6f), "room view closes: facing forward from the recenter");

    // Switched off while room view shows: nothing comes back after.
    r.vr.roomView(true);
    r.in.on = false;
    r.run(1);
    r.vr.roomView(false);
    r.run(1);
    check(!r.mc.engaged() && !r.vr.turning, "switched off during room view: stays off when it closes");

    // Room view while it isn't turned changes nothing, and opening it twice is once.
    Rig o;
    o.vr.roomView(true);
    o.vr.roomView(true);
    check(!o.vr.turning && !o.vr.send.held(), "room view with nothing turned: nothing to hold");
    o.in.on = true;
    o.head = lyingHead();
    o.run(1);
    o.hold();
    o.run(1);
    check(o.mc.engaged() && !o.vr.turning && o.vr.send.held(), "turned while room view shows: held until it closes");
    o.vr.roomView(false);
    check(o.vr.turning && levelAt(o.seen(), 1.6f), "then it turns");
  }

  // ---- leaving
  {
    Rig r;
    r.in.on = true;
    r.head = lyingHead();
    r.run(1);
    r.hold();
    r.run(1);
    const Action a = r.mc.leave(r.in);
    check(a.setTurn && !a.turnOn && a.setSeated && !a.recenter, "closing stops the turn and puts the seated play space back");
    Rig n;
    check(!n.mc.leave(n.in).any(), "closing when it isn't turned does nothing");
  }

  // ---- broken numbers
  {
    Rig r;
    r.in.on = true;
    r.head = lyingHead();
    r.run(1);
    r.head.m[0][3] = NAN;
    r.recenterSaid = true;  // SteamVR says it recentered, while the head we're given is broken
    r.run(1);
    check(r.vr.turnsSent == 0, "a broken head pose turns nothing");
    r.head = lyingHead();
    r.in.eyeM = 50;
    r.run(1);
    check(r.mc.engaged() && near(r.seen().m[1][3], kMaxCm / 100.f), "the recenter waited for a good head; a silly height is held to 2 m");
    Rig z;
    z.in.on = true;
    z.head = lyingHead();
    z.vr.standing = M{};  // SteamVR hasn't got a play space yet
    z.run(1);
    z.hold();
    z.vr.standing = M{};
    z.run(1);
    check(z.vr.turnsSent == 0, "no play space yet: nothing");
  }

  std::printf("%s: %d checks, %d failures\n", g_fail ? "FAILED" : "PASSED", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
