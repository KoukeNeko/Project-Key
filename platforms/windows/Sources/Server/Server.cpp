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
#include "Common/Layout.h"
#include "Common/Process.h"
#include "Common/Protocol.h"
#include "Common/Win.h"
#include "Server/Panels.h"
#ifdef PROJECTKEY_ADVANCED_MODEL
#include "speech/Microphone.h"
#include "speech/SpeechModel.h"
#endif
#include "controller/Controller.h"
#include "model/Models.h"
#include "common/Update.h"
#include "common/LearningFile.h"

using namespace ProjectKey;

namespace {

// A text setting under HKCU\Software\ProjectKey; empty when there is none.
std::string RegistryText(const char* name) {
  wchar_t text[256];
  DWORD size = sizeof(text);
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, Widen(name).c_str(), RRF_RT_REG_SZ, nullptr, text, &size) != ERROR_SUCCESS) {
    return {};
  }
  return Narrow(text);
}

// Settings as DWORD values under HKCU\Software\ProjectKey, named as on macOS.
// Cached in memory and invalidated via RegNotifyChangeKeyValue so keystrokes do zero registry opens.
class RegistrySettings : public Settings {
 public:
  RegistrySettings() {
    changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    reopen();
  }
  ~RegistrySettings() override {
    if (key_) RegCloseKey(key_);
    if (changed_) CloseHandle(changed_);
  }

  std::optional<DWORD> readDword(const wchar_t* name) const {
    DWORD value = 0, size = sizeof(value);
    if (key_) {
      if (RegGetValueW(key_, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
        return std::nullopt;
      }
      return value;
    }
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
      return std::nullopt;
    }
    return value;
  }

  void invalidate() const {
    std::lock_guard lock(cacheLock_);
    reopen();
  }

  std::optional<int> stored(Setting setting) const override {
    std::lock_guard lock(cacheLock_);
    if (!key_ || !notifyArmed_) {
      reopen();
    } else if (changed_ && WaitForSingleObject(changed_, 0) == WAIT_OBJECT_0) {
      // Reopen in case the registry key was deleted and recreated (e.g. Restore Defaults).
      reopen();
    }
    size_t idx = static_cast<size_t>(setting);
    if (notifyArmed_ && idx < cached_.size() && cached_[idx]) return values_[idx];
    std::optional<DWORD> raw = readDword(Widen(Name(setting)).c_str());
    std::optional<int> out;
    if (raw) {
      int value = static_cast<int>(*raw);
      if (setting == Setting::kEmojiList && value != 0) {
        DictationBinding emoji{kDefaultEmojiVk, kDefaultEmojiMods};
        if (std::optional<DWORD> vk = readDword(kEmojiKeyValue); vk && *vk != 0) emoji.vk = *vk;
        if (std::optional<DWORD> mods = readDword(kEmojiModifiersValue)) emoji.modifiers = *mods & kModMask;
        if (!IsDefaultEmojiHotkey(emoji)) value = 0;  // custom EmojiKey: ~ types ～ as normal punctuation
      }
      out = value;
    }
    if (notifyArmed_ && idx < cached_.size()) {
      cached_[idx] = true;
      values_[idx] = out;
    }
    return out;
  }
  std::string customSelectionKeys() const override { return RegistryText(kCustomSelectionKeys); }
  void set(Setting setting, int value) override {
    DWORD v = static_cast<DWORD>(value);
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, Widen(Name(setting)).c_str(), REG_DWORD, &v, sizeof(v));
    invalidate();
  }

 private:
  void reopen() const {
    cached_.fill(false);
    notifyArmed_ = false;
    if (key_) {
      RegCloseKey(key_);
      key_ = nullptr;
    }
    if (changed_) ResetEvent(changed_);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_READ, &key_) == ERROR_SUCCESS && changed_) {
      // Thread-agnostic so connection threads exiting never cancel the registry notification.
      if (RegNotifyChangeKeyValue(key_, FALSE, REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC, changed_, TRUE) ==
          ERROR_SUCCESS) {
        notifyArmed_ = true;
      }
    }
  }

  mutable std::mutex cacheLock_;
  mutable HKEY key_ = nullptr;
  HANDLE changed_ = nullptr;
  mutable bool notifyArmed_ = false;
  mutable std::array<bool, static_cast<size_t>(Setting::kCount)> cached_{};
  mutable std::array<std::optional<int>, static_cast<size_t>(Setting::kCount)> values_{};
};

// Records what the controller does as reply operations.
class Recorder : public Client {
 public:
  Protocol::Reply reply;
  std::string context;
  bool contextUnknown = false;  // as of the last key: a click or a timer has no context of its own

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
  bool knowsTextBeforeCaret() const override { return !contextUnknown; }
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
  return UseNewestModels(gEnvironment, Narrow(ModuleDirectory(nullptr)), UserData().empty() ? "" : Narrow(UserData() + L"models"));
}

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
    if (!model->load(Narrow(dir.wstring()), threads) || model->sampleRate() != kSpeechSampleRate) {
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

bool ExperimentFlag(const wchar_t* name) {
  DWORD value = 0, size = sizeof(value);
  return RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
         value == 1;
}

// One text service's end of the pipe: its controller, and what it has asked for that is still to come.
class Connection {
 public:
  explicit Connection(HANDLE pipe) : pipe_(pipe) {
    GetNamedPipeClientProcessId(pipe_, &clientProcess_);
    const std::wstring program = ClientProgram(pipe_);
    std::lock_guard lock(gLock);
    controller_ = std::make_unique<Controller>(gEnvironment, recorder_, plainApp_ && !HoldsSecrets(program));
    if (gEnvironment.refines->background()) controller_->requireSettledRefine(/*incremental=*/true);
    controller_->setApp(Narrow(program));
    if (IsChat(program)) controller_->setProfile(Composer::Profile::kChat);
    recorder_.dictateStep = [this](DictationStep step) { return dictate(step); };
  }

  ~Connection() {
    {
      std::lock_guard lock(gLock);
      if ((recording_ || dictated_) && dictatingConnection_ == connection_) {
        // Only stop global dictation if this connection still owns it.
        dictatingConnection_ = 0;
        Dictation::Shared().stop();
        gEnvironment.dictation = {};
      }
      controller_->finishReview(false);
      controller_.reset();
    }
    Panels::Hide(connection_);
  }

  void run() {
    std::string bytes;
    while (ReadMessage(pipe_, bytes)) {
      Protocol::Message message;
      if (!Protocol::ReadMessage(bytes, message)) break;
      std::string reply = answer(message);
      DWORD written = 0;
      if (!WriteFile(pipe_, reply.data(), static_cast<DWORD>(reply.size()), &written, nullptr)) break;
    }
  }

 private:
  using Clock = std::chrono::steady_clock;

  bool dictate(DictationStep step) {
    switch (step) {
      case DictationStep::kRecord:
#ifdef PROJECTKEY_ADVANCED_MODEL
        recordingModel_ = Dictation::Shared().selected();
        recording_ = Dictation::Shared().record(recordingModel_.model);
        if (recording_) dictatingConnection_ = connection_;
        return recording_;
#else
        return false;
#endif
      case DictationStep::kTranscribe:
        recording_ = false;
        dictatingConnection_ = connection_;
        dictated_ = std::make_shared<Dictation::Job>();
        dictated_->selection = std::exchange(recordingModel_, SpeechChoice{});
        dictated_->samples = Dictation::Shared().stop();
        dictated_->words = DictationWords(gEnvironment);
        Dictation::Shared().ask(dictated_);
        return true;
      case DictationStep::kCancel:
        recording_ = false;
        if (dictatingConnection_ == connection_) dictatingConnection_ = 0;
        Dictation::Shared().stop();
        dictated_.reset();  // its answer, if one comes, goes nowhere
        return true;
    }
    return false;
  }

  std::string answer(Protocol::Message& message) {
    std::string reply;
    showSettings_ = false;
    prefixTicket_ = 0;
    const auto received = trace_ ? Clock::now() : Clock::time_point{};
    Clock::time_point acquired{};
    {
      std::lock_guard lock(gLock);
      if (trace_) acquired = Clock::now();
      recorder_.reply = {};
      recorder_.context = message.context;
      if (message.type == Protocol::Request::kKeyDown) recorder_.contextUnknown = message.contextUnknown;
      controller_->setDeferredRerank(message.refines);
      if (message.type != Protocol::Request::kRefine && message.type != Protocol::Request::kPlace &&
          message.type != Protocol::Request::kState) awaitingRefine_ = false;
      handle(message);
      if (message.version >= Protocol::kFirstFramed) {
        for (const Protocol::Operation& o : recorder_.reply.operations) {
          if (Panels::IsWindowOperation(o.op)) {
            if (unplaced_.size() >= 64) unplaced_.erase(unplaced_.begin());
            unplaced_.push_back(o);
          }
        }
      }
      fillState(message.type);
      reply = Protocol::WriteReply(recorder_.reply, message.version);
    }
    // Only the deferred request can yield to the first batch. Never hold gLock
    // while waiting, and never retry the wait on a timer poll.
    if (prefixTicket_) gEnvironment.refines->waitForPrefix(prefixTicket_);
    if (trace_ && (message.type == Protocol::Request::kKeyDown || message.type == Protocol::Request::kRefine)) {
      traceTimes(message, received, acquired);
    }
    if (showSettings_) OpenSettings();
    return reply;
  }

  void handle(Protocol::Message& message) {
    switch (message.type) {
      case Protocol::Request::kKeyDown:
        if (message.reviewable) {
          recorder_.reply.handled = controller_->handleReviewableCommit(message.key);
          recorder_.reply.reviewText = controller_->reviewText();
        } else recorder_.reply.handled = controller_->handleKey(message.key);
        break;
      case Protocol::Request::kReview:
        recorder_.reply.handled = controller_->reviewKey(message.key, recorder_.reply.replacement);
        break;
      case Protocol::Request::kFinishReview:
        controller_->finishReview(message.down);
        break;
      case Protocol::Request::kShift:
        controller_->setCapsLock(message.key.capsLock);
        controller_->handleShift(message.down, Protocol::ShiftSide(message.key));
        break;
      case Protocol::Request::kCapsLock:
        controller_->handleCapsLock(message.key.capsLock);
        break;
      case Protocol::Request::kOtherModifier: controller_->handleOtherModifier(); break;
      case Protocol::Request::kDeactivate:
        unplaced_.clear();
        controller_->deactivate();
        break;
      case Protocol::Request::kReset:
        unplaced_.clear();
        controller_->reset();
        break;
      case Protocol::Request::kClearChoices:
        if (FromSettings(pipe_)) ClearChoices(gEnvironment);
        break;
      case Protocol::Request::kReloadModels:
      case Protocol::Request::kReloadSpeech:
        if (!FromSettings(pipe_)) break;
        gSettings.invalidate();
        // Reads every model again under gLock, which holds up typing in every app.
        if (message.type == Protocol::Request::kReloadModels && !UseNewestModels()) Log(L"cannot load the downloaded models");
        Dictation::Shared().reload(gSettings.flag(Setting::kDictation));  // after the speech model was downloaded or removed, or dictation toggled
        break;
      case Protocol::Request::kDictationKey: dictationKey(message.down); break;
      case Protocol::Request::kDictated: tickDictation(); break;
      case Protocol::Request::kPause:
      case Protocol::Request::kRanked:
        break;  // retired: leaving both unhandled tells older text services to stop asking
      case Protocol::Request::kToggleMode: controller_->toggleMode(); break;
      case Protocol::Request::kOpen: controller_->setOpen(message.down); break;
      case Protocol::Request::kToggleSimplified:
        // The shortcut or 簡體中文 is off: the app's Ctrl+Shift+F.
        if (message.down && !(SwitchesScript(gSettings) && gSettings.flag(Setting::kSimplifiedToggle))) break;
        controller_->toggleSimplified();
        recorder_.reply.handled = true;
        break;
      case Protocol::Request::kToggleFullWidth: controller_->toggleFullWidth(); break;
      case Protocol::Request::kToggleKeyboard: Panels::ToggleKeyboard(gSettings.get(Setting::kKeyboardLayout) >= 5); break;
      case Protocol::Request::kClickCandidate: controller_->clickCandidate(message.row, message.index); break;
      case Protocol::Request::kToggleGrid: controller_->toggleGrid(); break;
      case Protocol::Request::kScrollCandidates: controller_->scrollCandidates(message.row); break;
      case Protocol::Request::kShowMode:
        controller_->setCapsLock(message.key.capsLock);
        controller_->showMode();
        Dictation::Shared().turn(gSettings.flag(Setting::kDictation));  // turned on or off in the settings since
        break;
      case Protocol::Request::kShowSettings:
        showSettings_ = true;  // rate-limited by kSettingsInterval; needed from sandboxed apps too
        break;
      case Protocol::Request::kState: break;
      case Protocol::Request::kPlace: place(message.place); break;
      case Protocol::Request::kHideWindows:
        unplaced_.clear();
        Panels::Hide(connection_);
        break;
      case Protocol::Request::kRefine: refine(message.pollsRefine); break;
    }
  }

  void dictationKey(bool down) {
    // A sandboxed app has no microphone permission of its own, so it cannot have the server record for it.
    if (!kDictates || !plainApp_ || !gSettings.flag(Setting::kDictation)) {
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

  void tickDictation() {
    DictationState::Phase phase = gEnvironment.dictation.phase;
    // Another app's press may have ended this one's recording.
    recording_ = recording_ && (phase == DictationState::kHolding || phase == DictationState::kHandsFree);
    if (recording_) controller_->dictationTick(Dictation::Shared().level());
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

  // Shows what the replies since the last one put on the windows, where the app says.
  void place(Protocol::Place& place) {
    // Clicks and window ownership must belong to the app at the other end of the pipe.
    DWORD owner = 0;
    HWND clicks = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.clicks));
    if (clicks && (!GetWindowThreadProcessId(clicks, &owner) || owner != clientProcess_)) place.clicks = 0;
    HWND target = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.window));
    if (target) {
      DWORD targetPid = 0;
      if (!GetWindowThreadProcessId(target, &targetPid) || targetPid != clientProcess_) {
        unplaced_.clear();
        Panels::Hide(connection_);
        return;
      }
      place.window = reinterpret_cast<uintptr_t>(GetAncestor(target, GA_ROOT));
    } else if (!plainApp_) {
      // A sandboxed app without a verified own HWND cannot place topmost overlays arbitrarily.
      unplaced_.clear();
      Panels::Hide(connection_);
      return;
    }
    Panels::Place(connection_, std::exchange(unplaced_, {}), place, gSettings.get(Setting::kAppearance),
                  gSettings.get(Setting::kThemeColor), static_cast<uint32_t>(gSettings.get(Setting::kCustomThemeColor)));
  }

  void refine(bool polls) {
    // A displaced poll must not requeue and evict another connection's newer job.
    if (polls && (awaitingRefine_ || controller_->refining())) {
      awaitingRefine_ = controller_->pollRefine();
    } else if (controller_->canRefine()) {
      controller_->refine(!polls);
      awaitingRefine_ = controller_->refining();
      prefixTicket_ = controller_->prefixTicket();
    }
  }

  // What every reply tells of the settings and modes.
  void fillState(Protocol::Request type) {
    if (!gSettings.flag(Setting::kEnglishMode)) gEnvironment.englishMode = false;
    recorder_.reply.englishMode = EnglishModeActive(gEnvironment);
    recorder_.reply.widthOffered = gSettings.flag(Setting::kFullWidthToggle);
    recorder_.reply.fullWidth = gEnvironment.fullWidth;
    recorder_.reply.simplified = WritesSimplified(gEnvironment);
    recorder_.reply.simplifiedOffered = SwitchesScript(gSettings);
    recorder_.reply.romanized = RomanizationOf(KeyboardLayoutInUse(gEnvironment)) != Romanization::kNone;
    recorder_.reply.appearance = gSettings.get(Setting::kAppearance);
    recorder_.reply.themeColor = gSettings.get(Setting::kThemeColor);
    recorder_.reply.customThemeColor = static_cast<uint32_t>(gSettings.get(Setting::kCustomThemeColor));
    recorder_.reply.capsLockSwitch = SwitchesMode(gSettings, Setting::kCapsLockToggle);
    recorder_.reply.refine = type == Protocol::Request::kRefine ? awaitingRefine_ : controller_->canRefine();
    recorder_.reply.japanese = JapaneseModeActive(gEnvironment);
    if (gSettings.flag(Setting::kCheckForUpdates)) {  // turning it off takes the menu item away at once
      std::lock_guard update(gUpdateLock);
      recorder_.reply.update = gUpdate;
    }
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

  static inline std::atomic<uint64_t> nextConnection_{1};
  static inline SpeechChoice recordingModel_;  // shared like the microphone, protected by gLock
  static inline uint64_t dictatingConnection_ = 0;  // protected by gLock
  const HANDLE pipe_;
  const bool trace_ = ExperimentFlag(L"TraceRefine");
  const bool plainApp_ = FromPlainApp(pipe_);
  const uint64_t connection_ = nextConnection_++;
  ULONG clientProcess_ = 0;
  Recorder recorder_;
  std::unique_ptr<Controller> controller_;
  std::shared_ptr<Dictation::Job> dictated_;  // what it recorded, while it is transcribed
  bool recording_ = false;                    // the microphone is this connection's
  // Text services of version 5 on leave the windows to the server (Panels): what a reply shows waits
  // here for the kPlace that says where.
  std::vector<Protocol::Operation> unplaced_;
  bool awaitingRefine_ = false;
  // What the message being answered asks for once gLock is released.
  bool showSettings_ = false;
  uint64_t prefixTicket_ = 0;
};

void Serve(HANDLE pipe) {
  PrioritizeTypingThread();
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  Connection(pipe).run();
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
  // The pool a key's sentence model waits on, as the thread that waits.
  const bool backgroundRefine = ExperimentFlag(L"BackgroundRefine");
  SentenceModel::SetWorkerStart(PrioritizeTypingThread, backgroundRefine);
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
                           name == "japanese-phrases.txt" ? "日文自訂詞" :
                           name == "japanese-exclude-phrases.txt" ? "日文排除詞" : "學習紀錄";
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
    for (const auto& path : {gEnvironment.userPhrasesPath, ExcludedPhrasesPath(gEnvironment),
                             JapanesePhrasesPath(gEnvironment), JapaneseExcludedPath(gEnvironment)}) {
      if (!LearningFile::Read(path, data, true, LearningFile::Format::Phrases)) Log(L"Cannot load protected phrase file");
    }
    if (!LearningFile::Read(Narrow(UserData() + L"typing-stats.txt"), data, true, LearningFile::Format::Statistics))
      Log(L"Cannot load protected typing statistics");
  }
  gEnvironment.settings = &gSettings;
  gEnvironment.systemSwitch = true;  // Ctrl+Space (Protocol::Request::kOpen)
  // The owning pipe delivers under gLock with its Recorder active.
  if (backgroundRefine) gEnvironment.refines->setPost([] {});
  Dictation::Shared().turn(gSettings.flag(Setting::kDictation));
  gEnvironment.hintWindow = true;
  gFonts = std::make_unique<Layout::Fonts>();
  gEnvironment.columnsSpannedBy = [](const std::string& candidate) { return gFonts->ok() ? gFonts->span(candidate) : 1; };
  std::thread(CheckForUpdates).detach();
  // Starting up read the whole dictionary and much else once; typing reads back the little it needs.
  SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

  SECURITY_ATTRIBUTES* security = PipeSecurity();
  if (!security) {
    Log(L"cannot build pipe security descriptor");
    return 1;
  }
  std::wstring name = PipeName();
  DWORD first = FILE_FLAG_FIRST_PIPE_INSTANCE;  // no one else may own the name
  for (;;) {
    HANDLE pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | first,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                   PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, security);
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
