#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <psapi.h>
#include <winhttp.h>

#include <json/json.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "platform.h"
#include "update.h"

namespace fs = std::filesystem;

namespace fh {
namespace platform {

static std::string utf8(const wchar_t* w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return "";
  std::string s(size_t(n - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}
static std::wstring wide(const std::string& s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n <= 1) return L"";
  std::wstring w(size_t(n - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
  return w;
}
static std::string slashes(std::string p) {
  std::replace(p.begin(), p.end(), '\\', '/');
  while (!p.empty() && p.back() == '/') p.pop_back();
  return p;
}

static std::string localAppData() {
  wchar_t b[MAX_PATH];
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", b, MAX_PATH);
  return n && n < MAX_PATH ? slashes(utf8(b)) : ".";
}

std::string dataDir() { return localAppData() + "/UTMTFTM"; }

std::string exeDir() {
  wchar_t b[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, b, MAX_PATH);
  std::string s = slashes(utf8(b));
  size_t at = s.rfind('/');
  return at == std::string::npos ? "." : s.substr(0, at);
}

std::string steamDir() {
  wchar_t b[MAX_PATH] = {0};
  DWORD size = sizeof b;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, b, &size) == ERROR_SUCCESS)
    return slashes(utf8(b));
  return "C:/Program Files (x86)/Steam";
}

std::string steamvrDir() {
  std::ifstream in(wide(localAppData() + "/openvr/openvrpaths.vrpath"));
  Json::Value v;
  Json::CharReaderBuilder b;
  std::string errs;
  if (in && Json::parseFromStream(b, in, &v, &errs))
    for (const auto& r : v["runtime"]) {
      std::string p = slashes(r.asString());
      std::error_code ec;
      if (fs::exists(wide(p), ec)) return p;
    }
  return steamDir() + "/steamapps/common/SteamVR";
}

std::vector<std::string> configDirs() {
  std::vector<std::string> out;
  std::ifstream in(wide(localAppData() + "/openvr/openvrpaths.vrpath"));
  Json::Value v;
  Json::CharReaderBuilder b;
  std::string errs;
  if (in && Json::parseFromStream(b, in, &v, &errs))
    for (const auto& c : v["config"]) out.push_back(slashes(c.asString()));
  const std::string steam = steamDir() + "/config";
  if (std::find(out.begin(), out.end(), steam) == out.end()) out.push_back(steam);
  return out;
}

std::string documentsDir() {
  PWSTR p = nullptr;
  std::string out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &p))) out = slashes(utf8(p));
  CoTaskMemFree(p);
  return out;
}

void sleepMs(int ms) {
  if (ms >= 50) { Sleep(ms); return; }
  static HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!t) { Sleep(ms); return; }
  LARGE_INTEGER due;
  due.QuadPart = -10000LL * ms;
  if (SetWaitableTimer(t, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(t, INFINITE);
  else Sleep(ms);
}

uint32_t currentPid() { return GetCurrentProcessId(); }

std::string processExeKey(uint32_t pid) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return "";
  wchar_t path[MAX_PATH] = {0};
  DWORD n = MAX_PATH;
  BOOL ok = QueryFullProcessImageNameW(h, 0, path, &n);
  CloseHandle(h);
  if (!ok) return "";
  std::wstring name = fs::path(path).stem().wstring();
  CharLowerW(name.data());
  return "exe." + utf8(name.c_str());
}

fhlive::Shared* mapLive() {
  static fhlive::Shared* m = nullptr;
  if (m) return m;
  std::error_code ec;
  fs::create_directories(wide(dataDir()), ec);
  HANDLE f = CreateFileW(wide(dataDir() + "/live.shm").c_str(), GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return nullptr;
  HANDLE map = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, sizeof(fhlive::Shared), nullptr);
  CloseHandle(f);
  if (!map) return nullptr;
  void* v = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(fhlive::Shared));
  CloseHandle(map);
  return m = static_cast<fhlive::Shared*>(v);
}

static double fileSecs(const FILETIME& f) { return double((uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1e7; }

double threadCpuSeconds() {
  FILETIME created, exited, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0;
  return fileSecs(kernel) + fileSecs(user);
}

bool systemCpu(double* busy, double* total) {
  FILETIME idle, kernel, user;
  if (!GetSystemTimes(&idle, &kernel, &user)) return false;
  *total = fileSecs(kernel) + fileSecs(user);  // kernel time includes idle time
  *busy = *total - fileSecs(idle);
  return true;
}

uint64_t pageFaults() {
  PROCESS_MEMORY_COUNTERS c{};
  c.cb = sizeof c;
  return GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof c) ? c.PageFaultCount : 0;
}

// Pavlov over Virtual Desktop, 2026-11-14: drawing the bubble, all CPU work, took 18-54 ms instead of 6, and the program
// went up to 2.3 s between turns, while the same steps measured under 0.1 ms with SteamVR and a busy graphics card in the lab.
// A program with no window at normal priority waits behind a game that's in front and busy. SteamVR's own programs run above it.
std::string raisePriority() {
  std::string out;
  out += SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS) ? "processor priority above normal" : "processor priority unchanged (refused)";
  PROCESS_POWER_THROTTLING_STATE pt{};
  pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  pt.StateMask = 0;  // neither: full speed, and the timer as asked
  out += SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt) ? ", no power throttling" : ", power throttling unchanged";
  return out;
}

double cpuSeconds() {
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
  const auto secs = [](const FILETIME& f) { return double((uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 1e7; };
  return secs(kernel) + secs(user);
}

bool startCopy(const std::string& program, const std::vector<std::string>& args) {
  const std::wstring exe = fs::u8path(program).make_preferred().wstring();
  std::wstring line = L"\"" + exe + L"\"";
  for (const std::string& a : args) line += L" " + fs::u8path(a).wstring();  // only ever plain words and numbers
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

bool waitGone(uint32_t pid, int ms) {
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!h) return true;
  const bool gone = WaitForSingleObject(h, DWORD(ms)) == WAIT_OBJECT_0;
  CloseHandle(h);
  return gone;
}

static HANDLE g_askRestart = nullptr, g_askClose = nullptr;
void listenOutside() {
  const std::wstring pid = std::to_wstring(GetCurrentProcessId());
  // Only this user's programs in this session can reach Local\ names. Auto-reset: one set is one ask.
  if (!g_askRestart) g_askRestart = CreateEventW(nullptr, FALSE, FALSE, (L"Local\\UTMTFTM.restart." + pid).c_str());
  if (!g_askClose) g_askClose = CreateEventW(nullptr, FALSE, FALSE, (L"Local\\UTMTFTM.close." + pid).c_str());
}
OutsideAsk outsideAsk() {
  if (g_askClose && WaitForSingleObject(g_askClose, 0) == WAIT_OBJECT_0) return OutsideAsk::Close;
  if (g_askRestart && WaitForSingleObject(g_askRestart, 0) == WAIT_OBJECT_0) return OutsideAsk::Restart;
  return OutsideAsk::None;
}

bool setDriverRegistered(bool on, const std::string& driverDir) {
  std::wstring exe = wide(steamvrDir() + "/bin/win64/vrpathreg.exe"), dir = wide(driverDir);
  std::replace(exe.begin(), exe.end(), L'/', L'\\');
  std::replace(dir.begin(), dir.end(), L'/', L'\\');
  std::wstring cmd = L"\"" + exe + L"\" " + (on ? L"adddriver" : L"removedriver") + L" \"" + dir + L"\"";
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
  DWORD code = 1;
  if (WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return code == 0;
}

// winmm is loaded here, on the first click, so a dashboard nobody clicks never loads any audio code.
void playWav(const void* wav) {
  using PlaySoundFn = BOOL(WINAPI*)(LPCWSTR, HMODULE, DWORD);
  static const PlaySoundFn play = [] {
    HMODULE m = LoadLibraryW(L"winmm.dll");
    return m ? reinterpret_cast<PlaySoundFn>(GetProcAddress(m, "PlaySoundW")) : nullptr;
  }();
  // SND_ASYNC (1) returns at once, SND_NODEFAULT (2) makes no beep if it can't play, SND_MEMORY (4) plays from memory.
  if (play) play(static_cast<LPCWSTR>(wav), nullptr, 0x0001 | 0x0002 | 0x0004);
}

}  // namespace platform

// ---------------------------------------------------------------- for the updater (update.h)
// Asking GitHub goes through WinHTTP, Windows' own web library, inside this program, and a new version only ever reaches
// the web browser as a link. No other program is started for either, and no installer is fetched or run from here
// (15 November, after MMeNDtal's Trojan warning on 0.6.1, whose updater started a hidden curl.exe).
namespace update {

namespace {
struct Handle {
  HINTERNET h = nullptr;
  ~Handle() { if (h) WinHttpCloseHandle(h); }
};
}  // namespace

bool fetchUrl(const std::string& url, const std::string& file) {
  const std::wstring w = platform::wide(url);
  URL_COMPONENTS u{};
  u.dwStructSize = sizeof u;
  wchar_t host[256], path[2048];
  u.lpszHostName = host;
  u.dwHostNameLength = 256;
  u.lpszUrlPath = path;
  u.dwUrlPathLength = 2048;
  if (!WinHttpCrackUrl(w.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return false;
  const std::wstring agent = platform::wide(std::string("UTMTFTM/") + UTMTFTM_VERSION);
  Handle session{WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
  if (!session.h) session.h = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);  // before 8.1
  if (!session.h) return false;
  WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000);
  Handle connect{WinHttpConnect(session.h, host, u.nPort, 0)};
  if (!connect.h) return false;
  Handle request{WinHttpOpenRequest(connect.h, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
  if (!request.h) return false;
  const wchar_t* accept = L"Accept: application/vnd.github+json";
  if (!WinHttpSendRequest(request.h, accept, DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr)) return false;
  DWORD code = 0, size = sizeof code;
  if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX) ||
      code != 200)
    return false;
  std::string body;
  for (;;) {
    DWORD ready = 0;
    if (!WinHttpQueryDataAvailable(request.h, &ready)) return false;
    if (ready == 0) break;
    if (body.size() + ready > (64u << 20)) return false;  // nothing it asks for is anywhere near this
    const size_t at = body.size();
    body.resize(at + ready);
    DWORD got = 0;
    if (!WinHttpReadData(request.h, body.data() + at, ready, &got)) return false;
    body.resize(at + got);
  }
  std::error_code ec;
  fs::remove(fs::u8path(file), ec);
  std::ofstream out(fs::u8path(file), std::ios::binary);
  out << body;
  return bool(out);
}

bool openInBrowser(const std::string& url) {
  if (!ourLink(url)) return false;
  // The shell may hand this to an extension, so this thread needs COM, as ShellExecute's documentation asks.
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  const std::wstring w = platform::wide(url);
  const bool ok = INT_PTR(ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
  if (SUCCEEDED(com)) CoUninitialize();
  return ok;
}

}  // namespace update
}  // namespace fh
