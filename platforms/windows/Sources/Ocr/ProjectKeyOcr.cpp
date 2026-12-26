// On-demand Shottr-style screen OCR helper for Windows (ProjectKeyOcr.exe).
// Launched by ProjectKeyServer.exe on hotkey or menu click, captures the virtual screen in
// memory, shows a crosshair selection overlay, runs Windows.Media.Ocr (or the optional local
// OCR model helper via OcrProtocol.h), copies/inserts the post-processed text, and displays a
// non-activating Direct2D Toast with instant line-break toggling. Exits after the Toast fades
// so all WinRT/D2D memory returns to the OS.
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "Common/Layout.h"
#include "Common/Win.h"
#include "common/InterfaceMessages.h"
#include "common/PanelMetrics.h"
#include "common/Settings.h"
#include "common/Utf8.h"
#include "ocr/OcrModel.h"
#include "ocr/OcrPostProcess.h"
#include "ocr/OcrProtocol.h"
#include "ocr/OcrState.h"
#include "ocr/QrDecoder.h"

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

using Microsoft::WRL::ComPtr;
using namespace ProjectKey;
using namespace ProjectKey::Ocr;

namespace {

constexpr const wchar_t* kSettingsRegKey = L"Software\\ProjectKey";
constexpr const wchar_t* kOverlayClass = L"ProjectKeyOcrOverlay";
constexpr const wchar_t* kToastClass = L"ProjectKeyOcrToast";
constexpr UINT_PTR kToastDismissTimer = 1;
constexpr UINT kToastHoldMs = 4200;
constexpr UINT kToastLeaveMs = 1500;

int ReadDword(const wchar_t* name, int fallback) {
  DWORD value = 0, size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsRegKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
    return static_cast<int>(value);
  }
  return fallback;
}

bool SystemIsLight() {
  DWORD light = 0, size = sizeof(light);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
               RRF_RT_REG_DWORD, nullptr, &light, &size);
  return light != 0;
}

bool UseLightToast(int appearance) {
  if (appearance == 4) return true;
  if (appearance == 5) return SystemIsLight();
  return false;
}

uint32_t AccentRgb() {
  int theme = ReadDword(L"ThemeColor", Settings::DefaultValue(Setting::kThemeColor));
  uint32_t custom = static_cast<uint32_t>(ReadDword(L"CustomThemeColor", Settings::DefaultValue(Setting::kCustomThemeColor)));
  uint32_t systemColor = Metrics::Colors::kNoColor;
  DWORD color = 0;
  BOOL opaque = FALSE;
  if (SUCCEEDED(DwmGetColorizationColor(&color, &opaque))) systemColor = color & 0x00FFFFFFu;
  return Metrics::Colors::ThemeOf(theme, systemColor, custom).accent;
}

D2D1_COLOR_F ColorFromRgb(uint32_t rgb, float a = 1.0f) {
  return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a);
}

std::wstring UserDataDir() {
  wchar_t local[MAX_PATH];
  DWORD len = GetEnvironmentVariableW(L"PROJECTKEY_DATA_DIR", local, MAX_PATH);
  if (len > 0 && len < MAX_PATH) return std::wstring(local, len);
  len = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
  return (len > 0 && len < MAX_PATH) ? std::wstring(local, len) + L"\\Project Key" : L"";
}

std::wstring Tr(const char* source) {
  return Widen(Interface::Translate(source, InterfaceLanguageIndex()));
}

std::wstring FormatCount(const char* templateKey, uint32_t count) {
  std::string text = Interface::Translate(templateKey, InterfaceLanguageIndex());
  size_t pos = text.find("%s");
  if (pos != std::string::npos) text.replace(pos, 2, std::to_string(count));
  return Widen(text);
}

bool CopyToClipboard(const std::string& utf8, HWND owner = nullptr) {
  std::wstring wide = Widen(utf8);
  HWND tempOwner = nullptr;
  if (!owner) {
    tempOwner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    owner = tempOwner;
  }
  if (!owner) return false;

  bool copied = false;
  for (int attempt = 0; attempt < 5; attempt++) {
    if (OpenClipboard(owner)) {
      if (EmptyClipboard()) {
        size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem) {
          if (void* ptr = GlobalLock(mem)) {
            std::copy_n(wide.c_str(), wide.size() + 1, static_cast<wchar_t*>(ptr));
            GlobalUnlock(mem);
            if (SetClipboardData(CF_UNICODETEXT, mem) != nullptr) {
              copied = true;
            } else {
              GlobalFree(mem);
            }
          } else {
            GlobalFree(mem);
          }
        }
      }
      CloseClipboard();
      break;
    }
    Sleep(15);
  }
  if (tempOwner) DestroyWindow(tempOwner);
  return copied;
}

// Inserts UTF-8 text into the originally focused window via Unicode SendInput so OCR output
// works across desktop apps without touching IME learning records or typing statistics.
bool InsertTextAtFocus(const std::string& utf8, HWND expectedForeground) {
  std::u16string u16 = ToUtf16(utf8);
  if (u16.empty()) return false;
  Sleep(45);  // allow foreground focus to settle after closing overlay
  if (expectedForeground && GetForegroundWindow() != expectedForeground) return false;
  std::vector<INPUT> inputs;
  inputs.reserve(u16.size() * 2);
  for (char16_t ch : u16) {
    if (ch == u'\r') continue;
    if (ch == u'\n') {
      INPUT down{};
      down.type = INPUT_KEYBOARD;
      down.ki.wVk = VK_RETURN;
      INPUT up = down;
      up.ki.dwFlags = KEYEVENTF_KEYUP;
      inputs.push_back(down);
      inputs.push_back(up);
      continue;
    }
    INPUT down{};
    down.type = INPUT_KEYBOARD;
    down.ki.wScan = static_cast<WORD>(ch);
    down.ki.dwFlags = KEYEVENTF_UNICODE;
    INPUT up = down;
    up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    inputs.push_back(down);
    inputs.push_back(up);
  }
  if (inputs.empty()) return false;
  UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
  return sent == static_cast<UINT>(inputs.size());
}

struct CapturedScreen {
  int32_t x = 0;
  int32_t y = 0;
  int32_t width = 0;
  int32_t height = 0;
  HBITMAP bitmap = nullptr;
  HBITMAP dimmedBitmap = nullptr;
  std::vector<uint8_t> bgra;

  ~CapturedScreen() {
    if (bitmap) DeleteObject(bitmap);
    if (dimmedBitmap) DeleteObject(dimmedBitmap);
  }
};

std::unique_ptr<CapturedScreen> CaptureVirtualScreen() {
  auto screen = std::make_unique<CapturedScreen>();
  screen->x = GetSystemMetrics(SM_XVIRTUALSCREEN);
  screen->y = GetSystemMetrics(SM_YVIRTUALSCREEN);
  screen->width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  screen->height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if (screen->width <= 0 || screen->height <= 0) return nullptr;

  HDC screenDc = GetDC(nullptr);
  if (!screenDc) return nullptr;

  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = screen->width;
  info.bmiHeader.biHeight = -screen->height;  // top-down BGRA
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;

  void* bits = nullptr;
  screen->bitmap = CreateDIBSection(screenDc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!screen->bitmap || !bits) {
    ReleaseDC(nullptr, screenDc);
    return nullptr;
  }

  HDC memDc = CreateCompatibleDC(screenDc);
  HGDIOBJ old = SelectObject(memDc, screen->bitmap);
  BitBlt(memDc, 0, 0, screen->width, screen->height, screenDc, screen->x, screen->y, SRCCOPY | CAPTUREBLT);
  SelectObject(memDc, old);
  DeleteDC(memDc);
  ReleaseDC(nullptr, screenDc);

  size_t totalBytes = static_cast<size_t>(screen->width) * static_cast<size_t>(screen->height) * 4u;
  screen->bgra.resize(totalBytes);
  std::copy_n(static_cast<const uint8_t*>(bits), totalBytes, screen->bgra.data());

  // Pre-build dimmed copy (~58% brightness) for flicker-free Shottr-style overlay rendering.
  void* dimBits = nullptr;
  HDC refDc = GetDC(nullptr);
  screen->dimmedBitmap = CreateDIBSection(refDc, &info, DIB_RGB_COLORS, &dimBits, nullptr, 0);
  ReleaseDC(nullptr, refDc);
  if (screen->dimmedBitmap && dimBits) {
    auto* dst = static_cast<uint8_t*>(dimBits);
    const uint8_t* src = screen->bgra.data();
    for (size_t i = 0; i < totalBytes; i += 4) {
      dst[i + 0] = static_cast<uint8_t>((src[i + 0] * 148u) >> 8);
      dst[i + 1] = static_cast<uint8_t>((src[i + 1] * 148u) >> 8);
      dst[i + 2] = static_cast<uint8_t>((src[i + 2] * 148u) >> 8);
      dst[i + 3] = 255;
    }
  }
  return screen;
}

// MARK: Fullscreen Crosshair Selection Overlay

struct OverlayResult {
  bool accepted = false;
  SelectionRect rect;  // relative to CapturedScreen origin (0..width, 0..height)
  POINT releaseScreenPt{};
  bool invertLineBreaks = false;
};

struct OverlayState {
  const CapturedScreen* screen = nullptr;
  uint32_t accentRgb = 0x14806f;
  std::wstring hintText;
  bool dragging = false;
  bool panning = false;
  POINT anchor{};
  POINT current{};
  POINT panLast{};
  SelectionRect selection;
  OverlayResult result;
  HBITMAP backBuffer = nullptr;
  int backW = 0, backH = 0;

  ~OverlayState() {
    if (backBuffer) DeleteObject(backBuffer);
  }
};

void PaintOverlay(HWND hwnd, HDC targetDc, OverlayState& st) {
  int w = st.screen->width;
  int h = st.screen->height;
  if (!st.backBuffer || st.backW != w || st.backH != h) {
    if (st.backBuffer) DeleteObject(st.backBuffer);
    st.backBuffer = CreateCompatibleBitmap(targetDc, w, h);
    st.backW = w;
    st.backH = h;
  }
  HDC memDc = CreateCompatibleDC(targetDc);
  HGDIOBJ oldBack = SelectObject(memDc, st.backBuffer);

  HDC srcDc = CreateCompatibleDC(targetDc);
  HGDIOBJ oldSrc = SelectObject(srcDc, st.screen->dimmedBitmap ? st.screen->dimmedBitmap : st.screen->bitmap);
  BitBlt(memDc, 0, 0, w, h, srcDc, 0, 0, SRCCOPY);

  COLORREF accent = RGB((st.accentRgb >> 16) & 0xFF, (st.accentRgb >> 8) & 0xFF, st.accentRgb & 0xFF);

  if (st.dragging && st.selection.width > 0 && st.selection.height > 0) {
    // Reveal crisp un-dimmed pixels inside selection rectangle.
    SelectObject(srcDc, st.screen->bitmap);
    BitBlt(memDc, st.selection.x, st.selection.y, st.selection.width, st.selection.height,
           srcDc, st.selection.x, st.selection.y, SRCCOPY);

    HPEN pen = CreatePen(PS_SOLID, 2, accent);
    HGDIOBJ oldPen = SelectObject(memDc, pen);
    HGDIOBJ oldBrush = SelectObject(memDc, GetStockObject(NULL_BRUSH));
    Rectangle(memDc, st.selection.x, st.selection.y, st.selection.x + st.selection.width, st.selection.y + st.selection.height);
    SelectObject(memDc, oldBrush);
    SelectObject(memDc, oldPen);
    DeleteObject(pen);

    // Dimension pill (W × H).
    std::wstring dim = std::to_wstring(st.selection.width) + L" × " + std::to_wstring(st.selection.height);
    HFONT font = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memDc, font);
    SIZE sz{};
    GetTextExtentPoint32W(memDc, dim.c_str(), static_cast<int>(dim.size()), &sz);
    int pillW = sz.cx + 16;
    int pillH = sz.cy + 8;
    int pillX = std::clamp(st.selection.x, 8, std::max(8, w - pillW - 8));
    int pillY = st.selection.y >= pillH + 10 ? st.selection.y - pillH - 6
                                             : std::min(h - pillH - 8, st.selection.y + st.selection.height + 6);
    HBRUSH pillBrush = CreateSolidBrush(RGB(22, 24, 28));
    HPEN pillPen = CreatePen(PS_SOLID, 1, RGB(68, 74, 84));
    HGDIOBJ oldP = SelectObject(memDc, pillPen);
    HGDIOBJ oldB = SelectObject(memDc, pillBrush);
    RoundRect(memDc, pillX, pillY, pillX + pillW, pillY + pillH, 8, 8);
    SetBkMode(memDc, TRANSPARENT);
    SetTextColor(memDc, RGB(242, 245, 248));
    RECT textRc{pillX, pillY, pillX + pillW, pillY + pillH};
    DrawTextW(memDc, dim.c_str(), static_cast<int>(dim.size()), &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(memDc, oldB);
    SelectObject(memDc, oldP);
    SelectObject(memDc, oldFont);
    DeleteObject(pillBrush);
    DeleteObject(pillPen);
    DeleteObject(font);
  } else {
    // Shottr-style subtle crosshair guidelines at pointer.
    HPEN guide = CreatePen(PS_SOLID, 1, RGB(220, 226, 234));
    HGDIOBJ oldPen = SelectObject(memDc, guide);
    MoveToEx(memDc, st.current.x, 0, nullptr);
    LineTo(memDc, st.current.x, h);
    MoveToEx(memDc, 0, st.current.y, nullptr);
    LineTo(memDc, w, st.current.y);
    SelectObject(memDc, oldPen);
    DeleteObject(guide);
  }

  // Bottom hint bar on primary monitor.
  if (!st.hintText.empty()) {
    POINT primaryPt{0, 0};
    HMONITOR mon = MonitorFromPoint(primaryPt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
      int monLeft = mi.rcWork.left - st.screen->x;
      int monRight = mi.rcWork.right - st.screen->x;
      int monBottom = mi.rcWork.bottom - st.screen->y;
      HFONT font = CreateFontW(-15, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft JhengHei UI");
      HGDIOBJ oldFont = SelectObject(memDc, font);
      SIZE sz{};
      GetTextExtentPoint32W(memDc, st.hintText.c_str(), static_cast<int>(st.hintText.size()), &sz);
      int barW = sz.cx + 32;
      int barH = sz.cy + 16;
      int barX = monLeft + (monRight - monLeft - barW) / 2;
      int barY = monBottom - barH - 28;
      HBRUSH bg = CreateSolidBrush(RGB(20, 23, 28));
      HPEN border = CreatePen(PS_SOLID, 1, RGB(70, 78, 88));
      HGDIOBJ oldB = SelectObject(memDc, bg);
      HGDIOBJ oldP = SelectObject(memDc, border);
      RoundRect(memDc, barX, barY, barX + barW, barY + barH, 12, 12);
      SetBkMode(memDc, TRANSPARENT);
      SetTextColor(memDc, RGB(238, 242, 246));
      RECT trc{barX, barY, barX + barW, barY + barH};
      DrawTextW(memDc, st.hintText.c_str(), static_cast<int>(st.hintText.size()), &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      SelectObject(memDc, oldP);
      SelectObject(memDc, oldB);
      SelectObject(memDc, oldFont);
      DeleteObject(border);
      DeleteObject(bg);
      DeleteObject(font);
    }
  }

  SelectObject(srcDc, oldSrc);
  DeleteDC(srcDc);

  BitBlt(targetDc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
  SelectObject(memDc, oldBack);
  DeleteDC(memDc);
  (void)hwnd;
}

LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  auto* st = reinterpret_cast<OverlayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_NCCREATE: {
      auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
      return TRUE;
    }
    case WM_SETCURSOR:
      SetCursor(LoadCursorW(nullptr, IDC_CROSS));
      return TRUE;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(hwnd, &ps);
      if (st) PaintOverlay(hwnd, dc, *st);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_KEYDOWN:
      if (wParam == VK_ESCAPE) {
        DestroyWindow(hwnd);
        return 0;
      }
      if (wParam == VK_SPACE && st && st->dragging && !st->panning) {
        st->panning = true;
        st->panLast = st->current;
        return 0;
      }
      return 0;
    case WM_KEYUP:
      if (wParam == VK_SPACE && st) {
        st->panning = false;
        return 0;
      }
      return 0;
    case WM_RBUTTONDOWN:
      DestroyWindow(hwnd);
      return 0;
    case WM_LBUTTONDOWN:
      if (st) {
        SetCapture(hwnd);
        st->dragging = true;
        st->panning = false;
        st->anchor = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        st->current = st->anchor;
        st->selection = SelectionRect::FromPoints(st->anchor.x, st->anchor.y, st->current.x, st->current.y);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_MOUSEMOVE:
      if (st) {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (st->dragging) {
          if (st->panning || (GetKeyState(VK_SPACE) & 0x8000)) {
            int32_t dx = pt.x - st->panLast.x;
            int32_t dy = pt.y - st->panLast.y;
            st->selection = st->selection.movedBy(dx, dy).clampedTo(0, 0, st->screen->width, st->screen->height);
            st->anchor.x += dx;
            st->anchor.y += dy;
            st->panLast = pt;
          } else {
            st->selection = SelectionRect::FromPoints(st->anchor.x, st->anchor.y, pt.x, pt.y)
                                .clippedTo(0, 0, st->screen->width, st->screen->height);
          }
        }
        st->current = pt;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONUP:
      if (st && st->dragging) {
        ReleaseCapture();
        st->dragging = false;
        st->panning = false;
        if (st->selection.isValid()) {
          st->result.accepted = true;
          st->result.rect = st->selection;
          st->result.releaseScreenPt = {st->screen->x + GET_X_LPARAM(lParam), st->screen->y + GET_Y_LPARAM(lParam)};
          st->result.invertLineBreaks = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        }
        DestroyWindow(hwnd);
      }
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

OverlayResult RunSelectionOverlay(HINSTANCE inst, const CapturedScreen& screen) {
  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = OverlayProc;
  wc.hInstance = inst;
  wc.lpszClassName = kOverlayClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
  RegisterClassExW(&wc);

  OverlayState st;
  st.screen = &screen;
  st.accentRgb = AccentRgb();
  st.hintText = Tr("拖曳框選文字或 QR Code · 按住空白鍵移動 · Esc 取消");
  POINT pt{};
  GetCursorPos(&pt);
  st.current = {pt.x - screen.x, pt.y - screen.y};

  HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kOverlayClass, L"", WS_POPUP,
                              screen.x, screen.y, screen.width, screen.height, nullptr, nullptr, inst, &st);
  if (!hwnd) return {};
  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
  UpdateWindow(hwnd);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return st.result;
}

// MARK: Recognition (Windows.Media.Ocr + Optional Local Model Helper)

std::vector<uint8_t> CropBgra(const CapturedScreen& screen, const SelectionRect& rect) {
  size_t rowBytes = static_cast<size_t>(rect.width) * 4u;
  std::vector<uint8_t> out(rowBytes * static_cast<size_t>(rect.height));
  size_t srcStride = static_cast<size_t>(screen.width) * 4u;
  for (int32_t row = 0; row < rect.height; row++) {
    const uint8_t* src = screen.bgra.data() + static_cast<size_t>(rect.y + row) * srcStride + static_cast<size_t>(rect.x) * 4u;
    std::copy_n(src, rowBytes, out.data() + static_cast<size_t>(row) * rowBytes);
  }
  return out;
}

bool WriteAllHandle(HANDLE h, const void* data, size_t bytes) {
  const auto* p = static_cast<const uint8_t*>(data);
  while (bytes > 0) {
    DWORD written = 0;
    DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes, 1u << 20));
    if (!WriteFile(h, p, chunk, &written, nullptr) || written == 0) return false;
    p += written;
    bytes -= written;
  }
  return true;
}

bool ReadAllHandle(HANDLE h, void* data, size_t bytes) {
  auto* p = static_cast<uint8_t*>(data);
  while (bytes > 0) {
    DWORD got = 0;
    DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes, 1u << 20));
    if (!ReadFile(h, p, chunk, &got, nullptr) || got == 0) return false;
    p += got;
    bytes -= got;
  }
  return true;
}

// Optional downloaded local OCR model runner (<userData>/ocr/<version>/ocr-model.exe) over OcrProtocol.h.
bool TryModelHelper(const std::filesystem::path& modelDir, uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra,
                    bool detectQr, std::vector<OcrBlock>& blocks, std::vector<OcrBarcode>& barcodes) {
  std::filesystem::path helper = modelDir / OcrModel::kWinRunnerName;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(helper, ec)) return false;

  OcrIPC::Request req;
  req.width = w;
  req.height = h;
  req.stride = w * 4u;
  req.format = OcrIPC::PixelFormat::kBgra8;
  req.detectQrCode = detectQr;
  req.languages = {"zh-Hant", "zh-Hans", "en-US", "ja-JP"};
  req.pixels = bgra;
  std::vector<uint8_t> wire;
  if (!OcrIPC::EncodeRequest(req, wire)) return false;

  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr;
  if (!CreatePipe(&inRead, &inWrite, &sa, 0) || !CreatePipe(&outRead, &outWrite, &sa, 0)) {
    if (inRead) CloseHandle(inRead);
    if (inWrite) CloseHandle(inWrite);
    if (outRead) CloseHandle(outRead);
    if (outWrite) CloseHandle(outWrite);
    return false;
  }
  SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);

  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = inRead;
  si.hStdOutput = outWrite;
  si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + helper.wstring() + L"\" \"" + modelDir.wstring() + L"\"";
  BOOL created = CreateProcessW(helper.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                modelDir.c_str(), &si, &pi);
  CloseHandle(inRead);
  CloseHandle(outWrite);
  if (!created) {
    CloseHandle(inWrite);
    CloseHandle(outRead);
    return false;
  }

  // Single 15s deadline spanning write, read, and child exit so a stalled runner never blocks
  // the helper or holds the singleton mutex indefinitely.
  HANDLE doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  bool timedOut = false;
  std::thread watchdog([&, hProc = pi.hProcess]() {
    if (doneEvent && WaitForSingleObject(doneEvent, 15000) == WAIT_TIMEOUT) {
      timedOut = true;
      TerminateProcess(hProc, 1);
    }
  });

  uint32_t reqLen = static_cast<uint32_t>(wire.size());
  bool ok = WriteAllHandle(inWrite, &reqLen, sizeof(reqLen)) && WriteAllHandle(inWrite, wire.data(), wire.size());
  CloseHandle(inWrite);

  uint32_t respLen = 0;
  std::vector<uint8_t> respWire;
  if (ok && ReadAllHandle(outRead, &respLen, sizeof(respLen)) && respLen > 0 && respLen <= OcrIPC::kMaxFrameBytes) {
    respWire.resize(respLen);
    ok = ReadAllHandle(outRead, respWire.data(), respLen);
  } else {
    ok = false;
  }
  CloseHandle(outRead);
  if (!ok) {
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 2000);
  } else if (WaitForSingleObject(pi.hProcess, 2000) == WAIT_TIMEOUT) {
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 2000);
  }
  if (doneEvent) SetEvent(doneEvent);
  watchdog.join();
  if (doneEvent) CloseHandle(doneEvent);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  if (timedOut) ok = false;

  OcrIPC::Response resp;
  if (!ok || !OcrIPC::DecodeResponse(respWire.data(), respWire.size(), resp) || resp.status != OcrIPC::Status::kOk) {
    return false;
  }
  blocks = std::move(resp.blocks);
  barcodes = std::move(resp.barcodes);
  return true;
}

std::vector<winrt::Windows::Media::Ocr::OcrEngine> BuildWindowsOcrEngines() {
  using winrt::Windows::Media::Ocr::OcrEngine;
  std::vector<winrt::Windows::Media::Ocr::OcrEngine> engines;
  std::vector<std::wstring> addedTags;

  auto available = OcrEngine::AvailableRecognizerLanguages();
  auto tryAddTag = [&](std::wstring_view prefix) {
    for (auto const& lang : available) {
      std::wstring tag = lang.LanguageTag().c_str();
      if (_wcsnicmp(tag.c_str(), prefix.data(), prefix.size()) != 0) continue;
      if (std::find(addedTags.begin(), addedTags.end(), tag) != addedTags.end()) continue;
      if (auto engine = OcrEngine::TryCreateFromLanguage(lang)) {
        addedTags.push_back(std::move(tag));
        engines.push_back(std::move(engine));
      }
    }
  };

  // Prioritize CJK recognizers matching active input scripts because Windows CJK OCR packs
  // recognize both CJK and Latin/ASCII, whereas en-US drops all CJK characters.
  bool trad = ReadDword(L"TraditionalChinese", Settings::DefaultValue(Setting::kTraditionalChinese)) != 0;
  bool simp = ReadDword(L"Simplified", Settings::DefaultValue(Setting::kSimplified)) != 0;
  bool jp = ReadDword(L"Japanese", Settings::DefaultValue(Setting::kJapanese)) != 0;
  if (trad) {
    tryAddTag(L"zh-Hant");
    tryAddTag(L"zh-TW");
    tryAddTag(L"zh-HK");
  }
  if (simp) {
    tryAddTag(L"zh-Hans");
    tryAddTag(L"zh-CN");
    tryAddTag(L"zh-SG");
  }
  if (jp) tryAddTag(L"ja");

  for (std::wstring_view tag :
       {std::wstring_view(L"zh-Hant"), std::wstring_view(L"zh-TW"), std::wstring_view(L"zh-Hans"),
        std::wstring_view(L"zh-CN"), std::wstring_view(L"ja")}) {
    tryAddTag(tag);
  }

  if (auto profileEngine = OcrEngine::TryCreateFromUserProfileLanguages()) {
    std::wstring tag = profileEngine.RecognizerLanguage().LanguageTag().c_str();
    if (std::find(addedTags.begin(), addedTags.end(), tag) == addedTags.end()) {
      addedTags.push_back(std::move(tag));
      engines.push_back(std::move(profileEngine));
    }
  }
  for (auto const& lang : available) {
    std::wstring tag = lang.LanguageTag().c_str();
    if (std::find(addedTags.begin(), addedTags.end(), tag) != addedTags.end()) continue;
    if (auto engine = OcrEngine::TryCreateFromLanguage(lang)) {
      addedTags.push_back(std::move(tag));
      engines.push_back(std::move(engine));
    }
  }
  return engines;
}

// Bilinear upscale + solid edge padding + opaque alpha for reliable Windows.Media.Ocr recognition
// on small/tight UI selections (Windows.Media.Ocr often returns empty below ~40px height or
// without breathing room around text).
std::vector<uint8_t> PrepareOcrBgra(uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra, uint32_t scaledW,
                                    uint32_t scaledH, uint32_t pad, uint32_t& outW, uint32_t& outH) {
  outW = scaledW + pad * 2u;
  outH = scaledH + pad * 2u;
  std::vector<uint8_t> out(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u);

  // Fill border with the top-left corner color (opaque) so dark/light themes keep natural contrast.
  uint8_t bgB = bgra.size() >= 4 ? bgra[0] : 255;
  uint8_t bgG = bgra.size() >= 4 ? bgra[1] : 255;
  uint8_t bgR = bgra.size() >= 4 ? bgra[2] : 255;
  for (size_t i = 0; i < out.size(); i += 4) {
    out[i + 0] = bgB;
    out[i + 1] = bgG;
    out[i + 2] = bgR;
    out[i + 3] = 255;
  }

  float scaleX = static_cast<float>(w) / static_cast<float>(std::max(1u, scaledW));
  float scaleY = static_cast<float>(h) / static_cast<float>(std::max(1u, scaledH));
  for (uint32_t y = 0; y < scaledH; y++) {
    float sy = (static_cast<float>(y) + 0.5f) * scaleY - 0.5f;
    sy = std::clamp(sy, 0.0f, static_cast<float>(h - 1));
    uint32_t y0 = static_cast<uint32_t>(sy);
    uint32_t y1 = std::min(y0 + 1, h - 1);
    float fy = sy - static_cast<float>(y0);

    uint8_t* dstRow = out.data() + (static_cast<size_t>(y + pad) * outW + pad) * 4u;
    for (uint32_t x = 0; x < scaledW; x++) {
      float sx = (static_cast<float>(x) + 0.5f) * scaleX - 0.5f;
      sx = std::clamp(sx, 0.0f, static_cast<float>(w - 1));
      uint32_t x0 = static_cast<uint32_t>(sx);
      uint32_t x1 = std::min(x0 + 1, w - 1);
      float fx = sx - static_cast<float>(x0);

      const uint8_t* p00 = bgra.data() + (static_cast<size_t>(y0) * w + x0) * 4u;
      const uint8_t* p10 = bgra.data() + (static_cast<size_t>(y0) * w + x1) * 4u;
      const uint8_t* p01 = bgra.data() + (static_cast<size_t>(y1) * w + x0) * 4u;
      const uint8_t* p11 = bgra.data() + (static_cast<size_t>(y1) * w + x1) * 4u;

      uint8_t* dst = dstRow + static_cast<size_t>(x) * 4u;
      for (int c = 0; c < 3; c++) {
        float top = p00[c] * (1.0f - fx) + p10[c] * fx;
        float bot = p01[c] * (1.0f - fx) + p11[c] * fx;
        dst[c] = static_cast<uint8_t>(std::clamp(std::lround(top * (1.0f - fy) + bot * fy), 0l, 255l));
      }
      dst[3] = 255;
    }
  }
  return out;
}

bool RecognizeWithWindowsOcr(uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra, std::vector<OcrBlock>& blocks) {
  using winrt::Windows::Graphics::Imaging::BitmapAlphaMode;
  using winrt::Windows::Graphics::Imaging::BitmapPixelFormat;
  using winrt::Windows::Graphics::Imaging::SoftwareBitmap;
  using winrt::Windows::Media::Ocr::OcrEngine;
  using winrt::Windows::Security::Cryptography::CryptographicBuffer;

  try {
    auto engines = BuildWindowsOcrEngines();
    if (engines.empty()) return false;

    uint32_t maxDim = OcrEngine::MaxImageDimension();
    if (maxDim == 0) maxDim = 2600;

    // Fit oversized captures (e.g. 4K full-width drag) within OcrEngine::MaxImageDimension().
    uint32_t baseW = w, baseH = h;
    if (baseW > maxDim || baseH > maxDim) {
      float ratio = std::min(static_cast<float>(maxDim) / static_cast<float>(baseW),
                             static_cast<float>(maxDim) / static_cast<float>(baseH));
      baseW = std::max(1u, static_cast<uint32_t>(std::lround(baseW * ratio)));
      baseH = std::max(1u, static_cast<uint32_t>(std::lround(baseH * ratio)));
    }

    bool preferUpscale = (baseW < 320u || baseH < 80u) && (baseW * 2u + 48u <= maxDim) && (baseH * 2u + 48u <= maxDim);
    bool canUpscale = (baseW * 2u + 48u <= maxDim) && (baseH * 2u + 48u <= maxDim);
    std::vector<std::pair<uint32_t, uint32_t>> passes;
    if (preferUpscale) {
      passes.push_back({2u, 24u});
      passes.push_back({1u, 20u});
    } else {
      passes.push_back({1u, 16u});
      if (canUpscale) passes.push_back({2u, 24u});
    }

    for (auto [scale, pad] : passes) {
      uint32_t sw = baseW * scale;
      uint32_t sh = baseH * scale;
      uint32_t prepW = 0, prepH = 0;
      uint32_t effPad = (sw + pad * 2u <= maxDim && sh + pad * 2u <= maxDim) ? pad : 0u;
      std::vector<uint8_t> prep = PrepareOcrBgra(w, h, bgra, sw, sh, effPad, prepW, prepH);
      auto buffer = CryptographicBuffer::CreateFromByteArray(
          winrt::array_view<uint8_t const>(prep.data(), prep.data() + prep.size()));
      auto bitmap = SoftwareBitmap::CreateCopyFromBuffer(buffer, BitmapPixelFormat::Bgra8,
                                                         static_cast<int32_t>(prepW), static_cast<int32_t>(prepH),
                                                         BitmapAlphaMode::Premultiplied);
      float invW = 1.0f / static_cast<float>(std::max(1u, prepW));
      float invH = 1.0f / static_cast<float>(std::max(1u, prepH));

      for (auto const& engine : engines) {
        auto result = engine.RecognizeAsync(bitmap).get();
        for (auto const& line : result.Lines()) {
          for (auto const& word : line.Words()) {
            auto rc = word.BoundingRect();
            OcrBlock block;
            block.text = Narrow(word.Text().c_str());
            block.box = {rc.X * invW, rc.Y * invH, rc.Width * invW, rc.Height * invH, 1.0f};
            blocks.push_back(std::move(block));
          }
        }
        if (!blocks.empty()) return true;
      }
    }
    return true;
  } catch (...) {
    return false;
  }
}

// MARK: Non-Activating Direct2D Toast Notification

struct ToastButton {
  enum class Kind { kToggleBreaks, kOpenUrl, kInsert };
  Kind kind = Kind::kToggleBreaks;
  std::wstring label;
  D2D1_RECT_F rect{};
};

struct ToastState {
  OcrSessionState session;
  OcrAction action = OcrAction::kCopy;
  HWND targetForeground = nullptr;
  bool engineMissing = false;
  bool copyFailed = false;
  bool insertFailed = false;
  bool insertFellBackToCopy = false;
  bool light = false;
  uint32_t accentRgb = 0x14806f;
  float dpiScale = 1.0f;
  bool trackingHover = false;
  int hoveredButton = -1;
  std::vector<ToastButton> buttons;
  ComPtr<ID2D1Factory> d2d;
  ComPtr<ID2D1HwndRenderTarget> target;
  ComPtr<IDWriteFactory> dwrite;
  ComPtr<IDWriteTextFormat> titleFont;
  ComPtr<IDWriteTextFormat> bodyFont;
  ComPtr<IDWriteTextFormat> buttonFont;

  std::wstring statusHeader() const {
    if (engineMissing) return Tr("尚無可用的 OCR 引擎，請在設定下載並切換至本機離線模型");
    const OcrResult& res = session.lastResult();
    if (res.empty()) return Tr("未偵測到文字");
    uint32_t chars = CountChars(session.activeText());
    auto copiedText = [&] {
      return res.kind == OcrKind::kBarcode ? Tr("已複製 QR Code") : FormatCount("已複製 %s 字", chars);
    };
    if (action == OcrAction::kCopyAndInsert) {
      if (copyFailed && insertFailed) return Tr("無法複製");
      if (copyFailed) return FormatCount("已輸入 %s 字", chars);
      if (insertFailed) return copiedText();
      return FormatCount("已複製並輸入 %s 字", chars);
    }
    if (action == OcrAction::kInsert) {
      if (!insertFailed) return FormatCount("已輸入 %s 字", chars);
      return insertFellBackToCopy ? copiedText() : Tr("無法複製");
    }
    if (copyFailed) return Tr("無法複製");
    return copiedText();
  }

  std::wstring previewBody() const {
    const OcrResult& res = session.lastResult();
    if (res.empty()) return L"";
    return Widen(FormatPreview(session.activeText(), 3, 140));
  }

  void rebuildButtons(float width, float height) {
    buttons.clear();
    const OcrResult& res = session.lastResult();
    if (res.empty()) return;
    float x = 16.0f;
    float btnH = 28.0f;
    float y = height - btnH - 12.0f;
    auto push = [&](ToastButton::Kind kind, std::wstring label) {
      float estW = std::max(72.0f, static_cast<float>(label.size()) * 13.0f + 22.0f);
      if (x + estW > width - 14.0f) return;
      buttons.push_back({kind, std::move(label), D2D1::RectF(x, y, x + estW, y + btnH)});
      x += estW + 8.0f;
    };
    if (res.canToggleLineBreaks() && (action != OcrAction::kInsert || insertFellBackToCopy)) {
      push(ToastButton::Kind::kToggleBreaks, Tr(session.keepLineBreaks() ? "移除換行" : "保留換行"));
    }
    if (!res.openableUrl.empty()) {
      push(ToastButton::Kind::kOpenUrl, Tr("開啟連結"));
    }
    if (action == OcrAction::kCopy) {
      push(ToastButton::Kind::kInsert, Tr("插入"));
    }
  }
};

void PaintToast(HWND hwnd, ToastState& st) {
  RECT rc{};
  GetClientRect(hwnd, &rc);
  D2D1_SIZE_U px{static_cast<UINT32>(rc.right - rc.left), static_cast<UINT32>(rc.bottom - rc.top)};
  if (px.width == 0 || px.height == 0) return;

  if (!st.target) {
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = props.dpiY = 96.0f * st.dpiScale;
    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(hwnd, px);
    if (FAILED(st.d2d->CreateHwndRenderTarget(props, hwndProps, &st.target))) return;
  } else {
    st.target->Resize(px);
  }

  float dipW = px.width / st.dpiScale;
  float dipH = px.height / st.dpiScale;
  st.rebuildButtons(dipW, dipH);

  D2D1_COLOR_F bg = st.light ? D2D1::ColorF(0.97f, 0.97f, 0.98f, 1.0f) : D2D1::ColorF(0.11f, 0.12f, 0.14f, 1.0f);
  D2D1_COLOR_F border = st.light ? D2D1::ColorF(0.82f, 0.84f, 0.87f, 1.0f) : D2D1::ColorF(0.24f, 0.27f, 0.31f, 1.0f);
  D2D1_COLOR_F fg = st.light ? D2D1::ColorF(0.10f, 0.11f, 0.13f, 1.0f) : D2D1::ColorF(0.95f, 0.96f, 0.98f, 1.0f);
  D2D1_COLOR_F sub = st.light ? D2D1::ColorF(0.32f, 0.35f, 0.40f, 1.0f) : D2D1::ColorF(0.75f, 0.78f, 0.83f, 1.0f);
  D2D1_COLOR_F accent = ColorFromRgb(st.accentRgb, 1.0f);

  ComPtr<ID2D1SolidColorBrush> borderBrush, fgBrush, subBrush, accentBrush, btnBrush, btnHoverBrush;
  st.target->CreateSolidColorBrush(border, &borderBrush);
  st.target->CreateSolidColorBrush(fg, &fgBrush);
  st.target->CreateSolidColorBrush(sub, &subBrush);
  st.target->CreateSolidColorBrush(accent, &accentBrush);
  st.target->CreateSolidColorBrush(st.light ? D2D1::ColorF(0.90f, 0.92f, 0.94f, 1.0f) : D2D1::ColorF(0.18f, 0.20f, 0.24f, 1.0f), &btnBrush);
  st.target->CreateSolidColorBrush(ColorFromRgb(st.accentRgb, st.light ? 0.18f : 0.34f), &btnHoverBrush);

  st.target->BeginDraw();
  st.target->Clear(bg);
  st.target->DrawRectangle(D2D1::RectF(0.5f, 0.5f, dipW - 0.5f, dipH - 0.5f), borderBrush.Get(), 1.0f);
  st.target->FillRectangle(D2D1::RectF(0.0f, 0.0f, 4.0f, dipH), accentBrush.Get());

  std::wstring header = st.statusHeader();
  st.target->DrawTextW(header.c_str(), static_cast<UINT32>(header.size()), st.titleFont.Get(),
                       D2D1::RectF(16.0f, 11.0f, dipW - 14.0f, 34.0f), fgBrush.Get());

  std::wstring body = st.previewBody();
  if (!body.empty()) {
    float bodyBottom = st.buttons.empty() ? dipH - 12.0f : dipH - 46.0f;
    st.target->DrawTextW(body.c_str(), static_cast<UINT32>(body.size()), st.bodyFont.Get(),
                         D2D1::RectF(16.0f, 36.0f, dipW - 14.0f, bodyBottom), subBrush.Get(),
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }

  for (size_t i = 0; i < st.buttons.size(); i++) {
    const auto& b = st.buttons[i];
    bool hover = static_cast<int>(i) == st.hoveredButton;
    D2D1_ROUNDED_RECT rr{b.rect, 6.0f, 6.0f};
    st.target->FillRoundedRectangle(rr, hover ? btnHoverBrush.Get() : btnBrush.Get());
    st.target->DrawRoundedRectangle(rr, hover ? accentBrush.Get() : borderBrush.Get(), 1.0f);
    st.target->DrawTextW(b.label.c_str(), static_cast<UINT32>(b.label.size()), st.buttonFont.Get(),
                         b.rect, fgBrush.Get());
  }

  if (st.target->EndDraw() == D2DERR_RECREATE_TARGET) {
    st.target.Reset();
  }
}

LRESULT CALLBACK ToastProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  auto* st = reinterpret_cast<ToastState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (msg) {
    case WM_NCCREATE: {
      auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
      return TRUE;
    }
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(hwnd, &ps);
      if (st) PaintToast(hwnd, *st);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE:
      if (st) {
        if (!st->trackingHover) {
          TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
          TrackMouseEvent(&tme);
          st->trackingHover = true;
          KillTimer(hwnd, kToastDismissTimer);
        }
        float x = GET_X_LPARAM(lParam) / st->dpiScale;
        float y = GET_Y_LPARAM(lParam) / st->dpiScale;
        int hit = -1;
        for (size_t i = 0; i < st->buttons.size(); i++) {
          const auto& r = st->buttons[i].rect;
          if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
            hit = static_cast<int>(i);
            break;
          }
        }
        if (hit != st->hoveredButton) {
          st->hoveredButton = hit;
          InvalidateRect(hwnd, nullptr, FALSE);
        }
      }
      return 0;
    case WM_MOUSELEAVE:
      if (st) {
        st->trackingHover = false;
        st->hoveredButton = -1;
        SetTimer(hwnd, kToastDismissTimer, kToastLeaveMs, nullptr);
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONDOWN:
      if (st) {
        float x = GET_X_LPARAM(lParam) / st->dpiScale;
        float y = GET_Y_LPARAM(lParam) / st->dpiScale;
        for (const auto& b : st->buttons) {
          if (x >= b.rect.left && x <= b.rect.right && y >= b.rect.top && y <= b.rect.bottom) {
            if (b.kind == ToastButton::Kind::kToggleBreaks) {
              if (auto updated = st->session.toggleLineBreaks()) {
                if (st->action != OcrAction::kInsert || st->insertFellBackToCopy) {
                  bool copied = CopyToClipboard(*updated, hwnd);
                  st->copyFailed = !copied;
                  if (st->action == OcrAction::kInsert) st->insertFellBackToCopy = copied;
                }
                SetTimer(hwnd, kToastDismissTimer, kToastHoldMs, nullptr);
                InvalidateRect(hwnd, nullptr, FALSE);
              }
            } else if (b.kind == ToastButton::Kind::kOpenUrl) {
              const std::string& url = st->session.lastResult().openableUrl;
              if (!url.empty()) {
                ShellExecuteW(nullptr, L"open", Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
              }
              DestroyWindow(hwnd);
            } else if (b.kind == ToastButton::Kind::kInsert) {
              std::string text = st->session.activeText();
              HWND targetFg = st->targetForeground;
              DestroyWindow(hwnd);
              if (!InsertTextAtFocus(text, targetFg)) {
                CopyToClipboard(text);
              }
            }
            return 0;
          }
        }
        DestroyWindow(hwnd);
      }
      return 0;
    case WM_RBUTTONDOWN:
      DestroyWindow(hwnd);
      return 0;
    case WM_TIMER:
      if (wParam == kToastDismissTimer) DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd, kToastDismissTimer);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ShowToast(HINSTANCE inst, ToastState& st, POINT anchorScreenPt) {
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, st.d2d.GetAddressOf()))) return;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(st.dwrite.GetAddressOf())))) return;
  st.dwrite->CreateTextFormat(Layout::kTextFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"zh-TW", &st.titleFont);
  st.dwrite->CreateTextFormat(Layout::kTextFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"zh-TW", &st.bodyFont);
  st.dwrite->CreateTextFormat(Layout::kTextFont, nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"zh-TW", &st.buttonFont);
  if (!st.titleFont || !st.bodyFont || !st.buttonFont) return;
  st.buttonFont->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  st.buttonFont->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = ToastProc;
  wc.hInstance = inst;
  wc.lpszClassName = kToastClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  RegisterClassExW(&wc);

  HMONITOR mon = MonitorFromPoint(anchorScreenPt, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(mon, &mi);
  UINT dpi = GetDpiForSystem();
  st.dpiScale = std::max(1.0f, dpi / 96.0f);

  bool hasBody = !st.session.lastResult().empty();
  int toastW = static_cast<int>(std::lround(360.0f * st.dpiScale));
  int toastH = static_cast<int>(std::lround((hasBody ? 142.0f : 52.0f) * st.dpiScale));
  int margin = static_cast<int>(std::lround(18.0f * st.dpiScale));
  int x = mi.rcWork.right - toastW - margin;
  int y = mi.rcWork.bottom - toastH - margin;

  HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kToastClass, L"", WS_POPUP,
                              x, y, toastW, toastH, nullptr, nullptr, inst, &st);
  if (!hwnd) return;
  DWORD corner = DWMWCP_ROUND;
  DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  UpdateWindow(hwnd);
  SetTimer(hwnd, kToastDismissTimer, kToastHoldMs, nullptr);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  std::wstring mutexName = L"Local\\ProjectKeyOcr-" + UserSid();
  HANDLE single = CreateMutexW(nullptr, TRUE, mutexName.c_str());
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (single) CloseHandle(single);
    return 0;
  }

  winrt::init_apartment(winrt::apartment_type::single_threaded);

  HWND initialForeground = GetForegroundWindow();
  auto screen = CaptureVirtualScreen();
  if (!screen) {
    if (single) CloseHandle(single);
    return 1;
  }

  OverlayResult pick = RunSelectionOverlay(inst, *screen);
  if (!pick.accepted) {
    if (single) CloseHandle(single);
    return 0;
  }

  bool defaultKeepBreaks = ReadDword(L"OcrKeepLineBreaks", Settings::DefaultValue(Setting::kOcrKeepLineBreaks)) != 0;
  bool detectQr = ReadDword(L"OcrQrCode", Settings::DefaultValue(Setting::kOcrQrCode)) != 0;
  OcrAction action = static_cast<OcrAction>(
      std::clamp(ReadDword(L"OcrAction", Settings::DefaultValue(Setting::kOcrAction)), 0, 2));
  OcrEngineMode engineMode = static_cast<OcrEngineMode>(
      std::clamp(ReadDword(L"OcrEngine", Settings::DefaultValue(Setting::kOcrEngine)), 0, 1));

  ToastState toast;
  toast.action = action;
  toast.targetForeground = initialForeground;
  toast.light = UseLightToast(ReadDword(L"Appearance", Settings::DefaultValue(Setting::kAppearance)));
  toast.accentRgb = AccentRgb();

  uint64_t gen = toast.session.beginCapture(defaultKeepBreaks);
  toast.session.beginRecognize(gen, pick.invertLineBreaks);

  std::vector<uint8_t> cropped = CropBgra(*screen, pick.rect);
  screen.reset();  // release full-screen capture before running OCR

  std::vector<OcrBlock> blocks;
  std::vector<OcrBarcode> barcodes;
  bool recognized = false;
  if (detectQr) {
    barcodes = DecodeQrBgra(cropped.data(), static_cast<uint32_t>(pick.rect.width),
                            static_cast<uint32_t>(pick.rect.height), static_cast<uint32_t>(pick.rect.width) * 4u);
    if (!barcodes.empty()) recognized = true;
  }
  if (!recognized && engineMode == OcrEngineMode::kModel) {
    std::wstring dataDir = UserDataDir();
    if (!dataDir.empty()) {
      std::filesystem::path modelDir = OcrModel::FindInstalled(dataDir);
      if (!modelDir.empty()) {
        recognized = TryModelHelper(modelDir, static_cast<uint32_t>(pick.rect.width),
                                    static_cast<uint32_t>(pick.rect.height), cropped, detectQr, blocks, barcodes);
      }
    }
  }
  if (!recognized) {
    recognized = RecognizeWithWindowsOcr(static_cast<uint32_t>(pick.rect.width),
                                         static_cast<uint32_t>(pick.rect.height), cropped, blocks);
  }

  OcrOptions opts;
  opts.keepLineBreaks = toast.session.keepLineBreaks();
  opts.detectQrCode = detectQr;
  opts.cleanCjkSpaces = true;
  OcrResult result = BuildResult(blocks, barcodes, opts);
  toast.engineMissing = !recognized;
  toast.session.complete(gen, std::move(result));

  if (!toast.session.lastResult().empty()) {
    std::string text = toast.session.activeText();
    if (action == OcrAction::kCopy || action == OcrAction::kCopyAndInsert) {
      toast.copyFailed = !CopyToClipboard(text);
    }
    if (action == OcrAction::kCopyAndInsert) {
      toast.insertFailed = !InsertTextAtFocus(text, initialForeground);
    } else if (action == OcrAction::kInsert) {
      if (!InsertTextAtFocus(text, initialForeground)) {
        toast.insertFailed = true;
        toast.insertFellBackToCopy = CopyToClipboard(text);
        toast.copyFailed = !toast.insertFellBackToCopy;
      }
    }
  }

  ShowToast(inst, toast, pick.releaseScreenPt);
  if (single) CloseHandle(single);
  return 0;
}
