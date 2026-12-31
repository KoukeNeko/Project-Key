#include "Server/CandidateWindow.h"

#include <dwmapi.h>
#include <uiautomation.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include "Common/Protocol.h"
#include "Common/Win.h"

using Microsoft::WRL::ComPtr;

namespace ProjectKey {

using namespace Layout;

namespace {

using Protocol::kBadgeClass;
using Protocol::kCandidateClass;
constexpr UINT_PTR kAnimationTimer = 1;
constexpr UINT_PTR kAutoHideTimer = 2;
constexpr UINT kFrameMs = 16;  // 60 FPS for software WARP animations
constexpr ULONGLONG kSystemSettingCacheMs = 1000;

struct SystemSettingCache {
  ULONGLONG lightCheckedAt = 0;
  bool lightTheme = false;
  ULONGLONG motionCheckedAt = 0;
  bool reducesMotion = false;
};

SystemSettingCache& CachedSystemSettings() {
  static SystemSettingCache cache;
  return cache;
}

void InvalidateSystemSettingCache() {
  auto& cache = CachedSystemSettings();
  cache.lightCheckedAt = 0;
  cache.motionCheckedAt = 0;
}

D2D1_COLOR_F Color(uint32_t rgb, float alpha = 1) {
  return D2D1::ColorF(((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, alpha);
}

bool ReducesMotion() {
  auto& cache = CachedSystemSettings();
  ULONGLONG now = GetTickCount64();
  if (cache.motionCheckedAt == 0 || now - cache.motionCheckedAt >= kSystemSettingCacheMs) {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    cache.reducesMotion = !animate;
    cache.motionCheckedAt = now ? now : 1;
  }
  return cache.reducesMotion;
}

bool SameRect(const RECT& a, const RECT& b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool SamePanelContent(const PanelContent& a, const PanelContent& b) {
  return a.segments == b.segments && a.doubtful == b.doubtful && a.activeSegment == b.activeSegment &&
         a.pendingReading == b.pendingReading && a.caret == b.caret && a.showsProof == b.showsProof &&
         a.spelling == b.spelling && a.keyHint == b.keyHint && a.replacedText == b.replacedText &&
         a.rows == b.rows && a.columns == b.columns && a.selectedRow == b.selectedRow &&
         a.labels == b.labels && a.selection == b.selection && a.pageLabel == b.pageLabel &&
         a.expanded == b.expanded && a.gridAligned == b.gridAligned && a.excluding == b.excluding &&
         a.vertical == b.vertical && a.transient == b.transient &&
         ((!a.symbolKeyboard && !b.symbolKeyboard) ||
          (a.symbolKeyboard && b.symbolKeyboard && *a.symbolKeyboard == *b.symbolKeyboard));
}

// Ease-out cubic.
float Ease(float t) {
  return 1 - std::pow(1 - t, 3.f);
}

RECT WorkArea(const RECT& anchor) {
  MONITORINFO info{sizeof(info)};
  GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &info);
  return info.rcWork;
}

UINT DpiOf(HWND owner) {
  UINT dpi = owner ? GetDpiForWindow(owner) : 0;
  return dpi ? dpi : GetDpiForSystem();
}

bool IsEmpty(const D2D1_RECT_F& r) {
  return r.right <= r.left || r.bottom <= r.top;
}

bool SameRect(const D2D1_RECT_F& a, const D2D1_RECT_F& b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// One line of text laid out with a format, and where to draw it.
struct Line {
  ComPtr<IDWriteTextLayout> layout;
  float width = 0, height = 0, baseline = 0;
};

Line Measure(const Fonts& fonts, const std::wstring& text, IDWriteTextFormat* format) {
  Line line;
  fonts.factory()->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, 10000, 1000, &line.layout);
  if (!line.layout) return line;
  DWRITE_LINE_METRICS metrics{};
  UINT32 count = 0;
  line.layout->GetLineMetrics(&metrics, 1, &count);
  line.height = metrics.height;
  line.baseline = metrics.baseline;
  DWRITE_TEXT_METRICS textMetrics{};
  if (SUCCEEDED(line.layout->GetMetrics(&textMetrics))) line.width = std::ceil(textMetrics.widthIncludingTrailingWhitespace);
  return line;
}

// Draws one line centered vertically in a line box starting at `top`.
void DrawLine(ID2D1RenderTarget* target, const Line& line, float x, float top, float lineHeight, ID2D1Brush* brush) {
  if (line.layout) {
    target->DrawTextLayout(D2D1::Point2F(x, top + (lineHeight - line.height) / 2), line.layout.Get(), brush,
                           D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
  }
}

ComPtr<ID2D1SolidColorBrush> Brush(ID2D1RenderTarget* target, D2D1_COLOR_F color) {
  ComPtr<ID2D1SolidColorBrush> brush;
  target->CreateSolidColorBrush(color, &brush);
  return brush;
}

// Windows 11 rounds the corners and draws the border and shadow; its 22H2 brings the system backdrops.
// Before them the windows take Windows 10's Fluent Design: square, edged in a 1px line, over Acrylic.
bool RoundsCorners() {
  return WindowsBuild() >= kWindows11Build;
}

float PillRadius() {
  return RoundsCorners() ? kPillRadius : 0;
}

// 淺色, or 自動 and the materials while apps are in Windows' light mode; cached briefly and
// invalidated on WM_SETTINGCHANGE so a switch takes effect without hitting the registry on every key.
bool LightOf(int appearance) {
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
constexpr Palette kDarkPalette{kBackground, kLine, kText, kMuted, 0.35f, 0.5f};
constexpr Palette kLightPalette{Light::kBackground, Light::kLine, Light::kText, Light::kMuted, 0.15f, 0.12f};

const Palette& PaletteOf(bool light) {
  return light ? kLightPalette : kDarkPalette;
}

// Windows 11 draws the rounded corners, the 1px border and the shadow; the
// materials (Acrylic, Mica, Mica Alt) show behind transparent content, tinted
// light or dark as the window is. Windows 10 ignores the attributes it lacks (DrawEdge draws the border). Flyouts (CandidateWindow) use DWMWCP_ROUND (8px,
// OverlayCornerRadius); small tooltips/badges (ModeBadge) use DWMWCP_ROUNDSMALL (4px, ControlCornerRadius).
void ApplyAppearance(HWND hwnd, int material, bool light, DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND) {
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

// What a window fills its client area with: the background, a tint of it over
// Acrylic, or nothing over Mica. The system backdrop's Acrylic has a tint of its own;
// Windows 10's shows the window behind as is, so it takes the heavy one.
D2D1_COLOR_F Fill(int material, bool light) {
  uint32_t background = PaletteOf(light).background;
  float acrylicTint = HasSystemBackdrops() ? kAcrylicTint : kHeavyAcrylicTint;
  return material == 0 ? Color(background) : material == 1 ? Color(background, acrylicTint) : D2D1::ColorF(0, 0, 0, 0);
}

// A muted or accent color for text and marks, halfway to the text color over Acrylic, where it
// would fade into the window behind.
uint32_t Legible(uint32_t color, int material, bool light) {
  return material == 1 ? Mix(color, PaletteOf(light).text, 0.5) : color;
}

// Windows 10 edges its flyouts in a 1px line, which Windows 11 draws itself.
void DrawEdge(ID2D1RenderTarget* target, float width, float height, float scale, bool light) {
  if (RoundsCorners()) return;
  float pixel = 1 / scale;
  auto line = Brush(target, Color(PaletteOf(light).line));
  target->DrawRectangle(D2D1::RectF(pixel / 2, pixel / 2, width - pixel / 2, height - pixel / 2), line.Get(), pixel);
}

void Cloak(HWND hwnd, BOOL on) {
  DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &on, sizeof(on));
}

// Two compositions: DWM brings up a new material over the first and shows it in the second.
void WaitForMaterial() {
  DwmFlush();
  DwmFlush();
}

void RegisterClassOnce(const wchar_t* name, WNDPROC proc, UINT style) {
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

}  // namespace

// MARK: Candidate window

CandidateWindow::~CandidateWindow() {
  close();
}

void CandidateWindow::close() {
  if (hwnd_) DestroyWindow(hwnd_);  // WM_NCDESTROY forgets it
}

LRESULT CALLBACK CandidateWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
  }
  auto* self = reinterpret_cast<CandidateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (message) {
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(hwnd, &ps);
      if (self) self->paint();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_TIMER:
      if (self && wParam == kAnimationTimer) self->tick();
      else if (self && wParam == kAutoHideTimer) {
        KillTimer(hwnd, kAutoHideTimer);
        self->hide(kBadgeFadeOutMs);
      }
      return 0;
    case WM_NCHITTEST: {
      // Only what a click does something on takes it; elsewhere it goes to the app.
      // For the keyboard-style symbol table, keep the whole window interactive so gaps between keys
      // never click through to the app behind it.
      POINT at{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
      if (!self) return HTTRANSPARENT;
      if (self->content_ && self->content_->symbolKeyboard && !self->hiding_) return HTCLIENT;
      ScreenToClient(hwnd, &at);
      return self->hitAt(at).kind != PanelHit::kNone ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_SETCURSOR:
      if (self && LOWORD(lParam) == HTCLIENT && self->content_ && self->content_->symbolKeyboard) {
        SetCursor(LoadCursorW(nullptr, (self->draggingSymbol_ || self->hoverDrag_) ? IDC_SIZEALL : IDC_ARROW));
        return TRUE;
      }
      break;
    case WM_MOUSEMOVE:
      if (self) {
        if (self->draggingSymbol_) {
          POINT screen{};
          if (GetCursorPos(&screen)) {
            RECT cur = self->frame();
            const int w = cur.right - cur.left;
            const int h = cur.bottom - cur.top;
            const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
            const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
            const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
            const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
            int x = screen.x - self->dragOffset_.x;
            int y = screen.y - self->dragOffset_.y;
            if (vw > 0 && vh > 0) {
              x = std::clamp(x, vx - w + 48, vx + vw - 48);
              y = std::clamp(y, vy, vy + vh - 36);
            }
            self->symbolDraggedPos_ = POINT{x, y};
            self->placed_ = {x, y, x + w, y + h};
            self->badge_.avoid(self->placed_);
            SetWindowPos(hwnd, HWND_TOPMOST, x, y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
            if (self->dragged) self->dragged();
          }
          return 0;
        }
        TRACKMOUSEEVENT leave{sizeof(leave), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&leave);
        self->hoverAt({static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))});
      }
      return 0;
    case WM_MOUSELEAVE:
      if (self) {
        self->hoverAt({-1, -1});
        self->wheelRest_ = 0;
      }
      return 0;
    case WM_LBUTTONDOWN:
      if (self) {
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        if (self->isDragHandleAt(pt)) {
          RECT r = self->frame();
          if (self->resizing_) {
            self->resizing_ = false;
            self->oldContent_.reset();
            self->progress_ = 1;
            if (!self->sliding_ && !self->fading_) KillTimer(hwnd, kAnimationTimer);
            const int tw = self->resize_.target.width;
            const int th = self->resize_.target.height;
            r = {r.left, r.top, r.left + tw, r.top + th};
            self->placed_ = r;
            SetWindowPos(hwnd, HWND_TOPMOST, r.left, r.top, tw, th, SWP_NOACTIVATE);
          }
          POINT screen{};
          GetCursorPos(&screen);
          self->draggingSymbol_ = true;
          self->hoverDrag_ = true;
          self->pressed_ = {};
          self->dragOffset_ = {screen.x - r.left, screen.y - r.top};
          SetCapture(hwnd);
          SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
        self->pressed_ = self->hitAt(pt);
      }
      return 0;
    case WM_LBUTTONUP:
      if (self) {
        if (self->draggingSymbol_) {
          self->draggingSymbol_ = false;
          if (GetCapture() == hwnd) ReleaseCapture();
          self->hoverAt({static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))});
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
        PanelHit hit = self->hitAt({static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))});
        PanelHit pressed = std::exchange(self->pressed_, {});
        if (hit.kind != PanelHit::kNone && hit.kind == pressed.kind && hit.row == pressed.row && hit.index == pressed.index) self->clicked(hit);
      }
      return 0;
    case WM_CAPTURECHANGED:
      if (self && self->draggingSymbol_) {
        self->draggingSymbol_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_MOUSEWHEEL:
      if (self && self->scrolled && self->clicked && self->content_ && !self->hiding_) {
        self->wheelRest_ += GET_WHEEL_DELTA_WPARAM(wParam);
        int notches = self->wheelRest_ / WHEEL_DELTA;
        self->wheelRest_ -= notches * WHEEL_DELTA;
        if (notches) self->scrolled(-notches);  // turned away from the user: back
      }
      return 0;
    case WM_NCACTIVATE:
      // Mica draws only on an active frame, and this window never takes focus: keep its frame active.
      return DefWindowProcW(hwnd, message, TRUE, lParam);
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_SETTINGCHANGE:
      InvalidateSystemSettingCache();
      break;
    case WM_NCDESTROY:
      if (self) {
        self->hwnd_ = nullptr;
        self->resetTarget();
        self->content_.reset();
        self->oldContent_.reset();
        self->wordLines_.clear();
        self->labelLines_.clear();
        self->cachedLabels_.clear();
        self->cachedPageLabel_.clear();
        self->pageLine_ = {};
        self->reservedPageWidth_ = 0;
        self->symbolLayout_.reset();
        self->draggingSymbol_ = false;
        self->hoverDrag_ = false;
        self->symbolDraggedPos_.reset();
        self->lastAccent_ = 0;
        self->sliding_ = self->resizing_ = self->fading_ = self->hiding_ = self->cloaked_ = false;
        self->announced_.clear();
      }
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool CandidateWindow::isDragHandleAt(POINT client) const {
  if (!content_ || !content_->symbolKeyboard || !symbolLayout_ || hiding_) return false;
  return IsSymbolDragArea(*symbolLayout_, client.x / scale_, client.y / scale_);
}

void CandidateWindow::hoverAt(POINT client) {
  const bool nextHoverDrag = isDragHandleAt(client);
  PanelHit hit = nextHoverDrag ? PanelHit{} : hitAt(client);
  bool hoverable = hit.kind == PanelHit::kCandidate ||
                   (content_ && content_->symbolKeyboard && hit.kind != PanelHit::kNone);
  if (!hoverable) hit = {};
  if (nextHoverDrag == hoverDrag_ && hit.kind == hover_.kind && hit.row == hover_.row && hit.index == hover_.index) return;
  hoverDrag_ = nextHoverDrag;
  hover_ = hit;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

PanelHit CandidateWindow::hitAt(POINT client) const {
  if (!clicked || !content_ || hiding_) return {};
  if (content_->symbolKeyboard && symbolLayout_) {
    return HitSymbolKeyboard(*symbolLayout_, client.x / scale_, client.y / scale_);
  }
  return HitCandidates(cells_, !content_->pageLabel.empty() && !content_->vertical, cellsRight(), client.x / scale_, client.y / scale_ - shownRowTop());
}

bool CandidateWindow::ensureWindow() {
  if (hwnd_) return true;
  if (!fonts_.ok()) return false;
  if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return false;
  if (!roundCaps_) {
    factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                            D2D1_LINE_JOIN_ROUND),
                                nullptr, 0, &roundCaps_);
  }
  if (labelWidth_ <= 0) labelWidth_ = fonts_.widthOf(L"6", fonts_.label());
  RegisterClassOnce(kCandidateClass, WindowProc, CS_DROPSHADOW);
  // Layered for its opacity (applyFade), which takes the material along.
  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, kCandidateClass, L"", WS_POPUP, 0, 0, 1, 1,
                          nullptr, nullptr, gInstance, this);
  if (!hwnd_) return false;
  SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
  applyAppearance(0, false);
  return true;
}

bool CandidateWindow::useAppearance(int appearance) {
  int material = MaterialOf(appearance);
  bool light = LightOf(appearance);
  if (material != material_ || light != light_) {
    applyAppearance(material, light);
    return true;
  }
  return false;
}

void CandidateWindow::applyAppearance(int material, bool light) {
  material_ = material;
  light_ = light;
  ApplyAppearance(hwnd_, material_, light_);
  resetTarget();
  settling_ = true;
}

void CandidateWindow::resetTarget() {
  solidBrush_.Reset();
  target_.Reset();
  targetSize_ = {0, 0};
}

ID2D1SolidColorBrush* CandidateWindow::solidBrush(D2D1_COLOR_F color) {
  if (!solidBrush_) {
    if (!target_ || FAILED(target_->CreateSolidColorBrush(color, &solidBrush_))) return nullptr;
  } else {
    solidBrush_->SetColor(color);
  }
  return solidBrush_.Get();
}

void CandidateWindow::updateHoverFromCursor() {
  POINT pointer;
  PanelHit nextHover{};
  if (GetCursorPos(&pointer) && ScreenToClient(hwnd_, &pointer)) {
    PanelHit hit = hitAt(pointer);
    if (hit.kind == PanelHit::kCandidate || (content_ && content_->symbolKeyboard && hit.kind != PanelHit::kNone)) {
      nextHover = hit;
    }
  }
  hover_ = nextHover;
}

float CandidateWindow::proofHeight() const {
  return content_ && content_->showsProof ? ProofRowHeight(!content_->spelling.empty()) : 0;
}

float CandidateWindow::rowHeight() const {
  return content_ ? RowsHeight(cells_, content_->vertical && !content_->pageLabel.empty()) : 0;
}

float CandidateWindow::keyWidth(const PanelContent& c) const {
  return std::max(kKeyHeight, fonts_.widthOf(Widen(c.keyHint), fonts_.key()) + 2 * kKeyPadding);
}

// The first row's end: with more rows, the page label and a chevron, down while folded and
// up while unfolded. Width reserves the widest label for the current page count (e.g. 99/99
// for two-digit totals), so the tail does not change as the page does.
float CandidateWindow::cellsRight() const {
  return CellsRight(cells_, !content_->pageLabel.empty(), content_->gridAligned, fonts_.columnWidth(), content_->columns);
}

float CandidateWindow::tailWidth() const {
  float label = content_->pageLabel == cachedPageLabel_
                    ? reservedPageWidth_
                    : fonts_.widthOf(Widen(ReservedPageLabel(content_->pageLabel)), fonts_.page());
  return kPageLeft + label + kChevronGap + kChevronWidth + kChevronInset;
}

D2D1_SIZE_F CandidateWindow::fittingSize() const {
  if (content_->symbolKeyboard) {
    return D2D1::SizeF(SymbolMetrics::kWidth, SymbolMetrics::kHeight);
  }
  float width = 0;
  if (content_->showsProof) {
    std::string sentence;
    for (const std::string& segment : content_->segments) sentence += segment;
    sentence += content_->pendingReading;
    float key = content_->keyHint.empty() ? 0 : kKeyGap + keyWidth(*content_);
    if (!content_->replacedText.empty()) key += fonts_.widthOf(Widen(content_->replacedText) + kReplacedArrow, fonts_.proof());
    width = std::max(width, kProofLeft + fonts_.widthOf(Widen(sentence), fonts_.proof()) + key + kProofRight);
    width = std::max(width, kProofLeft + fonts_.widthOf(Widen(content_->spelling), fonts_.proof()) + kProofRight);
  }
  if (!content_->rows.empty()) {
    // The same from typing to choosing: a row is as wide as its cells, and a page label and chevron follow;
    // 直式's page label is under the column.
    bool tail = !content_->pageLabel.empty() && !content_->vertical;
    width = std::max(width, cellsRight() + (tail ? tailWidth() : kRowLeft));
  }
  float separator = content_->showsProof && !content_->rows.empty() ? 1.f : 0.f;
  return D2D1::SizeF(width, proofHeight() + separator + rowHeight());
}

float CandidateWindow::rowTop() const {
  bool both = content_->showsProof && !content_->rows.empty();
  return proofBelow_ ? 0 : proofHeight() + (both ? 1 : 0);
}

D2D1_RECT_F CandidateWindow::selectionRect() const {
  if (!content_ || content_->symbolKeyboard) return {};
  const auto& rows = content_->rows;
  // While typing (selectedRow -1), the one row, drawn as when choosing though its digits type
  // Zhuyin, so choosing from it changes nothing on screen.
  int labeledRow = std::max(0, content_->selectedRow);
  if (labeledRow >= static_cast<int>(rows.size())) return {};
  const auto& row = rows[labeledRow];
  if (content_->selection < 0 || content_->selection >= static_cast<int>(row.size())) return {};
  CellBox box = cells_[labeledRow][content_->selection];
  float top = kRowTop + labeledRow * (kCellHeight + kCellGap) + box.top;
  return D2D1::RectF(box.left, top, box.left + box.width, top + kCellHeight);
}

float CandidateWindow::shownRowTop() const {
  return oldRowTop_ + (rowTop() - oldRowTop_) * progress_;
}

// Whether the proof row fades between two places rather than staying where it is.
bool CandidateWindow::proofMoves() const {
  return oldContent_ && (oldContent_->showsProof != content_->showsProof || oldProofBelow_ != proofBelow_);
}

D2D1_RECT_F CandidateWindow::shownSelectionRect() const {
  if (!sliding_) return pillTo_;
  float t = Ease(std::min(1.f, static_cast<float>(GetTickCount64() - slideStart_) / kSlideMs));
  auto mix = [t](float a, float b) { return a + (b - a) * t; };
  return D2D1::RectF(mix(pillFrom_.left, pillTo_.left), mix(pillFrom_.top, pillTo_.top), mix(pillFrom_.right, pillTo_.right),
                     mix(pillFrom_.bottom, pillTo_.bottom));
}

CandidateWindow::Placement CandidateWindow::placeAt(const PanelContent& content, const TextAnchor& anchor, D2D1_SIZE_F size,
                                                    int extra, float dpiScale, float proofScale, int extraWidth) const {
  int width = static_cast<int>(std::ceil(size.width * scale_)), height = static_cast<int>(std::ceil(size.height * scale_));
  if (content.symbolKeyboard && symbolDraggedPos_) {
    RECT frame{symbolDraggedPos_->x, symbolDraggedPos_->y, symbolDraggedPos_->x + width, symbolDraggedPos_->y + height};
    return {frame, proofBelow_, false, Metrics::LineSide::kNone};
  }
  const RECT& line = anchor.rect;
  RECT work = WorkArea(line);
  int gap = static_cast<int>(std::lround(kGapToText * dpiScale));
  RECT frame;
  int needed = content.symbolKeyboard
                   ? height + extra
                   : PlacementHeight(content.vertical, content.columns, dpiScale,
                                     ProofRowHeight(!content.spelling.empty()) * proofScale, height + extra);
  bool column = content.vertical && !content.rows.empty();
  bool pagedColumn = column && !content.pageLabel.empty();
  if (anchor.verticalText) {
    // As above or below, the side holds what the window grows into: the unfolded grid.
    bool unfolds = !content.vertical && !content.symbolKeyboard;
    int grid = unfolds ? static_cast<int>(std::ceil((GridRight(fonts_.columnWidth(), content.columns) + tailWidth()) * scale_)) : 0;
    Metrics::LineSide side = SideOfLine(work.right - line.right - gap, line.left - gap - work.left,
                                        std::max({width, grid, extraWidth}));
    if (side != Metrics::LineSide::kNone) {
      frame.left = BesideLineX(side, line.left, line.right, gap, width);
      frame.top = std::max(work.top, std::min<LONG>(line.top, work.bottom - needed));
      frame.right = frame.left + width;
      frame.bottom = frame.top + height;
      return {frame, false, pagedColumn, side};
    }
  }
  bool proofBelow = PlaceAbove(line.top - gap - work.top, work.bottom - line.bottom - gap, needed);
  frame.left = line.left - static_cast<int>(std::lround(kAnchorInset * dpiScale));
  LONG edge = proofBelow ? line.top - gap : line.bottom + gap;
  frame.top = edge + CandidateTopOffset(proofBelow, pagedColumn, FullPageHeight(column, content.columns, dpiScale), height);
  frame.left = std::max(work.left, std::min(frame.left, work.right - width));
  frame.right = frame.left + width;
  frame.bottom = frame.top + height;
  return {frame, proofBelow, pagedColumn, Metrics::LineSide::kNone};
}

LONG CandidateWindow::proofLeft(const CandidateWindow& column, const TextAnchor& anchor, int width, float dpiScale) {
  if (column.content_ && column.content_->symbolKeyboard && column.symbolDraggedPos_) return column.placed_.left;
  if (column.side_ != Metrics::LineSide::kNone) {
    int gap = static_cast<int>(std::lround(kGapToText * dpiScale));
    return BesideLineX(column.side_, anchor.rect.left, anchor.rect.right, gap, width);
  }
  RECT work = WorkArea(anchor.rect);
  LONG fromCaret = anchor.rect.left - static_cast<int>(std::lround(kAnchorInset * dpiScale));
  return std::max(work.left, std::min<LONG>(fromCaret, work.right - width));
}

// The same content at another place: only the window moves.
void CandidateWindow::moveTo(const RECT& frame, int extra) {
  if (SameRect(frame, placed_) && extra == lastExtra_) return;
  placed_ = frame;
  lastExtra_ = extra;
  badge_.avoid(frame);
  SetWindowPos(hwnd_, HWND_TOPMOST, frame.left, frame.top, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
  PanelHit prevHover = hover_;
  updateHoverFromCursor();
  if (hover_.kind != prevHover.kind || hover_.row != prevHover.row || hover_.index != prevHover.index) {
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
  }
}

void CandidateWindow::measure(bool wordsChanged, bool cellsChanged) {
  if (content_->symbolKeyboard) {
    wordLines_.clear();
    cells_.clear();
    symbolLayout_ = BuildSymbolKeyboardLayout(*content_->symbolKeyboard, [this](const std::string& label) {
      return fonts_.widthOf(Widen(label), fonts_.proof());
    });
    return;
  }
  symbolLayout_.reset();
  if (draggingSymbol_) {
    draggingSymbol_ = false;
    if (hwnd_ && GetCapture() == hwnd_) ReleaseCapture();
  }
  hoverDrag_ = false;
  symbolDraggedPos_.reset();
  if (cachedLabels_ != content_->labels) {
    cachedLabels_ = content_->labels;
    labelLines_.clear();
    labelLines_.reserve(cachedLabels_.size());
    for (size_t i = 0; i < cachedLabels_.size(); i++) {
      Line line = Measure(fonts_, Widen(cachedLabels_.substr(i, 1)), fonts_.label());
      labelLines_.push_back({std::move(line.layout), line.width, line.height, line.baseline});
    }
  }
  if (cachedPageLabel_ != content_->pageLabel) {
    cachedPageLabel_ = content_->pageLabel;
    if (cachedPageLabel_.empty()) {
      pageLine_ = {};
      reservedPageWidth_ = 0;
    } else {
      Line line = Measure(fonts_, Widen(cachedPageLabel_), fonts_.page());
      pageLine_ = {std::move(line.layout), line.width, line.height, line.baseline};
      reservedPageWidth_ = fonts_.widthOf(Widen(ReservedPageLabel(cachedPageLabel_)), fonts_.page());
    }
  }
  if (wordsChanged) {
    wordLines_.clear();
    wordLines_.reserve(content_->rows.size());
    for (const auto& row : content_->rows) {
      std::vector<CachedLine> lineRow;
      lineRow.reserve(row.size());
      for (const std::string& word : row) {
        Line line = Measure(fonts_, Widen(word), fonts_.candidate());
        lineRow.push_back({std::move(line.layout), line.width, line.height, line.baseline});
      }
      wordLines_.push_back(std::move(lineRow));
    }
  }
  if (cellsChanged) {
    // Measured once when rows change, reusing wordLines_ for both width and painting.
    cells_.clear();
    const float cellPadding = kCellSide + labelWidth_ + kLabelGap + kCellSide;
    float pageLine = content_->pageLabel.empty() ? 0 : PageLineWidth(reservedPageWidth_);
    for (size_t r = 0; r < content_->rows.size(); r++) {
      const auto& row = content_->rows[r];
      std::vector<int> spans;
      std::vector<float> naturalWidths;
      spans.reserve(row.size());
      naturalWidths.reserve(row.size());
      for (size_t i = 0; i < row.size(); i++) {
        spans.push_back(fonts_.span(row[i]));
        naturalWidths.push_back(cellPadding + wordLines_[r][i].width);
      }
      cells_.push_back(content_->vertical ? ColumnCells(naturalWidths, pageLine)
                                          : RowCells(spans, naturalWidths, fonts_.columnWidth(), content_->gridAligned));
    }
  }
}

void CandidateWindow::show(const PanelContent& content, const TextAnchor& anchor, HWND owner, int appearance, int extra,
                           float userScale, float proofScale, int extraWidth) {
  if (!ensureWindow()) return;
  bool appearanceChanged = useAppearance(appearance);
  uint32_t currentAccent = gTheme.load().accent;
  bool themeChanged = currentAccent != lastAccent_;
  UINT dpi = DpiOf(owner);
  float dpiScale = dpi / 96.f;
  float nextScale = dpiScale * userScale;
  bool scaleChanged = nextScale != scale_ || dpiScale != dpiScale_ || proofScale != lastProofScale_;
  bool wasVisible = visible();
  bool sameContent = wasVisible && content_ && SamePanelContent(*content_, content);
  bool animating = sliding_ || resizing_ || fading_;

  if (sameContent && !appearanceChanged && !themeChanged && !scaleChanged && !animating) {
    Placement place = placeAt(content, anchor, cachedFitSize_, extra, dpiScale_, lastProofScale_, extraWidth);
    if (place.proofBelow == proofBelow_ && place.side == side_) {
      moveTo(place.frame, extra);
      return;
    }
  }

  bool animate = wasVisible && content_ && !scaleChanged && !ReducesMotion();
  D2D1_RECT_F from = shownSelectionRect();
  bool wordsChanged = !content_ || wordLines_.size() != content.rows.size() || content_->rows != content.rows;
  bool cellsChanged = wordsChanged || content_->vertical != content.vertical || content_->pageLabel != content.pageLabel ||
                      content_->gridAligned != content.gridAligned || content_->columns != content.columns;
  std::optional<PanelContent> old = content_;
  bool oldProofBelow = proofBelow_;
  float oldRowTop = content_ ? shownRowTop() : 0;
  content_ = content;
  measure(wordsChanged, cellsChanged);

  D2D1_SIZE_F size = fittingSize();
  cachedFitSize_ = size;
  lastExtra_ = extra;
  lastAccent_ = currentAccent;
  scale_ = nextScale;
  dpiScale_ = dpiScale;
  lastProofScale_ = proofScale;
  Placement place = placeAt(content, anchor, size, extra, dpiScale_, proofScale, extraWidth);
  const RECT& frame = place.frame;
  // Gliding to the other side would cross the line.
  animate = animate && place.side == side_;
  side_ = place.side;
  int width = frame.right - frame.left, height = frame.bottom - frame.top;
  proofBelow_ = place.proofBelow;
  placed_ = frame;
  badge_.avoid(frame);  // both sit under the caret

  D2D1_RECT_F to = selectionRect();
  sliding_ = animate && !IsEmpty(from) && !IsEmpty(to) && !SameRect(from, to);
  if (sliding_) {
    pillFrom_ = from;
    slideStart_ = GetTickCount64();
  }
  pillTo_ = to;

  RECT current = this->frame();
  resize_ = {{frame.left, frame.top, width, height}, {current.left, current.top, current.right - current.left, current.bottom - current.top}, proofBelow_ && !place.pagedColumn};
  resizing_ = animate && (resize_.changes() || oldRowTop != rowTop() || old->showsProof != content_->showsProof || oldProofBelow != proofBelow_);
  if (resizing_) {
    const auto start = resize_.at(0);
    SetWindowPos(hwnd_, HWND_TOPMOST, start.x, start.y, start.width, start.height, SWP_NOACTIVATE);
    resizeStart_ = GetTickCount64();
    oldContent_ = std::move(old);
    oldProofBelow_ = oldProofBelow;
    oldRowTop_ = oldRowTop;
    progress_ = 0;
  } else {
    oldContent_.reset();
    progress_ = 1;
    SetWindowPos(hwnd_, HWND_TOPMOST, frame.left, frame.top, width, height, SWP_NOACTIVATE);
  }
  if (!wasVisible) prepareToAppear();
  NotifyWinEvent(wasVisible ? EVENT_OBJECT_IME_CHANGE : EVENT_OBJECT_IME_SHOW, hwnd_, OBJID_CLIENT, CHILDID_SELF);
  // New rows move other candidates under a pointer that has not moved.
  updateHoverFromCursor();
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  if (!wasVisible) appear();
  if (sliding_ || resizing_ || fading_) SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
  else KillTimer(hwnd_, kAnimationTimer);
  announceSelection();
}

// Screen readers follow the focus, which stays in the app, as this window never takes it. A UI
// Automation notification reads the selected candidate and its place in the row without moving
// it; a list of candidates as UIA fragments, for a window nobody focuses, would add much more for
// the same speech. The host provider of the window is enough to raise it on.
void CandidateWindow::announceSelection() {
  std::wstring text;
  if (content_->symbolKeyboard) {
    const auto& sk = *content_->symbolKeyboard;
    if (sk.selectedSlot >= 0 && sk.selectedSlot < kSymbolSlotCount && !sk.symbols[sk.selectedSlot].empty()) {
      text = Widen(sk.symbols[sk.selectedSlot]);
      if (sk.activeTab >= 0 && sk.activeTab < static_cast<int>(sk.tabs.size())) {
        text += L"，" + Widen(sk.tabs[sk.activeTab]);
      }
    }
  } else if (content_->selectedRow >= 0 && content_->selectedRow < static_cast<int>(content_->rows.size())) {
    const auto& row = content_->rows[content_->selectedRow];
    if (content_->selection >= 0 && content_->selection < static_cast<int>(row.size())) {
      text = Widen(row[content_->selection]) + L"，" + std::to_wstring(content_->selection + 1) + L"/" + std::to_wstring(row.size());
    }
  }
  bool changed = !text.empty() && text != announced_;
  announced_ = text;
  if (!changed || !UiaClientsAreListening()) return;
  IRawElementProviderSimple* provider = nullptr;
  if (FAILED(UiaHostProviderFromHwnd(hwnd_, &provider))) return;
  BSTR displayString = SysAllocString(text.c_str());
  BSTR activityId = SysAllocString(L"ProjectKey.Candidate");
  // MostRecent: arrowing quickly through the candidates reads only where the selection stops.
  if (displayString && activityId) {
    UiaRaiseNotificationEvent(provider, NotificationKind_Other, NotificationProcessing_MostRecent, displayString, activityId);
  }
  SysFreeString(displayString);
  SysFreeString(activityId);
  provider->Release();
}

void CandidateWindow::showBeside(const PanelContent& content, const CandidateWindow& panel, HWND owner, int appearance) {
  if (!ensureWindow()) return;
  bool appearanceChanged = useAppearance(appearance);
  uint32_t currentAccent = gTheme.load().accent;
  bool themeChanged = currentAccent != lastAccent_;
  float nextScale = DpiOf(owner) / 96.f;
  bool scaleChanged = nextScale != scale_;
  bool wasVisible = visible();
  bool sameContent = wasVisible && content_ && SamePanelContent(*content_, content);
  if (sameContent && !appearanceChanged && !themeChanged && !scaleChanged && !fading_ && !content.transient) {
    int width = static_cast<int>(std::ceil(cachedFitSize_.width * scale_));
    int height = static_cast<int>(std::ceil(cachedFitSize_.height * scale_));
    int gap = static_cast<int>(std::lround(kHintGap * scale_));
    const RECT& next = panel.placed_;
    LONG left = panel.side_ == Metrics::LineSide::kLeft ? next.right - width : next.left;
    RECT frame{left, panel.proofBelow_ ? next.top - gap - height : next.bottom + gap, 0, 0};
    frame.right = frame.left + width;
    frame.bottom = frame.top + height;
    if (SameRect(frame, placed_)) return;
    placed_ = frame;
    SetWindowPos(hwnd_, HWND_TOPMOST, placed_.left, placed_.top, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
    return;
  }
  bool sameTransient = wasVisible && content.transient && content_ && content_->transient && content_->segments == content.segments;
  content_ = content;
  cells_.clear();
  wordLines_.clear();
  proofBelow_ = false;
  pillTo_ = {};
  D2D1_SIZE_F size = fittingSize();
  cachedFitSize_ = size;
  lastAccent_ = currentAccent;
  scale_ = nextScale;
  int width = static_cast<int>(std::ceil(size.width * scale_)), height = static_cast<int>(std::ceil(size.height * scale_));
  int gap = static_cast<int>(std::lround(kHintGap * scale_));
  const RECT& next = panel.placed_;
  placed_.left = panel.side_ == Metrics::LineSide::kLeft ? next.right - width : next.left;
  placed_.top = panel.proofBelow_ ? next.top - gap - height : next.bottom + gap;
  placed_.right = placed_.left + width;
  placed_.bottom = placed_.top + height;
  SetWindowPos(hwnd_, HWND_TOPMOST, placed_.left, placed_.top, width, height, SWP_NOACTIVATE);
  if (!wasVisible) prepareToAppear();
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  if (!wasVisible) appear();
  if (fading_) SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
  else KillTimer(hwnd_, kAnimationTimer);
  if (!sameTransient) {
    KillTimer(hwnd_, kAutoHideTimer);
    if (content.transient) SetTimer(hwnd_, kAutoHideTimer, kBadgeFadeInMs + kBadgeHoldMs, nullptr);
  }
}

void CandidateWindow::showProof(const PanelContent& proof, CandidateWindow& column, const PanelContent& rows, const TextAnchor& anchor,
                                HWND owner, int appearance, float proofScale) {
  if (!ensureWindow()) return;
  bool appearanceChanged = useAppearance(appearance);
  uint32_t currentAccent = gTheme.load().accent;
  bool themeChanged = currentAccent != lastAccent_;
  float dpiScale = DpiOf(owner) / 96.f;
  float nextScale = dpiScale * proofScale;
  bool scaleChanged = nextScale != scale_ || dpiScale != dpiScale_;
  bool wasVisible = visible();
  bool sameContent = wasVisible && content_ && SamePanelContent(*content_, proof);
  if (sameContent && !appearanceChanged && !themeChanged && !scaleChanged && !fading_) {
    int width = static_cast<int>(std::ceil(cachedFitSize_.width * scale_));
    int height = static_cast<int>(std::ceil(cachedFitSize_.height * scale_));
    int gap = static_cast<int>(std::lround(kProofWindowGap * dpiScale));
    column.show(rows, anchor, owner, appearance, height + gap, 1.f, proofScale, width);
    side_ = column.side_;
    RECT frame;
    frame.left = proofLeft(column, anchor, width, dpiScale);
    frame.top = PanelY(column.proofBelow_, column.placed_.top, column.placed_.bottom, gap, height);
    frame.right = frame.left + width;
    frame.bottom = frame.top + height;
    if (column.proofBelow_ == proofBelow_) {
      if (SameRect(frame, placed_)) return;
      placed_ = frame;
      badge_.avoid(placed_);
      SetWindowPos(hwnd_, HWND_TOPMOST, placed_.left, placed_.top, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
      return;
    }
  }
  content_ = proof;
  cells_.clear();
  wordLines_.clear();
  pillTo_ = {};
  D2D1_SIZE_F size = fittingSize();
  cachedFitSize_ = size;
  lastAccent_ = currentAccent;
  scale_ = nextScale;
  dpiScale_ = dpiScale;
  lastProofScale_ = proofScale;
  int width = static_cast<int>(std::ceil(size.width * scale_)), height = static_cast<int>(std::ceil(size.height * scale_));
  int gap = static_cast<int>(std::lround(kProofWindowGap * dpiScale));
  column.show(rows, anchor, owner, appearance, height + gap, 1.f, proofScale, width);
  side_ = column.side_;
  proofBelow_ = column.proofBelow_;  // on the column's side of the text
  placed_.left = proofLeft(column, anchor, width, dpiScale);
  placed_.top = PanelY(proofBelow_, column.placed_.top, column.placed_.bottom, gap, height);
  placed_.right = placed_.left + width;
  placed_.bottom = placed_.top + height;
  badge_.avoid(placed_);
  SetWindowPos(hwnd_, HWND_TOPMOST, placed_.left, placed_.top, width, height, SWP_NOACTIVATE);
  if (!wasVisible) prepareToAppear();
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  if (!wasVisible) appear();
  if (fading_) SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
  else KillTimer(hwnd_, kAnimationTimer);
}

void CandidateWindow::followPanel(const CandidateWindow& column) {
  if (!visible() || !content_) return;
  const int width = placed_.right - placed_.left;
  const int height = placed_.bottom - placed_.top;
  const int gap = static_cast<int>(std::lround(kProofWindowGap * dpiScale_));
  proofBelow_ = column.proofBelow_;
  RECT next{column.placed_.left, PanelY(proofBelow_, column.placed_.top, column.placed_.bottom, gap, height),
            column.placed_.left + width, 0};
  next.bottom = next.top + height;
  if (SameRect(next, placed_)) return;
  placed_ = next;
  badge_.avoid(placed_);
  SetWindowPos(hwnd_, HWND_TOPMOST, placed_.left, placed_.top, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
}

// A window that just appeared shows no material for its first frames, so it comes up cloaked and
// stays mapped between uses, its material ready; hide() cloaks it again.
void CandidateWindow::prepareToAppear() {
  if (!IsWindowVisible(hwnd_)) {
    Cloak(hwnd_, true);
    cloaked_ = true;
  }
  if (material()) SendMessageW(hwnd_, WM_NCACTIVATE, TRUE, 0);  // see WM_NCACTIVATE in WindowProc
  if (!IsWindowVisible(hwnd_)) ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  fadeFrom_ = hiding_ ? fadeAlpha() : 0;  // a window fading out turns back from where it is
  fadeTo_ = 1;
  hiding_ = false;
  fading_ = !ReducesMotion() && fadeFrom_ < fadeTo_;
  fadeDurationMs_ = kWindowFadeMs;
  fadeStart_ = GetTickCount64();
  applyFade();
}

void CandidateWindow::appear() {
  if (settling_) WaitForMaterial();
  settling_ = false;
  Cloak(hwnd_, false);
  cloaked_ = false;
}

float CandidateWindow::fadeAlpha() const {
  if (!fading_) return 1;
  float t = std::min(1.f, static_cast<float>(GetTickCount64() - fadeStart_) / fadeDurationMs_);
  return fadeFrom_ + (fadeTo_ - fadeFrom_) * t;
}

void CandidateWindow::applyFade() {
  SetLayeredWindowAttributes(hwnd_, 0, static_cast<BYTE>(std::lround(fadeAlpha() * 255)), LWA_ALPHA);
}

void CandidateWindow::tick() {
  ULONGLONG now = GetTickCount64();
  bool wasFading = fading_;
  bool needsRepaint = sliding_ || resizing_;
  if (fading_ && now - fadeStart_ >= static_cast<ULONGLONG>(fadeDurationMs_)) {
    fading_ = false;
    if (hiding_) {
      finishHide();
      return;
    }
  }
  if (wasFading) applyFade();
  if (sliding_ && now - slideStart_ >= static_cast<ULONGLONG>(kSlideMs)) sliding_ = false;
  if (resizing_) {
    float t = std::min(1.f, static_cast<float>(now - resizeStart_) / kResizeMs);
    float e = Ease(t);
    const auto frame = resize_.at(e);
    SetWindowPos(hwnd_, HWND_TOPMOST, frame.x, frame.y, frame.width, frame.height, SWP_NOACTIVATE);
    progress_ = e;
    if (t >= 1) {
      resizing_ = false;
      oldContent_.reset();
    }
  }
  if (needsRepaint) {
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
  }
  if (!sliding_ && !resizing_ && !fading_) KillTimer(hwnd_, kAnimationTimer);
}

void CandidateWindow::hide(int durationMs) {
  if (hwnd_) KillTimer(hwnd_, kAutoHideTimer);
  if (draggingSymbol_) {
    draggingSymbol_ = false;
    if (hwnd_ && GetCapture() == hwnd_) ReleaseCapture();
  }
  hoverDrag_ = false;
  symbolDraggedPos_.reset();
  if (!visible()) return;
  announced_.clear();
  NotifyWinEvent(EVENT_OBJECT_IME_HIDE, hwnd_, OBJID_CLIENT, CHILDID_SELF);
  if (ReducesMotion()) {
    finishHide();
    return;
  }
  fadeFrom_ = fadeAlpha();
  fadeDurationMs_ = durationMs;
  fadeTo_ = 0;
  fadeStart_ = GetTickCount64();
  fading_ = hiding_ = true;
  SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
}

void CandidateWindow::finishHide() {
  KillTimer(hwnd_, kAnimationTimer);
  KillTimer(hwnd_, kAutoHideTimer);
  sliding_ = resizing_ = fading_ = hiding_ = false;
  if (draggingSymbol_) {
    draggingSymbol_ = false;
    if (hwnd_ && GetCapture() == hwnd_) ReleaseCapture();
  }
  hoverDrag_ = false;
  symbolDraggedPos_.reset();
  oldContent_.reset();
  progress_ = 1;
  Cloak(hwnd_, true);
  cloaked_ = true;
  content_.reset();
}

RECT CandidateWindow::frame() const {
  RECT r{};
  if (hwnd_) GetWindowRect(hwnd_, &r);
  return r;
}

void CandidateWindow::paint() {
  if (!content_) return;
  RECT client;
  GetClientRect(hwnd_, &client);
  D2D1_SIZE_U pixels = D2D1::SizeU(client.right, client.bottom);
  if (!target_) {
    // Software (WARP), here and in the badge: a GPU device loads the graphics driver into the server, about
    // 24 MB more peak working set and 50 MB more commit for a few small windows, and waits for vsync at each present.
    D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(factory_->CreateHwndRenderTarget(properties, D2D1::HwndRenderTargetProperties(hwnd_, pixels), &target_))) return;
    targetSize_ = pixels;
  } else if (pixels.width != targetSize_.width || pixels.height != targetSize_.height) {
    target_->Resize(pixels);
    targetSize_ = pixels;
  }
  target_->SetDpi(96 * scale_, 96 * scale_);
  target_->SetTextAntialiasMode(material() ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
  float width = client.right / scale_, height = client.bottom / scale_;

  target_->BeginDraw();
  target_->Clear(Fill(material_, light_));
  if (content_->symbolKeyboard) {
    drawSymbolKeyboard(target_.Get(), width, height);
    DrawEdge(target_.Get(), width, height, scale_, light_);
    if (target_->EndDraw() == D2DERR_RECREATE_TARGET) resetTarget();
    return;
  }
  // The proof row hugs the edge next to the text (the bottom above it), so it stays put while
  // the window resizes; when it comes, goes or changes sides, it fades between its places.
  bool moves = proofMoves();
  if (moves && oldContent_->showsProof) drawProofRow(target_.Get(), *oldContent_, oldProofBelow_, 1 - progress_, width, height);
  if (content_->showsProof) drawProofRow(target_.Get(), *content_, proofBelow_, moves ? progress_ : 1, width, height);
  if (!content_->rows.empty()) {
    // While the window grows above the text, rows laid out for the final size
    // would run over the pinned proof row; keep them above it.
    bool clip = !moves && proofBelow_ && content_->showsProof;
    if (clip) target_->PushAxisAlignedClip(D2D1::RectF(0, 0, width, height - proofHeight() - 1), D2D1_ANTIALIAS_MODE_ALIASED);
    drawCandidates(target_.Get(), shownRowTop(), width);
    if (clip) target_->PopAxisAlignedClip();
  }
  DrawEdge(target_.Get(), width, height, scale_, light_);
  if (target_->EndDraw() == D2DERR_RECREATE_TARGET) resetTarget();
}

// A proof row, with the line between it and the rows, at the edge next to the text.
void CandidateWindow::drawProofRow(ID2D1RenderTarget* target, const PanelContent& c, bool below, float alpha, float width,
                                   float height) {
  float rowHeight = ProofRowHeight(!c.spelling.empty());
  float top = below ? height - rowHeight : 0;
  ComPtr<ID2D1Layer> layer;
  if (alpha < 1 && SUCCEEDED(target->CreateLayer(&layer))) {
    target->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            D2D1::IdentityMatrix(), alpha),
                      layer.Get());
  }
  if (!c.rows.empty()) {
    if (ID2D1SolidColorBrush* line = solidBrush(Color(PaletteOf(light_).line, material() ? 0.6f : 1))) {
      float y = below ? top - 1 : rowHeight;
      target->FillRectangle(D2D1::RectF(0, y, width, y + 1), line);
    }
  }
  drawProof(target, c, top);
  if (layer) target->PopLayer();
}

void CandidateWindow::drawProof(ID2D1RenderTarget* target, const PanelContent& c, float top) {
  float x = kProofLeft;
  // The line stays centered; marks sit in the space below it, so they come and
  // go without moving the text.
  float lineTop = top + kProofPad;
  const Palette& colors = PaletteOf(light_);
  const D2D1_COLOR_F mutedColor = Color(Legible(colors.muted, material_, light_));
  const D2D1_COLOR_F textColor = Color(colors.text);
  if (!c.spelling.empty()) {
    if (ID2D1SolidColorBrush* brush = solidBrush(mutedColor)) {
      DrawLine(target, Measure(fonts_, Widen(c.spelling), fonts_.proof()), x, lineTop, kProofLine, brush);
    }
    lineTop += kProofLine;
  }
  float markTop = lineTop + kProofLine + kMarkGap;
  Metrics::Colors::Theme theme = gTheme;
  uint32_t soft = Legible(light_ ? theme.lightAccentSoft : theme.accentSoft, material_, light_);
  const D2D1_COLOR_F accentSoftColor = Color(soft);
  const D2D1_COLOR_F doubtMarkColor = Color(soft, kDoubtMarkAlpha);
  if (!c.keyHint.empty()) {
    float w = keyWidth(c);
    float right = static_cast<float>(target->GetSize().width) - kProofRight;
    D2D1_RECT_F cap = D2D1::RectF(right - w, lineTop + (kProofLine - kKeyHeight) / 2, right, lineTop + (kProofLine + kKeyHeight) / 2);
    // A key: a face with a hairline edge, raised on a darker lip along its bottom (4px Win11 ControlCornerRadius).
    D2D1_ROUNDED_RECT face = D2D1::RoundedRect(D2D1::RectF(cap.left + 0.25f, cap.top + 0.25f, cap.right - 0.25f, cap.bottom - 0.25f), PillRadius(), PillRadius());
    if (ID2D1SolidColorBrush* lip = solidBrush(D2D1::ColorF(0, 0, 0, colors.lip))) {
      target->DrawLine(D2D1::Point2F(cap.left + PillRadius(), cap.bottom + kKeyLip / 2), D2D1::Point2F(cap.right - PillRadius(), cap.bottom + kKeyLip / 2), lip, kKeyLip);
    }
    if (ID2D1SolidColorBrush* faceFill = solidBrush(Color(colors.muted, 0.16f))) {
      target->FillRoundedRectangle(face, faceFill);
    }
    if (ID2D1SolidColorBrush* edge = solidBrush(Color(colors.muted, 0.35f))) {
      target->DrawRoundedRectangle(face, edge, 0.5f);
    }
    Line key = Measure(fonts_, Widen(c.keyHint), fonts_.key());
    if (ID2D1SolidColorBrush* text = solidBrush(textColor)) {
      DrawLine(target, key, (cap.left + cap.right - key.width) / 2, cap.top, kKeyHeight, text);
    }
  }
  if (!c.replacedText.empty()) {
    std::wstring replacedWide = Widen(c.replacedText);
    Line replaced = Measure(fonts_, replacedWide, fonts_.proof());
    if (replaced.layout) replaced.layout->SetStrikethrough(TRUE, {0, static_cast<UINT32>(replacedWide.size())});
    if (ID2D1SolidColorBrush* brush = solidBrush(mutedColor)) {
      DrawLine(target, replaced, x, lineTop, kProofLine, brush);
    }
    x += replaced.width;
    Line arrow = Measure(fonts_, kReplacedArrow, fonts_.proof());
    if (ID2D1SolidColorBrush* brush = solidBrush(mutedColor)) {
      DrawLine(target, arrow, x, lineTop, kProofLine, brush);
    }
    x += arrow.width;
  }
  std::wstring joined;
  for (const std::string& segment : c.segments) joined += Widen(segment);
  const uint32_t length = static_cast<uint32_t>(joined.size());
  const bool hint = !c.replacedText.empty();  // a conversion preview, not the proof row's Tab
  // The pending reading, or a caret line when there is none, sits at the cursor.
  auto drawCursor = [&](float& at) {
    std::wstring reading = Widen(c.pendingReading);
    if (!reading.empty()) {
      Line line = Measure(fonts_, reading, fonts_.proof());
      if (ID2D1SolidColorBrush* brush = solidBrush(mutedColor)) {
        DrawLine(target, line, at, lineTop, kProofLine, brush);
      }
      at += line.width;
    } else if (c.caret < length && c.activeSegment < 0) {
      if (ID2D1SolidColorBrush* brush = solidBrush(accentSoftColor)) {
        target->FillRectangle(D2D1::RectF(at, lineTop + 1, at + 1, lineTop + kProofLine - 1), brush);
      }
    }
  };
  if (c.caret == 0) drawCursor(x);
  uint32_t start = 0;
  for (size_t i = 0; i < c.segments.size(); i++) {
    std::wstring segment = Widen(c.segments[i]);
    uint32_t segmentLength = static_cast<uint32_t>(segment.size());
    bool active = static_cast<int>(i) == c.activeSegment;
    // A conversion preview shows its result in full text color.
    const D2D1_COLOR_F segColor = active ? accentSoftColor : hint ? textColor : mutedColor;
    float left = x;
    uint32_t split = c.caret > start && c.caret < start + segmentLength ? c.caret - start : 0;
    if (split) {
      Line head = Measure(fonts_, segment.substr(0, split), fonts_.proof());
      if (ID2D1SolidColorBrush* brush = solidBrush(segColor)) DrawLine(target, head, x, lineTop, kProofLine, brush);
      x += head.width;
      drawCursor(x);
      Line tail = Measure(fonts_, segment.substr(split), fonts_.proof());
      if (ID2D1SolidColorBrush* brush = solidBrush(segColor)) DrawLine(target, tail, x, lineTop, kProofLine, brush);
      x += tail.width;
    } else {
      Line line = Measure(fonts_, segment, fonts_.proof());
      if (ID2D1SolidColorBrush* brush = solidBrush(segColor)) DrawLine(target, line, x, lineTop, kProofLine, brush);
      x += line.width;
    }
    bool hasMark = active || (i < c.doubtful.size() && c.doubtful[i]);
    if (hasMark) {
      if (ID2D1SolidColorBrush* mark = solidBrush(active ? accentSoftColor : doubtMarkColor)) {
        D2D1_RECT_F line = D2D1::RectF(left + kMarkInset, markTop, x - kMarkInset, markTop + kMarkHeight);
        target->FillRoundedRectangle(D2D1::RoundedRect(line, 1, 1), mark);
      }
    }
    start += segmentLength;
    if (c.caret == start && start > 0) drawCursor(x);
  }
}

void CandidateWindow::drawCandidates(ID2D1RenderTarget* target, float top, float width) {
  D2D1_RECT_F pill = shownSelectionRect();
  pill.top += top;
  pill.bottom += top;
  const Palette& colors = PaletteOf(light_);
  if (!IsEmpty(pill)) {
    const D2D1_COLOR_F pillColor = content_->selectedRow >= 0 ? Color(content_->excluding ? kDanger : gTheme.load().accent) : Color(colors.text, kGuessAlpha);
    if (ID2D1SolidColorBrush* fill = solidBrush(pillColor)) {
      target->FillRoundedRectangle(D2D1::RoundedRect(pill, PillRadius(), PillRadius()), fill);
    }
  }
  const D2D1_COLOR_F textColor = Color(colors.text);
  const D2D1_COLOR_F whiteColor = D2D1::ColorF(1, 1, 1, 1);
  const D2D1_COLOR_F onLabelColor = D2D1::ColorF(1, 1, 1, 0.72f);
  const D2D1_COLOR_F mutedColor = Color(Legible(colors.muted, material_, light_));
  const D2D1_COLOR_F hoverColor = Color(colors.text, kHoverAlpha);
  for (size_t r = 0; r < content_->rows.size() && r < cells_.size() && r < wordLines_.size(); r++) {
    float rowTop = top + kRowTop + r * (kCellHeight + kCellGap);
    bool labeled = static_cast<int>(r) == std::max(0, content_->selectedRow);  // as selectionRect says
    const auto& row = content_->rows[r];
    for (size_t i = 0; i < row.size() && i < cells_[r].size() && i < wordLines_[r].size(); i++) {
      float x = cells_[r][i].left, cellTop = rowTop + cells_[r][i].top;
      bool on = labeled && content_->selectedRow >= 0 && static_cast<int>(i) == content_->selection;  // on the accent
      if (!on && hover_.kind == PanelHit::kCandidate && hover_.row == static_cast<int>(r) && hover_.index == static_cast<int>(i)) {
        if (ID2D1SolidColorBrush* hover = solidBrush(hoverColor)) {
          D2D1_RECT_F cell = D2D1::RectF(x, cellTop, x + cells_[r][i].width, cellTop + kCellHeight);
          target->FillRoundedRectangle(D2D1::RoundedRect(cell, PillRadius(), PillRadius()), hover);
        }
      }
      const CachedLine& word = wordLines_[r][i];
      float wordTop = cellTop + kCellTop + (kCellLine - word.height) / 2;
      if (labeled && i < labelLines_.size() && labelLines_[i].layout) {
        // The label shares the candidate's baseline.
        const CachedLine& label = labelLines_[i];
        if (ID2D1SolidColorBrush* brush = solidBrush(on ? onLabelColor : mutedColor)) {
          target->DrawTextLayout(D2D1::Point2F(x + kCellSide, wordTop + word.baseline - label.baseline), label.layout.Get(), brush);
        }
      }
      float wordLeft = x + kCellSide + labelWidth_ + kLabelGap;
      if (word.layout) {
        if (ID2D1SolidColorBrush* brush = solidBrush(on ? whiteColor : textColor)) {
          // Color fonts draw emoji in Segoe UI Emoji's colors instead of its monochrome outlines.
          target->DrawTextLayout(D2D1::Point2F(wordLeft, wordTop), word.layout.Get(), brush,
                                 D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        }
      }
    }
  }
  if (!content_->pageLabel.empty()) {  // the chevron and page label sit on the first row
    float x = width - kChevronInset - kChevronWidth, middle = top + kChevronMiddle;
    ID2D1SolidColorBrush* muted = solidBrush(mutedColor);
    if (!muted) return;
    if (content_->vertical) {  // no grid to unfold: ←→ turn the pages, so the label alone, under the column
      if (cells_.empty() || cells_[0].empty() || !pageLine_.layout) return;
      const CellBox& first = cells_[0][0];
      target->DrawTextLayout(
          D2D1::Point2F(first.left + first.width - kCellSide - pageLine_.width,
                        top + RowsHeight(cells_) - kRowBottom + (kPageLine - pageLine_.height) / 2),
          pageLine_.layout.Get(), muted, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
      return;
    }
    float tip = content_->expanded ? -kChevronHeight / 2 : kChevronHeight / 2;  // up or down
    D2D1_POINT_2F apex = D2D1::Point2F(x + kChevronWidth / 2, middle + tip);
    target->DrawLine(D2D1::Point2F(x, middle - tip), apex, muted, kChevronLine, roundCaps_.Get());
    target->DrawLine(apex, D2D1::Point2F(x + kChevronWidth, middle - tip), muted, kChevronLine, roundCaps_.Get());
    if (pageLine_.layout) {
      target->DrawTextLayout(
          D2D1::Point2F(x - kChevronGap - pageLine_.width, top + kRowTop + kCellTop + (kCellLine - pageLine_.height) / 2),
          pageLine_.layout.Get(), muted, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }
  }
}

void CandidateWindow::drawSymbolKeyboard(ID2D1RenderTarget* target, float /*width*/, float /*height*/) {
  if (!content_ || !content_->symbolKeyboard || !symbolLayout_) return;
  const SymbolKeyboardView& view = *content_->symbolKeyboard;
  const SymbolKeyboardLayout& layout = *symbolLayout_;
  const Palette& colors = PaletteOf(light_);
  const Metrics::Colors::Theme theme = gTheme.load();
  const D2D1_COLOR_F accentColor = Color(theme.accent);
  const D2D1_COLOR_F accentSoftColor = Color(Legible(light_ ? theme.lightAccentSoft : theme.accentSoft, material_, light_));
  const D2D1_COLOR_F textColor = Color(colors.text);
  const D2D1_COLOR_F mutedColor = Color(Legible(colors.muted, material_, light_));
  const D2D1_COLOR_F whiteColor = D2D1::ColorF(1, 1, 1, 1);
  const D2D1_COLOR_F whiteMutedColor = D2D1::ColorF(1, 1, 1, 0.78f);
  const D2D1_COLOR_F hoverColor = Color(colors.text, kHoverAlpha);
  const D2D1_COLOR_F keyFill = light_ ? Color(0xffffff, material() ? 0.65f : 0.95f) : Color(0x2d3338, material() ? 0.60f : 0.92f);
  const D2D1_COLOR_F fnKeyFill = light_ ? Color(0xe7ebee, material() ? 0.50f : 0.90f) : Color(0x262b30, material() ? 0.45f : 0.85f);
  const D2D1_COLOR_F keyBorder = Color(colors.line, material() ? 0.75f : 1.0f);
  const float tabRadius = RoundsCorners() ? SymbolMetrics::kTabRadius : 0;
  const float keyRadius = RoundsCorners() ? SymbolMetrics::kKeyRadius : 0;

  // 0. Top centered drag handle pill (grab anywhere on top bar / empty header to move keyboard)
  {
    const bool active = draggingSymbol_ || hoverDrag_;
    const float cx = layout.dragRect.x + layout.dragRect.w / 2.0f;
    const float cy = layout.dragRect.y + SymbolMetrics::kDragBarHeight / 2.0f + 1.0f;
    const float hw = SymbolMetrics::kDragPillWidth / 2.0f;
    const float hh = SymbolMetrics::kDragPillHeight / 2.0f;
    D2D1_RECT_F pill = D2D1::RectF(cx - hw, cy - hh, cx + hw, cy + hh);
    if (ID2D1SolidColorBrush* brush = solidBrush(active ? textColor : Color(colors.muted, 0.55f))) {
      target->FillRoundedRectangle(D2D1::RoundedRect(pill, hh, hh), brush);
    }
  }

  // 1. Category tabs
  for (const auto& tab : layout.tabs) {
    const bool active = tab.index == view.activeTab;
    const bool hovered = hover_.kind == PanelHit::kSymbolTab && hover_.index == tab.index;
    D2D1_RECT_F rect = D2D1::RectF(tab.rect.x, tab.rect.y, tab.rect.x + tab.rect.w, tab.rect.y + tab.rect.h);
    if (active || hovered) {
      if (ID2D1SolidColorBrush* fill = solidBrush(active ? accentColor : hoverColor)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(rect, tabRadius, tabRadius), fill);
      }
    }
    Line line = Measure(fonts_, Widen(tab.label), fonts_.proof());
    if (ID2D1SolidColorBrush* brush = solidBrush(active ? whiteColor : hovered ? textColor : mutedColor)) {
      DrawLine(target, line, rect.left + (tab.rect.w - line.width) / 2.0f, rect.top, tab.rect.h, brush);
    }
  }

  // 2. Pin button
  {
    const bool hovered = hover_.kind == PanelHit::kSymbolPin;
    D2D1_RECT_F rect = D2D1::RectF(layout.pinRect.x, layout.pinRect.y, layout.pinRect.x + layout.pinRect.w, layout.pinRect.y + layout.pinRect.h);
    if (view.pinned) {
      if (ID2D1SolidColorBrush* fill = solidBrush(Color(theme.accent, 0.22f))) {
        target->FillRoundedRectangle(D2D1::RoundedRect(rect, tabRadius, tabRadius), fill);
      }
      if (ID2D1SolidColorBrush* border = solidBrush(accentSoftColor)) {
        target->DrawRoundedRectangle(D2D1::RoundedRect(rect, tabRadius, tabRadius), border, 1.0f);
      }
    } else if (hovered) {
      if (ID2D1SolidColorBrush* fill = solidBrush(hoverColor)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(rect, tabRadius, tabRadius), fill);
      }
    }
    Line line = Measure(fonts_, L"釘選", fonts_.key());
    if (ID2D1SolidColorBrush* brush = solidBrush(view.pinned ? accentSoftColor : hovered ? textColor : mutedColor)) {
      DrawLine(target, line, rect.left + (layout.pinRect.w - line.width) / 2.0f, rect.top, layout.pinRect.h, brush);
    }
  }

  // 3. Close button (×)
  {
    const bool hovered = hover_.kind == PanelHit::kSymbolClose;
    D2D1_RECT_F rect = D2D1::RectF(layout.closeRect.x, layout.closeRect.y, layout.closeRect.x + layout.closeRect.w, layout.closeRect.y + layout.closeRect.h);
    if (hovered) {
      if (ID2D1SolidColorBrush* fill = solidBrush(hoverColor)) {
        target->FillRoundedRectangle(D2D1::RoundedRect(rect, tabRadius, tabRadius), fill);
      }
    }
    Line line = Measure(fonts_, L"✕", fonts_.proof());
    if (ID2D1SolidColorBrush* brush = solidBrush(hovered ? textColor : mutedColor)) {
      DrawLine(target, line, rect.left + (layout.closeRect.w - line.width) / 2.0f, rect.top, layout.closeRect.h, brush);
    }
  }

  // 4. 4-row ANSI keyboard
  for (const auto& item : layout.keys) {
    const bool isSlot = item.kind == SymbolKeyItem::Kind::kSlot;
    const bool selected = isSlot && item.slot == view.selectedSlot;
    const bool hovered = (isSlot && hover_.kind == PanelHit::kSymbolKey && hover_.index == item.slot) ||
                         (item.kind == SymbolKeyItem::Kind::kTab && hover_.kind == PanelHit::kSymbolActionTab) ||
                         (item.kind == SymbolKeyItem::Kind::kEnter && hover_.kind == PanelHit::kSymbolActionEnter) ||
                         (item.kind == SymbolKeyItem::Kind::kBackspace && hover_.kind == PanelHit::kSymbolClose);
    const std::string& sym = isSlot && item.slot >= 0 && item.slot < kSymbolSlotCount ? view.symbols[item.slot] : std::string();
    const bool emptySlot = isSlot && sym.empty();

    D2D1_RECT_F rect = D2D1::RectF(item.rect.x, item.rect.y, item.rect.x + item.rect.w, item.rect.y + item.rect.h);
    D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(D2D1::RectF(rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f), keyRadius, keyRadius);
    if (ID2D1SolidColorBrush* fill = solidBrush(selected ? accentColor : isSlot ? (emptySlot ? fnKeyFill : keyFill) : fnKeyFill)) {
      target->FillRoundedRectangle(rounded, fill);
    }
    if (!selected && hovered) {
      if (ID2D1SolidColorBrush* hFill = solidBrush(hoverColor)) {
        target->FillRoundedRectangle(rounded, hFill);
      }
    }
    if (!selected) {
      if (ID2D1SolidColorBrush* border = solidBrush(keyBorder)) {
        target->DrawRoundedRectangle(rounded, border, 1.0f);
      }
    }

    // Top-left key legend
    if (!item.legend.empty()) {
      Line legend = Measure(fonts_, Widen(item.legend), fonts_.key());
      if (ID2D1SolidColorBrush* brush = solidBrush(selected ? whiteMutedColor : mutedColor)) {
        DrawLine(target, legend, rect.left + 4.5f, rect.top + 1.5f, 13.0f, brush);
      }
    }

    // Center-bottom symbol for printable slots
    if (isSlot && !sym.empty()) {
      std::wstring wideSym = Widen(sym);
      IDWriteTextFormat* fmt = fonts_.proof();
      Line line = Measure(fonts_, wideSym, fmt);
      const float maxW = item.rect.w - 6.0f;
      if (line.width > maxW) {
        line = Measure(fonts_, wideSym, fonts_.key());
        if (line.layout && line.width > maxW) {
          line.layout->SetMaxWidth(maxW);
          DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
          ComPtr<IDWriteInlineObject> ellipsis;
          fonts_.factory()->CreateEllipsisTrimmingSign(fonts_.key(), &ellipsis);
          line.layout->SetTrimming(&trimming, ellipsis.Get());
          line.width = maxW;
        }
      }
      if (ID2D1SolidColorBrush* brush = solidBrush(selected ? whiteColor : textColor)) {
        const float symX = rect.left + std::max(3.0f, (item.rect.w - line.width) / 2.0f + 2.0f);
        DrawLine(target, line, symX, rect.top + 11.0f, item.rect.h - 12.0f, brush);
      }
    }
  }
}

// MARK: Mode badge

ModeBadge::~ModeBadge() {
  if (dc_) {
    SelectObject(dc_, oldBitmap_);
    DeleteDC(dc_);
  }
  if (bitmap_) DeleteObject(bitmap_);
  close();
}

void ModeBadge::close() {
  if (hwnd_) DestroyWindow(hwnd_);  // WM_NCDESTROY forgets it
}

LRESULT CALLBACK ModeBadge::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
  }
  auto* self = reinterpret_cast<ModeBadge*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (message) {
    case WM_TIMER:
      if (self && wParam == kAnimationTimer) self->tick();
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(hwnd, &ps);
      if (self) self->paint();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_NCACTIVATE:
      return DefWindowProcW(hwnd, message, TRUE, lParam);  // Mica draws only on an active frame
    case WM_NCHITTEST:
      return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_SETTINGCHANGE:
      InvalidateSystemSettingCache();
      break;
    case WM_NCDESTROY:
      if (self) {
        self->hwnd_ = nullptr;
        self->target_.Reset();
        self->targetSize_ = {0, 0};
        self->cloaked_ = false;
      }
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

namespace {

// The badge's frame moved beside `rect` when it overlaps it: right of it, or
// left when the screen ends; left of a window that stands left of a vertical line, away from it.
// Both hang from the text, so their tops already line up.
POINT Beside(POINT position, SIZE size, const RECT& rect, int gap, Metrics::LineSide side) {
  RECT badge{position.x, position.y, position.x + size.cx, position.y + size.cy};
  RECT overlap;
  if (!IntersectRect(&overlap, &badge, &rect)) return position;
  RECT work = WorkArea(rect);
  LONG left = rect.left - gap - size.cx, right = rect.right + gap;
  if (side == Metrics::LineSide::kLeft) position.x = left >= work.left ? left : right;
  else position.x = right + size.cx <= work.right ? right : left;
  return position;
}

// Whether windows animate: off with Windows' 動畫效果 setting.
bool Animates() {
  return !ReducesMotion();
}

std::optional<ModeGlyph> ParseModeLabel(const std::wstring& label) {
  return ModeGlyphOf(Narrow(label));
}

// 切換提示色 (Setting::kBadgeColor), in Metrics::Colors::BadgeColor's values as on macOS and Linux. Without
// BadgeColorV2, which the settings window writes with it, the value is in the numbering Windows once had
// alone: 0 跟隨主題色, 1 白, 2..8 the presets, 9 跟隨系統, 10 自訂.
uint32_t BadgeColorRgb(bool light) {
  using namespace Metrics::Colors;
  DWORD stored = 0, engine = 0, size = sizeof(stored);
  int choice = kFollowTheme;
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"BadgeColor", RRF_RT_REG_DWORD, nullptr, &stored, &size) == ERROR_SUCCESS) {
    size = sizeof(engine);
    bool numbered = RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"BadgeColorV2", RRF_RT_REG_DWORD, nullptr, &engine, &size) == ERROR_SUCCESS && engine;
    int old = static_cast<int>(stored);
    choice = numbered ? old : old == 0 ? kFollowTheme : old == 1 ? kMonochrome : old <= 8 ? old - 2 : old == 9 ? kSystemTheme : kCustomTheme;
  }
  if (choice == kMonochrome) return PaletteOf(light).text;
  Theme theme = gTheme.load();
  if (choice == kCustomTheme) {
    DWORD custom = kAccent;
    size = sizeof(custom);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"CustomBadgeColor", RRF_RT_REG_DWORD, nullptr, &custom, &size);
    theme = ThemeOf(kCustomTheme, kNoColor, custom);
  } else if (choice != kFollowTheme) {
    theme = ThemeOf(choice, SystemAccent());
  }
  return light ? theme.lightAccentSoft : theme.accentSoft;
}

}  // namespace

// Layered either way, but drawn differently: the badge without a material is one bitmap
// (UpdateLayeredWindow), a material's is painted with an opacity (SetLayeredWindowAttributes), and
// a window can do only one, so switching between the two makes a new window.
bool ModeBadge::ensureWindow(int material, bool light) {
  if (hwnd_ && (material != 0) != (material_ != 0)) {
    target_.Reset();
    targetSize_ = {0, 0};
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  if (!hwnd_) {
    RegisterClassOnce(kBadgeClass, WindowProc, 0);
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TRANSPARENT, kBadgeClass, L"", WS_POPUP,
                            0, 0, 1, 1, nullptr, nullptr, gInstance, this);
    if (!hwnd_) return false;
    material_ = -1;  // apply below
    cloaked_ = false;
  }
  if ((material != material_ || light != light_) && material != 0) {
    ApplyAppearance(hwnd_, material, light, DWMWCP_ROUNDSMALL);
    target_.Reset();
    targetSize_ = {0, 0};
    settling_ = true;
  }
  material_ = material;
  light_ = light;
  return true;
}

void ModeBadge::show(const std::wstring& label, const TextAnchor& anchor, HWND owner, const RECT* avoid, int appearance) {
  label_ = label;
  dictating_ = leaving_ = false;
  bars_.clear();
  open(anchor, owner, avoid, appearance);
}

void ModeBadge::showDictation(const std::vector<float>& bars, const std::wstring& label, const TextAnchor& anchor, HWND owner, const RECT* avoid,
                              int appearance) {
  bool showing = dictating_ && !leaving_ && visible();
  bool resized = !showing || label != label_ || bars.empty() != bars_.empty();
  if (bars.empty() && (!showing || !bars_.empty())) breathStart_ = GetTickCount64();  // began transcribing
  label_ = label;
  bars_ = bars;
  dictating_ = true;
  leaving_ = false;
  if (!showing) return open(anchor, owner, avoid, appearance);
  if (resized) {
    float width = std::max(kBadgeSide, contentWidth() + 2 * kBadgePadding);
    size_.cx = static_cast<LONG>(std::ceil(width * scale_));
    place(anchor, avoid);
    SetWindowPos(hwnd_, HWND_TOPMOST, position_.x, position_.y, size_.cx, size_.cy, SWP_NOACTIVATE);
  }
  if (material_ == 0) {
    render();
    // As faded in so far (tick), so a redraw during the fade does not flash.
    float alpha = Animates() ? std::min(1.f, static_cast<float>(GetTickCount64() - start_) / kBadgeFadeInMs) : 1;
    present(static_cast<BYTE>(std::lround(alpha * 255)));
  } else {
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
  }
  if (breathes()) SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
}

void ModeBadge::hideDictation() {
  if (!dictating_ || leaving_) return;
  if (!visible() || !Animates()) {
    dictating_ = false;
    return hide();
  }
  leaving_ = true;  // fades out as the badge does, as it last showed
  start_ = GetTickCount64() - kBadgeFadeInMs - kBadgeHoldMs;
  SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
}

bool ModeBadge::breathes() const {
  return dictating_ && !leaving_ && bars_.empty() && Animates();
}

float ModeBadge::contentWidth() const {
  float label = label_.empty() ? 0 : fonts_.widthOf(label_, fonts_.badge());
  return dictating_ ? DictationWidth(!bars_.empty(), label) : label;
}

void ModeBadge::drawContent(ID2D1RenderTarget* target, float width, ID2D1Brush* text) const {
  Line line = Measure(fonts_, label_, fonts_.badge());
  if (!dictating_) return DrawLine(target, line, (width - line.width) / 2, 0, kBadgeSide, text);
  float x = (width - contentWidth()) / 2;
  for (float bar : bars_) {
    float height = kBarMin + (kBarMax - kBarMin) * bar;
    D2D1_RECT_F rect = D2D1::RectF(x, (kBadgeSide - height) / 2, x + kBarWidth, (kBadgeSide + height) / 2);
    target->FillRoundedRectangle(D2D1::RoundedRect(rect, kBarWidth / 2, kBarWidth / 2), text);
    x += kBarWidth + kBarGap;
  }
  if (!bars_.empty()) x += kBarLabelGap - kBarGap;
  if (breathes()) text->SetOpacity(BreathAlpha(static_cast<float>(GetTickCount64() - breathStart_)));
  if (!label_.empty()) DrawLine(target, line, x, 0, kBadgeSide, text);
}

// Draws 繁, 簡 or A as a true complement of the theme color and window surface:
// on the filled side (left half for 半形, whole badge for 全形) the glyph is knocked out so the
// Acrylic/Mica/solid backdrop shows through; on the unfilled side the glyph is drawn in the theme color.
void ModeBadge::drawMode(ID2D1RenderTarget* target, float width, wchar_t glyph, float fill, ID2D1Geometry* clip) const {
  D2D1_SIZE_U pxSize = target->GetPixelSize();
  int pxW = static_cast<int>(pxSize.width), pxH = static_cast<int>(pxSize.height);
  if (pxW <= 0 || pxH <= 0) return;
  float dpiX = 96, dpiY = 96;
  target->GetDpi(&dpiX, &dpiY);
  BITMAPINFO bi{};
  bi.bmiHeader = {sizeof(BITMAPINFOHEADER), pxW, -pxH, 1, 32, BI_RGB};
  void* bits = nullptr;
  HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!dib || !bits) {
    if (dib) DeleteObject(dib);
    return;
  }
  HDC dc = CreateCompatibleDC(nullptr);
  HGDIOBJ old = SelectObject(dc, dib);
  ComPtr<ID2D1DCRenderTarget> glyphTarget;
  D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  RECT bounds{0, 0, pxW, pxH};
  ComPtr<IDWriteTextFormat> format;
  ComPtr<IDWriteTextLayout> layout;
  bool ascii = glyph < 128;
  if (SUCCEEDED(factory_->CreateDCRenderTarget(&props, &glyphTarget)) && SUCCEEDED(glyphTarget->BindDC(dc, &bounds)) &&
      SUCCEEDED(fonts_.factory()->CreateTextFormat(kTextFont, nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                                   DWRITE_FONT_STRETCH_NORMAL, ascii ? 18.f : 17.5f, L"zh-TW", &format)) &&
      SUCCEEDED(fonts_.factory()->CreateTextLayout(&glyph, 1, format.Get(), width, kBadgeSide, &layout))) {
    glyphTarget->SetDpi(dpiX, dpiY);
    glyphTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    // Centered by its ink, as on macOS: the line box leaves room above for ascenders, so a would sit low.
    DWRITE_OVERHANG_METRICS ink{};  // how far the ink reaches past each side of the badge, negative inside it
    layout->GetOverhangMetrics(&ink);
    D2D1_POINT_2F origin = D2D1::Point2F((ink.left - ink.right) / 2, (ink.top - ink.bottom) / 2);
    auto white = Brush(glyphTarget.Get(), D2D1::ColorF(1, 1, 1, 1));
    glyphTarget->BeginDraw();
    glyphTarget->Clear(D2D1::ColorF(0, 0, 0, 0));
    glyphTarget->DrawTextLayout(origin, layout.Get(), white.Get());
    glyphTarget->EndDraw();
  }
  SelectObject(dc, old);
  DeleteDC(dc);

  uint32_t themeRgb = BadgeColorRgb(light_);
  uint8_t tr = static_cast<uint8_t>((themeRgb >> 16) & 0xff);
  uint8_t tg = static_cast<uint8_t>((themeRgb >> 8) & 0xff);
  uint8_t tb = static_cast<uint8_t>(themeRgb & 0xff);
  int split = static_cast<int>(pxW * fill);
  auto* px = static_cast<uint32_t*>(bits);
  for (int y = 0; y < pxH; y++) {
    for (int x = 0; x < pxW; x++) {
      uint8_t fg = static_cast<uint8_t>(px[y * pxW + x] >> 24);
      bool inFill = x < split;
      uint8_t a = inFill ? static_cast<uint8_t>(255 - fg) : fg;
      uint8_t r = static_cast<uint8_t>((tr * a + 127) / 255);
      uint8_t g = static_cast<uint8_t>((tg * a + 127) / 255);
      uint8_t b = static_cast<uint8_t>((tb * a + 127) / 255);
      px[y * pxW + x] = (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
    }
  }
  ComPtr<ID2D1Bitmap> bmp;
  HRESULT hr = target->CreateBitmap(
      pxSize, bits, pxW * 4,
      D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &bmp);
  DeleteObject(dib);
  if (FAILED(hr) || !bmp) return;

  ComPtr<ID2D1Layer> layer;
  if (clip && SUCCEEDED(target->CreateLayer(&layer))) {
    target->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip), layer.Get());
  }
  target->DrawBitmap(bmp.Get(), D2D1::RectF(0, 0, width, kBadgeSide), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
  if (layer) target->PopLayer();
}

void ModeBadge::open(const TextAnchor& anchor, HWND owner, const RECT* avoid, int appearance) {
  if (!fonts_.ok()) return;
  if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return;
  if (!ensureWindow(MaterialOf(appearance), LightOf(appearance))) return;
  scale_ = DpiOf(owner) / 96.f;
  bool mode = !dictating_ && ParseModeLabel(label_).has_value();
  float width = mode ? kBadgeSide : std::max(kBadgeSide, contentWidth() + 2 * kBadgePadding);
  size_ = {static_cast<LONG>(std::ceil(width * scale_)), static_cast<LONG>(std::ceil(kBadgeSide * scale_))};
  place(anchor, avoid);
  start_ = GetTickCount64();
  if (material_ == 0) {
    render();
    present(0);
    SetWindowPos(hwnd_, HWND_TOPMOST, position_.x, position_.y, size_.cx, size_.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  } else {
    // As the candidate window: cloaked until its material is ready, and only cloaked between uses.
    if (!IsWindowVisible(hwnd_)) {
      Cloak(hwnd_, true);
      cloaked_ = true;
    }
    SetLayeredWindowAttributes(hwnd_, 0, 0, LWA_ALPHA);
    SendMessageW(hwnd_, WM_NCACTIVATE, TRUE, 0);
    SetWindowPos(hwnd_, HWND_TOPMOST, position_.x, position_.y, size_.cx, size_.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
    if (settling_) WaitForMaterial();
    settling_ = false;
    Cloak(hwnd_, false);
    cloaked_ = false;
  }
  SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
}

void ModeBadge::paint() {
  if (material_ == 0) return;  // the layered window was drawn by render()
  RECT client;
  GetClientRect(hwnd_, &client);
  D2D1_SIZE_U pixels = D2D1::SizeU(client.right, client.bottom);
  if (!target_) {
    D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(factory_->CreateHwndRenderTarget(properties, D2D1::HwndRenderTargetProperties(hwnd_, pixels), &target_))) return;
    targetSize_ = pixels;
  } else if (pixels.width != targetSize_.width || pixels.height != targetSize_.height) {
    target_->Resize(pixels);
    targetSize_ = pixels;
  }
  target_->SetDpi(96 * scale_, 96 * scale_);
  target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  target_->BeginDraw();
  target_->Clear(Fill(material_, light_));
  float width = client.right / scale_;
  if (std::optional<ModeGlyph> mode = !dictating_ ? ParseModeLabel(label_) : std::nullopt) {
    drawMode(target_.Get(), width, Widen(mode->glyph).front(), mode->fill, nullptr);
  } else {
    auto text = Brush(target_.Get(), Color(PaletteOf(light_).text));
    drawContent(target_.Get(), width, text.Get());
  }
  DrawEdge(target_.Get(), width, client.bottom / scale_, scale_, light_);
  if (target_->EndDraw() == D2DERR_RECREATE_TARGET) {
    target_.Reset();
    targetSize_ = {0, 0};
  }
}

// Under the anchor, above it at the screen's end, beside `avoid` when they overlap.
// In vertical writing, beside the line at the caret's height, as the candidate window.
void ModeBadge::place(const TextAnchor& anchor, const RECT* avoid) {
  const RECT& line = anchor.rect;
  int gap = static_cast<int>(std::lround(kGapToText * scale_));
  RECT work = WorkArea(line);
  side_ = anchor.verticalText ? SideOfLine(work.right - line.right - gap, line.left - gap - work.left, size_.cx)
                              : Metrics::LineSide::kNone;
  if (side_ != Metrics::LineSide::kNone) {
    position_ = {BesideLineX(side_, line.left, line.right, gap, size_.cx), std::min<LONG>(line.top, work.bottom - size_.cy)};
  } else {
    position_ = {line.left, line.bottom + gap};
    if (position_.y + size_.cy > work.bottom) position_.y = line.top - gap - size_.cy;
  }
  if (avoid) position_ = Beside(position_, size_, *avoid, gap, side_);
}

void ModeBadge::follow(const TextAnchor& anchor, const RECT* avoid) {
  if (!visible()) return;
  place(anchor, avoid);
  SetWindowPos(hwnd_, HWND_TOPMOST, position_.x, position_.y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
}

void ModeBadge::avoid(const RECT& rect) {
  if (!visible()) return;
  POINT moved = Beside(position_, size_, rect, static_cast<int>(std::lround(kGapToText * scale_)), side_);
  if (moved.x == position_.x && moved.y == position_.y) return;
  position_ = moved;
  SetWindowPos(hwnd_, HWND_TOPMOST, position_.x, position_.y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
}

void ModeBadge::hide() {
  dictating_ = leaving_ = false;
  if (!hwnd_) return;
  KillTimer(hwnd_, kAnimationTimer);
  if (material_ != 0) {
    Cloak(hwnd_, true);
    cloaked_ = true;
  } else {
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void ModeBadge::tick() {
  // 120ms in, 800ms held, 250ms out; dictation stays in until it is hidden, breathing while it transcribes.
  float elapsed = static_cast<float>(GetTickCount64() - start_);
  float alpha;
  if (dictating_ && !leaving_) {
    alpha = Animates() ? std::min(1.f, elapsed / kBadgeFadeInMs) : 1;
    if (breathes()) {
      if (material_ == 0) {
        render();
      } else {
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
    } else if (alpha >= 1) {
      KillTimer(hwnd_, kAnimationTimer);
    }
  } else if (elapsed < kBadgeFadeInMs) {
    alpha = elapsed / kBadgeFadeInMs;
  } else if (elapsed < kBadgeFadeInMs + kBadgeHoldMs) {
    alpha = 1;
  } else if (elapsed < kBadgeFadeInMs + kBadgeHoldMs + kBadgeFadeOutMs) {
    alpha = 1 - (elapsed - kBadgeFadeInMs - kBadgeHoldMs) / kBadgeFadeOutMs;
  } else {
    hide();
    return;
  }
  BYTE opacity = static_cast<BYTE>(std::lround(alpha * 255));
  if (material_ == 0) {
    present(opacity);
  } else {
    SetLayeredWindowAttributes(hwnd_, 0, opacity, LWA_ALPHA);
  }
}

void ModeBadge::render() {
  if (dc_) {
    SelectObject(dc_, oldBitmap_);
    DeleteDC(dc_);
    dc_ = nullptr;
  }
  if (bitmap_) DeleteObject(bitmap_);
  BITMAPINFO info{};
  info.bmiHeader = {sizeof(BITMAPINFOHEADER), size_.cx, -size_.cy, 1, 32, BI_RGB};
  void* bits = nullptr;
  bitmap_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  dc_ = CreateCompatibleDC(nullptr);
  oldBitmap_ = SelectObject(dc_, bitmap_);
  ComPtr<ID2D1DCRenderTarget> target;
  D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  if (FAILED(factory_->CreateDCRenderTarget(&properties, &target))) return;
  RECT bounds{0, 0, size_.cx, size_.cy};
  target->BindDC(dc_, &bounds);
  float scale = static_cast<float>(size_.cy) / kBadgeSide;
  target->SetDpi(96 * scale, 96 * scale);
  target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  float width = size_.cx / scale;
  target->BeginDraw();
  target->Clear(D2D1::ColorF(0, 0, 0, 0));
  D2D1_ROUNDED_RECT shape = D2D1::RoundedRect(D2D1::RectF(0.25f, 0.25f, width - 0.25f, kBadgeSide - 0.25f), PillRadius(), PillRadius());
  const Palette& colors = PaletteOf(light_);
  auto fill = Brush(target.Get(), Color(colors.background));
  target->FillRoundedRectangle(shape, fill.Get());
  if (std::optional<ModeGlyph> mode = !dictating_ ? ParseModeLabel(label_) : std::nullopt) {
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    factory_->CreateRoundedRectangleGeometry(shape, &clip);
    drawMode(target.Get(), width, Widen(mode->glyph).front(), mode->fill, clip.Get());
  } else {
    auto text = Brush(target.Get(), Color(colors.text));
    drawContent(target.Get(), width, text.Get());
  }
  auto edge = Brush(target.Get(), D2D1::ColorF(0, 0, 0, colors.edge));
  target->DrawRoundedRectangle(shape, edge.Get(), 0.5f);
  target->EndDraw();
}

void ModeBadge::present(BYTE alpha) {
  if (!dc_) return;
  POINT origin{0, 0};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
  UpdateLayeredWindow(hwnd_, nullptr, &position_, &size_, dc_, &origin, 0, &blend, ULW_ALPHA);
}

}  // namespace ProjectKey
