#include "Server/Panels.h"

#include <windows.h>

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
DWORD gThread = 0;

// Only on the windows' thread.
struct Windows {
  ModeBadge badge;
  CandidateWindow candidates{badge};
  CandidateWindow hint{badge};  // the Tab hint, beside the candidates (Op::kShowHint)
  CandidateWindow proof{badge};  // 直式's proof row, between the text and the candidates
  uint64_t shownFor = 0;        // the connection whose windows show
  HWND clicks = nullptr;        // its text service's window for clicks
  HWND owner = nullptr;
  int appearance = 0;
  RECT dictationAnchor{};       // where dictation showed when it started
  HWND dictationOwner = nullptr;
};

Windows* gWindows = nullptr;

void Run(std::function<void()> work) {
  {
    std::lock_guard lock(gQueueLock);
    gQueue.push_back(std::move(work));
  }
  PostThreadMessageW(gThread, kWork, 0, 0);
}

// 直式 with candidates: the proof row in a window of its own next to the text, the column beyond it.
void ShowPanel(Windows& w, const PanelContent& content, const RECT& anchor, HWND owner) {
  if (!content.vertical || !content.showsProof || content.rows.empty()) {
    w.proof.hide();
    w.candidates.show(content, anchor, owner, w.appearance);
    return;
  }
  PanelContent proof = content, rows = content;
  proof.rows.clear();
  proof.pageLabel.clear();
  rows.showsProof = false;
  w.proof.showProof(proof, w.candidates, rows, anchor, owner, w.appearance);
}

RECT FallbackAnchor(HWND owner) {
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
      return {x, bottom - 20, x, bottom};
    }
  }
  LONG x = area.left + (area.right - area.left) / 2;
  LONG bottom = std::max(area.top + 20, area.bottom - 48);
  return {x, bottom - 20, x, bottom};
}

void Show(Windows& w, uint64_t connection, const std::vector<Protocol::Operation>& operations, const Protocol::Place& place) {
  static const UINT clickMessage = RegisterWindowMessageW(Protocol::kClickMessage);
  RECT anchorRect{place.left, place.top, place.right, place.bottom};
  const RECT* anchor = place.anchored && anchorRect.bottom > anchorRect.top ? &anchorRect : nullptr;
  HWND owner = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.window));
  if (!owner) owner = GetForegroundWindow();
  w.shownFor = connection;
  w.owner = owner;
  w.clicks = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.clicks));
  HWND clicks = w.clicks;
  w.candidates.clicked = [clicks](const Metrics::PanelHit& hit) {
    if (clicks) PostMessageW(clicks, clickMessage, hit.kind, MAKELPARAM(hit.index, hit.row));
  };
  bool scrolls = place.scrolls;
  w.candidates.scrolled = [clicks, scrolls](int rows) {
    if (clicks && scrolls) PostMessageW(clicks, clickMessage, Protocol::kScrolled, rows);
  };
  if (operations.empty()) {  // the document laid out again
    if (!anchor) return;
    if (w.candidates.visible() && w.candidates.content()) {
      PanelContent content = *w.candidates.content();  // show() replaces it
      content.showsProof = content.showsProof || w.proof.visible();  // split off into w.proof, which shows it
      ShowPanel(w, content, *anchor, owner);
    }
    if (w.hint.visible() && w.hint.content()) {
      PanelContent content = *w.hint.content();
      w.hint.showBeside(content, w.candidates, owner, w.appearance);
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
  for (const Protocol::Operation& o : operations) {
    if (o.op == Protocol::Op::kShowPanel || o.op == Protocol::Op::kHidePanel) panel = &o;
    if (o.op == Protocol::Op::kShowHint || o.op == Protocol::Op::kHideHint) hint = &o;
    if (o.op == Protocol::Op::kIndicator) indicator = &o;
    if (o.op == Protocol::Op::kDictation) dictation = &o;
  }
  // An app that draws the candidates itself (CandidateList) keeps the window hidden.
  if (panel && panel->op == Protocol::Op::kShowPanel && anchor && !place.appDraws) {
    ShowPanel(w, panel->panel, *anchor, owner);
  } else if (panel) {
    w.candidates.hide();
    w.proof.hide();
    w.hint.hide();
  }
  // Placed from the candidate window, so after it.
  if (hint && hint->op == Protocol::Op::kShowHint && w.candidates.visible()) {
    w.hint.showBeside(hint->panel, w.candidates, owner, w.appearance);
  } else if (hint) {
    w.hint.hide();
  }
  if (indicator) {
    const RECT* badgeAnchor = anchor;
    RECT fallback{};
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

void ThreadMain() {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // UI Automation, for screen readers (CandidateWindow::announceSelection)
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);  // windows at the apps' physical pixels
  Windows windows;
  gWindows = &windows;
  MSG message;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (!message.hwnd && message.message == kWork) {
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
      continue;
    }
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
}

}  // namespace

void Start() {
  HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread([ready] {
    MSG message;
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // the queue PostThreadMessage needs
    gThread = GetCurrentThreadId();
    SetEvent(ready);
    ThreadMain();
  }).detach();
  WaitForSingleObject(ready, INFINITE);
  CloseHandle(ready);
}

void Place(uint64_t connection, std::vector<Protocol::Operation> operations, const Protocol::Place& place, int appearance,
           int themeColor, uint32_t customThemeColor) {
  Run([connection, operations = std::move(operations), place, appearance, themeColor, customThemeColor] {
    Windows& w = *gWindows;
    // Moving the windows is for the connection that shows them; another's layout changes leave them.
    if (operations.empty() && connection != w.shownFor) return;
    w.appearance = appearance;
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

}  // namespace Panels
}  // namespace ProjectKey
