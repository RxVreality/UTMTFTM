#pragma once
// Click sounds for the dashboard: a short tick on a button, a slightly lower one on a tab, two rising notes when something is
// switched on or locked in, and a soft low one for a greyed-out button that can't do anything now.
//
// Made to cost nothing while nobody is clicking: there are no sound files and nothing is loaded at start. The first click
// builds that sound from a few lines of maths (40 to 90 ms, about 3.5 to 8 KB) and hands it to Windows to play in the
// background. Between clicks no audio device, thread or timer of ours is running. Measured on a test PC, 5 December 2026
// (silent samples through the same call): about 1.3 ms of this program's processor time per click and 6.6 ms in Windows'
// own audio service, and 0.00 ms in the 10 seconds after.
//
// Windows only for now: platform::playWav does nothing on the Steam Frame. UTMTFTM_NO_SOUND=1 turns it off.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "platform.h"

namespace fh {
namespace uisound {

enum class Kind { Click, Tab, Confirm, Unavailable };

constexpr int kRate = 44100;      // samples a second, mono, 16 bit
constexpr double kPeak = 0.22;    // of full scale, about -13 dB: quiet on purpose, Windows' volume sets the rest

// Which sound a tap on this button makes.
inline Kind kindFor(const std::string& id, bool enabled) {
  if (!enabled) return Kind::Unavailable;
  const auto starts = [&](const char* p) { return id.rfind(p, 0) == 0; };
  const auto ends = [&](const char* s) {
    const size_t n = std::strlen(s);
    return id.size() >= n && id.compare(id.size() - n, n, s) == 0;
  };
  if (starts("page_") || starts("decaf_part_")) return Kind::Tab;
  if (ends("_on") || id == "macro_save" || id == "macro_ask_next" || id == "drift_check" || id == "update_go") return Kind::Confirm;
  return Kind::Click;
}

// The setting: on unless UTMTFTM_NO_SOUND is set to something other than 0.
inline bool enabledFrom(const char* value) { return !(value && *value && std::strcmp(value, "0") != 0); }
inline bool enabled() {
  static const bool on = enabledFrom(std::getenv("UTMTFTM_NO_SOUND"));
  return on;
}

// For tests only, and only before the first play: 0 makes every sound silence, so a test can time the whole path
// without anything coming out of a speaker.
inline double& gain() {
  static double g = 1.0;
  return g;
}
inline void setGain(double g) { gain() = g; }

struct Part { double freq, level; };

// A few sine partials with a fast decay: a 1 ms attack, an exponential fall (tauMs), a 4 ms release so it ends on silence,
// an optional glide of the pitch to this fraction of itself, and an optional half-millisecond noise tick at the start.
inline std::vector<double> tone(std::initializer_list<Part> parts, double ms, double tauMs, double glide = 0, double snap = 0) {
  const int n = int(kRate * ms / 1000);
  std::vector<double> out;
  out.resize(size_t(n));
  std::vector<double> phase(parts.size(), 0.0);
  uint32_t seed = 12345;
  const double twoPi = 6.283185307179586;
  for (int i = 0; i < n; ++i) {
    const double t = double(i) / kRate;
    const double env = std::exp(-t * 1000 / tauMs);
    const double attack = std::min(1.0, i / (kRate * 0.001));
    const double release = std::min(1.0, (n - i) / (kRate * 0.004));
    double s = 0;
    size_t k = 0;
    for (const Part& p : parts) {
      const double f = glide > 0 ? p.freq * (1 + (glide - 1) * (double(i) / n)) : p.freq;
      phase[k] += twoPi * f / kRate;
      s += p.level * std::sin(phase[k]);
      ++k;
    }
    if (snap > 0 && i < kRate * 0.0005) {
      seed = (seed * 1103515245u + 12345u) & 0x7FFFFFFFu;
      s += snap * ((double(seed) / 0x7FFFFFFF) * 2 - 1);
    }
    out[size_t(i)] = s * env * attack * release;
  }
  return out;
}

// The sound as samples between -1 and 1, scaled so its loudest point is kPeak times the gain.
inline std::vector<double> samples(Kind k, double g = 1.0) {
  std::vector<double> s;
  switch (k) {
    case Kind::Click: s = tone({{2200, 1.0}, {4400, 0.25}}, 40, 7, 0, 0.5); break;
    case Kind::Tab: s = tone({{1500, 1.0}, {2250, 0.6}}, 60, 11); break;
    case Kind::Confirm: {
      s = tone({{1200, 1.0}}, 34, 9);
      const std::vector<double> second = tone({{1800, 1.0}}, 46, 11);
      s.insert(s.end(), second.begin(), second.end());
      break;
    }
    case Kind::Unavailable: s = tone({{260, 1.0}, {520, 0.2}}, 90, 20, 0.78); break;
  }
  double peak = 0;
  for (double v : s) peak = std::max(peak, std::fabs(v));
  const double scale = peak > 0 ? kPeak * g / peak : 0;
  for (double& v : s) v *= scale;
  return s;
}

// The sound as a whole WAV file in memory: what Windows plays.
inline std::vector<uint8_t> wav(Kind k, double g = 1.0) {
  const std::vector<double> s = samples(k, g);
  const uint32_t bytes = uint32_t(s.size() * 2);
  std::vector<uint8_t> out(44 + bytes);
  const auto put32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) out[at + size_t(i)] = uint8_t(v >> (8 * i)); };
  const auto put16 = [&](size_t at, uint16_t v) { out[at] = uint8_t(v); out[at + 1] = uint8_t(v >> 8); };
  std::memcpy(&out[0], "RIFF", 4); put32(4, 36 + bytes);
  std::memcpy(&out[8], "WAVEfmt ", 8); put32(16, 16);
  put16(20, 1); put16(22, 1); put32(24, kRate); put32(28, kRate * 2); put16(32, 2); put16(34, 16);
  std::memcpy(&out[36], "data", 4); put32(40, bytes);
  for (size_t i = 0; i < s.size(); ++i) put16(44 + i * 2, uint16_t(int16_t(std::lround(std::max(-1.0, std::min(1.0, s[i])) * 32767))));
  return out;
}

// Plays the sound for a tap. Each sound is built the first time it's wanted and kept: Windows plays from that memory
// after this returns, so it has to stay where it is.
inline void play(Kind k) {
  if (!enabled()) return;
  static std::vector<uint8_t> cache[4];
  std::vector<uint8_t>& w = cache[int(k)];
  if (w.empty()) w = wav(k, gain());
  platform::playWav(w.data());
}

}  // namespace uisound
}  // namespace fh
