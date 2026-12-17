// Proves the SteamVR driver with no headset: the real library is loaded the way vrserver loads it and handed a
// fake host, so poses go through the real hook exactly as a device driver's would.
// This file can't share a translation unit with openvr.h, so it works on the channel in live.h directly.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <openvr_driver.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "decaf.h"
#include "driver/vrpaths.h"
#include "live.h"
#include "vrlinkdash.h"

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d  %s  ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

// A streaming headset's part that takes finished frames (Steam Link's), in both versions SteamVR uses. It keeps the last
// layer it was handed, the way the headset's driver would send it on.
// IVRDriverDirectModeComponent_009, as SteamVR 2.15's header has it: 008's calls in the same order, each eye 4 bytes longer.
struct EyeV9 {
  vr::IVRDriverDirectModeComponent::SubmitLayerPerEye_t e;
  float predictedSecs;
};
class FramesV9 {
 public:
  virtual void CreateSwapTextureSet(uint32_t, const void*, void*) {}
  virtual void DestroySwapTextureSet(vr::SharedTextureHandle_t) {}
  virtual void DestroyAllSwapTextureSets(uint32_t) {}
  virtual void GetNextSwapTextureSetIndex(vr::SharedTextureHandle_t[2], uint32_t (*)[2]) {}
  virtual void SubmitLayer(const EyeV9 (&eyes)[2]) { memcpy(got, eyes, sizeof got); ++layers; }
  virtual void Present(vr::SharedTextureHandle_t) {}
  virtual void PostPresent(const void*) {}
  virtual void GetFrameTiming(void*) {}
  EyeV9 got[2];
  int layers = 0;
};
struct FramesV8 : vr::IVRDriverDirectModeComponent {
  void SubmitLayer(const SubmitLayerPerEye_t (&eyes)[2]) override { memcpy(got, eyes, sizeof got); ++layers; }
  SubmitLayerPerEye_t got[2];
  int layers = 0;
};
// A device driver's device: all it does here is hand out its frame part.
struct FakeHeadset : vr::ITrackedDeviceServerDriver {
  void* part = nullptr;
  const char* version = "";
  vr::EVRInitError Activate(uint32_t) override { return vr::VRInitError_None; }
  void Deactivate() override {}
  void EnterStandby() override {}
  void* GetComponent(const char* n) override { return !strcmp(n, version) ? part : nullptr; }
  void DebugRequest(const char*, char* b, uint32_t s) override { if (s) b[0] = 0; }
  vr::DriverPose_t GetPose() override { return vr::DriverPose_t{}; }
};
struct FakeController : FakeHeadset {  // a class of its own, so a vtable of its own
  void EnterStandby() override {}
};

struct FakeHost : vr::IVRServerDriverHost {
  uint32_t which = 0, size = 0;
  int calls = 0;
  unsigned char last[512] = {0};
  vr::IVRServerDriverHost* passOnTo = nullptr;  // acts like an older interface handing the pose to a newer, hooked one
  // What vrserver does with a new device: starts it, then asks for the part that takes finished frames, newest version first.
  void* frames = nullptr;
  std::string framesVersion;
  bool TrackedDeviceAdded(const char*, vr::ETrackedDeviceClass, vr::ITrackedDeviceServerDriver* d) override {
    vr::ITrackedDeviceServerDriver* volatile dev = d;
    dev->Activate(0);
    frames = nullptr;
    framesVersion.clear();
    for (const char* v : {"IVRDriverDirectModeComponent_009", "IVRDriverDirectModeComponent_008"}) {
      if ((frames = dev->GetComponent(v))) { framesVersion = v; break; }
    }
    return true;
  }
  void TrackedDevicePoseUpdated(uint32_t w, const vr::DriverPose_t& p, uint32_t s) override {
    if (passOnTo) {
      vr::IVRServerDriverHost* to = passOnTo;
      passOnTo = nullptr;
      to->TrackedDevicePoseUpdated(w, p, s);
      return;
    }
    which = w; size = s; ++calls;
    memcpy(last, &p, s);
  }
  void VsyncEvent(double) override {}
  void VendorSpecificEvent(uint32_t, vr::EVREventType, const vr::VREvent_Data_t&, double) override {}
  bool IsExiting() override { return false; }
  bool PollNextEvent(vr::VREvent_t*, uint32_t) override { return false; }
  void GetRawTrackedDevicePoses(float, vr::TrackedDevicePose_t*, uint32_t) override {}
  void RequestRestart(const char*, const char*, const char*, const char*) override {}
  uint32_t GetFrameTimings(vr::Compositor_FrameTiming*, uint32_t) override { return 0; }
  void SetDisplayEyeToHead(uint32_t, const vr::HmdMatrix34_t&, const vr::HmdMatrix34_t&) override {}
  void SetDisplayProjectionRaw(uint32_t, const vr::HmdRect2_t&, const vr::HmdRect2_t&) override {}
  void SetRecommendedRenderTargetSize(uint32_t, uint32_t, uint32_t) override {}
  const vr::DriverPose_t& pose() const { return *reinterpret_cast<const vr::DriverPose_t*>(last); }
};

// Where SteamVR would hear about buttons. It remembers what it was told, in order.
struct FakeInput : vr::IVRDriverInput {
  struct Heard { vr::VRInputComponentHandle_t h; float v; };
  std::mutex m;
  std::vector<Heard> heard;
  vr::VRInputComponentHandle_t next = 100;
  vr::EVRInputError CreateBooleanComponent(vr::PropertyContainerHandle_t, const char*, vr::VRInputComponentHandle_t* h) override { *h = next++; return vr::VRInputError_None; }
  vr::EVRInputError UpdateBooleanComponent(vr::VRInputComponentHandle_t h, bool v, double) override {
    std::lock_guard<std::mutex> lock(m);
    heard.push_back({h, v ? 1.f : 0.f});
    return vr::VRInputError_None;
  }
  vr::EVRInputError CreateScalarComponent(vr::PropertyContainerHandle_t, const char*, vr::VRInputComponentHandle_t* h, vr::EVRScalarType, vr::EVRScalarUnits) override { *h = next++; return vr::VRInputError_None; }
  vr::EVRInputError UpdateScalarComponent(vr::VRInputComponentHandle_t h, float v, double) override {
    std::lock_guard<std::mutex> lock(m);
    heard.push_back({h, v});
    return vr::VRInputError_None;
  }
  vr::EVRInputError CreateHapticComponent(vr::PropertyContainerHandle_t, const char*, vr::VRInputComponentHandle_t*) override { return vr::VRInputError_None; }
  vr::EVRInputError CreateSkeletonComponent(vr::PropertyContainerHandle_t, const char*, const char*, const char*, vr::EVRSkeletalTrackingLevel, const vr::VRBoneTransform_t*, uint32_t, vr::VRInputComponentHandle_t*) override { return vr::VRInputError_None; }
  vr::EVRInputError UpdateSkeletonComponent(vr::VRInputComponentHandle_t, vr::EVRSkeletalMotionRange, const vr::VRBoneTransform_t*, uint32_t) override { return vr::VRInputError_None; }
};

struct FakeProperties : vr::IVRProperties {
  vr::ETrackedPropertyError ReadPropertyBatch(vr::PropertyContainerHandle_t, vr::PropertyRead_t*, uint32_t) override { return vr::TrackedProp_Success; }
  vr::ETrackedPropertyError WritePropertyBatch(vr::PropertyContainerHandle_t, vr::PropertyWrite_t*, uint32_t) override { return vr::TrackedProp_Success; }
  const char* GetPropErrorNameFromEnum(vr::ETrackedPropertyError) override { return ""; }
  vr::PropertyContainerHandle_t TrackedDeviceToPropertyContainer(vr::TrackedDeviceIndex_t i) override { return 1000 + i; }
};

// SteamVR's path properties (src/driver/vrpaths.h): strings by path, as Steam Link leaves the Frame's dashboard state.
struct FakePaths : fhpaths::IPaths {
  std::map<std::string, fhpaths::PathHandle> handles;
  std::map<fhpaths::PathHandle, std::string> text;
  int reads = 0;
  vr::ETrackedPropertyError ReadPathBatch(vr::PropertyContainerHandle_t root, fhpaths::PathRead* b, uint32_t n) override {
    for (uint32_t i = 0; i < n; ++i) {
      ++reads;
      auto it = text.find(b[i].path);
      if (root != fhpaths::kGlobalRoot) { b[i].error = vr::TrackedProp_InvalidDevice; b[i].requiredSize = 0; continue; }  // as the real one does root 0
      if (it == text.end()) { b[i].error = vr::TrackedProp_UnknownProperty; b[i].requiredSize = 0; continue; }
      b[i].tag = vr::k_unStringPropertyTag;
      b[i].requiredSize = uint32_t(it->second.size() + 1);
      if (b[i].requiredSize > b[i].bufferSize) { b[i].error = vr::TrackedProp_BufferTooSmall; continue; }
      memcpy(b[i].buffer, it->second.c_str(), b[i].requiredSize);
      b[i].error = vr::TrackedProp_Success;
    }
    return vr::TrackedProp_Success;
  }
  vr::ETrackedPropertyError WritePathBatch(vr::PropertyContainerHandle_t, fhpaths::PathWrite* b, uint32_t n) override {
    for (uint32_t i = 0; i < n; ++i) { text[b[i].path] = static_cast<const char*>(b[i].buffer); b[i].error = b[i].setError = vr::TrackedProp_Success; }
    return vr::TrackedProp_Success;
  }
  vr::ETrackedPropertyError StringToHandle(fhpaths::PathHandle* h, const char* path) override {
    auto it = handles.find(path);
    *h = it != handles.end() ? it->second : (handles[path] = handles.size() + 100);
    return vr::TrackedProp_Success;
  }
  vr::ETrackedPropertyError HandleToString(fhpaths::PathHandle, char*, uint32_t, uint32_t*) override { return vr::TrackedProp_Success; }
  void set(const char* path, const char* value) {
    fhpaths::PathHandle h = 0;
    StringToHandle(&h, path);
    if (value) text[h] = value; else text.erase(h);
  }
};

struct FakeContext : vr::IVRDriverContext {
  void* host = nullptr;
  void* input = nullptr;
  FakeProperties properties;
  FakePaths paths;
  void* GetGenericInterface(const char* v, vr::EVRInitError* e) override {
    if (e) *e = vr::VRInitError_None;
    if (!strcmp(v, "IVRServerDriverHost_006")) return host;
    if (!strcmp(v, "IVRDriverInput_005") && input) return input;
    if (!strcmp(v, vr::IVRProperties_Version)) return &properties;
    if (!strcmp(v, fhpaths::kVersion)) return &paths;
    if (!strncmp(v, "IVRServerDriverHost_", 20) || !strncmp(v, "IVRDriverInput_", 15)) {  // older versions, which this PC's drivers don't need here
      if (e) *e = vr::VRInitError_Init_InvalidInterface;
      return nullptr;
    }
    static char placeholder[64];  // the SDK's setup asks for the rest up front; the driver never calls them
    return placeholder;
  }
  vr::DriverHandle_t GetDriverHandle() override { return 1; }
};

// ---------------------------------------------------------------- maths, with the same conventions as the driver
struct Q { double w, x, y, z; };
struct V { double x, y, z; };
static Q mul(Q a, Q b) {
  return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
static V rot(Q q, V v) {
  Q r = mul(mul(q, {0, v.x, v.y, v.z}), {q.w, -q.x, -q.y, -q.z});
  return {r.x, r.y, r.z};
}
static V add(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
struct Rigid { Q q; V t; };
static Rigid compose(Rigid a, Rigid b) { return {mul(a.q, b.q), add(a.t, rot(a.q, b.t))}; }
static Rigid inverse(Rigid a) {
  Q c{a.q.w, -a.q.x, -a.q.y, -a.q.z};
  V t = rot(c, a.t);
  return {c, {-t.x, -t.y, -t.z}};
}
static double gapMetres(Rigid a, Rigid b) {
  return std::sqrt((a.t.x - b.t.x) * (a.t.x - b.t.x) + (a.t.y - b.t.y) * (a.t.y - b.t.y) + (a.t.z - b.t.z) * (a.t.z - b.t.z));
}
static double gapDegrees(Rigid a, Rigid b) {
  double s = std::fabs(a.q.w * b.q.w + a.q.x * b.q.x + a.q.y * b.q.y + a.q.z * b.q.z);
  return 2 * std::acos(s > 1 ? 1 : s) * 57.29578;
}
static Q fromHmd(vr::HmdQuaternion_t q) { return {q.w, q.x, q.y, q.z}; }
static Rigid devicePose(const vr::DriverPose_t& p) {
  Rigid w{fromHmd(p.qWorldFromDriverRotation), {p.vecWorldFromDriverTranslation[0], p.vecWorldFromDriverTranslation[1], p.vecWorldFromDriverTranslation[2]}};
  Rigid d{fromHmd(p.qRotation), {p.vecPosition[0], p.vecPosition[1], p.vecPosition[2]}};
  Rigid h{fromHmd(p.qDriverFromHeadRotation), {p.vecDriverFromHeadTranslation[0], p.vecDriverFromHeadTranslation[1], p.vecDriverFromHeadTranslation[2]}};
  return compose(compose(w, d), h);
}
[[maybe_unused]] static vr::HmdMatrix34_t matrixOf(Rigid r) {  // the frame checks are Windows only
  const double w = r.q.w, x = r.q.x, y = r.q.y, z = r.q.z;
  const double R[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
                          {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
                          {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
  const double t[3] = {r.t.x, r.t.y, r.t.z};
  vr::HmdMatrix34_t m;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) m.m[i][j] = float(R[i][j]);
    m.m[i][3] = float(t[i]);
  }
  return m;
}
[[maybe_unused]] static Rigid rigidOf(const vr::HmdMatrix34_t& M) {
  auto m = [&](int i, int j) { return double(M.m[i][j]); };
  const double tr = m(0, 0) + m(1, 1) + m(2, 2);
  Q q;
  if (tr > 0) {
    const double s = std::sqrt(tr + 1) * 2;
    q = {0.25 * s, (m(2, 1) - m(1, 2)) / s, (m(0, 2) - m(2, 0)) / s, (m(1, 0) - m(0, 1)) / s};
  } else if (m(0, 0) > m(1, 1) && m(0, 0) > m(2, 2)) {
    const double s = std::sqrt(1 + m(0, 0) - m(1, 1) - m(2, 2)) * 2;
    q = {(m(2, 1) - m(1, 2)) / s, 0.25 * s, (m(0, 1) + m(1, 0)) / s, (m(0, 2) + m(2, 0)) / s};
  } else if (m(1, 1) > m(2, 2)) {
    const double s = std::sqrt(1 + m(1, 1) - m(0, 0) - m(2, 2)) * 2;
    q = {(m(0, 2) - m(2, 0)) / s, (m(0, 1) + m(1, 0)) / s, 0.25 * s, (m(1, 2) + m(2, 1)) / s};
  } else {
    const double s = std::sqrt(1 + m(2, 2) - m(0, 0) - m(1, 1)) * 2;
    q = {(m(1, 0) - m(0, 1)) / s, (m(0, 2) + m(2, 0)) / s, (m(1, 2) + m(2, 1)) / s, 0.25 * s};
  }
  const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
  return {{q.w / n, q.x / n, q.y / n, q.z / n}, {m(0, 3), m(1, 3), m(2, 3)}};
}
static bool same(Rigid a, Rigid b, double eps = 1e-5) {
  double s = a.q.w * b.q.w + a.q.x * b.q.x + a.q.y * b.q.y + a.q.z * b.q.z;
  return std::fabs(std::fabs(s) - 1) < eps && std::fabs(a.t.x - b.t.x) < eps && std::fabs(a.t.y - b.t.y) < eps && std::fabs(a.t.z - b.t.z) < eps;
}

static std::mt19937 rng(23);
static double U(double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); }
static Q randQ() {
  Q q{U(-1, 1), U(-1, 1), U(-1, 1), U(-1, 1)};
  double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
  return {q.w / n, q.x / n, q.y / n, q.z / n};
}
static vr::HmdQuaternion_t toHmd(Q q) { vr::HmdQuaternion_t h; h.w = q.w; h.x = q.x; h.y = q.y; h.z = q.z; return h; }
static vr::DriverPose_t randPose() {
  vr::DriverPose_t p{};
  p.qWorldFromDriverRotation = toHmd(randQ());
  p.qDriverFromHeadRotation = toHmd(randQ());
  p.qRotation = toHmd(randQ());
  for (int i = 0; i < 3; ++i) {
    p.vecWorldFromDriverTranslation[i] = U(-2, 2);
    p.vecDriverFromHeadTranslation[i] = U(-0.1, 0.1);
    p.vecPosition[i] = U(-2, 2);
    p.vecVelocity[i] = U(-1, 1);
    p.vecAngularVelocity[i] = U(-3, 3);
  }
  p.poseIsValid = true;
  p.deviceIsConnected = true;
  p.result = vr::TrackingResult_Running_OK;
  return p;
}
static fhlive::DeviceOffset randOffset() {
  Q q = randQ();
  return {{float(U(-0.15, 0.15)), float(U(-0.15, 0.15)), float(U(-0.15, 0.15))}, {float(q.x), float(q.y), float(q.z), float(q.w)}};
}
static Rigid asRigid(const fhlive::DeviceOffset& o) { return {{o.rot[3], o.rot[0], o.rot[1], o.rot[2]}, {o.pos[0], o.pos[1], o.pos[2]}}; }
static fhlive::DeviceOffset asOffset(Rigid r) { return {{float(r.t.x), float(r.t.y), float(r.t.z)}, {float(r.q.x), float(r.q.y), float(r.q.z), float(r.q.w)}}; }
// A device report that puts the controller at `device`, whatever the driver's own world and head transforms are.
static vr::DriverPose_t reportFor(Rigid device, Rigid world, Rigid head) {
  Rigid r = compose(compose(inverse(world), device), inverse(head));
  vr::DriverPose_t p = randPose();
  p.qWorldFromDriverRotation = toHmd(world.q);
  p.vecWorldFromDriverTranslation[0] = world.t.x; p.vecWorldFromDriverTranslation[1] = world.t.y; p.vecWorldFromDriverTranslation[2] = world.t.z;
  p.qDriverFromHeadRotation = toHmd(head.q);
  p.vecDriverFromHeadTranslation[0] = head.t.x; p.vecDriverFromHeadTranslation[1] = head.t.y; p.vecDriverFromHeadTranslation[2] = head.t.z;
  p.qRotation = toHmd(r.q);
  p.vecPosition[0] = r.t.x; p.vecPosition[1] = r.t.y; p.vecPosition[2] = r.t.z;
  return p;
}
static Q axisTurn(double x, double y, double z, double deg) {
  double h = deg / 57.29578 * 0.5, s = std::sin(h), n = std::sqrt(x * x + y * y + z * z);
  return {std::cos(h), x / n * s, y / n * s, z / n * s};
}
static const fhlive::DeviceOffset kNone = {{0, 0, 0}, {0, 0, 0, 1}};

static void publish(fhlive::DriverChannel& ch, uint32_t left, uint32_t right, const fhlive::DeviceOffset& l, const fhlive::DeviceOffset& r) {
  fhlive::seqWriteBegin(ch.seq);
  ch.magic = fhlive::kDriverMagic;
  ch.device[0] = left; ch.device[1] = right;
  ch.want[0] = l; ch.want[1] = r;
  fhlive::seqWriteEnd(ch.seq);
}

using Factory = void* (*)(const char*, int*);

#ifdef _WIN32
static Factory loadDriver() {
  wchar_t self[MAX_PATH];
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  std::filesystem::path dll = std::filesystem::path(self).parent_path() / "driver" / "bin" / "win64" / "driver_utmtftm.dll";
  HMODULE mod = LoadLibraryW(dll.c_str());
  if (!mod) { printf("FAILED: couldn't load %s (%lu)\n", dll.string().c_str(), GetLastError()); return nullptr; }
  return reinterpret_cast<Factory>(GetProcAddress(mod, "HmdDriverFactory"));
}
static fhlive::Shared* openShared(const std::string& home) {
  HANDLE f = CreateFileW((std::filesystem::path(home) / "UTMTFTM" / "live.shm").c_str(), GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return nullptr;
  HANDLE map = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, sizeof(fhlive::Shared), nullptr);
  return static_cast<fhlive::Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(fhlive::Shared)));
}
#else
static Factory loadDriver() {
  char self[4096];
  ssize_t n = readlink("/proc/self/exe", self, sizeof self);
  std::filesystem::path so = std::filesystem::path(std::string(self, n > 0 ? size_t(n) : 0)).parent_path() / "driver" / "bin" / "linuxarm64" / "driver_utmtftm.so";
  void* mod = dlopen(so.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!mod) { printf("FAILED: couldn't load %s (%s)\n", so.c_str(), dlerror()); return nullptr; }
  return reinterpret_cast<Factory>(dlsym(mod, "HmdDriverFactory"));
}
static fhlive::Shared* openShared(const std::string& home) {
  int f = open((home + "/.local/share/UTMTFTM/live.shm").c_str(), O_RDWR | O_CLOEXEC);
  if (f < 0) return nullptr;
  void* v = mmap(nullptr, sizeof(fhlive::Shared), PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
  close(f);
  return v == MAP_FAILED ? nullptr : static_cast<fhlive::Shared*>(v);
}
// A compiled class's vtable is read-only once it's loaded, as vrserver's are. "r--p" and the like, from the kernel.
static std::string protectionOf(const void* addr) {
  FILE* f = fopen("/proc/self/maps", "r");
  char line[512], perms[8] = "";
  while (f && fgets(line, sizeof line, f)) {
    unsigned long long lo, hi;
    char p[8];
    if (sscanf(line, "%llx-%llx %7s", &lo, &hi, p) == 3 && reinterpret_cast<uintptr_t>(addr) >= lo && reinterpret_cast<uintptr_t>(addr) < hi) { strcpy(perms, p); break; }
  }
  if (f) fclose(f);
  return perms;
}
#endif

int main() {
  namespace fs = std::filesystem;
  // A folder of its own, because the driver's file lives there and two runs at once (another copy of the code, say) would share it.
#ifdef _WIN32
  const unsigned long me = GetCurrentProcessId();
#else
  const unsigned long me = (unsigned long)getpid();
#endif
  std::string home = (fs::temp_directory_path() / ("fh-test-driver-" + std::to_string(me))).string();
  std::error_code ec;
  // The driver still has its file open when this ends, so a run can't always tidy up after itself. Older ones go here.
  for (fs::directory_iterator it(fs::temp_directory_path(), ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name.rfind("fh-test-driver", 0) != 0) continue;
    std::error_code e2;
    const auto when = fs::last_write_time(it->path(), e2);
    if (!e2 && fs::file_time_type::clock::now() - when > std::chrono::hours(1)) fs::remove_all(it->path(), e2);
  }
  ec.clear();
  fs::remove_all(home, ec);
  fs::create_directories(home);
#ifdef _WIN32
  _putenv_s("LOCALAPPDATA", home.c_str());
#else
  setenv("HOME", home.c_str(), 1);
#endif

  Factory factory = loadDriver();
  CHECK(factory, "vrserver looks for HmdDriverFactory");
  if (!factory) return 1;
  int code = 0;
  CHECK(!factory("IServerTrackedDeviceProvider_999", &code), "an unknown interface must be refused");
  auto* provider = static_cast<vr::IServerTrackedDeviceProvider*>(factory(vr::IServerTrackedDeviceProvider_Version, &code));
  CHECK(provider, "provider");
  if (!provider) return 1;

  FakeHost host;
  // volatile: the compiler knows a vtable never changes, and would skip it for these. The hook is exactly that change.
  vr::IVRServerDriverHost* volatile api = &host;
  void* volatile* vtable = *reinterpret_cast<void* volatile**>(&host);
  void* originalSlot = vtable[1];
  void* const originalAddedSlot = vtable[0];
  // A streaming headset (Steam Link's, 009) and an older one (008), and a controller. Here so they outlive Cleanup's checks.
  FramesV9 frames9;
  FramesV8 frames8;
  FakeHeadset headset9, headset8;
  headset9.part = &frames9;
  headset9.version = "IVRDriverDirectModeComponent_009";
  headset8.part = &frames8;
  headset8.version = "IVRDriverDirectModeComponent_008";
  FakeController pad;
  void* volatile* headsetVt = *reinterpret_cast<void* volatile**>(&headset9);
  void* volatile* padVt = *reinterpret_cast<void* volatile**>(&pad);
  void* volatile* frames9Vt = *reinterpret_cast<void* volatile**>(&frames9);
  void* volatile* frames8Vt = *reinterpret_cast<void* volatile**>(&frames8);
  void* const originalGetComponent = headsetVt[3];
  void* const originalPadGetComponent = padVt[3];
  void* const originalSubmit9 = frames9Vt[4];
  void* const originalSubmit8 = frames8Vt[4];
#ifndef _WIN32
  const std::string protectionBefore = protectionOf(const_cast<void**>(&vtable[1]));
  CHECK(protectionBefore.size() > 1 && protectionBefore[1] == '-', "the test needs a read-only vtable to mean anything (got '%s')", protectionBefore.c_str());
#endif
  FakeInput fakeInput;
  FakeContext ctx;
  ctx.host = &host;
  ctx.input = &fakeInput;
  vr::IVRDriverInput* volatile inputApi = &fakeInput;
  void* volatile* inputVtable = *reinterpret_cast<void* volatile**>(&fakeInput);
  void* const originalInputSlots[4] = {inputVtable[0], inputVtable[1], inputVtable[2], inputVtable[3]};
  CHECK(provider->Init(&ctx) == vr::VRInitError_None, "Init");
  for (int i = 0; i < 4; ++i) CHECK(inputVtable[i] != originalInputSlots[i], "button call %d must be hooked", i);
  CHECK(vtable[1] != originalSlot, "the pose call must be hooked");
#ifndef _WIN32
  CHECK(protectionOf(const_cast<void**>(&vtable[1])) == protectionBefore, "the vtable's memory must go back to how it was");
#endif

  fhlive::Shared* shm = openShared(home);
  CHECK(shm, "the driver should have created live.shm");
  if (!shm) return 1;
  fhlive::DriverChannel& ch = shm->driver;

  // A. Before the overlay has said anything, every pose passes through untouched.
  vr::DriverPose_t p = randPose();
  uint64_t before = ch.poseUpdates.load();
  api->TrackedDevicePoseUpdated(3, p, sizeof p);
  CHECK(host.calls == 1 && host.which == 3 && host.size == sizeof p, "must reach the real function");
  CHECK(!memcmp(host.last, &p, sizeof p), "untouched before the overlay publishes");
  CHECK(ch.poseUpdates.load() == before + 1, "poses must be counted, it's how the overlay knows the driver's alive");

  // B. Only the two hand devices move, each by its own offset, and only the last transform changes.
  for (int i = 0; i < 20000; ++i) {
    fhlive::DeviceOffset l = randOffset(), r = randOffset();
    publish(ch, 3, 4, l, r);
    p = randPose();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    CHECK(same(devicePose(host.pose()), compose(devicePose(p), asRigid(l))), "left hand (sample %d)", i);
    api->TrackedDevicePoseUpdated(4, p, sizeof p);
    CHECK(same(devicePose(host.pose()), compose(devicePose(p), asRigid(r))), "right hand (sample %d)", i);
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    CHECK(!memcmp(host.last, &p, sizeof p), "the headset must never move (sample %d)", i);
    api->TrackedDevicePoseUpdated(5, p, sizeof p);
    CHECK(!memcmp(host.last, &p, sizeof p), "other devices must not move (sample %d)", i);
  }
  {
    // Each hand's poses are counted on their own, so the overlay can tell the hook really sees the controllers.
    publish(ch, 3, 4, kNone, kNone);
    p = randPose();
    uint64_t l0 = ch.handUpdates[0].load(), r0 = ch.handUpdates[1].load();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    CHECK(ch.handUpdates[0].load() == l0 + 1 && ch.handUpdates[1].load() == r0, "left hand counted");
    api->TrackedDevicePoseUpdated(4, p, sizeof p);
    CHECK(ch.handUpdates[0].load() == l0 + 1 && ch.handUpdates[1].load() == r0 + 1, "right hand counted");
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    api->TrackedDevicePoseUpdated(5, p, sizeof p);
    CHECK(ch.handUpdates[0].load() == l0 + 1 && ch.handUpdates[1].load() == r0 + 1, "the headset and other devices aren't hands");
  }
  {
    // What SteamVR predicts from has to stay as the device reported it.
    fhlive::DeviceOffset l = randOffset();
    publish(ch, 3, 4, l, kNone);
    p = randPose();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    const vr::DriverPose_t& o = host.pose();
    CHECK(!memcmp(o.vecPosition, p.vecPosition, sizeof p.vecPosition) && !memcmp(o.vecVelocity, p.vecVelocity, sizeof p.vecVelocity) &&
              !memcmp(o.vecAngularVelocity, p.vecAngularVelocity, sizeof p.vecAngularVelocity) && o.poseIsValid == p.poseIsValid,
          "only the local transform may change");
    // A hand with no offset goes through bit for bit.
    api->TrackedDevicePoseUpdated(4, p, sizeof p);
    CHECK(!memcmp(host.last, &p, sizeof p), "no offset: untouched");
  }

  // C. A change shows on the next pose, and the overlay can read back what's in the poses.
  for (int i = 0; i < 2000; ++i) {
    fhlive::DeviceOffset l = randOffset(), r = randOffset();
    publish(ch, 3, 4, l, r);
    p = randPose();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    CHECK(same(devicePose(host.pose()), compose(devicePose(p), asRigid(l))), "drag sample %d wasn't in the next pose", i);
    CHECK(!memcmp(&ch.applied[0], &l, sizeof l) && !memcmp(&ch.applied[1], &r, sizeof r), "readback sample %d", i);
  }

  // D. Controllers can swap device numbers while running.
  {
    fhlive::DeviceOffset l = randOffset();
    publish(ch, 7, 8, l, kNone);
    p = randPose();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    CHECK(!memcmp(host.last, &p, sizeof p), "the old device must stop moving");
    api->TrackedDevicePoseUpdated(7, p, sizeof p);
    CHECK(same(devicePose(host.pose()), compose(devicePose(p), asRigid(l))), "the new device must move");
    publish(ch, 3, 4, l, kNone);
  }

  // E. A driver built on a newer SDK may pass a longer struct: the extra bytes survive.
  {
    fhlive::DeviceOffset l = randOffset();
    publish(ch, 3, 4, l, kNone);
    alignas(vr::DriverPose_t) unsigned char big[sizeof(vr::DriverPose_t) + 32];
    p = randPose();
    memcpy(big, &p, sizeof p);
    memset(big + sizeof p, 0x5A, 32);
    api->TrackedDevicePoseUpdated(3, *reinterpret_cast<vr::DriverPose_t*>(big), sizeof big);
    CHECK(host.size == sizeof big && same(devicePose(host.pose()), compose(devicePose(p), asRigid(l))), "longer struct moved");
    CHECK(host.last[sizeof p] == 0x5A && host.last[sizeof big - 1] == 0x5A, "longer struct's tail");
    api->TrackedDevicePoseUpdated(3, p, sizeof p - 8);  // shorter than we know: don't touch it
    CHECK(host.size == sizeof p - 8 && !memcmp(host.last, &p, sizeof p - 8), "shorter struct");
  }

  // F. Never a torn read: while the overlay publishes flat out, every pose has one offset or the other.
  {
    fhlive::DeviceOffset a = randOffset(), b = randOffset();
    publish(ch, 3, 4, a, kNone);
    p = randPose();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    Rigid wa = compose(devicePose(p), asRigid(a)), wb = compose(devicePose(p), asRigid(b));
    std::atomic<bool> stop{false};
    std::thread writer([&] { while (!stop) { publish(ch, 3, 4, a, kNone); publish(ch, 3, 4, b, kNone); } });
    int torn = 0;
    for (int i = 0; i < 300000; ++i) {
      api->TrackedDevicePoseUpdated(3, p, sizeof p);
      Rigid got = devicePose(host.pose());
      if (!same(got, wa) && !same(got, wb)) ++torn;
    }
    stop = true;
    writer.join();
    CHECK(torn == 0, "%d torn reads", torn);
  }

  // G. The report of where the controllers really are, for placing: only when asked, and never with an offset in it.
  {
    fhlive::DeviceOffset l = randOffset();
    publish(ch, 3, 4, l, kNone);
    p = randPose();
    ch.wantTrue.store(0);
    uint32_t s0 = ch.trueSeq[0].load(), s1 = ch.trueSeq[1].load();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    CHECK(ch.trueSeq[0].load() == s0, "nobody asked: no report");
    ch.wantTrue.store(1);
    for (int i = 0; i < 20000; ++i) {
      l = randOffset();
      publish(ch, 3, 4, l, kNone);
      p = randPose();
      api->TrackedDevicePoseUpdated(3, p, sizeof p);
      CHECK(same(asRigid(ch.truePose[0]), devicePose(p), 1e-4), "left report (sample %d)", i);
      CHECK(same(devicePose(host.pose()), compose(devicePose(p), asRigid(l))), "the game still gets the moved pose (sample %d)", i);
      api->TrackedDevicePoseUpdated(4, p, sizeof p);
      CHECK(same(asRigid(ch.truePose[1]), devicePose(p), 1e-4), "right report, with no offset (sample %d)", i);
    }
    s0 = ch.trueSeq[0].load(); s1 = ch.trueSeq[1].load();
    CHECK(!(s0 & 1) && !(s1 & 1) && s0 > 0, "reports finish their sequence");
    api->TrackedDevicePoseUpdated(5, p, sizeof p);
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    CHECK(ch.trueSeq[0].load() == s0 && ch.trueSeq[1].load() == s1, "other devices don't report");
    vr::DriverPose_t lost = randPose();
    lost.poseIsValid = false;
    api->TrackedDevicePoseUpdated(3, lost, sizeof lost);
    CHECK(ch.trueSeq[0].load() == s0, "a lost pose isn't a report");
    api->TrackedDevicePoseUpdated(3, p, sizeof p - 8);
    CHECK(ch.trueSeq[0].load() == s0, "a struct shorter than we know isn't read");
  }

  // H. Placing end to end through the real hook. The overlay reads the reports, works out the offset the way
  // placing does, and publishes it a few updates late. The game's grip has to stay on the grabbing hand, and the
  // hand has to settle where it was left, however late the offset arrives.
  for (int lag : {0, 1, 2, 3, 6, 12}) {
    Rigid world{randQ(), {U(-1, 1), U(-1, 1), U(-1, 1)}}, head{randQ(), {U(-0.05, 0.05), U(-0.05, 0.05), U(-0.05, 0.05)}};
    Rigid gripL{axisTurn(1, 0, 0, 2.81), {-0.0031, -0.0043, 0.0995}}, gripR{axisTurn(1, 0, 0, 2.81), {0.0031, -0.0043, 0.0995}};
    Rigid fit0{randQ(), {0.2, 1.1, -0.3}}, grabber0{randQ(), {-0.2, 1.15, -0.3}};
    Rigid start = asRigid(randOffset());  // the hand already has an offset when it's taken
    Rigid offset = start, taken{}, target{};
    std::vector<fhlive::DeviceOffset> queue;
    publish(ch, 3, 4, asOffset(compose(compose(gripL, offset), inverse(gripL))), kNone);
    double movingMetres = 0, settledMetres = 0, settledDegrees = 0;
    const int moveFor = 400, total = 700;
    for (int t = 0; t < total; ++t) {
      double a = std::min(t, moveFor) / double(moveFor);
      double w = a * (1 - a) * 4;  // out and back part way, stopping dead at the end
      Rigid fit = compose(fit0, Rigid{axisTurn(0, 1, 0, 8 * std::sin(a * 9)), {0.03 * std::sin(a * 7), 0, 0.02 * a}});
      Rigid grabber = compose(grabber0, Rigid{axisTurn(1, 0.4, -0.2, 70 * a + 10 * w), {0.25 * a + 0.05 * w, -0.12 * a, 0.2 * a}});
      vr::DriverPose_t fr = reportFor(fit, world, head), gr = reportFor(grabber, world, head);
      api->TrackedDevicePoseUpdated(3, fr, sizeof fr);
      Rigid gameGrip = compose(devicePose(host.pose()), gripL);
      api->TrackedDevicePoseUpdated(4, gr, sizeof gr);

      Rigid fitGrip = compose(asRigid(ch.truePose[0]), gripL), grabGrip = compose(asRigid(ch.truePose[1]), gripR);
      if (t == 0) {
        taken = compose(inverse(grabGrip), compose(fitGrip, offset));
        CHECK(same(gameGrip, compose(fitGrip, offset), 1e-3), "the game's grip starts where placing thinks it is");
      }
      if (t >= moveFor + lag + 2) {
        settledMetres = std::max(settledMetres, gapMetres(gameGrip, target));
        settledDegrees = std::max(settledDegrees, gapDegrees(gameGrip, target));
      } else if (t > 0) {
        movingMetres = std::max(movingMetres, gapMetres(gameGrip, target));
      }
      target = compose(grabGrip, taken);
      offset = compose(inverse(fitGrip), target);
      queue.push_back(asOffset(compose(compose(gripL, offset), inverse(gripL))));
      if ((int)queue.size() > lag) {
        publish(ch, 3, 4, queue.front(), kNone);
        queue.erase(queue.begin());
      }
    }
    printf("placing, offset %2d updates late: %.2f mm behind at worst while moving, %.3f mm and %.3f deg once still\n", lag, movingMetres * 1000, settledMetres * 1000, settledDegrees);
    CHECK(settledMetres < 0.0005 && settledDegrees < 0.15, "the hand must settle where it was left (lag %d: %.3f mm, %.3f deg)", lag, settledMetres * 1000, settledDegrees);
  }
  ch.wantTrue.store(0);

  // H2. Placing with the driver moving the held hand itself (14 November: over Virtual Desktop the overlay could only
  // send a new offset about 18 times a second, and placing lagged badly). Here the overlay sends nothing at all while the
  // hand's held: the game's grip has to stay on the grabbing hand anyway, the grab mustn't make it jump, and letting go has
  // to leave it exactly where the driver had it.
  {
    CHECK(shm->drag.magic.load() == fhlive::kDragMagic, "the overlay can see this driver moves a held hand itself");
    Rigid world{randQ(), {U(-1, 1), U(-1, 1), U(-1, 1)}}, head{randQ(), {U(-0.05, 0.05), U(-0.05, 0.05), U(-0.05, 0.05)}};
    Rigid gripL{axisTurn(1, 0, 0, 2.81), {-0.0031, -0.0043, 0.0995}}, gripR{axisTurn(1, 0, 0, 2.81), {0.0031, -0.0043, 0.0995}};
    Rigid fit0{randQ(), {0.2, 1.1, -0.3}}, grabber0{randQ(), {-0.2, 1.15, -0.3}};
    const Rigid start = asRigid(randOffset());  // the hand already has an offset when it's taken
    const fhlive::DeviceOffset startDev = asOffset(compose(compose(gripL, start), inverse(gripL)));
    publish(ch, 3, 4, startDev, kNone);
    vr::DriverPose_t gr = reportFor(grabber0, world, head), fr = reportFor(fit0, world, head);
    api->TrackedDevicePoseUpdated(4, gr, sizeof gr);
    api->TrackedDevicePoseUpdated(3, fr, sizeof fr);
    const Rigid before = compose(devicePose(host.pose()), gripL);
    // The overlay grabs it: which hand, by which, and the offset it has now. Then it goes quiet.
    fhlive::seqWriteBegin(shm->drag.seq);
    shm->drag.held = 0;
    shm->drag.by = 1;
    shm->drag.start = startDev;
    shm->drag.active = 1;
    fhlive::seqWriteEnd(shm->drag.seq);
    const uint64_t moved0 = shm->drag.moved.load();
    Rigid taken{}, gameGrip{}, target{};
    double worstMetres = 0, worstDegrees = 0;
    const int moves = 400;
    for (int step = 0; step <= moves; ++step) {
      const double a = step / double(moves), w = a * (1 - a) * 4;
      const Rigid fit = compose(fit0, Rigid{axisTurn(0, 1, 0, 8 * std::sin(a * 9)), {0.03 * std::sin(a * 7), 0, 0.02 * a}});
      const Rigid grabber = compose(grabber0, Rigid{axisTurn(1, 0.4, -0.2, 70 * a + 10 * w), {0.25 * a + 0.05 * w, -0.12 * a, 0.2 * a}});
      gr = reportFor(grabber, world, head);
      fr = reportFor(fit, world, head);
      api->TrackedDevicePoseUpdated(4, gr, sizeof gr);
      api->TrackedDevicePoseUpdated(3, fr, sizeof fr);
      gameGrip = compose(devicePose(host.pose()), gripL);
      const Rigid grabGrip = compose(devicePose(gr), gripR);
      if (step == 0) {
        CHECK(gapMetres(gameGrip, before) < 1e-4 && gapDegrees(gameGrip, before) < 0.05, "taking hold doesn't move the hand (%.3f mm)", gapMetres(gameGrip, before) * 1000);
        taken = compose(inverse(grabGrip), gameGrip);
        continue;
      }
      target = compose(grabGrip, taken);
      worstMetres = std::max(worstMetres, gapMetres(gameGrip, target));
      worstDegrees = std::max(worstDegrees, gapDegrees(gameGrip, target));
    }
    printf("placing by the driver, with the overlay silent: %.3f mm and %.3f deg from the grabbing hand at worst\n", worstMetres * 1000, worstDegrees);
    CHECK(worstMetres < 0.0005 && worstDegrees < 0.1, "the held hand stays on the grabbing hand on every pose (%.3f mm, %.3f deg)", worstMetres * 1000, worstDegrees);
    CHECK(shm->drag.moved.load() - moved0 >= uint64_t(moves), "and the driver says it moved it (%llu poses)", (unsigned long long)(shm->drag.moved.load() - moved0));
    // Streamed, a report is already old when it comes, and SteamVR moves it along by its controller's speed. The held hand
    // carries the holding hand's speed and age, so SteamVR moves the two together.
    {
      vr::DriverPose_t moving = gr;
      moving.vecVelocity[0] = 0.4; moving.vecVelocity[1] = -0.2; moving.vecVelocity[2] = 0.1;
      moving.vecAngularVelocity[1] = 1.5;
      moving.poseTimeOffset = -0.08;
      api->TrackedDevicePoseUpdated(4, moving, sizeof moving);
      api->TrackedDevicePoseUpdated(3, fr, sizeof fr);
      const vr::DriverPose_t& seen = host.pose();
      CHECK(seen.vecVelocity[0] == 0.4 && seen.vecVelocity[1] == -0.2 && seen.vecAngularVelocity[1] == 1.5 && seen.poseTimeOffset == -0.08,
            "the held hand moves with the holding hand's speed and age, so SteamVR predicts them together");
      CHECK(gapMetres(compose(devicePose(seen), gripL), compose(compose(devicePose(moving), gripR), taken)) < 1e-4, "and it's still where it's held");
      api->TrackedDevicePoseUpdated(4, gr, sizeof gr);
      api->TrackedDevicePoseUpdated(3, fr, sizeof fr);
    }
    // Letting go: the overlay keeps the offset the driver last applied, then ends the hold.
    fhlive::DeviceOffset kept = ch.applied[0];
    publish(ch, 3, 4, kept, kNone);
    fhlive::seqWriteBegin(shm->drag.seq);
    shm->drag.active = 0;
    fhlive::seqWriteEnd(shm->drag.seq);
    api->TrackedDevicePoseUpdated(3, fr, sizeof fr);
    const Rigid after = compose(devicePose(host.pose()), gripL);
    CHECK(gapMetres(after, gameGrip) < 1e-4 && gapDegrees(after, gameGrip) < 0.05, "letting go leaves it where it was (%.3f mm)", gapMetres(after, gameGrip) * 1000);
    // A hold that's ended, or never started, moves nothing.
    gr = reportFor(compose(grabber0, Rigid{axisTurn(0, 0, 1, 30), {0.1, 0.1, 0.1}}), world, head);
    api->TrackedDevicePoseUpdated(4, gr, sizeof gr);
    api->TrackedDevicePoseUpdated(3, fr, sizeof fr);
    CHECK(gapMetres(compose(devicePose(host.pose()), gripL), after) < 1e-4, "once let go, the other hand moving doesn't move it");
    publish(ch, 3, 4, kNone, kNone);
  }

  // I. Never a torn report while the driver writes flat out.
  {
    ch.wantTrue.store(1);
    publish(ch, 3, 4, kNone, kNone);
    vr::DriverPose_t a = randPose(), b = randPose();
    Rigid ra = devicePose(a), rb = devicePose(b);
    api->TrackedDevicePoseUpdated(3, a, sizeof a);
    std::atomic<bool> stop{false};
    std::thread writer([&] { while (!stop) { api->TrackedDevicePoseUpdated(3, a, sizeof a); api->TrackedDevicePoseUpdated(3, b, sizeof b); } });
    int torn = 0, read = 0;
    for (int i = 0; i < 300000; ++i) {
      uint32_t s = ch.trueSeq[0].load(std::memory_order_acquire);
      if (s & 1) continue;
      fhlive::DeviceOffset o = ch.truePose[0];
      std::atomic_thread_fence(std::memory_order_acquire);
      if (ch.trueSeq[0].load(std::memory_order_acquire) != s) continue;
      ++read;
      if (!same(asRigid(o), ra, 1e-4) && !same(asRigid(o), rb, 1e-4)) ++torn;
    }
    stop = true;
    writer.join();
    ch.wantTrue.store(0);
    CHECK(torn == 0 && read > 0, "%d torn of %d reports", torn, read);
  }

  // J. A pose handed on from one hooked interface to another moves once, and reports the real controller.
  {
    fhlive::DeviceOffset l = randOffset();
    publish(ch, 3, 4, l, kNone);
    ch.wantTrue.store(1);
    p = randPose();
    host.passOnTo = api;
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    CHECK(!host.passOnTo, "the test's hand-on happened");
    CHECK(same(devicePose(host.pose()), compose(devicePose(p), asRigid(l))), "a pose handed on must move once, not twice");
    CHECK(same(asRigid(ch.truePose[0]), devicePose(p), 1e-4), "the report must stay the real controller");
    ch.wantTrue.store(0);
  }

  // K. Broken offsets never reach SteamVR, whatever's in the shared file.
  {
    const float nan = std::nanf(""), inf = HUGE_VALF;
    const fhlive::DeviceOffset broken[] = {
        {{nan, 0, 0}, {0, 0, 0, 1}}, {{0, inf, 0}, {0, 0, 0, 1}}, {{0, 0, 6.f}, {0, 0, 0, 1}},
        {{0.1f, 0, 0}, {nan, 0, 0, 1}}, {{0.1f, 0, 0}, {0, 0, 0, 0}}, {{0.1f, 0, 0}, {0, 0, inf, 1}}, {{0.1f, 0, 0}, {50, 50, 50, 50}},
    };
    for (const auto& b : broken) {
      publish(ch, 3, 4, b, kNone);
      p = randPose();
      api->TrackedDevicePoseUpdated(3, p, sizeof p);
      CHECK(!memcmp(host.last, &p, sizeof p), "a broken offset must leave the pose as it was");
      CHECK(!memcmp(&ch.applied[0], &kNone, sizeof kNone), "and be reported as no offset");
    }
    // A slightly off quaternion is only scaled back to length one, so a pose can't pick up a stretch.
    fhlive::DeviceOffset longer = {{0.1f, 0, 0}, {0, 0.70710678f * 1.5f, 0, 0.70710678f * 1.5f}};
    fhlive::DeviceOffset unit = {{0.1f, 0, 0}, {0, 0.70710678f, 0, 0.70710678f}};
    publish(ch, 3, 4, longer, kNone);
    p = randPose();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    CHECK(same(devicePose(host.pose()), compose(devicePose(p), asRigid(unit))), "quaternion scaled back to length one");
  }

  // L. What it adds to each pose update.
  {
    using C = std::chrono::steady_clock;
    const int N = 5000000;
    p = randPose();
    publish(ch, 3, 4, randOffset(), kNone);
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    // The cost of the fake host alone, for subtracting. Through the saved function, not the hook.
    auto direct = [&](uint32_t which) { host.which = which; host.size = sizeof p; ++host.calls; memcpy(host.last, &p, sizeof p); };
    auto t0 = C::now();
    for (int i = 0; i < N; ++i) direct(5);
    auto t1 = C::now();
    for (int i = 0; i < N; ++i) api->TrackedDevicePoseUpdated(5, p, sizeof p);
    auto t2 = C::now();
    for (int i = 0; i < N; ++i) api->TrackedDevicePoseUpdated(3, p, sizeof p);
    auto t3 = C::now();
    ch.wantTrue.store(1);
    for (int i = 0; i < N; ++i) api->TrackedDevicePoseUpdated(3, p, sizeof p);
    auto t4 = C::now();
    ch.wantTrue.store(0);
    auto ns = [&](C::time_point a, C::time_point b) { return std::chrono::duration<double, std::nano>(b - a).count() / N; };
    double base = ns(t0, t1), other = ns(t1, t2) - base, handOn = ns(t2, t3) - base, placing = ns(t3, t4) - base;
    printf("cost per pose update: other devices %.0f ns, a hand with an offset %.0f ns, the same hand while placing %.0f ns\n", other, handOn, placing);
    CHECK(other < 2000 && handOn < 2000 && placing < 2000, "the driver has become expensive");
    double perSecond = (2 * 500 * handOn + 3 * 500 * other) / 1e9 * 100;
    printf("at 500 updates/s for 2 hands and 3 other devices, that's %.4f%% of one CPU core\n", perSecond);
  }

  // ---------------------------------------------------------------- Decaffeinate
  {
    fhlive::DecafChannel& dc = shm->decaf;
    CHECK(dc.magic.load() == fhlive::kDecafMagic, "the overlay needs to be able to see the driver can smooth");
    auto setDecaf = [&](const fhlive::DecafSettings& l, const fhlive::DecafSettings& r) {
      fhlive::seqWriteBegin(dc.seq);
      dc.want[0] = l; dc.want[1] = r;
      fhlive::seqWriteEnd(dc.seq);
    };
    auto asSettings = [](const decaf::Params& q) { return fhlive::DecafSettings{q.rotMinHz, q.rotBeta, q.posMinHz, q.posBeta, q.speedHz}; };
    const fhlive::DecafSettings off{}, strong = asSettings(decaf::preset(2));
    using C = std::chrono::steady_clock;
    auto waitMs = [](double ms) { const auto end = C::now() + std::chrono::duration<double, std::milli>(ms); while (C::now() < end) {} };
    std::normal_distribution<double> n01(0, 1);

    // A hand held still with the tracking shaking it about by about a third of a degree and a millimetre, 500 times a second.
    const Q base = randQ();
    const V basePos = {0.2, 1.3, -0.4};
    auto shaky = [&]() {
      vr::DriverPose_t s = randPose();
      const Q q = mul(axisTurn(U(-1, 1), U(-1, 1), U(-1, 1), n01(rng) * 0.35), base);
      s.qRotation = toHmd(q);
      s.vecPosition[0] = basePos.x + n01(rng) * 0.001; s.vecPosition[1] = basePos.y + n01(rng) * 0.001; s.vecPosition[2] = basePos.z + n01(rng) * 0.001;
      for (int i = 0; i < 3; ++i) { s.vecVelocity[i] = n01(rng) * 0.02; s.vecAngularVelocity[i] = n01(rng) * 0.3; s.vecAcceleration[i] = s.vecAngularAcceleration[i] = 0; }
      return s;
    };
    auto angleTo = [&](const vr::HmdQuaternion_t& h) { return gapDegrees({fromHmd(h), {0, 0, 0}}, {base, {0, 0, 0}}); };

    // Off: nothing changes, on either hand.
    publish(ch, 3, 4, kNone, kNone);
    setDecaf(off, off);
    for (uint32_t dev : {3u, 4u, 5u}) {
      p = shaky();
      api->TrackedDevicePoseUpdated(dev, p, sizeof p);
      CHECK(!memcmp(host.last, &p, sizeof p), "Decaffeinate off: device %u's pose goes through untouched", dev);
    }

    // Strong on the left hand only.
    setDecaf(strong, off);
    const uint64_t smoothed0 = dc.smoothed[0].load();
    double inSq = 0, outSq = 0, inW = 0, outW = 0;
    int n = 0;
    bool rightUntouched = true, othersUntouched = true, finite = true;
    for (int i = 0; i < 600; ++i) {
      p = shaky();
      api->TrackedDevicePoseUpdated(3, p, sizeof p);
      const vr::DriverPose_t o = host.pose();
      for (double x : o.vecPosition) finite = finite && std::isfinite(x);
      if (i >= 300) {
        const double a = angleTo(p.qRotation), b = angleTo(o.qRotation);
        inSq += a * a; outSq += b * b;
        inW += p.vecAngularVelocity[0] * p.vecAngularVelocity[0]; outW += o.vecAngularVelocity[0] * o.vecAngularVelocity[0];
        ++n;
      }
      vr::DriverPose_t r = shaky();
      api->TrackedDevicePoseUpdated(4, r, sizeof r);
      rightUntouched = rightUntouched && !memcmp(host.last, &r, sizeof r);
      api->TrackedDevicePoseUpdated(5, r, sizeof r);
      othersUntouched = othersUntouched && !memcmp(host.last, &r, sizeof r);
      waitMs(2);
    }
    const double inRms = std::sqrt(inSq / n), outRms = std::sqrt(outSq / n);
    printf("Decaffeinate Strong through the driver: a hand shaking %.3f degrees comes out shaking %.3f (%.1f times less)\n", inRms, outRms, inRms / outRms);
    CHECK(outRms < inRms / 3, "Strong takes at least two thirds of the shake out of a held-still hand (%.3f > %.3f)", inRms, outRms);
    CHECK(std::sqrt(outW / n) < std::sqrt(inW / n) / 3, "and the velocity SteamVR steps the pose on by is smoothed too, or the shake comes back");
    CHECK(rightUntouched, "the other hand, with it off, is untouched");
    CHECK(othersUntouched, "devices that aren't hands are untouched");
    CHECK(finite, "never a broken number");
    CHECK(dc.smoothed[0].load() >= smoothed0 + 590 && dc.smoothed[1].load() == 0, "the overlay can see it's working, hand by hand");
    CHECK(dc.rotRaw[0].load() > 100 && dc.rotOut[0].load() < dc.rotRaw[0].load() / 2,
          "the shake meter sees it and sees it go (%u > %u thousandths of a degree)", dc.rotRaw[0].load(), dc.rotOut[0].load());

    // It only touches the tracked pose. The hand's offset still goes on afterwards, the same as without it.
    const fhlive::DeviceOffset l = randOffset();
    publish(ch, 3, 4, l, kNone);
    p = shaky();
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    const vr::DriverPose_t both = host.pose();
    setDecaf(off, off);
    api->TrackedDevicePoseUpdated(3, p, sizeof p);
    const vr::DriverPose_t offsetOnly = host.pose();
    CHECK(!memcmp(&both.qDriverFromHeadRotation, &offsetOnly.qDriverFromHeadRotation, sizeof both.qDriverFromHeadRotation) &&
          !memcmp(both.vecDriverFromHeadTranslation, offsetOnly.vecDriverFromHeadTranslation, sizeof both.vecDriverFromHeadTranslation),
          "with both on, the offset goes on exactly as it does alone");
    CHECK(angleTo(both.qRotation) < angleTo(p.qRotation) + 0.2, "and the smoothing's still in it");
    publish(ch, 3, 4, kNone, kNone);

    // Lost tracking goes through as it came, and it starts again from the next good pose with no slide.
    setDecaf(strong, strong);
    vr::DriverPose_t lost = shaky();
    lost.poseIsValid = false;
    lost.result = vr::TrackingResult_Running_OutOfRange;
    api->TrackedDevicePoseUpdated(3, lost, sizeof lost);
    CHECK(!memcmp(host.last, &lost, sizeof lost), "a pose with no tracking goes through untouched");
    vr::DriverPose_t back = shaky();
    back.vecPosition[0] += 0.5;  // it's come back half a metre away
    api->TrackedDevicePoseUpdated(3, back, sizeof back);
    CHECK(!memcmp(host.last, &back, sizeof back), "the first pose after it comes back is where the hand really is");

    // Measuring with it off: the page can show how much you shake before you switch it on.
    setDecaf(off, off);
    dc.measure.store(1);
    dc.rotRaw[1].store(0);
    bool measuredUntouched = true;
    for (int i = 0; i < 200; ++i) {
      vr::DriverPose_t r = shaky();
      api->TrackedDevicePoseUpdated(4, r, sizeof r);
      measuredUntouched = measuredUntouched && !memcmp(host.last, &r, sizeof r);
      waitMs(2);
    }
    dc.measure.store(0);
    CHECK(measuredUntouched, "measuring changes nothing in the pose");
    CHECK(dc.rotRaw[1].load() > 100 && dc.rotRaw[1].load() == dc.rotOut[1].load(), "measuring with it off: shake seen, and nothing taken out (%u, %u)",
          dc.rotRaw[1].load(), dc.rotOut[1].load());

    // Whatever's in the file, nothing broken comes out of it.
    const float nan = std::nanf("");
    setDecaf({nan, nan, nan, nan, nan}, {1e30f, -5.f, -1.f, 1e30f, 0.f});
    bool sane = true;
    for (int i = 0; i < 50; ++i) {
      for (uint32_t dev : {3u, 4u}) {
        p = shaky();
        api->TrackedDevicePoseUpdated(dev, p, sizeof p);
        const vr::DriverPose_t o = host.pose();
        for (double x : o.vecPosition) sane = sane && std::isfinite(x);
        sane = sane && std::isfinite(o.qRotation.w) && std::isfinite(o.qRotation.x) && std::isfinite(o.vecAngularVelocity[0]);
      }
    }
    CHECK(sane, "nonsense settings in the file never make a broken pose");

    // What it adds to each pose update, with Strong on both hands.
    {
      const int N = 2000000;
      setDecaf(strong, strong);
      p = shaky();
      auto direct = [&](uint32_t which) { host.which = which; host.size = sizeof p; ++host.calls; memcpy(host.last, &p, sizeof p); };
      auto t0 = C::now();
      for (int i = 0; i < N; ++i) direct(3);
      auto t1 = C::now();
      for (int i = 0; i < N; ++i) api->TrackedDevicePoseUpdated(3, p, sizeof p);
      auto t2 = C::now();
      setDecaf(off, off);
      for (int i = 0; i < N; ++i) api->TrackedDevicePoseUpdated(3, p, sizeof p);
      auto t3 = C::now();
      auto ns = [&](C::time_point a, C::time_point b) { return std::chrono::duration<double, std::nano>(b - a).count() / N; };
      const double on = ns(t1, t2) - ns(t0, t1), offCost = ns(t2, t3) - ns(t0, t1);
      printf("Decaffeinate cost per hand pose: %.0f ns on, %.0f ns off. At 1000 poses a second on both hands, %.4f%% of one CPU core\n", on, offCost,
             2 * 1000 * on / 1e9 * 100);
      CHECK(on < 2000, "Decaffeinate has become expensive (%.0f ns a pose)", on);
    }
    setDecaf(off, off);
  }

  // ---------------------------------------------------------------- lying down
  // Every device, the headset included, turned with the world: world' = turn * world, nothing else in the pose touched.
  {
    fhlive::LieChannel& lc = shm->lie;
    CHECK(lc.magic.load() == fhlive::kLieMagic, "the overlay needs to be able to see the driver can turn the world");
    CHECK(lc.on == 0, "the driver starts with nothing turned, whatever an overlay that's gone left in the file");
    using C = std::chrono::steady_clock;
    auto setLie = [&](uint32_t on, Rigid t) {
      fhlive::seqWriteBegin(lc.seq);
      lc.on = on;
      lc.pos[0] = float(t.t.x); lc.pos[1] = float(t.t.y); lc.pos[2] = float(t.t.z);
      lc.rot[0] = float(t.q.x); lc.rot[1] = float(t.q.y); lc.rot[2] = float(t.q.z); lc.rot[3] = float(t.q.w);
      fhlive::seqWriteEnd(lc.seq);
    };
    auto beat = [&]() { lc.beat.fetch_add(1); };
    auto reportedHead = [&](Rigid& h) {
      const uint32_t s0 = lc.headSeq.load();
      if (s0 == 0 || (s0 & 1)) return false;
      h = {{lc.headRot[3], lc.headRot[0], lc.headRot[1], lc.headRot[2]}, {lc.headPos[0], lc.headPos[1], lc.headPos[2]}};
      return lc.headSeq.load() == s0;
    };
    // Everything but the world-from-driver part is exactly as the device's driver said.
    auto restSame = [](const vr::DriverPose_t& a, const vr::DriverPose_t& b) {
      vr::DriverPose_t x = a, y = b;
      x.qWorldFromDriverRotation = y.qWorldFromDriverRotation;
      for (int i = 0; i < 3; ++i) x.vecWorldFromDriverTranslation[i] = y.vecWorldFromDriverTranslation[i];
      return !memcmp(&x, &y, sizeof x);
    };
    // Lying on your back: the world turned about 85 degrees, as for a head looking near enough straight up.
    const Rigid turn{axisTurn(1, 0.15, -0.2, 85), {0.3, 1.1, -0.4}};
    publish(ch, 3, 4, kNone, kNone);

    // Off: every device, the headset too, goes through untouched.
    setLie(0, turn);
    beat();
    for (uint32_t dev : {0u, 3u, 4u, 5u}) {
      p = randPose();
      api->TrackedDevicePoseUpdated(dev, p, sizeof p);
      CHECK(!memcmp(host.last, &p, sizeof p), "lying down off: device %u's pose goes through untouched", dev);
    }
    Rigid head;
    p = randPose();
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    // 0.05 degrees, as for the hands: the file holds floats, and gapDegrees can't see finer than that through them.
    CHECK(reportedHead(head) && gapMetres(head, devicePose(p)) < 1e-5 && gapDegrees(head, devicePose(p)) < 0.05,
          "the headset is reported to the overlay as tracked, even switched off");

    // On: every device turned, the headset first among them, and the rest of each pose left alone.
    setLie(1, turn);
    beat();
    const uint64_t turned0 = lc.turned.load();
    for (uint32_t dev : {0u, 3u, 4u, 9u}) {
      p = randPose();
      api->TrackedDevicePoseUpdated(dev, p, sizeof p);
      const vr::DriverPose_t o = host.pose();
      const Rigid want = compose(turn, devicePose(p)), got = devicePose(o);
      CHECK(gapMetres(got, want) < 1e-5 && gapDegrees(got, want) < 0.05, "on: device %u is turned with the world (%.6f m, %.5f deg off)", dev,
            gapMetres(got, want), gapDegrees(got, want));
      CHECK(restSame(o, p), "on: only device %u's world-from-driver changes: position, speeds and the rest are the driver's own", dev);
    }
    CHECK(lc.turned.load() == turned0 + 4, "every turned pose is counted, so the overlay can see it's working");
    // The headset is reported as tracked, before the turn, so the overlay still sees how you're really lying.
    p = randPose();
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    CHECK(reportedHead(head) && gapMetres(head, devicePose(p)) < 1e-5 && gapDegrees(head, devicePose(p)) < 0.05, "turned: the headset is reported before the turn");
    CHECK(gapDegrees(devicePose(host.pose()), devicePose(p)) > 80, "while SteamVR gets it turned");

    // A driver that leaves its world rotation all zeros, the way SteamVR's null headset does: SteamVR reads that as no rotation,
    // so the turn must come out whole, not wiped out by multiplying with zero.
    {
      p = randPose();
      p.qWorldFromDriverRotation = {0, 0, 0, 0};
      p.qDriverFromHeadRotation = {0, 0, 0, 0};
      p.qRotation = {0, 0, 0, 0};  // the null headset's own rotation is all zeros too
      api->TrackedDevicePoseUpdated(0, p, sizeof p);
      vr::DriverPose_t asSteamVrReadsIt = p;
      asSteamVrReadsIt.qWorldFromDriverRotation = {1, 0, 0, 0};
      asSteamVrReadsIt.qDriverFromHeadRotation = {1, 0, 0, 0};
      asSteamVrReadsIt.qRotation = {1, 0, 0, 0};
      CHECK(fromHmd(host.pose().qRotation).w == 1 && fromHmd(host.pose().qDriverFromHeadRotation).w == 1,
            "turned, an all-zero rotation goes on as none, so SteamVR can't multiply the turn away with it");
      vr::DriverPose_t o = host.pose();
      if (o.qDriverFromHeadRotation.w == 0 && o.qDriverFromHeadRotation.x == 0 && o.qDriverFromHeadRotation.y == 0 && o.qDriverFromHeadRotation.z == 0)
        o.qDriverFromHeadRotation = {1, 0, 0, 0};  // passed on as it came: SteamVR reads it as none
      const Rigid want = compose(turn, devicePose(asSteamVrReadsIt)), got = devicePose(o);
      CHECK(gapMetres(got, want) < 1e-5 && gapDegrees(got, want) < 0.05, "an all-zero world rotation is no rotation: the turn comes out whole (%.6f m, %.4f deg off)",
            gapMetres(got, want), gapDegrees(got, want));
      CHECK(reportedHead(head) && gapMetres(head, devicePose(asSteamVrReadsIt)) < 1e-5 && gapDegrees(head, devicePose(asSteamVrReadsIt)) < 0.05,
            "and the headset is reported the way SteamVR reads it");
      const fhlive::DeviceOffset off = randOffset();
      publish(ch, 3, 4, off, kNone);
      p.qWorldFromDriverRotation = {0, 0, 0, 0};
      api->TrackedDevicePoseUpdated(3, p, sizeof p);
      const Rigid wantHand = compose(compose(turn, devicePose(asSteamVrReadsIt)), asRigid(off)), gotHand = devicePose(host.pose());
      CHECK(gapMetres(gotHand, wantHand) < 1e-5 && gapDegrees(gotHand, wantHand) < 0.05, "and a hand's offset keeps its turn too (%.6f m, %.4f deg off)",
            gapMetres(gotHand, wantHand), gapDegrees(gotHand, wantHand));
      publish(ch, 3, 4, kNone, kNone);
    }

    // A hand with an offset gets both: the world turned, then the offset in the hand's own frame.
    {
      const fhlive::DeviceOffset o = randOffset();
      publish(ch, 3, 4, o, kNone);
      p = randPose();
      api->TrackedDevicePoseUpdated(3, p, sizeof p);
      const Rigid want = compose(compose(turn, devicePose(p)), asRigid(o)), got = devicePose(host.pose());
      CHECK(gapMetres(got, want) < 1e-5 && gapDegrees(got, want) < 0.05, "a hand's offset and the turn together (%.6f m, %.5f deg off)", gapMetres(got, want),
            gapDegrees(got, want));
      publish(ch, 3, 4, kNone, kNone);
    }

    // Nonsense in the file never turns anything, and never makes a broken pose.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const Rigid broken[] = {{{nan, 0, 0, 0}, {0, 0, 0}}, {{2, 0, 0, 0}, {0, 0, 0}}, {{1, 0, 0, 0}, {1e9, 0, 0}}, {{1, 0, 0, 0}, {nan, 0, 0}}, {{0, 0, 0, 0}, {0, 0, 0}}};
    for (const Rigid& b : broken) {
      setLie(1, b);
      beat();
      p = randPose();
      api->TrackedDevicePoseUpdated(0, p, sizeof p);
      CHECK(!memcmp(host.last, &p, sizeof p), "a broken turn in the file leaves the headset alone");
    }
    {
      fhlive::seqWriteBegin(lc.seq);
      lc.on = 7;  // not 1: an older or broken file
      fhlive::seqWriteEnd(lc.seq);
      p = randPose();
      api->TrackedDevicePoseUpdated(0, p, sizeof p);
      CHECK(!memcmp(host.last, &p, sizeof p), "on has to be exactly 1");
    }

    // The overlay gone: its beat stops, and a few seconds later so does the turn. Back, and it turns again.
    setLie(1, turn);
    beat();
    p = randPose();
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    CHECK(memcmp(host.last, &p, sizeof p) != 0, "turning while the overlay's beat moves");
    const auto stopped = C::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(int(fhlive::kLieBeatSecs * 1000) - 1500));
    p = randPose();
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    CHECK(memcmp(host.last, &p, sizeof p) != 0, "still turning %.1f s after the last beat", std::chrono::duration<double>(C::now() - stopped).count());
    std::this_thread::sleep_for(std::chrono::milliseconds(1800));
    p = randPose();
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    CHECK(!memcmp(host.last, &p, sizeof p), "no beat for %.1f s: the overlay's gone, so the headset goes through untouched",
          std::chrono::duration<double>(C::now() - stopped).count());
    beat();
    p = randPose();
    api->TrackedDevicePoseUpdated(0, p, sizeof p);
    CHECK(memcmp(host.last, &p, sizeof p) != 0, "the beat back: turning again");

    // A streaming headset's own late shift of the picture (Steam Link). SteamVR hands the headset's driver each frame with the
    // head pose it was drawn for, turn and all; the headset shifts the picture by how far that is from where it really is. So
    // the turn has to come back out of that pose on its way, or the picture swings 85 degrees off into black (the Frame
    // over Steam Link on Windows, 29 November). Windows only: the Frame's own SteamVR draws straight to its screen.
#ifdef _WIN32
    {
      using Eye8 = vr::IVRDriverDirectModeComponent::SubmitLayerPerEye_t;
      FramesV9* volatile f9 = &frames9;
      FramesV8* volatile f8 = &frames8;
      // Two eyes as SteamVR fills them: textures, bounds and projection all their own, and the pose the frame was drawn for.
      auto fill = [](Eye8& e, int eye, Rigid drawnAt) {
        e.hTexture = 1000 + eye;
        e.hDepthTexture = 2000 + eye;
        e.bounds = {0.1f * eye, 0.2f, 0.9f, 0.8f};
        for (int i = 0; i < 4; ++i)
          for (int j = 0; j < 4; ++j) e.mProjection.m[i][j] = float(i * 4 + j + eye);
        e.mHmdPose = matrixOf(drawnAt);
      };
      auto frame9 = [&](Rigid drawnAt, EyeV9 (&eyes)[2]) {
        memset(eyes, 0x5A, sizeof(EyeV9) * 2);
        for (int e = 0; e < 2; ++e) { fill(eyes[e].e, e, drawnAt); eyes[e].predictedSecs = 0.031f + e; }
      };
      // Everything in what the headset got but the pose is exactly what SteamVR sent.
      auto restSame9 = [&](const EyeV9 (&sent)[2]) {
        EyeV9 a[2], b[2];
        memcpy(a, sent, sizeof a);
        memcpy(b, frames9.got, sizeof b);
        for (int e = 0; e < 2; ++e) { memset(&a[e].e.mHmdPose, 0, sizeof(vr::HmdMatrix34_t)); memset(&b[e].e.mHmdPose, 0, sizeof(vr::HmdMatrix34_t)); }
        return !memcmp(a, b, sizeof a);
      };
      auto headsetPose = [&](const vr::DriverPose_t& real) { api->TrackedDevicePoseUpdated(0, real, sizeof real); return devicePose(host.pose()); };
      // The head moved a little between the pose SteamVR drew for and now: predicted ahead, as a streamed frame is.
      const Rigid ahead{axisTurn(0.2, 1, 0.1, 3), {0.002, -0.001, 0.003}};

      vr::ITrackedDeviceServerDriver* volatile padDriver = &pad;
      CHECK(api->TrackedDeviceAdded("TESTPAD-0001", vr::TrackedDeviceClass_Controller, padDriver), "a controller is added as its driver asked");
      CHECK(padVt[3] == originalPadGetComponent, "a controller's parts are left alone");
      CHECK(vtable[0] != originalAddedSlot, "SteamVR adding a headset is watched");
      CHECK(api->TrackedDeviceAdded("TESTHMD-0001", vr::TrackedDeviceClass_HMD, &headset9), "the headset is added as its driver asked");
      CHECK(host.frames == &frames9 && host.framesVersion == "IVRDriverDirectModeComponent_009", "SteamVR gets the headset's frame part as it is");
      CHECK(headsetVt[3] != originalGetComponent && frames9Vt[4] != originalSubmit9, "and that part's frames are watched");

      // Off: frames go to the headset exactly as SteamVR sent them.
      setLie(0, turn);
      beat();
      EyeV9 sent[2];
      for (int i = 0; i < 50; ++i) {
        p = randPose();
        const Rigid seen = headsetPose(p);
        frame9(compose(seen, ahead), sent);
        f9->SubmitLayer(sent);
        CHECK(!memcmp(frames9.got, sent, sizeof sent), "lying down off: frame %d reaches the headset untouched", i);
      }

      // On: the frame was drawn turned; the headset gets it drawn from where the head really was, moved on by as much as the
      // head really moved, and nothing else in it changed.
      setLie(1, turn);
      beat();
      const uint32_t fixed0 = lc.framesFixed.load();
      double worstM = 0, worstDeg = 0, leastTurn = 360;
      int restWrong = 0;
      for (int i = 0; i < 2000; ++i) {
        p = randPose();
        const Rigid seen = headsetPose(p), real = devicePose(p);
        frame9(compose(seen, ahead), sent);
        f9->SubmitLayer(sent);
        const Rigid want = compose(real, ahead);
        for (int e = 0; e < 2; ++e) {
          const Rigid got = rigidOf(frames9.got[e].e.mHmdPose);
          worstM = std::max(worstM, gapMetres(got, want));
          worstDeg = std::max(worstDeg, gapDegrees(got, want));
        }
        leastTurn = std::min(leastTurn, gapDegrees(compose(seen, ahead), want));
        restWrong += !restSame9(sent);
      }
      CHECK(leastTurn > 80, "(SteamVR drew every frame turned, %.1f degrees or more from the real head)", leastTurn);
      CHECK(worstM < 1e-4 && worstDeg < 0.05, "turned: the headset gets each frame's pose with the turn taken out, both eyes (worst %.6f m, %.4f deg off)", worstM, worstDeg);
      CHECK(restWrong == 0, "and the textures, bounds, projection and prediction time are exactly SteamVR's (%d frames differ)", restWrong);
      CHECK(lc.framesFixed.load() == fixed0 + 2000, "every fixed frame is counted (%u)", lc.framesFixed.load() - fixed0);

      // A layer with no real pose in it (all zeros) is passed on as it came.
      frame9(compose(headsetPose(randPose()), ahead), sent);
      for (int e = 0; e < 2; ++e) memset(&sent[e].e.mHmdPose, 0, sizeof(vr::HmdMatrix34_t));
      f9->SubmitLayer(sent);
      CHECK(!memcmp(frames9.got, sent, sizeof sent), "a layer with no real pose is left alone");

      // Switched off: frames SteamVR drew just before, still turned, are fixed; frames drawn after are left alone.
      setLie(0, turn);
      p = randPose();
      Rigid seen = headsetPose(p);
      const Rigid real = devicePose(p);
      CHECK(same(seen, real), "(off: SteamVR sees the real head again)");
      frame9(compose(compose(turn, real), ahead), sent);
      f9->SubmitLayer(sent);
      Rigid got = rigidOf(frames9.got[0].e.mHmdPose);
      CHECK(gapMetres(got, compose(real, ahead)) < 1e-4 && gapDegrees(got, compose(real, ahead)) < 0.05,
            "just switched off: a frame drawn turned, still on its way, gets the turn taken out (%.4f deg off)", gapDegrees(got, compose(real, ahead)));
      frame9(compose(real, ahead), sent);
      f9->SubmitLayer(sent);
      CHECK(!memcmp(frames9.got, sent, sizeof sent), "just switched off: a frame drawn after is left alone");
      // Half a second on, the old turn is gone for good: no frame drawn with it is still on its way.
      std::this_thread::sleep_for(std::chrono::milliseconds(650));
      seen = headsetPose(p);
      frame9(compose(compose(turn, real), ahead), sent);
      f9->SubmitLayer(sent);
      CHECK(!memcmp(frames9.got, sent, sizeof sent), "off a while: nothing is taken out of any frame");

      // Switched on: frames drawn just before, not turned, are left alone; frames drawn turned are fixed.
      setLie(1, turn);
      beat();
      p = randPose();
      seen = headsetPose(p);
      frame9(compose(devicePose(p), ahead), sent);
      f9->SubmitLayer(sent);
      CHECK(!memcmp(frames9.got, sent, sizeof sent), "just switched on: a frame drawn before the turn is left alone");
      frame9(compose(seen, ahead), sent);
      f9->SubmitLayer(sent);
      got = rigidOf(frames9.got[1].e.mHmdPose);
      CHECK(gapDegrees(got, compose(devicePose(p), ahead)) < 0.05, "just switched on: a frame drawn turned is fixed");

      // An older streaming driver, whose frame part is 008: each eye is shorter, and the second eye's pose is found all the same.
      CHECK(api->TrackedDeviceAdded("OLDER-HMD", vr::TrackedDeviceClass_HMD, &headset8) && host.frames == &frames8 &&
                host.framesVersion == "IVRDriverDirectModeComponent_008",
            "an 008 headset: SteamVR gets its frame part as it is");
      CHECK(frames8Vt[4] != originalSubmit8, "and its frames are watched too");
      p = randPose();
      seen = headsetPose(p);
      Eye8 sent8[2];
      memset(sent8, 0x5A, sizeof sent8);
      for (int e = 0; e < 2; ++e) fill(sent8[e], e, compose(seen, ahead));
      f8->SubmitLayer(sent8);
      for (int e = 0; e < 2; ++e) {
        got = rigidOf(frames8.got[e].mHmdPose);
        CHECK(gapMetres(got, compose(devicePose(p), ahead)) < 1e-4 && gapDegrees(got, compose(devicePose(p), ahead)) < 0.05, "008: eye %d's pose has the turn taken out", e);
        CHECK(frames8.got[e].hTexture == sent8[e].hTexture && !memcmp(&frames8.got[e].mProjection, &sent8[e].mProjection, sizeof sent8[e].mProjection),
              "008: eye %d's texture and projection untouched", e);
      }

      // What it adds to each frame, turned. A frame is a few layers, 90 to 144 times a second.
      {
        const int N = 200000;
        frame9(compose(seen, ahead), sent);
        auto t0 = C::now();
        for (int i = 0; i < N; ++i) f9->SubmitLayer(sent);
        const double ns = std::chrono::duration<double, std::nano>(C::now() - t0).count() / N;
        printf("Lying down, streamed: %.0f ns a layer to take the turn out of its pose\n", ns);
        CHECK(ns < 5000, "fixing a frame has become expensive (%.0f ns a layer)", ns);
      }

      // lie-test3 over Steam Link (29 November): the PC's dashboard panel came out above my head, upside down. A Steam
      // Frame keeps the dashboard and has the PC draw its panels where the Frame says, in the real room. So while the
      // Frame's dashboard is open nothing's turned, and the driver learns that from the path property Steam Link keeps it in.
      {
        FakePaths& paths = ctx.paths;
        const char* const at = fh::vrlinkdash::kStatePath;
        auto tick = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); provider->RunFrame(); };
        auto handTurned = [&] {
          p = randPose();
          api->TrackedDevicePoseUpdated(3, p, sizeof p);
          return gapDegrees(devicePose(host.pose()), devicePose(p)) > 80;
        };
        setLie(1, turn);
        beat();
        paths.set(at, nullptr);
        tick();
        CHECK(handTurned() && lc.remoteDash.load() == 0, "no Frame streaming, nothing at that path: turned as before");
        const int reads0 = paths.reads;
        paths.set(at, "OAE=");
        tick();
        beat();
        CHECK(paths.reads > reads0, "the driver reads the Frame's dashboard state on SteamVR's own loop");
        CHECK(lc.remoteDash.load() == 1, "lie-test3 over Steam Link: the Frame's dashboard is open, and the overlay is told");
        CHECK(!handTurned(), "lie-test3 over Steam Link: nothing's turned while it's open, so the PC's panels land where the Frame put them");
        p = randPose();
        Rigid seen = headsetPose(p);
        CHECK(gapDegrees(seen, devicePose(p)) < 0.05 && gapMetres(seen, devicePose(p)) < 1e-5, "the headset isn't turned either");
        frame9(compose(seen, ahead), sent);
        f9->SubmitLayer(sent);
        CHECK(!memcmp(frames9.got, sent, sizeof sent), "a frame drawn with the dashboard open reaches the headset untouched");
        paths.set(at, "OAI=");
        tick();
        CHECK(!handTurned() && lc.remoteDash.load() == 1, "dimmed behind a docked panel, which still shows: still upright");
        paths.set(at, "");
        tick();
        beat();
        CHECK(handTurned() && lc.remoteDash.load() == 0, "the Frame's dashboard shut: turned again");
        p = randPose();
        seen = headsetPose(p);
        frame9(compose(seen, ahead), sent);
        f9->SubmitLayer(sent);
        CHECK(gapDegrees(rigidOf(frames9.got[0].e.mHmdPose), compose(devicePose(p), ahead)) < 0.05, "and frames get the turn taken out again");
        paths.set(at, "not base64 at all!");
        tick();
        CHECK(handTurned() && lc.remoteDash.load() == 0, "something at that path that isn't the Frame's state: turned, as if shut");
        paths.set(at, std::string(9000, 'O').c_str());
        tick();
        CHECK(handTurned(), "too long to read: turned, as if shut");
        paths.set(at, "OAE=");
        tick();
        const int reads1 = paths.reads;
        for (int i = 0; i < 200; ++i) provider->RunFrame();
        CHECK(paths.reads - reads1 <= 1, "read at most every 50 ms, however often SteamVR runs the driver (%d reads)", paths.reads - reads1);
        paths.set(at, nullptr);
        tick();
        CHECK(lc.remoteDash.load() == 0, "Steam Link gone: shut");
      }
      setLie(0, turn);
    }
#else
    CHECK(vtable[0] == originalAddedSlot, "the Frame: SteamVR adding devices isn't watched, so it's just as I saw it working");
    (void)padVt;
    (void)originalPadGetComponent;
#endif

    // What it adds to each pose: on (and turning), and off.
    {
      const int N = 2000000;
      p = randPose();
      auto direct = [&](uint32_t which) { host.which = which; host.size = sizeof p; ++host.calls; memcpy(host.last, &p, sizeof p); };
      setLie(1, turn);  // the streamed-frame checks above end switched off: on, so "turning" really turns
      beat();
      const uint64_t turnedBefore = lc.turned.load();
      auto t0 = C::now();
      for (int i = 0; i < N; ++i) direct(5);
      auto t1 = C::now();
      for (int i = 0; i < N; ++i) api->TrackedDevicePoseUpdated(5, p, sizeof p);
      auto t2 = C::now();
      CHECK(lc.turned.load() - turnedBefore == uint64_t(N), "the cost of turning was measured turning (%llu of %d poses turned)",
            (unsigned long long)(lc.turned.load() - turnedBefore), N);
      setLie(0, turn);
      for (int i = 0; i < N; ++i) api->TrackedDevicePoseUpdated(5, p, sizeof p);
      auto t3 = C::now();
      auto ns = [&](C::time_point a, C::time_point b) { return std::chrono::duration<double, std::nano>(b - a).count() / N; };
      const double on = ns(t1, t2) - ns(t0, t1), offCost = ns(t2, t3) - ns(t0, t1);
      printf("Lying down cost per pose: %.0f ns turning, %.0f ns off. Every device at 1000 poses a second, 5 devices: %.4f%% of one CPU core\n", on, offCost,
             5 * 1000 * on / 1e9 * 100);
      CHECK(on < 2000, "lying down has become expensive (%.0f ns a pose)", on);
    }
    setLie(0, turn);
  }

  // ---------------------------------------------------------------- buttons
  {
    fhlive::InputChannel& in = shm->input;
    CHECK(in.magic.load() == fhlive::kInputMagic, "the overlay needs to be able to see the button hook is there");

    // Two hands, as the Frame's controllers set themselves up. Their devices are 3 and 4, which the fake says are containers 1003 and 1004.
    std::map<std::string, vr::VRInputComponentHandle_t> H;
    auto makeBool = [&](vr::PropertyContainerHandle_t c, const char* hand, const char* name) {
      vr::VRInputComponentHandle_t h = 0;
      inputApi->CreateBooleanComponent(c, name, &h);
      H[std::string(hand) + name] = h;
    };
    auto makeScalar = [&](vr::PropertyContainerHandle_t c, const char* hand, const char* name) {
      vr::VRInputComponentHandle_t h = 0;
      inputApi->CreateScalarComponent(c, name, &h, vr::VRScalarType_Absolute, vr::VRScalarUnits_NormalizedOneSided);
      H[std::string(hand) + name] = h;
    };
    for (auto [c, hand] : {std::pair<vr::PropertyContainerHandle_t, const char*>{1003, "L"}, {1004, "R"}}) {
      for (const char* n : {"/input/a/click", "/input/a/touch", "/input/b/click", "/input/b/touch", "/input/trigger/click", "/input/trigger/touch", "/input/system/click", "/input/thumbstick/touch"}) makeBool(c, hand, n);
      for (const char* n : {"/input/trigger/value", "/input/thumbstick/x", "/input/thumbstick/y"}) makeScalar(c, hand, n);
    }
    CHECK(H["R/input/b/click"] != 0, "the real SteamVR still gets to make its handles");
    CHECK(in.components.load() == H.size(), "it hears about every control being set up (%u of %zu)", in.components.load(), H.size());
    publish(ch, 3, 4, kNone, kNone);

    using Clock = std::chrono::steady_clock;
    const auto tick = [&] { provider->RunFrame(); };
    // SteamVR's main loop, at about its usual rate.
    const auto runFor = [&](int ms) {
      const auto end = Clock::now() + std::chrono::milliseconds(ms);
      while (Clock::now() < end) {
        tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    };
    const auto clearHeard = [&] { std::lock_guard<std::mutex> lock(fakeInput.m); fakeInput.heard.clear(); };
    const auto heardNow = [&] { std::lock_guard<std::mutex> lock(fakeInput.m); return fakeInput.heard; };
    const auto said = [&](const std::string& who, float v) {
      for (const auto& e : heardNow()) if (e.h == H[who] && e.v == v) return true;
      return false;
    };
    const auto indexOf = [&](const std::string& who, float v) {
      const auto all = heardNow();
      for (size_t i = 0; i < all.size(); ++i) if (all[i].h == H[who] && all[i].v == v) return int(i);
      return -1;
    };
    const auto lastSaid = [&](const std::string& who) {
      float v = -1;
      for (const auto& e : heardNow()) if (e.h == H[who]) v = e.v;
      return v;
    };
    const auto setTable = [&](const fhlive::InputTable& t) {
      fhlive::seqWriteBegin(in.tableSeq);
      memcpy(&in.table, &t, sizeof t);
      fhlive::seqWriteEnd(in.tableSeq);
    };
    const auto step = [](fhlive::WireStep& s, int hand, const char* path, int kind, int delay) {
      s = fhlive::WireStep{};
      s.hand = uint8_t(hand);
      s.kind = uint8_t(kind);
      s.delayMs = uint16_t(delay);
      snprintf(s.path, sizeof s.path, "%s", path);
    };
    tick();

    // A report goes straight through while nothing's been asked for, and the count moves.
    clearHeard();
    const uint64_t reportsBefore = in.reports.load();
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);
    inputApi->UpdateScalarComponent(H["R/input/trigger/value"], 0.5f, 0);
    CHECK(said("R/input/a/click", 1.f) && said("R/input/trigger/value", 0.5f), "with nothing recorded, buttons reach SteamVR untouched");
    CHECK(in.reports.load() == reportsBefore + 2, "the count of reports moves, so the page knows this controller's being heard");
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], false, 0);
    inputApi->UpdateScalarComponent(H["R/input/trigger/value"], 0.f, 0);
    const uint64_t unknownBefore = in.unknownReports.load();
    inputApi->UpdateBooleanComponent(99999, true, 0);
    CHECK(in.unknownReports.load() == unknownBefore + 1 && !heardNow().empty() && heardNow().back().h == 99999, "something it never saw set up still reaches SteamVR, and gets counted");

    // The asked-for example: B plays press A, press trigger, release trigger, release A.
    static fhlive::InputTable table;
    memset(&table, 0, sizeof table);
    table.macros = 1;
    {
      fhlive::WireMacro& m = table.macro[0];
      m.hand = 1;
      snprintf(m.path, sizeof m.path, "/input/b");
      m.count = 4;
      step(m.steps[0], 1, "/input/a", fhlive::StepPress, 0);
      step(m.steps[1], 1, "/input/trigger", fhlive::StepPress, 40);
      step(m.steps[2], 1, "/input/trigger", fhlive::StepRelease, 40);
      step(m.steps[3], 1, "/input/a", fhlive::StepRelease, 40);
    }
    setTable(table);
    in.enabled.store(1);
    tick();
    clearHeard();

    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    CHECK(!said("R/input/b/click", 1.f), "the button that plays it doesn't reach the game");
    runFor(35);
    CHECK(in.macrosPlayed.load() == 1, "pressing it starts it");
    CHECK(said("R/input/a/click", 1.f), "A goes down straight away");
    CHECK(said("R/input/a/touch", 1.f), "and a thumb's on it, like a real press");
    CHECK(!said("R/input/trigger/click", 1.f), "the trigger waits its turn");
    runFor(200);
    const int aDown = indexOf("R/input/a/click", 1.f), trigDown = indexOf("R/input/trigger/click", 1.f), trigValue = indexOf("R/input/trigger/value", 1.f), trigUp = indexOf("R/input/trigger/click", 0.f), aUp = indexOf("R/input/a/click", 0.f);
    CHECK(aDown >= 0 && trigDown > aDown && trigUp > trigDown && aUp > trigUp, "in the order recorded: %d %d %d %d", aDown, trigDown, trigUp, aUp);
    CHECK(trigValue >= 0, "the trigger's pull goes all the way as well, for a game that reads that");
    CHECK(lastSaid("R/input/a/click") == 0.f && lastSaid("R/input/trigger/click") == 0.f && lastSaid("R/input/trigger/value") == 0.f && lastSaid("R/input/a/touch") == 0.f, "nothing's left held down");
    CHECK(!said("R/input/b/click", 1.f), "and the game never saw B");
    const uint64_t playedOnce = in.macrosPlayed.load();
    clearHeard();
    runFor(120);
    CHECK(in.macrosPlayed.load() == playedOnce && heardNow().empty(), "still holding B doesn't play it again");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(20);
    CHECK(heardNow().empty(), "and letting go of it says nothing");

    // Your own thumb on A while the combo's holding A: the game keeps seeing it held, then what your thumb's really doing.
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);  // physically on it from before
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(10);
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], false, 0);  // let go mid-combo
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);   // and back on
    CHECK(lastSaid("R/input/a/click") == 1.f, "while it's held by the combo, your own letting go doesn't reach the game");
    runFor(200);
    CHECK(lastSaid("R/input/a/click") == 1.f, "when the combo lets go, the game hears the truth: your thumb's still on it");
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], false, 0);
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    CHECK(lastSaid("R/input/a/click") == 0.f, "and then that it's come off");
    runFor(20);

    // The dashboard opens mid-sequence: everything's let go of at once and buttons are yours again.
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(15);
    CHECK(said("R/input/a/click", 1.f), "started");
    in.enabled.store(0);
    tick();
    CHECK(lastSaid("R/input/a/click") == 0.f, "the dashboard opening lets go of what it's holding");
    CHECK(lastSaid("R/input/b/click") == 1.f, "and tells SteamVR what your hand's really doing");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    CHECK(lastSaid("R/input/b/click") == 0.f, "with the dashboard open B is just B");
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(30);
    CHECK(said("R/input/b/click", 1.f) && !said("R/input/a/click", 1.f), "and it doesn't play");
    // Still holding it when the dashboard shuts: the game's told it's up, and it won't play until it's pressed again.
    in.enabled.store(1);
    tick();
    CHECK(lastSaid("R/input/b/click") == 0.f, "shutting the dashboard with B held tells the game it isn't");
    clearHeard();
    runFor(30);
    CHECK(!said("R/input/a/click", 1.f), "and doesn't set the combo off");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(10);

    // Changing what's saved while it's playing lets go too.
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(15);
    fhlive::InputTable none;
    memset(&none, 0, sizeof none);
    setTable(none);
    tick();
    CHECK(lastSaid("R/input/a/click") == 0.f && lastSaid("R/input/b/click") == 1.f, "a new table stands down from the old one");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    CHECK(lastSaid("R/input/b/click") == 0.f, "and B is B again");
    setTable(table);
    tick();

    // Repeat while held.
    table.macro[0].repeat = 1;
    setTable(table);
    tick();
    const uint64_t startPlayed = in.macrosPlayed.load();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(600);
    int downs = 0;
    for (const auto& e : heardNow()) if (e.h == H["R/input/a/click"] && e.v == 1.f) ++downs;
    CHECK(downs >= 2, "a repeating one goes round again while it's held (%d times)", downs);
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(250);
    CHECK(lastSaid("R/input/a/click") == 0.f, "and stops, with nothing held");
    clearHeard();
    runFor(120);
    CHECK(heardNow().empty(), "and stays stopped");
    (void)startPlayed;
    // 7 November: B cancelled placing a hand, and the macro on B played anyway. Macros come back on as the placing ends, with B
    // still down, and a repeating one took that for being held. It has to be let go and pressed again, the same as any other.
    in.enabled.store(0);
    tick();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(10);
    in.enabled.store(1);
    tick();
    clearHeard();
    runFor(400);
    CHECK(!said("R/input/a/click", 1.f), "a press from before macros came back on doesn't start a repeating one");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(20);
    CHECK(!said("R/input/a/click", 1.f), "nor does letting go of it");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(600);
    int again = 0;
    for (const auto& e : heardNow()) if (e.h == H["R/input/a/click"] && e.v == 1.f) ++again;
    CHECK(again >= 2, "a new press plays it and goes round again (%d times)", again);
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(250);
    CHECK(lastSaid("R/input/a/click") == 0.f, "and stops, with nothing held");
    clearHeard();
    runFor(120);
    CHECK(heardNow().empty(), "and stays stopped");
    table.macro[0].repeat = 0;

    // Resting on it plays it, and pressing it is left alone.
    table.macro[0].onTouch = 1;
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    CHECK(said("R/input/b/click", 1.f), "with a touch playing it, the press still reaches the game");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    inputApi->UpdateBooleanComponent(H["R/input/b/touch"], true, 0);
    runFor(20);
    CHECK(!said("R/input/b/touch", 1.f) && said("R/input/a/click", 1.f), "and the touch plays it instead of reaching the game");
    runFor(200);
    inputApi->UpdateBooleanComponent(H["R/input/b/touch"], false, 0);
    runFor(10);
    table.macro[0].onTouch = 0;

    // dafaithz81, 0.6.7 (#7): more than one macro on one button, all going off together. The driver keeps each macro to itself,
    // so two on right B both start on one press, and a button both of them press stays down until the last one lets it go.
    memset(&table, 0, sizeof table);
    table.macros = 2;
    {
      fhlive::WireMacro& m = table.macro[0];
      m.hand = 1;
      snprintf(m.path, sizeof m.path, "/input/b");
      m.count = 4;
      step(m.steps[0], 1, "/input/a", fhlive::StepPress, 0);
      step(m.steps[1], 0, "/input/a", fhlive::StepPress, 20);
      step(m.steps[2], 0, "/input/a", fhlive::StepRelease, 20);
      step(m.steps[3], 1, "/input/a", fhlive::StepRelease, 150);
    }
    {
      fhlive::WireMacro& m = table.macro[1];
      m.hand = 1;
      snprintf(m.path, sizeof m.path, "/input/b");
      m.count = 4;
      step(m.steps[0], 1, "/input/trigger", fhlive::StepPress, 0);
      step(m.steps[1], 1, "/input/a", fhlive::StepPress, 10);
      step(m.steps[2], 1, "/input/a", fhlive::StepRelease, 40);
      step(m.steps[3], 1, "/input/trigger", fhlive::StepRelease, 20);
    }
    setTable(table);
    tick();
    clearHeard();
    const uint64_t stackBefore = in.macrosPlayed.load();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    tick();
    CHECK(in.macrosPlayed.load() == stackBefore + 2, "dafaithz81, 0.6.7 (#7): one press of B starts both macros on it");
    CHECK(said("R/input/a/click", 1.f) && said("R/input/trigger/click", 1.f), "dafaithz81, 0.6.7 (#7): both first steps go out on the same frame");
    runFor(110);
    CHECK(lastSaid("R/input/a/click") == 1.f, "dafaithz81, 0.6.7 (#7): A stays down while the first macro still holds it, though the second let it go");
    runFor(250);
    CHECK(lastSaid("R/input/a/click") == 0.f && lastSaid("R/input/trigger/click") == 0.f && lastSaid("R/input/trigger/value") == 0.f && lastSaid("R/input/a/touch") == 0.f,
          "dafaithz81, 0.6.7 (#7): each one finishes on its own timing, and nothing is left held");
    CHECK(!said("R/input/b/click", 1.f), "dafaithz81, 0.6.7 (#7): the game never sees B");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(20);
    // What the reporter does today: one macro on resting on B, another on pressing it. Both still go off, each from its own part.
    table.macro[0].onTouch = 1;
    setTable(table);
    tick();
    clearHeard();
    const uint64_t touchPressBefore = in.macrosPlayed.load();
    inputApi->UpdateBooleanComponent(H["R/input/b/touch"], true, 0);
    runFor(15);
    CHECK(in.macrosPlayed.load() == touchPressBefore + 1, "dafaithz81, 0.6.7 (#7): resting on B plays the touch macro alone");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    runFor(15);
    CHECK(in.macrosPlayed.load() == touchPressBefore + 2, "dafaithz81, 0.6.7 (#7): pressing B then plays the press macro too");
    runFor(300);
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    inputApi->UpdateBooleanComponent(H["R/input/b/touch"], false, 0);
    runFor(20);
    CHECK(lastSaid("R/input/a/click") == 0.f && lastSaid("R/input/trigger/click") == 0.f, "dafaithz81, 0.6.7 (#7): and nothing is left held after both");

    // Four on one button, the most the app saves. One press starts all four on the same frame.
    memset(&table, 0, sizeof table);
    table.macros = 4;
    {
      const char* what[4] = {"/input/a", "/input/trigger", "/input/a", "/input/trigger"};
      for (int i = 0; i < 4; ++i) {
        fhlive::WireMacro& m = table.macro[i];
        m.hand = 1;
        snprintf(m.path, sizeof m.path, "/input/b");
        m.count = 2;
        step(m.steps[0], 1, what[i], fhlive::StepPress, 0);
        step(m.steps[1], 1, what[i], fhlive::StepRelease, 30 + 20 * i);
      }
    }
    setTable(table);
    tick();
    clearHeard();
    const uint64_t fourBefore = in.macrosPlayed.load();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    tick();
    CHECK(in.macrosPlayed.load() == fourBefore + 4, "one press of B starts all four macros on it");
    runFor(300);
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(20);
    CHECK(lastSaid("R/input/a/click") == 0.f && lastSaid("R/input/trigger/click") == 0.f && !said("R/input/b/click", 1.f),
          "all four finish, nothing is left held, and the game never sees B");

    // A stick pushed, and let go back to where your thumb really is.
    memset(&table, 0, sizeof table);
    table.macros = 1;
    {
      fhlive::WireMacro& m = table.macro[0];
      m.hand = 0;
      snprintf(m.path, sizeof m.path, "/input/a");
      m.count = 2;
      step(m.steps[0], 1, "/input/thumbstick", fhlive::StepPush, 0);
      m.steps[0].y = 100;
      step(m.steps[1], 1, "/input/thumbstick", fhlive::StepCentre, 40);
    }
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.25f, 0);
    inputApi->UpdateBooleanComponent(H["L/input/a/click"], true, 0);
    runFor(15);
    CHECK(said("R/input/thumbstick/y", 1.f), "a macro on one hand can play the other hand's stick");
    runFor(120);
    CHECK(lastSaid("R/input/thumbstick/y") == 0.f && lastSaid("R/input/thumbstick/x") == 0.25f, "and hands the stick back as your thumb has it");
    inputApi->UpdateBooleanComponent(H["L/input/a/click"], false, 0);
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.f, 0);

    // A rewired button: A's press reaches the game as B's, straight away.
    memset(&table, 0, sizeof table);
    table.routes = 2;
    table.route[0].fromHand = 1; table.route[0].toHand = 1;
    snprintf(table.route[0].from, sizeof table.route[0].from, "/input/a");
    snprintf(table.route[0].to, sizeof table.route[0].to, "/input/b");
    table.route[1].fromHand = 0; table.route[1].toHand = fhlive::kNoHand;
    snprintf(table.route[1].from, sizeof table.route[1].from, "/input/b");
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);
    CHECK(said("R/input/b/click", 1.f) && !said("R/input/a/click", 1.f), "A's press arrives as B's");
    inputApi->UpdateBooleanComponent(H["R/input/a/touch"], true, 0);
    CHECK(said("R/input/b/touch", 1.f), "and so does its touch");
    inputApi->UpdateBooleanComponent(H["L/input/b/click"], true, 0);
    CHECK(!said("L/input/b/click", 1.f), "a button rewired to nothing does nothing");
    inputApi->UpdateBooleanComponent(H["L/input/b/click"], false, 0);
    in.enabled.store(0);
    tick();
    CHECK(lastSaid("R/input/b/click") == 0.f && lastSaid("R/input/a/click") == 1.f, "the dashboard opening puts A back as A and lifts B");
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], false, 0);
    inputApi->UpdateBooleanComponent(H["R/input/a/touch"], false, 0);
    in.enabled.store(1);
    tick();

    // A combo made while the game's running: two touches press a button that already does the job.
    memset(&table, 0, sizeof table);
    table.chords = 1;
    table.chord[0].count = 2;
    table.chord[0].targetHand = 1;
    snprintf(table.chord[0].target, sizeof table.chord[0].target, "/input/a");
    table.chord[0].in[0].hand = 0; table.chord[0].in[0].onTouch = 1;
    snprintf(table.chord[0].in[0].path, sizeof table.chord[0].in[0].path, "/input/a");
    table.chord[0].in[1].hand = 0; table.chord[0].in[1].onTouch = 1;
    snprintf(table.chord[0].in[1].path, sizeof table.chord[0].in[1].path, "/input/b");
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["L/input/a/touch"], true, 0);
    tick();
    CHECK(!said("R/input/a/click", 1.f), "one of two isn't the combo");
    CHECK(said("L/input/a/touch", 1.f), "and the touch still reaches the game, as SteamVR's own chords let it");
    inputApi->UpdateBooleanComponent(H["L/input/b/touch"], true, 0);
    tick();
    CHECK(said("R/input/a/click", 1.f), "both is");
    inputApi->UpdateBooleanComponent(H["L/input/a/touch"], false, 0);
    tick();
    CHECK(lastSaid("R/input/a/click") == 0.f, "letting go of either ends it");
    inputApi->UpdateBooleanComponent(H["L/input/b/touch"], false, 0);
    tick();

    // ---- Links: a stick pushed one way, a press on its own, a whole layout, with no game restart (13 November).
    CHECK((in.features.load() & fhlive::kFeatureLinks) && (in.features.load() & fhlive::kFeatureWays), "the overlay can see this driver does links and stick pushes");
    const auto link = [](fhlive::WireLink& l, int fromHand, const char* from, uint8_t fromPart, int toHand, const char* to, uint8_t toPart, float amount = 1.f) {
      l = fhlive::WireLink{};
      l.fromHand = uint8_t(fromHand);
      l.fromPart = fromPart;
      snprintf(l.from, sizeof l.from, "%s", from);
      l.toHand = uint8_t(toHand);
      l.toPart = toPart;
      l.amount = amount;
      if (to) snprintf(l.to, sizeof l.to, "%s", to);
    };
    // Pushing your right stick right presses B. The stick still moves as it did.
    memset(&table, 0, sizeof table);
    table.links = 1;
    link(table.link[0], 1, "/input/thumbstick", fhlive::LinkEast, 1, "/input/b", fhlive::LinkClick);
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.3f, 0);
    tick();
    CHECK(said("R/input/thumbstick/x", 0.3f) && !said("R/input/b/click", 1.f), "a little way right is just the stick moving");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.9f, 0);
    tick();
    CHECK(said("R/input/b/click", 1.f), "most of the way right presses B");
    CHECK(said("R/input/thumbstick/x", 0.9f), "and the game still sees the stick go right, as SteamVR's own d-pad leaves it");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.5f, 0);
    tick();
    CHECK(lastSaid("R/input/b/click") == 1.f, "easing back a little doesn't let go");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.f, 0);
    tick();
    CHECK(lastSaid("R/input/b/click") == 0.f, "back in the middle lets go of B");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], -0.9f, 0);
    tick();
    CHECK(lastSaid("R/input/b/click") == 0.f, "and the other way isn't east");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.f, 0);
    tick();

    // A button pushing a stick up, and no longer doing its own job: here left A and the right stick.
    memset(&table, 0, sizeof table);
    table.links = 1;
    link(table.link[0], 0, "/input/a", fhlive::LinkClick, 1, "/input/thumbstick", fhlive::LinkNorth);
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.2f, 0);
    inputApi->UpdateBooleanComponent(H["L/input/a/click"], true, 0);
    tick();
    CHECK(!said("L/input/a/click", 1.f), "the button's own press doesn't reach the game");
    CHECK(lastSaid("R/input/thumbstick/y") == 1.f && lastSaid("R/input/thumbstick/touch") == 1.f, "it pushes the stick all the way up, with a thumb on it");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/y"], -0.4f, 0);
    CHECK(lastSaid("R/input/thumbstick/y") == 1.f, "while it's held, your thumb on the real stick doesn't fight it");
    inputApi->UpdateBooleanComponent(H["L/input/a/click"], false, 0);
    tick();
    CHECK(lastSaid("R/input/thumbstick/y") == -0.4f && lastSaid("R/input/thumbstick/x") == 0.2f, "let go, and the stick's where your thumb really has it");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/y"], 0.f, 0);
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/x"], 0.f, 0);

    // One press doing what two parts did: A pulls the right trigger all the way and clicks it.
    memset(&table, 0, sizeof table);
    table.links = 2;
    link(table.link[0], 1, "/input/a", fhlive::LinkClick, 1, "/input/trigger", fhlive::LinkClick);
    link(table.link[1], 1, "/input/a", fhlive::LinkClick, 1, "/input/trigger", fhlive::LinkValue, 1.f);
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);
    tick();
    CHECK(said("R/input/trigger/click", 1.f) && said("R/input/trigger/value", 1.f) && !said("R/input/a/click", 1.f), "both, and not A");
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], false, 0);
    tick();
    CHECK(lastSaid("R/input/trigger/click") == 0.f && lastSaid("R/input/trigger/value") == 0.f, "and both let go");

    // The same kind of report sent as another's goes in the hook as it arrives, like a swap: A's touch as B's touch, at once.
    memset(&table, 0, sizeof table);
    table.links = 2;
    link(table.link[0], 1, "/input/a", fhlive::LinkTouch, 1, "/input/b", fhlive::LinkTouch);
    link(table.link[1], 1, "/input/b", fhlive::LinkClick, fhlive::kNoHand, nullptr, 0);
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/a/touch"], true, 0);
    CHECK(said("R/input/b/touch", 1.f) && !said("R/input/a/touch", 1.f), "A's touch arrives as B's, without waiting for SteamVR's loop");
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);
    CHECK(said("R/input/a/click", 1.f), "and A's press, which nothing changed, is still A's");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    CHECK(!said("R/input/b/click", 1.f), "a press set to nothing does nothing");
    // The dashboard opening puts everything back.
    in.enabled.store(0);
    tick();
    CHECK(lastSaid("R/input/a/touch") == 1.f && lastSaid("R/input/b/touch") == 0.f && lastSaid("R/input/b/click") == 1.f, "standing down tells SteamVR what your hand's really doing");
    for (const char* n : {"R/input/a/touch", "R/input/a/click", "R/input/b/click"}) inputApi->UpdateBooleanComponent(H[n], false, 0);
    in.enabled.store(1);
    tick();

    // Standing down mid-push: the stick goes back to where your thumb is, and B's let go.
    memset(&table, 0, sizeof table);
    table.links = 1;
    link(table.link[0], 0, "/input/b", fhlive::LinkClick, 1, "/input/thumbstick", fhlive::LinkWest);
    setTable(table);
    tick();
    inputApi->UpdateBooleanComponent(H["L/input/b/click"], true, 0);
    tick();
    CHECK(lastSaid("R/input/thumbstick/x") == -1.f, "left B pushes the right stick left");
    in.enabled.store(0);
    tick();
    CHECK(lastSaid("R/input/thumbstick/x") == 0.f && lastSaid("L/input/b/click") == 1.f, "the dashboard opening lets go of the stick and gives B back");
    inputApi->UpdateBooleanComponent(H["L/input/b/click"], false, 0);
    in.enabled.store(1);
    tick();

    // A stick's ways set to do nothing (MMeNDtal, 0.6.0: Y+ and Y- set to nothing still moved). The game reads the stick as a
    // stick, so the driver holds those ways at the middle: up and down here, on the left stick, with right and left still free.
    CHECK(in.features.load() & fhlive::kFeatureHold, "the overlay can see this driver holds a stick's ways");
    memset(&table, 0, sizeof table);
    table.links = 2;
    link(table.link[0], 0, "/input/thumbstick", fhlive::LinkNorth, fhlive::kNoHand, nullptr, 0);
    link(table.link[1], 0, "/input/thumbstick", fhlive::LinkSouth, fhlive::kNoHand, nullptr, 0);
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.7f, 0);
    setTable(table);
    tick();
    CHECK(lastSaid("L/input/thumbstick/y") == 0.f, "a stick already pushed up goes back to the middle the moment it's set");
    clearHeard();
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.9f, 0);
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/x"], 0.6f, 0);
    CHECK(lastSaid("L/input/thumbstick/y") == 0.f && lastSaid("L/input/thumbstick/x") == 0.6f, "pushed up and right, the game only sees it go right");
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], -0.8f, 0);
    CHECK(lastSaid("L/input/thumbstick/y") == 0.f, "pushed down, nothing either");
    // Only north: down still works.
    table.links = 1;
    setTable(table);
    tick();
    CHECK(lastSaid("L/input/thumbstick/y") == -0.8f, "with only up held, a stick held down reaches the game again");
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.5f, 0);
    CHECK(lastSaid("L/input/thumbstick/y") == 0.f, "and up is still the middle");
    // The dashboard gets the whole stick.
    in.enabled.store(0);
    tick();
    CHECK(lastSaid("L/input/thumbstick/y") == 0.5f, "the dashboard opening gives the stick back as your thumb has it");
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.9f, 0);
    CHECK(lastSaid("L/input/thumbstick/y") == 0.9f, "and it moves freely while it's open");
    in.enabled.store(1);
    tick();
    CHECK(lastSaid("L/input/thumbstick/y") == 0.f, "shut again, up is held again");
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.f, 0);
    inputApi->UpdateScalarComponent(H["L/input/thumbstick/x"], 0.f, 0);
    memset(&table, 0, sizeof table);
    setTable(table);
    tick();

    // A combo with a stick pushed one way: hold left A and push the right stick down to press right B.
    memset(&table, 0, sizeof table);
    table.chords = 1;
    table.chord[0].count = 2;
    table.chord[0].targetHand = 1;
    snprintf(table.chord[0].target, sizeof table.chord[0].target, "/input/b");
    table.chord[0].in[0].hand = 0; table.chord[0].in[0].onTouch = 0;
    snprintf(table.chord[0].in[0].path, sizeof table.chord[0].in[0].path, "/input/a");
    table.chord[0].in[1].hand = 1; table.chord[0].in[1].onTouch = fhlive::ChordSouth;
    snprintf(table.chord[0].in[1].path, sizeof table.chord[0].in[1].path, "/input/thumbstick");
    setTable(table);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["L/input/a/click"], true, 0);
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/y"], 0.9f, 0);
    tick();
    CHECK(!said("R/input/b/click", 1.f), "pushed up isn't down");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/y"], -0.9f, 0);
    tick();
    CHECK(said("R/input/b/click", 1.f), "A held and the stick pushed down is the combo");
    inputApi->UpdateScalarComponent(H["R/input/thumbstick/y"], 0.f, 0);
    tick();
    CHECK(lastSaid("R/input/b/click") == 0.f, "and letting the stick back ends it");
    inputApi->UpdateBooleanComponent(H["L/input/a/click"], false, 0);
    tick();

    // Recording: everything goes to the overlay and nothing to the dashboard, then SteamVR's told the truth afterwards.
    memset(&none, 0, sizeof none);
    setTable(none);
    in.enabled.store(0);
    tick();
    clearHeard();
    const uint32_t cursorStart = in.evWrite.load();
    in.recordUntilMs.store(in.nowMs.load() + 1000);
    tick();
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);
    inputApi->UpdateScalarComponent(H["R/input/trigger/value"], 0.9f, 0);
    inputApi->UpdateScalarComponent(H["R/input/trigger/value"], 0.905f, 0);
    inputApi->UpdateBooleanComponent(H["R/input/system/click"], true, 0);
    inputApi->UpdateBooleanComponent(H["R/input/system/click"], false, 0);
    CHECK(!said("R/input/a/click", 1.f) && !said("R/input/trigger/value", 0.9f), "while recording, the dashboard doesn't get your presses");
    CHECK(said("R/input/system/click", 1.f), "but the Steam button still works, so you can always get out");
    const uint32_t written = in.evWrite.load() - cursorStart;
    CHECK(written == 2, "it logged the A and one trigger move, not the tiny wobble or the Steam button (%u)", written);
    const fhlive::InputEvent& first = in.events[cursorStart % fhlive::kEventRing];
    CHECK(first.seq.load() == cursorStart + 1 && first.hand == 1 && first.value == 1.f && !strcmp(first.name, "/input/a/click"), "an event says who and what");
    // Steam Link says every button again about 360 times a second, changed or not, and on my PC that flood filled the ring
    // before the overlay could read it. A change goes straight through, and a button that hasn't changed only now and then.
    {
      const uint32_t before = in.evWrite.load();
      for (int i = 0; i < 50; ++i) inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
      CHECK(in.evWrite.load() - before == 1, "fifty reports of B up go to the overlay once (%u)", in.evWrite.load() - before);
      inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
      CHECK(in.evWrite.load() - before == 2, "B going down goes straight away");
      for (int i = 0; i < 20; ++i) inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
      CHECK(in.evWrite.load() - before == 2, "and saying it's still down doesn't, at first");
      in.recordUntilMs.store(in.nowMs.load() + 1000);
      runFor(130);
      in.recordUntilMs.store(in.nowMs.load() + 1000);
      inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
      CHECK(in.evWrite.load() - before == 3, "but a tenth of a second on it does, so the overlay knows it's held (%u)", in.evWrite.load() - before);
      inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
      CHECK(in.evWrite.load() - before == 4, "and letting go goes straight away");
    }
    in.recordUntilMs.store(0);
    tick();
    CHECK(lastSaid("R/input/a/click") == 1.f && lastSaid("R/input/trigger/value") == 0.905f, "stopping tells SteamVR what your hands are doing now");
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], false, 0);
    inputApi->UpdateScalarComponent(H["R/input/trigger/value"], 0.f, 0);

    // The overlay dies mid-recording: it isn't asking any more, so buttons come back by themselves.
    in.recordUntilMs.store(in.nowMs.load() + 60);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], true, 0);
    CHECK(!said("R/input/a/click", 1.f), "held back while it's recording");
    runFor(100);
    CHECK(said("R/input/a/click", 1.f), "and back without anyone asking, if the overlay stops asking");
    inputApi->UpdateBooleanComponent(H["R/input/a/click"], false, 0);
    CHECK(lastSaid("R/input/a/click") == 0.f, "back to passing straight through");

    // A controller switched off and on again sets itself up with new handles, and what's saved still works.
    memset(&table, 0, sizeof table);
    table.macros = 1;
    {
      fhlive::WireMacro& m = table.macro[0];
      m.hand = 1;
      snprintf(m.path, sizeof m.path, "/input/b");
      m.count = 1;
      step(m.steps[0], 1, "/input/a", fhlive::StepPress, 0);
    }
    setTable(table);
    in.enabled.store(1);
    tick();
    makeBool(1004, "R", "/input/b/click");
    makeBool(1004, "R", "/input/a/click");
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], true, 0);
    CHECK(!said("R/input/b/click", 1.f), "the new button's taken over");
    runFor(15);
    CHECK(said("R/input/a/click", 1.f), "and presses the new A");
    runFor(60);
    CHECK(lastSaid("R/input/a/click") == 0.f, "a step left held at the end gets let go of");
    inputApi->UpdateBooleanComponent(H["R/input/b/click"], false, 0);
    runFor(10);

    // Controllers that aren't the hands: a tracker or the headset are left alone.
    memset(&none, 0, sizeof none);
    vr::VRInputComponentHandle_t tracker = 0;
    inputApi->CreateBooleanComponent(1009, "/input/system/click", &tracker);
    setTable(none);
    in.enabled.store(0);
    tick();
    in.recordUntilMs.store(in.nowMs.load() + 1000);
    tick();
    clearHeard();
    inputApi->UpdateBooleanComponent(tracker, true, 0);
    bool trackerThrough = false;
    for (const auto& e : heardNow()) trackerThrough = trackerThrough || e.h == tracker;
    CHECK(trackerThrough, "recording only holds back the two hands");
    in.recordUntilMs.store(0);
    tick();

    // What this adds to each button report.
    {
      using C = std::chrono::steady_clock;
      const int N = 3000000;
      const vr::VRInputComponentHandle_t h = H["R/input/thumbstick/x"];
      // Qualified, this call skips the vtable, and so the hook: that's the fake's own lock and list, to take away.
      clearHeard();
      auto t0 = C::now();
      for (int i = 0; i < N; ++i) fakeInput.FakeInput::UpdateScalarComponent(h, 0.5f, 0);
      auto t1 = C::now();
      clearHeard();
      auto t2 = C::now();
      for (int i = 0; i < N; ++i) inputApi->UpdateScalarComponent(h, 0.5f, 0);
      auto t3 = C::now();
      clearHeard();
      const double bare = std::chrono::duration<double, std::nano>(t1 - t0).count() / N, hooked = std::chrono::duration<double, std::nano>(t3 - t2).count() / N;
      printf("cost per button report: %.1f ns added (%.1f through the hook, %.1f without), with nothing recorded and no combo on that button\n", hooked - bare, hooked, bare);
      printf("at 60000 reports/s, a guess at a ceiling, that's %.4f%% of one CPU core\n", (hooked - bare) * 60000 / 1e9 * 100);
      CHECK(hooked - bare < 500, "the button hook has become expensive");
    }

#if !UTMTFTM_STICK_DRIFT
    // 16 November: no stick drift in the Steam Frame build, whose TMR sticks don't wear. The driver doesn't offer it, and
    // a stick's reports reach the game exactly as they came.
    CHECK(shm->drift.magic.load() != fhlive::kDriftMagic, "16 November: this build's driver doesn't offer stick drift");
#else
    // Stick drift (14 November): a worn left stick that rests up and to the left, 14% out. The driver fixes every report of
    // it with the numbers the overlay sends (drift.h), so the game gets the middle when it's let go and all of a full push.
    {
      fhlive::DriftChannel& dc = shm->drift;
      CHECK(dc.magic.load() == fhlive::kDriftMagic, "the overlay can see this driver fixes stick drift");
      CHECK(dc.found[0].load() == 3 && dc.found[1].load() == 3, "it found both hands' sticks, and that they feel a thumb (%u %u)", dc.found[0].load(), dc.found[1].load());
      const auto setDrift = [&](int hand, const fhlive::DriftSettings& w) {
        fhlive::seqWriteBegin(dc.seq);
        dc.want[hand] = w;
        fhlive::seqWriteEnd(dc.seq);
      };
      const auto stick = [&](const char* hand, float x, float y) {
        inputApi->UpdateScalarComponent(H[std::string(hand) + "/input/thumbstick/x"], x, 0);
        inputApi->UpdateScalarComponent(H[std::string(hand) + "/input/thumbstick/y"], y, 0);
      };
      const auto settle = [&] {  // past the 6 ms a jump out from the middle waits, and a frame of SteamVR's
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        tick();
      };
      inputApi->UpdateBooleanComponent(H["L/input/thumbstick/touch"], true, 0);
      // Off: every report goes through exactly as it came.
      clearHeard();
      stick("L", -0.08f, 0.11f);
      CHECK(lastSaid("L/input/thumbstick/x") == -0.08f && lastSaid("L/input/thumbstick/y") == 0.11f, "off, the game gets the stick exactly as it is");

      fhlive::DriftSettings w{};
      w.on = 1;
      w.cx = -0.08f;
      w.cy = 0.11f;
      w.dead = 0.08f;
      w.gate = 0.25f;
      w.learnPerSec = 0.5f;
      w.learnMax = 0.2f;
      setDrift(0, w);
      clearHeard();
      stick("L", -0.09f, 0.12f);
      CHECK(lastSaid("L/input/thumbstick/x") == 0.f && lastSaid("L/input/thumbstick/y") == 0.f, "on, resting with a thumb on it, the game gets the middle (%.3f %.3f)",
            lastSaid("L/input/thumbstick/x"), lastSaid("L/input/thumbstick/y"));
      stick("L", -0.05f, 0.08f);
      CHECK(lastSaid("L/input/thumbstick/x") == 0.f && lastSaid("L/input/thumbstick/y") == 0.f, "and wobbling about where it rests, still the middle");
      // A full push up.
      stick("L", -0.08f, 1.0f);
      settle();
      stick("L", -0.08f, 1.0f);
      CHECK(lastSaid("L/input/thumbstick/y") > 0.99f && std::fabs(lastSaid("L/input/thumbstick/x")) < 0.01f, "a full push up is all the way up (%.3f, %.3f)",
            lastSaid("L/input/thumbstick/x"), lastSaid("L/input/thumbstick/y"));
      // Half way up, measured from where it rests.
      stick("L", -0.08f, 0.11f + 0.5f);
      const float half = lastSaid("L/input/thumbstick/y");
      CHECK(half > 0.35f && half < 0.6f, "half way up reads about half (%.3f)", half);
      // A controller that only reports a change: pushed out in one go and held there. The jump waits 6 ms in case it's a spike,
      // and with no report after that, SteamVR's next frame sends it.
      stick("L", -0.08f, 0.11f);
      clearHeard();
      inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.9f, 0);
      CHECK(lastSaid("L/input/thumbstick/y") == 0.f, "a jump out from the middle waits a moment, in case it's a spike");
      settle();
      CHECK(lastSaid("L/input/thumbstick/y") > 0.8f, "and with no more reports, the next frame sends it anyway (%.3f)", lastSaid("L/input/thumbstick/y"));
      // A one-report spike, back the next report: the game never sees it.
      stick("L", -0.08f, 0.11f);
      settle();
      clearHeard();
      inputApi->UpdateScalarComponent(H["L/input/thumbstick/x"], -0.08f + 0.2f, 0);
      inputApi->UpdateScalarComponent(H["L/input/thumbstick/x"], -0.08f, 0);
      settle();
      bool spiked = false;
      for (const auto& e : heardNow()) spiked = spiked || ((e.h == H["L/input/thumbstick/x"] || e.h == H["L/input/thumbstick/y"]) && e.v != 0.f);
      CHECK(!spiked, "a spike from a worn track that's gone the next report never reaches the game");
      CHECK(dc.spikes[0].load() >= 1, "and it's counted (%u)", dc.spikes[0].load());
      // Shakedown 2026-11-20: my real flicks. Pushed all the way down, a report lands up in the middle, x and y as two calls
      // (Virtual Desktop), and the next is straight back. The second call shows it; the first, a little x, has already gone
      // out by then, and is taken back too. One that stays goes through by itself a moment later.
      {
        CHECK(dc.flickMagic.load() == fhlive::kFlickMagic, "Shakedown 2026-11-20: the overlay can see this driver holds flicks back");
        fhlive::FlickSettings fset{};
        fset.on = 1;
        fset.big = 0.45f;
        fset.out = 0.5f;
        fset.most = 4;
        fset.stay = 0.1f;
        fset.back = 0.4f;
        fhlive::seqWriteBegin(dc.seq);
        dc.flick[0] = fset;
        fhlive::seqWriteEnd(dc.seq);
        const float edgeY = 0.11f - 0.95f;
        stick("L", -0.08f, 0.11f);
        settle();
        for (int i = 1; i <= 5; ++i) { stick("L", -0.08f, 0.11f - 0.19f * i); std::this_thread::sleep_for(std::chrono::milliseconds(12)); }
        settle();
        stick("L", -0.08f, edgeY);
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        stick("L", -0.08f, edgeY);
        const float beforeX = lastSaid("L/input/thumbstick/x"), beforeY = lastSaid("L/input/thumbstick/y");
        const uint32_t heldBefore = dc.flicksHeld[0].load();
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        clearHeard();
        inputApi->UpdateScalarComponent(H["L/input/thumbstick/x"], -0.08f + 0.15f, 0);  // the flick: a little right first,
        inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.11f + 0.45f, 0);   // then up in the middle
        const float heldX = lastSaid("L/input/thumbstick/x"), heldY = lastSaid("L/input/thumbstick/y");
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        inputApi->UpdateScalarComponent(H["L/input/thumbstick/x"], -0.08f, 0);         // and straight back
        inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], edgeY, 0);
        settle();
        bool leakedY = false;
        for (const auto& e : heardNow()) leakedY = leakedY || (e.h == H["L/input/thumbstick/y"] && std::fabs(e.v - beforeY) > 0.01f);
        CHECK(beforeY < -0.8f && !leakedY, "Shakedown 2026-11-20: a flick from a full push down up into the middle never reaches the game (%.3f held)", beforeY);
        CHECK(std::fabs(heldX - beforeX) < 0.01f && std::fabs(heldY - beforeY) < 0.01f,
              "and the little x that went first is taken back the moment the y shows it's a flick (x %.3f, was %.3f)", heldX, beforeX);
        CHECK(dc.flicksHeld[0].load() > heldBefore, "and it's counted (%u)", dc.flicksHeld[0].load());
        // A real move from there, right across, that stays: held at most four reports, then RunFrame sends it with no more reports.
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
        clearHeard();
        inputApi->UpdateScalarComponent(H["L/input/thumbstick/x"], -0.08f + 0.6f, 0);
        inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.11f, 0);
        const float atOnce = lastSaid("L/input/thumbstick/x");
        std::this_thread::sleep_for(std::chrono::milliseconds(90));
        tick();
        const float later = lastSaid("L/input/thumbstick/x");
        CHECK(std::fabs(atOnce - beforeX) < 0.01f && later > beforeX + 0.3f, "a jump from there that stays goes through by itself (%.3f, then %.3f)", atOnce, later);
        stick("L", -0.08f, 0.11f);
        settle();
      }
      // Only y reports, x stays still: x's answer changes with y's, and goes again by itself. Pushed right a little, then up.
      stick("L", -0.08f + 0.3f, 0.11f);
      settle();
      stick("L", -0.08f + 0.3f, 0.11f);
      const float xBefore = lastSaid("L/input/thumbstick/x");
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.11f + 0.6f, 0);
      settle();
      inputApi->UpdateScalarComponent(H["L/input/thumbstick/y"], 0.11f + 0.6f, 0);
      const float xAfter = lastSaid("L/input/thumbstick/x");
      CHECK(xBefore > 0.1f && xAfter > xBefore + 0.01f, "x is sent again when y's push changes its answer, without x reporting (%.3f then %.3f)", xBefore, xAfter);
      // Thumb off: near where it rests is the middle, even past the dead zone (the gate), and the middle slowly follows it.
      inputApi->UpdateBooleanComponent(H["L/input/thumbstick/touch"], false, 0);
      clearHeard();
      for (int i = 0; i < 100; ++i) {
        stick("L", -0.08f - 0.1f, 0.11f + 0.08f);  // it's wandered 13% further out
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(lastSaid("L/input/thumbstick/x") == 0.f && lastSaid("L/input/thumbstick/y") == 0.f, "thumb off, it's wandered past the dead zone and the game still gets the middle");
      float learned[2];
      memcpy(learned, (const void*)dc.learned[0], sizeof learned);
      CHECK(learned[0] < -0.1f && learned[1] > 0.13f, "and the middle's following it there (%.3f %.3f)", learned[0], learned[1]);
      inputApi->UpdateBooleanComponent(H["L/input/thumbstick/touch"], true, 0);
      // The other hand, the other controls: untouched.
      clearHeard();
      stick("R", 0.0123f, -0.0456f);
      inputApi->UpdateScalarComponent(H["L/input/trigger/value"], 0.37f, 0);
      inputApi->UpdateBooleanComponent(H["L/input/a/click"], true, 0);
      CHECK(lastSaid("R/input/thumbstick/x") == 0.0123f && lastSaid("R/input/thumbstick/y") == -0.0456f, "the right stick, with no fix of its own, is untouched");
      CHECK(lastSaid("L/input/trigger/value") == 0.37f && lastSaid("L/input/a/click") == 1.f, "and the left trigger and A are untouched");
      inputApi->UpdateBooleanComponent(H["L/input/a/click"], false, 0);
      inputApi->UpdateScalarComponent(H["L/input/trigger/value"], 0.f, 0);
      CHECK(dc.fixed[0].load() > 0 && dc.fixed[1].load() == 0, "it counts the reports it changed, on the left only");
      // While the page is open, the overlay gets every report, as said and as sent.
      dc.measure.store(1);
      const uint32_t w0 = dc.write[0].load();
      stick("L", -0.08f, 0.11f + 0.5f);
      const uint32_t w1 = dc.write[0].load();
      CHECK(w1 - w0 == 2, "two reports, two samples for the page (%u)", w1 - w0);
      settle();
      stick("L", -0.08f, 0.11f + 0.5f);
      const uint32_t w2 = dc.write[0].load();
      const fhlive::DriftSample& sm = dc.ring[0][(w2 - 1) % fhlive::kDriftRing];
      CHECK(sm.seq.load() == w2 && sm.x == -0.08f && std::fabs(sm.y - 0.61f) < 1e-6f && sm.oy > 0.3f && sm.touch == 1, "a sample says what the stick said, what the game got, and the thumb");
      dc.measure.store(0);
      // What it costs, fixing every report.
      {
        using C = std::chrono::steady_clock;
        const int N = 2000000;
        const vr::VRInputComponentHandle_t h = H["L/input/thumbstick/x"];
        clearHeard();
        auto t0 = C::now();
        for (int i = 0; i < N; ++i) fakeInput.FakeInput::UpdateScalarComponent(h, 0.5f, 0);
        auto t1 = C::now();
        clearHeard();
        auto t2 = C::now();
        for (int i = 0; i < N; ++i) inputApi->UpdateScalarComponent(h, (i & 1) ? 0.5f : 0.52f, 0);
        auto t3 = C::now();
        clearHeard();
        const double bare = std::chrono::duration<double, std::nano>(t1 - t0).count() / N, hooked = std::chrono::duration<double, std::nano>(t3 - t2).count() / N;
        printf("stick drift on, holding flicks back: %.1f ns added to each stick report\n", hooked - bare);
        CHECK(hooked - bare < 500, "fixing drift has become expensive");
      }
      // Off again: exactly as it comes.
      fhlive::seqWriteBegin(dc.seq);
      dc.flick[0] = fhlive::FlickSettings{};
      fhlive::seqWriteEnd(dc.seq);
      setDrift(0, fhlive::DriftSettings{});
      clearHeard();
      stick("L", -0.0811f, 0.1122f);
      CHECK(lastSaid("L/input/thumbstick/x") == -0.0811f && lastSaid("L/input/thumbstick/y") == 0.1122f, "switched off, the stick is untouched again");
      stick("L", 0.f, 0.f);
      inputApi->UpdateBooleanComponent(H["L/input/thumbstick/touch"], false, 0);
    }
#endif
    {
      std::lock_guard<std::mutex> lock(fakeInput.m);
      fakeInput.heard.clear();
      fakeInput.heard.shrink_to_fit();
    }
    in.enabled.store(0);
    tick();
  }

  // M. Shutting down leaves SteamVR as it found it.
  provider->Cleanup();
  CHECK(vtable[1] == originalSlot, "the hook must come out on Cleanup");
  CHECK(vtable[0] == originalAddedSlot && headsetVt[3] == originalGetComponent && frames9Vt[4] == originalSubmit9 && frames8Vt[4] == originalSubmit8,
        "and the headset watching too: SteamVR's and the headset drivers' calls are their own again");
  CHECK(shm->decaf.magic.load() == 0, "and the overlay can see smoothing has gone with it");
  CHECK(shm->drift.magic.load() == 0 && shm->drift.flickMagic.load() == 0, "and stick drift fixing");
  for (int i = 0; i < 4; ++i) CHECK(inputVtable[i] == originalInputSlots[i], "button call %d must come out on Cleanup", i);
  p = randPose();
  api->TrackedDevicePoseUpdated(3, p, sizeof p);
  CHECK(!memcmp(host.last, &p, sizeof p), "after Cleanup poses are untouched");

  printf("%s: %d checks, %d failures\n", fails ? "FAILED" : "PASSED", checks, fails);
  fs::remove_all(home, ec);
  return fails ? 1 : 0;
}
