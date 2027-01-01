// Windows reports AltGr (and Ctrl+Alt on layouts with an AltGr layer) with both Ctrl and Alt down.
// When ToUnicodeEx resolves that chord to printable text, the modifiers were consumed by the layout
// to produce the character (matching Linux's ISO_Level3_Shift), not a shortcut for the app.
#pragma once

#include <string_view>

#include "common/Client.h"
#include "common/Utf8.h"

namespace ProjectKey {

inline bool IsPrintableLayoutText(std::string_view text) {
  if (text.empty()) return false;
  for (size_t i = 0; i < text.size();) {
    char32_t cp = NextCodePoint(text, i);
    if (cp < 0x20 || cp == 0x7f || (cp >= 0x80 && cp <= 0x9f)) return false;
  }
  return true;
}

inline void NormalizeWindowsAltGr(KeyEvent& event) {
  if (event.key == Key::kCharacter && event.control && event.alt && !event.win && !event.dead &&
      IsPrintableLayoutText(event.characters)) {
    event.control = false;
    event.alt = false;
  }
}

}  // namespace ProjectKey
