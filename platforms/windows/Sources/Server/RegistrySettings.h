// The settings the engine reads, kept under HKCU\Software\ProjectKey.
#pragma once

#include <windows.h>

#include <array>
#include <mutex>
#include <optional>
#include <string>

#include "Common/DictationKey.h"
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
  std::string gameApps() const override { return RegistryText(kGameApps); }
  void setGameApps(const std::string& text) override {
    const std::wstring value = Widen(text);
    if (RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, Widen(kGameApps).c_str(), REG_SZ, value.c_str(),
                        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS) {
      OutputDebugStringW(L"Project Key: cannot save GameApps\n");
    }
  }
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

}  // namespace ProjectKey
