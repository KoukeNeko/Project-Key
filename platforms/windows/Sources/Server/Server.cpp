// The engine server: one process per user that holds the language models, the
// choices the user made and the 中/英 switch, so every app shares them, and
// writes settings outside any app container. The text service in each app
// connects over a named pipe; each connection gets its own Controller.
#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <winhttp.h>
#include <winver.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "Common/DictationKey.h"
#include "Common/Games.h"
#include "Common/Layout.h"
#include "Common/Process.h"
#include "Common/Protocol.h"
#include "Common/Win.h"
#include "Server/Panels.h"
#include "Server/RegistrySettings.h"
#include "Server/Session.h"
#ifdef PROJECTKEY_ADVANCED_MODEL
#include "speech/DictationPreview.h"
#include "speech/Microphone.h"
#include "speech/SpeechModel.h"
#endif
#include "controller/Controller.h"
#include "model/Models.h"
#include "common/Update.h"
#include "common/LearningFile.h"

using namespace ProjectKey;

namespace {

std::mutex gLock;  // the shared environment; held for each request
// Each app's text service holds a connection, but so may any app in a sandbox, without limit: past
// this many, new ones are turned away rather than each taking a thread.
constexpr int kMaxConnections = 256;
std::atomic<int> gConnections{0};
// kShowSettings from any app, a sandboxed one included: at most one launch per interval.
constexpr std::chrono::seconds kSettingsInterval{2};
std::atomic<std::chrono::steady_clock::rep> gSettingsLaunched{0};
Environment gEnvironment;
RegistrySettings gSettings;
std::unique_ptr<Layout::Fonts> gFonts;
std::atomic<uint64_t> gLastActivityTick{0};

// Give clean read-only mapped model pages back to the OS once typing pauses, matching macOS desktop.
void ReleasePagesWhenIdle() {
  constexpr uint64_t kIdleReleaseMs = static_cast<uint64_t>(ProjectKey::kIdleReleaseSeconds) * 1000;
  for (;;) {
    Sleep(15000);
    // Never contend with active typing for gLock; try again on the next idle tick instead.
    std::unique_lock lock(gLock, std::try_to_lock);
    if (!lock.owns_lock()) continue;
    uint64_t last = gLastActivityTick.load(std::memory_order_relaxed);
    if (last == 0 || GetTickCount64() - last < kIdleReleaseMs) continue;
    if (!gLastActivityTick.compare_exchange_strong(last, 0, std::memory_order_acq_rel)) continue;
    try {
      ProjectKey::ReleaseModelPages(gEnvironment);
    } catch (...) {
    }
  }
}

// Requests are a key and at most a little text before the caret; anything
// bigger is not from the text service, and reading it all could exhaust memory.
constexpr size_t kMaxRequestBytes = 65536;

bool ReadMessage(HANDLE pipe, std::string& message) {
  message.clear();
  char buffer[4096];
  for (;;) {
    DWORD read = 0;
    BOOL ok = ReadFile(pipe, buffer, sizeof(buffer), &read, nullptr);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    message.append(buffer, read);
    if (message.size() > kMaxRequestBytes) return false;
    if (ok) return true;
    if (err != ERROR_MORE_DATA) return false;
  }
}

void Log(const std::wstring& message) {
  OutputDebugStringW((L"Project Key: " + message + L"\n").c_str());
}

// %LOCALAPPDATA%\Project Key\, where personal.txt and downloaded models go, or PROJECTKEY_DATA_DIR
// as on macOS; empty without either.
std::wstring UserData() {
  wchar_t local[MAX_PATH];
  DWORD length = GetEnvironmentVariableW(L"PROJECTKEY_DATA_DIR", local, MAX_PATH);
  if (length > 0 && length < MAX_PATH) return std::wstring(local, length) + L"\\";
  length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
  return length > 0 && length < MAX_PATH ? std::wstring(local, length) + L"\\Project Key\\" : L"";
}

// A newer release than this one, for the language bar's menu; empty for none.
std::mutex gUpdateLock;
std::string gUpdate;

// ProjectKey.dll's product version, as the settings app shows it; empty without one.
std::string InstalledVersion() {
  std::wstring path = ModuleDirectory(nullptr) + L"ProjectKey.dll";
  DWORD size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
  std::vector<char> data(size);
  VS_FIXEDFILEINFO* info = nullptr;
  UINT length = 0;
  if (!size || !GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
      !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info) {
    return {};
  }
  return std::to_string(HIWORD(info->dwProductVersionMS)) + "." + std::to_string(LOWORD(info->dwProductVersionMS)) + "." +
         std::to_string(HIWORD(info->dwProductVersionLS));
}

// GitHub's latest-release JSON; empty when it cannot be had.
std::string FetchLatestRelease() {
  constexpr size_t kMaxReleaseBytes = 1 << 20;  // the JSON is a few kilobytes; more is not GitHub's
  std::wstring url = Widen(kLatestRelease);
  URL_COMPONENTS parts{sizeof(parts)};
  parts.dwHostNameLength = parts.dwUrlPathLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return {};
  std::wstring host(parts.lpszHostName, parts.dwHostNameLength), path(parts.lpszUrlPath, parts.dwUrlPathLength);
  std::string body;
  HINTERNET session = WinHttpOpen(L"ProjectKey", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  HINTERNET connection = session ? WinHttpConnect(session, host.c_str(), parts.nPort, 0) : nullptr;
  HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                 : nullptr;
  DWORD status = 0, size = sizeof(status);
  if (request && WinHttpSendRequest(request, L"Accept: application/vnd.github+json", static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
      WinHttpReceiveResponse(request, nullptr) &&
      WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                          WINHTTP_NO_HEADER_INDEX) &&
      status == 200) {
    char buffer[8192];
    DWORD read = 0;
    while (body.size() < kMaxReleaseBytes && WinHttpReadData(request, buffer, sizeof(buffer), &read) && read > 0) body.append(buffer, read);
  }
  if (request) WinHttpCloseHandle(request);
  if (connection) WinHttpCloseHandle(connection);
  if (session) WinHttpCloseHandle(session);
  return body;
}

// At start and every kUpdateCheckInterval while the setting is on; one that fails, offline at sign-in
// say, is retried within the hour.
void CheckForUpdates() {
  std::string current = InstalledVersion();
  if (current.empty()) return;
  std::optional<std::chrono::steady_clock::time_point> checked;
  for (;; std::this_thread::sleep_for(std::chrono::hours(1))) {
    auto now = std::chrono::steady_clock::now();
    if (!gSettings.flag(Setting::kCheckForUpdates) || (checked && now - *checked < kUpdateCheckInterval)) continue;
    std::string release = FetchLatestRelease();
    if (release.empty()) continue;
    checked = now;
    std::lock_guard lock(gUpdateLock);
    gUpdate = NewerRelease(release, current).value_or("");
  }
}

// Switches to the newest of the installed models and those the settings app downloaded.
bool UseNewestModels() {
  const std::string userData = UserData().empty() ? "" : Narrow(UserData());
  const std::string downloaded = UserData().empty() ? "" : Narrow(UserData() + L"models");
  return UseNewestModels(gEnvironment, Narrow(ModuleDirectory(nullptr)), downloaded, userData);
}

// On-demand Shottr-style screen OCR launcher & global hotkey (Setting::kOcr).
// Launching ProjectKeyOcr.exe keeps WinRT and screen capture memory out of ProjectKeyServer.exe.
void LaunchOcr() {
  static std::atomic<std::chrono::steady_clock::rep> lastLaunch{0};
  auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  auto prev = lastLaunch.load();
  auto minGap = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(300)).count();
  if (prev != 0 && now - prev < minGap) return;
  if (!lastLaunch.compare_exchange_strong(prev, now)) return;

  std::wstring exe = ModuleDirectory(nullptr) + L"ProjectKeyOcr.exe";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + exe + L"\"";
  if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

class OcrHotkey {
 public:
  static OcrHotkey& Shared() {
    static OcrHotkey* instance = new OcrHotkey();
    return *instance;
  }

  void start() {
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true)) return;
    std::thread([this] { run(); }).detach();
  }

  void reload() {
    HWND hwnd = hwnd_.load();
    if (hwnd) PostMessageW(hwnd, kReloadMsg, 0, 0);
  }

 private:
  static constexpr UINT kReloadMsg = WM_APP + 11;
  static constexpr int kHotkeyId = 1;

  static UINT WinModifiers(uint32_t mods) {
    UINT out = MOD_NOREPEAT;
    if (mods & kModControl) out |= MOD_CONTROL;
    if (mods & kModAlt) out |= MOD_ALT;
    if (mods & kModShift) out |= MOD_SHIFT;
    if (mods & kModWin) out |= MOD_WIN;
    return out;
  }

  struct BindingState {
    bool active = false;
    UINT mods = 0;
    UINT vk = 0;
  };

  static BindingState& CurrentBinding() {
    static BindingState state;
    return state;
  }

  static void ApplyBinding(HWND hwnd) {
    BindingState& cur = CurrentBinding();
    DWORD enabled = 0, size = sizeof(enabled);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\ProjectKey", L"Ocr", RRF_RT_REG_DWORD, nullptr, &enabled, &size) != ERROR_SUCCESS ||
        enabled == 0) {
      if (cur.active) {
        UnregisterHotKey(hwnd, kHotkeyId);
        cur = {};
      }
      return;
    }
    DWORD vk = kDefaultOcrVk, mods = kDefaultOcrMods;
    size = sizeof(vk);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\ProjectKey", kOcrKeyValue, RRF_RT_REG_DWORD, nullptr, &vk, &size) != ERROR_SUCCESS ||
        vk == 0) {
      vk = kDefaultOcrVk;
    }
    size = sizeof(mods);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\ProjectKey", kOcrModifiersValue, RRF_RT_REG_DWORD, nullptr, &mods, &size) !=
        ERROR_SUCCESS) {
      mods = kDefaultOcrMods;
    }
    UINT winMods = WinModifiers(mods & kOcrModMask);
    if (cur.active && cur.mods == winMods && cur.vk == vk) return;

    BindingState prev = cur;
    if (cur.active) {
      UnregisterHotKey(hwnd, kHotkeyId);
      cur.active = false;
    }
    if (RegisterHotKey(hwnd, kHotkeyId, winMods, vk)) {
      cur = {true, winMods, vk};
    } else if (prev.active && RegisterHotKey(hwnd, kHotkeyId, prev.mods, prev.vk)) {
      // Keep the last working hotkey active when the requested combination is taken by another app.
      cur = prev;
    }
  }

  static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_HOTKEY && wParam == kHotkeyId) {
      if (HWND fg = GetForegroundWindow(); fg && GetPropW(fg, kRecordingKeyProp)) return 0;
      LaunchOcr();
      return 0;
    }
    if (msg == kReloadMsg) {
      ApplyBinding(hwnd);
      return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  void run() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ProjectKeyOcrHotkey";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return;
    hwnd_.store(hwnd);
    ApplyBinding(hwnd);

    // Watch HKCU\Software\ProjectKey so hotkey changes take effect immediately even before pipe messages arrive.
    HKEY regKey = nullptr;
    HANDLE regEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    auto watchRegistry = [&] {
      if (!regEvent) return;
      if (!regKey) {
        RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\ProjectKey", 0, nullptr, 0, KEY_NOTIFY, nullptr, &regKey, nullptr);
      }
      if (regKey) {
        RegNotifyChangeKeyValue(regKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET, regEvent, TRUE);
      }
    };
    watchRegistry();

    for (;;) {
      MSG msg{};
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
          if (regKey) RegCloseKey(regKey);
          if (regEvent) CloseHandle(regEvent);
          return;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      DWORD waitCount = regEvent && regKey ? 1u : 0u;
      HANDLE waitHandles[1] = {regEvent};
      DWORD waited = MsgWaitForMultipleObjects(waitCount, waitHandles, FALSE, INFINITE, QS_ALLINPUT);
      if (waitCount == 1 && waited == WAIT_OBJECT_0) {
        ApplyBinding(hwnd);
        watchRegistry();
      }
    }
  }

  std::atomic<bool> started_{false};
  std::atomic<HWND> hwnd_{nullptr};
};

// Dictation (Request::kDictationKey, kDictated): the microphone records while the right Alt is held
// in whichever app has it, and the speech model (core/engine/speech/SpeechModel.h) the settings app
// downloads transcribes on a thread of its own. Built without llama.cpp, there is never a model,
// and the right Alt stays an Alt.
#ifdef PROJECTKEY_ADVANCED_MODEL
constexpr bool kDictates = true;
#else
constexpr bool kDictates = false;
#endif
class Dictation {
 public:
  // A connection's recording; text is set once it is transcribed.
  struct Job {
    SpeechChoice selection;
    bool loadFailed = false;
    std::vector<float> samples;
    std::vector<std::string> words;
    std::mutex lock;
    std::optional<std::string> text;
  };
  static Dictation& Shared() {
    static Dictation* dictation = new Dictation();  // its thread runs as long as the process
    return *dictation;
  }
  // Called under gLock. Only scan releases on enable or an explicit settings refresh.
  SpeechChoice selected() const { return ChooseSpeechModel(gEnvironment, available_[0], available_[1]); }
  void reload(bool on) {
    for (int i : {0, 1}) {
      available_[i] = on && !UserData().empty() && !NewestDownload(UserData() + Widen(SpeechFolder(i))).empty();
    }
    std::lock_guard lock(mutex_);
    on_ = on;
    reload_ = true;
    warm_ = selected().model;
    wake_.notify_one();
  }
  void turn(bool on) {
    {
      std::lock_guard lock(mutex_);
      if (on == on_) return;
    }
    reload(on);
  }
#ifdef PROJECTKEY_ADVANCED_MODEL
  // From the microphone the settings app chose (its 麥克風), or the default; false when it cannot be opened.
  bool record(int model) {
    std::lock_guard lock(microphoneLock_);
    // Both encoders take 16 kHz. Record immediately while the worker warms a cold model.
    if (model < 0 || !microphone_.start(kSpeechSampleRate, RegistryText("Microphone"))) return false;
    std::lock_guard queueLock(mutex_);
    warm_ = model;
    wake_.notify_one();
    return true;
  }
  // What to transcribe while it records, for what was said so far; often nothing (DictationPreview).
  std::vector<float> preview(DictationPreview& preview) {
    std::lock_guard lock(microphoneLock_);
    return preview.next(microphone_);
  }
#endif
  std::vector<float> stop() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    std::lock_guard lock(microphoneLock_);
    return microphone_.stop();
#else
    return {};
#endif
  }
  float level() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    std::lock_guard lock(microphoneLock_);
    return microphone_.level();
#else
    return 0;
#endif
  }
  // Answers the job unless its connection has dropped it by then.
  void ask(const std::shared_ptr<Job>& job) {
    std::lock_guard lock(mutex_);
    jobs_.push_back(job);
    wake_.notify_all();
  }

 private:
  Dictation() { std::thread([this] { run(); }).detach(); }
  void run() {
    for (;;) {
      std::unique_lock lock(mutex_);
      if (!wake_.wait_for(lock, std::chrono::minutes(5), [&] { return reload_ || warm_ >= 0 || !jobs_.empty(); })) {
        lock.unlock();
#ifdef PROJECTKEY_ADVANCED_MODEL
        if (last_ >= 0) models_[1 - last_].reset();
#endif
        continue;
      }
      bool reset = std::exchange(reload_, false);
      bool enabled = on_;
      std::shared_ptr<Job> job;
      if (!jobs_.empty()) {
        job = jobs_.front().lock();
        jobs_.pop_front();
      }
      int id = std::exchange(warm_, -1);
      if (job) id = job->selection.model;  // real work supersedes speculative preloading
      lock.unlock();
      std::string text;
#ifdef PROJECTKEY_ADVANCED_MODEL
      if (reset) {
        models_ = {};
        failed_ = {};
      }
      if (enabled && id >= 0) {
        SpeechModel* model = ensure(id);
        if (!model && job && job->selection.fallback >= 0) model = ensure(job->selection.fallback);
        if (job) {
          job->loadFailed = !model;
          if (model) text = model->transcribe(job->samples, job->words);
        }
      }
#endif
      if (!job) continue;
      std::lock_guard answered(job->lock);
      job->text = std::move(text);
    }
  }
#ifdef PROJECTKEY_ADVANCED_MODEL
  // Worker only. Retry broken downloads after a settings refresh instead of on every press.
  SpeechModel* ensure(int id) {
    if (failed_[id]) return nullptr;
    if (!models_[id]) {
      MEMORYSTATUSEX memory{};
      memory.dwLength = sizeof(memory);
      if (GlobalMemoryStatusEx(&memory) && memory.ullAvailPhys < (2ULL << 30)) models_[1 - id].reset();
      load(id);
    }
    if (models_[id]) last_ = id;
    else failed_[id] = true;
    return models_[id].get();
  }
  void load(int id) {
    std::filesystem::path folder = UserData() + Widen(SpeechFolder(id));
    std::filesystem::path dir = NewestDownload(folder);
    if (dir.empty()) return;
    auto model = std::make_unique<SpeechModel>();
    int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 1, 8);
    // A job that comes while another is transcribed is a newer recording, or the end of the one being previewed.
    auto superseded = [this] {
      std::lock_guard lock(mutex_);
      return !jobs_.empty();
    };
    if (!model->load(Narrow(dir.wstring()), threads, superseded) || model->sampleRate() != kSpeechSampleRate) {
      Log(L"cannot load the speech model in " + dir.wstring());
      return;
    }
    models_[id] = std::move(model);
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
      if (entry.path().filename() < dir.filename() && entry.path().extension() != L".partial") std::filesystem::remove_all(entry.path(), error);
    }
  }
#endif

  bool available_[2]{};  // gLock
  int warm_ = -1;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool reload_ = false, on_ = false;
  std::deque<std::weak_ptr<Job>> jobs_;
#ifdef PROJECTKEY_ADVANCED_MODEL
  std::mutex microphoneLock_;
  Microphone microphone_;
  std::array<std::unique_ptr<SpeechModel>, 2> models_;  // worker only
  std::array<bool, 2> failed_{};
  int last_ = -1;
#endif
};

// Whether the other end of the pipe is the installed settings window. Apps in a
// sandbox can connect too, but cannot pose as it.
bool FromSettings(HANDLE pipe) {
  ULONG client = 0;
  return GetNamedPipeClientProcessId(pipe, &client) && SamePath(ProcessImage(client), ModuleDirectory(nullptr) + SettingsExe());
}

// Whether the other end of the pipe runs outside an app container at medium integrity or
// above. Only those rank by and teach what the user typed: anything sandboxed could read
// it back from the candidate order. Unknown counts as sandboxed.
bool FromPlainApp(HANDLE pipe) {
  ULONG client = 0;
  if (!GetNamedPipeClientProcessId(pipe, &client)) return false;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, client);
  if (!process) return false;
  HANDLE token = nullptr;
  bool opened = OpenProcessToken(process, TOKEN_QUERY, &token);
  CloseHandle(process);
  if (!opened) return false;
  DWORD isAppContainer = 1, size = sizeof(isAppContainer);
  BYTE label[64];
  bool plain = GetTokenInformation(token, TokenIsAppContainer, &isAppContainer, size, &size) && !isAppContainer &&
               GetTokenInformation(token, TokenIntegrityLevel, label, sizeof(label), &size);
  if (plain) {
    PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(label)->Label.Sid;
    plain = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1) >= static_cast<DWORD>(SECURITY_MANDATORY_MEDIUM_RID);
  }
  CloseHandle(token);
  return plain;
}

// The file name of a program, in lower case.
std::wstring ProgramName(const std::wstring& path) {
  std::wstring name = path.substr(path.find_last_of(L'\\') + 1);
  std::transform(name.begin(), name.end(), name.begin(), towlower);
  return name;
}

bool Listed(const std::wstring& program, std::initializer_list<const wchar_t*> programs) {
  return std::find(programs.begin(), programs.end(), program) != programs.end();
}

// Password managers and the Windows credential prompt neither rank by nor teach what the user typed,
// as macOS's list (InputController.mm IsSensitiveContext). TSF itself keeps password fields from text services.
bool HoldsSecrets(const std::wstring& program) {
  return Listed(program, {L"1password.exe", L"bitwarden.exe", L"keepassxc.exe", L"keepass.exe", L"lastpass.exe",
                          L"dashlane.exe", L"enpass.exe", L"credentialuibroker.exe"});
}

// Chat apps rank for conversation (Composer::Profile::kChat), as macOS's ProfileForClient.
bool IsChat(const std::wstring& program) {
  return Listed(program, {L"discord.exe", L"line.exe", L"slack.exe", L"telegram.exe", L"whatsapp.exe",
                          L"whatsapp.root.exe", L"signal.exe", L"messenger.exe"});
}

// Whether the store it came from installed it as a game, or Windows takes it for one (Setting::kGameMode).
bool IsGame(const std::wstring& path) {
  wchar_t data[MAX_PATH];
  const DWORD length = GetEnvironmentVariableW(L"ProgramData", data, MAX_PATH);
  const std::vector<std::wstring> epic = length > 0 && length < MAX_PATH
      ? EpicGames(std::filesystem::path(data) / L"Epic\\EpicGamesLauncher\\Data\\Manifests") : std::vector<std::wstring>{};
  return InstalledAsGame(path, epic) || WindowsKnowsGame(path);
}

bool ExperimentFlag(const wchar_t* name, bool defaultValue = false) {
  DWORD value = 0, size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
    return defaultValue;
  }
  return value == 1;
}

// One text service's end of the pipe: its Session, and what only the server serves.
class Connection : public Session {
 public:
  explicit Connection(HANDLE pipe) : Connection(pipe, ClientProcess(pipe), FromPlainApp(pipe)) {}

  ~Connection() override {
    std::lock_guard lock(gLock);
    if ((recording_ || dictated_) && dictatingConnection_ == connection_) {
      // Only stop global dictation if this connection still owns it.
      dictatingConnection_ = 0;
      Dictation::Shared().stop();
      gEnvironment.dictation = {};
    }
  }

  void run() {
    std::string bytes;
    while (ReadMessage(pipe_, bytes)) {
      Protocol::Message message;
      if (!Protocol::ReadMessage(bytes, message)) break;
      gLastActivityTick.store(GetTickCount64(), std::memory_order_relaxed);
      std::string reply = serve(message);
      DWORD written = 0;
      if (!WriteFile(pipe_, reply.data(), static_cast<DWORD>(reply.size()), &written, nullptr)) break;
    }
  }

 private:
  using Clock = std::chrono::steady_clock;

  Connection(HANDLE pipe, DWORD client, bool plainApp) : Connection(pipe, client, client ? ProcessImage(client) : std::wstring{}, plainApp) {}

  Connection(HANDLE pipe, DWORD client, const std::wstring& path, bool plainApp)
      : Session(gEnvironment, gSettings, gLock, client, plainApp, plainApp && !HoldsSecrets(ProgramName(path)), Narrow(ProgramName(path))),
        pipe_(pipe), path_(path), game_(IsGame(path)) {
    const std::wstring program = ProgramName(path_);
    std::lock_guard lock(gLock);
    controller_->setApp(Narrow(program), game_);
    if (IsChat(program)) controller_->setProfile(Composer::Profile::kChat);
    recorder_.dictateStep = [this](DictationStep step) { return dictate(step); };
  }

  static DWORD ClientProcess(HANDLE pipe) {
    ULONG client = 0;
    GetNamedPipeClientProcessId(pipe, &client);
    return client;
  }

  bool dictate(DictationStep step) {
    switch (step) {
      case DictationStep::kRecord:
#ifdef PROJECTKEY_ADVANCED_MODEL
        recordingModel_ = Dictation::Shared().selected();
        recording_ = Dictation::Shared().record(recordingModel_.model);
        preview_ = {};
        previewed_.reset();
        if (recording_) dictatingConnection_ = connection_;
        return recording_;
#else
        return false;
#endif
      case DictationStep::kTranscribe:
        recording_ = false;
        previewed_.reset();
        dictatingConnection_ = connection_;
        dictated_ = std::make_shared<Dictation::Job>();
        dictated_->selection = std::exchange(recordingModel_, SpeechChoice{});
        dictated_->samples = Dictation::Shared().stop();
        dictated_->words = DictationWords(gEnvironment);
        Dictation::Shared().ask(dictated_);
        return true;
      case DictationStep::kCancel:
        recording_ = false;
        previewed_.reset();
        if (dictatingConnection_ == connection_) dictatingConnection_ = 0;
        Dictation::Shared().stop();
        dictated_.reset();  // its answer, if one comes, goes nowhere
        return true;
    }
    return false;
  }

  std::string serve(Protocol::Message& message) {
    showSettings_ = false;
    const auto received = trace_ ? Clock::now() : Clock::time_point{};
    std::string reply = answer(message);
    if (trace_ && (message.type == Protocol::Request::kKeyDown || message.type == Protocol::Request::kRefine)) {
      traceTimes(message, received, acquired_);
    }
    if (showSettings_) OpenSettings();
    return reply;
  }

  void handle(Protocol::Message& message) override {
    if (trace_) acquired_ = Clock::now();
    switch (message.type) {
      case Protocol::Request::kClearChoices:
        if (FromSettings(pipe_)) ClearChoices(gEnvironment, /*clearStats=*/true);
        break;
      case Protocol::Request::kReloadModels:
      case Protocol::Request::kReloadSpeech:
        if (!FromSettings(pipe_)) break;
        gSettings.invalidate();
        // Reads every model again under gLock, which holds up typing in every app.
        if (message.type == Protocol::Request::kReloadModels && !UseNewestModels()) Log(L"cannot load the downloaded models");
        Dictation::Shared().reload(gSettings.flag(Setting::kDictation));  // after the speech model was downloaded or removed, or dictation toggled
        break;
      case Protocol::Request::kReloadOcr:
        if (!FromSettings(pipe_)) break;
        gSettings.invalidate();
        OcrHotkey::Shared().reload();
        break;
      case Protocol::Request::kTriggerOcr:
        if (plainApp_ && gSettings.flag(Setting::kOcr)) LaunchOcr();
        break;
      case Protocol::Request::kDictationKey: dictationKey(message.down); break;
      case Protocol::Request::kDictated: tickDictation(/*previews=*/message.down); break;
      case Protocol::Request::kShowMode:
        if (!game_ && WindowsKnowsGame(path_)) {  // noted since it started, the first time it is played
          game_ = true;
          controller_->setApp(Narrow(ProgramName(path_)), game_);
        }
        Session::handle(message);
        Dictation::Shared().turn(gSettings.flag(Setting::kDictation));  // turned on or off in the settings since
        break;
      case Protocol::Request::kShowSettings:
        showSettings_ = true;  // rate-limited by kSettingsInterval; needed from sandboxed apps too
        break;
      default: Session::handle(message); break;
    }
  }

  void fillHostState(Protocol::Reply& reply) override {
    if (gSettings.flag(Setting::kCheckForUpdates)) {  // turning it off takes the menu item away at once
      std::lock_guard update(gUpdateLock);
      reply.update = gUpdate;
    }
  }

  void dictationKey(bool down) {
    // A sandboxed app has no microphone permission of its own, so it cannot have the server record for it.
    // A game's keys and password fields are their own; one held as the chat ends is still let go here.
    const bool blocked = down && (controller_->gameState() == GameState::kSuspended ||
                                  controller_->fieldKind() == Controller::FieldKind::kPassword);
    if (!kDictates || !plainApp_ || blocked || !gSettings.flag(Setting::kDictation)) {
      if (down) controller_->handleOtherModifier();  // an ordinary Alt
      return;
    }
    Dictation::Shared().turn(true);
    recorder_.reply.handled = true;
    if (down && gEnvironment.dictation.phase == DictationState::kIdle && Dictation::Shared().selected().model < 0) {
      controller_->dictationUnavailable(false);
    } else {
      controller_->dictationKey(down);
    }
  }

#ifdef PROJECTKEY_ADVANCED_MODEL
  // Shows what was said so far, and has what was said since transcribed.
  void previewDictation() {
    if (previewed_) {
      std::optional<std::string> text;
      {
        std::lock_guard answered(previewed_->lock);
        text = previewed_->text;
      }
      if (!text) return;
      previewed_.reset();
      controller_->previewDictation(preview_.said(*text));
    }
    std::vector<float> samples = Dictation::Shared().preview(preview_);
    if (samples.empty()) return;
    previewed_ = std::make_shared<Dictation::Job>();
    previewed_->selection = recordingModel_;
    previewed_->samples = std::move(samples);
    previewed_->words = DictationWords(gEnvironment);
    Dictation::Shared().ask(previewed_);
  }
#endif

  void tickDictation(bool previews) {
    DictationState::Phase phase = gEnvironment.dictation.phase;
    // Another app's press may have ended this one's recording.
    recording_ = recording_ && (phase == DictationState::kHolding || phase == DictationState::kHandsFree);
    if (recording_) controller_->dictationTick(Dictation::Shared().level());
#ifdef PROJECTKEY_ADVANCED_MODEL
    if (recording_ && previews && controller_->previewsDictation()) previewDictation();
#endif
    if (dictated_) {
      std::optional<std::string> text;
      {
        std::lock_guard answered(dictated_->lock);
        text = dictated_->text;
      }
      if (text) {
        if (dictated_->loadFailed) controller_->dictationFailed();
        else controller_->insertDictation(*text);
        dictated_.reset();
        if (dictatingConnection_ == connection_) dictatingConnection_ = 0;
      }
    }
    recorder_.reply.handled = recording_ || dictated_;
  }

  // For RefineTrace.py: only with TraceRefine on.
  void traceTimes(const Protocol::Message& message, Clock::time_point received, Clock::time_point acquired) const {
    const auto end = Clock::now();
    const char* event = message.type == Protocol::Request::kRefine ? "refine" :
                        message.key.key == Key::kReturn ? "enter" : message.key.key == Key::kTab ? "tab" : "key";
    char line[192];
    auto us = [](Clock::duration d) {
      return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(d).count());
    };
    std::snprintf(line, sizeof(line), "PK101,%llu,%s,%lld,%lld,%lld,%d,%d\n",
                  static_cast<unsigned long long>(connection_), event, us(received.time_since_epoch()),
                  us(acquired - received), us(end - acquired), int(recorder_.reply.refine), int(gEnvironment.refines->background()));
    OutputDebugStringA(line);
  }

  static void OpenSettings() {
    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    auto last = gSettingsLaunched.load();
    if (now - last >= std::chrono::duration_cast<std::chrono::steady_clock::duration>(kSettingsInterval).count() &&
        gSettingsLaunched.compare_exchange_strong(last, now)) {
      LaunchSettings(ModuleDirectory(nullptr));
    }
  }

  static inline SpeechChoice recordingModel_;  // shared like the microphone, protected by gLock
  static inline uint64_t dictatingConnection_ = 0;  // protected by gLock
  const HANDLE pipe_;
  const std::wstring path_;  // the client program's
  bool game_;                // IsGame
  const bool trace_ = ExperimentFlag(L"TraceRefine");
  std::shared_ptr<Dictation::Job> dictated_;  // what it recorded, while it is transcribed
  bool recording_ = false;                    // the microphone is this connection's
#ifdef PROJECTKEY_ADVANCED_MODEL
  DictationPreview preview_;  // of what it records
#endif
  std::shared_ptr<Dictation::Job> previewed_;  // the part of it being transcribed for the preview
  // What the message being answered asks for once gLock is released.
  bool showSettings_ = false;
  Clock::time_point acquired_{};
};

void Serve(HANDLE pipe) {
  PrioritizeTypingThread();
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  try {
    Connection(pipe).run();
  } catch (const std::exception& error) {
    Log(L"connection failed: " + Widen(error.what()));
  } catch (...) {
    Log(L"connection failed with unknown exception");
  }
  DisconnectNamedPipe(pipe);
  CloseHandle(pipe);
  CoUninitialize();
  gConnections--;
}

// The pipe admits this user from any integrity level and app container, as
// the text service runs inside every app. App containers may read and write it
// (0x12019b: FILE_GENERIC_READ | FILE_GENERIC_WRITE without FILE_CREATE_PIPE_INSTANCE)
// but not serve an instance of their own; the text service also checks which
// program serves it.
SECURITY_ATTRIBUTES* PipeSecurity() {
  static SECURITY_ATTRIBUTES attributes{sizeof(attributes)};
  static PSECURITY_DESCRIPTOR descriptor = []() -> PSECURITY_DESCRIPTOR {
    std::wstring sid = UserSid();
    if (sid == L"unknown") return nullptr;
    std::wstring sddl =
        L"D:(A;;GA;;;" + sid + L")(A;;GA;;;SY)(A;;0x12019b;;;AC)(A;;0x12019b;;;S-1-15-2-2)S:(ML;;NW;;;LW)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) return nullptr;
    return sd;
  }();
  if (!descriptor) return nullptr;
  attributes.lpSecurityDescriptor = descriptor;
  return &attributes;
}

// `ProjectKeyServer --selftest`, as macOS's: the installed models load and type 今天, and the mixed
// words know CP值 and ChatGPT. Exits 0 when they do; the downloaded models are left alone. A Windows
// program has no console, so the result goes to the one it was started from, if any.
int SelfTest() {
  Environment env;
  std::string failure;
  if (!UseNewestModels(env, Narrow(ModuleDirectory(nullptr)), "")) {
    failure = "cannot load data.txt";
  } else {
    Composer composer(env.lm, env.bigram, nullptr, Composer::kContextWeight, Composer::kTrigramWeight, env.chars);
    if (env.sentences) composer.setSentenceModel(env.sentences);
    if (env.bidirectional) composer.setBidirectionalModel(env.bidirectional);
    if (env.reward) composer.setRewardModel(env.reward);
    if (env.pkbpe) composer.setPKBPEModel(env.pkbpe);
    for (char key : std::string("rup wu0 ")) key == ' ' ? composer.completeWithFirstTone() : composer.typeReadingKey(key);
    auto cp = env.mixedWords->matches("cp", "ㄓˊ");
    if (composer.text() != "今天") failure = "expected 今天, got " + composer.text();
    else if (cp.empty() || cp[0] != "CP值" || env.mixedWords->officialCase("chatgpt") != "ChatGPT") failure = "mixed words";
  }
  std::string result = failure.empty() ? "Project Key selftest OK (bigram=" + std::to_string(!!env.bigram) +
                                             ", chars=" + std::to_string(!!env.chars) + ", sentence=" + std::to_string(!!env.sentences) +
                                             ", bidir=" + std::to_string(!!env.bidirectional) + ")\n"
                                       : "selftest FAIL: " + failure + "\n";
  // Access denied: it already shares that console (Start-Process -NoNewWindow).
  if (AttachConsole(ATTACH_PARENT_PROCESS) || GetLastError() == ERROR_ACCESS_DENIED) {
    HANDLE console = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    std::wstring wide = Widen(result);
    DWORD written;
    if (console != INVALID_HANDLE_VALUE) {
      WriteConsoleW(console, wide.c_str(), static_cast<DWORD>(wide.size()), &written, nullptr);
      CloseHandle(console);
    }
  }
  return failure.empty() ? 0 : 1;
}

constexpr DWORD kRetryMs = 50;
constexpr DWORD kLegacyPipeRetryMs = 10000;

// Serves the clients of one pipe name; returns when another server has it.
void Listen(const std::wstring& name, SECURITY_ATTRIBUTES* security) {
  auto create = [&](DWORD flags) {
    return CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | flags,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                            PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, security);
  };
  HANDLE pipe = create(FILE_FLAG_FIRST_PIPE_INSTANCE);  // no one else may own the name
  while (pipe != INVALID_HANDLE_VALUE) {
    const bool connected = ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
    // Before this one closes, so the name is never free for another server. Out of resources: once there are some.
    HANDLE next;
    while ((next = create(0)) == INVALID_HANDLE_VALUE) Sleep(kRetryMs);
    if (!connected) {
      CloseHandle(pipe);
    } else if (gConnections.fetch_add(1) >= kMaxConnections) {
      gConnections--;
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
      Sleep(kRetryMs);  // a client that keeps reconnecting does not keep this loop busy
    } else {
      try {
        std::thread(Serve, pipe).detach();
      } catch (const std::system_error&) {  // out of threads: this client goes without, the others keep theirs
        gConnections--;
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
        Log(L"cannot start a thread for a connection");
      }
    }
    pipe = next;
  }
}

constexpr std::wstring_view kNoBreakawayArg = L"--no-breakaway";

// If an older DLL (still loaded in a running MSIX app across an upgrade) or another packaged
// host started this server with its package identity, relaunch once outside that package so
// settings, personal data, and registry writes do not inherit the host's MSIX container.
bool RelaunchUnpackaged(std::wstring_view arguments, const std::wstring& mutexName) {
  if (!HasPackageIdentity()) return false;
  if (arguments.find(kNoBreakawayArg) != std::wstring_view::npos) return false;
  if (HANDLE existing = OpenMutexW(SYNCHRONIZE, FALSE, mutexName.c_str())) {
    CloseHandle(existing);
    return true;
  }
  std::wstring self(32768, L'\0');
  DWORD length = GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
  if (length == 0 || length >= self.size()) return false;
  self.resize(length);
  std::wstring command = L"\"" + self + L"\" " + std::wstring(kNoBreakawayArg);
  if (!arguments.empty()) command += L" " + std::wstring(arguments);
  HANDLE child = LaunchUnpackaged(self.c_str(), std::move(command), CREATE_NO_WINDOW | DETACHED_PROCESS);
  if (!child) {
    Log(L"cannot relaunch outside package");
    return false;
  }
  // Wait briefly for the unpackaged server's pipe so a caller watching our process handle
  // (EngineClient::connect) does not see us exit before the pipe is ready.
  std::wstring pipe = PipeName();
  for (DWORD waited = 0; waited < 2500; waited += 50) {
    if (WaitNamedPipeW(pipe.c_str(), 1) || GetLastError() == ERROR_SEM_TIMEOUT) break;
    if (WaitForSingleObject(child, 50) == WAIT_OBJECT_0) break;
  }
  CloseHandle(child);
  return true;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
  std::wstring_view args = arguments ? arguments : L"";
  // Before Windows 10 1903 the manifest's activeCodePage does nothing; the CRT's narrow file calls also follow the locale.
  if (WindowsBuild() < 18362) setlocale(LC_CTYPE, ".UTF8");
  if (args == L"--selftest") return SelfTest();
  std::wstring mutexName = L"Local\\ProjectKeyServer-" + UserSid();
  if (RelaunchUnpackaged(args, mutexName)) return 0;
  HANDLE instance = CreateMutexW(nullptr, TRUE, mutexName.c_str());
  if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  // Background sentence reranking keeps long compositions responsive on Windows; set BackgroundRefine=0 to opt out.
  const bool backgroundRefine = ExperimentFlag(L"BackgroundRefine", /*defaultValue=*/true);
  SentenceModel::SetWorkerStart(PrioritizeTypingThread, backgroundRefine);
  KeepKeyboardLayout(gSettings);  // before the models load: install.ps1 opens a settings window meanwhile
  gEnvironment.settings = &gSettings;
  // The installed models, or newer ones the settings app downloaded.
  if (!UseNewestModels()) {
    Log(L"cannot load data.txt");
    return 1;
  }
  if (!UserData().empty()) {
    KeepSpeechModel(gSettings, [](int model) { return !NewestDownload(UserData() + Widen(SpeechFolder(model))).empty(); });
  }
  Panels::Start();
  LearningFile::notifyFailure = [](const std::string& path, const char* reason) {
    const auto name = Path(path).filename();
    const char* category = name == "typing-stats.txt" ? "打字統計" :
                           name == "phrases.txt" ? "自訂詞" :
                           name == "exclude-phrases.txt" ? "排除詞" :
                           name == "english-phrases.txt" ? "英文自訂詞" :
                           name == "japanese-phrases.txt" ? "日文自訂詞" :
                           name == "japanese-exclude-phrases.txt" ? "日文排除詞" :
                           name == "snippets.txt" ? "文字範本" : "學習紀錄";
    Panels::NotifyStorageFailure(category, reason);
  };
  gEnvironment.userModel = NewUserModel();
  // What the user typed, learned on this PC only, beside other per-user app data.
  if (!UserData().empty()) {
    gEnvironment.personalPath = Narrow(UserData() + L"personal.txt");
    gEnvironment.userChoicesPath = Narrow(UserData() + L"choices.txt");
    gEnvironment.userPhrasesPath = Narrow(UserData() + L"phrases.txt");  // edited from the settings app
  }
  gEnvironment.personal = std::make_shared<PersonalModel>();
  if (!gEnvironment.personalPath.empty()) gEnvironment.personal->load(gEnvironment.personalPath);
  gEnvironment.userChoices = std::make_shared<UserChoices>();
  if (!gEnvironment.userChoicesPath.empty()) gEnvironment.userChoices->load(gEnvironment.userChoicesPath);
  // Migrate legacy pinyin history even if the user never switches modes.
  ProjectKey::EnsurePinyinLearning(gEnvironment);
  if (!gEnvironment.userPhrasesPath.empty()) {
    std::string data;
    for (const auto& path : {gEnvironment.userPhrasesPath, ExcludedPhrasesPath(gEnvironment), EnglishPhrasesPath(gEnvironment),
                             JapanesePhrasesPath(gEnvironment), JapaneseExcludedPath(gEnvironment),
                             TextSnippetsPath(gEnvironment)}) {
      if (!LearningFile::Read(path, data, true, LearningFile::Format::Phrases)) Log(L"Cannot load protected phrase file");
    }
    if (!LearningFile::Read(Narrow(UserData() + L"typing-stats.txt"), data, true, LearningFile::Format::Statistics))
      Log(L"Cannot load protected typing statistics");
  }
  // The owning pipe delivers under gLock with its Recorder active.
  if (backgroundRefine) gEnvironment.refines->setPost([] {});
  // Before dictation, which picks its model through the environment's settings.
  gFonts = std::make_unique<Layout::Fonts>();
  ConfigureEnvironment(gEnvironment, gSettings, *gFonts);
  Dictation::Shared().turn(gSettings.flag(Setting::kDictation));
  OcrHotkey::Shared().start();
  std::thread(CheckForUpdates).detach();
  std::thread(ReleasePagesWhenIdle).detach();
  // Starting up read the whole dictionary and much else once; typing reads back the little it needs.
  SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

  SECURITY_ATTRIBUTES* security = PipeSecurity();
  if (!security) {
    Log(L"cannot build pipe security descriptor");
    return 1;
  }
  // Apps that still have an older text service. While another session's server holds that name it
  // serves them, on its own desktop; once it is gone they need this one.
  std::thread([security] {
    for (;;) {
      Listen(LegacyPipeName(), security);
      Sleep(kLegacyPipeRetryMs);
    }
  }).detach();
  Listen(PipeName(), security);
  Log(L"cannot create " + PipeName());
  CloseHandle(instance);
  return 1;
}
