// Do the hands on the page look like hands? Twice a picture went out with the hands wrong, because it was drawn on a
// machine without SteamVR's files. Now no hand is drawn there at all, and this checks that: with no files, with broken ones,
// and that the real hands come in once the files are there. Good hands are measured, in space and in the picture on the
// page, and some are broken on purpose to show the measuring notices. It also refuses any README picture that isn't on
// readme_pictures.txt. The last thing it does is save hands.png, to look at.
// Usage: test_hands <out-dir>, from the top of the source folder. Needs no headset and no SteamVR.
#include <cairo.h>
#include <json/json.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "glove.h"
#include "handcheck.h"
#include "platform.h"
#include "readme_pictures.h"
#include "ui.h"

using namespace fh;
namespace fs = std::filesystem;
static int fails = 0, checks = 0;
static void check(bool ok, const std::string& what) {
  ++checks;
  if (!ok) { ++fails; printf("FAIL: %s\n", what.c_str()); }
}

static const char* const kSkinned = "SteamVR's hand bones, with our own skin";

// ---------------------------------------------------------------- made-up SteamVR files
// A right hand closed round a handle: the relaxed one, with its fingers bent further and the thumb laid along the front.
static std::vector<V3> holdingBones() {
  V3 rest[31];
  restJoints(false, rest);
  std::vector<V3> j(rest, rest + 26);
  const float curl[3] = {0.65f, 1.80f, 2.80f};  // radians, each bone from the palm
  for (int k = 7; k < 26; k += 5) {
    const V3 first = rest[k + 1] - rest[k];
    const float fan = std::atan2(first.y, first.z);
    for (int s = 0; s < 3; ++s) {
      const float c = std::cos(curl[s]);
      j[k + s + 1] = j[k + s] + V3{std::sin(curl[s]), std::sin(fan) * c, std::cos(fan) * c} * len(rest[k + s + 1] - rest[k + s]);
    }
  }
  const V3 along = norm(V3{0.15f, 0.87f, 0.47f});
  j[2] = {0.016f, 0.026f, 0.024f};
  for (int s = 2; s < 5; ++s) j[s + 1] = j[s] + along * len(rest[s + 1] - rest[s]);
  return j;
}

// A hand skeleton file laid out like SteamVR's, with our own bones in it: a hundredth of life size, and no mesh.
static void writeSkeleton(const std::string& steamvr, float scale, const std::function<void(std::vector<V3>&)>& spoil = {}) {
  static const char* const kNames[26] = {
      "Root", "wrist_r", "finger_thumb_0_r", "finger_thumb_1_r", "finger_thumb_2_r", "finger_thumb_r_end",
      "finger_index_meta_r", "finger_index_0_r", "finger_index_1_r", "finger_index_2_r", "finger_index_r_end",
      "finger_middle_meta_r", "finger_middle_0_r", "finger_middle_1_r", "finger_middle_2_r", "finger_middle_r_end",
      "finger_ring_meta_r", "finger_ring_0_r", "finger_ring_1_r", "finger_ring_2_r", "finger_ring_r_end",
      "finger_pinky_meta_r", "finger_pinky_0_r", "finger_pinky_1_r", "finger_pinky_2_r", "finger_pinky_r_end"};
  std::vector<V3> j = holdingBones();  // there's no closing animation in these files, so the bones are closed already
  if (spoil) spoil(j);
  Json::Value root;
  root["asset"]["version"] = "2.0";
  for (int i = 0; i < 26; ++i) {
    const int parent = i == 0 ? -1 : i == 1 ? 0 : (i == 2 || i % 5 == 1) ? 1 : i - 1;  // each finger is a chain from the wrist
    const V3 d = (parent < 0 ? j[i] : j[i] - j[parent]) * scale;
    Json::Value& n = root["nodes"][i];
    n["name"] = kNames[i];
    n["translation"].append(d.x); n["translation"].append(d.y); n["translation"].append(d.z);
    if (parent >= 0) root["nodes"][parent]["children"].append(i);
  }
  std::string text = Json::FastWriter().write(root);
  while (text.size() % 4) text += ' ';
  const fs::path dir = fs::u8path(steamvr) / "resources" / "skeletons";
  fs::create_directories(dir);
  std::ofstream out(dir / "vr_glove_right_skeleton.glb", std::ios::binary);
  const uint32_t head[5] = {0x46546C67, 2, uint32_t(20 + text.size()), uint32_t(text.size()), 0x4E4F534A};
  out.write(reinterpret_cast<const char*>(head), sizeof head);
  out.write(text.data(), std::streamsize(text.size()));
}

struct Hand { Mesh mesh; V3 j[31]; std::string from, why; };
static Hand load(const std::string& dir, bool left) {
  Hand h;
  h.from = gripHandFromFiles(dir, left, h.mesh, h.j, &h.why);
  return h;
}

static void bothAreHands(const std::string& what, const std::string& dir, const char* from) {
  for (bool left : {true, false}) {
    const Hand h = load(dir, left);
    const std::string side = left ? "left" : "right", wrong = gripHandProblem(h.mesh, h.j, left);
    check(wrong.empty(), what + ", " + side + " hand: " + wrong);
    if (from) check(h.from == from, what + ", " + side + " hand came from " + h.from + ", not " + from);
    printf("%-34s %-5s %6zu corners, from %s\n", what.c_str(), side.c_str(), h.mesh.p.size(), h.from.c_str());
  }
}

// Files that don't make a hand: nothing to draw, a reason for the log, and bones that still say where a hand would be.
static void noHands(const std::string& what, const std::string& dir) {
  for (bool left : {true, false}) {
    const Hand h = load(dir, left);
    check(h.mesh.p.empty() && h.from.empty(), what + ": a hand was drawn anyway, from " + h.from);
    check(!h.why.empty(), what + ": it doesn't say why there's no hand");
    const float side = left ? -1.f : 1.f, x = (h.j[1].x + h.j[12].x) * 0.5f * side;
    check(x > 0.02f && x < 0.07f, what + ": the bones aren't beside the handle");
    if (left) printf("%-34s no hand: %s\n", what.c_str(), h.why.c_str());
  }
}

// ---------------------------------------------------------------- the measuring itself
static void noticesBadHands(const Hand& good) {
  const auto bad = [&](const char* what, const std::function<void(Hand&)>& spoil, bool left = false) {
    Hand h = good;
    spoil(h);
    const std::string wrong = gripHandProblem(h.mesh, h.j, left);
    check(!wrong.empty(), std::string("a hand that's ") + what + " should be noticed");
    printf("  %-34s %s\n", what, wrong.c_str());
  };
  const auto move = [](Hand& h, const std::function<V3(V3)>& f) {
    for (V3& p : h.mesh.p) p = f(p);
    for (V3& p : h.j) p = f(p);
  };
  printf("hands broken on purpose:\n");
  bad("twice the size", [&](Hand& h) { move(h, [](V3 p) { return p * 2.f; }); });
  bad("squashed flat", [&](Hand& h) { move(h, [](V3 p) { return V3{p.x, p.y * 0.4f, p.z}; }); });
  bad("5 cm off centre", [&](Hand& h) { move(h, [](V3 p) { return p + V3{0, 0, 0.05f}; }); });
  bad("back to front", [&](Hand& h) { move(h, [](V3 p) { return V3{p.x, -p.y, -p.z}; }); });
  bad("on the wrong side", [](Hand&) {}, true);
  bad("open, not holding anything", [](Hand& h) {
    for (int k = 7; k < 26; k += 5)
      for (int b = k; b < k + 3; ++b) h.j[b + 1] = h.j[b] + V3{0, -0.03f, 0};
  });
  bad("a few lumps (the old stand-in)", [](Hand& h) { h.mesh = buildSphere(0.05f); });
  bad("trailing a stray corner", [](Hand& h) { h.mesh.p[7] = {0.4f, 0, 0}; });
  bad("missing a number", [](Hand& h) { h.j[9].x = NAN; });
}

// ---------------------------------------------------------------- the picture on the page
struct Look { int hand = 0, thing = 0, edge = 0; double cx = 0, cy = 0; std::vector<uint8_t> px; };

// One picture as it's shown, copied into `cv` at x, y. Yellow is the hand, grey the controller.
static Look look(Canvas& cv, int x, int y, int S, bool left, int bottom = 0) {
  Look l;
  Canvas one(S, S);
  drawHandPreview(one, 0, 0, S, left, Offset{}, Offset{}, 1, 0.824, 0);
  l.px = one.toRGBA();
  for (int v = 0; v < S - bottom; ++v)
    for (int u = 0; u < S; ++u) {
      const uint8_t* p = &l.px[(size_t(v) * S + u) * 4];
      const bool hand = p[0] > 70 && p[2] < p[0] / 2, thing = !hand && p[0] > 45;
      l.hand += hand; l.thing += thing;
      if (hand || thing) { l.cx += u; l.cy += v; l.edge += u < 2 || v < 2 || u >= S - 2 || v >= S - 2; }
    }
  const double all = std::max(1, l.hand + l.thing);
  l.cx /= all * S; l.cy /= all * S;
  cairo_surface_flush(one.s);
  cairo_set_source_surface(cv.c, one.s, x, y);
  cairo_paint(cv.c);
  return l;
}

static void handsOnPage(Canvas& cv, int y, int S) {
  Look side[2];
  for (int k = 0; k < 2; ++k) {
    const std::string who = k == 0 ? "left picture" : "right picture";
    const Look& l = side[k] = look(cv, k * S, y, S, k == 0);
    const double all = std::max(1, l.hand + l.thing), share = l.hand / all;
    printf("%s: %.0f%% hand, %.0f%% of the square covered, middle at %.2f %.2f\n", who.c_str(), share * 100, 100 * all / (double(S) * S), l.cx, l.cy);
    check(share > 0.5, who + ": the hand is hidden behind the controller");
    check(l.thing > 0.03 * all, who + ": there's no controller in the hand");
    check(all > 0.15 * S * S && all < 0.75 * S * S, who + ": the hand is too small or too big");
    check(std::fabs(l.cx - 0.5) < 0.12 && std::fabs(l.cy - 0.5) < 0.12, who + ": the hand is off centre");
    check(l.edge == 0, who + ": the hand is cut off at the edge");
  }
  // The generic controllers are mirror images, so the pictures should be too.
  long long apart = 0;
  for (int v = 0; v < S; ++v)
    for (int u = 0; u < S; ++u)
      apart += std::abs(int(side[0].px[(size_t(v) * S + u) * 4]) - int(side[1].px[(size_t(v) * S + (S - 1 - u)) * 4]));
  const double mean = double(apart) / (double(S) * S);
  check(mean < 6, "the left and right pictures should mirror each other (" + std::to_string(mean) + " levels apart)");
}

static void noHandsOnPage(Canvas& cv, int y, int S) {
  for (int k = 0; k < 2; ++k) {
    const Look l = look(cv, k * S, y, S, k == 0, 40);  // the words along the bottom are measured by eye
    check(l.hand == 0, "with no hand files, something yellow is on the page");
    check(l.thing > 0.02 * S * S, "with no hand files, the controller should still be shown");
    int touching = 0;
    for (int u = 0; u < S; ++u) touching += l.px[(size_t(S - 40) * S + u) * 4] > 20;
    check(touching == 0, "with no hand files, the controller runs into the words under it");
  }
}

// Makes the program find SteamVR in this folder, the way SteamVR itself says where it is.
static void pointAt(const fs::path& made, const std::string& steamvr) {
  fs::create_directories(made / "config" / "openvr");
  Json::Value v;
  v["runtime"].append(fs::absolute(fs::u8path(steamvr)).generic_u8string());
  std::ofstream(made / "config" / "openvr" / "openvrpaths.vrpath") << Json::FastWriter().write(v);
  const std::string config = fs::absolute(made / "config").generic_u8string();
#ifdef _WIN32
  _putenv_s("LOCALAPPDATA", config.c_str());
#else
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);
#endif
}

// ---------------------------------------------------------------- the README's pictures
// Each one has to be on the list, which docs mode writes on a PC with the real models.
static void readmePicturesListed() {
  std::error_code ec;
  const auto listed = readmePictures("tests/readme_pictures.txt");
  check(!listed.empty(), "tests/readme_pictures.txt can't be read; run this from the top of the source folder");
  size_t seen = 0;
  const int before = fails;
  for (const auto& e : fs::directory_iterator("docs", ec)) {
    const std::string ext = e.path().extension().u8string(), name = e.path().filename().u8string();
    if (ext != ".png" && ext != ".gif" && ext != ".jpg") continue;
    ++seen;
    const auto it = listed.find(name);
    check(it != listed.end() && it->second == pictureHash(e.path()),
          "docs/" + name + " isn't the picture on tests/readme_pictures.txt. Draw it with docs mode on a PC with SteamVR, or look at it closely and add it by hand");
  }
  check(seen == listed.size(), "tests/readme_pictures.txt lists a picture that isn't in docs");
  printf("README pictures: %zu, %s\n", seen, fails == before ? "all on the list of pictures drawn with the real models" : "not all on the list");
}

int main(int argc, char** argv) {
  const std::string out = argc > 1 ? argv[1] : ".";
  const fs::path made = fs::u8path(out) / "hand-files";
  std::error_code ec;
  fs::remove_all(made, ec);
  const auto dir = [&](const char* name) { return (made / name).u8string(); };

  const std::string steamvr = platform::steamvrDir();  // before pointing the program anywhere else

  // No SteamVR at all, as on GitHub's machines and in the cloud.
  noHands("no SteamVR files", dir("none"));

  // Files like the Frame's, then ones a SteamVR update could bring. The program has to notice those and draw no hand.
  writeSkeleton(dir("good"), 0.01f);
  bothAreHands("bones like the Frame's", dir("good"), kSkinned);
  writeSkeleton(dir("metres"), 1.f);
  noHands("bones 100 times too big", dir("metres"));
  writeSkeleton(dir("tiny"), 0.0001f);
  noHands("bones 100 times too small", dir("tiny"));
  writeSkeleton(dir("shuffled"), 0.01f, [](std::vector<V3>& j) { for (int i = 7; i < 11; ++i) std::swap(j[i], j[i + 15]); });
  noHands("index and little finger swapped", dir("shuffled"));
  writeSkeleton(dir("collapsed"), 0.01f, [](std::vector<V3>& j) { j[13] = j[14] = j[15] = j[12]; });
  noHands("a finger with no length", dir("collapsed"));
  writeSkeleton(dir("cut"), 0.01f);
  fs::resize_file(fs::u8path(dir("cut")) / "resources" / "skeletons" / "vr_glove_right_skeleton.glb", 700);
  noHands("a file cut short", dir("cut"));

  // This machine's own SteamVR, if there is one. If its files are there but can't be used, SteamVR changed them, and
  // nobody would see a hand any more.
  if (fs::exists(fs::u8path(steamvr) / "resources" / "skeletons" / "vr_glove_right_skeleton.glb", ec)) {
    bothAreHands("this machine's SteamVR", steamvr, nullptr);
  } else {
    printf("NOTE: no SteamVR hand files here, so pictures of the pages drawn on this machine have no hands in them\n");
  }

  noticesBadHands(load(dir("good"), false));

  // The page itself: no hands while there are no files, then the real ones once they turn up, without a restart.
  const int S = 512;
  Canvas cv(2 * S, 2 * S);
  cairo_set_source_rgb(cv.c, 0.08, 0.08, 0.075);
  cairo_paint(cv.c);
  fs::create_directories(made / "later");
  pointAt(made, dir("later"));
  const int before = gripHandRev();
  const std::string key = dashKey(DashModel{});
  noHandsOnPage(cv, 0, S);
  writeSkeleton(dir("later"), 0.01f);
  for (int waited = 0; gripHandRev() == before && waited < 8000; waited += 100) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  check(gripHandRev() != before && gripHandFrom() == kSkinned, "the hands didn't come in once SteamVR's files were there: " + gripHandFrom());
  check(dashKey(DashModel{}) != key, "the page isn't drawn again when the hands come in");
  handsOnPage(cv, S, S);
  cv.savePNG(out + "/hands.png");

  readmePicturesListed();
  fs::remove_all(made, ec);
  printf("test_hands: %d checks, %d failures\n", checks, fails);
  return fails ? 1 : 0;
}
