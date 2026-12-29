#include "Server/KeyboardWindow.h"

#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

#include "Common/Protocol.h"
#include "Common/Win.h"
#include "Server/WindowStyle.h"

using Microsoft::WRL::ComPtr;

namespace ProjectKey {

namespace {

using Hit = DesktopKeyboard::Hit;
namespace Osk = OskMetrics;

// The macOS keyboard's colors (OnScreenKeyboardPanel.mm CurrentPalette).
struct KeyColors {
  uint32_t background, surface, key, keyHover, keyFunction, keyFunctionHover, keyTone, subLabel;
  uint32_t edge;
  float edgeAlpha, lipAlpha;
};
constexpr KeyColors kDarkKeys{kBackground, Osk::Dark::kSurface, Osk::Dark::kKey, Osk::Dark::kKeyHover, Osk::Dark::kKeyFn,
                              Osk::Dark::kKeyFnHover, Osk::Dark::kKeyTone, Osk::Dark::kSubLabel, 0xffffff, 0.07f, 0.38f};
constexpr KeyColors kLightKeys{Osk::Light::kBackground, Osk::Light::kSurface, Osk::Light::kKey, Osk::Light::kKeyHover, Osk::Light::kKeyFn,
                               Osk::Light::kKeyFnHover, Osk::Light::kKeyTone, Osk::Light::kSubLabel, 0x000000, 0.06f, 0.16f};

const KeyColors& KeysOf(bool light) { return light ? kLightKeys : kDarkKeys; }

uint32_t SoftAccent(bool light) {
  const Theme theme = gTheme;
  return light ? theme.lightAccentSoft : theme.accentSoft;
}

// Until when a VK_PACKET is taken for direct text sent from here. It normally comes at once; a busy app takes longer.
std::atomic<ULONGLONG> gDirectTextUntil{0};
constexpr ULONGLONG kDirectTextMs = 5000;
// The same for a Return sent from here, which one VK_RETURN takes.
std::atomic<ULONGLONG> gReturnUntil{0};

// Types into the foreground app as a hardware keyboard would.
// shortcut: Windows drops this for apps running as administrator; typing there needs a server with uiAccess.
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
    if (tap.keyEvent.sendsSentence) gReturnUntil = GetTickCount64() + kDirectTextMs;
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
    const wchar_t character = Widen(tap.directText).front();  // every direct key types one
    key(0, character, KEYEVENTF_UNICODE);
    key(0, character, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP);
    gDirectTextUntil = GetTickCount64() + kDirectTextMs;
  }
  SendInput(static_cast<UINT>(events.size()), events.data(), sizeof(INPUT));
}

}  // namespace

bool KeyboardWindow::SentDirectText() {
  return gDirectTextUntil > GetTickCount64();
}

bool KeyboardWindow::TakeSentReturn() {
  return gReturnUntil.exchange(0) > GetTickCount64();
}

LRESULT CALLBACK KeyboardWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
  }
  auto* self = reinterpret_cast<KeyboardWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(hwnd, &ps);
      self->paint();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_LBUTTONDOWN:
      self->press(lParam);
      return 0;
    case WM_LBUTTONUP:
      if (self->dragOffset_) ReleaseCapture();
      return 0;
    case WM_CAPTURECHANGED:
      self->dragOffset_.reset();
      return 0;
    case WM_MOUSEMOVE: {
      if (self->dragOffset_) {
        self->drag();
        return 0;
      }
      TRACKMOUSEEVENT leave{sizeof(leave), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&leave);
      int hovered = self->itemAt(lParam);
      if (std::exchange(self->keyboard_.hovered, hovered) != hovered) InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSELEAVE:
      if (std::exchange(self->keyboard_.hovered, -1) != -1) InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_DPICHANGED:
      self->relayout();
      return 0;
    case WM_SETTINGCHANGE:
      InvalidateSystemSettingCache();
      self->useAppearance(self->appearance_);
      break;
    case WM_NCDESTROY:
      self->hwnd_ = nullptr;
      self->brush_.Reset();
      self->target_.Reset();
      self->dragOffset_.reset();
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

void KeyboardWindow::open(int keyboardLayout, int appearance) {
  if (hwnd_ || !fonts_.ok()) return;
  if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return;
  if (!roundCaps_) {
    factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                            D2D1_LINE_JOIN_ROUND),
                                nullptr, 0, &roundCaps_);
  }
  keyboard_.pinnable = keyboard_.pinned = true;
  MONITORINFO info{sizeof(info)};
  GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &info);
  const RECT& area = info.rcWork;
  RegisterClassOnce(Protocol::kKeyboardClass, WindowProc, CS_DROPSHADOW);
  hwnd_ = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, Protocol::kKeyboardClass, L"Project Key", WS_POPUP,
                          area.left, area.top, 1, 1, nullptr, nullptr, gInstance, this);
  if (!hwnd_) return;
  update(keyboardLayout, appearance);  // sizes it, for the monitor it is on
  RECT frame{};
  GetWindowRect(hwnd_, &frame);
  const LONG x = (area.left + area.right - (frame.right - frame.left)) / 2;
  const LONG y = area.bottom - (frame.bottom - frame.top) - std::lround(12 * scale_);
  SetWindowPos(hwnd_, HWND_TOPMOST, x, std::max(area.top, y), 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_SHOWWINDOW);
}

void KeyboardWindow::close() {
  const std::optional<PanelContent> content = std::exchange(keyboard_.content, std::nullopt);
  announced_.clear();
  if (hwnd_) DestroyWindow(hwnd_);  // WM_NCDESTROY forgets it
  if (content && closed) closed(*content);
}

void KeyboardWindow::update(int keyboardLayout, int appearance) {
  if (!hwnd_) return;
  keyboard_.useLayout(keyboardLayout);
  useAppearance(appearance);
  relayout();
}

void KeyboardWindow::setContent(std::optional<PanelContent> content) {
  if (!hwnd_) return;
  keyboard_.content = std::move(content);
  relayout();
  if (keyboard_.content) AnnounceSelection(hwnd_, *keyboard_.content, announced_);
  else announced_.clear();
}

void KeyboardWindow::useAppearance(int appearance) {
  appearance_ = appearance;
  light_ = LightOf(appearance);
  ApplyAppearance(hwnd_, 0, light_);
  InvalidateRect(hwnd_, nullptr, FALSE);
}

// Lays the keyboard out again, its window growing or shrinking upward.
void KeyboardWindow::relayout() {
  scale_ = DpiOf(hwnd_) / 96.f;
  keyboard_.layout([this](const std::string& utf8, float size, bool mono) {
    return text(utf8, size, mono ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL, mono).width;
  });
  RECT frame{};
  GetWindowRect(hwnd_, &frame);
  const LONG width = static_cast<LONG>(std::ceil(Osk::kPanelWidth * scale_)), height = static_cast<LONG>(std::ceil(keyboard_.height() * scale_));
  if (width != frame.right - frame.left || height != frame.bottom - frame.top) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info);
    SetWindowPos(hwnd_, nullptr, frame.left, std::max(info.rcWork.top, frame.bottom - height), width, height, SWP_NOACTIVATE | SWP_NOZORDER);
  }
  POINT pointer{};
  keyboard_.hovered = GetCursorPos(&pointer) && WindowFromPoint(pointer) == hwnd_ && ScreenToClient(hwnd_, &pointer)
                          ? keyboard_.itemAt(pointer.x / scale_, pointer.y / scale_)
                          : -1;
  InvalidateRect(hwnd_, nullptr, FALSE);
}

int KeyboardWindow::itemAt(LPARAM lParam) const {
  return keyboard_.itemAt(GET_X_LPARAM(lParam) / scale_, GET_Y_LPARAM(lParam) / scale_);
}

void KeyboardWindow::press(LPARAM lParam) {
  const DesktopKeyboard::Click click = keyboard_.click(GET_X_LPARAM(lParam) / scale_, GET_Y_LPARAM(lParam) / scale_);
  switch (click.kind) {
    case Hit::kNone: return;
    case Hit::kDrag: {
      RECT frame{};
      POINT pointer{};
      GetWindowRect(hwnd_, &frame);
      GetCursorPos(&pointer);
      dragOffset_ = POINT{pointer.x - frame.left, pointer.y - frame.top};
      SetCapture(hwnd_);
      return;
    }
    case Hit::kClose: return close();
    case Hit::kPin:
      SetWindowPos(hwnd_, keyboard_.pinned ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
      break;
    case Hit::kExpand:
      if (clicked) clicked({Metrics::PanelHit::kChevron, 0, 0});
      break;
    case Hit::kCandidate:
      if (clicked) clicked({Metrics::PanelHit::kCandidate, click.row, click.index});
      break;
    case Hit::kPunctuation:
    case Hit::kKey:
      if (click.tap) SendTap(*click.tap);
      break;
  }
  relayout();  // the page or Shift may have changed
}

void KeyboardWindow::drag() {
  POINT pointer{};
  if (!GetCursorPos(&pointer)) return;
  SetWindowPos(hwnd_, nullptr, pointer.x - dragOffset_->x, pointer.y - dragOffset_->y, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
}

// MARK: Drawing

KeyboardWindow::Text KeyboardWindow::text(const std::string& utf8, float size, DWRITE_FONT_WEIGHT weight, bool mono) {
  auto [format, made] = formats_.try_emplace({size, weight, mono});
  if (made) format->second = fonts_.makeFormat(mono ? kMonoFont : kTextFont, size, weight);
  Text line;
  const std::wstring wide = Widen(utf8);
  if (!format->second || FAILED(fonts_.factory()->CreateTextLayout(wide.data(), static_cast<UINT32>(wide.size()), format->second.Get(),
                                                                   10000, 1000, &line.layout))) return line;
  DWRITE_TEXT_METRICS metrics{};
  line.layout->GetMetrics(&metrics);
  line.width = metrics.widthIncludingTrailingWhitespace;
  line.height = metrics.height;
  return line;
}

ID2D1SolidColorBrush* KeyboardWindow::brush(uint32_t rgb, float alpha) {
  brush_->SetColor(Color(rgb, alpha));
  return brush_.Get();
}

void KeyboardWindow::draw(const Text& text, float x, float y, uint32_t rgb, float alpha) {
  if (text.layout) target_->DrawTextLayout({x, y}, text.layout.Get(), brush(rgb, alpha), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void KeyboardWindow::drawCentered(const Text& text, const DesktopKeyboard::Item& item, uint32_t rgb, float dy) {
  draw(text, item.x + (item.w - text.width) / 2, item.y + (item.h - text.height) / 2 + dy, rgb);
}

void KeyboardWindow::fill(float x, float y, float w, float h, float radius, uint32_t rgb, float alpha) {
  target_->FillRoundedRectangle({D2D1::RectF(x, y, x + w, y + h), radius, radius}, brush(rgb, alpha));
}

void KeyboardWindow::paint() {
  RECT client;
  GetClientRect(hwnd_, &client);
  const D2D1_SIZE_U pixels = D2D1::SizeU(client.right, client.bottom);
  if (!target_) {
    // Software, as the candidate window's is.
    const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(factory_->CreateHwndRenderTarget(properties, D2D1::HwndRenderTargetProperties(hwnd_, pixels), &target_))) return;
    if (FAILED(target_->CreateSolidColorBrush(Color(0), &brush_))) {
      target_.Reset();
      return;
    }
  } else {
    target_->Resize(pixels);
  }
  target_->SetDpi(96 * scale_, 96 * scale_);
  const KeyColors& keys = KeysOf(light_);
  const float width = Osk::kPanelWidth, height = client.bottom / scale_;
  const float candidateBottom = keyboard_.candidateTop() + Osk::kCandRowHeight;
  auto rule = [&](float y) { target_->FillRectangle(D2D1::RectF(0, y - 1, client.right / scale_, y), brush(PaletteOf(light_).line)); };

  target_->BeginDraw();
  target_->Clear(Color(keys.background));
  target_->FillRectangle(D2D1::RectF(0, candidateBottom, client.right / scale_, height), brush(keys.surface));
  drawChrome();
  rule(Osk::kChromeHeight);
  if (keyboard_.composing()) {
    drawProof();
    rule(keyboard_.candidateTop());
  } else {
    const Text hint = text("滑鼠點擊開始輸入", 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
    draw(hint, width - 12 - hint.width, keyboard_.candidateTop() + (Osk::kCandRowHeight - hint.height) / 2, PaletteOf(light_).muted);
  }
  rule(candidateBottom);
  if (float drawer = keyboard_.drawerHeight()) rule(candidateBottom + drawer);
  for (int i = 0; i < static_cast<int>(keyboard_.items.size()); i++) drawItem(keyboard_.items[i], i == keyboard_.hovered);
  if (WindowsBuild() < kWindows11Build) {  // Windows 11 draws the border itself
    const float pixel = 1 / scale_;
    target_->DrawRectangle(D2D1::RectF(pixel / 2, pixel / 2, client.right / scale_ - pixel / 2, height - pixel / 2),
                           brush(PaletteOf(light_).line), pixel);
  }
  if (target_->EndDraw() == D2DERR_RECREATE_TARGET) {
    brush_.Reset();
    target_.Reset();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
}

void KeyboardWindow::drawChrome() {
  const DesktopKeyboard::PageMeta meta = DesktopKeyboard::MetaFor(keyboard_.page);
  const DesktopKeyboard::Item badge{Hit::kNone, 12, (Osk::kChromeHeight - 18) / 2, 18, 18};
  fill(badge.x, badge.y, badge.w, badge.h, 5, gTheme.load().accent);
  drawCentered(text(meta.badge, 11, DWRITE_FONT_WEIGHT_SEMI_BOLD), badge, 0xffffff);
  const Text title = text(meta.title, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
  draw(title, badge.x + badge.w + 7, (Osk::kChromeHeight - title.height) / 2, PaletteOf(light_).muted);
}

void KeyboardWindow::drawProof() {
  const PanelContent& content = *keyboard_.content;
  const Palette& palette = PaletteOf(light_);
  const uint32_t soft = SoftAccent(light_);
  float top = Osk::kChromeHeight, x = DesktopKeyboard::kProofPadX;
  const float room = Osk::kPanelWidth - 2 * DesktopKeyboard::kProofPadX;
  if (!content.spelling.empty()) {
    const Text spelling = text(content.spelling, 12, DWRITE_FONT_WEIGHT_NORMAL);
    const float scroll = OskSpellingScroll(content.spelling, room, [this](const std::string& utf8) {
      return text(utf8, 12, DWRITE_FONT_WEIGHT_NORMAL).width;
    });
    target_->PushAxisAlignedClip(D2D1::RectF(x - 1, top, x + room + 1, top + Osk::kSpellingHeight), D2D1_ANTIALIAS_MODE_ALIASED);
    draw(spelling, x - scroll, top + (Osk::kSpellingHeight - spelling.height) / 2 + 2, palette.muted);
    target_->PopAxisAlignedClip();
    top += Osk::kSpellingHeight;
  }
  const Text hint = text(OskProofHint(content), 11, DWRITE_FONT_WEIGHT_NORMAL);
  draw(hint, x + room - hint.width, top + (Osk::kProofHeight - hint.height) / 2, palette.muted);
  const float rowRoom = room - hint.width - 12;
  target_->PushAxisAlignedClip(D2D1::RectF(x - 1, top, x + rowRoom + 1, top + Osk::kProofHeight), D2D1_ANTIALIAS_MODE_ALIASED);
  const std::vector<OskProofPart> parts = OskProof(content);
  x -= OskProofScroll(parts, rowRoom, [this](const OskProofPart& part) {
    if (part.kind == OskProofPart::Kind::kCursor) return 0.f;
    if (part.kind == OskProofPart::Kind::kReading) return text(part.text, 12, DWRITE_FONT_WEIGHT_MEDIUM).width + 20;
    return text(part.text, 13.5f, DWRITE_FONT_WEIGHT_NORMAL).width;
  });
  for (const OskProofPart& part : parts) {
    if (part.kind == OskProofPart::Kind::kCursor) {
      const float y = top + (Osk::kProofHeight - 16) / 2;
      target_->FillRectangle(D2D1::RectF(x - 0.75f, y, x + 0.75f, y + 16), brush(soft));
      continue;
    }
    if (part.kind == OskProofPart::Kind::kReading) {
      const Text reading = text(part.text, 12, DWRITE_FONT_WEIGHT_MEDIUM);
      if (&part != &parts.front()) x += 8;
      const DesktopKeyboard::Item pill{Hit::kNone, x, top + (Osk::kProofHeight - (reading.height + 4)) / 2, reading.width + 12, reading.height + 4};
      fill(pill.x, pill.y, pill.w, pill.h, 4, KeysOf(light_).surface);
      drawCentered(reading, pill, soft);
      x += pill.w + 8;
      continue;
    }
    const Text segment = text(part.text, 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
    const float y = top + (Osk::kProofHeight - segment.height) / 2;
    draw(segment, x, y, part.active ? soft : palette.text);
    if (part.active || part.doubtful) {
      const float line = y + segment.height + 2;
      target_->FillRectangle(D2D1::RectF(x + 1, line, x + 1 + std::max(segment.width - 2, 2.f), line + 2), brush(soft, part.active ? 1 : 0.7f));
    }
    x += segment.width;
  }
  target_->PopAxisAlignedClip();
}

void KeyboardWindow::drawButton(const DesktopKeyboard::Item& item, bool hovered) {
  if (hovered) fill(item.x, item.y, item.w, item.h, 5, KeysOf(light_).keyHover);
  const bool pinned = item.kind == Hit::kPin && keyboard_.pinned;
  const char* label = item.kind == Hit::kClose ? "✕" : pinned ? "釘選" : "浮動";
  const uint32_t color = hovered ? PaletteOf(light_).text : pinned ? SoftAccent(light_) : PaletteOf(light_).muted;
  drawCentered(text(label, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM), item, color);
}

void KeyboardWindow::drawChevron(const DesktopKeyboard::Item& item, bool hovered) {
  if (hovered) fill(item.x, item.y, item.w, item.h, 7, KeysOf(light_).keyHover);
  const float x = item.x + item.w / 2, y = item.y + item.h / 2, turn = keyboard_.content->expanded ? -2.f : 2.f;
  ID2D1SolidColorBrush* color = brush(hovered ? PaletteOf(light_).text : PaletteOf(light_).muted);
  target_->DrawLine({x - 4, y - turn}, {x, y + turn}, color, 1.6f, roundCaps_.Get());
  target_->DrawLine({x, y + turn}, {x + 4, y - turn}, color, 1.6f, roundCaps_.Get());
}

void KeyboardWindow::drawCandidate(const DesktopKeyboard::Item& item, bool hovered) {
  const PanelContent& content = *keyboard_.content;
  const KeyColors& keys = KeysOf(light_);
  const bool selected = (item.row == content.selectedRow && item.index == content.selection) ||
                        (content.selectedRow < 0 && item.row == 0 && item.index == content.selection);
  const bool inDrawer = item.y >= keyboard_.candidateTop() + Osk::kCandRowHeight - 1;
  if (selected || hovered || inDrawer) {
    const uint32_t color = selected ? (content.excluding ? kDanger : gTheme.load().accent) : hovered ? keys.keyHover : keys.key;
    fill(item.x, item.y, item.w, item.h, DesktopKeyboard::kCandidateRadius, color);
  }
  const uint32_t color = selected ? 0xffffff : PaletteOf(light_).text;
  if (inDrawer) return drawCentered(text(item.text, 17, DWRITE_FONT_WEIGHT_NORMAL), item, color);
  const Text number = text(std::to_string(item.index + 1), DesktopKeyboard::kCandidateNumberSize, DWRITE_FONT_WEIGHT_MEDIUM, true);
  const Text word = text(item.text, DesktopKeyboard::kCandidateSize, DWRITE_FONT_WEIGHT_NORMAL);
  const float x = item.x + DesktopKeyboard::kCandidatePadX, middle = item.y + item.h / 2;
  draw(number, x, middle - number.height / 2 + 1.5f, selected ? 0xffffff : PaletteOf(light_).muted, selected ? 0.74f : 1);
  draw(word, x + number.width + 5, middle - word.height / 2, color);
}

void KeyboardWindow::drawKey(const DesktopKeyboard::Item& item, bool hovered) {
  const OskKey& key = item.key;
  const KeyColors& keys = KeysOf(light_);
  const bool primary = key.action == OskKeyAction::kReturn && keyboard_.composing();
  const uint32_t accent = gTheme.load().accent;
  fill(item.x, item.y + 1.5f, item.w, item.h, Osk::kKeyRadius, 0x000000, keys.lipAlpha);
  uint32_t face = keys.key;
  if (primary) face = hovered ? Mix(accent, 0xffffff, 0.10) : accent;
  else if (hovered) face = key.isFunction ? keys.keyFunctionHover : keys.keyHover;
  else if (key.isTone) face = keys.keyTone;
  else if (key.isFunction) face = keys.keyFunction;
  fill(item.x, item.y, item.w, item.h, Osk::kKeyRadius, face);
  target_->DrawRoundedRectangle({D2D1::RectF(item.x + 0.5f, item.y + 0.5f, item.x + item.w - 0.5f, item.y + item.h - 0.5f),
                                 Osk::kKeyRadius - 0.5f, Osk::kKeyRadius - 0.5f},
                                brush(keys.edge, keys.edgeAlpha), 1);
  float size = 17, dy = 0;
  DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_MEDIUM;
  uint32_t color = PaletteOf(light_).text;
  if (primary) {
    size = 13.5f;
    weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
    color = 0xffffff;
  } else if (key.isTone) {
    size = 21;
    dy = 3;
  } else if (key.action == OskKeyAction::kSpace) {
    size = 13;
    weight = DWRITE_FONT_WEIGHT_NORMAL;
    color = PaletteOf(light_).muted;
  } else if (key.input == "，" || key.input == ",") {
    size = 18;
  } else if (key.isFunction) {
    size = 13;
  }
  drawCentered(text(key.label, size, weight), item, color, dy);
  if (!key.subLabel.empty()) {
    const Text sub = text(key.subLabel, 9.5f, DWRITE_FONT_WEIGHT_MEDIUM, true);
    draw(sub, item.x + item.w - sub.width - 5, item.y + item.h - sub.height - 2, keys.subLabel);
  }
}

void KeyboardWindow::drawItem(const DesktopKeyboard::Item& item, bool hovered) {
  switch (item.kind) {
    case Hit::kPin:
    case Hit::kClose: return drawButton(item, hovered);
    case Hit::kExpand: return drawChevron(item, hovered);
    case Hit::kCandidate: return drawCandidate(item, hovered);
    case Hit::kPunctuation:
      if (hovered) fill(item.x, item.y, item.w, item.h, 7, KeysOf(light_).keyHover);
      return drawCentered(text(item.text, 16, DWRITE_FONT_WEIGHT_NORMAL), item, PaletteOf(light_).text);
    case Hit::kKey: return drawKey(item, hovered);
    case Hit::kDrag:
    case Hit::kNone: return;
  }
}

}  // namespace ProjectKey
