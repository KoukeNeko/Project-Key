#include "TextService/Mirror.h"

#include <algorithm>

#include "Common/Protocol.h"
#include "Common/Win.h"
#include "TextService/Globals.h"

namespace ProjectKey {

namespace {

constexpr wchar_t kMirrorClass[] = L"ProjectKeyMirror";
// WinEvents go to the thread that hooked them, with no context: that thread's mirror.
thread_local Mirror* tMirror = nullptr;

// The server's windows and these are at physical pixels, whatever the app's own awareness.
class PhysicalPixels {
 public:
  PhysicalPixels() : previous_(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {}
  ~PhysicalPixels() {
    if (previous_) SetThreadDpiAwarenessContext(previous_);
  }

 private:
  DPI_AWARENESS_CONTEXT previous_;
};

bool IsClass(HWND hwnd, const wchar_t* name) {
  wchar_t found[64];
  return GetClassNameW(hwnd, found, 64) && wcscmp(found, name) == 0;
}

bool IsCloaked(HWND hwnd) {
  DWORD cloaked = 0;
  return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
}

// The server hides its windows by cloaking them, so their materials are ready when they come back.
bool Shown(HWND hwnd) {
  return IsWindowVisible(hwnd) && !IsCloaked(hwnd);
}

// The server's windows are shared across every app, so only mirror while `owner` is visible and in
// front: a hidden shell or immersive host that missed OnKillThreadFocus must not keep showing copies
// over another app's candidate window.
bool OwnerActive(HWND owner) {
  if (!owner || !IsWindow(owner) || !Shown(owner)) return false;
  HWND foreground = GetForegroundWindow();
  if (!foreground) return false;
  if (foreground == owner || GetAncestor(foreground, GA_ROOTOWNER) == owner) return true;
  DWORD ownerPid = 0, fgPid = 0;
  DWORD ownerThread = GetWindowThreadProcessId(owner, &ownerPid);
  DWORD fgThread = GetWindowThreadProcessId(foreground, &fgPid);
  return ownerThread != 0 && ownerThread == fgThread && ownerPid == fgPid;
}

// ACCENT_ENABLE_BLURBEHIND (state 3) blurs the surface directly behind the mirror cleanly and
// immediately on Windows 10, without the dark smear or partial blur of ACCENT_ENABLE_ACRYLICBLURBEHIND.
void ApplyBlur(HWND hwnd, bool on) {
  SetWindowAccent(hwnd, on ? 3 : 0);
  MARGINS margins = on ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
  DwmExtendFrameIntoClientArea(hwnd, &margins);
}

// GetWindowBand (undocumented; Windows 8 and later). When it cannot tell, the mirror stays.
bool InDesktopBand(HWND hwnd) {
  using GetBand = BOOL(WINAPI*)(HWND, DWORD*);
  static const auto get = reinterpret_cast<GetBand>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowBand"));
  constexpr DWORD kDesktopBand = 1;  // ZBID_DESKTOP
  DWORD band = 0;
  return get && get(hwnd, &band) && band == kDesktopBand;
}

}  // namespace

void Mirror::follow(HWND owner, DWORD server, bool blur) {
  // WinUI 3 apps are immersive too, but on the desktop: the copy and the server's window would keep raising
  // themselves over each other there, which flickers. Also skip when `owner` is hidden or no longer active.
  if (!owner || !server || InDesktopBand(owner) || !OwnerActive(owner)) {
    stop();
    return;
  }
  if (owner == owner_ && server == server_ && hook_) {
    if (blur != blur_) {
      blur_ = blur;
      for (const Copy& copy : copies_) {
        if (IsWindow(copy.window)) ApplyBlur(copy.window, blur_);
      }
    }
    return;
  }
  stop();
  owner_ = owner;
  server_ = server;
  blur_ = blur;
  hook_ = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_UNCLOAKED, nullptr, OnEvent, server_, 0, WINEVENT_OUTOFCONTEXT);
  if (!hook_) {
    owner_ = nullptr;
    server_ = 0;
    blur_ = false;
    return;
  }
  foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
  tMirror = this;
  for (const wchar_t* name : {Protocol::kCandidateClass, Protocol::kBadgeClass}) {
    HWND source = nullptr;
    while ((source = FindWindowExW(nullptr, source, name, nullptr)) != nullptr) {
      sync(source);
      if (!hook_) return;
    }
  }
}

void Mirror::stop() {
  if (hook_) UnhookWinEvent(hook_);
  hook_ = nullptr;
  if (foregroundHook_) UnhookWinEvent(foregroundHook_);
  foregroundHook_ = nullptr;
  if (tMirror == this) tMirror = nullptr;
  while (!copies_.empty()) drop(copies_.back().source);
  owner_ = nullptr;
  server_ = 0;
  blur_ = false;
}

void CALLBACK Mirror::OnEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD) {
  Mirror* self = tMirror;
  if (!self) return;
  if (self->foregroundHook_ && hook == self->foregroundHook_) {
    if (event == EVENT_SYSTEM_FOREGROUND && !OwnerActive(self->owner_)) self->stop();
    return;
  }
  if (hook != self->hook_ || object != OBJID_WINDOW || child != CHILDID_SELF) return;
  switch (event) {
    case EVENT_OBJECT_DESTROY:
      self->drop(hwnd);
      break;
    case EVENT_OBJECT_SHOW:
    case EVENT_OBJECT_HIDE:
    case EVENT_OBJECT_LOCATIONCHANGE:
    case EVENT_OBJECT_CLOAKED:
    case EVENT_OBJECT_UNCLOAKED:
      self->sync(hwnd);
      break;
  }
}

LRESULT CALLBACK Mirror::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_ERASEBKGND:
      return 1;
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_NCHITTEST:
      // The badge lets clicks through, as the server's does; the candidates' clicks reach only the server's window,
      // which is behind the app, so they stop here rather than land on what the app shows under them.
      if (GetWindowLongPtrW(hwnd, GWLP_USERDATA)) return HTTRANSPARENT;
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool Mirror::mirrors(HWND source) const {
  DWORD process = 0;
  if (!source || !GetWindowThreadProcessId(source, &process) || process != server_) return false;
  return IsClass(source, Protocol::kCandidateClass) || IsClass(source, Protocol::kBadgeClass);
}

void Mirror::sync(HWND source) {
  if (!mirrors(source)) return;
  if (!OwnerActive(owner_)) {
    stop();
    return;
  }
  PhysicalPixels physical;
  auto copy = std::find_if(copies_.begin(), copies_.end(), [source](const Copy& c) { return c.source == source; });
  // The app destroyed its window, and with it the ones it owned.
  if (copy != copies_.end() && !IsWindow(copy->window)) {
    drop(source);
    copy = copies_.end();
  }
  if (!Shown(source)) {
    if (copy != copies_.end()) ShowWindow(copy->window, SW_HIDE);
    return;
  }
  if (copy == copies_.end()) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = gInstance;
    wc.lpszClassName = kMirrorClass;
    RegisterClassExW(&wc);  // fails harmlessly once registered
    Copy created{source};
    created.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kMirrorClass, L"", WS_POPUP, 0, 0, 0, 0, owner_, nullptr,
                                     gInstance, nullptr);
    if (!created.window) return;
    bool badge = IsClass(source, Protocol::kBadgeClass);
    SetWindowLongPtrW(created.window, GWLP_USERDATA, badge);
    // The corners the server gives each (CandidateWindow.cpp's ApplyAppearance); Windows 10 has none.
    DWM_WINDOW_CORNER_PREFERENCE corners = badge ? DWMWCP_ROUNDSMALL : DWMWCP_ROUND;
    DwmSetWindowAttribute(created.window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    if (blur_) ApplyBlur(created.window, true);
    if (FAILED(DwmRegisterThumbnail(created.window, source, &created.thumbnail))) {
      DestroyWindow(created.window);
      return;
    }
    copies_.push_back(created);
    copy = copies_.end() - 1;
  }
  RECT frame{};
  GetWindowRect(source, &frame);
  LONG width = frame.right - frame.left, height = frame.bottom - frame.top;
  if (width <= 0 || height <= 0) {
    ShowWindow(copy->window, SW_HIDE);
    return;
  }
  DWM_THUMBNAIL_PROPERTIES properties{};
  properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
  properties.rcDestination = {0, 0, width, height};
  properties.fVisible = TRUE;
  properties.fSourceClientAreaOnly = FALSE;
  DwmUpdateThumbnailProperties(copy->thumbnail, &properties);
  SetWindowPos(copy->window, HWND_TOP, frame.left, frame.top, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Mirror::drop(HWND source) {
  auto copy = std::find_if(copies_.begin(), copies_.end(), [source](const Copy& c) { return c.source == source; });
  if (copy == copies_.end()) return;
  if (copy->thumbnail) DwmUnregisterThumbnail(copy->thumbnail);
  if (IsWindow(copy->window)) DestroyWindow(copy->window);
  copies_.erase(copy);
}

}  // namespace ProjectKey
