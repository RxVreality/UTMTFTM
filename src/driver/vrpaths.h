// SteamVR's paths interface for drivers, IVRPaths_001: path properties like "/vrgamepadui/steamvr/version_info". Not in
// Valve's public headers. Read from SteamVR 2.18.4's vrserver.exe (29 November): class CVRPaths_001 has four methods, in
// this order. The second turns each 48-byte PathWrite_t into the 56 bytes the newer one uses, which is how the write
// struct's size is known. The read struct is the same as SteamVR's PropertyRead_t, keyed by a path instead of a property,
// and SteamVR's own version_info reads through it (tests/real_steamvr/real_lie_check.cpp proves the layout on the real thing).
// The global tree, where the dashboard and Steam Link keep theirs, is root 0x600000000: SteamVR's own dashboard
// (vrwebhelper.exe, its VRPathProperties.Get...PathProperty) passes exactly that, and reads the tag at byte 20 and the error
// at byte 28 of each PathRead, as below. Root 0 is refused as an invalid device.
#pragma once
#include <openvr_driver.h>

#include <cstdint>

namespace fhpaths {

using PathHandle = uint64_t;
constexpr const char* kVersion = "IVRPaths_001";
constexpr vr::PropertyContainerHandle_t kGlobalRoot = 0x600000000ull;

struct PathRead {
  PathHandle path;
  void* buffer;
  uint32_t bufferSize;
  vr::PropertyTypeTag_t tag;
  uint32_t requiredSize;
  vr::ETrackedPropertyError error;
  const char* name;  // or this instead of path
};
static_assert(sizeof(PathRead) == 40, "SteamVR's PathRead_t");

struct PathWrite {
  PathHandle path;
  vr::EPropertyWriteType writeType;
  vr::ETrackedPropertyError setError;
  void* buffer;
  uint32_t bufferSize;
  vr::PropertyTypeTag_t tag;
  vr::ETrackedPropertyError error;
  const char* name;
};
static_assert(sizeof(PathWrite) == 48, "SteamVR's PathWrite_t: CVRPaths_001::WritePathBatch copies 48 bytes a write");

class IPaths {
 public:
  virtual vr::ETrackedPropertyError ReadPathBatch(vr::PropertyContainerHandle_t root, PathRead* batch, uint32_t count) = 0;
  virtual vr::ETrackedPropertyError WritePathBatch(vr::PropertyContainerHandle_t root, PathWrite* batch, uint32_t count) = 0;
  virtual vr::ETrackedPropertyError StringToHandle(PathHandle* handle, const char* path) = 0;
  virtual vr::ETrackedPropertyError HandleToString(PathHandle handle, char* buffer, uint32_t size, uint32_t* used) = 0;
};

// A string property's text, or false. `size` takes the terminating 0 too.
inline bool readString(IPaths* p, PathHandle h, char* buffer, uint32_t size, uint32_t* got = nullptr) {
  if (!p || !h || size == 0) return false;
  PathRead r{};
  r.path = h;
  r.buffer = buffer;
  r.bufferSize = size;
  p->ReadPathBatch(kGlobalRoot, &r, 1);
  if (got) *got = r.requiredSize;
  if (r.error != vr::TrackedProp_Success || r.tag != vr::k_unStringPropertyTag || r.requiredSize == 0 || r.requiredSize > size) return false;
  buffer[r.requiredSize - 1] = 0;
  return true;
}

inline bool writeString(IPaths* p, PathHandle h, const char* text, uint32_t length) {
  if (!p || !h) return false;
  PathWrite w{};
  w.path = h;
  w.writeType = vr::PropertyWrite_Set;
  w.buffer = const_cast<char*>(text);
  w.bufferSize = length + 1;
  w.tag = vr::k_unStringPropertyTag;
  // SteamVR leaves the two error fields as they were when a write works (seen on the real one, 29 November), so they start
  // at Success, and the batch's own result says whether it was taken at all.
  const vr::ETrackedPropertyError e = p->WritePathBatch(kGlobalRoot, &w, 1);
  return e == vr::TrackedProp_Success && w.error == vr::TrackedProp_Success && w.setError == vr::TrackedProp_Success;
}

}  // namespace fhpaths
