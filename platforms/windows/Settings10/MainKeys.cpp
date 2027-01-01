// The buttons that record a shortcut: pressed, they take the next key or combination, which the
// text service lets through while the window has kRecordingKeyProp (TextService.cpp).
#include "Main.h"

#include <set>

#include "Common/DictationKey.h"

namespace ProjectKey::Settings10 {

namespace {

using Controls::Primitives::ToggleButton;

// The thread's or low-level keyboard hook while a button records; the recorder says whether it took the key.
HHOOK gHook = nullptr;
HWND gRecordedHwnd = nullptr;
std::function<bool(int rawVk, uint32_t scan, bool extended, bool up, bool repeat)> gRecorder;

LRESULT CALLBACK RecordHook(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && gRecorder) {
    bool up = (lParam & (1u << 31)) != 0;
    bool repeat = !up && ((lParam & (1 << 30)) != 0);
    bool extended = (lParam & (1 << 24)) != 0;
    if (gRecorder(static_cast<int>(wParam), static_cast<uint32_t>((lParam >> 16) & 0xFF), extended, up, repeat)) return 1;
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK RecordLowLevelHook(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && gRecorder && gRecordedHwnd && GetForegroundWindow() == gRecordedHwnd) {
    bool down = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
    bool up = wParam == WM_KEYUP || wParam == WM_SYSKEYUP;
    if (down || up) {
      const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
      if (gRecorder(static_cast<int>(info->vkCode), info->scanCode, (info->flags & LLKHF_EXTENDED) != 0, up, false)) return 1;
    }
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

bool IsModifier(int vk, bool allowWin = false) {
  return (vk >= VK_LSHIFT && vk <= VK_RMENU) || (allowWin && (vk == VK_LWIN || vk == VK_RWIN));
}

int ModifiersFrom(const std::set<int>& held) {
  int mods = 0;
  if (held.contains(VK_LCONTROL) || held.contains(VK_RCONTROL)) mods |= kModControl;
  if (held.contains(VK_LMENU) || held.contains(VK_RMENU)) mods |= kModAlt;
  if (held.contains(VK_LSHIFT) || held.contains(VK_RSHIFT)) mods |= kModShift;
  if (held.contains(VK_LWIN) || held.contains(VK_RWIN)) mods |= kModWin;
  return mods;
}

int CurrentModifiers(bool includeWin = false) {
  int mods = 0;
  if (GetKeyState(VK_CONTROL) & 0x8000) mods |= kModControl;
  if (GetKeyState(VK_MENU) & 0x8000) mods |= kModAlt;
  if (GetKeyState(VK_SHIFT) & 0x8000) mods |= kModShift;
  if (includeWin && ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000))) mods |= kModWin;
  return mods;
}

bool IsAcceptable(int vk, int mods, bool allowLoneModifier, bool allowGlobalKeys = false) {
  // Caps Lock still locks, and may switch 中/英.
  if (vk == 0 || vk == VK_CAPITAL || vk == VK_PACKET || vk == 0xFF) return false;
  if (vk == VK_SNAPSHOT) return allowGlobalKeys;
  if ((vk >= VK_SHIFT && vk <= VK_MENU) || vk == VK_LWIN || vk == VK_RWIN || IsModifier(vk, allowGlobalKeys)) return false;
  if (mods == kModAlt && (vk == VK_F4 || vk == VK_TAB || vk == VK_ESCAPE)) return false;  // Windows' own
  if (mods & (kModControl | kModAlt | (allowGlobalKeys ? kModWin : 0))) return true;
  // Shift with punctuation, as Shift+` is the emoji key; classify the shifted character so German
  // Shift+ß (?) is allowed while Shift+Ö/Ä/Ü stay rejected.
  if (!allowLoneModifier && mods == kModShift && ((vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_8) || vk == VK_OEM_102)) {
    BYTE state[256]{};
    state[VK_SHIFT] = 0x80;
    wchar_t buf[8]{};
    UINT scan = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    int len = ToUnicodeEx(static_cast<UINT>(vk), scan, state, buf, 8, 4, GetKeyboardLayout(0));
    wchar_t ch = (len != 0 && buf[0]) ? buf[0] : static_cast<wchar_t>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_CHAR) & 0x7FFF);
    if (!ch || !iswalpha(static_cast<wint_t>(ch))) return true;
  }
  return (vk >= VK_F1 && vk <= VK_F24) || vk == VK_APPS || vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME || vk == VK_END ||
         vk == VK_PRIOR || vk == VK_NEXT || vk == VK_SCROLL || vk == VK_PAUSE || vk == VK_NUMLOCK ||
         (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2);
}

std::wstring ModifiersPrefix(int mods) {
  std::wstring text;
  if (mods & kModControl) text += L"Ctrl+";
  if (mods & kModAlt) text += L"Alt+";
  if (mods & kModShift) text += L"Shift+";
  if (mods & kModWin) text += L"Win+";
  return text;
}

std::wstring KeyName(int vk) {
  auto side = [](const char* which, const wchar_t* key) { return std::wstring(Tr(which)) + key; };
  switch (vk) {
    case VK_RMENU: return side("右 ", L"Alt");
    case VK_LMENU: return side("左 ", L"Alt");
    case VK_MENU: return L"Alt";
    case VK_RCONTROL: return side("右 ", L"Ctrl");
    case VK_LCONTROL: return side("左 ", L"Ctrl");
    case VK_CONTROL: return L"Ctrl";
    case VK_RSHIFT: return side("右 ", L"Shift");
    case VK_LSHIFT: return side("左 ", L"Shift");
    case VK_SHIFT: return L"Shift";
    case VK_APPS: return std::wstring(Tr("選單鍵"));
    case VK_SNAPSHOT: return L"Print Screen";
    case VK_INSERT: return L"Insert";
    case VK_DELETE: return L"Delete";
    case VK_HOME: return L"Home";
    case VK_END: return L"End";
    case VK_PRIOR: return L"Page Up";
    case VK_NEXT: return L"Page Down";
    case VK_SCROLL: return L"Scroll Lock";
    case VK_PAUSE: return L"Pause";
    case VK_CAPITAL: return L"Caps Lock";
    case VK_NUMLOCK: return L"Num Lock";
    case VK_SPACE: return L"Space";
    case VK_TAB: return L"Tab";
    case VK_RETURN: return L"Enter";
    case VK_BACK: return L"Backspace";
    case VK_ESCAPE: return L"Esc";
    case VK_LEFT: return L"←";
    case VK_UP: return L"↑";
    case VK_RIGHT: return L"→";
    case VK_DOWN: return L"↓";
    case VK_MULTIPLY: return L"Num *";
    case VK_ADD: return L"Num +";
    case VK_SUBTRACT: return L"Num -";
    case VK_DECIMAL: return L"Num .";
    case VK_DIVIDE: return L"Num /";
  }
  if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
  if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::wstring(1, static_cast<wchar_t>(vk));
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Num " + std::to_wstring(vk - VK_NUMPAD0);
  UINT character = MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) & 0x7FFF;
  if (character > L' ' && !iswcntrl(static_cast<wint_t>(character))) return std::wstring(1, static_cast<wchar_t>(character));
  if (UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) {
    LONG lParam = static_cast<LONG>(scan << 16);
    bool extended = (vk >= VK_PRIOR && vk <= VK_DELETE) || vk == VK_APPS || vk == VK_DIVIDE || vk == VK_NUMLOCK || vk == VK_RCONTROL ||
                    vk == VK_RMENU || (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2);
    if (extended) lParam |= 1 << 24;
    wchar_t name[64];
    if (GetKeyNameTextW(lParam, name, 64) > 0) return name;
  }
  wchar_t hex[8];
  swprintf_s(hex, L"0x%02X", vk);
  return hex;
}

}  // namespace

std::wstring FormatHotkey(int vk, int mods) {
  if (vk == VK_OEM_3 && mods == kModShift) return L"~";
  return ModifiersPrefix(mods) + KeyName(vk);
}

void SettingsWindow::StopKeyRecording() {
  if (stopRecording_) stopRecording_();
}

std::function<void()> SettingsWindow::BindHotkey(ToggleButton button, const wchar_t* keyValue, const wchar_t* modsValue, int defaultVk,
                                                 int defaultMods, bool allowLoneModifier, std::function<void()> changed,
                                                 bool allowGlobalKeys) {
  struct State {
    int vk, mods;
    bool recording = false, updating = false;
    std::set<int> held;
    int pendingModifier = 0;  // a lone modifier pressed, which is the key once released alone
  };
  const int modMask = static_cast<int>(allowGlobalKeys ? kOcrModMask : kModMask);
  auto state = std::make_shared<State>();
  state->vk = Read(keyValue, defaultVk);
  if (state->vk == 0) state->vk = defaultVk;
  state->mods = Read(modsValue, defaultMods) & modMask;
  HWND window = hwnd;
  // The key the button shows, unchecked, and changed when it is the button's checking that changes.
  auto setButton = [button, state](bool checked, const std::wstring& text) {
    state->updating = true;
    button.IsChecked(checked);
    button.Content(box_value(text));
    state->updating = false;
  };
  auto unhook = [state, window] {
    if (gHook) UnhookWindowsHookEx(gHook);
    gHook = nullptr;
    gRecordedHwnd = nullptr;
    RemovePropW(window, kRecordingKeyProp);
    state->recording = false;
    state->held.clear();
    state->pendingModifier = 0;
  };
  auto stop = [state, unhook, setButton] {
    if (!state->recording) return;
    unhook();
    setButton(false, FormatHotkey(state->vk, state->mods));
  };
  // The hook runs as a message is fetched; the window changes after it, from the queue.
  auto later = [](std::function<void()> work) { Windows::System::DispatcherQueue::GetForCurrentThread().TryEnqueue(work); };
  auto preview = [state, button, later](std::wstring text) {
    later([state, button, text] {
      if (state->recording) button.Content(box_value(text));
    });
  };
  auto finish = [state, unhook, setButton, later, keyValue, modsValue, changed](int vk, int mods) {
    unhook();
    Write(keyValue, vk);
    Write(modsValue, mods);
    state->vk = vk;
    state->mods = mods;
    later([state, setButton, changed] {
      setButton(false, FormatHotkey(state->vk, state->mods));
      if (changed) changed();
    });
  };
  auto record = [state, unhook, setButton, later, preview, finish, allowLoneModifier, allowGlobalKeys, modMask](
                    int raw, uint32_t scan, bool extended, bool up, bool repeat) {
    if (raw == 0xFF) return false;
    if (!allowGlobalKeys && (raw == VK_LWIN || raw == VK_RWIN)) return false;  // Windows handles the Windows key
    int vk = static_cast<int>(ResolveVirtualKey(raw, scan, extended));
    if (!up) {
      if (repeat) return true;
      if (IsModifier(vk, allowGlobalKeys)) {
        state->held.insert(vk);
        if (allowLoneModifier && state->held.size() == 1) {
          state->pendingModifier = vk;
          preview(KeyName(vk) + L"…");
        } else {
          state->pendingModifier = 0;
          preview(ModifiersPrefix(ModifiersFrom(state->held)) + L"…");
        }
        return true;
      }
      state->pendingModifier = 0;
      int mods = (ModifiersFrom(state->held) | CurrentModifiers(allowGlobalKeys)) & modMask;
      if (vk == VK_ESCAPE && mods == 0) {
        unhook();
        later([state, setButton] { setButton(false, FormatHotkey(state->vk, state->mods)); });
      } else if (IsAcceptable(vk, mods, allowLoneModifier, allowGlobalKeys)) {
        finish(vk, mods);
      } else {
        preview(std::wstring(Tr(allowLoneModifier ? "請改用功能鍵、修飾鍵或組合鍵" : "請改用功能鍵或組合鍵")));
      }
      return true;
    }
    if (IsModifier(vk, allowGlobalKeys)) {
      state->held.erase(vk);
      if (allowLoneModifier && state->pendingModifier == vk && state->held.empty()) {
        finish(vk, 0);
      } else {
        preview(state->held.empty() ? std::wstring(Tr("請按下組合鍵")) : ModifiersPrefix(ModifiersFrom(state->held)) + L"…");
      }
    }
    return true;
  };

  setButton(false, FormatHotkey(state->vk, state->mods));
  button.Checked([this, state, button, window, stop, record, allowGlobalKeys](auto&&, auto&&) {
    if (state->updating) return;
    StopKeyRecording();
    SetPropW(window, kRecordingKeyProp, reinterpret_cast<HANDLE>(1));
    state->held.clear();
    state->pendingModifier = 0;
    state->recording = true;
    stopRecording_ = stop;
    gRecordedHwnd = window;
    gRecorder = record;
    if (allowGlobalKeys) {
      gHook = SetWindowsHookExW(WH_KEYBOARD_LL, RecordLowLevelHook, GetModuleHandleW(nullptr), 0);
    }
    if (!gHook) {
      gHook = SetWindowsHookExW(WH_KEYBOARD, RecordHook, nullptr, GetCurrentThreadId());
    }
    if (!gHook) {
      stop();
      return;
    }
    button.Content(box_value(Tr("請按下組合鍵")));
  });
  button.Unchecked([state, stop](auto&&, auto&&) {
    if (!state->updating) stop();
  });
  Localize([state, setButton] {
    if (!state->recording) setButton(false, FormatHotkey(state->vk, state->mods));
  });
  auto resetToDefault = [state, stop, setButton, keyValue, modsValue, defaultVk, defaultMods, changed] {
    stop();
    Write(keyValue, defaultVk);
    Write(modsValue, defaultMods);
    state->vk = defaultVk;
    state->mods = defaultMods;
    setButton(false, FormatHotkey(state->vk, state->mods));
    if (changed) changed();
  };
  showDefaults_.push_back([state, stop, setButton, defaultVk, defaultMods, changed] {
    stop();
    state->vk = defaultVk;
    state->mods = defaultMods;
    setButton(false, FormatHotkey(state->vk, state->mods));
    if (changed) changed();
  });
  return resetToDefault;
}

}  // namespace ProjectKey::Settings10
