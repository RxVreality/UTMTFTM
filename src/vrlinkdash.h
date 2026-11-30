// Steam Link's shared dashboard, as a PC sees it: is the Steam Frame's dashboard open?
//
// A Steam Frame streaming to a PC keeps one dashboard, on the Frame. The PC draws its own panels (Steam, UTMTFTM, the rest)
// where the Frame tells it to, measured in the Frame's room: SteamVR's dashboard puts them in a "remote-transform". With
// lying down turning the PC's world, that place is a whole turn away, and the panels came out above my head, upside
// down (lie-test3, 29 November). Nothing outside SteamVR's compositor can move them, so while the Frame's dashboard is
// open the driver stops turning (driver_main.cpp, tickRemoteDash), and they land where the Frame meant.
//
// The Frame tells the PC how its dashboard is as a path property, "/vrgamepadui/steamvr/unified_dashboard_state_remote":
// base64 of a VRLink_UnifiedDashboard_State message. From SteamVR 2.18.4's dashboard
// (resources/webinterface/dashboard/chunk~8012d0c89.js): field 2 dashboard_visible_DEPRECATED (bool), field 7
// dashboard_visibility_state (enum: 0 shut, 1 open, 2 dimmed behind a docked panel). The dashboard reads 7 when it's there,
// else 2. Proto3 leaves out anything that's 0, so a shut dashboard is often an empty message.
//
// Pure, no VR calls: tested in tests/test_liedown.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace fh {
namespace vrlinkdash {

constexpr const char* kStatePath = "/vrgamepadui/steamvr/unified_dashboard_state_remote";

// Standard base64, padding optional, spaces and line breaks skipped. False on anything else.
inline bool base64(const char* s, size_t n, std::string& out) {
  out.clear();
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < n; ++i) {
    const char c = s[i];
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+' || c == '-') v = 62;
    else if (c == '/' || c == '_') v = 63;
    else if (c == '=') break;
    else if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
    else return false;
    acc = (acc << 6) | uint32_t(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(char((acc >> bits) & 0xff));
    }
  }
  return true;
}

inline bool varint(const std::string& b, size_t& i, uint64_t& v) {
  v = 0;
  for (int shift = 0; shift < 64; shift += 7) {
    if (i >= b.size()) return false;
    const uint8_t c = uint8_t(b[i++]);
    v |= uint64_t(c & 0x7f) << shift;
    if (!(c & 0x80)) return true;
  }
  return false;
}

// The dashboard's state from the message's bytes: 0 shut, 1 open, 2 dimmed, or -1 when the bytes aren't a message.
inline int visibility(const std::string& proto) {
  bool have7 = false, visible2 = false;
  uint64_t state7 = 0;
  size_t i = 0;
  while (i < proto.size()) {
    uint64_t key = 0, v = 0;
    if (!varint(proto, i, key)) return -1;
    const uint64_t field = key >> 3;
    switch (key & 7) {
      case 0:
        if (!varint(proto, i, v)) return -1;
        if (field == 7) { have7 = true; state7 = v; }
        if (field == 2) visible2 = v != 0;
        break;
      case 1: if (proto.size() - i < 8) return -1; i += 8; break;
      case 2:
        if (!varint(proto, i, v) || v > proto.size() - i) return -1;
        i += size_t(v);
        break;
      case 5: if (proto.size() - i < 4) return -1; i += 4; break;
      default: return -1;
    }
  }
  if (have7) return state7 > 1000 ? -1 : int(state7);
  return visible2 ? 1 : 0;
}

// The path property's text, as read: open (or dimmed, which still shows the panel) means the PC's panels are showing.
inline bool open(const char* text, size_t n) {
  std::string bytes;
  if (!base64(text, n, bytes)) return false;
  return visibility(bytes) > 0;
}

}  // namespace vrlinkdash
}  // namespace fh
