// The buttons that record a shortcut: pressed, they take the next key or combination, which the
// text service lets through while the window has kRecordingKeyProp (TextService.cpp).
#include "Main.h"

#include <set>

#include "Common/DictationKey.h"

namespace ProjectKey::Settings10 {

namespace {

using Controls::Primitives::ToggleButton;

// The thread's keyboard hook while a button records; the recorder says whether it took the key.
HHOOK gHook = nullptr;
std::function<bool(WPARAM, LPARAM)> gRecorder;

LRESULT CALLBACK RecordHook(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && gRecorder && gRecorder(wParam, lParam)) return 1;
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

bool IsModifier(int vk) { return vk >= VK_LSHIFT && vk <= VK_RMENU; }

int ModifiersFrom(const std::set<int>& held) {
  int mods = 0;
  if (held.contains(VK_LCONTROL) || held.contains(VK_RCONTROL)) mods |= kModControl;
  if (held.contains(VK_LMENU) || held.contains(VK_RMENU)) mods |= kModAlt;
  if (held.contains(VK_LSHIFT) || held.contains(VK_RSHIFT)) mods |= kModShift;
  return mods;
}

int CurrentModifiers() {
  int mods = 0;
  if (GetKeyState(VK_CONTROL) & 0x8000) mods |= kModControl;
  if (GetKeyState(VK_MENU) & 0x8000) mods |= kModAlt;
  if (GetKeyState(VK_SHIFT) & 0x8000) mods |= kModShift;
  return mods;
}

bool IsAcceptable(int vk, int mods, bool allowLoneModifier) {
  // Caps Lock still locks, and may switch 中/英.
  if (vk == 0 || vk == VK_CAPITAL || vk == VK_SNAPSHOT || vk == VK_PACKET || vk == 0xFF) return false;
  if ((vk >= VK_SHIFT && vk <= VK_MENU) || vk == VK_LWIN || vk == VK_RWIN || IsModifier(vk)) return false;
  if (mods == kModAlt && (vk == VK_F4 || vk == VK_TAB || vk == VK_ESCAPE)) return false;  // Windows' own
  if (mods & (kModControl | kModAlt)) return true;
  // Shift with punctuation, as Shift+` is the emoji key.
  if (!allowLoneModifier && mods == kModShift && ((vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_8) || vk == VK_OEM_102)) {
    return true;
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

void SettingsWindow::BindHotkey(ToggleButton button, const wchar_t* keyValue, const wchar_t* modsValue, int defaultVk, int defaultMods,
                                bool allowLoneModifier, std::function<void()> changed) {
  struct State {
    int vk, mods;
    bool recording = false, updating = false;
    std::set<int> held;
    int pendingModifier = 0;  // a lone modifier pressed, which is the key once released alone
  };
  auto state = std::make_shared<State>();
  state->vk = Read(keyValue, defaultVk);
  if (state->vk == 0) state->vk = defaultVk;
  state->mods = Read(modsValue, defaultMods) & kModMask;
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
  auto record = [state, unhook, setButton, later, preview, finish, allowLoneModifier](WPARAM wParam, LPARAM lParam) {
    int raw = static_cast<int>(wParam);
    if (raw == 0xFF || raw == VK_LWIN || raw == VK_RWIN) return false;  // Windows handles the Windows key
    bool up = lParam & (1u << 31), repeat = !up && (lParam & (1 << 30)), extended = lParam & (1 << 24);
    int vk = static_cast<int>(ResolveVirtualKey(raw, (lParam >> 16) & 0xFF, extended));
    if (!up) {
      if (repeat) return true;
      if (IsModifier(vk)) {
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
      int mods = ModifiersFrom(state->held) | CurrentModifiers();
      if (vk == VK_ESCAPE && mods == 0) {
        unhook();
        later([state, setButton] { setButton(false, FormatHotkey(state->vk, state->mods)); });
      } else if (IsAcceptable(vk, mods, allowLoneModifier)) {
        finish(vk, mods);
      } else {
        preview(std::wstring(Tr(allowLoneModifier ? "請改用功能鍵、修飾鍵或組合鍵" : "請改用功能鍵或組合鍵")));
      }
      return true;
    }
    if (IsModifier(vk)) {
      state->held.erase(vk);
      if (allowLoneModifier && state->pendingModifier == vk && state->held.empty()) {
        finish(vk, 0);
      } else {
        preview(state->held.empty() ? std::wstring(Tr("請按壓組合鍵")) : ModifiersPrefix(ModifiersFrom(state->held)) + L"…");
      }
    }
    return true;
  };

  setButton(false, FormatHotkey(state->vk, state->mods));
  button.Checked([this, state, button, window, stop, record, setButton](auto&&, auto&&) {
    if (state->updating) return;
    StopKeyRecording();
    SetPropW(window, kRecordingKeyProp, reinterpret_cast<HANDLE>(1));
    state->held.clear();
    state->pendingModifier = 0;
    state->recording = true;
    stopRecording_ = stop;
    gRecorder = record;
    gHook = SetWindowsHookExW(WH_KEYBOARD, RecordHook, nullptr, GetCurrentThreadId());
    if (!gHook) {
      stop();
      return;
    }
    button.Content(box_value(Tr("請按壓組合鍵")));
  });
  button.Unchecked([state, stop](auto&&, auto&&) {
    if (!state->updating) stop();
  });
  Localize([state, setButton] {
    if (!state->recording) setButton(false, FormatHotkey(state->vk, state->mods));
  });
  showDefaults_.push_back([state, stop, setButton, defaultVk, defaultMods, changed] {
    stop();
    state->vk = defaultVk;
    state->mods = defaultMods;
    setButton(false, FormatHotkey(state->vk, state->mods));
    if (changed) changed();
  });
}

}  // namespace ProjectKey::Settings10
