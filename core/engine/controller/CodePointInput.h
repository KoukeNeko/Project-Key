// State machine for Microsoft Bopomofo-compatible Unicode (`u) and Big5 (`b)
// hexadecimal code-point input (#319), owned by Controller.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "common/Client.h"
#include "common/Utf8.h"
#include "model/Big5.h"

namespace ProjectKey {

class CodePointInput {
 public:
  enum class Encoding { kUnicode, kBig5 };
  enum class Action { Update, Ignore, Cancel, Commit, Beep, PassThrough };

  explicit CodePointInput(Encoding encoding) : encoding_(encoding) {}

  std::string inlineText() const {
    return (encoding_ == Encoding::kUnicode ? "`u" : "`b") + keys_;
  }

  static bool IsValidUnicode(uint32_t cp) {
    if (cp < 0x20 || cp == 0x7F) return false;
    if (cp >= 0x80 && cp <= 0x9F) return false;
    if (cp >= 0xD800 && cp <= 0xDFFF) return false;
    return cp <= 0x10FFFF;
  }

  Action handle(const KeyEvent& event, std::string& committed) {
    committed.clear();
    if (event.key == Key::kEscape) return Action::Cancel;
    if (event.control || event.alt || event.win || event.dead) return Action::PassThrough;
    switch (event.key) {
      case Key::kBackspace:
        if (keys_.empty()) return Action::Cancel;
        keys_.pop_back();
        return Action::Update;
      case Key::kSpace:
        if (event.shift) return Action::PassThrough;
        [[fallthrough]];
      case Key::kReturn:
        if (std::string text = decoded(); !text.empty()) {
          committed = std::move(text);
          return Action::Commit;
        }
        return Action::Beep;
      case Key::kCharacter: {
        if (event.characters.size() != 1) return Action::Beep;
        char c = event.characters[0];
        if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
        const bool isHex = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
        if (!isHex || keys_.size() >= maxDigits()) return Action::Beep;
        keys_ += c;
        return Action::Update;
      }
      case Key::kTab:
      case Key::kLeft:
      case Key::kRight:
      case Key::kUp:
      case Key::kDown:
      case Key::kHome:
      case Key::kEnd:
      case Key::kPageUp:
      case Key::kPageDown:
      case Key::kForwardDelete:
        return Action::Ignore;
      default:
        return Action::Beep;
    }
  }

  std::optional<uint32_t> codePoint() const {
    if (keys_.empty()) return std::nullopt;
    const uint32_t value = parseHex();
    if (encoding_ == Encoding::kBig5) {
      if (keys_.size() != 4) return std::nullopt;
      const uint32_t cp = DecodeBig5(value);
      return cp ? std::optional<uint32_t>(cp) : std::nullopt;
    }
    return IsValidUnicode(value) ? std::optional<uint32_t>(value) : std::nullopt;
  }

  std::string decoded() const {
    const auto cp = codePoint();
    return cp ? EncodeUtf8(*cp) : std::string{};
  }

  void fillPanel(PanelContent& content) const {
    content.showsProof = true;
    if (keys_.empty()) {
      content.segments = {encoding_ == Encoding::kUnicode ? "Unicode  U+" : "Big5"};
      content.doubtful = {false};
      content.activeSegment = -1;
      content.caret = Utf16Length(content.segments[0]);
      content.keyHint = encoding_ == Encoding::kUnicode ? "輸入十六進位碼" : "輸入 4 位十六進位碼";
      return;
    }
    if (const auto cp = codePoint()) {
      std::string prefix = (encoding_ == Encoding::kUnicode ? "U+" : "Big5 ") + keys_ + "  ";
      std::string preview = EncodeUtf8(*cp);
      if (needsFrame(*cp)) preview = "「" + preview + "」";
      content.segments = {prefix, preview};
      content.doubtful = {false, false};
      content.activeSegment = 1;
      content.caret = Utf16Length(prefix) + Utf16Length(preview);
      content.keyHint = "Enter / Space 確認";
      return;
    }
    std::string header = (encoding_ == Encoding::kUnicode ? "U+" : "Big5 ") + keys_;
    const bool invalid = isInvalid();
    if (invalid) header += "  無效碼位";
    content.segments = {header};
    content.doubtful = {false};
    content.activeSegment = -1;
    content.caret = Utf16Length(header);
    content.keyHint = invalid ? "Backspace 修正"
                              : (encoding_ == Encoding::kBig5 ? "輸入 4 位十六進位碼" : "輸入十六進位碼");
  }

 private:
  size_t maxDigits() const { return encoding_ == Encoding::kBig5 ? 4 : 6; }

  uint32_t parseHex() const {
    uint32_t value = 0;
    for (char c : keys_) {
      value = (value << 4) | static_cast<uint32_t>(c <= '9' ? c - '0' : c - 'A' + 10);
    }
    return value;
  }

  bool isInvalid() const {
    if (keys_.empty()) return false;
    const uint32_t value = parseHex();
    if (encoding_ == Encoding::kBig5) return keys_.size() == 4 && DecodeBig5(value) == 0;
    if (value > 0x10FFFF) return true;
    return keys_.size() == 6 && !IsValidUnicode(value);
  }

  // Whitespace and zero-width format characters have no visible ink on their own; frame them in the preview.
  static bool needsFrame(uint32_t cp) {
    return cp == 0x20 || cp == 0xA0 || cp == 0x3000 || (cp >= 0x2000 && cp <= 0x200F) ||
           (cp >= 0x2028 && cp <= 0x202F) || (cp >= 0x2060 && cp <= 0x206F) || cp == 0xFEFF;
  }

  Encoding encoding_;
  std::string keys_;
};

}  // namespace ProjectKey
