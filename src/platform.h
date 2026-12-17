// Everything specific to one operating system that the overlay needs, kept out of main.cpp and ui.cpp so those
// stay the same on both (and free of <windows.h>, whose `near` and `far` macros collide with ordinary names there).
// platform_windows.cpp and platform_linux.cpp each implement this. All paths are UTF-8 with forward slashes.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "live.h"

namespace fh {
namespace platform {

std::string dataDir();       // %LOCALAPPDATA%/UTMTFTM, ~/.local/share/UTMTFTM
std::string exeDir();        // folder holding this program
std::string steamDir();      // Steam's install folder
std::string steamvrDir();    // SteamVR's install folder
std::string documentsDir();  // where SteamVR keeps its "steamvr" folder of per-user bindings
std::vector<std::string> configDirs();  // SteamVR's config folders, the ones in openvrpaths.vrpath, then Steam's own

void sleepMs(int ms);        // accurate to about a millisecond below 50 ms, without changing the system timer
uint32_t currentPid();
// Restart (main.cpp): starts another copy of this program, on its own, with these arguments. False if it couldn't.
bool startCopy(const std::string& program, const std::vector<std::string>& args);
// Waits for that process to be gone. True if it is, false if it's still there when the time's up.
bool waitGone(uint32_t pid, int ms);
// Restart or Close asked for from outside, the way a tap on the buttons would, so both can be tried with nobody wearing a headset.
// On the Frame that's SIGUSR1 and SIGTERM (main.cpp). Windows has no signals from outside, so there it's two named events,
// Local\UTMTFTM.restart.<process id> and Local\UTMTFTM.close.<process id>, made by listenOutside() (tests/real_steamvr/
// real_close_check.cpp sets them). outsideAsk() says which was set since it last looked. On Linux both do nothing.
enum class OutsideAsk { None, Restart, Close };
void listenOutside();
OutsideAsk outsideAsk();
double cpuSeconds();          // processor time this program has used so far, user and kernel, in seconds
double threadCpuSeconds();    // the same for the calling thread only
// The whole PC's processors since it started, in seconds summed over every processor: busy and in all. Take two and
// subtract to get how busy the PC was in between.
bool systemCpu(double* busy, double* total);
uint64_t pageFaults();        // page faults this program has taken so far
// Asks for the processor to come to this program promptly even with a game in front taking most of it: a notch above
// normal priority, and no power throttling. Says what it got, for the log. Windows only; the Frame never needed it.
std::string raisePriority();

// Plays a WAV held in memory without waiting for it: the dashboard's click sounds (uisound.h). The memory has to stay where it
// is, because Windows plays from it after this returns. The audio library is loaded on the first call, so nothing audio exists
// before a first click. Does nothing on the Frame yet.
void playWav(const void* wav);

// "exe.<name>" for that process ("" if it can't be read): the key for games with no Steam app id.
// On Linux a process Steam started says its app id even when SteamVR doesn't know it, giving "steam.app.<id>".
std::string processExeKey(uint32_t pid);

#ifndef _WIN32
// The working part of processExeKey, on the raw contents of /proc/<pid>/environ and /proc/<pid>/cmdline.
std::string exeKeyFrom(const std::string& environ, const std::string& cmdline);
#endif

// A path as SteamVR wants it in a binding setting. It has to come out as file:///C:/... or file:///home/...
inline std::string fileUrl(const std::string& path) { return "file:///" + (!path.empty() && path[0] == '/' ? path.substr(1) : path); }

// live.shm mapped read/write, created if missing. nullptr on failure.
fhlive::Shared* mapLive();

// Add or remove the driver add-on with SteamVR's own vrpathreg tool. SteamVR loads it on its next start.
bool setDriverRegistered(bool on, const std::string& driverDir);

// Whether Virtual Desktop's server is running here, which is the one that can turn a colour into the real room. Always false on a Frame.

}  // namespace platform
}  // namespace fh
