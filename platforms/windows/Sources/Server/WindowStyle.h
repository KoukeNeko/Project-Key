// What the server's windows (CandidateWindow, KeyboardWindow) share of the system's look: light or dark,
// the DWM frame and backdrop, DPI and colors.
#pragma once

#include <d2d1.h>
#include <windows.h>
#include <dwmapi.h>

#include "Common/Layout.h"
#include "Common/Win.h"
#include "Server/CandidateWindow.h"

namespace ProjectKey {

using namespace Layout;

constexpr ULONGLONG kSystemSettingCacheMs = 1000;

struct SystemSettingCache {
  ULONGLONG lightCheckedAt = 0;
  bool lightTheme = false;
  ULONGLONG motionCheckedAt = 0;
  bool reducesMotion = false;
};

inline SystemSettingCache& CachedSystemSettings() {
  static SystemSettingCache cache;
  return cache;
}

inline void InvalidateSystemSettingCache() {
  auto& cache = CachedSystemSettings();
  cache.lightCheckedAt = 0;
  cache.motionCheckedAt = 0;
}

inline D2D1_COLOR_F Color(uint32_t rgb, float alpha = 1) {
  return D2D1::ColorF(((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, alpha);
}

inline UINT DpiOf(HWND owner) {
  UINT dpi = owner ? GetDpiForWindow(owner) : 0;
  return dpi ? dpi : GetDpiForSystem();
}

// 淺色, or 自動 and the materials while apps are in Windows' light mode; cached briefly and
// invalidated on WM_SETTINGCHANGE so a switch takes effect without hitting the registry on every key.
inline bool LightOf(int appearance) {
  if (appearance == 0 || appearance == 4) return appearance == 4;
  auto& cache = CachedSystemSettings();
  ULONGLONG now = GetTickCount64();
  if (cache.lightCheckedAt == 0 || now - cache.lightCheckedAt >= kSystemSettingCacheMs) {
    DWORD light = 0, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    cache.lightTheme = light != 0;
    cache.lightCheckedAt = now ? now : 1;
  }
  return cache.lightTheme;
}

// The colors on the dark or the light fill; the accent (gTheme) and danger are the same on both.
struct Palette {
  uint32_t background, line, text, muted;
  float lip, edge;  // black at these alphas: the keycap's lip, and the edge of the badge without a material
};
inline constexpr Palette kDarkPalette{kBackground, kLine, kText, kMuted, 0.35f, 0.5f};
inline constexpr Palette kLightPalette{Light::kBackground, Light::kLine, Light::kText, Light::kMuted, 0.15f, 0.12f};

inline const Palette& PaletteOf(bool light) {
  return light ? kLightPalette : kDarkPalette;
}

// Windows 11 draws the rounded corners, the 1px border and the shadow; the
// materials (Acrylic, Mica, Mica Alt) show behind transparent content, tinted
// light or dark as the window is. Windows 10 ignores the attributes it lacks (DrawEdge draws the border). Flyouts (CandidateWindow) use DWMWCP_ROUND (8px,
// OverlayCornerRadius); small tooltips/badges (ModeBadge) use DWMWCP_ROUNDSMALL (4px, ControlCornerRadius).
inline void ApplyAppearance(HWND hwnd, int material, bool light, DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND) {
  static constexpr DWM_SYSTEMBACKDROP_TYPE kBackdrops[] = {DWMSBT_NONE, DWMSBT_TRANSIENTWINDOW, DWMSBT_MAINWINDOW, DWMSBT_TABBEDWINDOW};
  DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
  BOOL dark = !light;
  DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  uint32_t line = PaletteOf(light).line;
  COLORREF border = material ? DWMWA_COLOR_DEFAULT : RGB((line >> 16) & 0xff, (line >> 8) & 0xff, line & 0xff);
  DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
  if (HasSystemBackdrops()) {
    DWM_SYSTEMBACKDROP_TYPE backdrop = kBackdrops[material];
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
  } else {
    // All but clear: the window paints its own tint (Fill) over the blur.
    SetWindowAccent(hwnd, material != 0 ? 4 : 0, 0x01000000);
  }
  MARGINS margins = material ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
  DwmExtendFrameIntoClientArea(hwnd, &margins);
}

inline void RegisterClassOnce(const wchar_t* name, WNDPROC proc, UINT style) {
  WNDCLASSEXW existing{sizeof(existing)};
  if (GetClassInfoExW(gInstance, name, &existing)) return;
  WNDCLASSEXW wc{sizeof(wc)};
  wc.style = style;
  wc.lpfnWndProc = proc;
  wc.hInstance = gInstance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = name;
  RegisterClassExW(&wc);
}

}  // namespace ProjectKey
