// What answers one text service: its controller, the replies it records and the windows they show.
// Shared by the server, one Session per pipe connection, and by ProjectKeySecure.dll, which runs
// one inside the app on the secure desktop, where no server can be reached.
#pragma once

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Common/DictationKey.h"
#include "Common/Layout.h"
#include "Common/Protocol.h"
#include "Common/Win.h"
#include "controller/Controller.h"

namespace ProjectKey {

// A text setting under HKCU\Software\ProjectKey; empty when there is none.
std::string RegistryText(const char* name);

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

// The parts of the environment both hosts set the same way.
void ConfigureEnvironment(Environment& environment, Settings& settings, Layout::Fonts& fonts);

class Session {
 public:
  // `lock` guards `environment`, shared by every Session, and is held for each request.
  Session(Environment& environment, Settings& settings, std::mutex& lock, DWORD clientProcess, bool plainApp, bool learns,
          const std::string& program);
  virtual ~Session();

  // The reply to one request, serialized.
  std::string answer(Protocol::Message& message);

 protected:
  // Carries out one request, with `lock_` held; a host overrides it for the requests only it serves.
  virtual void handle(Protocol::Message& message);
  // What only this host adds to every reply, with `lock_` held.
  virtual void fillHostState(Protocol::Reply&) {}

  Environment& environment_;
  Settings& settings_;
  std::mutex& lock_;
  const DWORD clientProcess_;
  const bool plainApp_;
  const uint64_t connection_;
  Recorder recorder_;
  std::unique_ptr<Controller> controller_;
  bool awaitingRefine_ = false;

 private:
  void place(Protocol::Place& place);
  void refine(bool polls);
  void fillState(Protocol::Request type);

  static inline std::atomic<uint64_t> nextConnection_{1};
  // Text services of version 5 on leave the windows to the host (Panels): what a reply shows waits
  // here for the kPlace that says where.
  std::vector<Protocol::Operation> unplaced_;
  uint64_t prefixTicket_ = 0;
};

}  // namespace ProjectKey
