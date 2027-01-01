// The server's windows, shown again above an immersive app: the Start menu, its search box, and other
// shell surfaces put their windows in a z-order band above the desktop's, where the server's topmost
// windows stay behind them. Only a window that one of the app's own windows owns enters its band, and
// the owner must be in this process (#69). So each server window shown gets a window here, owned by
// the app's, that shows it through a DWM thumbnail and follows it (WinEvents): the server keeps
// drawing, animating and taking the clicks it can still get.
#pragma once

#include <windows.h>
#include <dwmapi.h>

#include <vector>

namespace ProjectKey {

class Mirror {
 public:
  Mirror() = default;
  Mirror(const Mirror&) = delete;
  Mirror& operator=(const Mirror&) = delete;
  ~Mirror() { stop(); }

  // Shows `server`'s windows above `owner`, a top-level window of this thread, unless it is in the
  // desktop's band, where they show themselves. Cheap when unchanged. `blur` asks Windows 10 to blur
  // behind the mirror itself, since DWM thumbnails drop the server window's Acrylic backdrop and
  // ACCENT_ENABLE_ACRYLICBLURBEHIND stalls/darkens while resizing.
  void follow(HWND owner, DWORD server, bool blur);
  // On this thread, before it lets the app go (Deactivate) or loses focus.
  void stop();

 private:
  struct Copy {
    HWND source = nullptr;
    HWND window = nullptr;
    HTHUMBNAIL thumbnail = nullptr;
  };
  static void CALLBACK OnEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD);
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  bool mirrors(HWND source) const;
  void sync(HWND source);
  void drop(HWND source);

  HWND owner_ = nullptr;
  DWORD server_ = 0;
  bool blur_ = false;
  HWINEVENTHOOK hook_ = nullptr;
  HWINEVENTHOOK foregroundHook_ = nullptr;
  std::vector<Copy> copies_;
};

}  // namespace ProjectKey
