// driver_utmtftm: a SteamVR add-on with no devices of its own. It sits between SteamVR's device drivers and
// SteamVR itself and moves the two hand controllers' poses by the offsets the overlay publishes in
// live.shm (see live.h). Every game then sees the moved controller, live, whichever API it uses,
// and nothing is loaded inside the game.
//
// It hooks IVRServerDriverHost::TrackedDevicePoseUpdated, the call every driver reports poses through. That
// runs at the tracking rate for every device, so unchanged offsets come from a per-thread cache checked
// against the shared sequence number: no allocation, no file I/O and no locks on that path.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <share.h>
#define FH_EXPORT __declspec(dllexport)
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <filesystem>
#define FH_EXPORT __attribute__((visibility("default")))
#endif

#include <openvr_driver.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../decaf.h"
#include "../drift.h"
#include "../live.h"
#include "../vrlinkdash.h"
#include "vrpaths.h"

namespace {

// Cleared when the driver shuts down, while another driver's thread may still be reporting a pose.
std::atomic<fhlive::DriverChannel*> g_ch{nullptr};

#ifdef _WIN32
int lastError() { return int(GetLastError()); }
void spinPause() { YieldProcessor(); }

std::wstring dataDir() {
  wchar_t b[MAX_PATH];
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", b, MAX_PATH);
  return (n && n < MAX_PATH ? std::wstring(b) : std::wstring(L".")) + L"\\UTMTFTM";
}

FILE* openLog() {
  std::wstring d = dataDir();
  CreateDirectoryW(d.c_str(), nullptr);
  return _wfsopen((d + L"\\driver.log").c_str(), L"a", _SH_DENYNO);
}

fhlive::Shared* mapShared() {
  std::wstring d = dataDir();
  CreateDirectoryW(d.c_str(), nullptr);
  HANDLE f = CreateFileW((d + L"\\live.shm").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return nullptr;
  HANDLE map = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, sizeof(fhlive::Shared), nullptr);
  CloseHandle(f);
  if (!map) return nullptr;
  void* v = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(fhlive::Shared));
  CloseHandle(map);
  return static_cast<fhlive::Shared*>(v);
}

bool writeSlot(void** slot, void* value) {
  DWORD old;
  if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
  *slot = value;
  VirtualProtect(slot, sizeof(void*), old, &old);
  return true;
}
#else
int lastError() { return errno; }
void spinPause() {
#if defined(__aarch64__)
  __asm__ __volatile__("yield");
#endif
}

FILE* openLog() {
  std::error_code ec;
  std::filesystem::create_directories(fhlive::linuxDataDir(), ec);
  return fopen((fhlive::linuxDataDir() + "/driver.log").c_str(), "a");
}

fhlive::Shared* mapShared() {
  std::error_code ec;
  std::filesystem::create_directories(fhlive::linuxDataDir(), ec);
  int f = open((fhlive::linuxDataDir() + "/live.shm").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (f < 0) return nullptr;
  struct stat st {};
  if (fstat(f, &st) != 0 || (st.st_size < off_t(sizeof(fhlive::Shared)) && ftruncate(f, sizeof(fhlive::Shared)) != 0)) {
    close(f);
    return nullptr;
  }
  void* v = mmap(nullptr, sizeof(fhlive::Shared), PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
  close(f);
  return v == MAP_FAILED ? nullptr : static_cast<fhlive::Shared*>(v);
}

// What the memory holding addr is allowed to do right now. Unlike VirtualProtect, mprotect doesn't say what it was.
int protectionOf(const void* addr) {
  int prot = PROT_READ;  // what a vtable normally is, if the kernel's list can't be read
  FILE* f = fopen("/proc/self/maps", "r");
  if (!f) return prot;
  char line[512];
  while (fgets(line, sizeof line, f)) {
    unsigned long long lo, hi;
    char r, w, x;
    if (sscanf(line, "%llx-%llx %c%c%c", &lo, &hi, &r, &w, &x) != 5) continue;
    if (reinterpret_cast<uintptr_t>(addr) < lo || reinterpret_cast<uintptr_t>(addr) >= hi) continue;
    prot = (r == 'r' ? PROT_READ : 0) | (w == 'w' ? PROT_WRITE : 0) | (x == 'x' ? PROT_EXEC : 0);
    break;
  }
  fclose(f);
  return prot;
}

bool writeSlot(void** slot, void* value) {
  const int prot = protectionOf(slot);
  const uintptr_t page = reinterpret_cast<uintptr_t>(slot) & ~(uintptr_t(sysconf(_SC_PAGESIZE)) - 1);
  void* start = reinterpret_cast<void*>(page);
  if (!(prot & PROT_WRITE) && mprotect(start, size_t(sysconf(_SC_PAGESIZE)), prot | PROT_WRITE) != 0) return false;
  __atomic_store_n(slot, value, __ATOMIC_RELEASE);  // another CPU may be calling through it, and must see the whole pointer
  if (!(prot & PROT_WRITE)) mprotect(start, size_t(sysconf(_SC_PAGESIZE)), prot);
  return true;
}
#endif

void logf(const char* fmt, ...) {
  static FILE* f = nullptr;
  if (!f) f = openLog();
  if (!f) return;
  va_list a;
  va_start(a, fmt);
  vfprintf(f, fmt, a);
  va_end(a);
  fputs("\n", f);
  fflush(f);
}

// The mapping stays until SteamVR exits: another driver's thread could be part way through a pose when this one shuts down.
void closeShared() { g_ch.store(nullptr, std::memory_order_release); }

const fhlive::DeviceOffset kIdentity = {{0, 0, 0}, {0, 0, 0, 1}};

bool isIdentity(const fhlive::DeviceOffset& o) {
  return std::fabs(o.pos[0]) < 1e-6f && std::fabs(o.pos[1]) < 1e-6f && std::fabs(o.pos[2]) < 1e-6f && std::fabs(std::fabs(o.rot[3]) - 1.f) < 1e-6f;
}

// Whatever is in the shared file, SteamVR never gets a broken pose from here. False if it can't be used.
// Written so a NaN fails every comparison.
bool usable(fhlive::DeviceOffset& o) {
  const float n2 = o.rot[0] * o.rot[0] + o.rot[1] * o.rot[1] + o.rot[2] * o.rot[2] + o.rot[3] * o.rot[3];
  if (!(n2 > 0.25f && n2 < 4.f)) return false;
  for (float p : o.pos) if (!(std::fabs(p) < 5.f)) return false;
  if (std::fabs(n2 - 1.f) > 1e-4f) {
    const float n = std::sqrt(n2);
    for (float& q : o.rot) q /= n;
  }
  return true;
}

// Tell the overlay what's in the poses from here on, so it can work out where the controller really is.
void publishApplied(fhlive::DriverChannel* ch, const fhlive::DeviceOffset o[2]) {
  static std::atomic_flag busy = ATOMIC_FLAG_INIT;
  if (busy.test_and_set(std::memory_order_acquire)) return;
  fhlive::seqWriteBegin(ch->appliedSeq);
  memcpy(ch->applied, o, sizeof(fhlive::DeviceOffset) * 2);
  fhlive::seqWriteEnd(ch->appliedSeq);
  busy.clear(std::memory_order_release);
}

struct OffsetCache {
  uint32_t seq = 1;  // odd: never matches a published sequence
  uint32_t device[2] = {fhlive::kNoDevice, fhlive::kNoDevice};
  bool on[2] = {false, false};
  fhlive::DeviceOffset o[2];
};
thread_local OffsetCache t_cache;

void refreshCache(fhlive::DriverChannel* ch, OffsetCache& c) {
  for (int tries = 0; tries < 8; ++tries) {
    uint32_t s0 = ch->seq.load(std::memory_order_acquire);
    if (s0 & 1) { spinPause(); continue; }
    uint32_t magic = ch->magic, dev[2] = {ch->device[0], ch->device[1]};
    fhlive::DeviceOffset o[2];
    memcpy(o, ch->want, sizeof o);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (ch->seq.load(std::memory_order_acquire) != s0) continue;  // the overlay got in: read again
    bool valid = magic == fhlive::kDriverMagic;
    for (int h = 0; h < 2; ++h) {
      c.device[h] = valid ? dev[h] : fhlive::kNoDevice;
      if (!usable(o[h])) o[h] = kIdentity;
      c.on[h] = valid && !isIdentity(o[h]);
      c.o[h] = c.on[h] ? o[h] : kIdentity;
    }
    c.seq = s0;
    publishApplied(ch, c.o);
    return;
  }
  // Still contended: keep the offsets from last time rather than letting the hand jump.
}

vr::HmdQuaternion_t qmul(const vr::HmdQuaternion_t& a, const vr::HmdQuaternion_t& b) {
  vr::HmdQuaternion_t r;
  r.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
  r.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
  r.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
  r.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
  return r;
}

void qrot(const vr::HmdQuaternion_t& q, const double v[3], double out[3]) {
  const double cx = q.y * v[2] - q.z * v[1], cy = q.z * v[0] - q.x * v[2], cz = q.x * v[1] - q.y * v[0];
  out[0] = v[0] + 2 * (q.w * cx + q.y * cz - q.z * cy);
  out[1] = v[1] + 2 * (q.w * cy + q.z * cx - q.x * cz);
  out[2] = v[2] + 2 * (q.w * cz + q.x * cy - q.y * cx);
}

// A rotation the way SteamVR reads it. Some drivers leave a rotation they don't use as all zeros (the null headset's
// world-from-driver, seen on the real SteamVR, 29 November), and SteamVR takes that as no rotation at all. So do we:
// multiplied in as it is, a zero wipes out whatever it's combined with, a hand's offset or the lying-down turn.
vr::HmdQuaternion_t realQ(const vr::HmdQuaternion_t& q) {
  const double n = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
  if (!(n > 0.25)) return {1, 0, 0, 0};
  return q;
}

// ---------------------------------------------------------------- placing a hand (live.h, DragChannel)
// A rigid transform in doubles: rotation w x y z, then translation.
struct Rig {
  vr::HmdQuaternion_t q{1, 0, 0, 0};
  double t[3] = {0, 0, 0};
};
Rig compose(const Rig& a, const Rig& b) {
  Rig r;
  r.q = qmul(a.q, b.q);
  qrot(a.q, b.t, r.t);
  for (int i = 0; i < 3; ++i) r.t[i] += a.t[i];
  return r;
}
Rig inverse(const Rig& a) {
  Rig r;
  r.q = {a.q.w, -a.q.x, -a.q.y, -a.q.z};
  qrot(r.q, a.t, r.t);
  for (double& x : r.t) x = -x;
  return r;
}
// The controller itself, in SteamVR's raw tracking space, before any offset: world * pose * driverFromHead.
Rig trueOf(const vr::DriverPose_t& p) {
  Rig world, pose, head;
  world.q = realQ(p.qWorldFromDriverRotation);
  pose.q = realQ(p.qRotation);
  head.q = realQ(p.qDriverFromHeadRotation);
  for (int i = 0; i < 3; ++i) {
    world.t[i] = p.vecWorldFromDriverTranslation[i];
    pose.t[i] = p.vecPosition[i];
    head.t[i] = p.vecDriverFromHeadTranslation[i];
  }
  return compose(compose(world, pose), head);
}
fhlive::DeviceOffset offsetOf(const Rig& r) {
  fhlive::DeviceOffset o;
  for (int i = 0; i < 3; ++i) o.pos[i] = float(r.t[i]);
  o.rot[0] = float(r.q.x); o.rot[1] = float(r.q.y); o.rot[2] = float(r.q.z); o.rot[3] = float(r.q.w);
  return o;
}
Rig rigOf(const fhlive::DeviceOffset& o) {
  Rig r;
  r.q = {o.rot[3], o.rot[0], o.rot[1], o.rot[2]};
  for (int i = 0; i < 3; ++i) r.t[i] = o.pos[i];
  return r;
}

std::atomic<fhlive::DragChannel*> g_drag{nullptr};
struct DragCache {
  uint32_t seq = 1;  // odd: never matches
  bool active = false;
  int held = -1, by = -1;
  Rig start;          // the held hand's offset when it was grabbed
  bool haveK = false;
  Rig k;              // held true * offset = holder true * k, fixed on the held hand's first pose after the grab
};
thread_local DragCache t_drag;
void refreshDrag(fhlive::DragChannel* ch, DragCache& c) {
  for (int tries = 0; tries < 8; ++tries) {
    const uint32_t s0 = ch->seq.load(std::memory_order_acquire);
    if (s0 & 1) { spinPause(); continue; }
    const uint32_t active = ch->active, held = ch->held, by = ch->by;
    fhlive::DeviceOffset start = ch->start;
    std::atomic_thread_fence(std::memory_order_acquire);
    if (ch->seq.load(std::memory_order_acquire) != s0) continue;
    c.seq = s0;
    c.active = active == 1 && held < 2 && by < 2 && held != by && usable(start);
    c.held = c.active ? int(held) : -1;
    c.by = c.active ? int(by) : -1;
    c.start = rigOf(start);
    c.haveK = false;
    return;
  }
}
// Each hand's latest report while a hand is held, smoothed if Decaffeinate's on but before any offset, for the other to ride on.
struct Latest {
  std::atomic_flag busy = ATOMIC_FLAG_INIT;
  vr::DriverPose_t pose{};
  uint64_t at = 0;  // steady clock, microseconds. 0: none yet
};
Latest g_latest[2];
uint64_t nowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
void keepLatest(int hand, const vr::DriverPose_t& p) {
  Latest& l = g_latest[hand];
  if (l.busy.test_and_set(std::memory_order_acquire)) return;
  l.pose = p;
  l.at = nowUs();
  l.busy.clear(std::memory_order_release);
}
bool latestOf(int hand, vr::DriverPose_t& out) {
  Latest& l = g_latest[hand];
  if (l.busy.test_and_set(std::memory_order_acquire)) return false;
  const bool fresh = l.at && nowUs() - l.at < 100000;  // a holding hand that's gone quiet for 0.1 s isn't followed
  if (fresh) out = l.pose;
  l.busy.clear(std::memory_order_release);
  return fresh;
}

// device' = world * pose * driverFromHead * offset. Only the last transform changes, so SteamVR's prediction
// and velocities keep working as if the controller were simply built with the hand in that place.
void applyOffset(vr::DriverPose_t& p, const fhlive::DeviceOffset& o) {
  const double v[3] = {o.pos[0], o.pos[1], o.pos[2]};
  const vr::HmdQuaternion_t head = realQ(p.qDriverFromHeadRotation);
  double t[3];
  qrot(head, v, t);
  for (int i = 0; i < 3; ++i) p.vecDriverFromHeadTranslation[i] += t[i];
  vr::HmdQuaternion_t r;
  r.w = o.rot[3]; r.x = o.rot[0]; r.y = o.rot[1]; r.z = o.rot[2];
  p.qDriverFromHeadRotation = qmul(head, r);
}

// The controller itself: world * pose * driverFromHead, with no offset in it. The overlay reads this while
// placing, because what it publishes changes the poses it would otherwise be reading back.
void publishTrue(fhlive::DriverChannel* ch, int hand, const vr::DriverPose_t& p) {
  double inPose[3], inWorld[3];
  const vr::HmdQuaternion_t world = realQ(p.qWorldFromDriverRotation), pose = realQ(p.qRotation);
  qrot(pose, p.vecDriverFromHeadTranslation, inPose);
  for (int i = 0; i < 3; ++i) inPose[i] += p.vecPosition[i];
  qrot(world, inPose, inWorld);
  const vr::HmdQuaternion_t q = qmul(qmul(world, pose), realQ(p.qDriverFromHeadRotation));
  fhlive::DeviceOffset o;
  for (int i = 0; i < 3; ++i) o.pos[i] = float(inWorld[i] + p.vecWorldFromDriverTranslation[i]);
  o.rot[0] = float(q.x); o.rot[1] = float(q.y); o.rot[2] = float(q.z); o.rot[3] = float(q.w);
  fhlive::seqWriteBegin(ch->trueSeq[hand]);
  ch->truePose[hand] = o;
  fhlive::seqWriteEnd(ch->trueSeq[hand]);
}

// ---------------------------------------------------------------- Decaffeinate
// Smoothing each hand's pose before its offset goes on (decaf.h). One filter per hand, shared by whichever thread reports
// that hand: in practice that's always the same one, so the lock is only ever taken, never waited on.
std::atomic<fhlive::DecafChannel*> g_dc{nullptr};

struct HandFilter {
  std::atomic_flag busy = ATOMIC_FLAG_INIT;
  uint32_t device = fhlive::kNoDevice;
  uint32_t count = 0;
  decaf::Filter f;
};
HandFilter g_hf[2];

struct DecafCache {
  uint32_t seq = 1;  // odd: never matches a published sequence
  decaf::Params p[2];
};
thread_local DecafCache t_decaf;

decaf::Params settingsFrom(const fhlive::DecafSettings& s) {
  decaf::Params p;
  // Whatever's in the file, nothing silly gets through: a cutoff of 0 or less is off, and the rest is held to sane ranges.
  if (!(s.rotMinHz > 0.f)) return p;
  p.rotMinHz = std::min(s.rotMinHz, 30.f);
  p.rotBeta = std::isfinite(s.rotBeta) ? std::clamp(s.rotBeta, 0.f, 1000.f) : 0.f;
  p.posMinHz = std::isfinite(s.posMinHz) && s.posMinHz > 0.f ? std::min(s.posMinHz, 30.f) : 30.f;
  p.posBeta = std::isfinite(s.posBeta) ? std::clamp(s.posBeta, 0.f, 1000.f) : 0.f;
  p.speedHz = std::isfinite(s.speedHz) && s.speedHz > 0.f ? std::min(s.speedHz, 30.f) : 2.f;
  return p;
}

void refreshDecaf(fhlive::DecafChannel* dc, DecafCache& c) {
  for (int tries = 0; tries < 8; ++tries) {
    uint32_t s0 = dc->seq.load(std::memory_order_acquire);
    if (s0 & 1) { spinPause(); continue; }
    fhlive::DecafSettings w[2];
    memcpy(w, dc->want, sizeof w);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (dc->seq.load(std::memory_order_acquire) != s0) continue;
    for (int h = 0; h < 2; ++h) c.p[h] = settingsFrom(w[h]);
    c.seq = s0;
    return;
  }
}

double secondsNow() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Smooths moved in place, for this hand. False if it left it alone.
bool smoothHand(fhlive::DecafChannel* dc, int hand, uint32_t which, const decaf::Params& prm, bool measure, vr::DriverPose_t& moved) {
  HandFilter& hf = g_hf[hand];
  while (hf.busy.test_and_set(std::memory_order_acquire)) spinPause();
  // A different controller in that hand, or one that's lost tracking: start again from wherever it is next.
  if (hf.device != which || !moved.poseIsValid || moved.result != vr::TrackingResult_Running_OK) {
    hf.device = which;
    hf.f.reset();
  }
  bool did = false;
  if (moved.poseIsValid && moved.result == vr::TrackingResult_Running_OK) {
    decaf::Pose p;
    for (int i = 0; i < 3; ++i) {
      p.pos[i] = moved.vecPosition[i]; p.vel[i] = moved.vecVelocity[i]; p.acc[i] = moved.vecAcceleration[i];
      p.angVel[i] = moved.vecAngularVelocity[i]; p.angAcc[i] = moved.vecAngularAcceleration[i];
    }
    p.q[0] = moved.qRotation.w; p.q[1] = moved.qRotation.x; p.q[2] = moved.qRotation.y; p.q[3] = moved.qRotation.z;
    hf.f.step(p, secondsNow(), prm, measure);
    if (prm.on()) {
      for (int i = 0; i < 3; ++i) {
        moved.vecPosition[i] = p.pos[i]; moved.vecVelocity[i] = p.vel[i]; moved.vecAcceleration[i] = p.acc[i];
        moved.vecAngularVelocity[i] = p.angVel[i]; moved.vecAngularAcceleration[i] = p.angAcc[i];
      }
      moved.qRotation.w = p.q[0]; moved.qRotation.x = p.q[1]; moved.qRotation.y = p.q[2]; moved.qRotation.z = p.q[3];
      did = true;
    }
    // Hand the overlay its shake meter now and then: there's no need to on every pose.
    if ((++hf.count & 31) == 0) {
      auto put = [](std::atomic<uint32_t>& a, double v) { a.store(uint32_t(std::min(v, 4.0e9)), std::memory_order_relaxed); };
      const double mdeg = 180.0 / decaf::kPi * 1000.0;
      put(dc->rotRaw[hand], hf.f.rotShakeRaw() * mdeg);
      put(dc->rotOut[hand], hf.f.rotShakeOut() * mdeg);
      put(dc->posRaw[hand], hf.f.posShakeRaw() * 1e6);
      put(dc->posOut[hand], hf.f.posShakeOut() * 1e6);
    }
  }
  hf.busy.clear(std::memory_order_release);
  if (did) dc->smoothed[hand].store(dc->smoothed[hand].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  return did;
}

using PoseFn = void (*)(void* self, uint32_t which, const vr::DriverPose_t& pose, uint32_t size);

thread_local bool t_inPose = false;

// ---------------------------------------------------------------- lying down (live.h, LieChannel)
// Every device, the headset included, turned with the world: world' = turn * world. Only the world-from-driver part of the
// pose changes, so SteamVR turns the position, the rotation and both speeds together, and the game, the dashboard and the
// compositor all see one turned world.
std::atomic<fhlive::LieChannel*> g_lie{nullptr};

struct LieCache {
  uint32_t seq = ~0u;
  bool on = false;
  Rig turn;
  uint32_t beat = 0;
  std::chrono::steady_clock::time_point beatAt{};
};
thread_local LieCache t_lie;

void refreshLie(fhlive::LieChannel* lc, LieCache& c) {
  for (int tries = 0; tries < 8; ++tries) {
    const uint32_t s0 = lc->seq.load(std::memory_order_acquire);
    if (s0 & 1) { spinPause(); continue; }
    const uint32_t on = lc->on;
    float pos[3], rot[4];
    memcpy(pos, lc->pos, sizeof pos);
    memcpy(rot, lc->rot, sizeof rot);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (lc->seq.load(std::memory_order_acquire) != s0) continue;
    c.seq = s0;
    c.on = false;
    // Whatever's in the file, only a whole turn: finite, a real rotation, and no further than 100 m.
    const double n = std::sqrt(double(rot[0]) * rot[0] + double(rot[1]) * rot[1] + double(rot[2]) * rot[2] + double(rot[3]) * rot[3]);
    bool ok = on == 1 && std::isfinite(n) && std::fabs(n - 1) < 0.01;
    for (float v : pos) ok = ok && std::isfinite(v) && std::fabs(v) < 100;
    if (!ok) return;
    c.turn.q = {rot[3] / n, rot[0] / n, rot[1] / n, rot[2] / n};
    for (int i = 0; i < 3; ++i) c.turn.t[i] = pos[i];
    c.on = true;
    return;
  }
}

// The overlay's still there: its beat moved in the last few seconds.
bool lieBeating(fhlive::LieChannel* lc, LieCache& c) {
  const uint32_t b = lc->beat.load(std::memory_order_relaxed);
  const auto now = std::chrono::steady_clock::now();
  if (b != c.beat) { c.beat = b; c.beatAt = now; return true; }
  return now - c.beatAt < std::chrono::duration<float>(fhlive::kLieBeatSecs);
}

// The headset as tracked, before any turn, for the overlay to see how you're really lying. One writer: the headset's thread.
void publishHead(fhlive::LieChannel* lc, const vr::DriverPose_t& p) {
  const Rig h = trueOf(p);
  float pos[3] = {float(h.t[0]), float(h.t[1]), float(h.t[2])}, rot[4] = {float(h.q.x), float(h.q.y), float(h.q.z), float(h.q.w)};
  fhlive::seqWriteBegin(lc->headSeq);
  memcpy(lc->headPos, pos, sizeof pos);
  memcpy(lc->headRot, rot, sizeof rot);
  fhlive::seqWriteEnd(lc->headSeq);
}

// world' = turn * world, in place. A rotation left all zeros goes on as none: SteamVR reads a lone zero that way, but
// multiplies it into the world rotation, and the turn with it, to nothing (SteamVR's null headset, 29 November: its own
// rotation is all zeros, and the headset stayed upright, turned only in position).
void turnWorld(vr::DriverPose_t& p, const Rig& turn) {
  p.qRotation = realQ(p.qRotation);
  p.qDriverFromHeadRotation = realQ(p.qDriverFromHeadRotation);
  Rig world;
  world.q = realQ(p.qWorldFromDriverRotation);
  for (int i = 0; i < 3; ++i) world.t[i] = p.vecWorldFromDriverTranslation[i];
  const Rig w = compose(turn, world);
  p.qWorldFromDriverRotation = w.q;
  for (int i = 0; i < 3; ++i) p.vecWorldFromDriverTranslation[i] = w.t[i];
}

// ---------------------------------------------------------------- lying down, streamed (Steam Link and the like)
// A streaming headset draws nothing itself. SteamVR hands its driver each finished frame with the head pose it was drawn
// for (SubmitLayer's mHmdPose), the driver sends both to the headset, and the headset shifts the picture by however far
// the head has moved since. That pose is SteamVR's, turn and all, while the headset measures from where it really is: it
// saw the head 85 degrees out and swung the picture off into black (the Frame over Steam Link on Windows, 29 November).
// So the turn comes back out of each frame's pose on its way to the driver. The headset then shifts by only what the head
// really moved, and the picture is still the turned world (I saw it right in VRChat with 0.6.4-lie-test3).
// Windows only: that's where headsets get their frames this way. The Frame's own SteamVR draws straight to its screen, was
// seen working turned, and is left exactly as it was.
// Still wrong over Steam Link from a Frame: the PC's dashboard panels. The Frame keeps the dashboard and tells the PC where
// to draw its panels, in the Frame's own room (SteamVR's "remote-transform"), and in the turned world that's a whole turn
// away: above the head, upside down (lie-test3, 29 November). Nothing outside SteamVR's compositor can move them, so
// the world stays unturned while the Frame's dashboard is open (tickRemoteDash below).
#ifdef _WIN32
constexpr bool kWatchFrames = true;
#else
constexpr bool kWatchFrames = false;
#endif
std::atomic<bool> g_framesWatched{false};  // a headset's frames are coming through here: keep the headset's turn below
// A Steam Frame streaming here has its dashboard open, so nothing's turned meanwhile (vrlinkdash.h, tickRemoteDash below).
std::atomic<bool> g_remoteDash{false};

// What the headset's last pose was turned by, and what it was turned by before that changed. A frame drawn just before a
// change still has the old turn in it, so the right one is whichever puts the frame nearest the head as tracked.
struct HeadTurn {
  std::atomic_flag busy = ATOMIC_FLAG_INIT;
  bool now = false, was = false;
  uint32_t nowSeq = ~0u;
  Rig nowTurn, wasTurn;
  uint64_t changedAt = 0;                // nowUs() when it last changed
  vr::HmdQuaternion_t head{1, 0, 0, 0};  // the headset's rotation as tracked, before any turn, raw tracking space
};
HeadTurn g_headTurn;
// Every frame drawn before a change has been shown well within this. After it, only the turn there is now counts, so a
// small turn can't be mistaken for a quick head movement.
constexpr uint64_t kOldTurnUs = 500000;

// One writer: the headset's own thread. Busy (a frame's reading it): this pose is skipped, the next one gets in.
void noteHeadTurn(bool turned, uint32_t seq, const Rig& turn, const vr::DriverPose_t& tracked) {
  HeadTurn& h = g_headTurn;
  if (h.busy.test_and_set(std::memory_order_acquire)) return;
  const uint64_t now = nowUs();
  if (turned != h.now || (turned && seq != h.nowSeq)) {
    h.was = h.now;
    h.wasTurn = h.nowTurn;
    h.now = turned;
    h.nowTurn = turned ? turn : Rig{};
    h.nowSeq = seq;
    h.changedAt = now;
  } else if (now - h.changedAt > kOldTurnUs) {
    h.was = h.now;
    h.wasTurn = h.nowTurn;
  }
  h.head = trueOf(tracked).q;
  h.busy.clear(std::memory_order_release);
}

void rotationOf(const vr::HmdQuaternion_t& q, double m[3][3]) {
  const double w = q.w, x = q.x, y = q.y, z = q.z;
  m[0][0] = 1 - 2 * (y * y + z * z); m[0][1] = 2 * (x * y - w * z);     m[0][2] = 2 * (x * z + w * y);
  m[1][0] = 2 * (x * y + w * z);     m[1][1] = 1 - 2 * (x * x + z * z); m[1][2] = 2 * (y * z - w * x);
  m[2][0] = 2 * (x * z - w * y);     m[2][1] = 2 * (y * z + w * x);     m[2][2] = 1 - 2 * (x * x + y * y);
}

// A pose SteamVR hands a driver is a real rotation and a position, nothing else. Anything else (all zeros, say) is left alone.
bool isPose(const vr::HmdMatrix34_t& m) {
  for (int i = 0; i < 3; ++i) {
    double n = 0;
    for (int j = 0; j < 3; ++j) n += double(m.m[i][j]) * m.m[i][j];
    if (!(std::fabs(n - 1) < 0.02)) return false;
    if (!(std::fabs(m.m[i][3]) < 1000)) return false;
  }
  return true;
}

// r * m: the rigid transform r applied after the pose m.
vr::HmdMatrix34_t applied(const Rig& r, const vr::HmdMatrix34_t& m) {
  double R[3][3];
  rotationOf(r.q, R);
  vr::HmdMatrix34_t o;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 4; ++j) {
      double v = 0;
      for (int k = 0; k < 3; ++k) v += R[i][k] * m.m[k][j];
      o.m[i][j] = float(j == 3 ? v + r.t[i] : v);
    }
  }
  return o;
}

// How far apart, in degrees, the rotation in m is from the rotation q.
double degreesApart(const vr::HmdMatrix34_t& m, const vr::HmdQuaternion_t& q) {
  double R[3][3];
  rotationOf(q, R);
  double tr = 0;  // trace(R^T * m) = 1 + 2 cos(angle)
  for (int i = 0; i < 3; ++i)
    for (int k = 0; k < 3; ++k) tr += R[k][i] * m.m[k][i];
  const double c = std::max(-1.0, std::min(1.0, (tr - 1) / 2));
  return std::acos(c) * 57.29577951308232;
}

// The turn a frame was drawn with, as the transform that takes it back out. False: nothing to take out.
bool frameUnturn(const vr::HmdMatrix34_t& m, Rig& back, double& before, double& after, uint32_t& seq) {
  struct Copy { bool now = false, was = false; uint32_t nowSeq = ~0u; Rig nowTurn, wasTurn; vr::HmdQuaternion_t head{1, 0, 0, 0}; };
  thread_local Copy c;  // the headset's thread has it: keep what was read last time
  HeadTurn& h = g_headTurn;
  if (!h.busy.test_and_set(std::memory_order_acquire)) {
    c.now = h.now; c.was = h.was; c.nowSeq = h.nowSeq; c.nowTurn = h.nowTurn; c.wasTurn = h.wasTurn; c.head = h.head;
    h.busy.clear(std::memory_order_release);
  }
  if (!c.now && !c.was) return false;
  seq = c.nowSeq;
  const Rig a = inverse(c.nowTurn), b = inverse(c.wasTurn);  // a turn that's off is Rig{}: no turn
  before = degreesApart(m, c.head);
  const double da = degreesApart(applied(a, m), c.head);
  const double db = c.now == c.was && !memcmp(&c.nowTurn, &c.wasTurn, sizeof(Rig)) ? da : degreesApart(applied(b, m), c.head);
  const bool useNow = da <= db;
  back = useNow ? a : b;
  after = useNow ? da : db;
  return useNow ? c.now : c.was;  // drawn with no turn in it (off, or before it came on): nothing to take out
}

void onPose(PoseFn next, void* self, uint32_t which, const vr::DriverPose_t& pose, uint32_t size) {
  fhlive::DriverChannel* ch = g_ch.load(std::memory_order_relaxed);
  // An older host interface can pass a pose on to a newer one, which is hooked too. That pose has been moved already.
  if (!ch || t_inPose) { next(self, which, pose, size); return; }
  ch->poseUpdates.store(ch->poseUpdates.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  OffsetCache& c = t_cache;
  if (ch->seq.load(std::memory_order_acquire) != c.seq) refreshCache(ch, c);
  int hand = which == c.device[0] ? 0 : which == c.device[1] ? 1 : -1;
  if (hand >= 0) ch->handUpdates[hand].store(ch->handUpdates[hand].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  const bool known = size >= sizeof(vr::DriverPose_t);
  if (hand >= 0 && known && pose.poseIsValid && ch->wantTrue.load(std::memory_order_relaxed)) publishTrue(ch, hand, pose);
  // A driver built against a newer SDK may pass a longer struct: keep whatever comes after the part we know.
  constexpr uint32_t kMaxPose = 512;
  alignas(vr::DriverPose_t) unsigned char copy[kMaxPose];
  const vr::DriverPose_t* out = &pose;
  // Decaffeinate: off unless the overlay's asked for it on this hand, or wants its shake measured.
  fhlive::DecafChannel* dc = g_dc.load(std::memory_order_relaxed);
  bool smooth = false, measure = false;
  if (dc && hand >= 0) {
    DecafCache& d = t_decaf;
    if (dc->seq.load(std::memory_order_acquire) != d.seq) refreshDecaf(dc, d);
    measure = dc->measure.load(std::memory_order_relaxed) != 0;
    smooth = d.p[hand].on();
  }
  // Placing a hand: the held one follows the holding one here, on every pose (DragChannel).
  fhlive::DragChannel* dg = g_drag.load(std::memory_order_relaxed);
  bool dragging = false;
  if (dg && hand >= 0) {
    DragCache& g = t_drag;
    if (dg->seq.load(std::memory_order_acquire) != g.seq) refreshDrag(dg, g);
    dragging = g.active && pose.poseIsValid;
  }
  if (hand >= 0 && known && size <= kMaxPose && (c.on[hand] || smooth || measure || dragging)) {
    memcpy(copy, &pose, size);
    vr::DriverPose_t& moved = *reinterpret_cast<vr::DriverPose_t*>(copy);
    bool changed = false;
    if (smooth || measure) changed = smoothHand(dc, hand, which, t_decaf.p[hand], measure, moved);
    bool followed = false;
    if (dragging) {
      DragCache& g = t_drag;
      keepLatest(hand, moved);
      vr::DriverPose_t hp;
      if (hand == g.held && latestOf(g.by, hp) && hp.poseIsValid) {
        const Rig me = trueOf(moved), holder = trueOf(hp);
        // held true * offset = holder true * k. Fixed from the offset it had when grabbed, so nothing jumps.
        if (!g.haveK) {
          g.k = compose(compose(inverse(holder), me), g.start);
          g.haveK = true;
        }
        fhlive::DeviceOffset o = offsetOf(compose(compose(inverse(me), holder), g.k));
        if (usable(o)) {
          // The held hand rides on the holding one: the holder's own pose, speed and age, with k after its driverFromHead.
          // SteamVR then predicts the two together. A streamed pose is already old when it arrives (Virtual Desktop), and
          // predicted with its own controller's speed, which is nothing while it's held still, it would trail the holder.
          Rig head;
          head.q = realQ(hp.qDriverFromHeadRotation);
          for (int i = 0; i < 3; ++i) head.t[i] = hp.vecDriverFromHeadTranslation[i];
          const Rig rideHead = compose(head, g.k);
          const vr::ETrackingResult result = moved.result;
          memcpy(&moved, &hp, sizeof(vr::DriverPose_t));  // anything a newer SDK put after it stays the held hand's own
          moved.qDriverFromHeadRotation = rideHead.q;
          for (int i = 0; i < 3; ++i) moved.vecDriverFromHeadTranslation[i] = rideHead.t[i];
          moved.result = result;
          changed = followed = true;
          fhlive::DeviceOffset now[2] = {c.o[0], c.o[1]};
          now[hand] = o;
          publishApplied(ch, now);
          dg->moved.store(dg->moved.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        }
      }
    }
    if (!followed && c.on[hand]) { applyOffset(moved, c.o[hand]); changed = true; }
    if (changed) out = &moved;
  }
  // Lying down: off unless the overlay's switched it on and is still there. The headset is reported either way while
  // it's on, untouched, so the overlay sees how you're really lying even with the world turned.
  fhlive::LieChannel* lc = g_lie.load(std::memory_order_relaxed);
  if (lc && known && size <= kMaxPose) {
    LieCache& l = t_lie;
    if (lc->seq.load(std::memory_order_acquire) != l.seq) refreshLie(lc, l);
    if (which == vr::k_unTrackedDeviceIndex_Hmd && pose.poseIsValid) publishHead(lc, *out);
    // Not while a Steam Frame's dashboard is open over Steam Link: the Frame tells the PC where to draw its panels, in the
    // real room, and turned they'd land a whole turn away (above your head, upside down: lie-test3, 29 November).
    const bool turning = l.on && lieBeating(lc, l) && !g_remoteDash.load(std::memory_order_relaxed);
    if (which == vr::k_unTrackedDeviceIndex_Hmd && pose.poseIsValid && g_framesWatched.load(std::memory_order_relaxed)) noteHeadTurn(turning, l.seq, l.turn, *out);
    if (turning) {
      if (out != reinterpret_cast<const vr::DriverPose_t*>(copy)) {
        memcpy(copy, out, size);
        out = reinterpret_cast<const vr::DriverPose_t*>(copy);
      }
      turnWorld(*reinterpret_cast<vr::DriverPose_t*>(copy), l.turn);
      lc->turned.store(lc->turned.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
      // Once per new turn, what the headset's pose was and what went on to SteamVR: the first thing to read if a headset
      // doesn't turn.
      static std::atomic<uint32_t> loggedSeq{~0u};
      if (which == vr::k_unTrackedDeviceIndex_Hmd && loggedSeq.exchange(l.seq, std::memory_order_relaxed) != l.seq) {
        const vr::DriverPose_t& o = *reinterpret_cast<const vr::DriverPose_t*>(copy);
        logf("lying down: turning the headset (pose size %u): world rotation %.3f %.3f %.3f %.3f -> %.3f %.3f %.3f %.3f, its own %.3f %.3f %.3f %.3f, head %.3f %.3f %.3f %.3f",
             size, pose.qWorldFromDriverRotation.w, pose.qWorldFromDriverRotation.x, pose.qWorldFromDriverRotation.y, pose.qWorldFromDriverRotation.z,
             o.qWorldFromDriverRotation.w, o.qWorldFromDriverRotation.x, o.qWorldFromDriverRotation.y, o.qWorldFromDriverRotation.z, o.qRotation.w, o.qRotation.x,
             o.qRotation.y, o.qRotation.z, o.qDriverFromHeadRotation.w, o.qDriverFromHeadRotation.x, o.qDriverFromHeadRotation.y, o.qDriverFromHeadRotation.z);
      }
    }
  }
  // Switched off and on again later, a filter starts from where the hand is then: the gap since its last pose is too long to glide over.
  t_inPose = true;
  next(self, which, *out, size);
  t_inPose = false;
}

// ---------------------------------------------------------------- the hook
// A separate hook per interface version: each has its own vtable and its own original function.
constexpr int kVersions = 3;
const char* const kHostVersions[kVersions] = {"IVRServerDriverHost_006", "IVRServerDriverHost_005", "IVRServerDriverHost_004"};
constexpr int kPoseSlot = 1;  // TrackedDevicePoseUpdated, after TrackedDeviceAdded, in all of these
PoseFn g_next[kVersions] = {nullptr, nullptr, nullptr};
void** g_vtable[kVersions] = {nullptr, nullptr, nullptr};

template <int I>
void hookPose(void* self, uint32_t which, const vr::DriverPose_t& pose, uint32_t size) {
  onPose(g_next[I], self, which, pose, size);
}
const PoseFn kHooks[kVersions] = {hookPose<0>, hookPose<1>, hookPose<2>};

// ---------------------------------------------------------------- a headset's own frames (lying down, streamed)
// When a driver adds the headset, its GetComponent is watched; when SteamVR asks it for the part that takes finished frames,
// that part's SubmitLayer is watched. Each is a slot in the other driver's vtable, put back at shutdown.
using AddedFn = bool (*)(void* self, const char* serial, vr::ETrackedDeviceClass cls, vr::ITrackedDeviceServerDriver* driver);
constexpr int kAddedSlot = 0;         // TrackedDeviceAdded, first in every IVRServerDriverHost
constexpr int kGetComponentSlot = 3;  // ITrackedDeviceServerDriver_005: Activate, Deactivate, EnterStandby, GetComponent
constexpr int kSubmitSlot = 4;        // IVRDriverDirectModeComponent_008 and _009: four texture calls, then SubmitLayer
AddedFn g_nextAdded[kVersions] = {nullptr, nullptr, nullptr};
using GetComponentFn = void* (*)(void* self, const char* name);
using SubmitFn = void (*)(void* self, const void* perEye);

// The same layout in both versions up to the pose; 009 adds how far ahead it was predicted, so each eye is longer.
using EyeV8 = vr::IVRDriverDirectModeComponent::SubmitLayerPerEye_t;
constexpr size_t kEyePoseAt = offsetof(EyeV8, mHmdPose);
static_assert(sizeof(EyeV8) == 144 && kEyePoseAt == 96, "IVRDriverDirectModeComponent_008's layer isn't what this was written for");
struct EyeV9 { EyeV8 v8; float flHmdPosePredictionTimeInSecondsFromNow; };
static_assert(sizeof(EyeV9) == 152, "IVRDriverDirectModeComponent_009's layer isn't what this was written for");
constexpr size_t kEyeSize[2] = {sizeof(EyeV8), sizeof(EyeV9)};
const char* const kDirectVersions[2] = {"IVRDriverDirectModeComponent_008", "IVRDriverDirectModeComponent_009"};

struct Slot {
  void** vtable = nullptr;
  int index = 0;
  void* next = nullptr;  // what was there
  void* mine = nullptr;
};
constexpr int kMaxSlots = 8;
Slot g_slots[kMaxSlots];
std::atomic<int> g_slotCount{0};
std::atomic_flag g_slotBusy = ATOMIC_FLAG_INIT;  // adding one; reading never waits

void* nextOf(void* self, int index) {
  void** vt = *static_cast<void***>(self);
  const int n = g_slotCount.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_slots[i].vtable == vt && g_slots[i].index == index) return g_slots[i].next;
  return nullptr;
}

// False if it's already watched, or can't be.
bool watchSlot(void* object, int index, void* mine, const char* what) {
  void** vt = *static_cast<void***>(object);
  if (!vt || vt[index] == mine) return false;
  while (g_slotBusy.test_and_set(std::memory_order_acquire)) spinPause();
  bool ok = false;
  const int n = g_slotCount.load(std::memory_order_relaxed);
  bool known = false;
  for (int i = 0; i < n; ++i) known = known || (g_slots[i].vtable == vt && g_slots[i].index == index);
  if (!known && n < kMaxSlots) {
    g_slots[n] = {vt, index, vt[index], mine};
    g_slotCount.store(n + 1, std::memory_order_release);  // findable before anything can call through it
    ok = writeSlot(&vt[index], mine);
    if (!ok) g_slots[n].mine = nullptr;
  }
  g_slotBusy.clear(std::memory_order_release);
  logf("%s: %s", what, ok ? "watched" : known ? "already watched" : n >= kMaxSlots ? "no room to watch it" : "couldn't be watched");
  return ok;
}

void unwatchSlots() {
  const int n = g_slotCount.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_slots[i].mine && g_slots[i].vtable[g_slots[i].index] == g_slots[i].mine) writeSlot(&g_slots[i].vtable[g_slots[i].index], g_slots[i].next);
}

template <int V>
void hookSubmit(void* self, const void* perEye) {
  auto next = reinterpret_cast<SubmitFn>(nextOf(self, kSubmitSlot));
  if (!next) return;  // can't happen: only a watched vtable leads here
  const auto* in = static_cast<const unsigned char*>(perEye);
  const size_t eye = kEyeSize[V];
  vr::HmdMatrix34_t m;
  memcpy(&m, in + kEyePoseAt, sizeof m);
  Rig back;
  double before = 0, after = 0;
  uint32_t seq = 0;
  if (!isPose(m) || !frameUnturn(m, back, before, after, seq)) { next(self, perEye); return; }
  alignas(8) unsigned char copy[2 * sizeof(EyeV9)];
  memcpy(copy, in, 2 * eye);
  for (int e = 0; e < 2; ++e) {
    memcpy(&m, copy + e * eye + kEyePoseAt, sizeof m);
    if (!isPose(m)) continue;
    m = applied(back, m);
    memcpy(copy + e * eye + kEyePoseAt, &m, sizeof m);
  }
  if (fhlive::LieChannel* lc = g_lie.load(std::memory_order_relaxed)) lc->framesFixed.fetch_add(1, std::memory_order_relaxed);
  // Once per turn: how far the frame's pose was from the head as tracked, and how far once the turn's out. The second
  // should be a few degrees at most (the head moving while the frame's drawn); the first rather more.
  static std::atomic<uint32_t> logged{~0u};
  if (logged.exchange(seq, std::memory_order_relaxed) != seq)
    logf("lying down: a streamed frame was drawn %.1f degrees from the head as tracked; with the turn taken out, %.1f", before, after);
  next(self, copy);
}
const SubmitFn kSubmitHooks[2] = {hookSubmit<0>, hookSubmit<1>};

void* hookGetComponent(void* self, const char* name) {
  auto next = reinterpret_cast<GetComponentFn>(nextOf(self, kGetComponentSlot));
  if (!next) return nullptr;  // can't happen: only a watched vtable leads here
  void* part = next(self, name);
  if (part && name) {
    for (int v = 0; v < 2; ++v) {
      if (strcmp(name, kDirectVersions[v]) != 0) continue;
      if (watchSlot(part, kSubmitSlot, reinterpret_cast<void*>(kSubmitHooks[v]), name)) g_framesWatched.store(true, std::memory_order_relaxed);
    }
    if (!strncmp(name, "IVRDriverDirectModeComponent_", 29) && strcmp(name, kDirectVersions[0]) && strcmp(name, kDirectVersions[1]))
      logf("%s: not a version this knows, left alone: lying down may look wrong on this headset", name);
  }
  return part;
}

template <int I>
bool hookAdded(void* self, const char* serial, vr::ETrackedDeviceClass cls, vr::ITrackedDeviceServerDriver* driver) {
  if (cls == vr::TrackedDeviceClass_HMD && driver) {
    logf("headset %s added", serial ? serial : "?");
    watchSlot(driver, kGetComponentSlot, reinterpret_cast<void*>(hookGetComponent), "the headset's GetComponent");
  }
  return g_nextAdded[I](self, serial, cls, driver);
}
const AddedFn kAddedHooks[kVersions] = {hookAdded<0>, hookAdded<1>, hookAdded<2>};

void installHooks(vr::IVRDriverContext* ctx) {
  for (int i = 0; i < kVersions; ++i) {
    vr::EVRInitError e = vr::VRInitError_None;
    void* host = ctx->GetGenericInterface(kHostVersions[i], &e);
    if (!host || e != vr::VRInitError_None) { logf("%s: not offered", kHostVersions[i]); continue; }
    void** vtable = *static_cast<void***>(host);
    bool mine = false;  // two versions can share one vtable: hook it once
    for (int k = 0; k < kVersions; ++k) mine = mine || vtable[kPoseSlot] == reinterpret_cast<void*>(kHooks[k]);
    if (mine) { logf("%s: shares a hooked vtable", kHostVersions[i]); continue; }
    g_next[i] = reinterpret_cast<PoseFn>(vtable[kPoseSlot]);
    if (!writeSlot(&vtable[kPoseSlot], reinterpret_cast<void*>(kHooks[i]))) { g_next[i] = nullptr; logf("%s: hook failed (%d)", kHostVersions[i], lastError()); continue; }
    g_vtable[i] = vtable;
    logf("%s: hooked", kHostVersions[i]);
    if (kWatchFrames) {
      g_nextAdded[i] = reinterpret_cast<AddedFn>(vtable[kAddedSlot]);
      if (!writeSlot(&vtable[kAddedSlot], reinterpret_cast<void*>(kAddedHooks[i]))) {
        g_nextAdded[i] = nullptr;
        logf("%s: can't watch for the headset (%d): lying down over Steam Link will swing the picture", kHostVersions[i], lastError());
      }
    }
  }
}

void removeHooks() {
  for (int i = 0; i < kVersions; ++i) {
    if (g_vtable[i] && g_vtable[i][kPoseSlot] == reinterpret_cast<void*>(kHooks[i]))
      writeSlot(&g_vtable[i][kPoseSlot], reinterpret_cast<void*>(g_next[i]));
    if (g_vtable[i] && g_nextAdded[i] && g_vtable[i][kAddedSlot] == reinterpret_cast<void*>(kAddedHooks[i]))
      writeSlot(&g_vtable[i][kAddedSlot], reinterpret_cast<void*>(g_nextAdded[i]));
    g_vtable[i] = nullptr;
  }
  unwatchSlots();
  g_framesWatched.store(false, std::memory_order_relaxed);
}

// ---------------------------------------------------------------- lying down, Steam Link's shared dashboard
// A Steam Frame streaming here keeps the dashboard on the Frame, and the PC draws its own panels where the Frame says, in
// the Frame's room (vrlinkdash.h). With the world turned they'd land a whole turn away, so while the Frame's dashboard is
// open nothing's turned (onPose): the game goes upright for that time, as it does for room view, and the panels land in
// front of you. The Frame tells the PC as a path property. Read here on SteamVR's own thread, twenty times a second.
fhpaths::IPaths* g_paths = nullptr;
fhpaths::PathHandle g_dashPath = 0;
uint64_t g_dashReadAt = 0;

void startRemoteDash(vr::IVRDriverContext* ctx) {
  if (!kWatchFrames) return;  // only a PC hears from a Frame this way
  vr::EVRInitError e = vr::VRInitError_None;
  auto* p = static_cast<fhpaths::IPaths*>(ctx->GetGenericInterface(fhpaths::kVersion, &e));
  if (!p || e != vr::VRInitError_None) { logf("%s: not offered: lying down over Steam Link can't see the Frame's dashboard", fhpaths::kVersion); return; }
  fhpaths::PathHandle h = 0;
  const vr::ETrackedPropertyError pe = p->StringToHandle(&h, fh::vrlinkdash::kStatePath);
  if (pe != vr::TrackedProp_Success || !h) { logf("%s: no handle for the Frame's dashboard state (%d)", fhpaths::kVersion, int(pe)); return; }
  g_paths = p;
  g_dashPath = h;
  logf("%s: watching for a Steam Frame's dashboard", fhpaths::kVersion);
}

void setRemoteDash(bool open) {
  if (open == g_remoteDash.load(std::memory_order_relaxed)) return;
  g_remoteDash.store(open, std::memory_order_relaxed);
  if (fhlive::LieChannel* lc = g_lie.load(std::memory_order_relaxed)) lc->remoteDash.store(open ? 1 : 0, std::memory_order_relaxed);
  logf("Steam Link: the Frame's dashboard %s", open ? "opened: while it's open, lying down doesn't turn anything" : "shut");
}

void tickRemoteDash() {
  if (!g_paths) return;
  const uint64_t now = nowUs();
  if (now - g_dashReadAt < 50000) return;
  g_dashReadAt = now;
  static char text[8192];
  uint32_t got = 0;
  setRemoteDash(fhpaths::readString(g_paths, g_dashPath, text, sizeof text, &got) && fh::vrlinkdash::open(text, got - 1));
}

void stopRemoteDash() {
  setRemoteDash(false);
  g_paths = nullptr;
  g_dashPath = 0;
}

// ---------------------------------------------------------------- buttons
// Every controller driver reports its buttons through IVRDriverInput, the same way it reports poses through the host above.
// Sitting on that call lets one button play back a recorded sequence, and lets a rewired button work with no game restart.
//
// A bug here could stick a button in every game, so the rules are:
//   - The call itself only remembers what the controller says, and passes it on unless this button's been taken over. No locks,
//     no allocation, no file I/O. Everything else happens in RunFrame, on SteamVR's own thread, and only when there's something to do.
//   - Whatever this holds down, it knows about, and lets go of the moment it's told to stand down: the dashboard opening, a hand
//     being placed, the game closing, or SteamVR shutting down. Letting go means telling SteamVR what your hand is really doing.
//   - Recording holds buttons back from SteamVR, so the overlay has to keep asking. If it dies, recording ends by itself.
using BoolCreateFn = vr::EVRInputError (*)(void*, vr::PropertyContainerHandle_t, const char*, vr::VRInputComponentHandle_t*);
using BoolUpdateFn = vr::EVRInputError (*)(void*, vr::VRInputComponentHandle_t, bool, double);
using ScalarCreateFn = vr::EVRInputError (*)(void*, vr::PropertyContainerHandle_t, const char*, vr::VRInputComponentHandle_t*, vr::EVRScalarType, vr::EVRScalarUnits);
using ScalarUpdateFn = vr::EVRInputError (*)(void*, vr::VRInputComponentHandle_t, float, double);

constexpr uint32_t kTaken = 1;  // the game doesn't get what this reports
constexpr uint32_t kRouted = 2; // and something else gets it instead
constexpr uint32_t kHeld = 4;   // a stick's one way set to do nothing: the game gets it kept between lo and hi

constexpr uint32_t kCompSlots = 512;
struct Comp {
  std::atomic<vr::VRInputComponentHandle_t> handle{0};
  char name[40] = {0};
  vr::PropertyContainerHandle_t container = 0;
  bool scalar = false;
  std::atomic<float> phys{0};        // what the controller said last, whoever got it. A stick's own, after any drift fix
  std::atomic<float> raw{0};         // what the controller said last, as it said it
  std::atomic<int> stickRole{-1};    // a stick's x or y: hand * 2 + 0 for x, 1 for y. -1 for anything else
  std::atomic<uint32_t> flags{0};
  std::atomic<Comp*> route{nullptr};
  std::atomic<float> lo{-1.f}, hi{1.f};  // while kHeld
  std::atomic<bool> heldBack{false}; // said something while recording that SteamVR hasn't heard
  float lastLogged = -2;             // while recording: sticks and triggers report constantly, and most of that isn't news
  uint32_t lastLoggedMs = 0;         // and Steam Link sends every button about 360 times a second, changed or not
  // RunFrame's own.
  int holds = 0;
  bool mine = false;
};
Comp g_comp[kCompSlots];
Comp* g_compList[kCompSlots];
std::atomic<uint32_t> g_compCount{0};
std::atomic_flag g_compLock = ATOMIC_FLAG_INIT;

std::atomic<fhlive::InputChannel*> g_in{nullptr};
std::atomic<bool> g_recording{false};
std::atomic<vr::PropertyContainerHandle_t> g_handContainer[2];

uint32_t slotOf(vr::VRInputComponentHandle_t h) { return uint32_t((h * 0x9E3779B97F4A7C15ull) >> 55) % kCompSlots; }

Comp* findComp(vr::VRInputComponentHandle_t h) {
  if (!h) return nullptr;
  uint32_t i = slotOf(h);
  for (uint32_t tries = 0; tries < kCompSlots; ++tries, i = (i + 1) % kCompSlots) {
    const vr::VRInputComponentHandle_t have = g_comp[i].handle.load(std::memory_order_acquire);
    if (have == h) return &g_comp[i];
    if (!have) return nullptr;
  }
  return nullptr;
}

void addComp(vr::VRInputComponentHandle_t h, vr::PropertyContainerHandle_t container, const char* name, bool scalar) {
  if (!h || !name) return;
  while (g_compLock.test_and_set(std::memory_order_acquire)) spinPause();
  uint32_t i = slotOf(h), tries = 0;
  for (; tries < kCompSlots; ++tries, i = (i + 1) % kCompSlots) {
    const vr::VRInputComponentHandle_t have = g_comp[i].handle.load(std::memory_order_relaxed);
    if (have == h || !have) break;
  }
  if (tries < kCompSlots && !g_comp[i].handle.load(std::memory_order_relaxed)) {
    Comp& c = g_comp[i];
    snprintf(c.name, sizeof c.name, "%s", name);
    c.container = container;
    c.scalar = scalar;
    c.handle.store(h, std::memory_order_release);
    const uint32_t n = g_compCount.load(std::memory_order_relaxed);
    g_compList[n] = &c;
    g_compCount.store(n + 1, std::memory_order_release);
    if (fhlive::InputChannel* in = g_in.load(std::memory_order_relaxed)) in->components.store(n + 1, std::memory_order_relaxed);
  }
  g_compLock.clear(std::memory_order_release);
}

constexpr int kInputVersions = 5;
const char* const kInputVersionNames[kInputVersions] = {"IVRDriverInput_005", "IVRDriverInput_004", "IVRDriverInput_003", "IVRDriverInput_002", "IVRDriverInput_001"};
// The same in every version: the SDK's header stops at _003, and Valve's own drivers call _005 with the same four first.
constexpr int kSlotCreateBool = 0, kSlotUpdateBool = 1, kSlotCreateScalar = 2, kSlotUpdateScalar = 3;
BoolCreateFn g_nextCreateBool[kInputVersions];
BoolUpdateFn g_nextUpdateBool[kInputVersions];
ScalarCreateFn g_nextCreateScalar[kInputVersions];
ScalarUpdateFn g_nextUpdateScalar[kInputVersions];
void** g_inputVtable[kInputVersions];
void* g_inputSelf[kInputVersions];
int g_inputMain = -1;  // the version this sends its own presses through

// Straight to SteamVR, past the hook.
void sendRaw(Comp* c, float v, double offset = 0) {
  if (g_inputMain < 0) return;
  const vr::VRInputComponentHandle_t h = c->handle.load(std::memory_order_relaxed);
  if (c->scalar) g_nextUpdateScalar[g_inputMain](g_inputSelf[g_inputMain], h, v, offset);
  else g_nextUpdateBool[g_inputMain](g_inputSelf[g_inputMain], h, v > 0.5f, offset);
}

// What the controller says, less any way of it that's held back.
float physOf(const Comp* c) {
  const float v = c->phys.load(std::memory_order_relaxed);
  if (!(c->flags.load(std::memory_order_acquire) & kHeld)) return v;
  return std::min(std::max(v, c->lo.load(std::memory_order_relaxed)), c->hi.load(std::memory_order_relaxed));
}
void sendPhys(Comp* c) { sendRaw(c, physOf(c)); }

int handOfContainer(vr::PropertyContainerHandle_t c) {
  if (!c) return fhlive::kNoHand;
  if (c == g_handContainer[0].load(std::memory_order_relaxed)) return 0;
  if (c == g_handContainer[1].load(std::memory_order_relaxed)) return 1;
  return fhlive::kNoHand;
}

uint32_t nowMs();
constexpr uint32_t kSameAgainMs = 100;  // under the 150 ms the overlay allows for "it was already down when listening started"

// Only while recording.
void logReport(fhlive::InputChannel* in, Comp* c, float v) {
  const int hand = handOfContainer(c->container);
  if (hand == fhlive::kNoHand || strncmp(c->name, "/input/", 7) != 0 || strncmp(c->name, "/input/system", 13) == 0) return;
  if (c->scalar && std::fabs(v - c->lastLogged) < 0.02f) return;
  // A button that says the same again is only worth passing on now and then, so the overlay still knows it's held. Steam Link
  // repeats all of them all the time, and that flood filled the ring faster than the overlay could read it, losing presses.
  const uint32_t now = nowMs();
  if (!c->scalar && v == c->lastLogged && now - c->lastLoggedMs < kSameAgainMs) return;
  c->lastLogged = v;
  c->lastLoggedMs = now;
  const uint32_t n = in->evWrite.fetch_add(1, std::memory_order_acq_rel);
  fhlive::InputEvent& e = in->events[n % fhlive::kEventRing];
  e.seq.store(0, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
  e.ms = now;
  e.value = v;
  e.hand = uint8_t(hand);
  snprintf(e.name, sizeof e.name, "%s", c->name);
  e.seq.store(n + 1, std::memory_order_release);
}

// Is this something that recording holds back? The Steam button never is, so you can always get out.
bool holdBackWhileRecording(const Comp* c) {
  return handOfContainer(c->container) != fhlive::kNoHand && strncmp(c->name, "/input/", 7) == 0 && strncmp(c->name, "/input/system", 13) != 0;
}

// ---------------- stick drift (drift.h)
// Each hand's stick: its x and y reports, and its touch if it has one. RunFrame finds them; the hook fixes every report of
// them. A stick reports x and y as two separate calls, so each call works from the other's last report, and a fix that
// changes the other axis's answer sends that one again too, when its own driver hasn't just done so.
std::atomic<fhlive::DriftChannel*> g_drift{nullptr};
struct Stick {
  std::atomic<Comp*> axis[2] = {nullptr, nullptr};
  std::atomic<Comp*> touch{nullptr};
  std::atomic<uint32_t> fresh{0};      // RunFrame found a different stick here: start again
  std::atomic<uint32_t> seenSeq{1};    // the settings it has. Odd: none yet
  std::atomic<bool> on{false};         // and they say fix it
  std::atomic<bool> pending{false};    // a jump is being held back, to see if it was a spike or a flick
  // The hook's own, under busy.
  std::atomic_flag busy = ATOMIC_FLAG_INIT;
  drift::Params p;
  drift::Flicks fl;                    // where it flicks (0.6.4)
  drift::State st;
  float sent[2] = {0, 0};              // what went to SteamVR last, each axis
  double reported[2] = {-1, -1};       // when each axis last reported, in seconds
};
Stick g_stick[2];

void readDriftSettings(fhlive::DriftChannel* dc, int hand, drift::Params& p, drift::Flicks& fl, uint32_t& seq) {
  static_assert(sizeof(drift::Params) == sizeof(fhlive::DriftSettings) && offsetof(drift::Params, reach) == offsetof(fhlive::DriftSettings, reach), "the same layout");
  static_assert(sizeof(drift::Flicks) == sizeof(fhlive::FlickSettings) && offsetof(drift::Flicks, back) == offsetof(fhlive::FlickSettings, back), "the same layout");
  for (int tries = 0; tries < 8; ++tries) {
    const uint32_t s0 = dc->seq.load(std::memory_order_acquire);
    if (s0 & 1) { spinPause(); continue; }
    fhlive::DriftSettings w;
    fhlive::FlickSettings f;
    memcpy(&w, &dc->want[hand], sizeof w);
    memcpy(&f, &dc->flick[hand], sizeof f);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (dc->seq.load(std::memory_order_acquire) != s0) continue;
    drift::Params got;
    drift::Flicks gotF;
    memcpy(&got, &w, sizeof got);
    memcpy(&gotF, &f, sizeof gotF);
    p = drift::sane(got);
    fl = p.on ? drift::sane(gotF) : drift::Flicks{};
    seq = s0;
    return;
  }
}

double secondsNow();

// One report of a stick's x (axis 0) or y (axis 1). What the game should get instead.
float driftFix(int role, float f) {
  fhlive::DriftChannel* dc = g_drift.load(std::memory_order_relaxed);
  if (!dc) return f;
  const int hand = role >> 1, axis = role & 1;
  Stick& s = g_stick[hand];
  const uint32_t seq = dc->seq.load(std::memory_order_acquire);
  const bool measure = dc->measure.load(std::memory_order_relaxed) != 0;
  // Off, and nobody's watching: a few loads and it's gone.
  if (seq == s.seenSeq.load(std::memory_order_relaxed) && !s.on.load(std::memory_order_relaxed) && !measure && !s.fresh.load(std::memory_order_relaxed)) return f;
  Comp* other = s.axis[1 - axis].load(std::memory_order_acquire);
  Comp* touchC = s.touch.load(std::memory_order_acquire);
  if (s.busy.test_and_set(std::memory_order_acquire)) return f;  // another thread's in it right now: this one report goes as it is
  if (seq != s.seenSeq.load(std::memory_order_relaxed) || s.fresh.exchange(0, std::memory_order_relaxed)) {
    uint32_t got = 1;
    readDriftSettings(dc, hand, s.p, s.fl, got);
    s.seenSeq.store(got, std::memory_order_relaxed);
    s.on.store(s.p.on != 0, std::memory_order_relaxed);
    s.st = drift::State{};
    s.sent[0] = s.sent[1] = 0;
    dc->touchBad[hand].store(0, std::memory_order_relaxed);
  }
  const double now = secondsNow();
  float xy[2];
  xy[axis] = f;
  xy[1 - axis] = other ? other->raw.load(std::memory_order_relaxed) : 0.f;
  const int touch = touchC ? (touchC->raw.load(std::memory_order_relaxed) > 0.5f ? 1 : 0) : -1;
  float o[2];
  drift::fix(s.p, s.fl, s.st, xy[0], xy[1], touch, now, o[0], o[1]);
  // The other axis's answer has changed with this one, and its driver hasn't said anything for a while, or this call started
  // or ended holding a flick back that the other axis's own call a moment ago was half of: send it again.
  bool resend = false;
  const bool retake = s.st.retake;
  s.st.retake = false;
  if (s.p.on && other && std::fabs(o[1 - axis] - s.sent[1 - axis]) > 0.01f && (now - s.reported[1 - axis] > 0.02 || retake) && !other->flags.load(std::memory_order_relaxed)) {
    s.sent[1 - axis] = o[1 - axis];
    resend = true;
  }
  s.sent[axis] = o[axis];
  s.reported[axis] = now;
  s.pending.store(s.st.jumpT >= 0 || s.st.holdT >= 0, std::memory_order_relaxed);
  const bool on = s.p.on != 0, touchBad = s.st.touchBad;
  const uint32_t spikes = s.st.spikes, flicks = s.st.flicks;
  const float learnedX = s.p.cx + s.st.lx, learnedY = s.p.cy + s.st.ly;
  if (measure) {
    const uint32_t n = dc->write[hand].fetch_add(1, std::memory_order_acq_rel);
    fhlive::DriftSample& e = dc->ring[hand][n % fhlive::kDriftRing];
    e.seq.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    e.ms = nowMs();
    e.x = xy[0];
    e.y = xy[1];
    e.ox = o[0];
    e.oy = o[1];
    e.touch = uint8_t(touch < 0 ? 2 : touch);
    e.seq.store(n + 1, std::memory_order_release);
  }
  if (on) {
    fhlive::seqWriteBegin(dc->learnSeq[hand]);
    dc->learned[hand][0] = learnedX;
    dc->learned[hand][1] = learnedY;
    fhlive::seqWriteEnd(dc->learnSeq[hand]);
  }
  s.busy.clear(std::memory_order_release);

  if (other) other->phys.store(o[1 - axis], std::memory_order_relaxed);
  if (on) {
    if (o[axis] != f) dc->fixed[hand].store(dc->fixed[hand].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if (touchBad && !dc->touchBad[hand].load(std::memory_order_relaxed)) dc->touchBad[hand].store(1, std::memory_order_relaxed);
    dc->spikes[hand].store(spikes, std::memory_order_relaxed);
    dc->flicksHeld[hand].store(flicks, std::memory_order_relaxed);
  }
  if (resend) sendRaw(other, o[1 - axis]);
  return o[axis];
}

// RunFrame: a jump that was held back to see if it was a spike or a flick, and that its controller hasn't reported again since
// (some only report a change), goes through now. Without this a stick pushed and held perfectly still could stay where it was.
void flushHeldJumps() {
  if (g_recording.load(std::memory_order_relaxed)) return;
  for (int h = 0; h < 2; ++h) {
    Stick& s = g_stick[h];
    if (!s.pending.load(std::memory_order_relaxed)) continue;
    Comp* x = s.axis[0].load(std::memory_order_acquire);
    Comp* y = s.axis[1].load(std::memory_order_acquire);
    Comp* t = s.touch.load(std::memory_order_acquire);
    if (!x || !y || s.busy.test_and_set(std::memory_order_acquire)) continue;
    const double now = secondsNow();
    float o[2] = {0, 0};
    bool send = false;
    if ((s.st.jumpT >= 0 && now - s.st.jumpT >= 0.006) || drift::holdDue(s.st, now)) {
      const int touch = t ? (t->raw.load(std::memory_order_relaxed) > 0.5f ? 1 : 0) : -1;
      drift::fix(s.p, s.fl, s.st, x->raw.load(std::memory_order_relaxed), y->raw.load(std::memory_order_relaxed), touch, now, o[0], o[1]);
      s.st.retake = false;  // both go below
      s.sent[0] = o[0];
      s.sent[1] = o[1];
      send = true;
    }
    s.pending.store(s.st.jumpT >= 0 || s.st.holdT >= 0, std::memory_order_relaxed);
    s.busy.clear(std::memory_order_release);
    if (!send) continue;
    Comp* both[2] = {x, y};
    for (int a = 0; a < 2; ++a) {
      both[a]->phys.store(o[a], std::memory_order_relaxed);
      if (!both[a]->flags.load(std::memory_order_relaxed)) sendRaw(both[a], o[a]);
    }
  }
}

// RunFrame: which reports are each hand's stick. Looked for again whenever a component or a hand changes.
void findSticks() {
  fhlive::DriftChannel* dc = g_drift.load(std::memory_order_relaxed);
  const uint32_t n = g_compCount.load(std::memory_order_acquire);
  for (int h = 0; h < 2; ++h) {
    const vr::PropertyContainerHandle_t box = g_handContainer[h].load(std::memory_order_relaxed);
    Comp* got[2][3] = {{nullptr, nullptr, nullptr}, {nullptr, nullptr, nullptr}};  // thumbstick, joystick: x, y, touch
    for (uint32_t i = 0; box && i < n; ++i) {
      Comp* c = g_compList[i];
      if (c->container != box) continue;
      static const char* const names[2] = {"/input/thumbstick/", "/input/joystick/"};
      for (int k = 0; k < 2; ++k) {
        const size_t len = strlen(names[k]);
        if (strncmp(c->name, names[k], len) != 0) continue;
        const char* part = c->name + len;
        if (c->scalar && !strcmp(part, "x")) got[k][0] = c;
        else if (c->scalar && !strcmp(part, "y")) got[k][1] = c;
        else if (!c->scalar && !strcmp(part, "touch")) got[k][2] = c;
      }
    }
    const int k = got[0][0] && got[0][1] ? 0 : got[1][0] && got[1][1] ? 1 : -1;
    Comp* x = k >= 0 ? got[k][0] : nullptr;
    Comp* y = k >= 0 ? got[k][1] : nullptr;
    Comp* t = k >= 0 ? got[k][2] : nullptr;
    Stick& s = g_stick[h];
    if (s.axis[0].load() != x || s.axis[1].load() != y || s.touch.load() != t) {
      // The old stick's reports go back to being plain ones before the new one's become a stick's.
      for (int a = 0; a < 2; ++a)
        if (Comp* old = s.axis[a].load()) old->stickRole.store(-1, std::memory_order_relaxed);
      s.axis[0].store(x, std::memory_order_release);
      s.axis[1].store(y, std::memory_order_release);
      s.touch.store(t, std::memory_order_release);
      s.fresh.store(1, std::memory_order_relaxed);
      if (x) logf("stick drift: %s hand, %s%s", h ? "right" : "left", k == 0 ? "/input/thumbstick" : "/input/joystick", t ? ", feels a thumb" : ", no touch sensor");
    }
    if (x) x->stickRole.store(h * 2 + 0, std::memory_order_relaxed);
    if (y) y->stickRole.store(h * 2 + 1, std::memory_order_relaxed);
    if (dc) dc->found[h].store(x ? (t ? 3u : 1u) : 0u, std::memory_order_relaxed);
  }
}

template <class Next, class Value>
vr::EVRInputError onUpdate(Next next, void* self, vr::VRInputComponentHandle_t h, Value v, double offset) {
  fhlive::InputChannel* in = g_in.load(std::memory_order_relaxed);
  if (!in) return next(self, h, v, offset);
  Comp* c = findComp(h);
  if (!c) {
    in->unknownReports.store(in->unknownReports.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    return next(self, h, v, offset);
  }
  in->reports.store(in->reports.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  float f = float(v);
  c->raw.store(f, std::memory_order_relaxed);
  // A drifting stick is fixed first, so everything after this, and the game, gets it fixed. Windows only (CMakeLists):
  // with no stick drift, nothing is ever a stick here, so every report goes on as it came.
  const int role = c->stickRole.load(std::memory_order_relaxed);
#if UTMTFTM_STICK_DRIFT
  if (role >= 0) f = driftFix(role, f);
#endif
  const Value out = role >= 0 ? Value(f) : v;
  c->phys.store(f, std::memory_order_relaxed);
  if (g_recording.load(std::memory_order_relaxed) && holdBackWhileRecording(c)) {
    logReport(in, c, f);
    c->heldBack.store(true, std::memory_order_relaxed);
    return vr::VRInputError_None;
  }
  const uint32_t flags = c->flags.load(std::memory_order_acquire);
  if (!flags) return next(self, h, out, offset);
  if (flags == kHeld) return next(self, h, Value(std::min(std::max(f, c->lo.load(std::memory_order_relaxed)), c->hi.load(std::memory_order_relaxed))), offset);
  if (flags & kRouted)
    if (Comp* to = c->route.load(std::memory_order_acquire)) sendRaw(to, f, offset);
  return vr::VRInputError_None;
}

template <int I> vr::EVRInputError hookCreateBool(void* self, vr::PropertyContainerHandle_t c, const char* name, vr::VRInputComponentHandle_t* h) {
  const vr::EVRInputError r = g_nextCreateBool[I](self, c, name, h);
  if (r == vr::VRInputError_None && h) addComp(*h, c, name, false);
  return r;
}
template <int I> vr::EVRInputError hookUpdateBool(void* self, vr::VRInputComponentHandle_t h, bool v, double t) {
  return onUpdate(g_nextUpdateBool[I], self, h, v, t);
}
template <int I> vr::EVRInputError hookCreateScalar(void* self, vr::PropertyContainerHandle_t c, const char* name, vr::VRInputComponentHandle_t* h, vr::EVRScalarType type, vr::EVRScalarUnits units) {
  const vr::EVRInputError r = g_nextCreateScalar[I](self, c, name, h, type, units);
  if (r == vr::VRInputError_None && h) addComp(*h, c, name, true);
  return r;
}
template <int I> vr::EVRInputError hookUpdateScalar(void* self, vr::VRInputComponentHandle_t h, float v, double t) {
  return onUpdate(g_nextUpdateScalar[I], self, h, v, t);
}
const BoolCreateFn kHookCreateBool[kInputVersions] = {hookCreateBool<0>, hookCreateBool<1>, hookCreateBool<2>, hookCreateBool<3>, hookCreateBool<4>};
const BoolUpdateFn kHookUpdateBool[kInputVersions] = {hookUpdateBool<0>, hookUpdateBool<1>, hookUpdateBool<2>, hookUpdateBool<3>, hookUpdateBool<4>};
const ScalarCreateFn kHookCreateScalar[kInputVersions] = {hookCreateScalar<0>, hookCreateScalar<1>, hookCreateScalar<2>, hookCreateScalar<3>, hookCreateScalar<4>};
const ScalarUpdateFn kHookUpdateScalar[kInputVersions] = {hookUpdateScalar<0>, hookUpdateScalar<1>, hookUpdateScalar<2>, hookUpdateScalar<3>, hookUpdateScalar<4>};

void installInputHooks(vr::IVRDriverContext* ctx) {
  for (int i = 0; i < kInputVersions; ++i) {
    vr::EVRInitError e = vr::VRInitError_None;
    void* input = ctx->GetGenericInterface(kInputVersionNames[i], &e);
    if (!input || e != vr::VRInitError_None) { logf("%s: not offered", kInputVersionNames[i]); continue; }
    void** vtable = *static_cast<void***>(input);
    if (!vtable) continue;
    bool shared = false;  // two versions can share one vtable: hook it once
    for (int k = 0; k < kInputVersions; ++k) shared = shared || vtable[kSlotUpdateBool] == reinterpret_cast<void*>(kHookUpdateBool[k]);
    if (shared) { logf("%s: shares a hooked vtable", kInputVersionNames[i]); continue; }
    g_nextCreateBool[i] = reinterpret_cast<BoolCreateFn>(vtable[kSlotCreateBool]);
    g_nextUpdateBool[i] = reinterpret_cast<BoolUpdateFn>(vtable[kSlotUpdateBool]);
    g_nextCreateScalar[i] = reinterpret_cast<ScalarCreateFn>(vtable[kSlotCreateScalar]);
    g_nextUpdateScalar[i] = reinterpret_cast<ScalarUpdateFn>(vtable[kSlotUpdateScalar]);
    g_inputSelf[i] = input;
    g_inputVtable[i] = vtable;
    const bool ok = writeSlot(&vtable[kSlotCreateBool], reinterpret_cast<void*>(kHookCreateBool[i])) && writeSlot(&vtable[kSlotUpdateBool], reinterpret_cast<void*>(kHookUpdateBool[i])) &&
                    writeSlot(&vtable[kSlotCreateScalar], reinterpret_cast<void*>(kHookCreateScalar[i])) && writeSlot(&vtable[kSlotUpdateScalar], reinterpret_cast<void*>(kHookUpdateScalar[i]));
    logf("%s: %s", kInputVersionNames[i], ok ? "hooked" : "hook failed");
    if (ok && g_inputMain < 0) g_inputMain = i;
  }
}

void removeInputHooks() {
  for (int i = 0; i < kInputVersions; ++i) {
    void** v = g_inputVtable[i];
    if (!v) continue;
    if (v[kSlotCreateBool] == reinterpret_cast<void*>(kHookCreateBool[i])) writeSlot(&v[kSlotCreateBool], reinterpret_cast<void*>(g_nextCreateBool[i]));
    if (v[kSlotUpdateBool] == reinterpret_cast<void*>(kHookUpdateBool[i])) writeSlot(&v[kSlotUpdateBool], reinterpret_cast<void*>(g_nextUpdateBool[i]));
    if (v[kSlotCreateScalar] == reinterpret_cast<void*>(kHookCreateScalar[i])) writeSlot(&v[kSlotCreateScalar], reinterpret_cast<void*>(g_nextCreateScalar[i]));
    if (v[kSlotUpdateScalar] == reinterpret_cast<void*>(kHookUpdateScalar[i])) writeSlot(&v[kSlotUpdateScalar], reinterpret_cast<void*>(g_nextUpdateScalar[i]));
    g_inputVtable[i] = nullptr;
  }
}

// ---------------- what RunFrame works from, built from the overlay's table
struct Set { Comp* c; float v; };
struct PlayStep {
  uint32_t delayMs = 0;
  std::vector<Set> set;
  std::vector<Comp*> letGo;
};
struct Playing {
  std::vector<PlayStep> steps;
  std::vector<Comp*> held;
  bool running = false;
  size_t at = 0;
  uint32_t due = 0;
};
struct Macro {
  Comp* source = nullptr;
  std::vector<Comp*> taken;
  bool repeat = false;
  bool was = false;
  bool fresh = false;  // this press started after it was armed, so holding it on can go round again
  Playing play;
};
struct Route { Comp* from; Comp* to; };
// Something to watch: a press or a touch, or a stick pushed one way (sign +1 or -1 along x or y).
struct Probe { Comp* c = nullptr; int sign = 0; };
struct Chord {
  std::vector<Probe> sources;
  std::vector<Set> set;
  std::vector<Comp*> held;
  bool on = false;
};
// One part of a control doing another's job, when that isn't simply one report sent as another's: a stick pushed one way
// pressing a button, a button pushing a stick, or one press doing several things. Its own reports stop reaching the game.
struct Link {
  Probe test;
  std::vector<Comp*> taken;
  std::vector<Set> set;
  std::vector<Comp*> held;
  bool on = false;
};
// A stick's x or y kept between lo and hi: north set to do nothing keeps y at 0 or below, south at 0 or above.
struct Hold { Comp* c; float lo, hi; };
struct Compiled {
  std::vector<Macro> macros;
  std::vector<Route> routes;
  std::vector<Chord> chords;
  std::vector<Link> links;
  std::vector<Hold> holds;
};
Compiled g_run;
bool g_armed = false;
uint32_t g_seenSeq = 1, g_seenComps = 0, g_seenDevice[2] = {fhlive::kNoDevice, fhlive::kNoDevice};
bool g_wasRecording = false;
std::chrono::steady_clock::time_point g_clockStart;

uint32_t nowMs() { return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_clockStart).count()); }
// Wraps after 49 days, so times are compared by how far apart they are.
bool reached(uint32_t now, uint32_t when) { return int32_t(now - when) >= 0; }

Comp* compAt(int hand, const char* path, const char* part) {
  if (hand != 0 && hand != 1) return nullptr;
  const vr::PropertyContainerHandle_t want = g_handContainer[hand].load(std::memory_order_relaxed);
  if (!want) return nullptr;
  char name[64];
  snprintf(name, sizeof name, "%s/%s", path, part);
  // The newest first: a controller that was switched off and on again sets everything up again.
  for (uint32_t n = g_compCount.load(std::memory_order_acquire); n-- > 0;) {
    Comp* c = g_compList[n];
    if (c->container == want && !strcmp(c->name, name)) return c;
  }
  return nullptr;
}

void takeOver(Comp* c) { c->flags.fetch_or(kTaken, std::memory_order_acq_rel); }
void hold(Comp* c, float v) {
  ++c->holds;
  takeOver(c);
  sendRaw(c, v);
}
void letGo(Comp* c) {
  if (c->holds > 0) --c->holds;
  if (c->holds > 0) return;
  if (!c->mine) c->flags.fetch_and(~kTaken, std::memory_order_acq_rel);
  if (c->mine) sendRaw(c, 0.f);
  else sendPhys(c);
}

void pressInto(int hand, const char* path, std::vector<Set>& set) {
  for (const char* part : {"touch", "value", "force", "click"})
    if (Comp* c = compAt(hand, path, part)) set.push_back({c, 1.f});
}
void pressesOf(int hand, const char* path, std::vector<Comp*>& out) {
  for (const char* part : {"click", "force", "value", "touch"})
    if (Comp* c = compAt(hand, path, part)) out.push_back(c);
}

// What a macro's button says it's doing. Pushed through a trigger's pull if it has no click of its own.
Comp* sourceOf(int hand, const char* path, bool onTouch) {
  if (onTouch) return compAt(hand, path, "touch");
  if (Comp* c = compAt(hand, path, "click")) return c;
  return compAt(hand, path, "value");
}
bool isActive(const Comp* c, bool was) {
  const float v = c->phys.load(std::memory_order_relaxed);
  if (!c->scalar) return v > 0.5f;
  return was ? v > 0.4f : v > 0.75f;
}
bool probeOn(const Probe& p, bool was) {
  if (!p.c) return false;
  if (!p.sign) return isActive(p.c, was);
  const float v = p.c->phys.load(std::memory_order_relaxed) * float(p.sign);
  return was ? v > 0.4f : v > 0.6f;  // SteamVR's own d-pad goes off a little past halfway
}
// North is up the y axis, east along x, south down y, west back along x.
Probe wayProbe(int hand, const char* path, int way) {
  Probe p;
  p.c = compAt(hand, path, way == 1 || way == 3 ? "x" : "y");
  p.sign = way == 0 || way == 1 ? 1 : -1;
  return p;
}

// ---------------- the parts of a control a link names
bool isWay(uint8_t part) { return part >= fhlive::LinkNorth && part <= fhlive::LinkWest; }
// Its own reports, which stop reaching the game while another part does its job. A stick pushed one way only shares them.
void reportsOf(int hand, const char* path, uint8_t part, std::vector<Comp*>& out) {
  switch (part) {
    case fhlive::LinkClick:
      if (Comp* c = compAt(hand, path, "click")) out.push_back(c);
      else
        for (const char* n : {"value", "force"})
          if (Comp* v = compAt(hand, path, n)) out.push_back(v);
      break;
    case fhlive::LinkTouch:
      if (Comp* c = compAt(hand, path, "touch")) out.push_back(c);
      break;
    case fhlive::LinkValue:
      if (Comp* c = compAt(hand, path, "value")) out.push_back(c);
      else if (Comp* f = compAt(hand, path, "force")) out.push_back(f);
      break;
    case fhlive::LinkMove:
      for (const char* n : {"x", "y"})
        if (Comp* c = compAt(hand, path, n)) out.push_back(c);
      break;
    default: break;
  }
}
// What makes the game think that part's doing its thing.
void doing(int hand, const char* path, uint8_t part, float amount, std::vector<Set>& out) {
  if (isWay(part)) {
    const int way = part - fhlive::LinkNorth;
    if (Comp* c = compAt(hand, path, way == 1 || way == 3 ? "x" : "y")) out.push_back({c, way == 0 || way == 1 ? 1.f : -1.f});
    if (Comp* c = compAt(hand, path, "touch")) out.push_back({c, 1.f});  // a thumb pushing a stick is on it
    return;
  }
  std::vector<Comp*> comps;
  reportsOf(hand, path, part, comps);
  for (Comp* c : comps) out.push_back({c, part == fhlive::LinkValue ? amount : 1.f});
}

void stopPlaying(Playing& p) {
  for (Comp* c : p.held) letGo(c);
  p.held.clear();
  p.running = false;
}

void startPlaying(Playing& p, uint32_t now) {
  p.running = true;
  p.at = 0;
  p.due = now;
}

// One step each time at most, so the game has a chance to see a press before its release.
void tickPlaying(Playing& p, uint32_t now) {
  if (!p.running) return;
  if (p.at < p.steps.size() && reached(now, p.due)) {
    const PlayStep& s = p.steps[p.at];
    for (const Set& a : s.set) {
      hold(a.c, a.v);
      p.held.push_back(a.c);
    }
    for (Comp* c : s.letGo) {
      auto it = std::find(p.held.begin(), p.held.end(), c);
      if (it == p.held.end()) continue;
      p.held.erase(it);
      letGo(c);
    }
    ++p.at;
    if (p.at < p.steps.size()) p.due = now + p.steps[p.at].delayMs;
    else p.due = now + 20;  // the last one gets a moment on screen too
    return;
  }
  if (p.at >= p.steps.size() && reached(now, p.due)) stopPlaying(p);
}

// Tell SteamVR what your hands are doing, for everything this was keeping from it.
void standDown() {
  if (!g_armed) return;
  for (Macro& m : g_run.macros) {
    stopPlaying(m.play);
    for (Comp* c : m.taken) {
      c->mine = false;
      if (c->holds == 0) {
        c->flags.fetch_and(~kTaken, std::memory_order_acq_rel);
        sendPhys(c);
      }
    }
  }
  for (Chord& ch : g_run.chords) {
    for (Comp* c : ch.held) letGo(c);
    ch.held.clear();
    ch.on = false;
  }
  for (Link& l : g_run.links) {
    for (Comp* c : l.held) letGo(c);
    l.held.clear();
    l.on = false;
    for (Comp* c : l.taken) {
      c->mine = false;
      if (c->holds == 0) {
        c->flags.fetch_and(~kTaken, std::memory_order_acq_rel);
        sendPhys(c);
      }
    }
  }
  for (Route& r : g_run.routes) {
    r.from->route.store(nullptr, std::memory_order_release);
    r.from->flags.fetch_and(~(kTaken | kRouted), std::memory_order_acq_rel);
    sendPhys(r.from);
    if (r.to) sendPhys(r.to);
  }
  for (Hold& h : g_run.holds) {
    h.c->flags.fetch_and(~kHeld, std::memory_order_acq_rel);
    sendPhys(h.c);
  }
  g_armed = false;
}

void arm() {
  if (g_armed) return;
  for (Macro& m : g_run.macros) {
    for (Comp* c : m.taken) {
      c->mine = true;
      takeOver(c);
      if (c->phys.load(std::memory_order_relaxed) != 0.f) sendRaw(c, 0.f);  // the game shouldn't be left thinking it's still held
    }
    m.was = m.source && isActive(m.source, false);  // something you're already holding has to be let go and pressed again
    m.fresh = false;
  }
  for (Route& r : g_run.routes) {
    r.from->route.store(r.to, std::memory_order_release);
    r.from->flags.fetch_or(kTaken | kRouted, std::memory_order_acq_rel);
    if (r.from->phys.load(std::memory_order_relaxed) != 0.f) sendRaw(r.from, 0.f);
  }
  for (Link& l : g_run.links)
    for (Comp* c : l.taken) {
      c->mine = true;
      takeOver(c);
      if (c->phys.load(std::memory_order_relaxed) != 0.f) sendRaw(c, 0.f);
    }
  for (Hold& h : g_run.holds) {
    h.c->lo.store(h.lo, std::memory_order_relaxed);
    h.c->hi.store(h.hi, std::memory_order_relaxed);
    h.c->flags.fetch_or(kHeld, std::memory_order_acq_rel);
    sendPhys(h.c);  // a stick already pushed that way goes back to the middle now
  }
  g_armed = true;
}

void compile(const fhlive::InputTable& t) {
  g_run = Compiled{};
  for (uint32_t i = 0; i < t.macros && i < fhlive::kMaxMacros; ++i) {
    const fhlive::WireMacro& w = t.macro[i];
    Macro m;
    m.source = sourceOf(w.hand, w.path, w.onTouch != 0);
    if (!m.source) continue;  // that controller isn't on yet
    m.repeat = w.repeat != 0;
    if (w.onTouch) m.taken.push_back(m.source);
    else
      for (const char* part : {"click", "value", "force"})
        if (Comp* c = compAt(w.hand, w.path, part)) m.taken.push_back(c);
    for (uint32_t s = 0; s < w.count && s < fhlive::kMaxSteps; ++s) {
      const fhlive::WireStep& ws = w.steps[s];
      PlayStep step;
      step.delayMs = ws.delayMs;
      switch (ws.kind) {
        case fhlive::StepPress: pressInto(ws.hand, ws.path, step.set); break;
        case fhlive::StepRelease: pressesOf(ws.hand, ws.path, step.letGo); break;
        case fhlive::StepTouch:
          if (Comp* c = compAt(ws.hand, ws.path, "touch")) step.set.push_back({c, 1.f});
          break;
        case fhlive::StepUntouch:
          if (Comp* c = compAt(ws.hand, ws.path, "touch")) step.letGo.push_back(c);
          break;
        case fhlive::StepPush:
          if (Comp* c = compAt(ws.hand, ws.path, "touch")) step.set.push_back({c, 1.f});
          if (Comp* c = compAt(ws.hand, ws.path, "x")) step.set.push_back({c, ws.x / 100.f});
          if (Comp* c = compAt(ws.hand, ws.path, "y")) step.set.push_back({c, ws.y / 100.f});
          break;
        case fhlive::StepCentre:
          for (const char* part : {"x", "y", "touch"})
            if (Comp* c = compAt(ws.hand, ws.path, part)) step.letGo.push_back(c);
          break;
        default: break;
      }
      m.play.steps.push_back(std::move(step));
    }
    g_run.macros.push_back(std::move(m));
  }
  for (uint32_t i = 0; i < t.routes && i < fhlive::kMaxRoutes; ++i) {
    const fhlive::WireRoute& w = t.route[i];
    for (const char* part : {"click", "touch", "value", "force", "x", "y"}) {
      Comp* from = compAt(w.fromHand, w.from, part);
      if (!from) continue;
      Comp* to = w.toHand == fhlive::kNoHand ? nullptr : compAt(w.toHand, w.to, part);
      g_run.routes.push_back({from, to});
    }
  }
  for (uint32_t i = 0; i < t.chords && i < fhlive::kMaxChords; ++i) {
    const fhlive::WireChord& w = t.chord[i];
    Chord ch;
    bool complete = w.count > 0;
    for (uint32_t k = 0; k < w.count && k < fhlive::kMaxChordInputs; ++k) {
      const uint8_t state = w.in[k].onTouch;
      Probe p;
      if (state >= fhlive::ChordNorth && state <= fhlive::ChordWest) p = wayProbe(w.in[k].hand, w.in[k].path, state - fhlive::ChordNorth);
      else p.c = sourceOf(w.in[k].hand, w.in[k].path, state != 0);
      if (!p.c) complete = false;
      else ch.sources.push_back(p);
    }
    pressInto(w.targetHand, w.target, ch.set);
    if (complete && !ch.set.empty()) g_run.chords.push_back(std::move(ch));
  }

  // Links, gathered by the part they come from: several from one part all happen together.
  const uint32_t links = std::min(t.links, fhlive::kMaxLinks);
  bool done[fhlive::kMaxLinks] = {false};
  for (uint32_t i = 0; i < links; ++i) {
    if (done[i]) continue;
    const fhlive::WireLink& w = t.link[i];
    std::vector<const fhlive::WireLink*> group;
    for (uint32_t k = i; k < links; ++k) {
      const fhlive::WireLink& o = t.link[k];
      if (!done[k] && o.fromHand == w.fromHand && o.fromPart == w.fromPart && !strncmp(o.from, w.from, sizeof o.from)) {
        group.push_back(&o);
        done[k] = true;
      }
    }
    char from[sizeof w.from + 1] = {0};
    memcpy(from, w.from, sizeof w.from);
    std::vector<Comp*> own;
    reportsOf(w.fromHand, from, w.fromPart, own);
    // One report sent as another's of the same kind happens in the hook as it arrives, the way a swap does.
    const fhlive::WireLink& g = *group[0];
    char to[sizeof g.to + 1] = {0};
    memcpy(to, g.to, sizeof g.to);
    const bool nothing = g.toHand == fhlive::kNoHand;
    // A stick pushed one way that does nothing: a binding file can't take one way out of a stick the game reads as a stick,
    // so that way of x or y is held at the middle instead (MMeNDtal, 0.6.0: Y+ and Y- set to nothing still moved).
    if (isWay(w.fromPart) && nothing && group.size() == 1) {
      const Probe p = wayProbe(w.fromHand, from, w.fromPart - fhlive::LinkNorth);
      if (!p.c) continue;  // that controller isn't on yet
      auto h = std::find_if(g_run.holds.begin(), g_run.holds.end(), [&](const Hold& x) { return x.c == p.c; });
      if (h == g_run.holds.end()) {
        g_run.holds.push_back({p.c, -1.f, 1.f});
        h = g_run.holds.end() - 1;
      }
      (p.sign > 0 ? h->hi : h->lo) = 0.f;
      continue;
    }
    const bool sameKind = group.size() == 1 && !isWay(w.fromPart) && (nothing || (g.toPart == w.fromPart && (g.toPart != fhlive::LinkValue || g.amount == 1.f)));
    if (sameKind) {
      if (w.fromPart == fhlive::LinkMove) {
        for (const char* n : {"x", "y"})  // across to across and up to up
          if (Comp* f = compAt(w.fromHand, from, n)) g_run.routes.push_back({f, nothing ? nullptr : compAt(g.toHand, to, n)});
      } else {
        std::vector<Comp*> theirs;
        if (!nothing) reportsOf(g.toHand, to, g.toPart, theirs);
        for (size_t k = 0; k < own.size(); ++k) g_run.routes.push_back({own[k], theirs.empty() ? nullptr : theirs[std::min(k, theirs.size() - 1)]});
      }
      continue;
    }
    if (w.fromPart == fhlive::LinkMove) continue;  // a whole stick's movement only goes onto another's
    Link l;
    if (isWay(w.fromPart)) l.test = wayProbe(w.fromHand, from, w.fromPart - fhlive::LinkNorth);
    else {
      l.test.c = own.empty() ? nullptr : own[0];
      l.taken = own;
    }
    if (!l.test.c) continue;  // that controller isn't on yet
    for (const fhlive::WireLink* o : group) {
      if (o->toHand == fhlive::kNoHand) continue;
      char there[sizeof o->to + 1] = {0};
      memcpy(there, o->to, sizeof o->to);
      doing(o->toHand, there, o->toPart, o->amount, l.set);
    }
    g_run.links.push_back(std::move(l));
  }
}

void readTable(fhlive::InputChannel* in, fhlive::InputTable& t, uint32_t& seq) {
  for (int tries = 0; tries < 8; ++tries) {
    const uint32_t s0 = in->tableSeq.load(std::memory_order_acquire);
    if (s0 & 1) { spinPause(); continue; }
    memcpy(&t, &in->table, sizeof t);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (in->tableSeq.load(std::memory_order_acquire) != s0) continue;
    seq = s0;
    return;
  }
}

void refreshHands(fhlive::DriverChannel* ch, bool& changed) {
  for (int h = 0; h < 2; ++h) {
    const uint32_t dev = ch->magic == fhlive::kDriverMagic ? ch->device[h] : fhlive::kNoDevice;
    if (dev == g_seenDevice[h]) continue;
    g_seenDevice[h] = dev;
    changed = true;
    g_handContainer[h].store(dev == fhlive::kNoDevice ? 0 : vr::VRPropertiesRaw()->TrackedDeviceToPropertyContainer(dev), std::memory_order_relaxed);
  }
}

void tickInput() {
  fhlive::InputChannel* in = g_in.load(std::memory_order_relaxed);
  fhlive::DriverChannel* ch = g_ch.load(std::memory_order_relaxed);
  if (!in || !ch) return;
  in->ticks.store(in->ticks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  const uint32_t now = nowMs();
  in->nowMs.store(now, std::memory_order_relaxed);

  // Recording ends by itself unless the overlay keeps asking.
  const uint32_t until = in->recordUntilMs.load(std::memory_order_relaxed);
  const bool recording = until != 0 && !reached(now, until);
  if (recording != g_wasRecording) {
    g_wasRecording = recording;
    g_recording.store(recording, std::memory_order_relaxed);
    if (!recording) {
      for (uint32_t n = g_compCount.load(std::memory_order_acquire), i = 0; i < n; ++i)
        if (g_compList[i]->heldBack.exchange(false, std::memory_order_relaxed) && !g_compList[i]->flags.load(std::memory_order_relaxed)) sendPhys(g_compList[i]);
    } else {
      for (uint32_t n = g_compCount.load(std::memory_order_acquire), i = 0; i < n; ++i) g_compList[i]->lastLogged = -2;
    }
  }

  // What to do has changed: stand down from the old table first, so nothing stays held.
  const uint32_t seq = in->tableSeq.load(std::memory_order_acquire);
  const uint32_t comps = g_compCount.load(std::memory_order_acquire);
  bool handsChanged = false;
  refreshHands(ch, handsChanged);
  if (!(seq & 1) && (seq != g_seenSeq || comps != g_seenComps || handsChanged)) {
    standDown();
    static fhlive::InputTable table;
    uint32_t read = g_seenSeq;
    readTable(in, table, read);
    g_seenSeq = read;
    g_seenComps = comps;
    compile(table);
#if UTMTFTM_STICK_DRIFT
    findSticks();
#endif
    logf("buttons: %u known, %zu macros, %zu swaps, %zu live combos, %zu links, %zu held ways", comps, g_run.macros.size(), g_run.routes.size(), g_run.chords.size(), g_run.links.size(), g_run.holds.size());
  }

#if UTMTFTM_STICK_DRIFT
  flushHeldJumps();
#endif
  const bool wanted = in->enabled.load(std::memory_order_relaxed) != 0 && !recording;
  if (wanted != g_armed) {
    if (wanted) arm();
    else standDown();
  }

  if (!g_armed) return;
  for (Macro& m : g_run.macros) {
    const bool pressed = m.source && isActive(m.source, m.was);
    if (pressed && !m.was) {
      m.fresh = true;
      if (!m.play.running) {
        startPlaying(m.play, now);
        in->macrosPlayed.store(in->macrosPlayed.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
      }
    }
    if (!pressed) m.fresh = false;
    tickPlaying(m.play, now);
    // Held down on a repeating one, it goes round again. Not for a press from before it was armed, like the B that just cancelled
    // placing a hand: that one has to be let go and pressed again, the same as it does for one that plays once.
    if (m.repeat && pressed && !m.play.running && m.fresh) startPlaying(m.play, now + 50);
    m.was = pressed;
  }
  for (Link& l : g_run.links) {
    const bool on = probeOn(l.test, l.on);
    if (on == l.on) continue;
    l.on = on;
    if (on) {
      for (const Set& a : l.set) {
        hold(a.c, a.v);
        l.held.push_back(a.c);
      }
    } else {
      for (Comp* c : l.held) letGo(c);
      l.held.clear();
    }
  }
  for (Chord& ch2 : g_run.chords) {
    bool all = true;
    for (const Probe& s : ch2.sources) all = all && probeOn(s, ch2.on);
    if (all == ch2.on) continue;
    ch2.on = all;
    if (all) {
      for (const Set& a : ch2.set) {
        hold(a.c, a.v);
        ch2.held.push_back(a.c);
      }
    } else {
      for (Comp* c : ch2.held) letGo(c);
      ch2.held.clear();
    }
  }
}

void startInput(vr::IVRDriverContext* ctx, fhlive::InputChannel* in) {
  g_clockStart = std::chrono::steady_clock::now();
  // Nothing from last time counts. The overlay fills all this in once it's up.
  in->enabled.store(0, std::memory_order_relaxed);
  in->recordUntilMs.store(0, std::memory_order_relaxed);
  in->components.store(0, std::memory_order_relaxed);
  in->reports.store(0, std::memory_order_relaxed);
  in->unknownReports.store(0, std::memory_order_relaxed);
  in->macrosPlayed.store(0, std::memory_order_relaxed);
  in->ticks.store(0, std::memory_order_relaxed);
  in->evWrite.store(0, std::memory_order_relaxed);
  in->nowMs.store(0, std::memory_order_relaxed);
  fhlive::seqWriteBegin(in->tableSeq);
  in->table.macros = in->table.routes = in->table.chords = in->table.links = 0;
  fhlive::seqWriteEnd(in->tableSeq);
  g_in.store(in, std::memory_order_release);
  installInputHooks(ctx);
  in->features.store(g_inputMain >= 0 ? fhlive::kFeatureLinks | fhlive::kFeatureWays | fhlive::kFeatureHold : 0, std::memory_order_relaxed);
  if (g_inputMain >= 0) in->magic.store(fhlive::kInputMagic, std::memory_order_release);
}

void stopInput() {
  standDown();
  g_recording.store(false, std::memory_order_relaxed);
  if (fhlive::InputChannel* in = g_in.load(std::memory_order_relaxed)) {
    in->magic.store(0, std::memory_order_release);
    in->features.store(0, std::memory_order_relaxed);
  }
  removeInputHooks();
  g_in.store(nullptr, std::memory_order_release);
  g_run = Compiled{};
}

class Provider : public vr::IServerTrackedDeviceProvider {
 public:
  vr::EVRInitError Init(vr::IVRDriverContext* ctx) override {
    VR_INIT_SERVER_DRIVER_CONTEXT(ctx);
    fhlive::Shared* shm = mapShared();
    if (!shm) { logf("couldn't open live.shm (%d): offsets are off", lastError()); return vr::VRInitError_None; }
    g_ch.store(&shm->driver, std::memory_order_release);
    // Nothing is applied until the overlay says which devices are the hands this time.
    fhlive::DriverChannel* ch = &shm->driver;
    fhlive::seqWriteBegin(ch->seq);
    ch->magic = 0;
    fhlive::seqWriteEnd(ch->seq);
    fhlive::DeviceOffset none[2] = {kIdentity, kIdentity};
    publishApplied(ch, none);
    // Decaffeinate's settings stay from last time, like the offsets: they only act once the overlay says which devices are the hands.
    for (int h = 0; h < 2; ++h) shm->decaf.smoothed[h].store(0, std::memory_order_relaxed);
    g_dc.store(&shm->decaf, std::memory_order_release);
    // A hand left held from before, by an overlay that's gone, mustn't follow anything now.
    fhlive::seqWriteBegin(shm->drag.seq);
    shm->drag.active = 0;
    fhlive::seqWriteEnd(shm->drag.seq);
    g_drag.store(&shm->drag, std::memory_order_release);
#if UTMTFTM_STICK_DRIFT
    // Stick drift: the settings stay from last time, like Decaffeinate's. What it found and counted starts again.
    shm->drift.measure.store(0, std::memory_order_relaxed);
    for (int h = 0; h < 2; ++h) {
      shm->drift.found[h].store(0, std::memory_order_relaxed);
      shm->drift.touchBad[h].store(0, std::memory_order_relaxed);
      shm->drift.spikes[h].store(0, std::memory_order_relaxed);
      shm->drift.fixed[h].store(0, std::memory_order_relaxed);
      shm->drift.flicksHeld[h].store(0, std::memory_order_relaxed);
    }
    g_drift.store(&shm->drift, std::memory_order_release);
#endif
    // Lying down: a turn left on by an overlay that's gone mustn't turn anything at the start. The overlay turns it again.
    fhlive::seqWriteBegin(shm->lie.seq);
    shm->lie.on = 0;
    fhlive::seqWriteEnd(shm->lie.seq);
    shm->lie.turned.store(0, std::memory_order_relaxed);
    shm->lie.remoteDash.store(0, std::memory_order_relaxed);
    g_lie.store(&shm->lie, std::memory_order_release);
    installHooks(ctx);
    startRemoteDash(ctx);
    startInput(ctx, &shm->input);
    shm->decaf.magic.store(fhlive::kDecafMagic, std::memory_order_release);
    shm->drag.magic.store(fhlive::kDragMagic, std::memory_order_release);
    shm->lie.magic.store(fhlive::kLieMagic, std::memory_order_release);
#if UTMTFTM_STICK_DRIFT
    shm->drift.flickMagic.store(fhlive::kFlickMagic, std::memory_order_release);  // and knows this one holds flicks back
    shm->drift.magic.store(fhlive::kDriftMagic, std::memory_order_release);  // so the program offers the Sticks page
#endif
    logf("loaded");
    return vr::VRInitError_None;
  }
  void Cleanup() override {
    stopInput();
    if (fhlive::DecafChannel* dc = g_dc.load(std::memory_order_relaxed)) dc->magic.store(0, std::memory_order_release);
    if (fhlive::DragChannel* dg = g_drag.load(std::memory_order_relaxed)) dg->magic.store(0, std::memory_order_release);
    if (fhlive::LieChannel* lc = g_lie.load(std::memory_order_relaxed)) lc->magic.store(0, std::memory_order_release);
    if (fhlive::DriftChannel* dr = g_drift.load(std::memory_order_relaxed)) {
      dr->magic.store(0, std::memory_order_release);
      dr->flickMagic.store(0, std::memory_order_release);
    }
    stopRemoteDash();
    removeHooks();
    g_drag.store(nullptr, std::memory_order_release);
    g_lie.store(nullptr, std::memory_order_release);
    g_drift.store(nullptr, std::memory_order_release);
    g_dc.store(nullptr, std::memory_order_release);
    closeShared();
    VR_CLEANUP_SERVER_DRIVER_CONTEXT();
  }
  const char* const* GetInterfaceVersions() override { return vr::k_InterfaceVersions; }
  void RunFrame() override {
    tickRemoteDash();
    tickInput();
  }
  bool ShouldBlockStandbyMode() override { return false; }
  void EnterStandby() override {}
  void LeaveStandby() override {}
};

Provider g_provider;

}  // namespace

extern "C" FH_EXPORT void* HmdDriverFactory(const char* name, int* code) {
  if (!strcmp(name, vr::IServerTrackedDeviceProvider_Version)) return &g_provider;
  if (code) *code = vr::VRInitError_Init_InterfaceNotFound;
  return nullptr;
}
