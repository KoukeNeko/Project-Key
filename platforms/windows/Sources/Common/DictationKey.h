// Dictation hotkey bindings, virtual-key normalization, and modifier matching shared by the
// Windows text service and tests.
#pragma once

#include <cstdint>

namespace ProjectKey {

constexpr uint32_t kModControl = 1u << 0;
constexpr uint32_t kModAlt = 1u << 1;
constexpr uint32_t kModShift = 1u << 2;
constexpr uint32_t kModWin = 1u << 3;
constexpr uint32_t kModMask = kModControl | kModAlt | kModShift;
constexpr uint32_t kOcrModMask = kModControl | kModAlt | kModShift | kModWin;

constexpr uint32_t kDefaultDictationVk = 0xA5;  // VK_RMENU
constexpr uint32_t kDefaultSimplifiedVk = 'F';
constexpr uint32_t kDefaultSimplifiedMods = kModControl | kModShift;
constexpr uint32_t kDefaultEmojiVk = 0xC0;  // VK_OEM_3 (~)
constexpr uint32_t kDefaultEmojiMods = kModShift;
constexpr uint32_t kDefaultOcrVk = 'O';
constexpr uint32_t kDefaultOcrMods = kModControl | kModShift;
constexpr uint32_t kDummyMenuCancelVk = 0xFF;   // cancels lone-Alt menu activation after eating Alt+<key>

constexpr const wchar_t* kDictationKeyValue = L"DictationKey";
constexpr const wchar_t* kDictationModifiersValue = L"DictationModifiers";
constexpr const wchar_t* kSimplifiedKeyValue = L"SimplifiedKey";
constexpr const wchar_t* kSimplifiedModifiersValue = L"SimplifiedModifiers";
constexpr const wchar_t* kEmojiKeyValue = L"EmojiKey";
constexpr const wchar_t* kEmojiModifiersValue = L"EmojiModifiers";
constexpr const wchar_t* kOcrKeyValue = L"OcrKey";
constexpr const wchar_t* kOcrModifiersValue = L"OcrModifiers";
constexpr const wchar_t* kRecordingKeyProp = L"ProjectKeyRecordingKey";

struct DictationBinding {
  uint32_t vk = kDefaultDictationVk;
  uint32_t modifiers = 0;
};

struct ModifierKeys {
  bool lctrl = false;
  bool rctrl = false;
  bool lalt = false;
  bool ralt = false;
  bool lshift = false;
  bool rshift = false;
  bool win = false;
};

inline bool IsModifierVk(uint32_t vk) {
  return (vk >= 0x10 && vk <= 0x12) || (vk >= 0x5B && vk <= 0x5C) || (vk >= 0xA0 && vk <= 0xA5);
}

inline uint32_t ResolveVirtualKey(uint32_t vk, uint32_t scanCode, bool extended, bool rshiftDown = false, bool lshiftDown = false) {
  switch (vk) {
    case 0x12:  // VK_MENU
      return extended ? 0xA5u : 0xA4u;
    case 0x11:  // VK_CONTROL
      return extended ? 0xA3u : 0xA2u;
    case 0x10:  // VK_SHIFT
      if (scanCode == 0x36) return 0xA1u;
      if (scanCode == 0x2A) return 0xA0u;
      return (rshiftDown && !lshiftDown) ? 0xA1u : 0xA0u;
    default:
      return vk;
  }
}

inline uint32_t CurrentModMask(const ModifierKeys& mods) {
  return ((mods.lctrl || mods.rctrl) ? kModControl : 0u) |
         ((mods.lalt || mods.ralt) ? kModAlt : 0u) |
         ((mods.lshift || mods.rshift) ? kModShift : 0u);
}

inline bool IsDefaultEmojiHotkey(DictationBinding binding) {
  return binding.vk == kDefaultEmojiVk && (binding.modifiers & kModMask) == kDefaultEmojiMods;
}

inline bool MatchesShortcut(DictationBinding binding, uint32_t resolvedVk, const ModifierKeys& mods) {
  if (binding.vk == 0 || mods.win || IsModifierVk(binding.vk) || resolvedVk != binding.vk) return false;
  return CurrentModMask(mods) == (binding.modifiers & kModMask);
}

inline bool MatchesDictationDown(DictationBinding binding, uint32_t resolvedVk, const ModifierKeys& mods) {
  if (binding.vk == 0 || mods.win) return false;
  uint32_t wantMods = binding.modifiers & kModMask;
  if (wantMods == 0) {
    switch (binding.vk) {
      case 0xA5:  // VK_RMENU (also leaves AltGr alone because !mods.lctrl)
        return resolvedVk == 0xA5u && !mods.lalt && !mods.lctrl && !mods.rctrl && !mods.lshift && !mods.rshift;
      case 0xA4:  // VK_LMENU
        return resolvedVk == 0xA4u && !mods.ralt && !mods.lctrl && !mods.rctrl && !mods.lshift && !mods.rshift;
      case 0x12:  // VK_MENU
        return (resolvedVk == 0xA4u || resolvedVk == 0xA5u) && !mods.lctrl && !mods.rctrl && !mods.lshift && !mods.rshift;
      case 0xA3:  // VK_RCONTROL
        return resolvedVk == 0xA3u && !mods.lctrl && !mods.lalt && !mods.ralt && !mods.lshift && !mods.rshift;
      case 0xA2:  // VK_LCONTROL
        return resolvedVk == 0xA2u && !mods.rctrl && !mods.lalt && !mods.ralt && !mods.lshift && !mods.rshift;
      case 0x11:  // VK_CONTROL
        return (resolvedVk == 0xA2u || resolvedVk == 0xA3u) && !mods.lalt && !mods.ralt && !mods.lshift && !mods.rshift;
      case 0xA1:  // VK_RSHIFT
        return resolvedVk == 0xA1u && !mods.lshift && !mods.lctrl && !mods.rctrl && !mods.lalt && !mods.ralt;
      case 0xA0:  // VK_LSHIFT
        return resolvedVk == 0xA0u && !mods.rshift && !mods.lctrl && !mods.rctrl && !mods.lalt && !mods.ralt;
      case 0x10:  // VK_SHIFT
        return (resolvedVk == 0xA0u || resolvedVk == 0xA1u) && !mods.lctrl && !mods.rctrl && !mods.lalt && !mods.ralt;
      default:
        return resolvedVk == binding.vk && !mods.lctrl && !mods.rctrl && !mods.lalt && !mods.ralt && !mods.lshift && !mods.rshift;
    }
  }
  if (IsModifierVk(binding.vk) || resolvedVk != binding.vk) return false;
  return CurrentModMask(mods) == wantMods;
}

inline bool MatchesDictationUp(uint32_t heldVk, uint32_t resolvedVk) {
  return heldVk != 0 && resolvedVk == heldVk;
}

}  // namespace ProjectKey
