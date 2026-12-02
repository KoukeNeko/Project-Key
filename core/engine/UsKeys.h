// The keys by their place on the keyboard. Every Zhuyin layout is drawn on a US keyboard, so the
// platforms name a key by where it is, its PC scan code (set 1, which Linux's evdev codes are for
// these keys), whatever the system's own layout types there.
#pragma once

#include <string>

namespace ProjectKey {

// What the key at the scan code types on a US keyboard, with Shift, and Caps Lock for the letters;
// empty for a key that is none of the main block's letters, digits and punctuation.
inline std::string UsCharacter(unsigned scanCode, bool shift, bool capsLock) {
  static constexpr char kPlain[] = "  1234567890-=  qwertyuiop[]  asdfghjkl;'` \\zxcvbnm,./";
  static constexpr char kShifted[] = "  !@#$%^&*()_+  QWERTYUIOP{}  ASDFGHJKL:\"~ |ZXCVBNM<>?";
  static_assert(sizeof(kPlain) == sizeof(kShifted));
  if (scanCode >= sizeof(kPlain) - 1 || kPlain[scanCode] == ' ') return {};
  char plain = kPlain[scanCode];
  bool upper = plain >= 'a' && plain <= 'z' ? shift != capsLock : shift;
  return std::string(1, upper ? kShifted[scanCode] : plain);
}

}  // namespace ProjectKey
