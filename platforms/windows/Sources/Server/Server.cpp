// The engine server: one process per user that holds the language models, the
// choices the user made and the 中/英 switch, so every app shares them, and
// writes settings outside any app container. The text service in each app
// connects over a named pipe; each connection gets its own Controller.
#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <spellcheck.h>
#include <winhttp.h>
#include <winver.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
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

#include "Common/Layout.h"
#include "Common/Protocol.h"
#include "Common/Win.h"
#include "Server/Panels.h"
#ifdef PROJECTKEY_ADVANCED_MODEL
#include "Microphone.h"
#include "SpeechModel.h"
#endif
#include "Controller.h"
#include "Models.h"
#include "Update.h"

using Microsoft::WRL::ComPtr;
using namespace ProjectKey;

namespace {

// Settings as DWORD values under HKCU\Software\ProjectKey, named as on macOS.
class RegistrySettings : public Settings {
 public:
  std::optional<int> stored(Setting setting) const override {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, Widen(Name(setting)).c_str(), RRF_RT_REG_DWORD, nullptr, &value, &size) !=
        ERROR_SUCCESS) {
      return std::nullopt;
    }
    return static_cast<int>(value);
  }
  void set(Setting setting, int value) override {
    DWORD v = static_cast<DWORD>(value);
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, Widen(Name(setting)).c_str(), REG_DWORD, &v, sizeof(v));
  }
};

// Records what the controller does as reply operations.
class Recorder : public Client {
 public:
  Protocol::Reply reply;
  std::string context;

  void insertText(const std::string& text) override { add({Protocol::Op::kInsertText, text}); }
  void setComposition(const Composition& composition) override {
    Protocol::Operation o;
    o.op = Protocol::Op::kSetComposition;
    o.composition = composition;
    add(std::move(o));
  }
  void showPanel(const PanelContent& content) override {
    reply.columns = content.columns;
    Protocol::Operation o;
    o.op = Protocol::Op::kShowPanel;
    o.panel = content;
    add(std::move(o));
  }
  void hidePanel() override { add({Protocol::Op::kHidePanel}); }
  void showHint(const PanelContent& content) override {
    Protocol::Operation o;
    o.op = Protocol::Op::kShowHint;
    o.panel = content;
    add(std::move(o));
  }
  void hideHint() override { add({Protocol::Op::kHideHint}); }
  void showIndicator(const std::string& label) override { add({Protocol::Op::kIndicator, label}); }
  void beep() override { add({Protocol::Op::kBeep}); }
  std::string textBeforeCaret() override { return context; }
  void showDictation(const DictationView& view) override {
    Protocol::Operation o;
    o.op = Protocol::Op::kDictation;
    o.dictation = view;
    add(std::move(o));
  }
  // Its connection carries out dictation's steps (Serve).
  std::function<bool(DictationStep)> dictateStep;
  bool dictate(DictationStep step) override { return dictateStep(step); }

 private:
  void add(Protocol::Operation operation) { reply.operations.push_back(std::move(operation)); }
};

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
ComPtr<ISpellChecker> gSpellChecker;

bool IsEnglish(const std::string& text) {
  if (!gSpellChecker) return false;
  std::wstring wide = Widen(text);
  ComPtr<IEnumSpellingError> errors;
  if (FAILED(gSpellChecker->Check(wide.c_str(), &errors))) return false;
  ComPtr<ISpellingError> error;
  return errors->Next(&error) == S_FALSE;  // no misspelled word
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
    message.append(buffer, read);
    if (ok) return true;
    if (GetLastError() != ERROR_MORE_DATA || message.size() > kMaxRequestBytes) return false;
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
  return UseNewestModels(gEnvironment, Narrow(ModuleDirectory(nullptr)), UserData().empty() ? "" : Narrow(UserData() + L"models"));
}

// Dictation (Request::kDictationKey, kDictated): the microphone records while the right Alt is held
// in whichever app has it, and the speech model (core/engine/SpeechModel.h) the settings app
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
    std::vector<float> samples;
    std::vector<std::string> words;
    std::mutex lock;
    std::optional<std::string> text;
  };
  static Dictation& Shared() {
    static Dictation* dictation = new Dictation();  // its thread runs as long as the process
    return *dictation;
  }
  bool loaded() const { return sampleRate_ > 0; }
  // Still loading the model, after dictation was turned on or a download replaced it.
  bool loading() const { return served_ < requests_; }
  // Loads the newest download while dictation is on, or drops the model.
  void reload(bool on) {
    std::lock_guard lock(mutex_);
    on_ = on;
    reload_ = true;
    requests_++;
    wake_.notify_all();
  }
  // As dictation (Setting::kDictation) is turned on or off: the model takes about 1 GB, so it is
  // loaded only while dictation is on.
  void turn(bool on) {
    std::lock_guard lock(mutex_);
    if (on == on_) return;
    on_ = on;
    reload_ = true;
    requests_++;
    wake_.notify_all();
  }
  // false when the microphone cannot be opened.
  bool record() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    std::lock_guard lock(microphoneLock_);
    return loaded() && microphone_.start(sampleRate_);
#else
    return false;
#endif
  }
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
      wake_.wait(lock, [&] { return reload_ || !jobs_.empty(); });
      if (reload_) {
        reload_ = false;
        bool on = on_;
        unsigned served = requests_;
        lock.unlock();
        sampleRate_ = 0;  // not loaded while the model is being replaced or dropped
        sampleRate_ = load(on);
        served_ = served;
        continue;
      }
      std::shared_ptr<Job> job = jobs_.front().lock();
      jobs_.pop_front();
      lock.unlock();
      if (!job) continue;
      std::string text;
#ifdef PROJECTKEY_ADVANCED_MODEL
      if (model_) text = model_->transcribe(job->samples, job->words);
#endif
      std::lock_guard answered(job->lock);
      job->text = std::move(text);
    }
  }
  // The model's sample rate, 0 for none.
  int load(bool on) {
#ifdef PROJECTKEY_ADVANCED_MODEL
    model_.reset();
    if (!on || UserData().empty()) return 0;
    std::filesystem::path folder = UserData() + Widen(SpeechFolder(gSettings.get(Setting::kSpeechModel)));
    std::filesystem::path dir = NewestDownload(folder);
    if (dir.empty()) return 0;
    auto model = std::make_unique<SpeechModel>();
    int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 1, 8);
    if (!model->load(Narrow(dir.wstring()), threads)) {
      Log(L"cannot load the speech model in " + dir.wstring());
      return 0;
    }
    model_ = std::move(model);
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
      if (entry.path().filename() < dir.filename() && entry.path().extension() != L".partial") std::filesystem::remove_all(entry.path(), error);
    }
    return model_->sampleRate();
#else
    return 0;
#endif
  }

  std::atomic<int> sampleRate_{0};
  std::atomic<unsigned> requests_{0}, served_{0};  // loads asked for, and the one the model answers
  std::mutex mutex_;
  std::condition_variable wake_;
  bool reload_ = false, on_ = false;
  std::deque<std::weak_ptr<Job>> jobs_;
#ifdef PROJECTKEY_ADVANCED_MODEL
  std::mutex microphoneLock_;
  Microphone microphone_;
  std::unique_ptr<SpeechModel> model_;  // only the thread touches it
#endif
};

// Whether the other end of the pipe is the installed settings window. Apps in a
// sandbox can connect too, but cannot pose as it.
bool FromSettings(HANDLE pipe) {
  ULONG client = 0;
  return GetNamedPipeClientProcessId(pipe, &client) && SamePath(ProcessImage(client), ModuleDirectory(nullptr) + kSettingsExe);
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

// The program on the other end of the pipe, its file name in lower case; empty when unknown.
std::wstring ClientProgram(HANDLE pipe) {
  ULONG client = 0;
  if (!GetNamedPipeClientProcessId(pipe, &client)) return {};
  std::wstring path = ProcessImage(client);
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

void Serve(HANDLE pipe) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  Recorder recorder;
  std::wstring program = ClientProgram(pipe);
  bool plainApp = FromPlainApp(pipe);
  bool personal = plainApp && !HoldsSecrets(program);
  std::unique_ptr<Controller> controller;
  {
    std::lock_guard lock(gLock);
    controller = std::make_unique<Controller>(gEnvironment, recorder, personal);
    controller->setApp(Narrow(program));
    if (IsChat(program)) controller->setProfile(Composer::Profile::kChat);
  }
  std::shared_ptr<Dictation::Job> dictated;  // what it recorded, while it is transcribed
  bool recording = false;                     // the microphone is this connection's
  recorder.dictateStep = [&](DictationStep step) {
    switch (step) {
      case DictationStep::kRecord:
        recording = Dictation::Shared().record();
        return recording;
      case DictationStep::kTranscribe:
        recording = false;
        dictated = std::make_shared<Dictation::Job>();
        dictated->samples = Dictation::Shared().stop();
        dictated->words = DictationWords(gEnvironment);
        Dictation::Shared().ask(dictated);
        return true;
      case DictationStep::kCancel:
        recording = false;
        Dictation::Shared().stop();
        dictated.reset();  // its answer, if one comes, goes nowhere
        return true;
    }
    return false;
  };
  // Text services of version 5 on leave the windows to the server (Panels): what a reply shows waits
  // here for the kPlace that says where.
  static std::atomic<uint64_t> nextConnection{1};
  uint64_t connection = nextConnection++;
  std::vector<Protocol::Operation> unplaced;
  ULONG clientProcess = 0;
  GetNamedPipeClientProcessId(pipe, &clientProcess);
  std::string bytes;
  while (ReadMessage(pipe, bytes)) {
    Protocol::Message message;
    if (!Protocol::ReadMessage(bytes, message)) break;
    std::string reply;
    bool showSettings = false;
    {
      std::lock_guard lock(gLock);
      recorder.reply = {};
      recorder.context = message.context;
      controller->setDeferredRerank(message.refines);
      switch (message.type) {
        case Protocol::Request::kKeyDown: recorder.reply.handled = controller->handleKey(message.key); break;
        case Protocol::Request::kShift: controller->handleShift(message.down); break;
        case Protocol::Request::kCapsLock: controller->handleCapsLock(); break;
        case Protocol::Request::kOtherModifier: controller->handleOtherModifier(); break;
        case Protocol::Request::kDeactivate: controller->deactivate(); break;
        case Protocol::Request::kReset: controller->reset(); break;
        case Protocol::Request::kClearChoices:
          if (FromSettings(pipe)) ClearChoices(gEnvironment);
          break;
        case Protocol::Request::kReloadModels:
          if (!FromSettings(pipe)) break;
          if (!UseNewestModels()) Log(L"cannot load the downloaded models");
          Dictation::Shared().reload(gSettings.flag(Setting::kDictation));  // after the speech model was downloaded or removed, or dictation toggled
          break;
        case Protocol::Request::kDictationKey:
          // A sandboxed app has no microphone permission of its own, so it cannot have the server record for it.
          if (!kDictates || !plainApp || !gSettings.flag(Setting::kDictation)) {
            if (message.down) controller->handleOtherModifier();  // an ordinary Alt
            break;
          }
          Dictation::Shared().turn(true);
          recorder.reply.handled = true;
          if (Dictation::Shared().loaded()) {
            controller->dictationKey(message.down);
          } else if (message.down) {
            controller->dictationUnavailable(Dictation::Shared().loading());
          }
          break;
        case Protocol::Request::kDictated: {
          DictationState::Phase phase = gEnvironment.dictation.phase;
          // Another app's press may have ended this one's recording.
          recording = recording && (phase == DictationState::kHolding || phase == DictationState::kHandsFree);
          if (recording) controller->dictationTick(Dictation::Shared().level());
          if (dictated) {
            std::optional<std::string> text;
            {
              std::lock_guard answered(dictated->lock);
              text = dictated->text;
            }
            if (text) {
              controller->insertDictation(*text);
              dictated.reset();
            }
          }
          recorder.reply.handled = recording || dictated;
          break;
        }
        case Protocol::Request::kPause:
        case Protocol::Request::kRanked:
          break;  // retired: leaving both unhandled tells older text services to stop asking
        case Protocol::Request::kToggleMode: controller->toggleMode(); break;
        case Protocol::Request::kToggleSimplified:
          // The shortcut or 簡體中文 is off: the app's Ctrl+Shift+F.
          if (message.down && !(gSettings.flag(Setting::kSimplified) && gSettings.flag(Setting::kSimplifiedToggle))) break;
          controller->toggleSimplified();
          recorder.reply.handled = true;
          break;
        case Protocol::Request::kToggleFullWidth: controller->toggleFullWidth(); break;
        case Protocol::Request::kClickCandidate: controller->clickCandidate(message.row, message.index); break;
        case Protocol::Request::kToggleGrid: controller->toggleGrid(); break;
        case Protocol::Request::kScrollCandidates: controller->scrollCandidates(message.row); break;
        case Protocol::Request::kShowMode:
          controller->showMode();
          Dictation::Shared().turn(gSettings.flag(Setting::kDictation));  // turned on or off in the settings since
          break;
        case Protocol::Request::kShowSettings: showSettings = true; break;  // after the lock, which every app's keys wait on
        case Protocol::Request::kState: break;
        case Protocol::Request::kPlace: {
          // Clicks go only to a window of the app at the other end of the pipe.
          DWORD owner = 0;
          HWND clicks = reinterpret_cast<HWND>(static_cast<uintptr_t>(message.place.clicks));
          if (clicks && (!GetWindowThreadProcessId(clicks, &owner) || owner != clientProcess)) message.place.clicks = 0;
          Panels::Place(connection, std::exchange(unplaced, {}), message.place, gSettings.get(Setting::kAppearance),
                        gSettings.get(Setting::kThemeColor), static_cast<uint32_t>(gSettings.get(Setting::kCustomThemeColor)));
          break;
        }
        case Protocol::Request::kHideWindows: Panels::Hide(connection); break;
        case Protocol::Request::kRefine: controller->refine(); break;
      }
      if (message.version >= Protocol::kFirstFramed) {
        for (const Protocol::Operation& o : recorder.reply.operations) {
          if (Panels::IsWindowOperation(o.op)) unplaced.push_back(o);
        }
      }
      if (!gSettings.flag(Setting::kEnglishMode)) gEnvironment.englishMode = false;
      recorder.reply.englishMode = EnglishModeActive(gEnvironment);
      recorder.reply.fullWidth = gEnvironment.fullWidth;
      recorder.reply.simplified = WritesSimplified(gSettings);
      recorder.reply.simplifiedOffered = gSettings.flag(Setting::kSimplified);
      recorder.reply.romanized = RomanizationOf(KeyboardLayoutInUse(gSettings)) != Romanization::kNone;
      recorder.reply.appearance = gSettings.get(Setting::kAppearance);
      recorder.reply.themeColor = gSettings.get(Setting::kThemeColor);
      recorder.reply.customThemeColor = static_cast<uint32_t>(gSettings.get(Setting::kCustomThemeColor));
      recorder.reply.capsLockSwitch = SwitchesMode(gSettings, Setting::kCapsLockToggle);
      recorder.reply.refine = controller->refinePending();
      recorder.reply.japanese = JapaneseModeActive(gEnvironment);
      if (gSettings.flag(Setting::kCheckForUpdates)) {  // turning it off takes the menu item away at once
        std::lock_guard update(gUpdateLock);
        recorder.reply.update = gUpdate;
      }
      reply = Protocol::WriteReply(recorder.reply, message.version);
    }
    if (showSettings) {
      auto now = std::chrono::steady_clock::now().time_since_epoch().count();
      auto last = gSettingsLaunched.load();
      if (now - last >= std::chrono::duration_cast<std::chrono::steady_clock::duration>(kSettingsInterval).count() &&
          gSettingsLaunched.compare_exchange_strong(last, now)) {
        LaunchSettings(ModuleDirectory(nullptr));
      }
    }
    DWORD written = 0;
    if (!WriteFile(pipe, reply.data(), static_cast<DWORD>(reply.size()), &written, nullptr)) break;
  }
  {
    std::lock_guard lock(gLock);
    if (recording || dictated) {  // the app went away while dictating
      Dictation::Shared().stop();
      gEnvironment.dictation = {};
    }
    controller.reset();
  }
  Panels::Hide(connection);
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
  static PSECURITY_DESCRIPTOR descriptor = [] {
    std::wstring sddl =
        L"D:(A;;GA;;;" + UserSid() + L")(A;;GA;;;SY)(A;;0x12019b;;;AC)(A;;0x12019b;;;S-1-15-2-2)S:(ML;;NW;;;LW)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr);
    return sd;
  }();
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
    for (char key : std::string("rup wu0 ")) key == ' ' ? composer.completeWithFirstTone() : composer.typeReadingKey(key);
    auto cp = env.mixedWords->matches("cp", "ㄓˊ");
    if (composer.text() != "今天") failure = "expected 今天, got " + composer.text();
    else if (cp.empty() || cp[0] != "CP值" || env.mixedWords->officialCase("chatgpt") != "ChatGPT") failure = "mixed words";
  }
  std::string result = failure.empty() ? "Project Key selftest OK (bigram=" + std::to_string(!!env.bigram) +
                                             ", chars=" + std::to_string(!!env.chars) + ", sentence=" + std::to_string(!!env.sentences) + ")\n"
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

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
  if (std::wstring_view(arguments) == L"--selftest") return SelfTest();
  std::wstring sid = UserSid();
  HANDLE instance = CreateMutexW(nullptr, TRUE, (L"Local\\ProjectKeyServer-" + sid).c_str());
  if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  // The installed models, or newer ones the settings app downloaded.
  if (!UseNewestModels()) {
    Log(L"cannot load data.txt");
    return 1;
  }
  if (!UserData().empty()) {
    KeepQwen3ASR(gSettings, [](int model) { return !NewestDownload(UserData() + Widen(SpeechFolder(model))).empty(); });
  }
  Dictation::Shared().turn(gSettings.flag(Setting::kDictation));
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
  gEnvironment.settings = &gSettings;
  gEnvironment.isEnglish = IsEnglish;
  gEnvironment.hintWindow = true;
  gFonts = std::make_unique<Layout::Fonts>();
  gEnvironment.columnsSpannedBy = [](const std::string& candidate) { return gFonts->ok() ? gFonts->span(Widen(candidate)) : 1; };
  ComPtr<ISpellCheckerFactory> spelling;
  if (SUCCEEDED(CoCreateInstance(__uuidof(SpellCheckerFactory), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&spelling)))) {
    spelling->CreateSpellChecker(L"en-US", &gSpellChecker);
  }
  std::thread(CheckForUpdates).detach();
  Panels::Start();
  // Starting up read the whole dictionary and much else once; typing reads back the little it needs.
  SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

  std::wstring name = PipeName();
  DWORD first = FILE_FLAG_FIRST_PIPE_INSTANCE;  // no one else may own the name
  for (;;) {
    HANDLE pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | first,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                   PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, PipeSecurity());
    if (pipe == INVALID_HANDLE_VALUE) {
      Log(L"cannot create " + name);
      return 1;
    }
    first = 0;
    if (!ConnectNamedPipe(pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
      CloseHandle(pipe);
      continue;
    }
    if (gConnections >= kMaxConnections) {
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
      Sleep(50);  // a client that keeps reconnecting does not keep this loop busy
      continue;
    }
    gConnections++;
    try {
      std::thread(Serve, pipe).detach();
    } catch (const std::system_error&) {  // out of threads: this client goes without, the others keep theirs
      gConnections--;
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
      Log(L"cannot start a thread for a connection");
    }
  }
  CloseHandle(instance);
  return 0;
}
