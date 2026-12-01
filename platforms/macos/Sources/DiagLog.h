// Privacy-by-design in-memory diagnostic ring buffer.
// Records ONLY monotonic timestamps, closed event enums, and sanitized app bundle identifiers:
// structurally incapable of storing user text, compositions, candidates, or keycodes.
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>

namespace ProjectKey {

enum class DiagEvent : uint8_t {
  kActivate,
  kDeactivate,
  kModeToggle,
  kShiftToggle,
  kPrivacyPause,
  kPrivacyResume,
  kProfileChat,
  kProfileFormal,
  kReloadModels,
  kSelfTest,
};

inline const char* DiagEventName(DiagEvent event) {
  switch (event) {
    case DiagEvent::kActivate: return "activate";
    case DiagEvent::kDeactivate: return "deactivate";
    case DiagEvent::kModeToggle: return "mode_toggle";
    case DiagEvent::kShiftToggle: return "shift_toggle";
    case DiagEvent::kPrivacyPause: return "privacy_pause";
    case DiagEvent::kPrivacyResume: return "privacy_resume";
    case DiagEvent::kProfileChat: return "profile_chat";
    case DiagEvent::kProfileFormal: return "profile_formal";
    case DiagEvent::kReloadModels: return "reload_models";
    case DiagEvent::kSelfTest: return "selftest";
  }
  return "unknown";
}

class DiagLog {
 public:
  static constexpr size_t kCapacity = 256;
  static constexpr size_t kMaxBundleChars = 64;

  struct Entry {
    int64_t timestampMs = 0;
    DiagEvent event = DiagEvent::kActivate;
    std::string bundleId;  // sanitized ASCII reverse-DNS only
  };

  static DiagLog& Shared() {
    static DiagLog log;
    return log;
  }

  void record(DiagEvent event, std::string_view rawBundleId = "") {
    std::lock_guard<std::mutex> lock(mutex_);
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    ring_[head_] = {ms, event, SanitizeBundleId(rawBundleId)};
    head_ = (head_ + 1) % kCapacity;
    if (count_ < kCapacity) count_++;
  }

  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    head_ = 0;
    count_ = 0;
  }

  size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
  }

  std::string formatReport() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ostringstream out;
    size_t start = count_ == kCapacity ? head_ : 0;
    for (size_t i = 0; i < count_; i++) {
      const Entry& entry = ring_[(start + i) % kCapacity];
      out << entry.timestampMs << '\t' << DiagEventName(entry.event);
      if (!entry.bundleId.empty()) out << '\t' << entry.bundleId;
      out << '\n';
    }
    return out.str();
  }

 private:
  // Keeps only safe reverse-DNS ASCII characters ([A-Za-z0-9._-]); strips anything else.
  static std::string SanitizeBundleId(std::string_view raw) {
    std::string safe;
    safe.reserve(std::min(raw.size(), kMaxBundleChars));
    for (char c : raw) {
      if (safe.size() >= kMaxBundleChars) break;
      bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '.' || c == '-' || c == '_';
      if (allowed) safe += c;
    }
    return safe;
  }

  mutable std::mutex mutex_;
  std::array<Entry, kCapacity> ring_{};
  size_t head_ = 0;
  size_t count_ = 0;
};

}  // namespace ProjectKey
