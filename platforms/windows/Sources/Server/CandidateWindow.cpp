#include "Server/CandidateWindow.h"

#include <dwmapi.h>
#include <uiautomation.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include "Common/Win.h"

using Microsoft::WRL::ComPtr;

namespace ProjectKey {

using namespace Layout;

namespace {

constexpr wchar_t kCandidateClass[] = L"IME_Candidate_Window";  // the class name the IME requirements ask for
constexpr wchar_t kBadgeClass[] = L"ProjectKeyModeBadge";
constexpr UINT_PTR kAnimationTimer = 1;
constexpr UINT kFrameMs = 8;

D2D1_COLOR_F Color(uint32_t rgb, float alpha = 1) {
  return D2D1::ColorF(((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, alpha);
}

bool ReducesMotion() {
  BOOL animate = TRUE;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
  return !animate;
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
  line.width = fonts.widthOf(text, format);
  return line;
}

// Draws one line centered vertically in a line box starting at `top`.
void DrawLine(ID2D1RenderTarget* target, const Line& line, float x, float top, float lineHeight, ID2D1Brush* brush) {
  if (line.layout) target->DrawTextLayout(D2D1::Point2F(x, top + (lineHeight - line.height) / 2), line.layout.Get(), brush);
}

ComPtr<ID2D1SolidColorBrush> Brush(ID2D1RenderTarget* target, D2D1_COLOR_F color) {
  ComPtr<ID2D1SolidColorBrush> brush;
  target->CreateSolidColorBrush(color, &brush);
  return brush;
}

// Setting::kAppearance: 0 深色, 1 Acrylic, 2 Mica, 3 Mica Alt, 4 淺色, 5 自動. The system
// material it shows through: 1 Acrylic, 2 Mica, 3 Mica Alt, or 0 none.
int MaterialOf(int appearance) {
  return appearance >= 1 && appearance <= 3 ? appearance : 0;
}

// 淺色, or 自動 and the materials while apps are in Windows' light mode; read at each showing,
// so a switch of the mode takes effect with the next candidates.
bool LightOf(int appearance) {
  if (appearance == 0 || appearance == 4) return appearance == 4;
  DWORD light = 0, size = sizeof(light);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
               RRF_RT_REG_DWORD, nullptr, &light, &size);
  return light != 0;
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
// light or dark as the window is. Flyouts (CandidateWindow) use DWMWCP_ROUND (8px,
// OverlayCornerRadius); small tooltips/badges (ModeBadge) use DWMWCP_ROUNDSMALL (4px, ControlCornerRadius).
void ApplyAppearance(HWND hwnd, int material, bool light, DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND) {
  static constexpr DWM_SYSTEMBACKDROP_TYPE kBackdrops[] = {DWMSBT_NONE, DWMSBT_TRANSIENTWINDOW, DWMSBT_MAINWINDOW, DWMSBT_TABBEDWINDOW};
  DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
  BOOL dark = !light;
  DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  uint32_t line = PaletteOf(light).line;
  COLORREF border = material ? DWMWA_COLOR_DEFAULT : RGB((line >> 16) & 0xff, (line >> 8) & 0xff, line & 0xff);
  DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
  DWM_SYSTEMBACKDROP_TYPE backdrop = kBackdrops[material];
  DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
  MARGINS margins = material ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
  DwmExtendFrameIntoClientArea(hwnd, &margins);
}

// What a window fills its client area with: the background, a tint of it over
// Acrylic, which shows the window behind as is, or nothing over Mica.
D2D1_COLOR_F Fill(int material, bool light) {
  uint32_t background = PaletteOf(light).background;
  return material == 0 ? Color(background) : material == 1 ? Color(background, kAcrylicTint) : D2D1::ColorF(0, 0, 0, 0);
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
      return 0;
    case WM_NCHITTEST: {
      // Only what a click does something on takes it; elsewhere it goes to the app.
      POINT at{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
      if (!self) return HTTRANSPARENT;
      ScreenToClient(hwnd, &at);
      return self->hitAt(at).kind != PanelHit::kNone ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_MOUSEMOVE:
      if (self) {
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
      if (self) self->pressed_ = self->hitAt({static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))});
      return 0;
    case WM_LBUTTONUP:
      if (self) {
        PanelHit hit = self->hitAt({static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))});
        PanelHit pressed = std::exchange(self->pressed_, {});
        if (hit.kind != PanelHit::kNone && hit.kind == pressed.kind && hit.row == pressed.row && hit.index == pressed.index) self->clicked(hit);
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
    case WM_NCDESTROY:
      if (self) {
        self->hwnd_ = nullptr;
        self->target_.Reset();
        self->content_.reset();
        self->oldContent_.reset();
        self->sliding_ = self->resizing_ = self->fading_ = self->hiding_ = self->cloaked_ = false;
        self->announced_.clear();
      }
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

void CandidateWindow::hoverAt(POINT client) {
  PanelHit hit = hitAt(client);
  if (hit.kind != PanelHit::kCandidate) hit = {};
  if (hit.kind == hover_.kind && hit.row == hover_.row && hit.index == hover_.index) return;
  hover_ = hit;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

PanelHit CandidateWindow::hitAt(POINT client) const {
  if (!clicked || !content_ || hiding_) return {};
  return HitCandidates(cells_, !content_->pageLabel.empty() && !content_->vertical, cellsRight(), client.x / scale_, client.y / scale_ - shownRowTop());
}

bool CandidateWindow::ensureWindow() {
  if (hwnd_) return true;
  if (!fonts_.ok()) return false;
  if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return false;
  RegisterClassOnce(kCandidateClass, WindowProc, CS_DROPSHADOW);
  // Layered for its opacity (applyFade), which takes the material along.
  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, kCandidateClass, L"", WS_POPUP, 0, 0, 1, 1,
                          nullptr, nullptr, gInstance, this);
  if (!hwnd_) return false;
  SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
  applyAppearance(0, false);
  return true;
}

void CandidateWindow::useAppearance(int appearance) {
  int material = MaterialOf(appearance);
  bool light = LightOf(appearance);
  if (material != material_ || light != light_) applyAppearance(material, light);
}

void CandidateWindow::applyAppearance(int material, bool light) {
  material_ = material;
  light_ = light;
  ApplyAppearance(hwnd_, material_, light_);
  target_.Reset();
  settling_ = true;
}

// Marks sit in the bottom pad; the letters typed (PanelContent::spelling) take a line over the sentence.
static float ProofRowHeight(const PanelContent& c) {
  return kProofPad + kProofLine * (c.spelling.empty() ? 1 : 2) + kProofPad;
}

float CandidateWindow::proofHeight() const {
  return content_ && content_->showsProof ? ProofRowHeight(*content_) : 0;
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
  float label = fonts_.widthOf(Widen(ReservedPageLabel(content_->pageLabel)), fonts_.page());
  return kPageLeft + label + kChevronGap + kChevronWidth + kChevronInset;
}

D2D1_SIZE_F CandidateWindow::fittingSize() const {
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
  if (!content_) return {};
  const auto& rows = content_->rows;
  // While typing (selectedRow -1), the one row, drawn as when choosing though its digits type
  // Zhuyin, so choosing from it changes nothing on screen.
  int labeledRow = std::max(0, content_->selectedRow);
  if (labeledRow >= static_cast<int>(rows.size())) return {};
  const auto& row = rows[labeledRow];
  if (content_->selection < 0 || content_->selection >= static_cast<int>(row.size())) return {};
  float cellHeight = kCellTop + kCellLine + kCellBottom;
  CellBox box = cells_[labeledRow][content_->selection];
  float top = kRowTop + labeledRow * (cellHeight + kCellGap) + box.top;
  return D2D1::RectF(box.left, top, box.left + box.width, top + cellHeight);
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

void CandidateWindow::show(const PanelContent& content, const RECT& anchor, HWND owner, int appearance, int after) {
  if (!ensureWindow()) return;
  useAppearance(appearance);
  bool wasVisible = visible();
  // One window changing shape: it moves and resizes to the new content, across the text when it
  // changes sides, while the highlight slides, the rows move with it and the proof row fades
  // between its places.
  bool animate = wasVisible && content_ && !ReducesMotion();
  D2D1_RECT_F from = shownSelectionRect();
  std::optional<PanelContent> old = content_;
  bool oldProofBelow = proofBelow_;
  float oldRowTop = content_ ? shownRowTop() : 0;
  content_ = content;
  // Measured once here, not on each mouse move: DirectWrite lays out every candidate.
  cells_.clear();
  for (const auto& row : content_->rows) {
    std::vector<int> spans;
    std::vector<float> naturalWidths;
    for (const std::string& word : row) {
      spans.push_back(fonts_.span(Widen(word)));
      naturalWidths.push_back(fonts_.cellWidth(Widen(word)));
    }
    float pageLine = content_->pageLabel.empty() ? 0 : PageLineWidth(fonts_.widthOf(Widen(ReservedPageLabel(content_->pageLabel)), fonts_.page()));
    cells_.push_back(content_->vertical ? ColumnCells(naturalWidths, pageLine)
                                        : RowCells(spans, naturalWidths, fonts_.columnWidth(), content_->gridAligned));
  }

  D2D1_SIZE_F size = fittingSize();
  UINT dpi = DpiOf(owner);
  scale_ = dpi / 96.f;
  int width = static_cast<int>(std::ceil(size.width * scale_)), height = static_cast<int>(std::ceil(size.height * scale_));
  RECT work = WorkArea(anchor);
  int gap = static_cast<int>(std::lround(kGapToText * scale_));
  RECT frame;
  frame.left = anchor.left - static_cast<int>(std::lround(kAnchorInset * scale_));
  frame.top = anchor.bottom + gap + after;
  proofBelow_ = frame.top + height > work.bottom;
  if (proofBelow_) frame.top = anchor.top - gap - after - height;
  frame.left = std::max(work.left, std::min(frame.left, work.right - width));
  frame.right = frame.left + width;
  frame.bottom = frame.top + height;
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
  bool moved = !EqualRect(&current, &frame);
  resizing_ = animate && (moved || oldRowTop != rowTop() || old->showsProof != content_->showsProof || oldProofBelow != proofBelow_);
  if (resizing_) {
    frameFrom_ = current;
    frameTo_ = frame;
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
  POINT pointer;
  hover_ = {};
  if (GetCursorPos(&pointer) && ScreenToClient(hwnd_, &pointer)) {
    PanelHit hit = hitAt(pointer);
    if (hit.kind == PanelHit::kCandidate) hover_ = hit;
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  if (!wasVisible) appear();
  if (sliding_ || resizing_ || fading_) SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
  announceSelection();
}

// Screen readers follow the focus, which stays in the app, as this window never takes it. A UI
// Automation notification reads the selected candidate and its place in the row without moving
// it; a list of candidates as UIA fragments, for a window nobody focuses, would add much more for
// the same speech. The host provider of the window is enough to raise it on.
void CandidateWindow::announceSelection() {
  std::wstring text;
  if (content_->selectedRow >= 0 && content_->selectedRow < static_cast<int>(content_->rows.size())) {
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
  useAppearance(appearance);
  bool wasVisible = visible();
  content_ = content;
  proofBelow_ = false;
  pillTo_ = {};
  D2D1_SIZE_F size = fittingSize();
  scale_ = DpiOf(owner) / 96.f;
  int width = static_cast<int>(std::ceil(size.width * scale_)), height = static_cast<int>(std::ceil(size.height * scale_));
  int gap = static_cast<int>(std::lround(kHintGap * scale_));
  const RECT& next = panel.placed_;
  placed_.left = next.left;
  placed_.top = panel.proofBelow_ ? next.top - gap - height : next.bottom + gap;
  placed_.right = placed_.left + width;
  placed_.bottom = placed_.top + height;
  SetWindowPos(hwnd_, HWND_TOPMOST, placed_.left, placed_.top, width, height, SWP_NOACTIVATE);
  if (!wasVisible) prepareToAppear();
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  if (!wasVisible) appear();
  if (fading_) SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
}

void CandidateWindow::showProof(const PanelContent& proof, CandidateWindow& column, const PanelContent& rows, const RECT& anchor,
                                HWND owner, int appearance) {
  if (!ensureWindow()) return;
  useAppearance(appearance);
  bool wasVisible = visible();
  content_ = proof;
  pillTo_ = {};
  D2D1_SIZE_F size = fittingSize();
  scale_ = DpiOf(owner) / 96.f;
  int width = static_cast<int>(std::ceil(size.width * scale_)), height = static_cast<int>(std::ceil(size.height * scale_));
  column.show(rows, anchor, owner, appearance, height + static_cast<int>(std::lround(kProofWindowGap * scale_)));
  proofBelow_ = column.proofBelow_;  // on the column's side of the text
  RECT work = WorkArea(anchor);
  int gap = static_cast<int>(std::lround(kGapToText * scale_));
  placed_.left = std::max(work.left, std::min(anchor.left - static_cast<int>(std::lround(kAnchorInset * scale_)), work.right - width));
  placed_.top = proofBelow_ ? anchor.top - gap - height : anchor.bottom + gap;
  placed_.right = placed_.left + width;
  placed_.bottom = placed_.top + height;
  badge_.avoid(placed_);
  SetWindowPos(hwnd_, HWND_TOPMOST, placed_.left, placed_.top, width, height, SWP_NOACTIVATE);
  if (!wasVisible) prepareToAppear();
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  if (!wasVisible) appear();
  if (fading_) SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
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
  fading_ = !ReducesMotion();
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
  float t = std::min(1.f, static_cast<float>(GetTickCount64() - fadeStart_) / kWindowFadeMs);
  return fadeFrom_ + (fadeTo_ - fadeFrom_) * t;
}

void CandidateWindow::applyFade() {
  SetLayeredWindowAttributes(hwnd_, 0, static_cast<BYTE>(std::lround(fadeAlpha() * 255)), LWA_ALPHA);
}

void CandidateWindow::tick() {
  ULONGLONG now = GetTickCount64();
  bool wasFading = fading_;
  if (fading_ && now - fadeStart_ >= static_cast<ULONGLONG>(kWindowFadeMs)) {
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
    auto mix = [e](LONG a, LONG b) { return static_cast<int>(std::lround(a + (b - a) * e)); };
    int left = mix(frameFrom_.left, frameTo_.left), top = mix(frameFrom_.top, frameTo_.top);
    int right = mix(frameFrom_.right, frameTo_.right), bottom = mix(frameFrom_.bottom, frameTo_.bottom);
    SetWindowPos(hwnd_, HWND_TOPMOST, left, top, right - left, bottom - top, SWP_NOACTIVATE);
    progress_ = e;
    if (t >= 1) {
      resizing_ = false;
      oldContent_.reset();
    }
  }
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  if (!sliding_ && !resizing_ && !fading_) KillTimer(hwnd_, kAnimationTimer);
}

void CandidateWindow::hide() {
  if (!visible()) return;
  announced_.clear();
  NotifyWinEvent(EVENT_OBJECT_IME_HIDE, hwnd_, OBJID_CLIENT, CHILDID_SELF);
  if (ReducesMotion()) {
    finishHide();
    return;
  }
  fadeFrom_ = fadeAlpha();
  fadeTo_ = 0;
  fadeStart_ = GetTickCount64();
  fading_ = hiding_ = true;
  SetTimer(hwnd_, kAnimationTimer, kFrameMs, nullptr);
}

void CandidateWindow::finishHide() {
  KillTimer(hwnd_, kAnimationTimer);
  sliding_ = resizing_ = fading_ = hiding_ = false;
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
  } else {
    target_->Resize(pixels);
  }
  target_->SetDpi(96 * scale_, 96 * scale_);
  target_->SetTextAntialiasMode(material() ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
  float width = client.right / scale_, height = client.bottom / scale_;

  target_->BeginDraw();
  target_->Clear(Fill(material_, light_));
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
  if (target_->EndDraw() == D2DERR_RECREATE_TARGET) target_.Reset();
}

// A proof row, with the line between it and the rows, at the edge next to the text.
void CandidateWindow::drawProofRow(ID2D1RenderTarget* target, const PanelContent& c, bool below, float alpha, float width,
                                   float height) {
  float rowHeight = ProofRowHeight(c);
  float top = below ? height - rowHeight : 0;
  ComPtr<ID2D1Layer> layer;
  if (alpha < 1 && SUCCEEDED(target->CreateLayer(&layer))) {
    target->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            D2D1::IdentityMatrix(), alpha),
                      layer.Get());
  }
  if (!c.rows.empty()) {
    auto line = Brush(target, Color(PaletteOf(light_).line, material() ? 0.6f : 1));
    float y = below ? top - 1 : rowHeight;
    target->FillRectangle(D2D1::RectF(0, y, width, y + 1), line.Get());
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
  auto muted = Brush(target, Color(colors.muted));
  if (!c.spelling.empty()) {
    DrawLine(target, Measure(fonts_, Widen(c.spelling), fonts_.proof()), x, lineTop, kProofLine, muted.Get());
    lineTop += kProofLine;
  }
  float markTop = lineTop + kProofLine + kMarkGap;
  Metrics::Colors::Theme theme = gTheme;
  uint32_t soft = light_ ? theme.lightAccentSoft : theme.accentSoft;
  auto accentSoft = Brush(target, Color(soft));
  auto doubtMark = Brush(target, Color(soft, kDoubtMarkAlpha));
  if (!c.keyHint.empty()) {
    float w = keyWidth(c);
    float right = static_cast<float>(target->GetSize().width) - kProofRight;
    D2D1_RECT_F cap = D2D1::RectF(right - w, lineTop + (kProofLine - kKeyHeight) / 2, right, lineTop + (kProofLine + kKeyHeight) / 2);
    // A key: a face with a hairline edge, raised on a darker lip along its bottom (4px Win11 ControlCornerRadius).
    D2D1_ROUNDED_RECT face = D2D1::RoundedRect(D2D1::RectF(cap.left + 0.25f, cap.top + 0.25f, cap.right - 0.25f, cap.bottom - 0.25f), kPillRadius, kPillRadius);
    auto lip = Brush(target, D2D1::ColorF(0, 0, 0, colors.lip));
    target->DrawLine(D2D1::Point2F(cap.left + kPillRadius, cap.bottom + kKeyLip / 2), D2D1::Point2F(cap.right - kPillRadius, cap.bottom + kKeyLip / 2), lip.Get(), kKeyLip);
    auto faceFill = Brush(target, Color(colors.muted, 0.16f));
    target->FillRoundedRectangle(face, faceFill.Get());
    auto edge = Brush(target, Color(colors.muted, 0.35f));
    target->DrawRoundedRectangle(face, edge.Get(), 0.5f);
    Line key = Measure(fonts_, Widen(c.keyHint), fonts_.key());
    auto text = Brush(target, Color(colors.text));
    DrawLine(target, key, (cap.left + cap.right - key.width) / 2, cap.top, kKeyHeight, text.Get());
  }
  if (!c.replacedText.empty()) {
    Line replaced = Measure(fonts_, Widen(c.replacedText), fonts_.proof());
    if (replaced.layout) replaced.layout->SetStrikethrough(TRUE, {0, static_cast<UINT32>(Widen(c.replacedText).size())});
    DrawLine(target, replaced, x, lineTop, kProofLine, muted.Get());
    x += replaced.width;
    Line arrow = Measure(fonts_, kReplacedArrow, fonts_.proof());
    DrawLine(target, arrow, x, lineTop, kProofLine, muted.Get());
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
      DrawLine(target, line, at, lineTop, kProofLine, muted.Get());
      at += line.width;
    } else if (c.caret < length && c.activeSegment < 0) {
      target->FillRectangle(D2D1::RectF(at, lineTop + 1, at + 1, lineTop + kProofLine - 1), accentSoft.Get());
    }
  };
  if (c.caret == 0) drawCursor(x);
  uint32_t start = 0;
  for (size_t i = 0; i < c.segments.size(); i++) {
    std::wstring segment = Widen(c.segments[i]);
    uint32_t segmentLength = static_cast<uint32_t>(segment.size());
    bool active = static_cast<int>(i) == c.activeSegment;
    // A conversion preview shows its result in full text color.
    auto brush = active ? accentSoft : hint ? Brush(target, Color(colors.text)) : muted;
    float left = x;
    uint32_t split = c.caret > start && c.caret < start + segmentLength ? c.caret - start : 0;
    if (split) {
      Line head = Measure(fonts_, segment.substr(0, split), fonts_.proof());
      DrawLine(target, head, x, lineTop, kProofLine, brush.Get());
      x += head.width;
      drawCursor(x);
      Line tail = Measure(fonts_, segment.substr(split), fonts_.proof());
      DrawLine(target, tail, x, lineTop, kProofLine, brush.Get());
      x += tail.width;
    } else {
      Line line = Measure(fonts_, segment, fonts_.proof());
      DrawLine(target, line, x, lineTop, kProofLine, brush.Get());
      x += line.width;
    }
    ID2D1Brush* mark = active ? accentSoft.Get() : i < c.doubtful.size() && c.doubtful[i] ? doubtMark.Get() : nullptr;
    if (mark) {
      D2D1_RECT_F line = D2D1::RectF(left + kMarkInset, markTop, x - kMarkInset, markTop + kMarkHeight);
      target->FillRoundedRectangle(D2D1::RoundedRect(line, 1, 1), mark);
    }
    start += segmentLength;
    if (c.caret == start && start > 0) drawCursor(x);
  }
}

void CandidateWindow::drawCandidates(ID2D1RenderTarget* target, float top, float width) {
  float cellHeight = kCellTop + kCellLine + kCellBottom;
  D2D1_RECT_F pill = shownSelectionRect();
  pill.top += top;
  pill.bottom += top;
  const Palette& colors = PaletteOf(light_);
  if (!IsEmpty(pill)) {
    auto fill = Brush(target, content_->selectedRow >= 0 ? Color(content_->excluding ? kDanger : gTheme.load().accent) : Color(colors.text, kGuessAlpha));
    target->FillRoundedRectangle(D2D1::RoundedRect(pill, kPillRadius, kPillRadius), fill.Get());
  }
  auto text = Brush(target, Color(colors.text));
  auto white = Brush(target, D2D1::ColorF(1, 1, 1, 1));
  auto onLabel = Brush(target, D2D1::ColorF(1, 1, 1, 0.72f));
  auto muted = Brush(target, Color(colors.muted));
  float labelWidth = fonts_.widthOf(L"6", fonts_.label());
  for (size_t r = 0; r < content_->rows.size(); r++) {
    float rowTop = top + kRowTop + r * (cellHeight + kCellGap);
    bool labeled = static_cast<int>(r) == std::max(0, content_->selectedRow);  // as selectionRect says
    const auto& row = content_->rows[r];
    for (size_t i = 0; i < row.size(); i++) {
      std::wstring candidate = Widen(row[i]);
      float x = cells_[r][i].left, cellTop = rowTop + cells_[r][i].top;
      bool on = labeled && content_->selectedRow >= 0 && static_cast<int>(i) == content_->selection;  // on the accent
      if (!on && hover_.kind == PanelHit::kCandidate && hover_.row == static_cast<int>(r) && hover_.index == static_cast<int>(i)) {
        auto hover = Brush(target, Color(colors.text, kHoverAlpha));
        D2D1_RECT_F cell = D2D1::RectF(x, cellTop, x + cells_[r][i].width, cellTop + cellHeight);
        target->FillRoundedRectangle(D2D1::RoundedRect(cell, kPillRadius, kPillRadius), hover.Get());
      }
      Line word = Measure(fonts_, candidate, fonts_.candidate());
      float wordTop = cellTop + kCellTop + (kCellLine - word.height) / 2;
      if (labeled) {
        // The label shares the candidate's baseline.
        Line label = Measure(fonts_, std::to_wstring(i + 1), fonts_.label());
        if (label.layout) {
          target->DrawTextLayout(D2D1::Point2F(x + kCellSide, wordTop + word.baseline - label.baseline), label.layout.Get(),
                                 on ? onLabel.Get() : muted.Get());
        }
      }
      float wordLeft = x + kCellSide + labelWidth + kLabelGap;
      if (word.layout) {
        target->DrawTextLayout(D2D1::Point2F(wordLeft, wordTop), word.layout.Get(), on ? white.Get() : text.Get());
      }
    }
  }
  if (!content_->pageLabel.empty()) {  // the chevron and page label sit on the first row
    float x = width - kChevronInset - kChevronWidth, middle = top + kChevronMiddle;
    if (content_->vertical) {  // no grid to unfold: ←→ turn the pages, so the label alone, under the column
      Line page = Measure(fonts_, Widen(content_->pageLabel), fonts_.page());
      const CellBox& first = cells_[0][0];
      DrawLine(target, page, first.left + first.width - kCellSide - page.width, top + RowsHeight(cells_) - kRowBottom, kPageLine, muted.Get());
      return;
    }
    float tip = content_->expanded ? -kChevronHeight / 2 : kChevronHeight / 2;  // up or down
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundCaps;
    factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                            D2D1_LINE_JOIN_ROUND),
                                nullptr, 0, &roundCaps);
    D2D1_POINT_2F apex = D2D1::Point2F(x + kChevronWidth / 2, middle + tip);
    target->DrawLine(D2D1::Point2F(x, middle - tip), apex, muted.Get(), kChevronLine, roundCaps.Get());
    target->DrawLine(apex, D2D1::Point2F(x + kChevronWidth, middle - tip), muted.Get(), kChevronLine, roundCaps.Get());
    Line page = Measure(fonts_, Widen(content_->pageLabel), fonts_.page());
    DrawLine(target, page, x - kChevronGap - page.width, top + kRowTop + kCellTop, kCellLine, muted.Get());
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
    case WM_NCDESTROY:
      if (self) {
        self->hwnd_ = nullptr;
        self->target_.Reset();
        self->cloaked_ = false;
      }
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

namespace {

// The badge's frame moved beside `rect` when it overlaps it: right of it, or
// left when the screen ends. Both hang from the text, so their tops already line up.
POINT Beside(POINT position, SIZE size, const RECT& rect, int gap) {
  RECT badge{position.x, position.y, position.x + size.cx, position.y + size.cy};
  RECT overlap;
  if (!IntersectRect(&overlap, &badge, &rect)) return position;
  RECT work = WorkArea(rect);
  position.x = rect.right + gap;
  if (position.x + size.cx > work.right) position.x = rect.left - gap - size.cx;
  return position;
}

// Whether windows animate: off with Windows' 動畫效果 setting.
bool Animates() {
  BOOL animates = TRUE;
  return !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animates, 0) || animates;
}

struct ModeBadgeGlyph {
  wchar_t glyph;
  bool fullWidth;
};

// Matches Controller's ModeLabel ("ㄅ半", "ㄅ全", "ㄅ半簡", "ㄅ半繁", "拼半", "Ａ半", ...),
// leaving dictation and status messages (e.g. "無法使用麥克風") to plain text.
std::optional<ModeBadgeGlyph> ParseModeLabel(const std::wstring& label) {
  if (label.size() != 2 && label.size() != 3) return std::nullopt;
  wchar_t mode = label[0], width = label[1];
  if (width != L'半' && width != L'全') return std::nullopt;
  if (mode == L'あ' && label.size() == 2) return ModeBadgeGlyph{L'あ', width == L'全'};
  if (mode != L'Ａ' && mode != L'ㄅ' && mode != L'拼') return std::nullopt;
  bool simplified = false;
  if (label.size() == 3) {
    if (label[2] == L'簡') {
      simplified = true;
    } else if (label[2] != L'繁') {
      return std::nullopt;
    }
  }
  return ModeBadgeGlyph{mode == L'Ａ' ? L'A' : simplified ? L'簡' : L'繁', width == L'全'};
}

// Windows-only 切換提示色 (HKCU\Software\ProjectKey\BadgeColor):
// 0 跟隨主題色 (default), 1 白 (monochrome: white on dark, dark ink on light),
// 2..8 presets (青綠..石墨), 9 跟隨系統, 10 自訂 (CustomBadgeColor).
uint32_t BadgeColorRgb(bool light) {
  DWORD choice = 0, size = sizeof(choice);
  RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"BadgeColor", RRF_RT_REG_DWORD, nullptr, &choice, &size);
  if (choice == 1) return PaletteOf(light).text;
  Metrics::Colors::Theme theme = gTheme.load();
  if (choice >= 2 && choice <= 8) {
    theme = Metrics::Colors::ThemeOf(static_cast<int>(choice - 2));
  } else if (choice == 9) {
    theme = Metrics::Colors::ThemeOf(Metrics::Colors::kSystemTheme, SystemAccent());
  } else if (choice == 10) {
    DWORD custom = Metrics::Colors::kAccent;
    size = sizeof(custom);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"CustomBadgeColor", RRF_RT_REG_DWORD, nullptr, &custom, &size);
    theme = Metrics::Colors::ThemeOf(Metrics::Colors::kCustomTheme, Metrics::Colors::kNoColor, custom);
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
    settling_ = true;
  }
  material_ = material;
  light_ = light;
  return true;
}

void ModeBadge::show(const std::wstring& label, const RECT& anchor, HWND owner, const RECT* avoid, int appearance) {
  label_ = label;
  dictating_ = leaving_ = false;
  bars_.clear();
  open(anchor, owner, avoid, appearance);
}

void ModeBadge::showDictation(const std::vector<float>& bars, const std::wstring& label, const RECT& anchor, HWND owner, const RECT* avoid,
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
  if (breathes()) SetTimer(hwnd_, kAnimationTimer, kFrameMs * 2, nullptr);
}

void ModeBadge::hideDictation() {
  if (!dictating_ || leaving_) return;
  if (!visible() || !Animates()) {
    dictating_ = false;
    return hide();
  }
  leaving_ = true;  // fades out as the badge does, as it last showed
  start_ = GetTickCount64() - kBadgeFadeInMs - kBadgeHoldMs;
  SetTimer(hwnd_, kAnimationTimer, kFrameMs * 2, nullptr);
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
void ModeBadge::drawMode(ID2D1RenderTarget* target, float width, wchar_t glyph, bool fullWidth, ID2D1Geometry* clip) const {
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
  bool ascii = glyph < 128;
  if (SUCCEEDED(factory_->CreateDCRenderTarget(&props, &glyphTarget)) && SUCCEEDED(glyphTarget->BindDC(dc, &bounds)) &&
      SUCCEEDED(fonts_.factory()->CreateTextFormat(kTextFont, nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                                   DWRITE_FONT_STRETCH_NORMAL, ascii ? 18.f : 17.5f, L"zh-TW", &format))) {
    glyphTarget->SetDpi(dpiX, dpiY);
    glyphTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    auto white = Brush(glyphTarget.Get(), D2D1::ColorF(1, 1, 1, 1));
    glyphTarget->BeginDraw();
    glyphTarget->Clear(D2D1::ColorF(0, 0, 0, 0));
    glyphTarget->DrawTextW(&glyph, 1, format.Get(), D2D1::RectF(0, 0, width, kBadgeSide), white.Get());
    glyphTarget->EndDraw();
  }
  SelectObject(dc, old);
  DeleteDC(dc);

  uint32_t themeRgb = BadgeColorRgb(light_);
  uint8_t tr = static_cast<uint8_t>((themeRgb >> 16) & 0xff);
  uint8_t tg = static_cast<uint8_t>((themeRgb >> 8) & 0xff);
  uint8_t tb = static_cast<uint8_t>(themeRgb & 0xff);
  int split = pxW / 2;
  auto* px = static_cast<uint32_t*>(bits);
  for (int y = 0; y < pxH; y++) {
    for (int x = 0; x < pxW; x++) {
      uint8_t fg = static_cast<uint8_t>(px[y * pxW + x] >> 24);
      bool inFill = fullWidth || x < split;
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

void ModeBadge::open(const RECT& anchor, HWND owner, const RECT* avoid, int appearance) {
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
  SetTimer(hwnd_, kAnimationTimer, kFrameMs * 2, nullptr);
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
  } else {
    target_->Resize(pixels);
  }
  target_->SetDpi(96 * scale_, 96 * scale_);
  target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  target_->BeginDraw();
  target_->Clear(Fill(material_, light_));
  float width = client.right / scale_;
  if (std::optional<ModeBadgeGlyph> mode = !dictating_ ? ParseModeLabel(label_) : std::nullopt) {
    drawMode(target_.Get(), width, mode->glyph, mode->fullWidth, nullptr);
  } else {
    auto text = Brush(target_.Get(), Color(PaletteOf(light_).text));
    drawContent(target_.Get(), width, text.Get());
  }
  if (target_->EndDraw() == D2DERR_RECREATE_TARGET) target_.Reset();
}

// Under the anchor, above it at the screen's end, beside `avoid` when they overlap.
void ModeBadge::place(const RECT& anchor, const RECT* avoid) {
  int gap = static_cast<int>(std::lround(kGapToText * scale_));
  position_ = {anchor.left, anchor.bottom + gap};
  if (position_.y + size_.cy > WorkArea(anchor).bottom) position_.y = anchor.top - gap - size_.cy;
  if (avoid) position_ = Beside(position_, size_, *avoid, gap);
}

void ModeBadge::follow(const RECT& anchor, const RECT* avoid) {
  if (!visible()) return;
  place(anchor, avoid);
  SetWindowPos(hwnd_, HWND_TOPMOST, position_.x, position_.y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
}

void ModeBadge::avoid(const RECT& rect) {
  if (!visible()) return;
  POINT moved = Beside(position_, size_, rect, static_cast<int>(std::lround(kGapToText * DpiOf(GetWindow(hwnd_, GW_OWNER)) / 96.f)));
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
  D2D1_ROUNDED_RECT shape = D2D1::RoundedRect(D2D1::RectF(0.25f, 0.25f, width - 0.25f, kBadgeSide - 0.25f), kPillRadius, kPillRadius);
  const Palette& colors = PaletteOf(light_);
  auto fill = Brush(target.Get(), Color(colors.background));
  target->FillRoundedRectangle(shape, fill.Get());
  if (std::optional<ModeBadgeGlyph> mode = !dictating_ ? ParseModeLabel(label_) : std::nullopt) {
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    factory_->CreateRoundedRectangleGeometry(shape, &clip);
    drawMode(target.Get(), width, mode->glyph, mode->fullWidth, clip.Get());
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
