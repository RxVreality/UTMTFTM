// Close and Restart against the real SteamVR on Windows, with its null headset, so nobody has to wear one. SteamVR starts the
// real UTMTFTM from dist\ the way it always does (a dashboard tab from its manifest), then this asks for Restart twice and
// Close once, the way a tap on the buttons does (platform.h, listenOutside), and checks what really happened: the old copy
// ended, a new one came up on its own and put its tab back, only ever one copy, and after Close nothing comes back. It also
// reads whether SteamVR took the flags for its own close button under the tab. It can't press that button: that takes someone
// in the headset. See run.ps1 -Check real_close_check. Usage: real_close_check <file for the results>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>

#include <openvr.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

static int fails = 0, checks = 0;
static void check(bool ok, const std::string& what) {
  ++checks;
  printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  fflush(stdout);
  if (!ok) ++fails;
}
static void note(const std::string& what) {
  printf("     %s\n", what.c_str());
  fflush(stdout);
}
// Waiting the way an overlay does, reading SteamVR's events.
static void wait(int ms) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    vr::VREvent_t ev;
    if (vr::VRSystem()) while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev)) {}
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

static std::wstring g_program;  // dist\utmtftm.exe, the copy under test
static std::wstring lower(std::wstring s) {
  for (wchar_t& c : s) c = wchar_t(towlower(c));
  return s;
}
// Every running utmtftm.exe that is this build's (dist\), not an installed one.
static std::vector<DWORD> copies() {
  std::vector<DWORD> out;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return out;
  PROCESSENTRY32W e{};
  e.dwSize = sizeof e;
  for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e)) {
    if (_wcsicmp(e.szExeFile, L"utmtftm.exe") != 0) continue;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
    if (!p) continue;
    wchar_t path[MAX_PATH * 2];
    DWORD n = DWORD(std::size(path));
    if (QueryFullProcessImageNameW(p, 0, path, &n) && lower(path) == lower(g_program)) {
      DWORD code = 0;
      if (GetExitCodeProcess(p, &code) && code == STILL_ACTIVE) out.push_back(e.th32ProcessID);
    }
    CloseHandle(p);
  }
  CloseHandle(snap);
  return out;
}
static bool gone(DWORD pid, int ms) {
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!h) return true;
  const bool g = WaitForSingleObject(h, DWORD(ms)) == WAIT_OBJECT_0;
  CloseHandle(h);
  return g;
}
// What a tap on Restart or Close does, through the copy's own named event.
static bool ask(const wchar_t* what, DWORD pid) {
  const std::wstring name = std::wstring(L"Local\\UTMTFTM.") + what + L"." + std::to_wstring(pid);
  HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str());
  if (!h) return false;
  const bool ok = SetEvent(h) != 0;
  CloseHandle(h);
  return ok;
}

static const char* kKey = "utmtftm.pc.dashboard";
static vr::VROverlayHandle_t tab() {
  vr::VROverlayHandle_t h = 0;
  return vr::VROverlay()->FindOverlay(kKey, &h) == vr::VROverlayError_None ? h : 0;
}
// SteamVR 2.1.0's openvr.h: VROverlayFlags_EnableControlBar (23) and VROverlayFlags_EnableControlBarClose (25).
static bool closeButton(vr::VROverlayHandle_t h, std::string* said) {
  bool bar = false, close = false;
  const auto e1 = vr::VROverlay()->GetOverlayFlag(h, vr::VROverlayFlags(1 << 23), &bar);
  const auto e2 = vr::VROverlay()->GetOverlayFlag(h, vr::VROverlayFlags(1 << 25), &close);
  if (said) *said = std::string("control bar ") + (bar ? "on" : "off") + " (" + vr::VROverlay()->GetOverlayErrorNameFromEnum(e1) + "), close " +
                    (close ? "on" : "off") + " (" + vr::VROverlay()->GetOverlayErrorNameFromEnum(e2) + ")";
  return bar && close;
}

static std::string g_log;  // utmtftm.log, in the test's own LOCALAPPDATA
static std::string logText() {
  std::ifstream f(g_log, std::ios::binary);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}
static bool logHas(const std::string& what) { return logText().find(what) != std::string::npos; }
static void logLines(const std::string& with) {
  std::istringstream in(logText());
  for (std::string line; std::getline(in, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();  // the log is written in text mode: \r\n
    if (line.find(with) != std::string::npos) note("log: " + line);
  }
}

// Waits for exactly one copy that isn't `old`, with its tab up. 0 if none came.
static DWORD waitNew(DWORD old, int ms) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    const auto now = copies();
    if (now.size() == 1 && now[0] != old && tab()) return now[0];
    wait(100);
  }
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 1) freopen(argv[1], "w", stdout);
  wchar_t me[MAX_PATH * 2];
  GetModuleFileNameW(nullptr, me, DWORD(std::size(me)));
  std::wstring dist = me;
  dist = dist.substr(0, dist.find_last_of(L'\\'));  // dist\real_steamvr
  dist = dist.substr(0, dist.find_last_of(L'\\'));  // dist
  g_program = dist + L"\\utmtftm.exe";
  char local[MAX_PATH];
  GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH);
  g_log = std::string(local) + "\\UTMTFTM\\utmtftm.log";

  // A program with a console of its own would open a black window each time Restart starts a new copy.
  {
    std::ifstream f(g_program, std::ios::binary);
    std::string head(4096, '\0');
    f.read(head.data(), head.size());
    const uint32_t pe = *reinterpret_cast<const uint32_t*>(head.data() + 0x3c);
    const uint16_t subsystem = pe + 0x5c + 2 <= head.size() ? *reinterpret_cast<const uint16_t*>(head.data() + pe + 0x5c) : 0;
    check(subsystem == IMAGE_SUBSYSTEM_WINDOWS_GUI, "utmtftm.exe is a windowless program, so a restarted copy opens no black window");
  }
  check(copies().empty(), "no copy of this build running before the test");

  vr::EVRInitError e = vr::VRInitError_None;
  for (int i = 0; i < 30; ++i) {
    vr::VR_Init(&e, vr::VRApplication_Overlay);
    if (e == vr::VRInitError_None) break;
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }
  check(e == vr::VRInitError_None, std::string("connected to SteamVR: ") + vr::VR_GetVRInitErrorAsEnglishDescription(e));
  if (e) { printf("FAILED: %d checks, %d failures\n", checks, fails); return 1; }

  // SteamVR starts it, as it does on a real PC.
  char manifest[MAX_PATH * 2];
  WideCharToMultiByte(CP_UTF8, 0, (dist + L"\\utmtftm.vrmanifest").c_str(), -1, manifest, sizeof manifest, nullptr, nullptr);
  const auto am = vr::VRApplications()->AddApplicationManifest(manifest, true);
  check(am == vr::VRApplicationError_None, std::string("SteamVR took UTMTFTM's manifest: ") + vr::VRApplications()->GetApplicationsErrorNameFromEnum(am));
  wait(500);
  const auto launched = vr::VRApplications()->LaunchDashboardOverlay("utmtftm.overlay");
  check(launched == vr::VRApplicationError_None,
        std::string("SteamVR started UTMTFTM as a dashboard tab: ") + vr::VRApplications()->GetApplicationsErrorNameFromEnum(launched));
  DWORD pid = waitNew(0, 30000);
  check(pid != 0, "UTMTFTM is running with its tab up");
  if (!pid) {
    logLines("");
    vr::VR_Shutdown();
    printf("FAILED: %d checks, %d failures\n", checks, fails);
    return 1;
  }
  note("UTMTFTM is process " + std::to_string(pid) + "; SteamVR has it as " +
       std::to_string(vr::VRApplications()->GetApplicationProcessId("utmtftm.overlay")));
  wait(1500);
  std::string said;
  bool barOn = closeButton(tab(), &said);  // first: what it says goes into the line below
  check(barOn, "SteamVR's own close button is on the tab: " + said);
  logLines("SteamVR's close button");

  // Restart, twice: a second restart starts from a copy that was itself restarted.
  for (int round = 1; round <= 2; ++round) {
    const std::string r = "restart " + std::to_string(round) + ": ";
    const DWORD old = pid;
    check(ask(L"restart", old), r + "asked the running copy to restart");
    check(gone(old, 15000), r + "the old copy ended");
    const auto t0 = std::chrono::steady_clock::now();
    pid = waitNew(old, 30000);
    check(pid != 0, r + "a new copy started by itself and put its tab back");
    if (!pid) break;
    note(r + "back after " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()) +
         " ms, process " + std::to_string(pid));
    wait(2500);  // anything that would start a second copy or close this one has had time to
    check(copies().size() == 1, r + "only one copy running (" + std::to_string(copies().size()) + ")");
    barOn = closeButton(tab(), &said);
    check(barOn, r + "SteamVR's close button is on the new tab: " + said);
    note(r + "SteamVR's menu " + (vr::VROverlay()->IsDashboardVisible() ? "is open" : "is shut") + ", UTMTFTM's tab " +
         (vr::VROverlay()->IsActiveDashboardOverlay(tab()) ? "is the one in front" : "isn't in front"));
  }
  check(logHas("restart: started the new copy") && !logHas("COULDN'T START"), "the log says each new copy was started");
  check(logHas("was gone after") && !logHas("was STILL THERE"), "each new copy waited for the old one to end");
  logLines("restart");

  // Close: it ends, and nothing brings it back.
  if (pid) {
    check(ask(L"close", pid), "asked the running copy to close");
    check(gone(pid, 15000), "close: it ended");
    wait(6000);
    check(copies().empty(), "close: no copy came back");
    check(tab() == 0, "close: the tab is gone from SteamVR");
    check(logHas("closed: asked to from outside"), "the log says why it closed");
  }

  vr::VR_Shutdown();
  printf("%s: %d checks, %d failures\n", fails ? "FAILED" : "PASSED", checks, fails);
  return fails ? 1 : 0;
}
