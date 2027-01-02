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
#include "Server/KeyboardWindow.h"

namespace ProjectKey {

HINSTANCE gInstance = GetModuleHandleW(nullptr);
std::atomic<Metrics::Colors::Theme> gTheme{Metrics::Colors::ThemeOf(Metrics::Colors::kTeal)};

namespace Panels {

namespace {

// Wakes the windows' thread to run what was queued.
constexpr UINT kWork = WM_APP;

struct QueuedWork {
  bool layoutMove = false;
  std::function<void()> fn;
};

std::mutex gQueueLock;
std::deque<QueuedWork> gQueue;
bool gWorkPosted = false;
HWND gWorkWindow = nullptr;

// Only on the windows' thread.
struct Windows {
  ModeBadge badge;
  CandidateWindow candidates{badge};
  CandidateWindow hint{badge};  // the Tab hint, beside the candidates (Op::kShowHint)
  CandidateWindow proof{badge};  // proof row beyond the candidates
  KeyboardWindow keyboard;       // 螢幕鍵盤: while it shows, the candidates go in it
  uint64_t shownFor = 0;        // the connection whose windows show
  HWND clicks = nullptr;        // its text service's window for clicks
  HWND owner = nullptr;
  TextAnchor anchor{};          // the text the candidates are for, or would be with the keyboard closed
  int appearance = 0;
  float proofScale = 1.f;
  TextAnchor dictationAnchor{};     // where dictation showed when it started
  HWND dictationOwner = nullptr;
};

Windows* gWindows = nullptr;

void Run(std::function<void()> work, bool layoutMove = false) {
  HWND target = gWorkWindow;
  if (!target) return;
  bool shouldPost = false;
  {
    std::lock_guard lock(gQueueLock);
    // Coalesce consecutive layout-only move requests so high-frequency layout updates never pile up.
    if (layoutMove && !gQueue.empty() && gQueue.back().layoutMove) {
      gQueue.back().fn = std::move(work);
    } else {
      gQueue.push_back({layoutMove, std::move(work)});
    }
    if (!gWorkPosted) {
      gWorkPosted = true;
      shouldPost = true;
    }
  }
  if (shouldPost && !PostMessageW(target, kWork, 0, 0)) {
    std::lock_guard lock(gQueueLock);
    gWorkPosted = false;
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
        if (gQueue.empty()) {
          gWorkPosted = false;
          break;
        }
        work = std::move(gQueue.front().fn);
        gQueue.pop_front();
      }
      try {
        work();
      } catch (...) {
      }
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
    w.anchor = *anchor;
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
    w.candidates.clicked = w.keyboard.clicked = [clicks, id = place.reviewPanel](const Metrics::PanelHit& hit) {
      if (clicks) PostMessageW(clicks, clickMessage, Protocol::ClickParam(hit.kind, id), MAKELPARAM(hit.index, hit.row));
    };
    w.anchor = anchor ? *anchor : FallbackAnchor(owner);
    const bool inKeyboard = w.keyboard.visible() && !panel->panel.symbolKeyboard;
    if (hidPanel || inKeyboard) {
      w.candidates.hide();
      w.proof.hide();
      w.hint.hide();
    }
    w.keyboard.setContent(inKeyboard ? std::optional(panel->panel) : std::nullopt);
    if (!inKeyboard) ShowPanel(w, panel->panel, w.anchor, owner);
  } else if (panel) {
    w.keyboard.setContent(std::nullopt);
    w.candidates.hide();
    w.proof.hide();
    w.hint.hide();
  }
  // Placed from the candidate window, so after it.
  if (hint && hint->op == Protocol::Op::kShowHint && w.candidates.visible()) {
    w.hint.showBeside(hint->panel, w.proof.visible() ? w.proof : w.candidates, owner, w.appearance);
  } else if (hint && hint->op == Protocol::Op::kShowHint && !hint->panel.transient && w.keyboard.content()) {
    w.keyboard.setContent(OskWithHint(*w.keyboard.content(), hint->panel));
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

void Use(Windows& w, const Look& look) {
  w.appearance = look.appearance;
  w.proofScale = look.proofScale;
  const bool system = look.themeColor == Metrics::Colors::kSystemTheme;
  gTheme = Metrics::Colors::ThemeOf(look.themeColor, system ? SystemAccent() : Metrics::Colors::kNoColor, look.customThemeColor);
}

void ThreadMain(HANDLE ready, HDESK desktop) {
  if (!SetThreadDesktop(desktop)) {  // before the thread has any window, which would pin it elsewhere
    SetEvent(ready);
    return;
  }
  PrioritizeTypingThread();
  HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // UI Automation, for screen readers (AnnounceSelection)
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // windows at the apps' physical pixels
  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = WorkProc;
  wc.hInstance = gInstance;
  wc.lpszClassName = L"ProjectKeyPanelsWork";
  RegisterClassExW(&wc);
  gWorkWindow = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, gInstance, nullptr);
  Windows windows;
  windows.keyboard.closed = [&windows](const PanelContent& content) { ShowPanel(windows, content, windows.anchor, windows.owner); };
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

void Place(uint64_t connection, std::vector<Protocol::Operation> operations, const Protocol::Place& place, const Look& look) {
  const bool layoutMove = operations.empty();
  Run([connection, operations = std::move(operations), place, look] {
    Windows& w = *gWindows;
    // Moving the windows is for the connection that shows them; another's layout changes leave them.
    if (operations.empty() && connection != w.shownFor) return;
    Use(w, look);
    w.keyboard.update(look.keyboardLayout, look.appearance);
    Show(w, connection, operations, place);
  }, layoutMove);
}

void Hide(uint64_t connection) {
  Run([connection] {
    Windows& w = *gWindows;
    if (connection != w.shownFor) return;  // another app took the focus and shows its own already
    w.candidates.hide();
    w.proof.hide();
    w.hint.hide();
    w.badge.hide();
    w.keyboard.setContent(std::nullopt);
    w.shownFor = 0;
    w.clicks = nullptr;
  });
}

void UseKeyboardLayout(int layout) {
  static std::atomic<int> used{-1};
  if (used.exchange(layout) == layout) return;
  Run([layout] { gWindows->keyboard.update(layout, gWindows->appearance); });
}

void ToggleKeyboard(const Look& look) {
  Run([look] {
    Windows& w = *gWindows;
    if (w.keyboard.visible()) return w.keyboard.close();
    Use(w, look);
    w.keyboard.open(look.keyboardLayout, look.appearance);
    if (!w.keyboard.visible() || !w.candidates.visible() || !w.candidates.content() || w.candidates.content()->symbolKeyboard) return;
    // What is being composed moves into it.
    PanelContent content = *w.candidates.content();
    if (w.proof.visible() && w.proof.content()) {
      PanelContent proof = *w.proof.content();
      proof.rows = content.rows;
      proof.pageLabel = content.pageLabel;
      content = std::move(proof);
    }
    if (w.hint.visible() && w.hint.content() && !w.hint.content()->transient) content = OskWithHint(content, *w.hint.content());
    w.keyboard.clicked = w.candidates.clicked;
    w.keyboard.setContent(std::move(content));
    w.candidates.hide();
    w.proof.hide();
    w.hint.hide();
  });
}

}  // namespace Panels
}  // namespace ProjectKey
