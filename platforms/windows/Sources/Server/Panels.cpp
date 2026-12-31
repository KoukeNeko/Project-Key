#include "DesktopKeyboard.h"
#include "Server/Panels.h"

#include <windows.h>
#include <shellapi.h>
#include <map>
#include "common/InterfaceMessages.h"

#include <algorithm>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

#include "Common/Win.h"
#include "Server/CandidateWindow.h"

namespace ProjectKey {

HINSTANCE gInstance = GetModuleHandleW(nullptr);
std::atomic<Metrics::Colors::Theme> gTheme{Metrics::Colors::ThemeOf(Metrics::Colors::kTeal)};

namespace Panels {

namespace {

// Wakes the windows' thread to run what was queued.
constexpr UINT kWork = WM_APP;

std::mutex gQueueLock;
std::deque<std::function<void()>> gQueue;
HWND gWorkWindow = nullptr;

// Only on the windows' thread.
struct Windows {
  ModeBadge badge;
  CandidateWindow candidates{badge};
  CandidateWindow hint{badge};  // the Tab hint, beside the candidates (Op::kShowHint)
  CandidateWindow proof{badge};  // proof row beyond the candidates
  uint64_t shownFor = 0;        // the connection whose windows show
  HWND clicks = nullptr;        // its text service's window for clicks
  HWND owner = nullptr;
  int appearance = 0;
  float proofScale = 1.f;
  TextAnchor dictationAnchor{};     // where dictation showed when it started
  HWND dictationOwner = nullptr;
};

Windows* gWindows = nullptr;

void Run(std::function<void()> work) {
  HWND target = gWorkWindow;
  if (!target) return;
  {
    std::lock_guard lock(gQueueLock);
    gQueue.push_back(std::move(work));
  }
  if (!PostMessageW(target, kWork, 0, 0)) {
    std::lock_guard lock(gQueueLock);
    gQueue.clear();
  }
}

constexpr UINT kStorageEvent = WM_APP + 1;
constexpr UINT_PTR kRemoveIcon = 1;

void RemoveStorageIcon(HWND hwnd) {
  KillTimer(hwnd, kRemoveIcon);
  NOTIFYICONDATAW icon{sizeof(icon)};
  icon.hWnd = hwnd;
  icon.uID = 1;
  Shell_NotifyIconW(NIM_DELETE, &icon);
}

LRESULT CALLBACK WorkProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_TIMER && wParam == kRemoveIcon) {
    RemoveStorageIcon(hwnd);
    return 0;
  }
  if (message == kStorageEvent && (lParam == NIN_BALLOONUSERCLICK || lParam == WM_LBUTTONUP)) {
    RemoveStorageIcon(hwnd);
    LaunchSettings(ModuleDirectory(nullptr));
    return 0;
  }
  if (message == kWork) {
    for (;;) {
      std::function<void()> work;
      {
        std::lock_guard lock(gQueueLock);
        if (gQueue.empty()) break;
        work = std::move(gQueue.front());
        gQueue.pop_front();
      }
      work();
    }
    return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

// Keep the candidates closest to the text in either layout.
void ShowPanel(Windows& w, const PanelContent& content, const TextAnchor& anchor, HWND owner) {
  bool hasBody = !content.rows.empty() || content.symbolKeyboard;
  if (!content.showsProof || !hasBody) {
    w.proof.hide();
    float userScale = content.showsProof && !hasBody ? w.proofScale : 1.f;
    w.candidates.show(content, anchor, owner, w.appearance, 0, userScale, w.proofScale);
    return;
  }
  PanelContent proof = content, rows = content;
  proof.rows.clear();
  proof.pageLabel.clear();
  proof.symbolKeyboard.reset();
  rows.showsProof = false;
  w.proof.showProof(proof, w.candidates, rows, anchor, owner, w.appearance, w.proofScale);
}

TextAnchor FallbackAnchor(HWND owner) {
  RECT area{};
  HMONITOR monitor = owner ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST) : nullptr;
  MONITORINFO info{sizeof(info)};
  if (monitor && GetMonitorInfoW(monitor, &info)) {
    area = info.rcWork;
  } else {
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
  }
  RECT window{};
  if (owner && IsWindow(owner) && GetWindowRect(owner, &window) && window.right > window.left && window.bottom > window.top) {
    RECT clipped{};
    if (IntersectRect(&clipped, &window, &area)) {
      LONG x = clipped.left + (clipped.right - clipped.left) / 2;
      LONG bottom = std::max(clipped.top + 20, clipped.bottom - 48);
      return {{x, bottom - 20, x, bottom}};
    }
  }
  LONG x = area.left + (area.right - area.left) / 2;
  LONG bottom = std::max(area.top + 20, area.bottom - 48);
  return {{x, bottom - 20, x, bottom}};
}

void Show(Windows& w, uint64_t connection, const std::vector<Protocol::Operation>& operations, const Protocol::Place& place) {
  static const UINT clickMessage = RegisterWindowMessageW(Protocol::kClickMessage);
  TextAnchor placed{{place.left, place.top, place.right, place.bottom}, place.verticalText};
  const TextAnchor* anchor = place.anchored && placed.rect.bottom > placed.rect.top ? &placed : nullptr;
  HWND owner = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.window));
  if (!owner) owner = GetForegroundWindow();
  w.shownFor = connection;
  w.owner = owner;
  w.clicks = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.clicks));
  HWND clicks = w.clicks;
  bool scrolls = place.scrolls;
  w.candidates.scrolled = [clicks, scrolls](int rows) {
    if (clicks && scrolls) PostMessageW(clicks, clickMessage, Protocol::kScrolled, rows);
  };
  w.candidates.dragged = [&w] {
    if (w.proof.visible()) w.proof.followPanel(w.candidates);
  };
  if (operations.empty()) {  // the document laid out again
    if (!anchor) return;
    if (w.candidates.visible() && w.candidates.content()) {
      if (w.proof.visible() && w.proof.content()) {
        PanelContent proof = *w.proof.content();
        PanelContent rows = *w.candidates.content();
        w.proof.showProof(proof, w.candidates, rows, *anchor, owner, w.appearance, w.proofScale);
      } else {
        PanelContent content = *w.candidates.content();
        float userScale = content.showsProof && content.rows.empty() && !content.symbolKeyboard ? w.proofScale : 1.f;
        w.candidates.show(content, *anchor, owner, w.appearance, 0, userScale, w.proofScale);
      }
    }
    if (w.hint.visible() && w.hint.content()) {
      PanelContent content = *w.hint.content();
      w.hint.showBeside(content, w.proof.visible() ? w.proof : w.candidates, owner, w.appearance);
    }
    RECT frame = w.candidates.frame();
    w.badge.follow(*anchor, w.candidates.visible() ? &frame : nullptr);
    if (w.proof.visible()) w.badge.avoid(w.proof.frame());
    return;
  }
  const Protocol::Operation* panel = nullptr;
  const Protocol::Operation* hint = nullptr;
  const Protocol::Operation* indicator = nullptr;
  const Protocol::Operation* dictation = nullptr;
  bool hidPanel = false;
  for (const Protocol::Operation& o : operations) {
    if (o.op == Protocol::Op::kHidePanel) hidPanel = true;
    if (o.op == Protocol::Op::kShowPanel || o.op == Protocol::Op::kHidePanel) panel = &o;
    if (o.op == Protocol::Op::kShowHint || o.op == Protocol::Op::kHideHint) hint = &o;
    if (o.op == Protocol::Op::kIndicator) indicator = &o;
    if (o.op == Protocol::Op::kDictation) dictation = &o;
  }
  // An app that draws the candidates itself (CandidateList) keeps the window hidden.
  if (panel && panel->op == Protocol::Op::kShowPanel && !place.appDraws) {
    // A press or a queued click must not follow the index to another word.
    w.candidates.cancelPress();
    w.candidates.clicked = [clicks, id = place.reviewPanel](const Metrics::PanelHit& hit) {
      if (clicks) PostMessageW(clicks, clickMessage, Protocol::ClickParam(hit.kind, id), MAKELPARAM(hit.index, hit.row));
    };
    const TextAnchor* panelAnchor = anchor;
    TextAnchor fallback{};
    if (!panelAnchor) {
      fallback = FallbackAnchor(owner);
      panelAnchor = &fallback;
    }
    if (hidPanel) {
      w.candidates.hide();
      w.proof.hide();
      w.hint.hide();
    }
    ShowPanel(w, panel->panel, *panelAnchor, owner);
  } else if (panel) {
    w.candidates.hide();
    w.proof.hide();
    w.hint.hide();
  }
  // Placed from the candidate window, so after it.
  if (hint && hint->op == Protocol::Op::kShowHint && w.candidates.visible()) {
    w.hint.showBeside(hint->panel, w.proof.visible() ? w.proof : w.candidates, owner, w.appearance);
  } else if (hint && hint->op == Protocol::Op::kShowHint && hint->panel.transient && !hint->panel.segments.empty()) {
    const TextAnchor* badgeAnchor = anchor;
    TextAnchor fallback{};
    if (!badgeAnchor) {
      fallback = FallbackAnchor(owner);
      badgeAnchor = &fallback;
    }
    w.badge.show(Widen(hint->panel.segments[0]), *badgeAnchor, owner, nullptr, w.appearance);
  } else if (hint) {
    w.hint.hide();
  }
  if (indicator) {
    const TextAnchor* badgeAnchor = anchor;
    TextAnchor fallback{};
    if (!badgeAnchor && !ModeGlyphOf(indicator->text).has_value()) {
      fallback = FallbackAnchor(owner);
      badgeAnchor = &fallback;
    }
    if (badgeAnchor) {
      RECT frame = w.candidates.frame();
      w.badge.show(Widen(indicator->text), *badgeAnchor, owner, w.candidates.visible() ? &frame : nullptr, w.appearance);
    }
  }
  // Dictation is placed when it starts; its ticks redraw it where it is.
  if (dictation && dictation->dictation.state == DictationView::kHidden) {
    w.badge.hideDictation();
  } else if (dictation) {
    if (!w.badge.dictating()) {
      w.dictationAnchor = anchor ? *anchor : FallbackAnchor(owner);
      w.dictationOwner = owner;
    }
    RECT frame = w.candidates.frame();
    w.badge.showDictation(dictation->dictation.bars, Widen(dictation->dictation.label), w.dictationAnchor, w.dictationOwner,
                          w.candidates.visible() ? &frame : nullptr, w.appearance);
  }
  if (w.proof.visible()) w.badge.avoid(w.proof.frame());  // beside both windows
}

void ThreadMain(HANDLE ready, HDESK desktop) {
  if (!SetThreadDesktop(desktop)) {  // before the thread has any window, which would pin it elsewhere
    SetEvent(ready);
    return;
  }
  PrioritizeTypingThread();
  HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // UI Automation, for screen readers (CandidateWindow::announceSelection)
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // windows at the apps' physical pixels
  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = WorkProc;
  wc.hInstance = gInstance;
  wc.lpszClassName = L"ProjectKeyPanelsWork";
  RegisterClassExW(&wc);
  gWorkWindow = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, gInstance, nullptr);
  Windows windows;
  gWindows = &windows;
  SetEvent(ready);
  if (gWorkWindow) {
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    DestroyWindow(gWorkWindow);
    gWorkWindow = nullptr;
  }
  gWindows = nullptr;
  if (SUCCEEDED(coInit)) CoUninitialize();
}

}  // namespace

bool Start() {
  HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!ready) return false;
  HDESK desktop = GetThreadDesktop(GetCurrentThreadId());
  std::thread windows([ready, desktop] {
    ThreadMain(ready, desktop);
  });
  WaitForSingleObject(ready, INFINITE);
  CloseHandle(ready);
  const bool started = gWorkWindow != nullptr;
  // A failed thread still clears the globals on its way out, which would undo a retry that overtook it.
  if (started) windows.detach();
  else windows.join();
  return started;
}

void NotifyStorageFailure(const char* category, const char* reason) {
  Run([category, reason] {
    // Saving a dirty model retries periodically. Rate-limit each issue on
    // the UI thread so a failing disk cannot interrupt every composition.
    static std::map<std::pair<std::string, std::string>, ULONGLONG> next;
    auto& allowed = next[{category, reason}];
    const auto now = GetTickCount64();
    if (now < allowed) return;
    const int language = InterfaceLanguageIndex();
    const auto title = L"Project Key · " + Widen(Interface::Translate(category, language));
    const auto body = Widen(Interface::Translate(reason, language));
    NOTIFYICONDATAW icon{sizeof(icon)};
    icon.hWnd = gWorkWindow;
    icon.uID = 1;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.hIcon = LoadIconW(nullptr, IDI_WARNING);
    icon.uCallbackMessage = kStorageEvent;
    wcsncpy_s(icon.szTip, title.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &icon);
    icon.uFlags |= NIF_INFO;
    icon.dwInfoFlags = NIIF_WARNING;
    wcsncpy_s(icon.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(icon.szInfo, body.c_str(), _TRUNCATE);
    const bool sent = Shell_NotifyIconW(NIM_MODIFY, &icon);
    allowed = now + (sent ? 300000 : 30000);
    SetTimer(gWorkWindow, kRemoveIcon, 60000, nullptr);
  });
}

void Place(uint64_t connection, std::vector<Protocol::Operation> operations, const Protocol::Place& place, int appearance,
           int themeColor, uint32_t customThemeColor, float proofScale) {
  Run([connection, operations = std::move(operations), place, appearance, themeColor, customThemeColor, proofScale] {
    Windows& w = *gWindows;
    // Moving the windows is for the connection that shows them; another's layout changes leave them.
    if (operations.empty() && connection != w.shownFor) return;
    w.appearance = appearance;
    w.proofScale = proofScale;
    bool system = themeColor == Metrics::Colors::kSystemTheme;
    gTheme = Metrics::Colors::ThemeOf(themeColor, system ? SystemAccent() : Metrics::Colors::kNoColor, customThemeColor);
    Show(w, connection, operations, place);
  });
}

void Hide(uint64_t connection) {
  Run([connection] {
    Windows& w = *gWindows;
    if (connection != w.shownFor) return;  // another app took the focus and shows its own already
    w.candidates.hide();
    w.proof.hide();
    w.hint.hide();
    w.badge.hide();
    w.shownFor = 0;
    w.clicks = nullptr;
  });
}

namespace {
DesktopKeyboard keyboard;
HWND keyboardWindow = nullptr;

// shortcut: an estimate of the candidates' width; the window shows none until it draws them as macOS does.
float MeasureKeyboardText(const std::string& text, float size, bool) { return size * 0.6f * static_cast<float>(text.size()); }

// A non-activating window leaves the foreground app and its TSF context in charge.
void SendTap(const OskTapResult& tap) {
  std::vector<INPUT> events;
  auto key = [&](WORD vk, WORD scan, DWORD flags) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = scan;
    input.ki.dwFlags = flags;
    events.push_back(input);
  };
  if (tap.hasKeyEvent) {
    HWND foreground = GetForegroundWindow();
    HKL layout = foreground ? GetKeyboardLayout(GetWindowThreadProcessId(foreground, nullptr)) : GetKeyboardLayout(0);
    SHORT code = tap.keyEvent.key == Key::kBackspace ? VK_BACK :
                 tap.keyEvent.key == Key::kReturn ? VK_RETURN : VkKeyScanExW(Widen(tap.directText).front(), layout);
    if (code == -1) return;
    const bool shift = (code & 0x100) != 0;
    const bool ctrl = (code & 0x200) != 0;
    const bool alt = (code & 0x400) != 0;
    const bool altGr = ctrl && alt;
    if (altGr) {
      key(VK_LCONTROL, 0, 0);
      key(VK_RMENU, 0, KEYEVENTF_EXTENDEDKEY);
    } else {
      if (ctrl) key(VK_CONTROL, 0, 0);
      if (alt) key(VK_MENU, 0, 0);
    }
    if (shift) key(VK_SHIFT, 0, 0);
    key(LOBYTE(code), 0, 0);
    key(LOBYTE(code), 0, KEYEVENTF_KEYUP);
    if (shift) key(VK_SHIFT, 0, KEYEVENTF_KEYUP);
    if (altGr) {
      key(VK_RMENU, 0, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP);
      key(VK_LCONTROL, 0, KEYEVENTF_KEYUP);
    } else {
      if (alt) key(VK_MENU, 0, KEYEVENTF_KEYUP);
      if (ctrl) key(VK_CONTROL, 0, KEYEVENTF_KEYUP);
    }
  } else {
    for (wchar_t ch : Widen(tap.directText)) {
      key(0, ch, KEYEVENTF_UNICODE);
      key(0, ch, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP);
    }
  }
  SendInput(static_cast<UINT>(events.size()), events.data(), sizeof(INPUT));
}

LRESULT CALLBACK KeyboardProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
  switch (message) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_DESTROY: keyboardWindow = nullptr; return 0;
    case WM_LBUTTONDOWN: {
      int x = LOWORD(lp), y = HIWORD(lp);
      int at = keyboard.itemAt(static_cast<float>(x), static_cast<float>(y));
      if (at >= 0 && keyboard.items[at].kind == DesktopKeyboard::Hit::kDrag) {
        SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
        return 0;
      }
      DesktopKeyboard::Click click = keyboard.click(static_cast<float>(x), static_cast<float>(y));
      if (click.kind == DesktopKeyboard::Hit::kClose) {
        DestroyWindow(hwnd);
        return 0;
      }
      keyboard.layout(MeasureKeyboardText);
      if (click.tap) SendTap(*click.tap);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(hwnd, &paint);
      auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
      SetDCBrushColor(dc, RGB(26, 31, 38));
      RECT bounds{0, 0, static_cast<LONG>(OskMetrics::kPanelWidth), static_cast<LONG>(keyboard.height())};
      FillRect(dc, &bounds, brush);
      HFONT font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft JhengHei UI");
      auto old = SelectObject(dc, font);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, RGB(255, 255, 255));
      for (const auto& item : keyboard.items) {
        RECT r{static_cast<LONG>(item.x), static_cast<LONG>(item.y), static_cast<LONG>(item.x + item.w), static_cast<LONG>(item.y + item.h)};
        std::string label = item.kind == DesktopKeyboard::Hit::kKey ? item.key.label
                          : item.kind == DesktopKeyboard::Hit::kClose ? "×"
                          : item.kind == DesktopKeyboard::Hit::kLayoutSwitch ? DesktopKeyboard::MetaFor(keyboard.page).switchLabel
                          : item.text;
        if (label.empty()) continue;
        if (item.kind == DesktopKeyboard::Hit::kKey) {
          SetDCBrushColor(dc, RGB(54, 64, item.key.isFunction ? 102 : 74));
          FillRect(dc, &r, brush);
        }
        DrawTextW(dc, Widen(label).c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
      }
      SelectObject(dc, old);
      DeleteObject(font);
      EndPaint(hwnd, &paint);
      return 0;
    }
  }
  return DefWindowProcW(hwnd, message, wp, lp);
}
}  // namespace

void ToggleKeyboard(bool romanized) {
  Run([romanized] {
    if (keyboardWindow) {
      DestroyWindow(keyboardWindow);
      return;
    }
    keyboard.open(romanized);
    keyboard.layout(MeasureKeyboardText);
    WNDCLASSW wc{};
    wc.lpfnWndProc = KeyboardProc;
    wc.hInstance = gInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ProjectKey.Keyboard";
    RegisterClassW(&wc);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &info);
    RECT r = info.rcWork;
    const int width = static_cast<int>(OskMetrics::kPanelWidth), height = static_cast<int>(keyboard.height());
    keyboardWindow = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName,
        L"Project Key", WS_POPUP, (r.left + r.right - width) / 2, r.bottom - height - 12,
        width, height, nullptr, nullptr, gInstance, nullptr);
    if (keyboardWindow) ShowWindow(keyboardWindow, SW_SHOWNOACTIVATE);
  });
}

}  // namespace Panels
}  // namespace ProjectKey
