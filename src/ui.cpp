#include "ui.h"

#include "fitcheck.h"
#include "macro.h"

#include "glove.h"
#include "platform.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#ifndef _WIN32
#include <cairo-ft.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

namespace fh {

#ifdef _WIN32
bool g_betaTag = true;
#else
bool g_betaTag = false;
#endif
#ifndef UTMTFTM_VERSION
#define UTMTFTM_VERSION "0.0.0"
#endif
std::string g_versionTag = UTMTFTM_VERSION;

// ---------------------------------------------------------------- canvas
Canvas::Canvas(int W, int H) : w(W), h(H) {
  s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  c = cairo_create(s);
  rgba.resize(size_t(w) * h * 4);
}
Canvas::~Canvas() { fit::drop(c); cairo_destroy(c); cairo_surface_destroy(s); }
void Canvas::clear() { fit::drop(c); cairo_save(c); cairo_set_operator(c, CAIRO_OPERATOR_CLEAR); cairo_paint(c); cairo_restore(c); }
const std::vector<uint8_t>& Canvas::toRGBA() {
  cairo_surface_flush(s);
  const uint8_t* src = cairo_image_surface_get_data(s);
  int stride = cairo_image_surface_get_stride(s);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const uint8_t* p = src + y * stride + x * 4;  // BGRA premultiplied
      uint8_t* d = &rgba[(size_t(y) * w + x) * 4];
      uint8_t a = p[3];
      if (a == 255) { d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = 255; continue; }
      if (a == 0) { d[0] = d[1] = d[2] = d[3] = 0; continue; }
      auto un = [a](uint8_t v) { return uint8_t(std::min(255, v * 255 / a)); };
      d[0] = un(p[2]); d[1] = un(p[1]); d[2] = un(p[0]); d[3] = a;
    }
  return rgba;
}
bool Canvas::savePNG(const std::string& path) {
  if (fit::state().on) {
    const size_t cut = path.find_last_of("/\\");
    const int bad = fit::check(c, cut == std::string::npos ? path : path.substr(cut + 1));
    if (bad && fit::state().fatal) fprintf(stderr, "%d fit problem(s) in %s\n", bad, path.c_str());
  }
  cairo_surface_flush(s);
  return cairo_surface_write_to_png(s, path.c_str()) == CAIRO_STATUS_SUCCESS;
}

// ---------------------------------------------------------------- theme + primitives
// A calibration tool with some speed in it: graphite, printed-looking off-white, one hi-vis accent for the action.
// Shapes lean at one shared angle instead of being rounded, and ruled lines replace cards. The accent only ever means "do this".
// The accent is yellow on the Frame and electric purple on Windows (see Accent in ui.h).
namespace {
struct RGB { double r, g, b; };
const RGB INK{0.082, 0.082, 0.078}, RAISED{0.145, 0.145, 0.138}, LINE{0.30, 0.30, 0.285};
const RGB PAPER{0.925, 0.925, 0.905}, DIM{0.62, 0.62, 0.59}, FAINT{0.40, 0.40, 0.38};
const RGB ALERT{1.0, 0.33, 0.20}, LIVE{0.36, 0.86, 0.38};
// SIGNAL fills shapes. SIGNAL_TEXT is the same colour for text and thin lines on the dark page: purple that dark is hard to
// read small, so purple's is a brighter one. ON_SIGNAL is what goes on top of a SIGNAL fill. MARK_SHADE is the
// shadow hand on the icon.
RGB SIGNAL, SIGNAL_TEXT, ON_SIGNAL, MARK_SHADE;
#ifdef _WIN32
Accent g_accent = Accent::Purple;
#else
Accent g_accent = Accent::Yellow;
#endif
void applyAccent() {
  if (g_accent == Accent::Yellow) {
    SIGNAL = SIGNAL_TEXT = {1.0, 0.824, 0.0};
    ON_SIGNAL = INK;
    MARK_SHADE = {0.78, 0.62, 0.0};
  } else {
    SIGNAL = {0.749, 0.0, 1.0};          // #bf00ff
    SIGNAL_TEXT = {0.839, 0.361, 1.0};   // #d65cff
    ON_SIGNAL = {1.0, 1.0, 1.0};         // white on it reads better than black
    MARK_SHADE = {0.45, 0.0, 0.60};
  }
}
const bool g_accentReady = (applyAccent(), true);

const double kLean = 0.20;  // sideways shift per unit of height: every shape's sides stay parallel, whatever its size

void set(cairo_t* c, RGB k, double a = 1) { cairo_set_source_rgba(c, k.r, k.g, k.b, a); }
void box(cairo_t* c, double x, double y, double w, double h, RGB k, double a = 1) {
  cairo_rectangle(c, x, y, w, h); set(c, k, a); cairo_fill(c);
}
void hline(cairo_t* c, double x0, double x1, double y, RGB k = LINE, double a = 1, double width = 1) { box(c, x0, y, x1 - x0, width, k, a); }

// A shape leaning forward, inside the box x, y, w, h: its top edge starts d in from the left, its bottom edge ends d short of the right.
void leanPath(cairo_t* c, double x, double y, double w, double h) {
  double d = h * kLean;
  cairo_new_sub_path(c);
  cairo_move_to(c, x + d, y);
  cairo_line_to(c, x + w, y);
  cairo_line_to(c, x + w - d, y + h);
  cairo_line_to(c, x, y + h);
  cairo_close_path(c);
}
void slab(cairo_t* c, double x, double y, double w, double h, RGB k, double a = 1) {
  leanPath(c, x, y, w, h); set(c, k, a); cairo_fill(c);
}
void frame(cairo_t* c, double x, double y, double w, double h, RGB k, double a = 1, double width = 2) {
  if (fit::state().on) fit::addBlock(c, x, y, w, h);
  leanPath(c, x + width / 2, y + width / 2, w - width, h - width); set(c, k, a);
  cairo_set_line_width(c, width); cairo_set_line_join(c, CAIRO_LINE_JOIN_MITER); cairo_stroke(c);
}

enum Face { Body, Semi };
#ifdef _WIN32
// Bahnschrift is Windows' own DIN-style face, on every PC since Windows 10 1709. It's a variable font, and through
// cairo only its regular and bold load: its other named weights silently come out as Arial.
void face(cairo_t* c, Face f, double size) {
  static const bool din = [] {
    const char* w = std::getenv("WINDIR");
    return w && std::ifstream(std::string(w) + "\\Fonts\\bahnschrift.ttf").good();
  }();
  cairo_select_font_face(c, din ? "Bahnschrift" : "Segoe UI", CAIRO_FONT_SLANT_NORMAL, f == Body ? CAIRO_FONT_WEIGHT_NORMAL : CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(c, size);
}
#else
// Linux has no Bahnschrift, and which fonts a headset has isn't ours to count on, so Barlow, the closest free match,
// ships with the program. Both faces stay loaded for as long as it runs.
cairo_font_face_t* loadFace(const char* file) {
  static FT_Library ft = nullptr;
  if (!ft && FT_Init_FreeType(&ft)) return nullptr;
  FT_Face f = nullptr;
  if (FT_New_Face(ft, (platform::exeDir() + "/fonts/" + file).c_str(), 0, &f)) return nullptr;
  return cairo_ft_font_face_create_for_ft_face(f, 0);
}
void face(cairo_t* c, Face f, double size) {
  static cairo_font_face_t* const faces[2] = {loadFace("Barlow-Regular.ttf"), loadFace("Barlow-SemiBold.ttf")};
  static cairo_font_options_t* const options = [] {  // exact letter widths, so spaced-out capitals sit evenly
    cairo_font_options_t* o = cairo_font_options_create();
    cairo_font_options_set_hint_metrics(o, CAIRO_HINT_METRICS_OFF);
    return o;
  }();
  if (faces[f]) cairo_set_font_face(c, faces[f]);
  else cairo_select_font_face(c, "sans-serif", CAIRO_FONT_SLANT_NORMAL, f == Body ? CAIRO_FONT_WEIGHT_NORMAL : CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_options(c, options);
  cairo_set_font_size(c, size);
}
#endif
double textW(cairo_t* c, const std::string& s, double size, bool bold) {
  face(c, bold ? Semi : Body, size);
  cairo_text_extents_t e; cairo_text_extents(c, s.c_str(), &e);
  return e.x_advance;
}
std::string clipped(cairo_t* c, const std::string& s, double size, bool bold, double maxW);
// align: 0 left, 1 centre, 2 right. Given maxW, the font shrinks to fit, down to a size that still reads in a headset, and
// what still doesn't fit is cut short with "...": it never runs past maxW.
double text(cairo_t* c, double x, double y, double size, const std::string& full, bool bold, RGB k, double a = 1,
            int align = 0, double maxW = 0) {
  const double nominal = size;
  std::string s = full;
  double w = textW(c, s, size, bold);
  while (maxW > 0 && w > maxW && size > 13) { size -= 1; w = textW(c, s, size, bold); }
  if (maxW > 0 && w > maxW) { s = clipped(c, s, size, bold, maxW); w = textW(c, s, size, bold); }
  face(c, bold ? Semi : Body, size);
  double sx = align == 1 ? x - w / 2 : align == 2 ? x - w : x;
  cairo_move_to(c, sx, y);
  set(c, k, a);
  cairo_show_text(c, s.c_str());
  if (fit::state().on) {
    cairo_text_extents_t e; cairo_text_extents(c, s.c_str(), &e);
    fit::addText(c, sx + e.x_bearing, y + e.y_bearing, sx + e.x_bearing + e.width, y + e.y_bearing + e.height, size, nominal, s);
  }
  return w;
}

// Capitals, spaced out a little, the way a maker prints them on a panel.
std::vector<std::string> utf8Chars(const std::string& s) {
  std::vector<std::string> out;
  for (size_t i = 0; i < s.size();) {
    unsigned char b = s[i];
    size_t n = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
    out.push_back(s.substr(i, n));
    i += n;
  }
  return out;
}
std::string upper(std::string s) {
  for (auto& ch : s) if (static_cast<unsigned char>(ch) < 0x80) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  return s;
}
// A line that doesn't fit at a size worth reading is cut short, with "..." where it stops.
std::string clipped(cairo_t* c, const std::string& s, double size, bool bold, double maxW) {
  if (textW(c, s, size, bold) <= maxW) return s;
  const auto chars = utf8Chars(s);
  for (size_t n = chars.size(); n > 1; --n) {
    std::string cut;
    for (size_t i = 0; i + 1 < n; ++i) cut += chars[i];
    while (!cut.empty() && cut.back() == ' ') cut.pop_back();
    cut += "...";
    if (textW(c, cut, size, bold) <= maxW) return cut;
  }
  return "...";
}
double capsW(cairo_t* c, const std::string& s, double size, double track, Face f = Semi) {
  face(c, f, size);
  double w = 0;
  for (const auto& ch : utf8Chars(s)) { cairo_text_extents_t e; cairo_text_extents(c, ch.c_str(), &e); w += e.x_advance + track; }
  return w > 0 ? w - track : 0;
}
double caps(cairo_t* c, double x, double y, double size, const std::string& raw, RGB k, double a = 1, int align = 0, double track = 1.4, double maxW = 0, Face f = Semi) {
  std::string s = upper(raw);
  const double nominal = size;
  double w = capsW(c, s, size, track, f);
  while (maxW > 0 && w > maxW && size > 11) { size -= 1; w = capsW(c, s, size, track, f); }
  if (maxW > 0 && w > maxW) {  // still too long: cut short, the same as text()
    auto chars = utf8Chars(s);
    while (chars.size() > 1 && w > maxW) {
      chars.pop_back();
      s.clear();
      for (const auto& ch : chars) s += ch;
      while (!s.empty() && s.back() == ' ') s.pop_back();
      s += "...";
      w = capsW(c, s, size, track, f);
    }
  }
  face(c, f, size);
  double px = align == 1 ? x - w / 2 : align == 2 ? x - w : x;
  const double startX = px;
  double inkTop = 1e9, inkBottom = -1e9, inkLeft = 1e9, inkRight = -1e9;
  set(c, k, a);
  for (const auto& ch : utf8Chars(s)) {
    cairo_text_extents_t e; cairo_text_extents(c, ch.c_str(), &e);
    cairo_move_to(c, px, y);
    cairo_show_text(c, ch.c_str());
    if (e.width > 0 && e.height > 0) {
      inkTop = std::min(inkTop, y + e.y_bearing); inkBottom = std::max(inkBottom, y + e.y_bearing + e.height);
      inkLeft = std::min(inkLeft, px + e.x_bearing); inkRight = std::max(inkRight, px + e.x_bearing + e.width);
    }
    px += e.x_advance + track;
  }
  if (fit::state().on && inkRight > inkLeft) fit::addText(c, inkLeft, inkTop, inkRight, inkBottom, size, nominal, raw);
  (void)startX;
  return w;
}
// The quieter kind: lighter weight, for naming things rather than doing them. Given maxW, a label too long for it is
// cut short with "..." rather than run into whatever is next.
double label(cairo_t* c, double x, double y, double size, const std::string& s, RGB k = DIM, int align = 0, double maxW = 0) {
  std::string shown = s;
  if (maxW > 0 && capsW(c, upper(s), size, 1.6, Body) > maxW) {
    const auto chars = utf8Chars(s);
    shown = "...";
    for (size_t n = chars.size(); n > 1; --n) {
      std::string cut;
      for (size_t i = 0; i + 1 < n; ++i) cut += chars[i];
      while (!cut.empty() && (cut.back() == ' ' || cut.back() == ',')) cut.pop_back();
      cut += "...";
      if (capsW(c, upper(cut), size, 1.6, Body) <= maxW) { shown = cut; break; }
    }
  }
  return caps(c, x, y, size, shown, k, 1, align, 1.6, 0, Body);
}

// A small indicator light.
void lamp(cairo_t* c, double x, double y, double s, RGB k) { slab(c, x, y, s * 1.2, s, k); }

const std::string* g_hover = nullptr;  // the laser and press states of the page being drawn, for click feedback
const std::string* g_down = nullptr;

// Static press states over any tappable shape: outlined under the laser, darker while held.
// onFill: the shape is filled with a bright colour, so the marks are onInk: dark on yellow or off-white, white on purple.
void fxOver(cairo_t* c, double x, double y, double w, double h, const std::string& id, bool enabled = true, bool onFill = false,
            RGB onInk = INK, int bar = 0) {
  if (fit::state().on) fit::addShape(c, x, y, w, h, id, onFill, bar);
  if (!g_hover || !g_down) return;
  bool hov = *g_hover == id, dn = *g_down == id && enabled;
  if (!hov && !dn) return;
  if (dn) slab(c, x, y, w, h, {0, 0, 0}, 0.22);
  else if (enabled && !onFill) slab(c, x, y, w, h, PAPER, bar ? 0.16 : 0.10);
  if (bar) {
    // A cell packed with words: a tint and a bar down its outer edge, so no outline runs along the text.
    const double d = h * kLean, bw = 3;
    cairo_new_sub_path(c);
    if (bar < 0) {
      cairo_move_to(c, x + d, y); cairo_line_to(c, x + d + bw, y); cairo_line_to(c, x + bw, y + h); cairo_line_to(c, x, y + h);
    } else {
      cairo_move_to(c, x + w - bw, y); cairo_line_to(c, x + w, y); cairo_line_to(c, x + w - d, y + h); cairo_line_to(c, x + w - d - bw, y + h);
    }
    cairo_close_path(c);
    set(c, onFill ? onInk : PAPER, enabled ? 1 : 0.35);
    cairo_fill(c);
    return;
  }
  double in = onFill ? 4 : 0;
  frame(c, x + in, y + in, w - 2 * in, h - 2 * in, onFill ? onInk : PAPER, enabled ? 1 : 0.35, onFill ? 2 : 3);
}

enum Style { Outline, Primary, Danger, Solid, OnSignal };

void button(cairo_t* c, std::vector<Button>& out, double x, double y, double w, double h, const std::string& id,
            const std::string& text, Style style, bool enabled = true) {
  out.push_back({x, y, w, h, id, enabled});
  bool dn = g_down && *g_down == id && enabled;
  if (dn) { x += 2.5; y += 2.5; w -= 5; h -= 5; }  // pushed in
  bool filled = enabled && (style == Primary || style == Danger || style == Solid);
  if (filled) slab(c, x, y, w, h, style == Primary ? SIGNAL : style == Danger ? ALERT : PAPER);
  else if (!enabled) frame(c, x, y, w, h, FAINT, 0.6, 2);
  else frame(c, x, y, w, h, style == OnSignal ? ON_SIGNAL : PAPER, style == OnSignal ? 1 : 0.7, 2);
  const bool onSignal = style == OnSignal || (filled && style == Primary);
  fxOver(c, x, y, w, h, id, enabled, filled || style == OnSignal, onSignal ? ON_SIGNAL : INK);
  double size = std::min(h * 0.42, 23.0);
  RGB ink = !enabled ? FAINT : onSignal ? ON_SIGNAL : filled ? INK : PAPER;
  caps(c, x + w / 2, y + h / 2 + size * 0.36, size, text, ink, 1, 1, 1.4, w - 22 - h * kLean * 1.3);
}

// A plain pictogram of an open hand, cut off square at the wrist like a safety sign, leaning with everything else.
// (cx, cy) is the middle of the shape; s is roughly its height.
void handMark(cairo_t* c, double cx, double cy, double s, RGB k) {
  cairo_save(c);
  cairo_translate(c, cx, cy);
  cairo_matrix_t lean;
  cairo_matrix_init(&lean, 1, 0, -kLean, 1, 0, 0);
  cairo_transform(c, &lean);
  cairo_scale(c, s, s);
  set(c, k);
  cairo_move_to(c, -0.250, -0.040);
  cairo_line_to(c, 0.240, -0.040);
  cairo_line_to(c, 0.240, 0.150);
  cairo_curve_to(c, 0.240, 0.250, 0.170, 0.300, 0.130, 0.345);
  cairo_line_to(c, 0.130, 0.500);
  cairo_line_to(c, -0.150, 0.500);
  cairo_line_to(c, -0.150, 0.345);
  cairo_curve_to(c, -0.190, 0.300, -0.250, 0.250, -0.250, 0.150);
  cairo_close_path(c);
  cairo_fill(c);
  cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_width(c, 0.104);
  const double f[4][2] = {{-0.198, -0.300}, {-0.066, -0.440}, {0.066, -0.470}, {0.190, -0.390}};
  for (const auto& d : f) {
    cairo_move_to(c, d[0], 0.0);
    cairo_line_to(c, d[0], d[1]);
    cairo_stroke(c);
  }
  cairo_set_line_width(c, 0.116);
  cairo_move_to(c, 0.180, 0.200);
  cairo_line_to(c, 0.410, -0.050);
  cairo_stroke(c);
  cairo_restore(c);
}

// The app's mark: a hand on a slab of the accent, with its own offset shadow behind it.
void markTile(cairo_t* c, double x, double y, double w, double h) {
  slab(c, x, y, w, h, SIGNAL);
  double s = h * 0.66, cx = x + w * 0.49, cy = y + h * 0.545;
  handMark(c, cx - h * 0.085, cy - h * 0.050, s, MARK_SHADE);
  handMark(c, cx + h * 0.030, cy + h * 0.025, s, ON_SIGNAL);
}

// A gear: the sign for Settings. (cx, cy) is its middle, r its outer radius.
void gearMark(cairo_t* c, double cx, double cy, double r, RGB k) {
  set(c, k);
  const int teeth = 8;
  const double inner = r * 0.74, half = 3.14159265358979 / teeth * 0.5;
  cairo_new_path(c);
  for (int i = 0; i < teeth; ++i) {
    const double a = 2 * 3.14159265358979 * i / teeth;
    cairo_line_to(c, cx + inner * std::cos(a - half * 1.6), cy + inner * std::sin(a - half * 1.6));
    cairo_line_to(c, cx + r * std::cos(a - half), cy + r * std::sin(a - half));
    cairo_line_to(c, cx + r * std::cos(a + half), cy + r * std::sin(a + half));
    cairo_line_to(c, cx + inner * std::cos(a + half * 1.6), cy + inner * std::sin(a + half * 1.6));
  }
  cairo_close_path(c);
  cairo_new_sub_path(c);
  cairo_arc_negative(c, cx, cy, r * 0.34, 0, -2 * 3.14159265358979);
  cairo_set_fill_rule(c, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_fill(c);
  cairo_set_fill_rule(c, CAIRO_FILL_RULE_WINDING);
}

void check(cairo_t* c, double x, double y, double s, RGB k) {
  cairo_move_to(c, x, y + s * 0.55); cairo_line_to(c, x + s * 0.38, y + s * 0.9); cairo_line_to(c, x + s, y + s * 0.15);
  set(c, k); cairo_set_line_width(c, s * 0.2); cairo_set_line_cap(c, CAIRO_LINE_CAP_BUTT);
  cairo_set_line_join(c, CAIRO_LINE_JOIN_MITER); cairo_stroke(c);
}

std::string fmt(const char* f, double v) { char b[64]; snprintf(b, sizeof b, f, v); return b; }
}  // namespace

void setAccent(Accent a) { g_accent = a; applyAccent(); }
Accent accent() { return g_accent; }
void accentRGB(float rgb[3]) { rgb[0] = float(SIGNAL.r); rgb[1] = float(SIGNAL.g); rgb[2] = float(SIGNAL.b); }

// ---------------------------------------------------------------- click feedback
const Button* hitButton(const std::vector<Button>& b, double x, double y) {
  for (const auto& k : b)
    if (x >= k.x && x <= k.x + k.w && y >= k.y && y <= k.y + k.h) return &k;
  return nullptr;
}

const Button* findButton(const std::vector<Button>& b, const std::string& id) {
  for (const auto& k : b)
    if (k.id == id) return &k;
  return nullptr;
}

// The bar's ends sit 14 px in from the button's, so the handle can be grabbed right at either end.
int sliderValue(const Button& bar, double x, int lo, int hi, int step) {
  const double x0 = bar.x + 14, x1 = bar.x + bar.w - 14;
  const double t = x1 > x0 ? std::max(0.0, std::min(1.0, (x - x0) / (x1 - x0))) : 0;
  const int v = lo + int(std::lround(t * (hi - lo) / step)) * step;
  return std::max(lo, std::min(hi, v));
}

// ---------------------------------------------------------------- text helpers
std::string friendlyOffset(const Offset& o) {
  if (o.zero()) return "No offset";
  std::string out;
  auto part = [&](float v, const char* pos, const char* neg) {
    if (std::fabs(v) < 0.005f) return;
    if (!out.empty()) out += ", ";
    out += fmt("%.1f cm ", std::fabs(v) * 100) + (v > 0 ? pos : neg);
  };
  part(-o.pos[2], "forward", "back");
  part(o.pos[1], "up", "down");
  part(o.pos[0], "right", "left");
  M m = fromOffset(o);
  float tr = m.m[0][0] + m.m[1][1] + m.m[2][2];
  float ang = std::acos(std::clamp((tr - 1) / 2, -1.f, 1.f)) / kDeg;
  if (ang >= 0.5f) {
    if (!out.empty()) out += "  \xC2\xB7  ";
    out += fmt("turned %.0f\xC2\xB0", ang);
  }
  return out.empty() ? "No offset" : out;
}

// ---------------------------------------------------------------- 3D preview
// The controller each hand is on, as SteamVR draws it, moved into the grip frame so it sits in the hand where
// the game puts it. Until SteamVR has said what it is, a generic shape.
static Mesh g_controller[2];
static bool g_controllerSet[2] = {false, false};
static int g_controllerRev = 0;

void setControllerModel(bool left, const Mesh& inDeviceFrame, const M& gripFromRaw) {
  Mesh& m = g_controller[left ? 0 : 1];
  m = inDeviceFrame;
  M toGrip = inv(gripFromRaw);
  for (auto& p : m.p) p = xfP(toGrip, p);
  for (auto& n : m.n) n = norm(xfN(toGrip, n));
  g_controllerSet[left ? 0 : 1] = true;
  ++g_controllerRev;
}

static const Mesh& controllerModel(bool left) {
  static const Mesh generic[2] = {buildController(true), buildController(false)};
  return g_controllerSet[left ? 0 : 1] ? g_controller[left ? 0 : 1] : generic[left ? 0 : 1];
}

void drawHandPreview(Canvas& cv, double x, double y, double size, bool left, const Offset& applied,
                     const Offset& ghostBase, double r, double g, double b) {
  int S = (int)size;
  struct Cached { std::string key; cairo_surface_t* img = nullptr; };
  static Cached cache[2];
  char kb[512];
  snprintf(kb, sizeof kb, "%d|%d|%d|%.5f,%.5f,%.5f,%.3f,%.3f,%.3f|%.5f,%.5f,%.5f,%.3f,%.3f,%.3f|%.3f,%.3f,%.3f", S, g_controllerRev, gripHandRev(),
           applied.pos[0], applied.pos[1], applied.pos[2], applied.rot[0], applied.rot[1], applied.rot[2],
           ghostBase.pos[0], ghostBase.pos[1], ghostBase.pos[2], ghostBase.rot[0], ghostBase.rot[1], ghostBase.rot[2], r, g, b);
  Cached& ce = cache[left ? 0 : 1];
  if (ce.img && ce.key == kb) {
    cairo_t* c = cv.c;
    cairo_save(c);
    cairo_rectangle(c, x, y, size, size);
    cairo_clip(c);
    fit::drop(c); set(c, INK); cairo_paint(c);
    cairo_set_source_surface(c, ce.img, x, y);
    cairo_paint(c);
    cairo_restore(c);
    return;
  }
  const Mesh& controller = controllerModel(left);
  const Mesh& hand = gripHandMesh(left);
  const bool noHand = hand.p.empty();  // SteamVR's hand hasn't been found (yet): only the controller, and it says so
  bool moved = !applied.zero() && !noHand;
  // Your own view of your own hand: the camera sits behind the wrist and above it, looking down over the back of
  // the hand, so the wrist end is nearest and the knuckles and trigger point away. The long lens keeps the wrist
  // from ballooning. Grey = where the game puts the hand, coloured = where yours goes. With no offset there's only the one.
  float sx = left ? -1.f : 1.f;
  M G0 = ident();
  M D = mul(G0, fromOffset(ghostBase));
  M H = mul(mul(G0, fromOffset(applied)), fromOffset(ghostBase));
  // Frame to the content: every vertex of both hands and the controller fits, as large as possible,
  // with the camera always far enough back (any offset up to the limit, any rotation).
  std::vector<V3> pts;
  pts.reserve(2 * hand.p.size() + controller.p.size());
  for (const auto& p : hand.p) { if (moved) pts.push_back(xfP(D, p)); pts.push_back(xfP(H, p)); }
  for (const auto& p : controller.p) pts.push_back(xfP(G0, p));
  V3 lo = pts[0], hi = pts[0];
  for (const auto& p : pts) {
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
  }
  V3 centre = (lo + hi) * 0.5f;
  float radius = 0;
  for (const auto& p : pts) radius = std::max(radius, len(p - centre));
  V3 N = norm(V3{sx * -0.06f, 0.52f, -0.85f}), up = norm(V3{0, 0, -1});
  V3 cam = centre + N * (0.90f + radius);
  V3 X = norm(cross(up, N)), Y = cross(N, X);
  float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
  for (const auto& p : pts) {
    V3 q = cam + (p - cam) * (dot(centre - cam, N) / dot(p - cam, N));  // onto the plane through centre
    float u = dot(q - centre, X), v = dot(q - centre, Y);
    u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, v); v1 = std::max(v1, v);
  }
  V3 c2 = centre + X * ((u0 + u1) * 0.5f) + Y * ((v0 + v1) * 0.5f);
  float span = std::max(u1 - u0, v1 - v0) * (noHand ? 1.5f : 1.08f);  // smaller by itself, clear of the words under it
  GhostRenderer::Plane pl{c2, X, Y, N, span};
  V3 eyes[1] = {cam};

  // Drawn at three times the size and averaged down, so the edges come out smooth.
  const int kSS = 3, R = S * kSS;
  GhostRenderer rc(R, R), rd(moved ? R : 1, moved ? R : 1), rh(R, R);
  V3 light = norm(N * 0.60f + up * 0.70f + X * (sx * 0.30f));
  rc.clear();
  rc.drawMesh(controller, G0, pl, eyes, 1, 1.0f, false, &light);
  rh.clear();
  rh.drawMesh(hand, H, pl, eyes, 1, 1.0f, false, &light);
  if (moved) { rd.clear(); rd.drawMesh(hand, D, pl, eyes, 1, 1.0f, false, &light); }

  cairo_surface_t* img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, S, S);
  uint8_t* d = cairo_image_surface_get_data(img);
  int stride = cairo_image_surface_get_stride(img);
  for (int yy = 0; yy < S; ++yy)
    for (int xx = 0; xx < S; ++xx) {
      float sum[4] = {0, 0, 0, 0};
      for (int sy = 0; sy < kSS; ++sy)
        for (int sxx = 0; sxx < kSS; ++sxx) {
          size_t k = size_t(yy * kSS + sy) * 2 * R + (xx * kSS + sxx);
          // Up to three surfaces meet here. Nearest first: the controller is solid, your hand almost
          // solid, and the game's hand a faint grey behind it.
          struct Layer { float z, a, c[3]; } lay[3];
          int n = 0;
          if (rc.zbuf[k] > 0) { float i = rc.rgba[k * 4] / 255.f; lay[n++] = {rc.zbuf[k], 1.f, {0.74f * i, 0.74f * i, 0.72f * i}}; }
          if (rh.zbuf[k] > 0) {
            float i = rh.rgba[k * 4] / 255.f, v = 0.18f + 0.95f * i;
            lay[n++] = {rh.zbuf[k], 0.97f, {std::min(1.f, float(r) * v), std::min(1.f, float(g) * v), std::min(1.f, float(b) * v)}};
          }
          if (moved && rd.zbuf[k] > 0) { float i = rd.rgba[k * 4] / 255.f; lay[n++] = {rd.zbuf[k], 0.42f, {0.70f * i, 0.70f * i, 0.68f * i}}; }
          std::sort(lay, lay + n, [](const Layer& p, const Layer& q) { return p.z > q.z; });
          float pm[4] = {0, 0, 0, 0};  // premultiplied, built front to back
          for (int l = 0; l < n; ++l) {
            float t = (1 - pm[3]) * lay[l].a;
            for (int ch = 0; ch < 3; ++ch) pm[ch] += t * lay[l].c[ch];
            pm[3] += t;
          }
          for (int ch = 0; ch < 4; ++ch) sum[ch] += pm[ch];
        }
      const float kN = float(kSS * kSS);
      uint8_t* o = d + yy * stride + xx * 4;
      o[0] = uint8_t(std::min(1.f, sum[2] / kN) * 255); o[1] = uint8_t(std::min(1.f, sum[1] / kN) * 255);
      o[2] = uint8_t(std::min(1.f, sum[0] / kN) * 255); o[3] = uint8_t(std::min(1.f, sum[3] / kN) * 255);
    }
  cairo_surface_mark_dirty(img);
  if (noHand) {
    cairo_t* ic = cairo_create(img);
    text(ic, S / 2.0, S - 14, 15, "Looking for SteamVR's hand model", false, DIM, 1, 1, S - 16);
    cairo_destroy(ic);
  }
  cairo_t* c = cv.c;
  cairo_save(c);
  cairo_rectangle(c, x, y, size, size);
  cairo_clip(c);
  set(c, INK); cairo_paint(c);  // only its own square: what's been drawn round it is still there, and still checked (fitcheck.h)
  cairo_set_source_surface(c, img, x, y);
  cairo_paint(c);
  cairo_restore(c);
  if (ce.img) cairo_surface_destroy(ce.img);
  ce.img = img; ce.key = kb;
}

// ---------------------------------------------------------------- dashboard
// The top of both pages: the mark and name, which page this is, what's running and how it's connected, and Close.
static UpdateNote g_update;
void setUpdateNote(const UpdateNote& n) { g_update = n; }
std::string updateNoteKey() { return "u" + std::to_string(int(g_update.kind)) + g_update.version; }

// A newer version, on the line along the bottom of every page, with an Update button: my pick of two drafts, 14 November.
// It takes the place of a page's plain help words only. What you just did, warnings and choices still come first.
static bool updateLine(cairo_t* c, std::vector<Button>& btn, double L, double R, double baseY) {
  std::string words;
  switch (g_update.kind) {
    case UpdateNote::Ready: words = "UTMTFTM " + g_update.version + " is ready to install."; break;
    case UpdateNote::Needed: words = "UTMTFTM " + g_update.version + " is out, and this version may not work properly any more."; break;
    case UpdateNote::Busy: words = "Fetching UTMTFTM " + g_update.version + "..."; break;
    case UpdateNote::Installed: words = "UTMTFTM " + g_update.version + " is installed. Restart SteamVR to start using it."; break;
    default: return false;
  }
  const bool warn = g_update.kind == UpdateNote::Needed;
  const bool canTap = g_update.kind == UpdateNote::Ready || warn;
  lamp(c, L, baseY - 14, 14, warn ? ALERT : g_update.kind == UpdateNote::Installed ? LIVE : SIGNAL);
  text(c, L + 28, baseY, 20, words, true, PAPER, 1, 0, R - L - 28 - (canTap ? 190 : 0));
  if (canTap) button(c, btn, R - 170, baseY - 30, 170, 42, "update_open", "Update", warn ? Danger : Primary);
  return true;
}

// A small outlined word beside a title: "Beta" (the Windows version) or "Alpha" (lying down). x, y is its top left.
static void wordTag(cairo_t* c, double x, double y, double w, const char* word) {
  frame(c, x, y, w, 26, SIGNAL_TEXT, 1, 2);
  caps(c, x + w / 2 - 2, y + 19, 15, word, SIGNAL_TEXT, 1, 1, 2.0);
}

static void pageHeader(cairo_t* c, std::vector<Button>& btn, int width, const std::string& game, LiveState live, DashPage page) {
  const double L = 44, R = width - 44;
  markTile(c, L, 20, 80, 64);
  const double titleW = caps(c, L + 94, 58, 42, "UTMTFTM", PAPER, 1, 0, 3.5);
  // The version, in a quiet box after the name. On Windows it sits over the Beta tag. Both stay clear of the tabs (x 456).
  const double tagX = L + 94 + titleW + 16, tagW = 84;
  const double verY = g_betaTag ? 11 : 30;
  frame(c, tagX, verY, tagW, 26, PAPER, 0.45, 2);
  text(c, tagX + tagW / 2, verY + 18.5, 15, "v" + g_versionTag, false, DIM, 1, 1, tagW - 26);
  if (g_betaTag) wordTag(c, tagX, 40, tagW, "Beta");
  label(c, L + 95, 82, 15, "Use the medium to fix the medium");
  // Lying down got a tab of its own (29 November), so they're a little narrower than the four were.
  const int nTabs = 5;
  const double tabX = 456, tabY = 28, tabH = 42, tabW = 96, tabD = tabH * kLean;
  const struct { DashPage p; const char* id; const char* name; } tabs[5] = {
      {DashPage::Hands, "page_hands", "Hands"}, {DashPage::Bindings, "page_bindings", "Bindings"}, {DashPage::Combos, "page_combos", "Combos"},
      {DashPage::Decaf, "page_decaf", "Decaf"}, {DashPage::Lie, "page_lie", "Lie down"}};
  // One size for every tab's name, the biggest that lets the longest fit.
  double tabText = 16;
  for (const auto& t : tabs)
    while (tabText > 12 && capsW(c, t.name, tabText, 0) > tabW - tabD * 1.3 - 26) tabText -= 0.5;
  for (int i = 0; i < nTabs; ++i) {
    const double x = tabX + i * (tabW - tabD + 3);
    // Macros are part of Combos, and stick drift is part of Decaf.
    const bool on = tabs[i].p == page || (page == DashPage::Recorded && tabs[i].p == DashPage::Combos) || (page == DashPage::Drift && tabs[i].p == DashPage::Decaf);
    if (on) slab(c, x, tabY, tabW, tabH, PAPER);
    else frame(c, x, tabY, tabW, tabH, PAPER, 0.45, 2);
    fxOver(c, x, tabY, tabW, tabH, tabs[i].id, true, on);
    caps(c, x + tabW / 2, tabY + 21 + tabText * 0.36, tabText, tabs[i].name, on ? INK : PAPER, 1, 1, 0);
    btn.push_back({i == 0 ? x : x + tabD / 2, tabY, tabW - tabD / 2, tabH, tabs[i].id});
  }
  // Settings: a gear beside Close.
  // Close opens a page that asks (drawQuit). Nothing up here changes size, so nothing can be pushed onto anything else.
  const double closeW = 110, gx = R - closeW - 12 - 50;
  button(c, btn, gx, 26, 50, 44, "settings_open", "", page == DashPage::Settings ? Solid : Outline);
  gearMark(c, gx + 25, 48, 12, page == DashPage::Settings ? INK : PAPER);
  button(c, btn, R - closeW, 26, closeW, 44, "close", "Close", page == DashPage::Quit ? Solid : Outline);
  // The game, and whether changes reach it, on one line under the tabs, right-aligned (5 December): with a gear up there,
  // the old place beside Close had room for about four letters. Here the whole name usually fits.
  const double lineY = 92;  // about 10 px under the buttons, 4 above the rule
  double nameRight = R;
  if (live == LiveState::Live || live == LiveState::NextLaunch) {
    const bool on = live == LiveState::Live;
    const double w = caps(c, R, lineY, 14, on ? "Live in game" : "Applies next launch", PAPER, 1, 2, 1.4);
    lamp(c, R - w - 20, lineY - 10, 11, on ? LIVE : SIGNAL);
    nameRight = R - w - 36;
  }
  const double nameW = nameRight - tabX;
  if (!game.empty()) {
    const double size = 15;
    auto chars = utf8Chars(game);
    std::string cut = game;
    for (size_t n = chars.size(); n > 1 && textW(c, cut, size, false) > nameW; --n) {
      cut.clear();
      for (size_t i = 0; i + 1 < n; ++i) cut += chars[i];
      while (!cut.empty() && cut.back() == ' ') cut.pop_back();
      cut += "...";
    }
    text(c, nameRight, lineY, size, cut, false, PAPER, 1, 2);
  } else {
    text(c, nameRight, lineY, 15, "No game running", false, DIM, 1, 2, nameW);
  }
  hline(c, L, R, 100, PAPER, 0.9, 2);
}

std::string dashKey(const DashModel& m) {
  std::string k = m.game + "|" + std::to_string((int)m.live) + "|" + std::to_string(m.saveForGame) +
                  std::to_string(m.gameHasCustom) + std::to_string(m.needsMatch) + std::to_string(m.armed) +
                  "|" + std::to_string(m.maxCm) + "|" + m.status + std::to_string(m.statusWarn);
  char b[96];
  for (int h = 0; h < 2; ++h) {
    const HandCard& cd = m.cards[h];
    for (int i = 0; i < 3; ++i) {
      snprintf(b, sizeof b, "|%.4f,%.2f", cd.applied.pos[i], cd.applied.rot[i]); k += b;
      snprintf(b, sizeof b, "|%.4f,%.2f", m.ghostBase[h].pos[i], m.ghostBase[h].rot[i]); k += b;
    }
    k += "|" + std::to_string((int)cd.badge) + std::to_string(cd.ghostMatched);
  }
  k += "|fx:" + m.hover + "," + m.down + "|" + std::to_string(m.statusGood) + std::to_string(m.fine) + std::to_string(m.fineBig) + m.hint + "|hands" + std::to_string(gripHandRev());
  return k;
}

// The one-choice-of-several control: the chosen one solid, the others outlined.
struct Segment { std::string id, text; bool on, enabled; };
static void segments(cairo_t* c, std::vector<Button>& out, double x, double y, double w, double h, const std::vector<Segment>& list, double textSize = 19) {
  const double d = h * kLean, gap = 3;
  const double each = (w + d * (list.size() - 1) - gap * (list.size() - 1)) / list.size();
  for (size_t i = 0; i < list.size(); ++i) {
    const Segment& s = list[i];
    const double bx = x + i * (each - d + gap);
    if (s.on) slab(c, bx, y, each, h, PAPER);
    else frame(c, bx, y, each, h, s.enabled ? PAPER : FAINT, s.enabled ? 0.45 : 0.5, 2);
    fxOver(c, bx, y, each, h, s.id, s.enabled, s.on);
    caps(c, bx + each / 2, y + h / 2 + textSize * 0.36, textSize, s.text, s.on ? INK : s.enabled ? PAPER : FAINT, 1, 1, 1.4, each - d * 1.3 - 22);
    const double hitX = i == 0 ? bx : bx + d / 2;
    out.push_back({hitX, y, each - d / 2, h, s.id, s.enabled});
  }
}

bool parseNudge(const std::string& id, int& hand, int& axis, int& dir) {
  if (id.size() != 11 || id.rfind("nudge_", 0) != 0 || id[7] != '_' || id[9] != '_') return false;
  hand = id[6] - '0';
  axis = id[8] - '0';
  dir = id[10] == 'p' ? 1 : -1;
  return (hand == 0 || hand == 1) && axis >= 0 && axis <= 5 && (id[10] == 'p' || id[10] == 'm');
}

std::string nudgeHint(const std::string& id, bool big) {
  int hand = 0, axis = 0, dir = 0;
  if (!parseNudge(id, hand, axis, dir)) return "";
  const std::string who = hand ? "the right hand " : "the left hand ", far = big ? "1 cm " : "1 mm ", turn = big ? "5\xC2\xB0 " : "1\xC2\xB0 ";
  switch (axis) {
    case 0: return "Moves " + who + far + (dir > 0 ? "forward." : "back.");
    case 1: return "Moves " + who + far + (dir > 0 ? "up." : "down.");
    case 2: return "Moves " + who + far + (dir > 0 ? "to the right." : "to the left.");
    case 3: return "Tips " + who + turn + (dir > 0 ? "up." : "down.");
    case 4: return "Turns " + who + turn + (dir > 0 ? "to the right." : "to the left.");
    default: return "Rolls " + who + turn + (dir > 0 ? "clockwise." : "anticlockwise.");
  }
}

// What's on a fine adjust arrow. Filled in the colour it's drawn with.
enum class Glyph { Up, Down, Left, Right, Clockwise, Anticlockwise };
static void glyph(cairo_t* c, double cx, double cy, double s, Glyph g, RGB k) {
  set(c, k);
  auto tri = [&](double x0, double y0, double x1, double y1, double x2, double y2) {
    cairo_move_to(c, x0, y0); cairo_line_to(c, x1, y1); cairo_line_to(c, x2, y2); cairo_close_path(c); cairo_fill(c);
  };
  switch (g) {
    case Glyph::Up: tri(cx - s, cy + s * 0.7, cx + s, cy + s * 0.7, cx, cy - s * 0.8); break;
    case Glyph::Down: tri(cx - s, cy - s * 0.7, cx + s, cy - s * 0.7, cx, cy + s * 0.8); break;
    case Glyph::Left: tri(cx + s * 0.7, cy - s, cx + s * 0.7, cy + s, cx - s * 0.8, cy); break;
    case Glyph::Right: tri(cx - s * 0.7, cy - s, cx - s * 0.7, cy + s, cx + s * 0.8, cy); break;
    case Glyph::Clockwise:
    case Glyph::Anticlockwise: {
      // A ring, open at the bottom, with the arrowhead where it ends.
      const bool cw = g == Glyph::Clockwise;
      const double pi = 3.14159265, r = s * 0.9, end = cw ? pi * 0.15 : pi * 0.85;
      cairo_set_line_width(c, s * 0.42);
      cairo_set_line_cap(c, CAIRO_LINE_CAP_BUTT);
      cairo_new_sub_path(c);
      if (cw) cairo_arc(c, cx, cy, r, -pi * 1.15, end);
      else cairo_arc_negative(c, cx, cy, r, pi * 0.15, end);
      cairo_stroke(c);
      const double ax = cx + r * std::cos(end), ay = cy + r * std::sin(end), a = s * 0.6, sign = cw ? -1 : 1;
      tri(ax - a, ay - s * 0.05, ax + a, ay - s * 0.05, ax + sign * s * 0.25, ay + a);
      break;
    }
  }
}

void drawDashboard(Canvas& cv, const DashModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44, mid = cv.w / 2.0;

  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Hands);

  // the next thing to do. Waiting on the dashboard beats everything else, live games explain the bubble,
  // and only a running game that can't move live offers the ghost match.
  const double headY = 138, subY = 164;
  if (m.armed) {
    slab(c, L, 108, R - L, 60, SIGNAL);
    text(c, L + 28, 134, 25, "Close the dashboard", true, ON_SIGNAL);
    text(c, L + 22, 158, 18, "Grabbing starts once it is shut.", false, ON_SIGNAL, 1, 0, R - L - 220);
    button(c, btn, R - 158, 116, 134, 44, "cancel_armed", "Cancel", OnSignal);
  } else if (m.fine) {
    text(c, L, headY, 27, m.live == LiveState::NoGame ? "Fine adjust: all-games default" : "Fine adjust", true, PAPER);
    text(c, L, subY, 18, m.live == LiveState::Live ? "Each tap nudges the offset. The hand not used to point moves in the game as you tap."
                         : m.live == LiveState::NoGame ? "Each tap nudges the offset. Start a game to see the hands move."
                                                       : "Each tap nudges the offset. This game applies new offsets at its next launch.", false, DIM, 1, 0, R - L);
  } else if (m.live == LiveState::Live) {
    text(c, L, headY, 27, "Grab the in-game hand and move it", true, PAPER);
    text(c, L, subY, 18, "The bubble marks the maximum offset (" + std::to_string(m.maxCm) + " cm). Released outside it, the hand is pulled back.", false, DIM, 1, 0, R - L);
  } else if (m.live == LiveState::NoGame) {
    text(c, L, headY, 27, "Set the all-games default", true, PAPER);
    text(c, L, subY, 18, "Or start a game to see the hands move live as you place them.", false, DIM, 1, 0, R - L);
  } else if (m.needsMatch) {
    text(c, L, headY, 27, "Align the preview hand to the in-game hands", true, PAPER);
    text(c, L, subY, 18, "This game can't apply offsets live, so a preview hand stands in. Align it once.", false, DIM, 1, 0, R - L - 240);
    button(c, btn, R - 210, 118, 210, 46, "match", "Match ghost", Solid);
  } else {
    text(c, L, headY, 27, "Preview hand aligned to the in-game hands", true, PAPER);
    text(c, L, subY, 18, "It stands in for the hands in games that can't apply offsets live.", false, DIM, 1, 0, R - L - 260);
    button(c, btn, R - 230, 118, 230, 46, "match", "Re-align preview", Outline);
  }

  // the two hands, side by side, each under its own leaning name plate
  const char* title[2] = {"Left hand", "Right hand"};
  const double cw = mid - 12 - L;
  for (int h = 0; h < 2; ++h) {
    const HandCard& cd = m.cards[h];
    double x = h ? mid + 12 : L;
    slab(c, x, 178, cw, 40, RAISED);
    caps(c, x + 20, 207, 24, title[h], PAPER, 1, 0, 2);
    if (cd.badge == Badge::GameCustom) label(c, x + cw - 18, 205, 15, "This game", DIM, 2);
    else if (cd.badge == Badge::GlobalDefault) label(c, x + cw - 18, 205, 15, "All-games default", DIM, 2);
    else if (cd.badge == Badge::AllGamesDefault) label(c, x + cw - 18, 205, 15, "All games", DIM, 2);

    const double ps = 256, py = 224;
    drawHandPreview(cv, x - 4, py, ps, h == 0, cd.applied, m.ghostBase[h], SIGNAL.r, SIGNAL.g, SIGNAL.b);

    // the readout, ruled like a spec sheet. Always all six, so the eye knows where each number lives.
    const Offset& o = cd.applied;
    // Each reads positive the way its name says. Yaw and roll are stored the other way round.
    const char* lab[6] = {"Forward", "Up", "Right", "Pitch", "Yaw", "Roll"};
    double val[6] = {-o.pos[2] * 100, o.pos[1] * 100, o.pos[0] * 100, o.rot[0], -o.rot[1], -o.rot[2]};
    const Glyph less[6] = {Glyph::Down, Glyph::Down, Glyph::Left, Glyph::Down, Glyph::Left, Glyph::Anticlockwise};
    const Glyph more[6] = {Glyph::Up, Glyph::Up, Glyph::Right, Glyph::Up, Glyph::Right, Glyph::Clockwise};
    const double tx0 = x + 268, tx1 = x + cw, rowH = 41, top = 228, arrowW = 44, arrowH = 34;
    for (int i = 0; i < 6; ++i) {
      double ry = top + i * rowH, base = ry + 29;
      bool cm = i < 3, none = std::fabs(val[i]) < (cm ? 0.05 : 0.5);
      label(c, tx0, base, 16, lab[i]);
      // With the arrows out, the number sits between them, and ends where the arrow on the right starts.
      double end = tx1;
      if (m.fine) {
        end = tx1 - arrowW - 10;
        const double ay = ry + (rowH - arrowH) / 2 + 1;
        for (int side = 0; side < 2; ++side) {
          const std::string id = std::string("nudge_") + (h ? "1_" : "0_") + std::to_string(i) + (side ? "_p" : "_m");
          const double ax = side ? tx1 - arrowW : tx1 - 2 * arrowW - 96;
          frame(c, ax, ay, arrowW, arrowH, PAPER, 0.7, 2);
          fxOver(c, ax, ay, arrowW, arrowH, id);
          glyph(c, ax + arrowW / 2, ay + arrowH / 2, 7.5, side ? more[i] : less[i], PAPER);
          btn.push_back({ax, ay, arrowW, arrowH, id});
        }
      }
      const char* unit = cm ? "cm" : "\xC2\xB0";
      double uw = cm ? capsW(c, "CM", 14, 1, Body) : 12;
      if (cm) caps(c, end, base, 14, "cm", none ? FAINT : DIM, 1, 2, 1, 0, Body);
      else text(c, end, base, 25, unit, true, none ? FAINT : PAPER, 1, 2);
      std::string v = none ? (cm ? "0.0" : "0") : fmt(cm ? "%+.1f" : "%+.0f", val[i]);
      size_t minus = v.find('-');
      if (minus != std::string::npos) v.replace(minus, 1, "\xE2\x80\x93");  // an en dash: this font has no true minus sign
      // Between the arrows there's room for "+9.9" at full size. "+29.9", near the 30 cm limit, is drawn a little smaller.
      const double ve = end - uw - (cm ? 6 : 1);
      text(c, ve, base, 25, v, true, none ? FAINT : PAPER, 1, 2, m.fine ? ve - (tx1 - arrowW - 96) - 10 : 0);
      if (i < 5) hline(c, tx0, tx1, ry + rowH, i == 2 ? DIM : LINE, 0.8);
    }
    double bty = 490, bth = 54, rw = 150;
    button(c, btn, x, bty, cw - rw - 10, bth, h ? "place_right" : "place_left", "Move", Primary);
    button(c, btn, x + cw - rw, bty, rw, bth, h ? "reset_right" : "reset_left", "Reset", Outline, !o.zero());
  }
  hline(c, L, R, 558);

  // actions for both hands, and where they're saved
  double ay = 572, ah = 54, sx = mid + 12;
  if (m.fine) {
    const double stepW = label(c, L, ay + 34, 16, "Step");
    const double segL = L + stepW + 16;
    segments(c, btn, segL, ay, L + cw - 150 - segL, ah, {{"fine_small", "1 mm, 1\xC2\xB0", !m.fineBig, true}, {"fine_big", "1 cm, 5\xC2\xB0", m.fineBig, true}});
    button(c, btn, L + cw - 140, ay, 140, ah, "fine_toggle", "Done", Solid);
  } else {
    button(c, btn, L, ay, cw - 190, ah, "place_both", "Move both hands", Outline);
    button(c, btn, L + cw - 180, ay, 180, ah, "fine_toggle", "Fine adjust", Outline);
  }
  double saveW = label(c, sx, ay + 34, 16, "Save for");
  double segX = sx + saveW + 18, segD = ah * kLean, segGap = 3, segW = (R - segX + segD - segGap) / 2;
  for (int i = 0; i < 2; ++i) {
    bool on = (i == 0) == m.saveForGame, enabled = i == 1 || !m.game.empty();
    double bx = segX + i * (segW - segD + segGap);
    std::string id = i == 0 ? "scope_game" : "scope_global";
    if (on) slab(c, bx, ay, segW, ah, PAPER);
    else frame(c, bx, ay, segW, ah, enabled ? PAPER : FAINT, enabled ? 0.45 : 0.5, 2);
    fxOver(c, bx, ay, segW, ah, id, enabled, on);
    caps(c, bx + segW / 2, ay + ah / 2 + 8, 21, i == 0 ? "This game" : "All games", on ? INK : enabled ? PAPER : FAINT, 1, 1, 1.4, segW - 30);
    double hitX = i == 0 ? bx : bx + segD / 2;
    btn.push_back({hitX, ay, segW - segD / 2, ah, id, enabled});
  }

  // how far a hand may go, as stops on a steel rule, its ticks leaning with everything else
  double fy = 640, fh = 44;
  double maxW = label(c, L, fy + 29, 16, "Max distance");
  const int lims[4] = {10, 15, 20, 30};
  const double rx = L + maxW + 16, rd = fh * kLean, rw = std::min(92.0, (L + cw - rx - rd) / 4);
  hline(c, rx, rx + 4 * rw, fy + fh - 1, PAPER, 0.45);
  cairo_set_line_width(c, 1);
  set(c, PAPER, 0.45);
  for (int t = 0; t <= 20; ++t) {
    double tx = rx + t * rw / 5, th = t % 5 == 0 ? 12 : 6;
    cairo_move_to(c, tx, fy + fh - 1);
    cairo_line_to(c, tx + th * kLean, fy + fh - 1 - th);
  }
  cairo_stroke(c);
  for (int i = 0; i < 4; ++i) {
    double bx = rx + i * rw;
    bool on = m.maxCm == lims[i];
    std::string id = "lim_" + std::to_string(lims[i]);
    if (on) slab(c, bx, fy, rw + rd, fh, PAPER);
    fxOver(c, bx, fy, rw + rd, fh, id, true, on);
    caps(c, bx + (rw + rd) / 2, fy + 28, 18, std::to_string(lims[i]) + " cm", on ? INK : PAPER, 1, 1, 1);
    btn.push_back({bx + rd / 2, fy, rw, fh, id});
  }
  if (m.gameHasCustom) button(c, btn, sx, fy, R - sx, fh, "use_global", "Use the all-games default", Outline);

  // one line of status along the bottom edge
  hline(c, L, R, 700);
  const double baseY = 734;
  std::string st = m.status;
  if (!st.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, st, true, PAPER, 1, 0, R - L - 28);
  } else if (!m.hint.empty()) {
    text(c, L, baseY, 19, m.hint, false, PAPER, 1, 0, R - L);
  } else if (updateLine(c, btn, L, R, baseY)) {
  } else {
    if (m.armed || m.live == LiveState::NoGame || m.fine) {}  // the line above the hands already says it
    else if (m.live == LiveState::Live) st = "Changes apply live.";
    else st = "This game applies new offsets at its next launch.";
    if (!st.empty()) text(c, L, baseY, 19, st, false, DIM, 1, 0, R - L);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- Decaffeinate page
// The Decaf tab's two pages, steady hands and steady sticks, and the switch between them, top right.
static void steadySwitch(cairo_t* c, std::vector<Button>& btn, double R, bool sticks) {
  const double sw = label(c, R - 312, 136, 16, "Steady");
  segments(c, btn, R - 312 + sw + 14, 110, 312 - sw - 14, 38, {{"decaf_part_hands", "Hands", !sticks, true}, {"decaf_part_sticks", "Sticks", sticks, true}}, 16);
}

const char* decafName(int level) {
  static const char* const names[kDecafSteps] = {"Off", "Tuned", "Strong", "Maximum"};
  return level >= 0 && level < kDecafSteps ? names[level] : "Off";
}

std::string decafKey(const DecafModel& m) {
  char b[160];
  std::string k = m.game + "|" + std::to_string((int)m.live) + "|" + std::to_string(m.level) + std::to_string(m.saveForGame) + std::to_string(m.gameHasOwn) +
                  std::to_string(m.ready) + "|" + m.status + std::to_string(m.statusWarn) + std::to_string(m.statusGood);
  for (const DecafHand& h : m.hands) {
    // To the hundredth of a degree: the meter moves, but not so finely it redraws on every pass.
    snprintf(b, sizeof b, "|%d,%.2f,%.2f", h.measured, h.raw, h.out);
    k += b;
  }
  return k + "|p" + std::to_string(m.pointHand) + "|s" + std::to_string(m.strength) + "|" + m.weightNote + std::to_string(m.weightMaybe) + "|fx:" + m.hover + "," + m.down;
}

void drawDecaf(Canvas& cv, const DecafModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44, mid = cv.w / 2.0;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Decaf);

  text(c, L, 138, 27, "Hand smoothing", true, PAPER, 1, 0, m.sticksSwitch ? R - 330 - L : 0);
  if (m.sticksSwitch) steadySwitch(c, btn, R, false);
  text(c, L, 164, 18, "One Euro filter: firm while the hand is still, loose as it moves. For aiming down sights.", false, DIM, 1, 0, m.sticksSwitch ? R - 330 - L : R - L);

  // The four steps, as tiles: what each feels like, and what it measured on a test hand (tests/test_decaf.cpp).
  struct Step { const char* line1; const char* line2; const char* measured; };
  const Step steps[kDecafSteps] = {
      {"No smoothing.", "Hands exactly as tracked.", ""},
      {"Light smoothing.", "Not noticeable in normal play.", "5x less shake, 24 ms lag"},
      {"Moderate smoothing.", "Slow moves lag slightly.", "10x less shake, 49 ms lag"},
      {"Maximum smoothing.", "Slow moves lag noticeably.", "18x less shake, 80 ms lag"},
  };
  const double ty = 188, th = 138, td = th * kLean, gap = 4;
  const double tw = (R - L + td * (kDecafSteps - 1) - gap * (kDecafSteps - 1)) / kDecafSteps;
  for (int i = 0; i < kDecafSteps; ++i) {
    const double x = L + i * (tw - td + gap);
    const bool on = m.level == i;
    const std::string id = "decaf_" + std::to_string(i);
    if (on) slab(c, x, ty, tw, th, PAPER);
    else frame(c, x, ty, tw, th, PAPER, 0.45, 2);
    fxOver(c, x, ty, tw, th, id, true, on);
    const RGB ink = on ? INK : PAPER, soft = on ? INK : DIM;
    // Text sits inside the lean: each line starts further right the higher it is.
    auto lx = [&](double y) { return x + 24 + (ty + th - y) * kLean; };
    caps(c, lx(ty + 40), ty + 40, 26, decafName(i), ink, 1, 0, 2);
    text(c, lx(ty + 72), ty + 72, 17, steps[i].line1, false, ink, 1, 0, tw - 40 - td);
    text(c, lx(ty + 94), ty + 94, 17, steps[i].line2, false, ink, 1, 0, tw - 40 - td);
    if (steps[i].measured[0]) text(c, lx(ty + 120), ty + 120, 14, steps[i].measured, false, soft, on ? 0.75 : 1, 0, tw - 40 - td);
    btn.push_back({i == 0 ? x : x + td / 2, ty, tw - td / 2, th, id});
  }

  // How much each hand shakes while held still, as tracked and after, live from the driver.
  const char* title[2] = {"Left hand", "Right hand"};
  const double cw = mid - 12 - L, py = 342;
  for (int h = 0; h < 2; ++h) {
    const double x = h ? mid + 12 : L;
    const DecafHand& d = m.hands[h];
    slab(c, x, py, cw, 40, RAISED);
    caps(c, x + 20, py + 29, 24, title[h], PAPER, 1, 0, 2);
    label(c, x + cw - 18, py + 27, 15, "Shake while still", DIM, 2);
    const double barL = x + 190, barR = x + cw - 92, barH = 26;
    const double scale = std::max(0.2f, std::max(d.raw, d.out) * 1.15f);
    auto bar = [&](double y, const char* name, float v, RGB k, bool show) {
      label(c, x, y + 20, 16, name);
      hline(c, barL, barR, y + barH, LINE, 1);
      if (show) {
        const double w = std::max(barH * kLean + 2, (barR - barL) * std::min(1.0, v / scale));
        slab(c, barL, y, w, barH, k);
        text(c, x + cw - 4, y + 22, 24, fmt("%.2f", v) + "\xC2\xB0", true, PAPER, 1, 2);
      } else {
        text(c, x + cw - 4, y + 22, 24, "\xE2\x80\x93", true, FAINT, 1, 2);
      }
    };
    const bool on = m.level > 0;
    // The hand pointing at this page is left as tracked, so the laser stays sharp. MMeNDtal, 0.6.0: that read as only the
    // left hand being steadied, so its panel says so.
    const bool pointing = m.pointHand == h && m.live != LiveState::NoGame && m.ready;
    bar(py + 62, "As tracked", d.raw, DIM, d.measured);
    bar(py + 106, "Decaffeinated", on && !pointing ? d.out : d.raw, on && !pointing ? SIGNAL : FAINT, d.measured);
    std::string verdict;
    RGB vk = DIM;
    if (!m.ready) verdict = "Restart SteamVR to load the new driver";
    else if (m.live == LiveState::NoGame) verdict = "Start a game to measure it";
    else if (pointing && on) { verdict = "Not smoothed while pointing at the dashboard"; vk = PAPER; }
    else if (!d.measured) verdict = "Hold this hand still to measure it";
    else if (!on) verdict = "Pick a step to turn smoothing on";
    else if (d.out > 0.0005f) { verdict = fmt("%.0fx less shake", d.raw / d.out); vk = PAPER; }
    else { verdict = "Steady"; vk = PAPER; }
    text(c, x, py + 182, 22, verdict, vk.r == PAPER.r, vk, 1, 0, cw);
    if (pointing && on) text(c, x, py + 208, 17, "Keeps the laser pointer unsmoothed. Point with the other hand to see the effect.", false, DIM, 1, 0, cw);
  }
  hline(c, L, R, 558);

  // Where it's saved, the same as the Hands tab.
  const double ay = 572, ah = 54, sx = mid + 12;
  if (m.gameHasOwn) button(c, btn, L, ay, cw, ah, "decaf_use_global", "Use the all-games step", Outline);
  else text(c, L, ay + 34, 17, m.game.empty() ? "Applies to every game unless one has its own." : "This game uses the all-games step.", false, DIM, 1, 0, cw);
  const double saveW = label(c, sx, ay + 34, 16, "Save for");
  segments(c, btn, sx + saveW + 18, ay, R - (sx + saveW + 18), ah,
           {{"scope_game", "This game", m.saveForGame && !m.game.empty(), !m.game.empty()}, {"scope_global", "All games", !m.saveForGame || m.game.empty(), true}}, 21);

  if (m.level > 0) {
    // How much of the step: a slider, tapped or dragged with the laser (MMeNDtal's fine tune idea).
    // The bar goes from 25% to 150%, with 100%, the step as tested, marked.
    const double fy = 632, fh = 56, ty = fy + 22;
    label(c, L, fy + 29, 16, "Strength");
    text(c, L + 104, fy + 31, 26, std::to_string(m.strength) + "%", true, PAPER);
    const double x0 = L + 220, x1 = R - 24;
    const auto at = [&](int pct) { return x0 + (x1 - x0) * double(pct - kDecafMinPct) / double(kDecafMaxPct - kDecafMinPct); };
    const int pct = std::max(kDecafMinPct, std::min(kDecafMaxPct, m.strength));
    const bool dragging = m.down == "decaf_strength";
    hline(c, x0, x1, ty, LINE, 1, 6);
    hline(c, x0, at(pct), ty, SIGNAL, 1, 6);
    for (int t = kDecafMinPct; t <= kDecafMaxPct; t += 25) {
      set(c, t == 100 ? PAPER : DIM, t == 100 ? 1 : 0.7);
      cairo_set_line_width(c, t == 100 ? 2.5 : 1.5);
      cairo_move_to(c, at(t), ty + 8);
      cairo_line_to(c, at(t) - 10 * kLean, ty + 18);
      cairo_stroke(c);
    }
    label(c, x0, fy + 52, 14, "Lighter", DIM);
    label(c, at(100), fy + 52, 14, "As tested", PAPER, 1);
    label(c, x1, fy + 52, 14, "Stronger", DIM, 2);
    // The handle leans like everything else, and turns yellow under the laser or while it's held.
    const double kw = 20, kh = 38;
    const bool lit = dragging || m.hover == "decaf_strength";
    slab(c, at(pct) - kw / 2, ty - kh / 2, kw, kh, lit ? SIGNAL : PAPER);
    btn.push_back({x0 - 14, fy, x1 - x0 + 28, fh, "decaf_strength"});
  } else {
    text(c, L, 664, 17, "Some games apply their own smoothing. Two filters stacked add latency, so try one at a time.",
         false, DIM, 1, 0, R - L);
  }

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.status.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, m.status, true, PAPER, 1, 0, R - L - 28);
  } else if (m.ready && updateLine(c, btn, L, R, baseY)) {
  } else if (m.ready && !m.weightNote.empty() && m.level > 0) {
    // A game that weights your hands, or smooths aim, itself: Decaf's lag adds to the game's own (my pick, 14 November).
    lamp(c, L, baseY - 14, 14, m.weightMaybe ? SIGNAL : PAPER);
    text(c, L + 28, baseY, 19, m.weightNote, true, PAPER, 1, 0, R - L - 28);
  } else {
    const char* st = !m.ready ? "The loaded driver is an older version. Restart SteamVR to load the new one."
                     : m.live == LiveState::NoGame ? "Smoothing only applies with a game running, so SteamVR's own pointers are unaffected."
                                                   : "Applies live. No restart.";
    text(c, L, baseY, 19, st, false, m.ready ? DIM : PAPER, 1, 0, R - L);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- stick drift page
std::string driftKey(const DriftModel& m) {
  char b[96];
  std::string k = m.game + "|" + std::to_string((int)m.live) + "|" + std::to_string(m.step) + "," + std::to_string(m.countdown) + std::to_string(m.fixOn) + std::to_string(m.flickMarks) + std::to_string(m.explainJumps) +
                  std::to_string(m.ready) + "|" + m.status + std::to_string(m.statusWarn) + std::to_string(m.statusGood);
  for (const DriftStick& s : m.sticks) {
    // To the hundredth: the dots move, but not so finely the page redraws on every report.
    snprintf(b, sizeof b, "|%d%d%d%d%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f", s.present, s.checked, s.drifts, s.hasTouch, s.touched, s.raw.x, s.raw.y, s.out.x, s.out.y,
             s.rest.x, s.rest.y, s.dead, s.progress);
    k += b;
    k += "|" + std::to_string(s.trail.size()) + "," + std::to_string(s.landed.size()) + "," + std::to_string(s.flickAt.size()) + "," + s.verdict;
    for (float r : s.reach) k += r > 0 ? '1' : '0';
    for (const std::string& l : s.lines) k += "|" + l;
  }
  return k + "|fx:" + m.hover + "," + m.down;
}

// A stick seen from above: the ring is pushed all the way, the cross is the middle. Faint dots are where it's been, the
// hollow ring is where the controller says it is, the yellow dot is what the game gets.
// bigMiddle: drift is a few percent of the stick's travel, too small to see drawn to scale, so the middle is drawn bigger: a
// point is drawn at the square root of how far out it is, so 4% sits a fifth of the way out and a full push still on the ring.
static void stickPlot(cairo_t* c, double cx, double cy, double r, const DriftStick& s, int step, bool fixing, bool bigMiddle, bool flickMarks) {
  const double pi = 3.14159265358979;
  const auto at = [&](DriftDot d, double& x, double& y) {
    double dx = d.x, dy = d.y;
    const double len = std::sqrt(dx * dx + dy * dy);
    if (len > 1) { dx /= len; dy /= len; }
    else if (bigMiddle && len > 1e-6) { const double k = std::sqrt(len) / len; dx *= k; dy *= k; }
    x = cx + dx * r;
    y = cy - dy * r;
  };
  cairo_new_sub_path(c);
  cairo_arc(c, cx, cy, r, 0, 2 * pi);
  set(c, RAISED);
  cairo_fill(c);
  hline(c, cx - r, cx + r, cy, LINE, 1);
  box(c, cx, cy - r, 1, 2 * r, LINE);
  cairo_new_sub_path(c);
  cairo_arc(c, cx, cy, r * (bigMiddle ? std::sqrt(0.5) : 0.5), 0, 2 * pi);  // half way out
  set(c, LINE);
  cairo_set_line_width(c, 1);
  cairo_stroke(c);
  // How far it got round the edge, in 32 slices: each one it's reached is drawn in.
  if (!s.reach.empty()) {
    const size_t n = s.reach.size();
    cairo_set_line_cap(c, CAIRO_LINE_CAP_BUTT);
    for (size_t i = 0; i < n; ++i) {
      const double a0 = 2 * pi * double(i) / n, a1 = 2 * pi * double(i + 1) / n;
      cairo_new_sub_path(c);
      cairo_arc_negative(c, cx, cy, r + 9, -a0, -a1);
      set(c, s.reach[i] > 0 ? SIGNAL : LINE, s.reach[i] > 0 ? 1 : 0.8);
      cairo_set_line_width(c, 8);
      cairo_stroke(c);
    }
  }
  cairo_new_sub_path(c);
  cairo_arc(c, cx, cy, r, 0, 2 * pi);
  set(c, PAPER, 0.55);
  cairo_set_line_width(c, 2);
  cairo_stroke(c);
  for (const DriftDot& d : s.trail) {
    double x, y;
    at(d, x, y);
    cairo_new_sub_path(c);
    cairo_arc(c, x, y, 2.6, 0, 2 * pi);
    set(c, DIM, 0.55);
    cairo_fill(c);
  }
  // What reads as the middle: dashed, round where it rests.
  if (s.dead > 0) {
    for (int i = 0; i <= 64; ++i) {
      const double a = 2 * pi * i / 64;
      double x, y;
      at({float(s.rest.x + s.dead * std::cos(a)), float(s.rest.y + s.dead * std::sin(a))}, x, y);
      if (i == 0) cairo_move_to(c, x, y);
      else cairo_line_to(c, x, y);
    }
    cairo_close_path(c);
    set(c, PAPER, 0.10);
    cairo_fill_preserve(c);
    const double dash[2] = {7, 5};
    cairo_set_dash(c, dash, 2, 0);
    set(c, PAPER, 0.9);
    cairo_set_line_width(c, 2);
    cairo_stroke(c);
    cairo_set_dash(c, nullptr, 0, 0);
  }
  // Where it jumps (draft B): a short stretch of the rim, in the accent, round each spot it jumped from, the way step 2
  // traces the edge. Where the jump went doesn't matter, only where it starts.
  if (flickMarks && s.drifts && (step == 0 || step == 4)) {
    cairo_set_line_cap(c, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_width(c, 8);
    set(c, SIGNAL);
    for (const DriftDot& d : s.flickAt) {
      const double a = std::atan2(d.y, d.x);
      cairo_new_sub_path(c);
      cairo_arc_negative(c, cx, cy, r + 9, -a + 0.12, -a - 0.12);
      cairo_stroke(c);
    }
  }
  for (const DriftDot& d : s.landed) {
    if (step != 3 && !s.drifts) break;  // after the check, only where a drifting stick landed is worth showing
    double x, y;
    at(d, x, y);
    set(c, PAPER);
    cairo_set_line_width(c, 2.2);
    cairo_move_to(c, x - 5, y - 5); cairo_line_to(c, x + 5, y + 5);
    cairo_move_to(c, x - 5, y + 5); cairo_line_to(c, x + 5, y - 5);
    cairo_stroke(c);
  }
  double x, y;
  at(s.raw, x, y);
  cairo_new_sub_path(c);
  cairo_arc(c, x, y, 10, 0, 2 * pi);
  set(c, PAPER);
  cairo_set_line_width(c, 2.5);
  cairo_stroke(c);
  if (fixing || step == 4) {
    at(s.out, x, y);
    cairo_new_sub_path(c);
    cairo_arc(c, x, y, 7, 0, 2 * pi);
    set(c, SIGNAL);
    cairo_fill(c);
  }
}

void drawDrift(Canvas& cv, const DriftModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44, mid = cv.w / 2.0;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Drift);

  const bool walking = m.step >= 1 && m.step <= 3;
  const bool any = m.sticks[0].checked || m.sticks[1].checked;
  std::string title, sub, step;
  switch (m.step) {
    case 1: title = "Rest point"; sub = "Release both sticks and keep the controllers still."; step = "Step 1 of 3"; break;
    case 2: title = "Full range"; sub = "Push each stick to its edge and rotate slowly through a full circle. Both at once is fine."; step = "Step 2 of 3"; break;
    case 3: title = "Flick and release"; sub = "Flick each stick to its edge and release: up, right, down, left, twice each."; step = "Step 3 of 3"; break;
    case 4: {
      const bool l = m.sticks[0].drifts, r = m.sticks[1].drifts;
      title = l && r ? "Drift found on both sticks. Correction applied." : l ? "Drift found on the left stick. Correction applied." : r ? "Drift found on the right stick. Correction applied." : "No drift found";
      sub = l || r ? "At rest the game sees center. Full deflection still reads 100%." : "Both sticks return to center. No correction needed.";
      break;
    }
    default:
      title = "Stick drift fix";
      sub = any ? "The game sees center at rest, however worn the stick." : "A half-minute check measures each stick, and the driver corrects what games see.";
  }
  // The switch back to steady hands sits where the step count goes during a check.
  const double titleR = !walking ? R - 330 : R - (step.empty() ? 0 : 150);
  text(c, L, 138, 27, title, true, PAPER, 1, 0, titleR - L);
  text(c, L, 164, 18, sub, false, DIM, 1, 0, titleR - L);
  if (!step.empty()) caps(c, R, 138, 17, step, DIM, 1, 2);
  if (!walking) steadySwitch(c, btn, R, true);

  // The two sticks, side by side.
  const char* names[2] = {"Left stick", "Right stick"};
  const double cw = mid - 12 - L, py = 188;
  for (int h = 0; h < 2; ++h) {
    const double x = h ? mid + 12 : L;
    const DriftStick& s = m.sticks[h];
    slab(c, x, py, cw, 40, RAISED);
    caps(c, x + 20, py + 29, 24, names[h], PAPER, 1, 0, 2);
    std::string tag = !s.present ? "No stick" : walking ? (s.progress >= 1 ? "Done" : "") : !s.checked ? "Not checked" : !s.drifts ? "No drift" : m.fixOn ? "Fixed" : "Not fixed";
    if (!tag.empty()) label(c, x + cw - 18, py + 27, 15, tag, tag == "Fixed" || tag == "Done" ? PAPER : DIM, 2);
    if (!s.present) {
      text(c, x, py + 90, 20, "This controller has no stick.", false, DIM, 1, 0, cw);
      continue;
    }
    const double pr = 118, pcx = x + 6 + pr + 12, pcy = py + 40 + 26 + pr;
    const bool big = m.step != 2;
    stickPlot(c, pcx, pcy, pr, s, m.step, m.fixOn && s.drifts, big, m.flickMarks);
    if (big) label(c, pcx, pcy + pr + 24, 13, "Center, enlarged", DIM, 1);

    // What it found, or what to do now, to the right of the stick.
    const double tx = x + 2 * pr + 54, tw = x + cw - tx;
    double ty = py + 92;
    if (walking) {
      std::string now;
      bool warn = false;
      if (m.step == 1) {
        if (s.hasTouch && s.touched) { now = "Thumb on the stick: release"; warn = true; }
        else now = s.countdown > 0 ? "Keep still..." : "Got it";
      } else if (m.step == 2) now = s.progress >= 1 ? "Full circle" : "Keep rotating";
      else {
        // Twice each way: let-gos past that from one way don't count, so it says which it's still after.
        const int got = int(std::lround(std::max(0.f, s.progress) * 8));
        now = s.progress >= 1 ? "That's enough" : s.landed.size() >= 8 ? "Now the other directions" : std::to_string(got) + " of 8 releases";
      }
      if (warn) lamp(c, tx, ty - 15, 14, ALERT);
      text(c, warn ? tx + 26 : tx, ty, 22, now, true, warn ? ALERT : PAPER, 1, 0, tw - (warn ? 26 : 0));
      if (m.step == 1 && s.countdown > 0 && !(s.hasTouch && s.touched)) text(c, tx, ty + 90, 72, std::to_string(s.countdown), true, PAPER);
      if (s.progress >= 0) {
        const double by = py + 300;
        hline(c, tx, x + cw - 4, by, LINE, 1, 8);
        hline(c, tx, tx + (x + cw - 4 - tx) * std::min(1.0f, s.progress), by, s.progress >= 1 ? LIVE : SIGNAL, 1, 8);
      }
    } else {
      const std::string v = !s.checked ? "Not checked yet" : s.verdict;
      if (s.verdictWarn) lamp(c, tx, ty - 15, 14, SIGNAL);
      text(c, s.verdictWarn ? tx + 26 : tx, ty, 22, v, true, PAPER, 1, 0, tw - (s.verdictWarn ? 26 : 0));
      ty += 32;
      std::vector<std::string> lines = s.lines;
      if (!s.checked) lines = {"Release it and watch the ring.", "If it doesn't sit on the cross,", "it drifts."};
      for (const std::string& l : lines) { text(c, tx, ty, 17, l, false, DIM, 1, 0, tw); ty += 25; }
    }
    // The key to the picture.
    const double ky = py + 352;
    cairo_new_sub_path(c);
    cairo_arc(c, tx + 8, ky - 6, 7, 0, 2 * 3.14159265);
    set(c, PAPER);
    cairo_set_line_width(c, 2);
    cairo_stroke(c);
    text(c, tx + 24, ky, 15, "Your stick", false, DIM);
    if ((m.fixOn && s.drifts) || m.step == 4) {
      cairo_new_sub_path(c);
      cairo_arc(c, tx + 128, ky - 6, 6, 0, 2 * 3.14159265);
      set(c, SIGNAL);
      cairo_fill(c);
      text(c, tx + 142, ky, 15, "The game", false, DIM);
    }
  }
  hline(c, L, R, 558);

  // Along the bottom: the step's buttons, or the check and the switch.
  const double ay = 586, ah = 56;
  if (walking) {
    button(c, btn, R - 170, ay, 170, ah, "drift_cancel", "Cancel", Outline);
    if (m.step == 3 || m.step == 2) button(c, btn, R - 170 - 12 - 200, ay, 200, ah, "drift_skip", "Skip this step", Outline);
  } else if (m.step == 4) {
    button(c, btn, R - 200, ay, 200, ah, "drift_done", "Done", Primary);
    button(c, btn, R - 200 - 12 - 220, ay, 220, ah, "drift_again", "Check again", Outline);
  } else if (!any) {
    button(c, btn, L, ay, 330, ah, "drift_check", "Check my sticks", Primary);
    text(c, L + 354, ay + 36, 18, "Takes about half a minute.", false, DIM);
  } else {
    button(c, btn, L, ay, 260, ah, "drift_check", "Check again", Outline);
    const double sx = mid + 12, fw = label(c, sx, ay + 36, 16, "Fix drift");
    segments(c, btn, sx + fw + 18, ay, R - (sx + fw + 18), ah, {{"drift_off", "Off", !m.fixOn, true}, {"drift_on", "On", m.fixOn, true}}, 21);
  }

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.status.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, m.status, true, PAPER, 1, 0, R - L - 28);
  } else if (m.ready && !walking && updateLine(c, btn, L, R, baseY)) {
  } else {
    // A stick that jumps: its ring still jumps on the page, which looks like the fix isn't working. It is: say so.
    const bool jumps = m.fixOn && ((m.sticks[0].drifts && !m.sticks[0].flickAt.empty()) || (m.sticks[1].drifts && !m.sticks[1].flickAt.empty()));
    const char* st = !m.ready ? "The loaded driver is an older version. Restart SteamVR to load the new one."
                     : walking ? "The game still receives stick input during the check."
                     : m.explainJumps && jumps ? "The ring plots the raw readings, jumps included. The solid dot is what games receive, with the jumps held back."
                     : any ? "While the thumb is off the stick, the rest point keeps updating. Saved per controller."
                           : "Applies in every game and in SteamVR's menus. No effect until a check has run.";
    text(c, L, baseY, 19, st, false, m.ready ? DIM : PAPER, 1, 0, R - L);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- bindings page
ControllerPicture::ControllerPicture(std::shared_ptr<cairo_surface_t> image, std::vector<float> nearest, std::map<std::string, Spot> spots, int sizePx, V3 centre, V3 x, V3 y, V3 n, V3 eye, float span)
    : image_(std::move(image)), nearest_(std::move(nearest)), spots_(std::move(spots)), size_(sizePx), c_(centre), x_(x), y_(y), n_(n), eye_(eye), span_(span) {}

const ControllerPicture::Spot* ControllerPicture::spot(const std::string& part) const {
  auto it = spots_.find(part);
  return it == spots_.end() ? nullptr : &it->second;
}

void ControllerPicture::place(V3 p, double& x, double& y, bool& behind) const {
  GhostRenderer::Plane pl{c_, x_, y_, n_, span_};
  float u = 0, v = 0, w = 0;
  behind = false;
  if (!GhostRenderer::proj(pl, eye_, p, u, v, w)) { x = y = -1; return; }
  x = u;
  y = v;
  const int px = int(u * size_), py = int(v * size_);
  if (px < 0 || py < 0 || px >= size_ || py >= size_) return;
  const float front = nearest_[size_t(py) * size_ + px];
  behind = front > 0 && front < w - 0.012f;  // a part's middle is a little under its own surface
}

// Seen from in front and to the outside, so the trigger and the grip show as well as the buttons on top. The body is
// drawn dark and everything you can press pale, which is how you tell them apart at this size.
ControllerPicture bakeController(const Mesh& mesh, const std::vector<ModelPart>& parts, bool left, int S) {
  const float sx = left ? 1.f : -1.f;
  Mesh body, controls;
  auto copy = [&](Mesh& to, const ModelPart* part) {
    const size_t first = part ? part->firstIndex : 0, count = part ? part->indexCount : mesh.idx.size();
    const uint32_t base = (uint32_t)to.p.size();
    std::map<uint32_t, uint32_t> seen;
    for (size_t i = first; i < first + count && i < mesh.idx.size(); ++i) {
      const uint32_t v = mesh.idx[i];
      auto it = seen.find(v);
      if (it == seen.end()) {
        it = seen.emplace(v, base + uint32_t(seen.size())).first;
        to.p.push_back(mesh.p[v]);
        to.n.push_back(mesh.n[v]);
      }
      to.idx.push_back(it->second);
    }
  };
  for (const ModelPart& part : parts) {
    const bool isBody = part.name == "body" || part.name == "status" || part.name == "led" || part.name == "trackhat";
    copy(isBody ? body : controls, &part);
  }
  if (parts.empty()) copy(body, nullptr);

  std::vector<V3> pts = body.p;
  pts.insert(pts.end(), controls.p.begin(), controls.p.end());
  if (pts.empty()) pts.push_back({0, 0, 0});
  V3 lo = pts[0], hi = pts[0];
  for (const V3& p : pts) {
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
  }
  const V3 centre = (lo + hi) * 0.5f;
  float radius = 0;
  for (const V3& p : pts) radius = std::max(radius, len(p - centre));
  const V3 N = norm(V3{sx * 0.68f, 0.36f, -0.64f}), up = norm(V3{0, 0.25f, -1});
  const V3 cam = centre + N * (0.60f + radius);
  const V3 X = norm(cross(up, N)), Y = cross(N, X);
  float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
  for (const V3& p : pts) {
    const V3 q = cam + (p - cam) * (dot(centre - cam, N) / dot(p - cam, N));
    const float u = dot(q - centre, X), v = dot(q - centre, Y);
    u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, v); v1 = std::max(v1, v);
  }
  const V3 c2 = centre + X * ((u0 + u1) * 0.5f) + Y * ((v0 + v1) * 0.5f);
  const float span = std::max(u1 - u0, v1 - v0) * 1.06f;
  GhostRenderer::Plane pl{c2, X, Y, N, span};
  V3 eyes[1] = {cam};

  const int kSS = 3, R = S * kSS;
  GhostRenderer draw(R, R);
  draw.clear();
  const V3 light = norm(N * 0.60f + up * 0.70f + X * (sx * -0.30f));
  const M I = ident();
  draw.drawMesh(body, I, pl, eyes, 1, 0.55f, false, &light);
  draw.drawMesh(controls, I, pl, eyes, 1, 1.0f, false, &light);

  cairo_surface_t* img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, S, S);
  uint8_t* d = cairo_image_surface_get_data(img);
  const int stride = cairo_image_surface_get_stride(img);
  std::vector<float> nearest(size_t(S) * S, 0.f);
  for (int y = 0; y < S; ++y)
    for (int x = 0; x < S; ++x) {
      float lum = 0, cover = 0, closest = 0;
      for (int a = 0; a < kSS; ++a)
        for (int b = 0; b < kSS; ++b) {
          const size_t k = size_t(y * kSS + a) * 2 * R + (x * kSS + b);
          if (draw.zbuf[k] > 0) { lum += draw.rgba[k * 4] / 255.f; cover += 1; closest = std::max(closest, draw.zbuf[k]); }
        }
      lum /= kSS * kSS;
      cover /= kSS * kSS;
      nearest[size_t(y) * S + x] = closest > 0 ? 1 / closest : 0;
      uint8_t* o = d + y * stride + x * 4;
      const uint8_t v = uint8_t(std::min(1.f, lum * 0.92f) * 255);
      o[0] = o[1] = o[2] = v;
      o[3] = uint8_t(cover * 255);
    }
  cairo_surface_mark_dirty(img);

  // Each part's line ends on the middle of what can be seen of it. A trigger's centre is inside the controller.
  std::map<std::string, ControllerPicture::Spot> spots;
  for (const ModelPart& part : parts) {
    double sumX = 0, sumY = 0;
    int visible = 0;
    for (size_t i = part.firstIndex; i < size_t(part.firstIndex) + part.indexCount && i < mesh.idx.size(); ++i) {
      float u = 0, v = 0, w = 0;
      if (!GhostRenderer::proj(pl, cam, mesh.p[mesh.idx[i]], u, v, w)) continue;
      const int px = int(u * S), py = int(v * S);
      if (px < 0 || py < 0 || px >= S || py >= S) continue;
      const float front = nearest[size_t(py) * S + px];
      if (front > 0 && w <= front + 0.002f) { sumX += u; sumY += v; ++visible; }
    }
    if (visible > 0) spots[part.name] = {sumX / visible, sumY / visible, false};
    else {
      float u = 0, v = 0, w = 0;
      if (GhostRenderer::proj(pl, cam, part.centre, u, v, w)) spots[part.name] = {u, v, true};
    }
  }
  return ControllerPicture(std::shared_ptr<cairo_surface_t>(img, cairo_surface_destroy), std::move(nearest), std::move(spots), S, c2, X, Y, N, cam, span);
}

std::string bindKey(const BindModel& m) {
  std::string k = m.game + "|" + std::to_string((int)m.live) + "|" + m.ref + "|" + m.layoutName + std::to_string(m.layoutOn) +
                  std::to_string(m.layoutOther) + std::to_string(m.layoutOk) + std::to_string(m.saveForGame) + m.controls +
                  std::to_string(m.wiringChanged) + "|" + m.armed + "|" + m.status +
                  std::to_string(m.statusWarn) + std::to_string(m.statusGood) + "|fx:" + m.hover + "," + m.down + "|";
  for (const BindSide* s : {&m.theirs, &m.yours}) {
    k += s->title + "," + s->note + ",";
    for (int h = 0; h < 2; ++h) {
      k += s->pic[h] ? "p" : "-";
      for (const BindRow& r : s->rows[h]) k += r.id + "=" + r.action + ";";
    }
  }
  for (const auto& l : m.lit) k += l + ",";
  k += "|" + m.prompt + std::to_string(m.picking) + m.target + m.chipsLabel + std::to_string(m.directions) + std::to_string(m.stickAxes);
  for (const auto& ch : m.chips) k += ch.id + "=" + ch.text + std::to_string(ch.on) + ";";
  return k;
}

// One hand: the controller in the middle, the buttons down either side with a line to where each one really is.
static void bindHand(cairo_t* c, std::vector<Button>& btn, const std::string& armedId, const std::string& targetId, const std::set<std::string>& litRows, const ControllerPicture* pic, const std::vector<BindRow>& rows, double X0, double W, double y0, double H) {
  const double S = 184, px = X0 + (W - S) / 2, py = y0 + (H - S) / 2, cellW = (W - S) / 2 - 4, rowH = 34;
  if (pic) {
    cairo_set_source_surface(c, pic->image(), px, py);
    cairo_paint(c);
  }
  std::vector<const BindRow*> col[2];
  for (const BindRow& r : rows) {
    if (r.x >= 0) col[r.x < 0.5 ? 0 : 1].push_back(&r);
    else col[col[0].size() <= col[1].size() ? 0 : 1].push_back(&r);
  }
  for (int a = 0; a < 2; ++a)
    while (col[a].size() > 6) {  // too many on one side: the nearest to the middle goes across
      auto nearest = std::min_element(col[a].begin(), col[a].end(), [](const BindRow* p, const BindRow* q) { return std::fabs(p->x - 0.5) < std::fabs(q->x - 0.5); });
      col[1 - a].push_back(*nearest);
      col[a].erase(nearest);
    }
  for (int a = 0; a < 2; ++a) {
    std::stable_sort(col[a].begin(), col[a].end(), [](const BindRow* p, const BindRow* q) { return p->y < q->y; });
    const double top = y0 + (H - col[a].size() * rowH) / 2;
    for (size_t i = 0; i < col[a].size(); ++i) {
      const BindRow& r = *col[a][i];
      // Being rewired, or pressed as part of a combo, it's solid yellow. Touched as part of a combo, it's outlined in it.
      const bool lit = litRows.count(r.id) > 0, armed = armedId == r.id || targetId == r.id || r.mark == 2, touched = r.mark == 1;
      const double cx = a == 0 ? X0 : X0 + W - cellW, cy = top + i * rowH, mid = cy + rowH / 2;
      if (armed) slab(c, cx, cy + 1, cellW, rowH - 2, SIGNAL);
      else if (touched) frame(c, cx, cy + 1, cellW, rowH - 2, SIGNAL_TEXT, 1, 2);
      else if (lit) slab(c, cx, cy + 1, cellW, rowH - 2, PAPER, 0.14);
      if (r.x >= 0) {
        const double ex = px + r.x * S, ey = py + r.y * S, sx = a == 0 ? cx + cellW : cx;
        const bool yellow = armed || touched, strong = yellow || lit;
        set(c, yellow ? SIGNAL_TEXT : PAPER, strong ? 1 : 0.42);
        cairo_set_line_width(c, strong ? 2 : 1);
        cairo_move_to(c, sx, mid);
        cairo_line_to(c, ex, ey);
        cairo_stroke(c);
        const double dot = strong ? 5 : 3.5;
        if (r.behind) frame(c, ex - dot, ey - dot, dot * 2.4, dot * 2, yellow ? SIGNAL_TEXT : PAPER, strong ? 1 : 0.8, 1.2);
        else slab(c, ex - dot, ey - dot, dot * 2.4, dot * 2, yellow ? SIGNAL : PAPER, strong ? 1 : 0.85);
      }
      const int align = a == 0 ? 2 : 0;
      const double tx = a == 0 ? cx + cellW - 12 : cx + 12, tw = cellW - 26;
      if (r.mark) {
        caps(c, tx, mid + 6, 17, r.markText.empty() ? (r.mark == 2 ? "Press " : "Touch ") + r.name : r.markText, armed ? ON_SIGNAL : SIGNAL_TEXT, 1, align, 1.2, tw);
      } else if (r.unused) {
        label(c, tx, cy + 14, 13, r.name, armed ? INK : DIM, align);
        text(c, tx, cy + 26.5, 15, "Not used", false, armed ? INK : FAINT, 1, align, tw);
      } else if (r.action.empty()) {
        caps(c, tx, mid + 7, 18, r.name, armed ? INK : PAPER, 1, align, 1.2, tw);
      } else {
        label(c, tx, cy + 14, 13, r.name, armed ? INK : DIM, align);
        // Two things on one button only stay if they can still be read.
        std::string says = r.action;
        const size_t both = says.find(" / ");
        if (both != std::string::npos && textW(c, says, 14, true) > tw) says = says.substr(0, both);
        double sz = 15;
        while (sz > 13 && textW(c, says, sz, true) > tw) sz -= 1;
        says = clipped(c, says, sz, true, tw);
        text(c, tx, cy + 26.5, sz, says, true, armed ? INK : PAPER, 1, align, tw);
      }
      fxOver(c, cx, cy + 1, cellW, rowH - 2, r.id, true, armed, armed ? ON_SIGNAL : INK, a == 0 ? -1 : 1);
      btn.push_back({cx, cy, cellW, rowH, r.id, true});
    }
  }
}

void drawBindings(Canvas& cv, const BindModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44, mid = cv.w / 2.0;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Bindings);

  // Which controller to hold yours up against. As many as this SteamVR can draw, so the names shrink to share the line.
  const double chipY = 108, chipH = 36, chipD = chipH * kLean;
  const double compareW = label(c, L, chipY + 24, 16, "Compare with");
  if (m.canGuide) button(c, btn, R - 130, chipY, 130, chipH, "guide_on", "Guided", Outline);
  const double chipX0 = L + compareW + 16, chipSpace = R - chipX0 - (m.canGuide ? 146 : 0);
  // The names shrink to fit, then the room inside each chip does. MMeNDtal, 0.6.0: they ran on under Guided, over Focus 3.
  const auto rowW = [&](const std::vector<std::string>& names, double s, double p) {
    double t = chipD;
    for (const std::string& n : names) t += capsW(c, upper(n), s, 1) + p + 3;
    return t;
  };
  double size = 16;
  const double pad = 26;
  while (rowW(m.refs, size, pad) > chipSpace && size > 13) size -= 1;
  // A SteamVR that draws even more: as many as fit, the one you're on always among them, and More for the next one left out.
  std::vector<std::string> shown = m.refs;
  std::string more;
  if (rowW(shown, size, pad) > chipSpace) {
    shown.clear();
    for (const std::string& n : m.refs) {
      if (n == m.ref) { shown.push_back(n); continue; }
      std::vector<std::string> next = shown;
      next.push_back(n);
      if (!m.ref.empty() && std::find(next.begin(), next.end(), m.ref) == next.end()) next.push_back(m.ref);
      next.push_back("More");
      if (rowW(next, size, pad) <= chipSpace) shown.push_back(n);
    }
    const auto at = std::find(m.refs.begin(), m.refs.end(), m.ref);
    const size_t start = at == m.refs.end() ? 0 : size_t(at - m.refs.begin()) + 1;
    for (size_t k = 0; k < m.refs.size() && more.empty(); ++k) {
      const std::string& n = m.refs[(start + k) % m.refs.size()];
      if (std::find(shown.begin(), shown.end(), n) == shown.end()) more = n;
    }
  }
  double chipX = chipX0;
  const auto chip = [&](const std::string& words, const std::string& id, bool on) {
    const double w = capsW(c, upper(words), size, 1) + pad + chipD;
    if (on) slab(c, chipX, chipY, w, chipH, PAPER);
    else frame(c, chipX, chipY, w, chipH, PAPER, 0.35, 1.5);
    fxOver(c, chipX, chipY, w, chipH, id, true, on);
    caps(c, chipX + w / 2, chipY + chipH / 2 + size * 0.36, size, words, on ? INK : PAPER, 1, 1, 1);
    btn.push_back({chipX + chipD / 2, chipY, w - chipD, chipH, id});
    chipX += w - chipD + 3;
  };
  for (const std::string& n : shown) chip(n, "ref_" + n, n == m.ref);
  if (!more.empty()) chip("More", "ref_" + more, false);  // picks the next one along, so tapping it again goes round them all

  // The two controllers, theirs above yours.
  const BindSide* sides[2] = {&m.theirs, &m.yours};
  const double panelY[2] = {150, 390}, stripH = 30, bodyH = 208, cw = mid - 12 - L;
  for (int i = 0; i < 2; ++i) {
    const BindSide& s = *sides[i];
    const double y = panelY[i];
    hline(c, L, R, y, LINE);
    const double tw = caps(c, L, y + 20, 19, s.title + (i ? " (yours)" : ""), PAPER, 1, 0, 1.6);
    label(c, L + tw + 18, y + 19, 15, s.note, DIM);
    if (i == 1 && m.wiringChanged) button(c, btn, R - 160, y + 1, 160, 29, "bind_reset_wiring", "Reset remaps", Outline);
    if (i == 0 && !m.controls.empty()) {  // the game's different sets of controls, one at a time
      const double w = capsW(c, upper(m.controls), 16, 1.2), prevX = R - 54 - w - 54;
      button(c, btn, R - 44, y + 2, 44, 26, "bind_controls_next", "", Outline);
      button(c, btn, prevX, y + 2, 44, 26, "bind_controls_prev", "", Outline);
      caps(c, R - 22, y + 21, 18, ">", PAPER, 1, 1, 0);
      caps(c, prevX + 22, y + 21, 18, "<", PAPER, 1, 1, 0);
      caps(c, R - 54, y + 22, 16, m.controls, PAPER, 1, 2, 1.2);
    }
    for (int h = 0; h < 2; ++h)
      bindHand(c, btn, m.armed, m.target, m.lit, s.pic[h], s.rows[h], h ? mid + 12 : L, cw, y + stripH, bodyH);
  }

  // What this game does about it, or the next step if you've picked a button to rewire.
  const double ay = 632, ah = 54, sx = mid + 12;
  hline(c, L, R, ay - 4, LINE);
  if (!m.armed.empty()) {
    slab(c, L, ay, R - L, ah, SIGNAL);
    const std::string prompt = m.prompt.empty() ? "Pick what your " + m.armedName + " does, on the " + m.ref + " above" : m.prompt;
    text(c, L + 26, ay + 35, 23, prompt, true, ON_SIGNAL, 1, 0, R - L - (m.picking ? 180 : 320));
    if (!m.picking) button(c, btn, R - 290, ay + 7, 130, 40, "bind_nothing", "Nothing", OnSignal);
    button(c, btn, R - 150, ay + 7, 130, 40, "bind_cancel", "Cancel", OnSignal);
  } else {
    const double useW = label(c, L, ay + 34, 16, m.hasGame ? "This game uses" : "Games use");
    const double segX = L + useW + 16;
    segments(c, btn, segX, ay, L + cw - segX, ah, {{"bind_dev", "Developer's", !m.layoutOn && !m.layoutOther, true}, {"bind_layout", m.layoutName, m.layoutOn, m.layoutOk}});
    const double saveW = label(c, sx, ay + 34, 16, "Save for");
    const double seg2 = sx + saveW + 18;
    segments(c, btn, seg2, ay, R - seg2, ah, {{"bind_scope_game", "This game", m.saveForGame, m.hasGame}, {"bind_scope_global", "All games", !m.saveForGame, true}});
  }

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.armed.empty() && !m.chips.empty()) {
    // One part of the control, under the prompt. Stick directions can be named either way, and the switch for that sits
    // at the end, where the names it changes are.
    const double chipY = 709, chipH = 40;
    const double lw = label(c, L, chipY + 26, 16, m.chipsLabel);
    const double switchW = m.directions ? 290 : 0;
    const double x0 = L + lw + 16, x1 = R - (switchW ? switchW + 24 : 0);
    std::vector<Segment> list;
    for (const BindModel::Chip& ch : m.chips) list.push_back({ch.id, ch.text, ch.on, true});
    segments(c, btn, x0, chipY, std::min(x1 - x0, 150.0 * list.size()), chipH, list, 16);  // a few don't stretch across
    if (switchW) {
      const double sw = label(c, R - switchW, chipY + 26, 16, "Names");
      segments(c, btn, R - switchW + sw + 14, chipY, switchW - sw - 14, chipH, {{"bind_dirs_compass", "N E S W", !m.stickAxes, true}, {"bind_dirs_axes", "Y+ X+", m.stickAxes, true}}, 16);
    }
  } else if (!m.status.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, m.status, true, PAPER, 1, 0, R - L - 28);
  } else if (updateLine(c, btn, L, R, baseY)) {
  } else {
    const std::string st = m.hasGame ? "Point at a button to see where it is on the other controller. Tap a button on yours to remap it."
                                     : "No game running, so this shows how the buttons correspond. Tap a button on yours to remap it.";
    text(c, L, baseY, 19, st, false, DIM, 1, 0, R - L);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- combos page
std::string comboKey(const ComboModel& m) {
  std::string k = m.game + "|" + std::to_string((int)m.live) + "|" + std::to_string(m.step) + std::to_string(m.canMake) + "|" + m.why + "|" + m.picked + "|" + m.note + "|" + m.controls + "|" +
                  std::to_string(m.pageNo) + "/" + std::to_string(m.pages) + "|" + m.status + std::to_string(m.statusWarn) + std::to_string(m.statusGood) + "|fx:" + m.hover + "," + m.down + "|" + m.yours.title + "," + m.yours.note;
  for (int h = 0; h < 2; ++h) {
    k += m.yours.pic[h] ? "p" : "-";
    for (const BindRow& r : m.yours.rows[h]) k += r.id + "=" + r.action + "," + std::to_string(r.mark) + r.markText + ";";
  }
  k += "|" + m.chipsLabel + std::to_string(m.stickAxes);
  for (const auto& ch : m.chips) k += ch.id + "=" + ch.text + std::to_string(ch.on) + ";";
  for (const ComboEntry& e : m.saved) k += e.inputs + ">" + e.action + ";";
  for (const ComboIdea& e : m.ideas) k += e.id + ";";
  for (const ComboChoice& e : m.choices) k += e.id + "=" + e.name + "," + e.where + ";";
  return k;
}

void drawCombos(Canvas& cv, const ComboModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44, mid = cv.w / 2.0, cw = mid - 12 - L;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Combos);

  const double headY = 138, subY = 164, picY = 174, picH = 236, belowY = picY + picH + 10;
  auto pictures = [&] {
    hline(c, L, R, picY, LINE);
    for (int h = 0; h < 2; ++h) bindHand(c, btn, "", "", std::set<std::string>{}, m.yours.pic[h], m.yours.rows[h], h ? mid + 12 : L, cw, picY + 4, picH);
    hline(c, L, R, belowY - 4, LINE);
  };

  if (m.step == 0) {
    text(c, L, headY, 27, m.canMake ? "Combos for " + m.game : "Start a game to make a combo", true, PAPER, 1, 0, R - L - (m.canGuide ? 570 : 410));
    text(c, L, subY, 18, m.canMake ? "Hold two or more inputs together to trigger one action. A touch counts, and doesn't press." : m.why, false, DIM, 1, 0, R - L - (m.canGuide ? 570 : 410));
    button(c, btn, R - 230, 116, 230, 48, "combo_new", "New combo", Primary, m.canMake);
    button(c, btn, R - 390, 116, 150, 48, "page_recorded", "Advanced", Outline);
    if (m.canGuide) button(c, btn, R - 550, 116, 150, 48, "guide_on", "Guided", Outline);
    pictures();
    const double rowH = 44;
    if (m.saved.empty()) {
      text(c, L, belowY + 42, 22, "No combos yet.", true, m.canMake ? PAPER : DIM);
      text(c, L, belowY + 76, 19, "Capacitive sensors report a resting thumb or finger without a press, so a combo made of touches", false, DIM, 1, 0, R - L);
      text(c, L, belowY + 102, 19, "doesn't trigger what is already on those buttons. Players use this to fit mute and gestures on a full controller.", false, DIM, 1, 0, R - L);
    }
    for (size_t i = 0; i < m.saved.size() && i < 6; ++i) {
      const double y = belowY + i * rowH;
      const std::string n = std::to_string(i), rowId = "combo_row_" + n, delId = "combo_del_" + n;
      if (m.hover == rowId) slab(c, L, y + 1, R - L - 130, rowH - 2, PAPER, 0.10);
      caps(c, L + 12, y + 29, 17, m.saved[i].inputs, PAPER, 1, 0, 1.2, mid - L - 30);
      text(c, mid, y + 30, 21, m.saved[i].action, true, PAPER, 1, 0, R - 150 - mid);
      btn.push_back({L, y, R - L - 130, rowH, rowId});
      button(c, btn, R - 120, y + 5, 120, rowH - 10, delId, "Remove", Outline);
      hline(c, L, R, y + rowH, LINE, 0.6);
    }
  } else if (m.step == 1) {
    text(c, L, headY, 27, "Choose the inputs", true, PAPER);
    text(c, L, subY, 18, "Tap an input once for touch, again for press, again to clear. A stick can also be pushed in one direction.", false, DIM, 1, 0, R - L - 120);
    caps(c, R, headY, 19, "1 of 2", DIM, 1, 2);
    pictures();
    const double barH = 64;
    // The stick last tapped, under what's picked: touch it, press it, or push it one way. How the ways are named is a switch
    // at the end, the same one as on the Bindings tab.
    double extra = 0;
    if (!m.chips.empty()) {
      const double chipY = belowY + barH + 12, chipH = 40, switchW = 290;
      const double lw = label(c, L, chipY + 26, 16, m.chipsLabel);
      const double x0 = L + lw + 16, x1 = R - switchW - 24;
      std::vector<Segment> list;
      for (const BindModel::Chip& ch : m.chips) list.push_back({ch.id, ch.text, ch.on, true});
      segments(c, btn, x0, chipY, std::min(x1 - x0, 112.0 * list.size()), chipH, list, 16);
      const double sw = label(c, R - switchW, chipY + 26, 16, "Names");
      segments(c, btn, R - switchW + sw + 14, chipY, switchW - sw - 14, chipH, {{"combo_dirs_compass", "N E S W", !m.stickAxes, true}, {"combo_dirs_axes", "Y+ X+", m.stickAxes, true}}, 16);
      extra = chipH + 12;
    }
    if (!m.picked.empty()) {
      slab(c, L, belowY, R - L, barH, SIGNAL);
      caps(c, L + 30, belowY + 41, 23, m.picked, ON_SIGNAL, 1, 0, 1.4, R - L - 340);
      button(c, btn, R - 300, belowY + 10, 130, 44, "combo_cancel", "Cancel", OnSignal);
      button(c, btn, R - 160, belowY + 10, 134, 44, "combo_next", "Next", OnSignal);
    } else {
      frame(c, L, belowY, R - L, barH, LINE, 1, 2);
      text(c, L + 30, belowY + 41, 21, "None selected", false, DIM);
      button(c, btn, R - 160, belowY + 10, 134, 44, "combo_cancel", "Cancel", Outline);
    }
    if (!m.note.empty()) text(c, L, belowY + barH + extra + 34, 19, m.note, false, PAPER, 1, 0, R - L);
    if (!m.ideas.empty()) {
      const double y = belowY + barH + extra + 58, h = 50, d = h * kLean;
      label(c, L, y + 32, 15, "Or try");
      const double x0 = L + 76, each = (R - x0 + d * (m.ideas.size() - 1) - 8.0 * (m.ideas.size() - 1)) / m.ideas.size();
      for (size_t i = 0; i < m.ideas.size(); ++i) {
        const double x = x0 + i * (each - d + 8);
        button(c, btn, x, y, each, h, m.ideas[i].id, m.ideas[i].name, Outline);
      }
    }
  } else {
    text(c, L, headY, 27, "Choose the action", true, PAPER);
    caps(c, L, subY, 17, m.picked, SIGNAL_TEXT, 1, 0, 1.2, R - L - 120);
    caps(c, R, headY, 19, "2 of 2", DIM, 1, 2);
    const double listY = 180;
    hline(c, L, R, listY, LINE);
    if (!m.controls.empty()) {
      const double y = listY + 6, w = capsW(c, upper(m.controls), 16, 1.2), prevX = R - 54 - w - 54;
      button(c, btn, R - 44, y, 44, 26, "combo_group_next", "", Outline);
      button(c, btn, prevX, y, 44, 26, "combo_group_prev", "", Outline);
      caps(c, R - 22, y + 19, 18, ">", PAPER, 1, 1, 0);
      caps(c, prevX + 22, y + 19, 18, "<", PAPER, 1, 1, 0);
      caps(c, R - 54, y + 20, 16, m.controls, PAPER, 1, 2, 1.2);
    }
    const double gridY = listY + 38, h = 62, gap = 6, d = h * kLean, each = (R - L + 2 * d - 2 * 8.0) / 3;
    for (size_t i = 0; i < m.choices.size(); ++i) {
      const int col = int(i % 3), row = int(i / 3);
      const double x = L + col * (each - d + 8), y = gridY + row * (h + gap);
      const ComboChoice& e = m.choices[i];
      frame(c, x, y, each, h, PAPER, 0.7, 2);
      fxOver(c, x, y, each, h, e.id);
      const double tx = x + d + 12, tw = each - 2 * d - 22;
      if (e.where.empty()) text(c, tx, y + 39, 21, e.name, true, PAPER, 1, 0, tw);
      else {
        text(c, tx, y + 29, 20, e.name, true, PAPER, 1, 0, tw);
        label(c, tx, y + 50, 13, e.where, DIM);
      }
      btn.push_back({x + d / 2, y, each - d, h, e.id});
    }
    if (m.choices.empty()) text(c, L, gridY + 40, 21, "This game lists no action a combo could trigger.", false, DIM);
    const double footY = 640, footH = 48;
    button(c, btn, L, footY, 150, footH, "combo_back", "Back", Outline);
    if (m.pages > 1) {
      const std::string where = "Page " + std::to_string(m.pageNo + 1) + " of " + std::to_string(m.pages);
      const double w = capsW(c, upper(where), 16, 1.2), prevX = R - 54 - w - 54;
      button(c, btn, R - 44, footY + 6, 44, 36, "combo_page_next", "", Outline);
      button(c, btn, prevX, footY + 6, 44, 36, "combo_page_prev", "", Outline);
      caps(c, R - 22, footY + 30, 18, ">", PAPER, 1, 1, 0);
      caps(c, prevX + 22, footY + 30, 18, "<", PAPER, 1, 1, 0);
      caps(c, R - 54, footY + 30, 16, where, PAPER, 1, 2, 1.2);
    }
  }

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.status.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, m.status, true, PAPER, 1, 0, R - L - 28);
  } else if (m.step == 2 && !m.note.empty()) {
    text(c, L, baseY, 19, m.note, false, PAPER, 1, 0, R - L);
  } else if (updateLine(c, btn, L, R, baseY)) {
  } else if (m.canMake) {
    text(c, L, baseY, 19, "A new combo applies immediately if its action is already bound to a button. Otherwise, from the next launch.", false, DIM, 1, 0, R - L);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- macros page
std::string recordedKey(const RecordedModel& m) {
  std::string k = m.game + "|" + std::to_string((int)m.live) + "|" + std::to_string(m.step) + std::to_string(m.canRecord) + "|" + m.why + "|" + std::to_string(m.countdown) + "|" + std::to_string(m.selected) + "|" + m.name + "|" + m.plays + "|" + m.note + "|" + std::to_string(m.sharing) + std::to_string(m.onTouch) + std::to_string(m.repeat) + std::to_string(m.asRecorded) + std::to_string(m.withTouches) + std::to_string(m.hasBareTouches) + std::to_string(m.touches) + std::to_string(m.noteWarn) + "|" + m.status + std::to_string(m.statusWarn) + std::to_string(m.statusGood) + "|fx:" + m.hover + "," + m.down + "|" + std::to_string(m.ask) + std::to_string(m.interview) + std::to_string(m.interviewOn) + std::to_string(m.touchesOn) + "|" + m.feeling + "|" + std::to_string(m.tileFirst) + "|" + std::to_string(m.waitShut) + "|";
  for (const RecordedTile& t : m.tiles) k += t.id + t.name + t.hand + std::to_string(t.kind) + std::to_string(t.both) + ";";
  for (const RecordedRow& r : m.saved) {
    k += r.name + ">" + r.plays + ">";
    for (const RecordedTile& t : r.tiles) k += t.name + t.hand + std::to_string(t.kind) + std::to_string(t.both) + ";";
  }
  return k;
}

// A step: the control's name, with an arrow for which way it went, the way G HUB draws its steps. A touch is the same with
// the arrow hollow-looking, in the quieter colour, because nothing got pressed.
static void recordedTile(cairo_t* c, std::vector<Button>& btn, const RecordedTile& t, double x, double y, double w, double h, bool selected) {
  const bool down = t.kind == macro::Press || t.kind == macro::Push || t.kind == macro::Touch;
  const bool touch = t.kind == macro::Touch || t.kind == macro::Untouch;
  if (selected) slab(c, x, y, w, h, SIGNAL);
  else if (t.kind == macro::Press || t.kind == macro::Push) slab(c, x, y, w, h, RAISED);
  frame(c, x, y, w, h, selected ? INK : PAPER, selected ? 1 : touch ? 0.35 : 0.7, 2);
  if (!t.id.empty()) fxOver(c, x, y, w, h, t.id, true, selected, selected ? ON_SIGNAL : INK);
  const RGB ink = selected ? INK : PAPER;
  const double d = h * kLean, size = std::min(h * 0.26, 17.0), tag = std::max(12.0, size * 0.72), tagY = y + 12 + tag * 0.7;
  // The macros list's tiles are too low for a line above the name: the hand goes beside the arrow there, and a touch is only
  // its quieter arrow. They used to be printed across the name ("TR R IGGER").
  const bool low = h < 50;
  if (!t.hand.empty()) {
    if (low) label(c, x + 8, y + h * 0.78 + tag * 0.36, tag, t.hand, selected ? INK : DIM);
    else label(c, x + d + 8, tagY, tag, t.hand, selected ? INK : DIM);
  }
  const double nameY = y + h * 0.56;
  caps(c, x + w / 2, nameY, size, t.name, ink, 1, 1, 0.6, w - d * 1.3 - (low ? 3 : 20));
  const double ay = y + h * 0.78, as = h * 0.085;
  if (t.kind == macro::Push) {
    const Glyph g = t.x > 0 ? Glyph::Right : t.x < 0 ? Glyph::Left : t.y > 0 ? Glyph::Up : Glyph::Down;
    glyph(c, x + w / 2 - d * 0.1, ay, as, g, selected ? ON_SIGNAL : SIGNAL_TEXT);
  } else if (t.kind == macro::Centre) {
    label(c, x + w / 2, ay + as, size * 0.7, "Back", selected ? INK : DIM, 1);
  } else if (t.both) {
    // One press: down and straight back up, with nothing between them.
    const double apart = as * 1.3;
    glyph(c, x + w / 2 - d * 0.1 - apart, ay, as, Glyph::Down, selected ? ON_SIGNAL : touch ? DIM : SIGNAL_TEXT);
    glyph(c, x + w / 2 - d * 0.1 + apart, ay, as, Glyph::Up, selected ? INK : touch ? DIM : PAPER);
    if (touch && !low) label(c, x + w - 15, tagY, tag, "Touch", selected ? INK : DIM, 2);
  } else {
    glyph(c, x + w / 2 - d * 0.1, ay, as, down ? Glyph::Down : Glyph::Up, selected ? ON_SIGNAL : touch ? DIM : down ? SIGNAL_TEXT : PAPER);
    if (touch && !low) label(c, x + w - 15, tagY, tag, "Touch", selected ? INK : DIM, 2);
  }
  if (!t.id.empty()) btn.push_back({x, y, w, h, t.id});
}

// The whole sequence, wrapping if it has to, or as much of it as was asked for. Returns where it ended.
static double recordedStrip(cairo_t* c, std::vector<Button>& btn, const std::vector<RecordedTile>& tiles, int selected, double x0, double x1, double y, double w, double h, double gapY, int first = 0, int count = 1000) {
  const double d = h * kLean, step = w - d + 6;
  double x = x0;
  const size_t end = std::min(tiles.size(), size_t(first) + size_t(count));
  for (size_t i = size_t(first); i < end; ++i) {
    if (x + w > x1) { x = x0; y += h + gapY; }
    recordedTile(c, btn, tiles[i], x, y, w, h, int(i) == selected);
    x += step;
  }
  return y + h;
}

// A setting's name, and in a word or two what it does to the steps, on the line above it.
static void recordedCaption(cairo_t* c, double x, double y, double w, const std::string& name, const std::string& what) {
  const double lw = label(c, x, y + 16, 15, name);
  if (!what.empty()) text(c, x + lw + 12, y + 16, 15, what, false, DIM, 1, 0, w - lw - 12);
}

// What it can feel right now, for the interview's listening pages.
static void recordedFeeling(cairo_t* c, const RecordedModel& m, double L, double R) {
  if (!m.interview) return;
  const double lw = label(c, L, 672, 15, "Feeling now");
  text(c, L + lw + 14, 673, 20, m.feeling.empty() ? "Nothing" : m.feeling, !m.feeling.empty(), m.feeling.empty() ? DIM : PAPER, 1, 0, R - L - lw - 14);
}

// Save, or, when the button already plays another macro and the draft asks (bindings::g_stackAskDraft), Play both and Replace.
// dafaithz81, 0.6.7 (#7).
static bool g_recordedAsk = false;
static void recordedSave(cairo_t* c, std::vector<Button>& btn, const RecordedModel& m, double R) {
  if (g_recordedAsk && m.sharing > 0) {
    button(c, btn, R - 230, 640, 230, 48, "macro_save", "Play both", Primary, !m.plays.empty());
    button(c, btn, R - 420, 640, 180, 48, "macro_save_replace", "Replace", Outline, !m.plays.empty());
  } else button(c, btn, R - 230, 640, 230, 48, "macro_save", "Save", Primary, !m.plays.empty());
}
void setRecordedAskDraft(bool on) { g_recordedAsk = on; }

void drawRecorded(Canvas& cv, const RecordedModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44, mid = cv.w / 2.0;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Recorded);
  const double headY = 138, subY = 164;

  if (m.step == 0) {
    text(c, L, headY, 27, m.canRecord ? "Macros for " + m.game : "Macros", true, PAPER, 1, 0, R - L - 410);
    text(c, L, subY, 18, m.canRecord ? "A macro: one button plays a recorded sequence of inputs. No game restart." : m.why, false, DIM, 1, 0, R - L - 410);
    button(c, btn, R - 230, 116, 230, 48, "macro_record", "Record new", Primary, m.canRecord);
    button(c, btn, R - 390, 116, 150, 48, "macro_back", "Back", Outline);
    const double top = 176, rowH = 88;
    hline(c, L, R, top, LINE);
    if (m.saved.empty()) {
      text(c, L, top + 56, 23, "No macros yet.", true, m.canRecord ? PAPER : DIM);
      const char* how[3] = {"Tap Record new, then perform the sequence: for example hold A, pull the trigger, release both.",
                            "The steps appear as you go, and can be reordered or deleted afterwards.",
                            "Then press the button that should play them. It is active once the dashboard is closed."};
      for (int i = 0; i < 3; ++i) text(c, L, top + 96 + i * 30, 20, how[i], false, DIM, 1, 0, R - L);
    }
    for (size_t i = 0; i < m.saved.size() && i < 5; ++i) {
      const double y = top + i * rowH;
      const std::string n = std::to_string(i);
      text(c, L + 8, y + 34, 23, m.saved[i].name, true, PAPER, 1, 0, 340);
      label(c, L + 8, y + 62, 15, m.saved[i].plays, m.saved[i].plays == "No button yet" ? ALERT : DIM, 0, 360 - 8 - 14);
      std::vector<Button> none;
      // Two rows of eight is what fits beside the name. Anything more is on the Edit page.
      const int fits = 16, count = int(m.saved[i].tiles.size());
      const double end = recordedStrip(c, none, m.saved[i].tiles, -1, L + 360, R - 240, y + 3, 64, 40, 3, 0, count > fits ? fits - 1 : fits);
      if (count > fits) text(c, R - 276, end - 12, 17, "+" + std::to_string(count - fits + 1), true, DIM);
      button(c, btn, R - 230, y + 19, 110, 50, "macro_edit_" + n, "Edit", Outline);
      button(c, btn, R - 112, y + 19, 112, 50, "macro_del_" + n, "Remove", Outline);
      hline(c, L, R, y + rowH, LINE, 0.6);
    }
    const double optY = 622, optW = mid - 12 - L, rx = mid + 12, segW = 200;
    recordedCaption(c, L, optY, optW, "Guided", "One question at a time.");
    segments(c, btn, L, optY + 29, segW, 42, {{"macro_interview_off", "Off", !m.interviewOn, true}, {"macro_interview_on", "On", m.interviewOn, true}});
    recordedCaption(c, rx, optY, R - rx, "Capacitive touches", "Touches are recorded as well as presses.");
    segments(c, btn, rx, optY + 29, segW, 42, {{"macro_touch_off", "Off", !m.touchesOn, true}, {"macro_touch_on", "On", m.touchesOn, true}});
  } else if (m.waitShut && (m.step == 1 || m.step == 4)) {
    // This part happens with the dashboard shut. Steam Link keeps every button for the dashboard while it's open, and it's
    // easier in the game anyway.
    slab(c, L, 112, R - L, 150, SIGNAL);
    text(c, L + 48, 174, 36, "Close the dashboard", true, ON_SIGNAL, 1, 0, R - L - 80);
    text(c, L + 34, 222, 21, m.step == 1 ? "Recording runs with the dashboard shut. A sign in front of you counts down, then perform the sequence."
                                         : "Listening runs with the dashboard shut. Then press the button that should play it.",
         false, ON_SIGNAL, 1, 0, R - L - 80);
    const char* how[3] = {"Shut it the way you normally do.",
                          m.step == 1 ? "It stops 2 seconds after the last press, and this page reopens by itself." : "Once the button is released, this page reopens by itself.",
                          m.step == 1 ? "Opening the dashboard during recording stops it and keeps what was recorded." : "Opening the dashboard before then stops it without choosing."};
    for (int i = 0; i < 3; ++i) text(c, L, 320 + i * 34, 21, how[i], false, DIM, 1, 0, R - L);
    // Back to where you were: the steps you already have stay, which Cancel on the steps page wouldn't do.
    button(c, btn, L, 640, 150, 48, "macro_leave", m.step == 4 ? "Back" : "Cancel", Outline);
  } else if (m.step == 1) {
    slab(c, L, 112, R - L, 150, SIGNAL);
    text(c, L + 48, 174, 36, "Release everything", true, ON_SIGNAL, 1, 0, R - L - 260);
    text(c, L + 34, 222, 21, "While recording, inputs are not passed to SteamVR, so the laser pointer is unaffected.", false, ON_SIGNAL, 1, 0, R - L - 260);
    caps(c, R - 120, 214, 76, std::to_string(std::max(1, m.countdown)), ON_SIGNAL, 1, 1, 0);
    button(c, btn, L, 640, 150, 48, "macro_cancel", "Cancel", Outline);
  } else if (m.step == 2) {
    slab(c, L, 112, R - L, 110, RAISED);
    lamp(c, L + 40, 142, 26, ALERT);
    text(c, L + 84, 164, 34, "Recording. Perform the sequence.", true, PAPER, 1, 0, R - L - 120);
    text(c, L + 60, 202, 20, "It stops by itself 2 seconds after the last press.", false, DIM, 1, 0, R - L - 120);
    if (m.tiles.empty()) text(c, L, 290, 22, "Nothing yet.", false, DIM);
    // The newest ones, if there are more than three rows of them.
    const int fits = 39, count = int(m.tiles.size());
    recordedStrip(c, btn, m.tiles, -1, L, R, 244, 96, 96, 10, count > fits ? count - fits : 0, fits);
    recordedFeeling(c, m, L, R);
  } else if (m.step == 3) {
    text(c, L, headY, 27, "Review the steps", true, PAPER);
    text(c, L, subY, 18, "Steps play left to right. Tap one to move or delete it.", false, DIM, 1, 0, R - L - 420);
    const int count = int(m.tiles.size());
    if (count > kRecordedTilesPerPage) {
      const int last = std::min(count, m.tileFirst + kRecordedTilesPerPage);
      label(c, R - 256, 150, 15, std::to_string(m.tileFirst + 1) + " to " + std::to_string(last) + " of " + std::to_string(count), DIM, 2);
      button(c, btn, R - 240, 122, 132, 44, "macro_steps_prev", "Previous", Outline, m.tileFirst > 0);
      button(c, btn, R - 104, 122, 104, 44, "macro_steps_next", "Next", Outline, last < count);
    }
    // Everything below stays where it is, however many steps there are, so nothing can land on anything else.
    const double end = recordedStrip(c, btn, m.tiles, m.selected, L, R, 179, 96, 72, 6, m.tileFirst, kRecordedTilesPerPage);
    if (m.selected >= 0) {
      const double ctlY = end + 6, ctlH = 40;
      button(c, btn, L, ctlY, 170, ctlH, "macro_left", "Earlier", Outline, m.selected > 0);
      button(c, btn, L + 180, ctlY, 170, ctlH, "macro_right", "Later", Outline, m.selected + 1 < count);
      button(c, btn, L + 360, ctlY, 170, ctlH, "macro_remove_step", "Delete", Outline);
    }
    const double gridY = 378, rowH = 82, ctlH = 44, colW = mid - 12 - L, rx = mid + 12, row1 = gridY + 6, row2 = row1 + rowH, row3 = row2 + rowH;
    hline(c, L, R, gridY, LINE);
    recordedCaption(c, L, row1, colW, "Button", m.onTouch ? "Resting on it plays the macro." : "Pressing it plays the macro.");
    if (m.plays.empty()) button(c, btn, L, row1 + 29, colW, ctlH, "macro_pick", "Choose a button", Primary);
    else button(c, btn, L, row1 + 29, colW, ctlH, "macro_pick", m.plays, Solid);
    recordedCaption(c, rx, row1, R - rx, "When pressed", "Once per press, or repeating while held.");
    segments(c, btn, rx, row1 + 29, R - rx, ctlH, {{"macro_once", "Once", !m.repeat, true}, {"macro_repeat", "While held", m.repeat, true}});
    recordedCaption(c, L, row2, colW, "Name", "");
    text(c, L + 8, row2 + 29 + 30, 21, m.name, true, PAPER, 1, 0, colW - 160);
    button(c, btn, L + colW - 140, row2 + 29, 140, ctlH, "macro_rename", "Rename", Outline);
    recordedCaption(c, rx, row2, R - rx, "Timing", "As recorded, or a fixed short gap.");
    segments(c, btn, rx, row2 + 29, R - rx, ctlH, {{"macro_mine", "As recorded", m.asRecorded, true}, {"macro_quick", "Quick", !m.asRecorded, true}});
    if (m.touches) {
      // Always there with Capacitive touches on. Only a take with touches and presses has anything to choose.
      const bool choice = m.touches == 2, kept = m.touches == 3 || (choice && m.withTouches);
      recordedCaption(c, rx, row3, R - rx, "Capacitive touches",
                      choice ? "Touches without a press." : m.touches == 3 ? "Only touches here, so they stay in." : "None this time, only presses.");
      segments(c, btn, rx, row3 + 29, R - rx, ctlH, {{"macro_press_only", "Leave out", !kept, choice}, {"macro_touches", "Keep", kept, choice}});
    }
    button(c, btn, L, 640, 140, 48, "macro_cancel", "Cancel", Outline);
    button(c, btn, L + 150, 640, 190, 48, "macro_again", "Record again", Outline);
    recordedSave(c, btn, m, R);
  } else if (m.step == 4) {
    slab(c, L, 112, R - L, 110, SIGNAL);
    text(c, L + 44, 164, 34, m.touchesOn ? "Press or touch the button that should play it" : "Press the button that should play it", true, ON_SIGNAL, 1, 0, R - L - 80);
    text(c, L + 30, 202, 20, m.touchesOn ? "Any button on either controller. A touch without a press works too, so a resting thumb can trigger it." : "Any button, on either controller.", false, ON_SIGNAL, 1, 0, R - L - 80);
    recordedStrip(c, btn, m.tiles, -1, L, R, 244, 96, 86, 8, 0, 26);
    recordedFeeling(c, m, L, R);
  } else {
    // The interview: one question at a time, with nothing counted until you say so.
    const double bigY = 250, bigH = 96, colW = mid - 12 - L, rx = mid + 12;
    label(c, R, headY - 4, 16, "Question " + std::to_string(m.ask + 1) + " of " + std::to_string(kRecordedQuestions), DIM, 2);
    button(c, btn, L, 640, 140, 48, "macro_cancel", "Cancel", Outline);
    if (m.ask > 0) button(c, btn, L + 150, 640, 140, 48, "macro_ask_back", "Back", Outline);
    if (m.ask == 0) {
      text(c, L, headY, 27, "Record a macro", true, PAPER, 1, 0, R - L - 200);
      text(c, L, subY, 18, "A few short questions. Nothing is saved until you confirm.", false, DIM, 1, 0, R - L);
      text(c, L, 260, 23, "Press Start and wait for the countdown.", false, PAPER);
      text(c, L, 300, 23, "Then perform the sequence the way you would in the game.", false, PAPER, 1, 0, R - L);
      text(c, L, 340, 23, m.touchesOn ? "Holding the controller isn't recorded. Only presses and capacitive touches are." : "Holding the controller isn't recorded. Only presses are.", false, PAPER, 1, 0, R - L);
      text(c, L, 380, 19, m.touchesOn ? "(Capacitive touches are on. Switch them off at the bottom of the Macros page.)"
                                      : "(Capacitive touches can be recorded too. Switch them on at the bottom of the Macros page first.)", false, DIM, 1, 0, R - L);
      button(c, btn, R - 230, 640, 230, 48, "macro_ask_start", "Start", Primary);
    } else if (m.ask == 1) {
      text(c, L, headY, 27, "Review the recording", true, PAPER, 1, 0, R - L - 200);
      text(c, L, subY, 18, "One button plays these inputs in order, left to right.", false, DIM, 1, 0, R - L);
      recordedStrip(c, btn, m.tiles, -1, L, R, 190, 96, 86, 8, 0, 39);
      button(c, btn, L + 300, 640, 190, 48, "macro_again", "Try again", Outline);
      button(c, btn, R - 280, 640, 280, 48, "macro_ask_next", "Confirm", Primary);
    } else if (m.ask == 2) {
      text(c, L, headY, 27, "Choose the button", true, PAPER, 1, 0, R - L - 200);
      text(c, L, subY, 18, m.touchesOn ? "Press it, or touch it without pressing so a resting thumb triggers it." : "Press the button to use, on either controller.", false, DIM, 1, 0, R - L);
      if (m.plays.empty()) button(c, btn, R - 280, 640, 280, 48, "macro_pick", "Choose a button", Primary);
      else {
        text(c, L, 300, 44, m.plays, true, PAPER, 1, 0, R - L);
        button(c, btn, L + 300, 640, 230, 48, "macro_pick", "Choose another", Outline);
        button(c, btn, R - 280, 640, 280, 48, "macro_ask_next", "Yes, use " + m.plays, Primary);
      }
    } else if (m.ask == 3) {
      text(c, L, headY, 27, "Hold behavior", true, PAPER, 1, 0, R - L - 200);
      text(c, L, subY, 18, "Tap one.", false, DIM, 1, 0, R - L);
      button(c, btn, L, bigY, colW, bigH, "macro_once", "Play it once", Outline);
      text(c, L + 12, bigY + bigH + 34, 19, "Plays once per press.", false, DIM, 1, 0, colW - 12);
      button(c, btn, rx, bigY, R - rx, bigH, "macro_repeat", "Repeat while held", Outline);
      text(c, rx + 12, bigY + bigH + 34, 19, "Loops until the button is released.", false, DIM, 1, 0, R - rx - 12);
    } else if (m.ask == 4) {
      text(c, L, headY, 27, "Timing", true, PAPER, 1, 0, R - L - 200);
      text(c, L, subY, 18, "Tap one.", false, DIM, 1, 0, R - L);
      button(c, btn, L, bigY, colW, bigH, "macro_mine", "As recorded", Outline);
      text(c, L + 12, bigY + bigH + 34, 19, "Keeps the original gaps between inputs.", false, DIM, 1, 0, colW - 12);
      button(c, btn, rx, bigY, R - rx, bigH, "macro_quick", "Quick", Outline);
      text(c, rx + 12, bigY + bigH + 34, 19, "A fixed short gap. Some games miss inputs this close together.", false, DIM, 1, 0, R - rx - 12);
    } else {
      text(c, L, headY, 27, "Name the macro", true, PAPER, 1, 0, R - L - 200);
      text(c, L, subY, 18, "Save it and it is active once the dashboard is closed.", false, DIM, 1, 0, R - L);
      text(c, L, 250, 34, m.name, true, PAPER, 1, 0, R - L - 180);
      button(c, btn, R - 160, 216, 160, 48, "macro_rename", "Rename", Outline);
      recordedStrip(c, btn, m.tiles, -1, L, R, 290, 96, 86, 8, 0, 26);
      recordedSave(c, btn, m, R);
    }
  }

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.status.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, m.status, true, PAPER, 1, 0, R - L - 28);
  } else if ((m.step == 3 || (m.step == 5 && (m.ask == 2 || (m.ask == 5 && m.sharing > 0)))) && !m.note.empty()) {
    if (m.noteWarn) {
      lamp(c, L, baseY - 14, 14, ALERT);
      text(c, L + 28, baseY, 19, m.note, true, ALERT, 1, 0, R - L - 28);
    } else text(c, L, baseY, 19, m.note, false, PAPER, 1, 0, R - L);
  } else if (m.step == 0 && updateLine(c, btn, L, R, baseY)) {  // not while it's counting down, recording or choosing
  } else if (m.step == 0 && m.canRecord) {
    text(c, L, baseY, 19, "Macros don't run while the dashboard is open. Close it and press the button.", false, DIM, 1, 0, R - L);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- guided walkthroughs
std::string guideKey(const GuideModel& m) {
  std::string k = std::to_string((int)m.tab) + "|" + m.game + "|" + std::to_string((int)m.live) + "|" + m.title + "|" + m.sub + std::to_string(m.subWarn) + "|" + m.step + "|" +
                  std::to_string(m.pictures) + std::to_string(m.advanced) + "|" + m.bar + "|" + m.foot + std::to_string(m.footLive) + "|" + m.status + std::to_string(m.statusWarn) +
                  std::to_string(m.statusGood) + "|fx:" + m.hover + "," + m.down + "|" + std::to_string(int(m.phase * 1000)) + "|" +
                  std::to_string(m.pageNo) + "/" + std::to_string(m.pages) + "|" + std::to_string(m.playing) + "|" + m.chipsLabel + std::to_string(m.stickAxes);
  for (int h = 0; h < 2; ++h) {
    k += m.pic[h] ? "p" : "-";
    for (const GuideRow& r : m.rows[h]) k += r.id + "=" + r.name + "," + r.job + "," + std::to_string((int)r.look) + r.badge + ";";
  }
  for (const auto& l : {&m.cards, &m.choices})
    for (const GuideChoice& c : *l) k += c.id + "=" + c.name + "," + c.where + ";";
  for (const GuideButton& b : m.buttons) k += b.id + "=" + b.text + std::to_string(b.primary) + std::to_string(b.enabled) + ";";
  for (const auto& ch : m.chips) k += ch.id + "=" + ch.text + std::to_string(ch.on) + ";";
  for (const RecordedTile& t : m.tiles) k += t.name + t.hand + std::to_string(t.kind) + std::to_string(t.both) + ";";
  return k;
}

static double flash(double t) { return 0.5 - 0.5 * std::cos(2 * M_PI * t); }

// Rings spreading out from a button: how a button flashes.
static void ripple(cairo_t* c, double x, double y, double t) {
  for (double k : {0.0, 0.5}) {
    const double u = std::fmod(t + k, 1.0), r = 6 + 13 * u;
    set(c, SIGNAL_TEXT, (1 - u) * 0.9);
    cairo_set_line_width(c, 2.5);
    cairo_new_path(c);
    cairo_arc(c, x, y, r, 0, 2 * M_PI);
    cairo_stroke(c);
  }
}

// One hand, bigger than on the full pages: the controller in the middle, its buttons down either side.
static void guideHand(cairo_t* c, std::vector<Button>& btn, const ControllerPicture* pic, const std::vector<GuideRow>& rows, double X0, double W, double y0, double H, double t) {
  const double S = pic ? pic->size() : 240, px = X0 + (W - S) / 2, py = y0 + (H - S) / 2, cellW = (W - S) / 2 - 2, rowH = 48;
  if (pic) {
    cairo_set_source_surface(c, pic->image(), px, py);
    cairo_paint(c);
  }
  std::vector<const GuideRow*> col[2];
  for (const GuideRow& r : rows) {
    if (r.x >= 0) col[r.x < 0.5 ? 0 : 1].push_back(&r);
    else col[col[0].size() <= col[1].size() ? 0 : 1].push_back(&r);
  }
  const int most = std::max(1, int(H / rowH));
  for (int a = 0; a < 2; ++a)
    while (int(col[a].size()) > std::min(most, 6)) {
      auto nearest = std::min_element(col[a].begin(), col[a].end(), [](const GuideRow* p, const GuideRow* q) { return std::fabs(p->x - 0.5) < std::fabs(q->x - 0.5); });
      col[1 - a].push_back(*nearest);
      col[a].erase(nearest);
    }
  struct Spot { double x, y; GuideLook look; };
  std::vector<Spot> spots;
  struct Badge { double x, y; std::string text; bool now; };
  std::vector<Badge> badges;
  for (int a = 0; a < 2; ++a) {
    std::stable_sort(col[a].begin(), col[a].end(), [](const GuideRow* p, const GuideRow* q) { return p->y < q->y; });
    const double top = y0 + (H - col[a].size() * rowH) / 2;
    for (size_t i = 0; i < col[a].size(); ++i) {
      const GuideRow& r = *col[a][i];
      const GuideLook lk = r.look;
      const double cx = a == 0 ? X0 : X0 + W - cellW, cy = top + i * rowH, mid = cy + rowH / 2;
      const bool solid = lk == GuideLook::Armed || lk == GuideLook::Held;
      const bool outlined = lk == GuideLook::Changed || lk == GuideLook::Touched;
      const bool flashing = lk == GuideLook::Pulse || lk == GuideLook::TagPulse;
      const bool yellow = solid || outlined || flashing;
      if (solid) slab(c, cx, cy + 2, cellW, rowH - 4, SIGNAL);
      else if (outlined) frame(c, cx, cy + 2, cellW, rowH - 4, SIGNAL_TEXT, 1, 2);
      else if (lk == GuideLook::TagPulse) frame(c, cx, cy + 2, cellW, rowH - 4, SIGNAL_TEXT, 0.25 + 0.75 * flash(t), 2);
      else if (lk == GuideLook::Pulse) frame(c, cx, cy + 2, cellW, rowH - 4, SIGNAL_TEXT, 0.15 + 0.55 * flash(t), 1.5);
      else if (lk == GuideLook::Tag) frame(c, cx, cy + 2, cellW, rowH - 4, PAPER, 0.45, 1.5);
      if (r.x >= 0) {
        const double ex = px + r.x * S, ey = py + r.y * S, sx = a == 0 ? cx + cellW : cx;
        const bool faded = lk == GuideLook::Faded || lk == GuideLook::Plain;
        set(c, yellow ? SIGNAL_TEXT : PAPER, faded ? 0.35 : yellow ? 0.9 : 0.6);
        cairo_set_line_width(c, solid ? 2.2 : 1.2);
        cairo_move_to(c, sx, mid);
        cairo_line_to(c, ex, ey);
        cairo_stroke(c);
        spots.push_back({ex, ey, lk});
        if (!r.badge.empty()) badges.push_back({ex, ey, r.badge, lk == GuideLook::Held});
      }
      const int align = a == 0 ? 2 : 0;
      const double tx = a == 0 ? cx + cellW - 12 : cx + 14, tw = cellW - 30;
      const RGB ink = solid ? ON_SIGNAL : lk == GuideLook::Faded ? FAINT : PAPER;
      const RGB topInk = solid ? ON_SIGNAL : lk == GuideLook::Faded ? FAINT : DIM;
      const RGB jobInk = lk == GuideLook::Changed ? SIGNAL_TEXT : ink;
      if (r.job.empty()) {
        caps(c, tx, mid + 7, 19, r.name, outlined ? SIGNAL_TEXT : ink, 1, align, 1.2, tw);
      } else if (textW(c, r.job, 17, true) <= tw) {
        label(c, tx, cy + 17, 13, r.name, topInk, align);
        text(c, tx, cy + 38, 19, r.job, true, jobInk, 1, align, tw);
      } else {
        // Too long for one line: two, split where the longer half is shortest.
        std::vector<std::string> words;
        std::string w;
        for (char ch : r.job) {
          if (ch == ' ') { if (!w.empty()) words.push_back(w); w.clear(); }
          else w += ch;
        }
        if (!w.empty()) words.push_back(w);
        std::string l1 = r.job, l2;
        double best = 1e9;
        for (size_t k = 1; k < words.size(); ++k) {
          std::string a1, a2;
          for (size_t j = 0; j < words.size(); ++j) (j < k ? a1 : a2) += (j == 0 || j == k ? "" : " ") + words[j];
          const double m = std::max(textW(c, a1, 15, true), textW(c, a2, 15, true));
          if (m < best) { best = m; l1 = a1; l2 = a2; }
        }
        label(c, tx, cy + 14, 12, r.name, topInk, align);
        text(c, tx, cy + 26.2, 14, l1, true, jobInk, 1, align, tw);
        text(c, tx, cy + 39.8, 14, l2, true, jobInk, 1, align, tw);
      }
      fxOver(c, cx, cy + 2, cellW, rowH - 4, r.id, true, solid, solid ? ON_SIGNAL : INK, a == 0 ? -1 : 1);
      btn.push_back({cx, cy, cellW, rowH, r.id, true});
    }
  }
  for (const Spot& s : spots) {
    const bool solid = s.look == GuideLook::Armed || s.look == GuideLook::Held;
    const bool flashing = s.look == GuideLook::Pulse || s.look == GuideLook::TagPulse;
    if (flashing) ripple(c, s.x, s.y, t);
    if (s.look == GuideLook::Held) ripple(c, s.x, s.y, std::fmod(t * 2, 1.0));
    const bool yellow = solid || flashing || s.look == GuideLook::Changed || s.look == GuideLook::Touched;
    const double dot = solid ? 7 : yellow ? 5.5 : 3.5;
    slab(c, s.x - dot, s.y - dot, dot * 2.4, dot * 2, yellow ? SIGNAL : PAPER, yellow ? 1 : 0.7);
  }
  for (const Badge& b : badges) {
    const double bh = 30, bw = capsW(c, b.text, 20, 3) + 22 + bh * kLean, bx = b.x + 10, by = b.y - bh - 8;
    slab(c, bx, by, bw, bh, b.now ? SIGNAL : INK);
    frame(c, bx, by, bw, bh, b.now ? SIGNAL : SIGNAL_TEXT, 1, 2);
    caps(c, bx + bw / 2, by + bh / 2 + 7, 20, b.text, b.now ? ON_SIGNAL : SIGNAL_TEXT, 1, 1, 3);
  }
}

void drawGuide(Canvas& cv, const GuideModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  set(c, INK);
  cairo_paint(c);
  const double L = 44, R = cv.w - 44, mid = cv.w / 2.0;
  pageHeader(c, btn, cv.w, m.game, m.live, m.tab);

  const double right = m.advanced ? R - 170 : R;
  text(c, L, 144, 28, m.title, true, PAPER, 1, 0, right - L - (m.step.empty() ? 20 : 140));
  if (!m.sub.empty()) {
    double x = L;
    if (m.subWarn) { lamp(c, L, 160, 13, ALERT); x += 26; }
    text(c, x, 173, 18, m.sub, false, m.subWarn ? ALERT : DIM, 1, 0, right - x - 20);
  }
  if (!m.step.empty()) caps(c, right, 144, 17, m.step, DIM, 1, 2);
  if (m.advanced) button(c, btn, R - 150, 116, 150, 44, "guide_advanced", "Advanced", Outline);

  // What the step shows: your controllers, a few big choices, or a list.
  const double top = 188;
  hline(c, L, R, top, LINE);
  const bool tiles = !m.tiles.empty();
  double below = top + 380;
  if (m.pictures) {
    const double H = tiles ? 330 : 380, cw = mid - 12 - L;
    for (int h = 0; h < 2; ++h) guideHand(c, btn, m.pic[h], m.rows[h], h ? mid + 12 : L, cw, top + 2, H - 4, m.phase);
    below = top + H;
    hline(c, L, R, below, LINE);
  } else if (!m.cards.empty()) {
    const double y = top + 40, h = 250, gap = 24, d = h * kLean, each = (R - L + d * (m.cards.size() - 1) - gap * (m.cards.size() - 1)) / m.cards.size();
    for (size_t i = 0; i < m.cards.size(); ++i) {
      const double x = L + i * (each - d + gap);
      frame(c, x, y, each, h, PAPER, 0.75, 2);
      fxOver(c, x, y, each, h, m.cards[i].id);
      text(c, x + d + 30, y + 110, 34, m.cards[i].name, true, PAPER, 1, 0, each - 2 * d - 50);
      text(c, x + d + 22, y + 150, 19, m.cards[i].where, false, DIM, 1, 0, each - 2 * d - 50);
      btn.push_back({x + d / 2, y, each - d, h, m.cards[i].id});
    }
  } else if (!m.choices.empty()) {
    const double gridY = top + 16, h = 62, gap = 6, d = h * kLean, each = (R - L + 2 * d - 2 * 8.0) / 3;
    for (size_t i = 0; i < m.choices.size(); ++i) {
      const int col = int(i % 3), row = int(i / 3);
      const double x = L + col * (each - d + 8), y = gridY + row * (h + gap);
      const GuideChoice& e = m.choices[i];
      frame(c, x, y, each, h, PAPER, 0.7, 2);
      fxOver(c, x, y, each, h, e.id);
      const double tx = x + d + 12, tw = each - 2 * d - 22;
      if (e.where.empty()) text(c, tx, y + 39, 21, e.name, true, PAPER, 1, 0, tw);
      else {
        text(c, tx, y + 29, 20, e.name, true, PAPER, 1, 0, tw);
        label(c, tx, y + 50, 13, e.where, DIM);
      }
      btn.push_back({x + d / 2, y, each - d, h, e.id});
    }
  }

  // Along the bottom: a macro's steps, what's picked, the parts of a stick, and the step's buttons.
  double y = below + 12;
  if (tiles) recordedStrip(c, btn, m.tiles, m.playing, L, R - 440, below + 12, 104, 64, 8);
  const double barH = 58;
  if (!m.bar.empty()) {
    slab(c, L, y, R - L, barH, SIGNAL);
    caps(c, L + 28, y + 38, 22, m.bar, ON_SIGNAL, 1, 0, 1.4, R - L - 130 - 170.0 * m.buttons.size());
    double x = R - 20;
    for (const GuideButton& b : m.buttons) {
      const double w = std::max(130.0, capsW(c, upper(b.text), 18, 1.4) + 50);
      x -= w;
      button(c, btn, x, y + 8, w, barH - 16, b.id, b.text, OnSignal, b.enabled);
      x -= 10;
    }
    y += barH + 10;
  } else if (!m.buttons.empty()) {
    const double h = 50, by = tiles ? below + 18 : std::max(y, 600.0);
    double x = R;
    for (const GuideButton& b : m.buttons) {
      const double w = std::max(150.0, capsW(c, upper(b.text), 19, 1.4) + 56);
      x -= w;
      button(c, btn, x, by, w, h, b.id, b.text, b.primary ? Primary : Outline, b.enabled);
      x -= 12;
    }
  }
  if (!m.chips.empty()) {
    const double chipY = std::max(y, 640.0), chipH = 40, switchW = 290;
    const bool ways = std::any_of(m.chips.begin(), m.chips.end(), [](const BindModel::Chip& ch) { return ch.id.find("north") != std::string::npos; });
    const double lw = label(c, L, chipY + 26, 16, m.chipsLabel);
    const double x0 = L + lw + 16, x1 = R - (ways ? switchW + 24 : 0);
    std::vector<Segment> list;
    for (const BindModel::Chip& ch : m.chips) list.push_back({ch.id, ch.text, ch.on, true});
    segments(c, btn, x0, chipY, std::min(x1 - x0, 112.0 * list.size()), chipH, list, 16);
    if (ways) {
      const double sw = label(c, R - switchW, chipY + 26, 16, "Names");
      segments(c, btn, R - switchW + sw + 14, chipY, switchW - sw - 14, chipH, {{"guide_dirs_compass", "N E S W", !m.stickAxes, true}, {"guide_dirs_axes", "Y+ X+", m.stickAxes, true}}, 16);
    }
  }
  if (m.pages > 1) {
    const std::string where = "Page " + std::to_string(m.pageNo + 1) + " of " + std::to_string(m.pages);
    const double py = 606, w = capsW(c, upper(where), 16, 1.2);
    button(c, btn, L, py, 44, 36, "guide_page_prev", "", Outline);
    caps(c, L + 22, py + 24, 18, "<", PAPER, 1, 1, 0);
    caps(c, L + 60, py + 24, 16, where, PAPER, 1, 0, 1.2);
    button(c, btn, L + 76 + w, py, 44, 36, "guide_page_next", "", Outline);
    caps(c, L + 98 + w, py + 24, 18, ">", PAPER, 1, 1, 0);
  }

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.status.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, m.status, true, PAPER, 1, 0, R - L - 28);
  } else if (!m.footLive && updateLine(c, btn, L, R, baseY)) {  // "Live in game" after a change still comes first
  } else if (!m.foot.empty()) {
    double x = L;
    if (m.footLive) { lamp(c, L, baseY - 14, 14, LIVE); x += 28; }
    text(c, x, baseY, 19, m.foot, m.footLive, m.footLive ? PAPER : DIM, 1, 0, R - x);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- in-headset panel
std::string panelKey(const PanelModel& m) {
  std::string k = m.header + "|" + m.progress + "|" + m.chip + "|" + m.text + "|" + m.status + std::to_string(m.warn) + std::to_string(m.note) +
                  std::to_string(m.match);
  for (auto& kv : m.keys) k += "|" + kv.first + "=" + kv.second;
  return k;
}

// The leaning plate the in-headset panels sit on. Its left and right edges slope, so lines of text start further
// in the higher up they are: panelLeft and panelRight give the margins at a height.
static void panelPlate(Canvas& cv, RGB acc) {
  cairo_t* c = cv.c;
  cv.clear();
  slab(c, 0, 0, cv.w, cv.h, INK, 0.95);
  frame(c, 0, 0, cv.w, cv.h, LINE, 1, 2);
  cairo_save(c);
  leanPath(c, 0, 0, cv.w, cv.h);
  cairo_clip(c);
  box(c, 0, 0, cv.w, 8, acc);
  cairo_restore(c);
}
static double panelLeft(const Canvas& cv, double y) { return 30 + (cv.h - y) * kLean; }
static double panelRight(const Canvas& cv, double y) { return cv.w - 30 - y * kLean; }

void drawPanel(Canvas& cv, const PanelModel& m) {
  cairo_t* c = cv.c;
  RGB acc = m.warn ? ALERT : m.match ? PAPER : SIGNAL;
  panelPlate(cv, acc);

  caps(c, panelLeft(cv, 54), 54, 21, m.header, m.warn ? ALERT : PAPER, 1, 0, 1.8);
  if (!m.progress.empty()) caps(c, panelRight(cv, 54), 54, 21, m.progress, DIM, 1, 2, 1.8);

  // the one instruction, with the controller input as a key on the left
  double row = 126, L = panelLeft(cv, row - 12), R = panelRight(cv, row - 12);
  double chipH = 48, chipD = chipH * kLean, chipW = 0, gap = 16, tsize = 34;
  if (!m.chip.empty()) chipW = capsW(c, upper(m.chip), 22, 1.6) + 32 + chipD;
  double maxText = R - L - (chipW > 0 ? chipW + gap : 0);
  while (textW(c, m.text, tsize, true) > maxText && tsize > 18) tsize -= 1;
  double x0 = L;
  if (chipW > 0) {
    slab(c, x0, row - 36, chipW, chipH, acc);
    caps(c, x0 + chipW / 2, row - 4, 22, m.chip, m.warn || m.match ? INK : ON_SIGNAL, 1, 1, 1.6);
    x0 += chipW + gap;
  }
  text(c, x0, row, tsize, m.text, true, PAPER);

  double sy = 184, sl = panelLeft(cv, sy - 8);
  if (!m.status.empty()) {
    const bool strong = m.warn || m.note;
    text(c, sl, sy, 23, m.status, strong, m.warn ? ALERT : m.note ? acc : PAPER, strong ? 1 : 0.8, 0, panelRight(cv, sy - 8) - sl);
  }

  // what the other buttons do, along the bottom
  double ry = cv.h - 72;
  hline(c, ry < 0 ? 0 : (cv.h - ry) * kLean + 2, cv.w - ry * kLean - 2, ry);
  double fy = cv.h - 54, fx = panelLeft(cv, fy + 17);
  for (const auto& kv : m.keys) {
    double kh = 34, kw = capsW(c, upper(kv.first), 17, 1.2) + 20 + kh * kLean;
    frame(c, fx, fy, kw, kh, PAPER, 0.6, 2);
    caps(c, fx + kw / 2, fy + 23, 17, kv.first, PAPER, 1, 1, 1.2);
    double lw = text(c, fx + kw + 8, fy + 23, 18, kv.second, false, DIM);
    fx += kw + 8 + lw + 26;
  }
}

void drawMessage(Canvas& cv, const std::string& title, const std::string& sub, bool good) {
  cairo_t* c = cv.c;
  panelPlate(cv, good ? LIVE : DIM);
  const double y = cv.h / 2.0, L = panelLeft(cv, y), R = panelRight(cv, y);
  double tx = L;
  if (good) {
    slab(c, L, y - 58, 66, 54, LIVE);
    check(c, L + 21, y - 45, 26, INK);
    tx = L + 84;
  }
  text(c, tx, y - 16, 34, title, true, PAPER, 1, 0, R - tx);
  text(c, tx, y + 34, 22, sub, false, DIM, 1, 0, R - tx);
}

void drawIcon(Canvas& cv) {
  cv.clear();
  markTile(cv.c, 0, 0, cv.w, cv.h);
}
void drawIcon(Canvas& cv, Accent a) {
  const Accent was = g_accent;
  setAccent(a);
  drawIcon(cv);
  setAccent(was);
}

// ---------------------------------------------------------------- the Update page
std::string updateKey(const UpdateModel& m) {
  return m.game + "|" + std::to_string(int(m.live)) + "|" + m.current + "|" + m.latest + "|" +
         std::to_string(m.needed) + m.why + "|" + std::to_string(int(m.step)) + std::to_string(m.windows) + std::to_string(int(m.autoStart)) + "|" + m.error + "|fx:" + m.hover + "," + m.down;
}

// Words broken into lines that fit, at most a few of them, the last one cut short if there's more.
static std::vector<std::string> wrapped(cairo_t* c, const std::string& words, double size, double maxW, size_t most) {
  std::vector<std::string> lines;
  std::string line, word;
  std::istringstream in(words);
  while (in >> word) {
    const std::string next = line.empty() ? word : line + " " + word;
    if (textW(c, next, size, false) <= maxW) { line = next; continue; }
    if (!line.empty()) lines.push_back(line);
    line = word;
    if (lines.size() == most) break;
  }
  if (!line.empty() && lines.size() < most) lines.push_back(line);
  if (lines.size() == most && in >> word) lines.back() += " ...";
  return lines;
}

void drawUpdate(Canvas& cv, const UpdateModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Update);

  const bool done = m.step == UpdateModel::Installed;
  const std::string setup = "UTMTFTM-Setup-" + m.latest + ".exe";
  const std::string load = m.autoStart == AutoStart::Off ? "Restart SteamVR when ready, then open UTMTFTM " + m.latest + "." : "Restart SteamVR when ready, and " + m.latest + " loads with it.";

  // Windows, after the button: what to do on the desktop, in place of what's new.
  // Download hands the installer itself to the web browser, rather than the release's page.
  if (m.windows && m.step == UpdateModel::Opened) {
    text(c, L, 138, 27, m.error.empty() ? "Sent to the web browser" : "The web browser did not open", true, PAPER);
    text(c, L, 164, 18, "Check the desktop. SteamVR's dashboard can show it too.", false, DIM, 1, 0, R - L);
    hline(c, L, R, 208);
    const std::string steps[3] = {"The web browser downloads " + setup + ".", "Open it and click through. SteamVR can stay open.",
                                  load};
    for (int i = 0; i < 3; ++i) {
      const double sy = 262 + i * 76.0;
      frame(c, L, sy - 34, 48, 48, SIGNAL_TEXT, 1, 2);
      caps(c, L + 24, sy, 24, std::to_string(i + 1), SIGNAL_TEXT, 1, 1, 0);
      text(c, L + 72, sy - 2, 22, steps[i], i == 1, PAPER, 1, 0, R - L - 72);
    }
    const double by = 572, bh = 64;
    hline(c, L, R, by - 16);
    button(c, btn, L, by, 300, bh, "update_close", "Done", Primary);
    button(c, btn, L + 320, by, 300, bh, "update_go", "Open it again", Outline);
    text(c, L + 650, by + 26, 17, "Nothing came up? It's on GitHub:", false, DIM, 1, 0, R - L - 650);
    text(c, L + 650, by + 50, 17, "github.com/RxVreality/UTMTFTM, Releases.", false, DIM, 1, 0, R - L - 650);
    hline(c, L, R, 700);
    const double baseY = 734;
    if (!m.error.empty()) {
      lamp(c, L, baseY - 14, 14, ALERT);
      text(c, L + 28, baseY, 20, m.error, true, PAPER, 1, 0, R - L - 28);
    } else {
      text(c, L, baseY, 19, "UTMTFTM doesn't download or run the installer itself. Open it from the browser's downloads, as for the first install.", false, DIM, 1, 0, R - L);
    }
    g_hover = g_down = nullptr;
    return;
  }

  text(c, L, 138, 27, done ? "UTMTFTM " + m.latest + " is installed" : m.needed ? "Update UTMTFTM to keep it working" : "UTMTFTM " + m.latest + " is ready", true, PAPER);
  text(c, L, 164, 18, done ? "SteamVR uses it from its next start. Settings, layouts and macros are kept."
                      : m.windows ? "You have " + m.current + ". Settings, layouts and macros are kept."
                                  : "You have " + m.current + ". It takes about a minute. Settings, layouts and macros are kept.",
       false, DIM, 1, 0, R - L);

  double y = 200;
  if (m.needed && !done) {
    slab(c, L, y, R - L, 54, RAISED);
    lamp(c, L + 18, y + 20, 14, ALERT);
    text(c, L + 48, y + 34, 20, m.why.empty() ? "The latest release lists this version as no longer working correctly." : m.why, true, PAPER, 1, 0, R - L - 66);
    y += 70;
  }
  hline(c, L, R, y + 8);
  label(c, L, y + 44, 16, "What's new in " + m.latest);
  const std::vector<std::string> lines = wrapped(c, m.summary.empty() ? "See the release page on GitHub." : m.summary, 21, R - L, m.needed ? 6 : 8);
  for (size_t i = 0; i < lines.size(); ++i) text(c, L, y + 82 + i * 30.0, 21, lines[i], false, PAPER, 1, 0, R - L);

  // One thing to do. What happens next is said under it, before it happens.
  const double by = 572, bh = 64;
  hline(c, L, R, by - 16);
  if (done) {
    lamp(c, L, by + 22, 16, LIVE);
    text(c, L + 32, by + 38, 22, load, true, PAPER, 1, 0, R - L - 290);
    button(c, btn, R - 240, by, 240, bh, "update_close", "Done", Outline);
  } else if (m.windows) {
    button(c, btn, L, by, 380, bh, "update_go", !m.error.empty() ? "Try again" : "Download", m.needed ? Danger : Primary);
    button(c, btn, L + 400, by, 220, bh, "update_close", "Not now", Outline);
    text(c, L + 650, by + 26, 17, "The web browser downloads the installer.", false, DIM, 1, 0, R - L - 650);
    text(c, L + 650, by + 50, 17, "Open it on the desktop. SteamVR can stay open.", false, DIM, 1, 0, R - L - 650);
  } else {
    const bool busy = m.step == UpdateModel::Downloading || m.step == UpdateModel::Installing;
    const std::string go = m.step == UpdateModel::Downloading ? "Downloading..." : m.step == UpdateModel::Installing ? "Installing..." : !m.error.empty() ? "Try again" : "Update now";
    button(c, btn, L, by, 380, bh, "update_go", go, m.needed ? Danger : Primary, !busy);
    button(c, btn, L + 400, by, 220, bh, "update_close", "Not now", Outline, !busy);
    const std::string after = "SteamVR keeps running. Restart SteamVR or the headset to load the new version.";
    text(c, L + 650, by + 26, 17, after.substr(0, after.find('.') + 1), false, DIM, 1, 0, R - L - 650);
    text(c, L + 650, by + 50, 17, after.substr(after.find('.') + 2), false, DIM, 1, 0, R - L - 650);
  }

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.error.empty() && !done) {
    lamp(c, L, baseY - 14, 14, ALERT);
    text(c, L + 28, baseY, 20, m.error, true, PAPER, 1, 0, R - L - 28);
  } else {
    text(c, L, baseY, 19, "Asks GitHub's public releases API for the newest version at start and every six hours. No account, nothing else sent.", false, DIM, 1, 0, R - L);
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- lying-down page
std::string lieKey(const LieModel& m) {
  return m.game + "|" + std::to_string((int)m.live) + "|" + std::to_string(m.on) + std::to_string((int)m.show) + std::to_string(m.standing) + "," +
         std::to_string(m.eyeCm) + std::to_string(m.facePending) + std::to_string(m.frame) +
         "|" + m.status + std::to_string(m.statusWarn) + std::to_string(m.statusGood) + "|" + updateNoteKey() + "|fx:" + m.hover + "," + m.down;
}

// A thick line with round ends: bodies, arms and legs in the picture.
static void limb(cairo_t* c, double x0, double y0, double x1, double y1, double w, RGB k, double a = 1) {
  set(c, k, a);
  cairo_set_line_width(c, w);
  cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
  cairo_move_to(c, x0, y0);
  cairo_line_to(c, x1, y1);
  cairo_stroke(c);
  cairo_set_line_cap(c, CAIRO_LINE_CAP_BUTT);
}
static void disc(cairo_t* c, double x, double y, double r, RGB k) {
  set(c, k);
  cairo_new_sub_path(c);
  cairo_arc(c, x, y, r, 0, 2 * 3.14159265358979);
  cairo_fill(c);
}
static void dashed(cairo_t* c, double x0, double y0, double x1, double y1, RGB k, double a = 1) {
  const double d[2] = {8, 7};
  set(c, k, a);
  cairo_set_line_width(c, 2);
  cairo_set_dash(c, d, 2, 0);
  cairo_move_to(c, x0, y0);
  cairo_line_to(c, x1, y1);
  cairo_stroke(c);
  cairo_set_dash(c, nullptr, 0, 0);
}
// An arrow in the accent: which way "straight ahead" is.
static void aheadArrow(cairo_t* c, double x0, double y0, double x1, double y1) {
  const double dx = x1 - x0, dy = y1 - y0, n = std::sqrt(dx * dx + dy * dy), ux = dx / n, uy = dy / n, head = 16;
  limb(c, x0, y0, x1 - ux * head * 0.8, y1 - uy * head * 0.8, 5, SIGNAL_TEXT);
  set(c, SIGNAL_TEXT);
  cairo_move_to(c, x1, y1);
  cairo_line_to(c, x1 - ux * head - uy * head * 0.6, y1 - uy * head + ux * head * 0.6);
  cairo_line_to(c, x1 - ux * head + uy * head * 0.6, y1 - uy * head - ux * head * 0.6);
  cairo_close_path(c);
  cairo_fill(c);
}

// What it does, as a picture: you lying on a bed in your room looking at the ceiling, and you upright in the game looking
// ahead. The accent arrow is straight ahead in both. The game's floor is beyond your feet in the room, under you in the game.
static void lieScene(cairo_t* c, double x, double y, double w, double h, bool standing) {
  const double half = w / 2, bot = y + h - 46;
  // ---- in your room
  const double rx = x + 30, rw = half - 56;
  dashed(c, rx, y + 34, rx + rw, y + 34, DIM, 0.8);
  label(c, rx + rw, y + 26, 13, "Ceiling", DIM, 2);
  const double bedY = bot - 26;
  slab(c, rx, bedY, rw * 0.84, 22, FAINT);
  const double hx = rx + 26, hy = bedY - 20;  // the head on the pillow
  limb(c, hx + 20, hy + 6, hx + rw * 0.44, hy + 8, 16, PAPER);         // body
  limb(c, hx + rw * 0.44, hy + 8, hx + rw * 0.74, hy + 10, 12, PAPER);  // legs
  limb(c, hx + rw * 0.20, hy + 2, hx + rw * 0.34, hy - 4, 9, PAPER);   // an arm resting on the chest
  disc(c, hx, hy, 15, PAPER);
  slab(c, hx - 13, hy - 22, 26, 9, PAPER);                              // the headset, facing up
  aheadArrow(c, hx, hy - 30, hx, y + 50);
  // the game's floor: beyond your feet
  const double gx = rx + rw * 0.94;
  dashed(c, gx, y + 74, gx, bedY + 22, SIGNAL_TEXT, 0.9);
  label(c, gx + 4, y + 66, 13, "Game floor", SIGNAL_TEXT, 2);
  caps(c, x + half / 2, y + h - 16, 15, "In the room", DIM, 1, 1, 1.6);
  // ---- between
  set(c, PAPER, 0.8);
  cairo_set_line_width(c, 3);
  cairo_move_to(c, x + half - 8, y + h / 2 - 22);
  cairo_line_to(c, x + half + 8, y + h / 2 - 8);
  cairo_line_to(c, x + half - 8, y + h / 2 + 6);
  cairo_stroke(c);
  // ---- in the game
  const double gx0 = x + half + 26, gw = half - 52;
  hline(c, gx0, gx0 + gw, bot, SIGNAL_TEXT, 0.9, 3);
  label(c, gx0 + gw, bot - 10, 13, "Floor", SIGNAL_TEXT, 2);
  const double px = gx0 + gw * 0.30;
  double py;
  if (standing) {
    py = bot - 150;  // the head
    limb(c, px, py + 18, px, py + 92, 16, PAPER);
    limb(c, px, py + 92, px - 10, bot - 6, 12, PAPER);
    limb(c, px, py + 92, px + 10, bot - 6, 12, PAPER);
    limb(c, px, py + 34, px + 26, py + 74, 9, PAPER);
  } else {
    py = bot - 112;
    const double hip = bot - 44;
    slab(c, px - 22, hip + 8, 48, bot - hip - 8, FAINT);  // a seat
    limb(c, px, py + 18, px, hip, 16, PAPER);
    limb(c, px, hip, px + 40, hip, 12, PAPER);
    limb(c, px + 40, hip, px + 44, bot - 6, 12, PAPER);
    limb(c, px, py + 34, px + 30, py + 62, 9, PAPER);
  }
  disc(c, px, py, 15, PAPER);
  slab(c, px + 7, py - 12, 11, 22, PAPER);
  aheadArrow(c, px + 30, py, gx0 + gw, py);
  label(c, gx0 + gw, py - 16, 13, "Straight ahead", SIGNAL_TEXT, 2);
  caps(c, x + half + half / 2, y + h - 16, 15, "In the game", DIM, 1, 1, 1.6);
}

// Your height in the game: sitting or standing, and a few centimetres either way.
static void lieHeight(cairo_t* c, std::vector<Button>& btn, const LieModel& m, double L, double R, double y) {
  const double lw = label(c, L, y + 34, 16, "Height in the game");
  const double sx = L + lw + 20;
  segments(c, btn, sx, y, 330, 54, {{"lie_sit", "Sitting", !m.standing, true}, {"lie_stand", "Standing", m.standing, true}}, 20);
  const double bw = 54, px = R - bw, ax = px - 170;
  label(c, ax - 18, y + 34, 16, "Eye height", DIM, 2);
  const bool canDown = m.eyeCm > 90, canUp = m.eyeCm < 200;
  btn.push_back({ax, y, bw, 54, "lie_cm_m", canDown});
  frame(c, ax, y, bw, 54, canDown ? PAPER : FAINT, canDown ? 0.7 : 0.5, 2);
  fxOver(c, ax, y, bw, 54, "lie_cm_m", canDown);
  glyph(c, ax + bw / 2 - 2, y + 27, 9, Glyph::Down, canDown ? PAPER : FAINT);
  text(c, (ax + bw + px) / 2, y + 37, 26, fmt("%.2f", m.eyeCm / 100.0) + " m", true, PAPER, 1, 1);
  btn.push_back({px, y, bw, 54, "lie_cm_p", canUp});
  frame(c, px, y, bw, 54, canUp ? PAPER : FAINT, canUp ? 0.7 : 0.5, 2);
  fxOver(c, px, y, bw, 54, "lie_cm_p", canUp);
  glyph(c, px + bw / 2 - 2, y + 27, 9, Glyph::Up, canUp ? PAPER : FAINT);
}

// The line along the bottom: what it's doing now, in words.
static void lieStatus(cairo_t* c, std::vector<Button>& btn, const LieModel& m, double L, double R, double baseY) {
  if (!m.status.empty()) {
    lamp(c, L, baseY - 14, 14, m.statusWarn ? ALERT : m.statusGood ? LIVE : SIGNAL);
    text(c, L + 28, baseY, 20, m.status, true, PAPER, 1, 0, R - L - 28);
    return;
  }
  const std::string recenter = m.frame ? "hold the Steam button" : "recenter";
  std::string st;
  RGB lampK = PAPER;
  switch (m.show) {
    case LieShow::Off: break;
    case LieShow::WaitUpright: st = "Waiting for you to lie down. Then " + recenter + ", and the game turns to match."; lampK = SIGNAL; break;
    case LieShow::WaitLying:
      st = m.facePending ? "Close this menu and the game turns to match."
                         : "Lying down: " + recenter + " or tap Face forward, and the game turns to match.";
      lampK = SIGNAL;
      break;
    case LieShow::On:
      st = m.facePending ? "Close this menu to face forward again from the current position."
                         : "On. To go back, sit up and " + recenter + ", or switch it off.";
      lampK = LIVE;
      break;
    case LieShow::StandAside: st = "Streaming from a PC: the PC's UTMTFTM handles this. Switch it on there."; lampK = SIGNAL; break;
    case LieShow::NeedsRestart: st = "The loaded driver is an older version. Restart SteamVR to load the new one."; lampK = ALERT; break;
    case LieShow::NoHead: st = "Headset tracking lost."; lampK = DIM; break;
    case LieShow::RoomView: st = "Room view is open, so the game is shown upright. It turns back when room view closes."; lampK = SIGNAL; break;
    // Over Steam Link the Frame places the PC's panels in your real room, so the game can't stay turned under them.
    case LieShow::FrameDash: st = "The game is shown upright while this menu is open. It turns back when the menu closes."; lampK = SIGNAL; break;
  }
  if (st.empty()) {
    if (updateLine(c, btn, L, R, baseY)) return;
    text(c, L, baseY, 19, "Off. Games see the room as it is.", false, DIM, 1, 0, R - L);
    return;
  }
  lamp(c, L, baseY - 14, 14, lampK);
  text(c, L + 28, baseY, 20, st, true, PAPER, 1, 0, R - L - 28);
}

void drawLie(Canvas& cv, const LieModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Lie);
  const std::string recenter = m.frame ? "Hold the Steam button to recenter" : "Recenter as you normally do";

  // The full page: the picture, the switch and how to use it, your height.
  const double titleW = text(c, L, 138, 27, "Lying down mode", true, PAPER);
  wordTag(c, L + titleW + 18, 116, 86, "Alpha");  // lying down is alpha, on both versions
  text(c, L, 164, 18, "Rotates every tracked pose, headset included, so lying on your back reads as sitting up in the game. Intended for play without walking around.", false, DIM, 1, 0, R - L);
  const double py = 190, ph = 292, pw = 540;
  lieScene(c, L, py, pw, ph, m.standing);

  const double cx = L + pw + 40;
  segments(c, btn, cx, py, R - cx, 64, {{"lie_off", "Off", !m.on, true}, {"lie_on", "On", m.on, true}}, 24);
  const std::string steps[3] = {"Switch it on.", "Lie down the way you will play.", recenter + "."};
  for (int i = 0; i < 3; ++i) {
    const double sy = py + 112 + i * 44;
    slab(c, cx, sy - 24, 36, 32, m.on && i == 0 ? SIGNAL : RAISED);
    caps(c, cx + 17, sy - 1, 18, std::to_string(i + 1), m.on && i == 0 ? ON_SIGNAL : PAPER, 1, 1, 0);
    text(c, cx + 52, sy, 19, steps[i], false, PAPER, 1, 0, R - cx - 52);
  }
  text(c, cx, py + 262, 17, "Wrong heading? Repeat step 3.", false, DIM, 1, 0, R - cx - 260);
  button(c, btn, R - 240, py + 234, 240, 56, "lie_face", m.facePending ? "On close" : "Face forward", m.on && !m.facePending ? Primary : Outline, m.on);
  hline(c, L, R, 506);
  lieHeight(c, btn, m, L, R, 526);
  text(c, L, 616, 18, "Sit up and recenter to go back to normal, or switch it off. Head movement works as usual.", false, DIM, 1, 0, R - L);
  text(c, L, 643, 18, "Games that read body movement may report no motion. Most games are unaffected.", false, DIM, 1, 0, R - L);
  // Room view lays the cameras over a scan of your room from where SteamVR thinks your head is, so turned, it bends.
  text(c, L, 670, 18, "While room view is open, the game goes back upright so the room looks right.", false, DIM, 1, 0, R - L);
  hline(c, L, R, 700);
  lieStatus(c, btn, m, L, R, 734);
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- settings
std::string settingsKey(const SettingsModel& m) {
  return m.game + "|" + std::to_string(int(m.live)) + "|" + std::to_string(m.uiVolume) + "|" + std::to_string(int(m.autoStart)) + "|" + m.status +
         std::to_string(m.statusGood) + "|" + updateNoteKey() + "|fx:" + m.hover + "," + m.down;
}

void drawSettings(Canvas& cv, const SettingsModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Settings);
  text(c, L, 138, 27, "Settings", true, PAPER);
  text(c, L, 164, 18, "These apply to every game.", false, DIM, 1, 0, R - L);
  hline(c, L, R, 196, LINE);

  // UI sound: one short tick each time something on this page is tapped. Off unless set.
  const double y = 214;
  caps(c, L, y + 24, 19, "UI sound", PAPER, 1, 0, 1.6);
#ifndef _WIN32
  // The Frame has no way to play it yet (platform_linux.cpp), so no slider that would do nothing.
  text(c, L, y + 52, 17, "The Steam Frame version has no UI sound yet. On Windows it is a short tick each time you tap something here.", false, DIM, 1, 0, R - L);
  (void)m.uiVolume;
#else
  text(c, L, y + 52, 17, "A short tick each time you tap something here. Played through Windows' default audio device.", false, DIM, 1, 0, R - L);
  const double fy = y + 72, fh = 56, ty = fy + 26;
  // A slider like Decaf's strength: Off at the left, 100% at the right, tapped or dragged.
  text(c, L, ty + 10, 28, m.uiVolume ? std::to_string(m.uiVolume) + "%" : "Off", true, PAPER);
  const double x0 = L + 150, x1 = R - 24;
  const auto at = [&](int pct) { return x0 + (x1 - x0) * pct / 100.0; };
  const int pct = std::max(0, std::min(100, m.uiVolume));
  hline(c, x0, x1, ty, LINE, 1, 6);
  hline(c, x0, at(pct), ty, SIGNAL, 1, 6);
  for (int t = 0; t <= 100; t += 25) {
    set(c, DIM, 0.7);
    cairo_set_line_width(c, 1.5);
    cairo_move_to(c, at(t), ty + 8);
    cairo_line_to(c, at(t) - 10 * kLean, ty + 18);
    cairo_stroke(c);
  }
  label(c, x0, fy + 56, 14, "Off", DIM);
  label(c, x1, fy + 56, 14, "100%", DIM, 2);
  const double kw = 20, kh = 38;
  const bool lit = m.down == "ui_volume" || m.hover == "ui_volume";
  slab(c, at(pct) - kw / 2, ty - kh / 2, kw, kh, lit ? SIGNAL : PAPER);
  btn.push_back({x0 - 14, fy, x1 - x0 + 28, fh, "ui_volume"});
#endif

  // UTMTFTM itself: Restart and Close, side by side.
#ifndef _WIN32
  const double ay = 310;
#else
  const double ay = 388;
#endif
  hline(c, L, R, ay - 18, LINE);
  caps(c, L, ay + 24, 19, "This app", PAPER, 1, 0, 1.6);
  text(c, L, ay + 52, 17, "Restart closes UTMTFTM and opens it again, in a few seconds. Close asks first.", false, DIM, 1, 0, R - L);
  button(c, btn, L, ay + 74, 220, 56, "settings_restart", "Restart", Outline);
  button(c, btn, L + 232, ay + 74, 220, 56, "settings_close", "Close", Outline);

  // Whether SteamVR opens it, and what to do when it doesn't. People looked for this here rather than in SteamVR's settings.
  const double sy = ay + 166;
  const bool on = m.autoStart == AutoStart::On, known = m.autoStart != AutoStart::Unknown;
  hline(c, L, R, sy - 18, LINE);
  caps(c, L, sy + 24, 19, "Start with SteamVR", PAPER, 1, 0, 1.6);
  text(c, L, sy + 52, 17, !known ? "SteamVR doesn't have UTMTFTM on its list, so it can't open it by itself. Installing UTMTFTM again adds it."
                          : on ? "UTMTFTM opens by itself each time SteamVR starts."
                               : "UTMTFTM stays closed until you open it. Until then, games don't get their hand offsets, macros or live button changes.",
       false, DIM, 1, 0, R - L);
  segments(c, btn, L, sy + 74, 300, 56, {{"autostart_on", "On", on, known}, {"autostart_off", "Off", known && !on, known}});
  text(c, L + 330, sy + 97, 17, "To open it yourself:", false, DIM, 1, 0, R - L - 330);
  text(c, L + 330, sy + 121, 17, m.frame ? "tap + on the dashboard's bar and choose UTMTFTM." : "choose UTMTFTM in the Windows Start menu, or run utmtftm.exe.", false, DIM, 1, 0, R - L - 330);

  hline(c, L, R, 700);
  const double baseY = 734;
  if (!m.status.empty()) {
    if (m.statusGood) lamp(c, L, baseY - 13, 14, LIVE);
    text(c, L + (m.statusGood ? 26 : 0), baseY, 19, m.status, true, PAPER, 1, 0, R - L - 26);
  } else if (!updateLine(c, btn, L, R, baseY)) {
#ifdef _WIN32
    text(c, L, baseY, 19, "Saved on this PC. Windows only for now: the Steam Frame has no UI sound yet.", false, DIM, 1, 0, R - L);
#else
    text(c, L, baseY, 19, "Saved on this headset.", false, DIM, 1, 0, R - L);
#endif
  }
  g_hover = g_down = nullptr;
}

// ---------------------------------------------------------------- close or restart
std::string quitKey(const QuitModel& m) {
  return "quit|" + m.game + "|" + std::to_string(int(m.live)) + std::to_string(m.frame) + std::to_string(int(m.autoStart)) + "|" + m.status + "|fx:" + m.hover + "," + m.down;
}

void drawQuit(Canvas& cv, const QuitModel& m, std::vector<Button>& btn) {
  btn.clear();
  g_hover = &m.hover;
  g_down = &m.down;
  cairo_t* c = cv.c;
  fit::drop(c); set(c, INK); cairo_paint(c);
  const double L = 44, R = cv.w - 44;
  pageHeader(c, btn, cv.w, m.game, m.live, DashPage::Quit);
  text(c, L, 150, 32, "Close UTMTFTM?", true, PAPER, 1, 0, R - L);
  text(c, L, 180, 18, "Your offsets, macros and settings are saved.", false, DIM, 1, 0, R - L);
  hline(c, L, R, 206, LINE);

  // What really happens: the driver keeps applying the last offsets and Decaf it was given, whichever game comes next, and
  // main.cpp's exit switches the button hook (macros, rewired buttons) and lying down off.
  caps(c, L, 244, 19, "While it's closed", PAPER, 1, 0, 1.6);
  if (m.live == LiveState::Live) {
    text(c, L, 274, 20, "The hand offsets in use now stay on, whatever you play next.", false, PAPER, 1, 0, R - L);
    text(c, L, 302, 20, "Macros, live button changes and lying down stop.", false, PAPER, 1, 0, R - L);
  } else if (m.live == LiveState::NextLaunch) {  // no driver: the offsets are in the games' own binding files
    text(c, L, 274, 20, "Hand offsets already set up for a game stay.", false, PAPER, 1, 0, R - L);
    text(c, L, 302, 20, "Macros and lying down stop.", false, PAPER, 1, 0, R - L);
  } else {
    text(c, L, 274, 20, "Games you start don't get their hand offsets, macros or live button changes.", false, PAPER, 1, 0, R - L);
    text(c, L, 302, 20, "Lying down stops.", false, PAPER, 1, 0, R - L);
  }
  hline(c, L, R, 330, LINE);

  caps(c, L, 368, 19, "To open it again", PAPER, 1, 0, 1.6);
  text(c, L, 398, 20, m.frame ? "Tap + on the dashboard's bar and choose UTMTFTM." : "Choose UTMTFTM in the Windows Start menu, or run utmtftm.exe.", false, PAPER, 1, 0, R - L);
  if (m.autoStart == AutoStart::On) text(c, L, 426, 20, "It also starts by itself the next time SteamVR starts.", false, PAPER, 1, 0, R - L);
  else if (m.autoStart == AutoStart::Off) text(c, L, 426, 20, "It won't start by itself: Start with SteamVR is off in Settings.", false, PAPER, 1, 0, R - L);
  hline(c, L, R, 454, LINE);

  // Three the same size, with Restart and Close next to each other.
  const double gap = 14, w = (R - L - 2 * gap) / 3, y = 484, h = 72;
  button(c, btn, L, y, w, h, "quit_stay", "Keep it open", Outline);
  button(c, btn, L + w + gap, y, w, h, "quit_restart", "Restart", Outline);
  button(c, btn, L + 2 * (w + gap), y, w, h, "quit_close", "Close", Danger);
  text(c, L + w + gap + w / 2, y + h + 30, 17, "Closes it and opens it again.", false, DIM, 1, 1, w - 16);

  hline(c, L, R, 700);
  if (!m.status.empty()) text(c, L, 734, 19, m.status, true, ALERT, 1, 0, R - L);
  g_hover = g_down = nullptr;
}

void fitCheckOn(bool on, bool fatal) { fit::state().on = on; fit::state().fatal = fatal; }
int fitViolations() { return fit::state().violations; }
int fitPictures() { return fit::state().pictures; }

}  // namespace fh
