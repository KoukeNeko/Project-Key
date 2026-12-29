// The on-screen keyboard (螢幕鍵盤): DesktopKeyboard's layout drawn as the macOS and Linux panels are. It never
// takes the focus, so what it types goes to the app being typed in. On the windows' thread (Panels.cpp), except
// SentDirectText and TakeSentReturn.
#pragma once

#include <d2d1.h>
#include <windows.h>
#include <wrl/client.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>

#include "Common/Layout.h"
#include "DesktopKeyboard.h"

namespace ProjectKey {

class KeyboardWindow {
 public:
  ~KeyboardWindow() {
    if (hwnd_) DestroyWindow(hwnd_);
  }
  void open(int keyboardLayout, int appearance);
  void close();
  bool visible() const { return hwnd_ != nullptr; }
  // The settings as they are now; redraws the open keyboard.
  void update(int keyboardLayout, int appearance);
  // What the candidate window would show, or nothing while not composing.
  void setContent(std::optional<PanelContent> content);
  const std::optional<PanelContent>& content() const { return keyboard_.content; }
  // A candidate, or the chevron that unfolds the rest.
  std::function<void(const Metrics::PanelHit&)> clicked;
  // Closed, by its button too, with this content in it.
  std::function<void(const PanelContent&)> closed;

  // Whether a VK_PACKET now arriving is text the keyboard typed itself (punctuation, 英文), which goes to the
  // app as it is once what is being composed is sent. Another program's is left to the engine. From any thread.
  static bool SentDirectText();
  // Whether a Return now arriving is the keyboard's own (KeyEvent::sendsSentence). True once for each. From any thread.
  static bool TakeSentReturn();

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  int itemAt(LPARAM lParam) const;
  void press(LPARAM lParam);
  void drag();
  void relayout();
  void useAppearance(int appearance);
  void paint();
  void drawChrome();
  void drawProof();
  void drawButton(const DesktopKeyboard::Item& item, bool hovered);
  void drawChevron(const DesktopKeyboard::Item& item, bool hovered);
  void drawCandidate(const DesktopKeyboard::Item& item, bool hovered);
  void drawKey(const DesktopKeyboard::Item& item, bool hovered);
  void drawItem(const DesktopKeyboard::Item& item, bool hovered);

  struct Text {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    float width = 0, height = 0;
  };
  Text text(const std::string& utf8, float size, DWRITE_FONT_WEIGHT weight, bool mono = false);
  ID2D1SolidColorBrush* brush(uint32_t rgb, float alpha = 1);
  void draw(const Text& text, float x, float y, uint32_t rgb, float alpha = 1);
  void drawCentered(const Text& text, const DesktopKeyboard::Item& item, uint32_t rgb, float dy = 0);
  void fill(float x, float y, float w, float h, float radius, uint32_t rgb, float alpha = 1);

  HWND hwnd_ = nullptr;
  DesktopKeyboard keyboard_;
  Layout::Fonts fonts_;
  std::map<std::tuple<float, int, bool>, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formats_;
  Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
  Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundCaps_;
  int appearance_ = 0;
  bool light_ = false;
  float scale_ = 1;
  std::wstring announced_;  // as CandidateWindow's
  std::optional<POINT> dragOffset_;  // the pointer from the window's corner, while the bar is dragged
};

}  // namespace ProjectKey
