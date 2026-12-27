// Does a hand have the shape of a hand? The bones come from SteamVR's files, which can change with any SteamVR update. The
// program asks this before it draws them, and draws no hand when the answer is no. The tests ask it too.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "ghost3d.h"

namespace fh {

inline std::string handSay(const char* what, float got) {
  char b[160];
  snprintf(b, sizeof b, "%s (%.1f)", what, got);
  return b;
}

// What's wrong with these bones as a right or left hand, anywhere in space, or "" when nothing is. Lengths are far wider
// than people's hands vary, so this only catches bones that are broken: wrong scale, wrong order, collapsed or flung away.
inline std::string bonesProblem(const V3 j[31]) {
  for (int i = 0; i < 31; ++i)
    if (!std::isfinite(j[i].x + j[i].y + j[i].z)) return handSay("a bone is nowhere: number", float(i));
  const float palm = len(j[12] - j[1]) * 1000;
  if (palm < 60 || palm > 120) return handSay("wrist to middle knuckle should be 60 to 120 mm", palm);
  static const char* const kNames[4] = {"index", "middle", "ring", "little"};
  for (int f = 0; f < 4; ++f) {
    const V3* b = j + 6 + f * 5;
    for (int s = 1; s < 4; ++s) {
      const float l = len(b[s + 1] - b[s]) * 1000;
      if (l < 10 || l > 65) return std::string(kNames[f]) + handSay(" finger bone should be 10 to 65 mm", l);
    }
  }
  for (int s = 2; s < 5; ++s) {
    const float l = len(j[s + 1] - j[s]) * 1000;
    if (l < 15 || l > 70) return handSay("thumb bone should be 15 to 70 mm", l);
  }
  // Knuckles side by side in order, and the thumb off to the index finger's side.
  const Frame3 f = handFrame(j);
  const auto across = [&](int i) { return dot(j[i] - j[1], f.a) * 1000; };
  for (int k = 7; k < 22; k += 5) {
    const float step = across(k) - across(k + 5);
    if (step < 8 || step > 45) return handSay("knuckles should sit 8 to 45 mm apart, index to little", step);
  }
  if (across(3) < across(12)) return handSay("the thumb is on the little finger's side", across(3));
  return "";
}

// The bones in the OpenXR grip frame: on the right side of the handle, the right way round, and holding it.
inline std::string gripBonesProblem(const V3 j[31], bool left) {
  const std::string bones = bonesProblem(j);
  if (!bones.empty()) return bones;
  const float side = left ? -1.f : 1.f;
  const V3 mid = (j[1] + j[12]) * 0.5f;
  if (mid.x * side < 0.02f || mid.x * side > 0.07f) return handSay("the palm should be 20 to 70 mm beside the handle", mid.x * side * 1000);
  if (std::fabs(mid.y) > 0.04f || std::fabs(mid.z) > 0.03f) return handSay("the palm is off centre on the handle, mm", std::max(std::fabs(mid.y), std::fabs(mid.z)) * 1000);
  const Frame3 f = handFrame(j);
  if (f.u.y > -0.9f) return handSay("the knuckles should point along -Y", f.u.y);
  if (f.a.z > -0.9f) return handSay("the index finger's side should face -Z", f.a.z);
  // Holding it: every fingertip has come round to the other side of the handle's centre line, or close to it.
  for (int tip = 10; tip <= 25; tip += 5)
    if (j[tip].x * side > 0.012f) return handSay("a fingertip isn't round the handle, mm short", j[tip].x * side * 1000);
  return "";
}

// The hand as it's drawn: those bones, with a skin that stays close to them.
inline std::string gripHandProblem(const Mesh& m, const V3 j[31], bool left) {
  const std::string bones = gripBonesProblem(j, left);
  if (!bones.empty()) return bones;
  if (m.p.size() < 1000 || m.p.size() != m.n.size()) return handSay("too rough to look like a hand, corners", float(m.p.size()));
  float stray = 0;
  V3 lo = m.p[0], hi = m.p[0];
  for (const V3& p : m.p) {
    if (!std::isfinite(p.x + p.y + p.z)) return "a corner of the skin is nowhere";
    float near2 = 1e9f;
    for (int i = 1; i < 26; ++i) { const V3 d = p - j[i]; near2 = std::min(near2, dot(d, d)); }
    stray = std::max(stray, near2);
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
  }
  stray = std::sqrt(stray) * 1000;
  if (stray > 80) return handSay("the skin strays from the bones, mm", stray);  // the glove's cuff reaches furthest
  const V3 size = (hi - lo) * 1000;
  if (std::max({size.x, size.y, size.z}) > 260 || std::min({size.x, size.y, size.z}) < 50) return handSay("not the size of a hand, mm", std::max({size.x, size.y, size.z}));
  return "";
}

}  // namespace fh
