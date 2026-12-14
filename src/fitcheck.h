#pragma once
// Test hook, off in the app. While it's on, the drawing code records every piece of text and every tappable shape it
// draws, and Canvas::savePNG checks the picture: any text that touches a tappable shape must sit inside its border with
// room for the hover and press highlight, and at a size that can be read. Violations are printed and counted.
//
// Why: the highlight is a 3 px outline just inside a button's border (4 to 6 px in on a filled one), and a pressed button
// moves in another 2.5 px. A label that gets close to the border meets the highlight there, and the drawing code shrinks
// a label that is too long to fit, which is how a button ends up with small text.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <cairo.h>

namespace fh {
namespace fit {

constexpr double kMarginOutline = 7;  // px from a border to the text's ink: the 3 px outline of a hover, plus a 4 px gap
constexpr double kMarginFilled = 9;    // the same on a filled shape, where the highlight sits 4 to 6 px in (3 px gap)
constexpr double kMinSize = 12;    // px: the smallest text allowed inside a tappable shape
constexpr double kMarginTint = 2;     // px: inside a hover that is only a tint, so the words never touch its edge
constexpr double kMaxShrink = 5;   // px: how far a label may be shrunk from the size it was meant to have
constexpr double kClear = 8;       // px: words that aren't on a button keep at least this far from one
constexpr double kLean = 0.20;     // the shapes' lean, the same number as kLean in ui.cpp

struct Text { cairo_t* c; double x0, y0, x1, y1, size, nominal; std::string s; };
struct Shape { cairo_t* c; double x, y, w, h; std::string id; bool onFill; double need[4]; };  // need: left, right, top, bottom
struct State {
  bool on = false, fatal = true;
  int violations = 0, pictures = 0;
  std::vector<Text> texts;
  std::vector<Shape> shapes;
};
inline State& state() { static State s; return s; }

inline void addText(cairo_t* c, double x0, double y0, double x1, double y1, double size, double nominal, const std::string& s) {
  if (x1 > x0 && y1 > y0) state().texts.push_back({c, x0, y0, x1, y1, size, nominal, s});
}
// bar: 0 for the usual outline hover; -1 or 1 for a tint with a bar down the left or right edge (cells packed with words).
inline void addShape(cairo_t* c, double x, double y, double w, double h, const std::string& id, bool onFill, int bar = 0) {
  const double all = bar ? kMarginTint : onFill ? kMarginFilled : kMarginOutline;
  Shape s{c, x, y, w, h, id, onFill, {all, all, all, all}};
  if (bar) s.need[bar < 0 ? 0 : 1] = kMarginOutline;
  state().shapes.push_back(s);
}
// A canvas starts over, or goes away: whatever was recorded for it no longer shows.
inline void drop(cairo_t* c) {
  State& st = state();
  st.texts.erase(std::remove_if(st.texts.begin(), st.texts.end(), [c](const Text& t) { return t.c == c; }), st.texts.end());
  st.shapes.erase(std::remove_if(st.shapes.begin(), st.shapes.end(), [c](const Shape& s) { return s.c == c; }), st.shapes.end());
}

// Checks what was drawn on c since it was last saved, then forgets it.
inline int check(cairo_t* c, const std::string& picture) {
  State& st = state();
  int bad = 0;
  const auto say = [&](const Shape& s, const Text& t, const char* what, double a = 0, double b = 0) {
    ++bad;
    if (std::string(what) == "shrunk") printf("FIT %s: \"%s\" in %s: shrunk from %.0f to %.0f px\n", picture.c_str(), t.s.c_str(), s.id.c_str(), t.nominal, t.size);
    else if (std::string(what) == "small") printf("FIT %s: \"%s\" in %s: only %.0f px tall\n", picture.c_str(), t.s.c_str(), s.id.c_str(), t.size);
    else if (std::string(what) == "crosses") printf("FIT %s: \"%s\" runs over the border of %s\n", picture.c_str(), t.s.c_str(), s.id.c_str());
    else printf("FIT %s: \"%s\" in %s: %s %.1f px from the border (needs %.0f)\n", picture.c_str(), t.s.c_str(), s.id.c_str(), what, a, b);
  };
  for (const Shape& s : st.shapes) {
    if (s.c != c) continue;
    const double d = s.h * kLean;
    for (const Text& t : st.texts) {
      if (t.c != c) continue;
      if (t.x1 <= s.x + 1.5 || t.x0 >= s.x + s.w - 1.5 || t.y1 <= s.y + 1.5 || t.y0 >= s.y + s.h - 1.5) continue;  // nowhere near it
      const double cx = (t.x0 + t.x1) / 2, cy = (t.y0 + t.y1) / 2;
      if (cx < s.x || cx > s.x + s.w || cy < s.y || cy > s.y + s.h) { say(s, t, "crosses"); continue; }
      // the sides lean, so the room on the left is least at the top of the text and on the right at its bottom
      const double left = t.x0 - (s.x + d * (1 - std::clamp((t.y0 - s.y) / s.h, 0.0, 1.0)));
      const double right = (s.x + s.w - d * std::clamp((t.y1 - s.y) / s.h, 0.0, 1.0)) - t.x1;
      const double top = t.y0 - s.y, bottom = s.y + s.h - t.y1;
      if (left < s.need[0]) say(s, t, "left", left, s.need[0]);
      else if (right < s.need[1]) say(s, t, "right", right, s.need[1]);
      else if (top < s.need[2]) say(s, t, "top", top, s.need[2]);
      else if (bottom < s.need[3]) say(s, t, "bottom", bottom, s.need[3]);
      else if (t.size < kMinSize) say(s, t, "small");
      else if (t.nominal - t.size > kMaxShrink) say(s, t, "shrunk");
    }
  }
  // Words that aren't on anything tappable (titles, labels, the game's name) keep their distance from what is.
  for (const Text& t : st.texts) {
    if (t.c != c) continue;
    const double cx = (t.x0 + t.x1) / 2, cy = (t.y0 + t.y1) / 2;
    bool onOne = false;
    for (const Shape& s : st.shapes)
      if (s.c == c && cx >= s.x && cx <= s.x + s.w && cy >= s.y && cy <= s.y + s.h) onOne = true;
    if (onOne) continue;
    for (const Shape& s : st.shapes) {
      if (s.c != c) continue;
      if (!(t.x1 <= s.x + 1.5 || t.x0 >= s.x + s.w - 1.5 || t.y1 <= s.y + 1.5 || t.y0 >= s.y + s.h - 1.5)) continue;  // crossing: said above
      const double dx = std::max({s.x - t.x1, t.x0 - (s.x + s.w), 0.0}), dy = std::max({s.y - t.y1, t.y0 - (s.y + s.h), 0.0});
      const double gap = dx > 0 && dy > 0 ? std::sqrt(dx * dx + dy * dy) : std::max(dx, dy);
      if (gap < kClear) {
        ++bad;
        printf("FIT %s: \"%s\" is only %.1f px from %s (needs %.0f)\n", picture.c_str(), t.s.c_str(), gap, s.id.c_str(), kClear);
      }
    }
  }
  ++st.pictures;
  st.violations += bad;
  drop(c);
  return bad;
}

}  // namespace fit
}  // namespace fh
