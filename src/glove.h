// The hand UTMTFTM draws: SteamVR's own skinned glove, curled by SteamVR's own open-to-closed animation
// and seated in the OpenXR grip frame, which is defined the same way on every controller. Everything is read
// at run time from the user's SteamVR install, so none of Valve's data ships with this project.
// The Steam Frame's SteamVR has the skeleton and animation but no glove, so there the same pose gets the skin in handskin.h.
// While those files can't be read, or what's in them isn't the shape of a hand (handcheck.h), no hand is drawn at all, and
// it keeps looking. There's no stand-in hand on purpose: one drawn on a machine without SteamVR ended up in pictures.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "ghost3d.h"

namespace fh {

enum Finger { kThumb = 0, kIndex, kMiddle, kRing, kPinky, kFingerCount };
struct Curl { float f[kFingerCount]; };  // 0 open .. 1 closed; negative: the glove's bind pose

// How far each finger closes around the Steam Frame controller before it would push into it.
extern const Curl kGripCurl;

// The right glove posed with `c`, in skeleton space. vertexFinger (optional) gets, per vertex, the finger
// it mostly belongs to, or kFingerCount for the palm. false if SteamVR's files aren't readable.
// With a skeleton but no glove in this SteamVR, it fills in the joints and leaves the mesh empty.
bool posedRightGlove(const std::string& steamvrDir, const Curl& c, Mesh& out, V3 joints[31],
                     std::vector<uint8_t>* vertexFinger = nullptr);

// Right hand -> left hand, across the skeleton's X axis.
void mirrorHand(Mesh& m, V3 joints[31]);

// Where the hand skeleton sits in the OpenXR grip frame. For the left hand this applies after mirrorHand.
bool handInGrip(const std::string& steamvrDir, bool left, M& handInGrip);

// The hand to draw, in the OpenXR grip frame. The mesh is empty while there's no hand to draw; the bones are always there.
const Mesh& gripHandMesh(bool left);
const V3* gripHandSkeleton(bool left);  // 31 joints
std::string gripHandFrom();  // where the hands came from, or why there are none, for the log

// Looks for the hands again every few seconds until they're there. The number changes when they turn up, so whatever has
// drawn a page knows to draw it again.
int gripHandRev();

// The same hand, built afresh from this SteamVR folder. Returns where it came from, or "" and why there isn't one.
std::string gripHandFromFiles(const std::string& steamvrDir, bool left, Mesh& mesh, V3 joints[31], std::string* why = nullptr);

}  // namespace fh
