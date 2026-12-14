// The tap sound: the sound data at each UI volume, Off meaning nothing at all, and what a tap costs. The cost is timed with
// every sample at zero (testGain 0), so the whole path runs, device and all, and nothing comes out of a speaker.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

#include "../src/platform.h"
#include "../src/uisound.h"

using namespace fh;
static int checks = 0, fails = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d  %s  ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t le32(const std::vector<uint8_t>& b, size_t at) { return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24; }
static int16_t pcm(const std::vector<uint8_t>& b, size_t i) { return int16_t(uint16_t(b[44 + i * 2]) | uint16_t(b[45 + i * 2]) << 8); }
static double peakOf(const std::vector<uint8_t>& w) {
  int p = 0;
  for (size_t j = 0; j < (w.size() - 44) / 2; ++j) p = std::max(p, std::abs(int(pcm(w, j))));
  return p / 32767.0;
}

int main(int argc, char** argv) {
  // off unless set
  CHECK(uisound::volume() == 0, "the UI volume starts at Off");

  // one sound: a proper WAV, 40 ms, starting and ending on silence
  const std::vector<uint8_t> w = uisound::wav(70);
  const size_t n = (w.size() - 44) / 2;
  CHECK(w.size() > 44 && std::memcmp(&w[0], "RIFF", 4) == 0 && std::memcmp(&w[8], "WAVEfmt ", 8) == 0 && std::memcmp(&w[36], "data", 4) == 0, "it's a WAV");
  CHECK(le32(w, 4) == w.size() - 8 && le32(w, 40) == w.size() - 44, "its header sizes agree with its length");
  CHECK(le32(w, 24) == uisound::kRate && w[22] == 1 && w[34] == 16, "mono, 16 bit at the sample rate");
  CHECK(std::fabs(double(n) / uisound::kRate * 1000 - 40) < 1.0, "40 ms long, not %.1f", double(n) / uisound::kRate * 1000);
  CHECK(pcm(w, 0) == 0 && std::abs(int(pcm(w, n - 1))) <= 2, "starts and ends on silence (%d, %d)", pcm(w, 0), pcm(w, n - 1));
  CHECK(w.size() < 4 * 1024, "%zu bytes", w.size());

  // the volume: Off is silence, each step is louder than the one before, 100% stays well clear of full scale
  CHECK(peakOf(uisound::wav(0)) == 0, "Off is silence");
  double last = 0;
  for (int pct : {25, 50, 75, 100}) {
    const double p = peakOf(uisound::wav(pct));
    CHECK(p > last, "%d%% is louder than the step below (%.3f after %.3f)", pct, p, last);
    CHECK(std::fabs(p - uisound::peakAt(pct)) < 0.001, "%d%% peaks where it should (%.3f, not %.3f)", pct, p, uisound::peakAt(pct));
    last = p;
  }
  CHECK(last <= 0.451, "100%% peaks at %.3f of full scale", last);
  CHECK(std::fabs(uisound::peakAt(70) - 0.22) < 0.01, "70%% is about the first level tried (%.3f)", uisound::peakAt(70));
  uisound::setVolume(150);
  CHECK(uisound::volume() == 100, "a volume past 100 is 100");
  uisound::setVolume(-5);
  CHECK(uisound::volume() == 0, "and below 0 is Off");

  if (argc > 1) {  // the files the app really plays, to listen to or compare
    for (int pct : {25, 50, 75, 100}) {
      const std::vector<uint8_t> f = uisound::wav(pct);
      FILE* out = std::fopen((std::string(argv[1]) + "/tick_" + std::to_string(pct) + ".wav").c_str(), "wb");
      if (out) { std::fwrite(f.data(), 1, f.size(), out); std::fclose(out); }
    }
  }

  // what a tap costs. At Off: nothing, not even loading the audio library. Then with the volume up and every sample at zero:
  // 30 taps 50 ms apart, then a second of nothing.
  uisound::setVolume(0);
  const auto o0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 100; ++i) uisound::play();
  const double offUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - o0).count() / 100;
  CHECK(offUs < 5, "a tap at Off costs %.2f microseconds", offUs);

  uisound::testGain() = 0;
  uisound::setVolume(50);
  const auto t0 = std::chrono::steady_clock::now();
  uisound::play();
  const double firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  platform::sleepMs(100);
  const double c0 = platform::cpuSeconds();
  double worstMs = 0;
  for (int i = 0; i < 30; ++i) {
    const auto a = std::chrono::steady_clock::now();
    uisound::play();
    worstMs = std::max(worstMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count());
    platform::sleepMs(50);
  }
  const double c1 = platform::cpuSeconds();
  platform::sleepMs(1000);
  const double c2 = platform::cpuSeconds();
  const double perTapMs = (c1 - c0) * 1000 / 30, idleMs = (c2 - c1) * 1000;
  printf("a tap: at Off %.2f us; first call %.2f ms, slowest after that %.2f ms, %.2f ms of this program's processor time each; %.2f ms in the second after the last\n",
         offUs, firstMs, worstMs, perTapMs, idleMs);
  CHECK(firstMs < 50, "the first tap holds the dashboard up %.1f ms", firstMs);
  CHECK(worstMs < 5, "a later tap holds the dashboard up %.1f ms", worstMs);
  CHECK(perTapMs < 15, "a tap costs %.1f ms of processor time", perTapMs);
  CHECK(idleMs < 5, "a second after the last tap it still uses %.1f ms", idleMs);

  printf("test_uisound: %d checks, %d failures\n", checks, fails);
  return fails ? 1 : 0;
}
