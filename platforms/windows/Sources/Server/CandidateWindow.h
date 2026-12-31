// The Direction A candidate window and the 中／英 badge, ported from the macOS
// PKCandidatePanel and PKModeIndicator (platforms/macos/Sources/CandidatePanel.mm).
// The server draws them on its window thread (Panels.cpp), topmost and never taking focus, so
// a new version shows in every app at once instead of waiting for each to load a new DLL.
// `owner` is the app's window, for its DPI only: a window of another process is never made the owner.
#pragma once

#include <d2d1.h>
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <functional>
#include <optional>
#include <string>

#include "Common/Layout.h"
#include "Common/Win.h"
#include "common/Client.h"
#include "common/Settings.h"

namespace ProjectKey {

extern HINSTANCE gInstance;
// 主題色 (Setting::kThemeColor), as the server's settings have it now.
extern std::atomic<Metrics::Colors::Theme> gTheme;

class ModeBadge;

// Tells screen readers the selected candidate of what `hwnd` shows, when it is not what they last heard (`announced`).
void AnnounceSelection(HWND hwnd, const PanelContent& content, std::wstring& announced);

class CandidateWindow {
 public:
  explicit CandidateWindow(ModeBadge& badge) : badge_(badge) {}
  ~CandidateWindow();
  // Reserve extra pixels for the proof window when choosing a side: `extra` in height, and in
  // vertical writing `extraWidth`, the width it needs beside the line.
  void show(const PanelContent& content, const TextAnchor& anchor, HWND owner, int appearance, int extra = 0,
            float userScale = 1.f, float proofScale = 1.f, int extraWidth = 0);
  // The Tab hint's own window: next to `panel`, on the side away from the text.
  void showBeside(const PanelContent& content, const CandidateWindow& panel, HWND owner, int appearance);
  // Place the proof beyond the candidates.
  void showProof(const PanelContent& proof, CandidateWindow& column, const PanelContent& rows, const TextAnchor& anchor, HWND owner,
                 int appearance, float proofScale = 1.f);
  // Moves a visible proof window to stay aligned with `column` while the user drags it.
  void followPanel(const CandidateWindow& column);
  void hide(int durationMs = Metrics::kWindowFadeMs);
  // Destroys the window; the next show makes a new one. On the thread that showed it.
  void close();
  bool visible() const { return hwnd_ && IsWindowVisible(hwnd_) && !cloaked_ && !hiding_; }
  RECT frame() const;
  const std::optional<PanelContent>& content() const { return content_; }
  // A left click on a candidate or the chevron; unset, clicks go to the app.
  void cancelPress() { pressed_ = {}; }
  std::function<void(const Metrics::PanelHit&)> clicked;
  // The wheel over it: that many rows on, back when negative. Only while it takes clicks.
  std::function<void(int rows)> scrolled;
  // Invoked while the user drags the symbol keyboard so sibling windows (e.g. proof) can follow.
  std::function<void()> dragged;

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  struct CachedLine {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    float width = 0, height = 0, baseline = 0;
  };
  Metrics::PanelHit hitAt(POINT client) const;
  bool isDragHandleAt(POINT client) const;
  void hoverAt(POINT client);  // the candidate under the pointer, drawn on a faint highlight
  bool ensureWindow();
  bool useAppearance(int appearance);    // Setting::kAppearance, as the system's mode is now; true when changed
  void applyAppearance(int material, bool light);
  void resetTarget();
  ID2D1SolidColorBrush* solidBrush(D2D1_COLOR_F color);
  void updateHoverFromCursor();
  void prepareToAppear();               // before the first paint of a showing
  void appear();                         // after it
  void finishHide();                     // once it has faded out
  float fadeAlpha() const;
  void applyFade();                      // sets the window's opacity to fadeAlpha
  void paint();
  void tick();
  struct Placement {
    RECT frame;
    bool proofBelow;   // as proofBelow_
    bool pagedColumn;  // 直式 with a page label under its column
    Metrics::LineSide side;  // as side_
  };
  Placement placeAt(const PanelContent& content, const TextAnchor& anchor, D2D1_SIZE_F size, int extra, float dpiScale,
                    float proofScale, int extraWidth) const;
  // The proof window's left edge: beside the line as `column` is, else from the caret.
  static LONG proofLeft(const CandidateWindow& column, const TextAnchor& anchor, int width, float dpiScale);
  void moveTo(const RECT& frame, int extra);
  // Lays out what differs from the last content_: labels, page label, words and cells.
  void measure(bool wordsChanged, bool cellsChanged);
  D2D1_SIZE_F fittingSize() const;
  float proofHeight() const;
  float rowHeight() const;
  float cellsRight() const;
  float tailWidth() const;
  float rowTop() const;
  D2D1_RECT_F selectionRect() const;  // relative to the rows
  D2D1_RECT_F shownSelectionRect() const;
  float shownRowTop() const;  // where the rows start, as drawn now
  bool proofMoves() const;
  void drawProofRow(ID2D1RenderTarget* target, const PanelContent& content, bool below, float alpha, float width, float height);
  void drawProof(ID2D1RenderTarget* target, const PanelContent& content, float top);
  void drawCandidates(ID2D1RenderTarget* target, float top, float width);
  void drawTabs(ID2D1RenderTarget* target, float top, float width);
  void drawSymbolKeyboard(ID2D1RenderTarget* target, float width, float height);
  float keyWidth(const PanelContent& content) const;

  ModeBadge& badge_;
  HWND hwnd_ = nullptr;
  Layout::Fonts fonts_;
  Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
  Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
  Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundCaps_;
  D2D1_SIZE_U targetSize_{0, 0};
  std::optional<PanelContent> content_;
  D2D1_SIZE_F cachedFitSize_{0, 0};
  int lastExtra_ = 0;
  uint32_t lastAccent_ = 0;
  float labelWidth_ = 0;
  std::string cachedLabels_;
  std::vector<CachedLine> labelLines_;
  std::vector<std::vector<CachedLine>> wordLines_;
  std::string cachedPageLabel_;
  CachedLine pageLine_;
  float reservedPageWidth_ = 0;
  bool proofBelow_ = false;  // window above the text: proof row last, next to the text
  Metrics::LineSide side_ = Metrics::LineSide::kNone;  // which side of a vertical line
  RECT placed_{};            // where the last show put the window, before any resize animation ends
  int material_ = 0;    // the system material that shows through: 1 Acrylic, 2 Mica, 3 Mica Alt, or 0 none
  bool light_ = false;  // drawn in Colors::Light
  bool material() const { return material_ != 0; }
  float scale_ = 1;
  float dpiScale_ = 1;
  float lastProofScale_ = 1;
  // The selection highlight slides from one rect to the other, relative to the rows.
  D2D1_RECT_F pillFrom_{}, pillTo_{};
  // resizing_: the window changes size at the new caret position while
  // progress_ runs from 0 to 1: the rows move from oldRowTop_ and a proof row that comes, goes
  // or changes sides fades from its place in oldContent_ to its new one.
  Metrics::PanelResize<LONG> resize_{};
  ULONGLONG slideStart_ = 0, resizeStart_ = 0;
  bool sliding_ = false, resizing_ = false;
  std::optional<PanelContent> oldContent_;
  bool oldProofBelow_ = false;
  float oldRowTop_ = 0, progress_ = 1;
  bool cloaked_ = false;   // mapped but out of sight, between showings
  bool settling_ = false;  // its material was just set, and is not up yet
  bool fading_ = false, hiding_ = false;  // hiding_: fading out, already gone to the text service
  float fadeFrom_ = 0, fadeTo_ = 1;
  ULONGLONG fadeStart_ = 0;
  int fadeDurationMs_ = Metrics::kWindowFadeMs;
  Metrics::PanelHit pressed_;  // what the left button went down on
  Metrics::PanelHit hover_;
  int wheelRest_ = 0;  // what the wheel turned short of a notch (WHEEL_DELTA), as a precise touchpad sends it
  std::vector<std::vector<Metrics::CellBox>> cells_;  // where content_'s candidates sit, for drawing and hitAt
  std::optional<SymbolKeyboardLayout> symbolLayout_;  // layout for PanelContent::symbolKeyboard
  bool draggingSymbol_ = false;
  bool hoverDrag_ = false;
  POINT dragOffset_{0, 0};
  std::optional<POINT> symbolDraggedPos_;  // screen origin kept while the symbol keyboard stays open
  std::wstring announced_;  // what screen readers last heard of the selection; empty while typing or hidden
};

class ModeBadge {
 public:
  ~ModeBadge();
  // appearance is the candidate window's (Setting::kAppearance), so the two match.
  void show(const std::wstring& label, const TextAnchor& anchor, HWND owner, const RECT* avoid, int appearance);
  // Dictation (DictationView) in its place: the bars (none while transcribing), then the label. It
  // stays, changing with each call, until hideDictation fades it out.
  void showDictation(const std::vector<float>& bars, const std::wstring& label, const TextAnchor& anchor, HWND owner, const RECT* avoid,
                     int appearance);
  void hideDictation();
  bool dictating() const { return dictating_ && !leaving_ && visible(); }
  // Moves a showing badge out of `rect`, the candidate window's frame.
  void avoid(const RECT& rect);
  // Moves a showing badge to a new anchor without restarting its fade.
  void follow(const TextAnchor& anchor, const RECT* avoid);
  void hide();
  void close();  // as the candidate window's
  bool visible() const { return hwnd_ && IsWindowVisible(hwnd_) && !cloaked_; }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  bool ensureWindow(int material, bool light);
  void open(const TextAnchor& anchor, HWND owner, const RECT* avoid, int appearance);
  float contentWidth() const;
  void drawContent(ID2D1RenderTarget* target, float width, ID2D1Brush* text) const;
  void drawMode(ID2D1RenderTarget* target, float width, wchar_t glyph, float fill, ID2D1Geometry* clip) const;
  // Dictation transcribing (no bars), its label breathing (BreathAlpha) unless windows do not animate.
  bool breathes() const;
  void place(const TextAnchor& anchor, const RECT* avoid);
  void render();
  void present(BYTE alpha);
  void paint();
  void tick();

  // A layered window that fades, material and all.
  HWND hwnd_ = nullptr;
  int material_ = 0;  // as the candidate window's
  bool light_ = false;
  bool cloaked_ = false;   // with a material: mapped but out of sight, between showings
  bool settling_ = false;  // its material was just set, and is not up yet
  Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
  D2D1_SIZE_U targetSize_{0, 0};
  Layout::Fonts fonts_;
  Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
  HDC dc_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ oldBitmap_ = nullptr;
  POINT position_{};
  Metrics::LineSide side_ = Metrics::LineSide::kNone;  // as the candidate window's
  float scale_ = 1;
  SIZE size_{};
  std::wstring label_;
  std::vector<float> bars_;
  bool dictating_ = false;  // showing dictation, which stays until hideDictation
  bool leaving_ = false;    // dictation fading out
  ULONGLONG breathStart_ = 0;  // when it began transcribing
  ULONGLONG start_ = 0;
};

}  // namespace ProjectKey
