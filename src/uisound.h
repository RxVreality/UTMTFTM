#pragma once
// The dashboard's tap sound: one short tick for every tap, at the UI volume set on the Settings page. Off by default:
// one input gets one sound, and nothing unless asked.
//
// Made to cost nothing while nobody is tapping: there's no sound file, and with the volume at Off nothing is built or
// loaded at all. Otherwise the first tap builds the tick from a few lines of maths (40 ms, 3.5 KB) and hands it to Windows to
// play in the background. Between taps no audio device, thread or timer of ours is running. Measured on a Windows PC,
// 5 December 2026 (silent samples through the same call): the first tap about 5 ms, later ones about 0.2 ms, and nothing in
// the second after.
//
// Windows only for now: platform::playWav does nothing on the Steam Frame.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "platform.h"

namespace fh {
namespace uisound {

constexpr int kRate = 44100;      // samples a second, mono, 16 bit
constexpr double kMaxPeak = 0.45; // of full scale at 100%, about -7 dB. 70% is about -13 dB, the first level tried

// The UI volume, 0 (Off) to 100 percent.
inline int& volumeRef() {
  static int v = 0;
  return v;
}
inline void setVolume(int pct) { volumeRef() = std::clamp(pct, 0, 100); }
inline int volume() { return volumeRef(); }

// How loud the tick peaks at a volume: a square law, so the steps sound even.
inline double peakAt(int pct) {
  const double f = std::clamp(pct, 0, 100) / 100.0;
  return kMaxPeak * f * f;
}

// For tests only: 0 makes the tick silence at any volume, so a test can time the whole path, device and all, without
// anything coming out of a speaker.
inline double& testGain() {
  static double g = 1.0;
  return g;
}

struct Part { double freq, level; };

// A few sine partials with a fast decay: a 1 ms attack, an exponential fall (tauMs), a 4 ms release so it ends on silence,
// and an optional half-millisecond noise tick at the start.
inline std::vector<double> tone(std::initializer_list<Part> parts, double ms, double tauMs, double snap = 0) {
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
      phase[k] += twoPi * p.freq / kRate;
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

// The tick as samples between -1 and 1, its loudest point at the volume's peak.
inline std::vector<double> samples(int pct, double gain = 1.0) {
  std::vector<double> s = tone({{2200, 1.0}, {4400, 0.25}}, 40, 7, 0.5);
  double peak = 0;
  for (double v : s) peak = std::max(peak, std::fabs(v));
  const double scale = peak > 0 ? peakAt(pct) * gain / peak : 0;
  for (double& v : s) v *= scale;
  return s;
}

// The tick as a whole WAV file in memory: what Windows plays.
inline std::vector<uint8_t> wav(int pct, double gain = 1.0) {
  const std::vector<double> s = samples(pct, gain);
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

// Plays the tick for a tap, at the UI volume. At Off it returns before anything is built or loaded. Each volume's tick is
// built the first time it's wanted and kept: Windows plays from that memory after this returns, so it has to stay put.
inline void play() {
  const int pct = volume();
  if (pct <= 0) return;
  static std::vector<uint8_t> cache[101];
  std::vector<uint8_t>& w = cache[pct];
  if (w.empty()) w = wav(pct, testGain());
  platform::playWav(w.data());
}

}  // namespace uisound
}  // namespace fh
