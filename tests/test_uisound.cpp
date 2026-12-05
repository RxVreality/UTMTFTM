// The click sounds: the sound data, which tap gets which sound, and what a tap costs. The cost is timed with every sample
// at zero (setGain(0)), so the whole path runs, device and all, and nothing comes out of a speaker.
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

int main(int argc, char** argv) {
  using uisound::Kind;
  const Kind kinds[4] = {Kind::Click, Kind::Tab, Kind::Confirm, Kind::Unavailable};
  const double wantMs[4] = {40, 60, 80, 90};
  const char* names[4] = {"click", "tab", "confirm", "unavailable"};

  // each sound is a proper WAV, the right length, quiet, and starts and ends on silence
  size_t total = 0;
  for (int i = 0; i < 4; ++i) {
    const std::vector<uint8_t> w = uisound::wav(kinds[i]);
    const size_t n = (w.size() - 44) / 2;
    total += w.size();
    CHECK(w.size() > 44 && std::memcmp(&w[0], "RIFF", 4) == 0 && std::memcmp(&w[8], "WAVEfmt ", 8) == 0 && std::memcmp(&w[36], "data", 4) == 0, "%s is a WAV", names[i]);
    CHECK(le32(w, 4) == w.size() - 8 && le32(w, 40) == w.size() - 44, "%s's header sizes agree with its length", names[i]);
    CHECK(le32(w, 24) == uisound::kRate && w[22] == 1 && w[34] == 16, "%s is mono, 16 bit at the sample rate", names[i]);
    CHECK(std::fabs(double(n) / uisound::kRate * 1000 - wantMs[i]) < 1.0, "%s is %.0f ms long, not %.1f", names[i], wantMs[i], double(n) / uisound::kRate * 1000);
    int peak = 0;
    for (size_t j = 0; j < n; ++j) peak = std::max(peak, std::abs(int(pcm(w, j))));
    CHECK(peak > 0.20 * 32767 && peak <= 0.221 * 32767, "%s peaks at %.3f of full scale: quiet, but there", names[i], peak / 32767.0);
    CHECK(pcm(w, 0) == 0 && std::abs(int(pcm(w, n - 1))) <= 2, "%s starts and ends on silence (%d, %d)", names[i], pcm(w, 0), pcm(w, n - 1));
    const std::vector<uint8_t> quiet = uisound::wav(kinds[i], 0);
    bool allZero = true;
    for (size_t j = 0; j < n; ++j) allZero = allZero && pcm(quiet, j) == 0;
    CHECK(allZero, "%s at gain 0 is silence", names[i]);
    CHECK(uisound::wav(kinds[i]) == w, "%s comes out the same every time", names[i]);
  }
  CHECK(total < 32 * 1024, "all four sounds together are %zu bytes", total);
  if (argc > 1) {  // the files the app really plays, to listen to or compare
    for (int i = 0; i < 4; ++i) {
      const std::vector<uint8_t> w = uisound::wav(kinds[i]);
      FILE* f = std::fopen((std::string(argv[1]) + "/" + names[i] + ".wav").c_str(), "wb");
      if (f) { std::fwrite(w.data(), 1, w.size(), f); std::fclose(f); }
    }
  }
  printf("the four sounds: %zu bytes together\n", total);

  // which tap gets which sound
  CHECK(uisound::kindFor("page_bindings", true) == Kind::Tab && uisound::kindFor("page_lie", true) == Kind::Tab, "the tabs");
  CHECK(uisound::kindFor("decaf_part_sticks", true) == Kind::Tab, "Decaf's own two pages count as tabs");
  CHECK(uisound::kindFor("lie_on", true) == Kind::Confirm && uisound::kindFor("drift_on", true) == Kind::Confirm, "switching something on");
  CHECK(uisound::kindFor("macro_save", true) == Kind::Confirm && uisound::kindFor("update_go", true) == Kind::Confirm, "saving and updating");
  CHECK(uisound::kindFor("lie_off", true) == Kind::Click && uisound::kindFor("place_left", true) == Kind::Click && uisound::kindFor("close", true) == Kind::Click, "everything else is a click");
  CHECK(uisound::kindFor("y:right/input/a", true) == Kind::Click && uisound::kindFor("g:left/input/grip", true) == Kind::Click, "a controller's button is a click");
  CHECK(uisound::kindFor("lie_on", false) == Kind::Unavailable && uisound::kindFor("page_lie", false) == Kind::Unavailable, "a greyed-out button is always the soft low one");

  // the setting
  CHECK(uisound::enabledFrom(nullptr) && uisound::enabledFrom("") && uisound::enabledFrom("0"), "on unless told otherwise");
  CHECK(!uisound::enabledFrom("1") && !uisound::enabledFrom("yes"), "UTMTFTM_NO_SOUND=1 turns it off");

  // what a tap costs, with the volume at zero: 30 taps 50 ms apart, then a second of nothing
  uisound::setGain(0);
  const auto t0 = std::chrono::steady_clock::now();
  uisound::play(Kind::Click);
  const double firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  platform::sleepMs(100);
  const double c0 = platform::cpuSeconds();
  double worstMs = 0;
  for (int i = 0; i < 30; ++i) {
    const auto a = std::chrono::steady_clock::now();
    uisound::play(kinds[i % 4]);
    worstMs = std::max(worstMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count());
    platform::sleepMs(50);
  }
  const double c1 = platform::cpuSeconds();
  platform::sleepMs(1000);
  const double c2 = platform::cpuSeconds();
  const double perTapMs = (c1 - c0) * 1000 / 30, idleMs = (c2 - c1) * 1000;
  printf("a tap: first call %.2f ms, slowest after that %.2f ms, %.2f ms of this program's processor time each; %.2f ms of it in the second after the last\n", firstMs, worstMs, perTapMs, idleMs);
  CHECK(firstMs < 50, "the first tap holds the dashboard up %.1f ms", firstMs);
  CHECK(worstMs < 5, "a later tap holds the dashboard up %.1f ms", worstMs);
  CHECK(perTapMs < 15, "a tap costs %.1f ms of processor time", perTapMs);
  CHECK(idleMs < 5, "a second after the last tap it still uses %.1f ms", idleMs);

  printf("test_uisound: %d checks, %d failures\n", checks, fails);
  return fails ? 1 : 0;
}
