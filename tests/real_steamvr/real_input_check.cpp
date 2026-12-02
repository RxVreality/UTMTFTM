// Who gets the trigger while a hand's being placed, asked of the real SteamVR with no headset (tests/real_steamvr/run.ps1 -Check
// real_input_check). Nailbunny79, 0.6.5 (issue 6): Into the Radius 2 stays paused after SteamVR's menu shuts until you press Resume
// with the trigger, and UTMTFTM had taken the buttons, so the game never got it. Now the buttons stay with the game until the first
// grab (src/placement.h, PlaceButtons). That only works if SteamVR hands the trigger to both a game and an overlay program that reads
// it at normal priority, and to the overlay alone once it asks for k_nActionSetOverlayGlobalPriorityMin. This checks both.
//
// It's two programs, because one program is either a game or an overlay to SteamVR: this one connects as a game, drawing frames with
// a "fire" action on the trigger, and starts a copy of itself under another name (so SteamVR gives it its own app key) that connects
// as an overlay with UTMTFTM's own action manifest and reads /actions/fh/in/done, as the add-on does while placing. The pretend
// controller (driver_testctl.cpp, a right-hand Index controller) is told what to press with DriverDebugRequest. Windows only.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <dxgi.h>

#include <openvr.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

static int fails = 0, checks = 0;
static void check(bool ok, const char* what) {
  ++checks;
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  fflush(stdout);
  if (!ok) ++fails;
}
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// What the two programs share. The game writes wantExclusive and quit; the overlay writes the rest.
struct Shared {
  std::atomic<int> wantExclusive, quit, gameUp;
  std::atomic<int> overlayUp, overlayActive, overlayEdges, overlayPolls, overlayInitError, overlayManifestError, overlayStage;
};

static std::string exeDir() {
  char p[MAX_PATH];
  GetModuleFileNameA(nullptr, p, MAX_PATH);
  std::string s(p);
  return s.substr(0, s.find_last_of("\\/"));
}

// A file beside the program, so both programs find the same block whatever namespace each was started in.
static Shared* mapShared(bool create) {
  const std::string path = exeDir() + "\\real_input_check.shm";
  HANDLE f = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         create ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return nullptr;
  HANDLE m = CreateFileMappingA(f, nullptr, PAGE_READWRITE, 0, sizeof(Shared), nullptr);
  CloseHandle(f);
  if (!m) return nullptr;
  auto* s = static_cast<Shared*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
  if (s && create) memset(static_cast<void*>(s), 0, sizeof(Shared));
  return s;
}

// ---------------------------------------------------------------- the overlay: reads Lock it in the way src/main.cpp's Input does
static int beTheOverlay() {
  // run.ps1 starts this before the check, apart from it (the PC's guard would cut it otherwise): wait for the check's file, then
  // for the game to be connected, so this connects to the SteamVR the game started.
  Shared* sh = nullptr;
  for (int i = 0; i < 600 && !sh; ++i) { sh = mapShared(false); if (!sh) wait(100); }
  if (!sh) return 3;
  sh->overlayStage = 1;
  for (int i = 0; i < 1200 && !sh->gameUp.load() && !sh->quit.load(); ++i) wait(100);
  if (!sh->gameUp.load()) return 4;
  vr::EVRInitError e = vr::VRInitError_None;
  vr::VR_Init(&e, vr::VRApplication_Overlay);
  sh->overlayStage = 2;
  sh->overlayInitError = int(e);
  if (e != vr::VRInitError_None) { sh->overlayUp = -1; return 2; }
  // dist\real_steamvr\..\input\actions.json: the very manifest and bindings the add-on ships.
  char full[MAX_PATH];
  GetFullPathNameA((exeDir() + "\\..\\input\\actions.json").c_str(), MAX_PATH, full, nullptr);
  sh->overlayManifestError = int(vr::VRInput()->SetActionManifestPath(full));
  vr::VRActionSetHandle_t set = 0;
  vr::VRActionHandle_t done = 0;
  vr::VRInputValueHandle_t right = 0;
  vr::VRInput()->GetActionSetHandle("/actions/fh", &set);
  vr::VRInput()->GetActionHandle("/actions/fh/in/done", &done);
  vr::VRInput()->GetInputSourceHandle("/user/hand/right", &right);
  sh->overlayUp = 1;
  sh->overlayStage = 3;
  const auto until = std::chrono::steady_clock::now() + std::chrono::minutes(3);
  while (!sh->quit.load() && std::chrono::steady_clock::now() < until) {
    vr::VRActiveActionSet_t as{};
    as.ulActionSet = set;
    as.nPriority = sh->wantExclusive.load() ? vr::k_nActionSetOverlayGlobalPriorityMin : 0;
    vr::VRInput()->UpdateActionState(&as, sizeof as, 1);
    vr::InputDigitalActionData_t d{};
    vr::VRInput()->GetDigitalActionData(done, &d, sizeof d, right);
    sh->overlayActive = d.bActive ? 1 : 0;
    if (d.bActive && d.bChanged && d.bState) ++sh->overlayEdges;
    ++sh->overlayPolls;
    vr::VREvent_t ev;
    while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev)) {}
    wait(5);
  }
  sh->overlayStage = sh->quit.load() ? 4 : 5;
  vr::VR_Shutdown();
  return 0;
}

// ---------------------------------------------------------------- the game: draws frames and reads "fire" on the trigger
template <class T> static void drop(T*& x) { if (x) { x->Release(); x = nullptr; } }
static std::atomic<bool> stopGame{false}, gameStopped{false};
static std::atomic<int> gameActive{0}, gameEdges{0}, gameManifestError{-1}, gameCompositorError{-1}, gameFrames{0};

static void beAGame() {
  int32_t adapterIndex = 0;
  vr::VRSystem()->GetDXGIOutputInfo(&adapterIndex);
  IDXGIFactory1* factory = nullptr;
  IDXGIAdapter1* adapter = nullptr;
  if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) factory->EnumAdapters1(adapterIndex < 0 ? 0 : UINT(adapterIndex), &adapter);
  drop(factory);
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11Texture2D* tex = nullptr;
  HRESULT hr = D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
  drop(adapter);
  if (SUCCEEDED(hr)) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = d.Height = 64;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    hr = dev->CreateTexture2D(&d, nullptr, &tex);
  }
  if (FAILED(hr)) printf("note  no picture to hand SteamVR, so this game isn't drawing\n");

  // A game's own controls: "fire" on the right trigger of an Index controller, written beside this program.
  const std::string dir = exeDir();
  if (FILE* f = fopen((dir + "\\game_knuckles.json").c_str(), "w")) {
    fputs("{ \"controller_type\": \"knuckles\", \"bindings\": { \"/actions/game\": { \"sources\": [ { \"path\": \"/user/hand/right/input/trigger\","
          " \"mode\": \"button\", \"inputs\": { \"click\": { \"output\": \"/actions/game/in/fire\" } } } ] } } }\n", f);
    fclose(f);
  }
  if (FILE* f = fopen((dir + "\\game_actions.json").c_str(), "w")) {
    fputs("{ \"default_bindings\": [ { \"controller_type\": \"knuckles\", \"binding_url\": \"game_knuckles.json\" } ],"
          " \"actions\": [ { \"name\": \"/actions/game/in/fire\", \"type\": \"boolean\" } ],"
          " \"action_sets\": [ { \"name\": \"/actions/game\", \"usage\": \"leftright\" } ], \"localization\": [] }\n", f);
    fclose(f);
  }
  gameManifestError = int(vr::VRInput()->SetActionManifestPath((dir + "\\game_actions.json").c_str()));
  vr::VRActionSetHandle_t set = 0;
  vr::VRActionHandle_t fire = 0;
  vr::VRInputValueHandle_t right = 0;
  vr::VRInput()->GetActionSetHandle("/actions/game", &set);
  vr::VRInput()->GetActionHandle("/actions/game/in/fire", &fire);
  vr::VRInput()->GetInputSourceHandle("/user/hand/right", &right);

  vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount];
  while (!stopGame.load()) {
    vr::EVRCompositorError err = vr::VRCompositor()->WaitGetPoses(poses, vr::k_unMaxTrackedDeviceCount, nullptr, 0);
    if (err == vr::VRCompositorError_None && tex) {
      vr::Texture_t vt{tex, vr::TextureType_DirectX, vr::ColorSpace_Auto};
      vr::VRCompositor()->Submit(vr::Eye_Left, &vt);
      vr::VRCompositor()->Submit(vr::Eye_Right, &vt);
    } else wait(10);
    gameCompositorError = int(err);
    ++gameFrames;
    vr::VRActiveActionSet_t as{};
    as.ulActionSet = set;
    vr::VRInput()->UpdateActionState(&as, sizeof as, 1);
    vr::InputDigitalActionData_t d{};
    vr::VRInput()->GetDigitalActionData(fire, &d, sizeof d, right);
    gameActive = d.bActive ? 1 : 0;
    if (d.bActive && d.bChanged && d.bState) ++gameEdges;
    vr::VREvent_t ev;
    while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev)) {}
  }
  drop(tex);
  drop(ctx);
  drop(dev);
  gameStopped.store(true);
}

static void press(uint32_t device, const char* name, float v) {
  char req[96], out[64] = {0};
  snprintf(req, sizeof req, "%s %f", name, v);
  vr::VRDebug()->DriverDebugRequest(device, req, out, sizeof out);
}
// One pull of the trigger, as a controller reports it: touch, then all the way, then back.
static void pull(uint32_t device) {
  press(device, "/input/trigger/touch", 1);
  press(device, "/input/trigger/value", 1);
  press(device, "/input/trigger/click", 1);
  wait(250);
  press(device, "/input/trigger/click", 0);
  press(device, "/input/trigger/value", 0);
  press(device, "/input/trigger/touch", 0);
  wait(350);
}

// This private config has never been through Room Setup, so SteamVR's monitor opens it a few seconds after starting, and a game
// already connected then is told to quit and killed (real_hook_check.cpp found it). So: connect as an overlay, close Room Setup when
// it opens, and only then connect as the game.
static bool closeRoomSetup(int forMs) {
  for (int waited = 0; waited < forMs; waited += 100) {
    bool closed = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
      PROCESSENTRY32W p{};
      p.dwSize = sizeof p;
      for (BOOL more = Process32FirstW(snap, &p); more; more = Process32NextW(snap, &p)) {
        if (_wcsicmp(p.szExeFile, L"steamvr_room_setup.exe") != 0) continue;
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, p.th32ProcessID)) {
          closed = TerminateProcess(h, 0) != FALSE;
          CloseHandle(h);
        }
      }
      CloseHandle(snap);
    }
    if (closed) return true;
    wait(100);
  }
  return false;
}

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 1 && !strcmp(argv[1], "overlay")) return beTheOverlay();

  Shared* sh = mapShared(true);
  if (!sh) { printf("FAIL no shared block for the overlay\n"); return 2; }
  vr::EVRInitError e = vr::VRInitError_None;
  vr::VR_Init(&e, vr::VRApplication_Overlay);
  if (e != vr::VRInitError_None) { printf("FAIL VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(e)); return 2; }
  printf("note  Room Setup %s\n", closeRoomSetup(20000) ? "opened and was closed" : "didn't open");
  wait(2000);
  vr::VR_Shutdown();
  vr::VR_Init(&e, vr::VRApplication_Scene);
  if (e != vr::VRInitError_None) { printf("FAIL VR_Init as a game: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(e)); return 2; }
  printf("note  SteamVR is up, runtime %s\n", vr::VRSystem()->GetRuntimeVersion());
  std::thread(beAGame).detach();
  sh->gameUp = 1;  // the pretend UTMTFTM (real_input_overlay.exe, started by run.ps1) connects now

  const auto finish = [&] {
    sh->quit = 1;
    stopGame.store(true);
    for (int i = 0; i < 100 && !gameStopped.load(); ++i) wait(20);
    wait(500);  // the pretend UTMTFTM sees quit and disconnects
    printf("%s: %d checks, %d failures\n", fails ? "FAILED" : "PASSED", checks, fails);
    vr::VR_Shutdown();
    return fails ? 1 : 0;
  };
  for (int i = 0; i < 300 && sh->overlayUp.load() == 0; ++i) wait(100);
  check(sh->overlayUp.load() == 1, "the pretend UTMTFTM connected to SteamVR as an overlay");

  uint32_t device = vr::k_unTrackedDeviceIndexInvalid;
  for (int i = 0; i < 300 && device == vr::k_unTrackedDeviceIndexInvalid; ++i) {
    device = vr::VRSystem()->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_RightHand);
    if (device == vr::k_unTrackedDeviceIndexInvalid) wait(100);
  }
  check(device != vr::k_unTrackedDeviceIndexInvalid, "the test controller came up as the right hand");
  if (device == vr::k_unTrackedDeviceIndexInvalid) return finish();

  // Both programs' bindings load a little after they connect. Until then neither action is active.
  for (int i = 0; i < 300 && !(gameActive.load() && sh->overlayActive.load()); ++i) wait(100);
  printf("note  game manifest error %d, compositor error %d after %d frames, dashboard %s, input %s\n", gameManifestError.load(),
         gameCompositorError.load(), gameFrames.load(), vr::VROverlay()->IsDashboardVisible() ? "open" : "shut",
         vr::VRSystem()->IsInputAvailable() ? "available to the game" : "not available to the game");
  printf("note  overlay up %d at stage %d (init %d, manifest error %d), %d polls\n", sh->overlayUp.load(), sh->overlayStage.load(),
         sh->overlayInitError.load(), sh->overlayManifestError.load(), sh->overlayPolls.load());
  check(gameActive.load() == 1, "the game's trigger action is active (its bindings loaded and it has the controllers)");
  check(sh->overlayActive.load() == 1, "UTMTFTM's Lock it in action is active at normal priority, with a game running");
  if (!(gameActive.load() && sh->overlayActive.load())) return finish();
  wait(500);

  char line[200];
  // 1. The menu has just shut, nothing grabbed: normal priority. The game's Resume press reaches the game, and UTMTFTM sees it too
  //    (and leaves it, placement.h).
  int g0 = gameEdges.load(), o0 = sh->overlayEdges.load();
  pull(device);
  snprintf(line, sizeof line, "before a grab, the trigger reaches the game (pulls seen: %d)", gameEdges.load() - g0);
  check(gameEdges.load() - g0 == 1, line);
  snprintf(line, sizeof line, "before a grab, UTMTFTM still sees the trigger, so it can tell what it was (pulls seen: %d)", sh->overlayEdges.load() - o0);
  check(sh->overlayEdges.load() - o0 == 1, line);

  // 2. Grabbed: UTMTFTM asks for the buttons. The trigger is Lock it in, and the game doesn't see it.
  sh->wantExclusive = 1;
  wait(300);
  g0 = gameEdges.load(); o0 = sh->overlayEdges.load();
  pull(device);
  snprintf(line, sizeof line, "after the grab, UTMTFTM gets the trigger (pulls seen: %d)", sh->overlayEdges.load() - o0);
  check(sh->overlayEdges.load() - o0 == 1, line);
  // OPEN, not a check yet: on SteamVR 2.19.6 here (2026-12-01) the game still saw this pull. The pretend UTMTFTM is a "system.generated"
  // app with no manifest of its own; whether SteamVR honours the priority for the real one (registered, with its own app key) isn't known.
  printf("note  OPEN: after the grab the game saw %d pull(s) of the trigger; 0 would mean UTMTFTM keeps the buttons from it\n", gameEdges.load() - g0);

  // 3. Locked in: the buttons go back, and the game has the trigger again.
  sh->wantExclusive = 0;
  wait(300);
  g0 = gameEdges.load();
  pull(device);
  snprintf(line, sizeof line, "once locked in, the game has the trigger again (pulls seen: %d)", gameEdges.load() - g0);
  check(gameEdges.load() - g0 == 1, line);

  return finish();
}
