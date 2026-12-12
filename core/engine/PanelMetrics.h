// The candidate window's and 中／英 badge's metrics, colors and motion, the
// same on macOS, Windows and Linux (docs/design/candidate-window, round 03).
// Lengths are device-independent pixels. Each platform keeps its own fonts,
// font sizes and corner radii, which follow the system's look.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ProjectKey::Metrics {

constexpr float kGapToText = 8, kAnchorInset = 16;
// Proof row: the 20px line centered with 9px above and below; its marks (2px,
// 3px under the line, inset 1px per side) sit in the bottom pad. Proof text
// starts 19px in; candidate text, kRowLeft + kCellSide, 17px.
constexpr float kProofPad = 9, kProofLeft = 19, kProofRight = 19, kProofLine = 20;
constexpr float kMarkGap = 3, kMarkHeight = 2, kMarkInset = 1;
// Keycap after the proof text: 20px tall, 6px side padding, 10px from the text.
constexpr float kKeyGap = 10, kKeyHeight = 20, kKeyPadding = 6, kKeyRadius = 5, kKeyLip = 1.5;
// Candidate row: padding 6 on the left, top and bottom; cells padding 5 11 6, 25px line, 5px label gap, 2px apart.
constexpr float kRowTop = 6, kRowBottom = 6, kRowLeft = 6;
constexpr float kCellTop = 5, kCellBottom = 6, kCellSide = 11, kCellLine = 25, kLabelGap = 5, kCellGap = 2;
constexpr float kPageLeft = 6;  // after the grid's last column
// A chevron at the first row's end: down while folded with more rows (instead of the page
// label), up after the page label while unfolded. 10 x 5, 1.5px strokes, 8px after the label,
// centered in the row and as far from the window's right edge as from the row's top and bottom.
constexpr float kChevronWidth = 10, kChevronHeight = 5, kChevronLine = 1.5f, kChevronGap = 8;
constexpr float kChevronMiddle = kRowTop + (kCellTop + kCellLine + kCellBottom) / 2;  // below the row's top
constexpr float kChevronInset = kChevronMiddle - kChevronHeight / 2;
// The row shown while typing (selectedRow -1) looks as when choosing from it: digits, and the
// guess (selection) highlighted.
// The Tab hint's own window (Environment::hintWindow), this far from the candidate
// window, on the side away from the text.
constexpr float kHintGap = 6;
// 直式 (PanelContent::vertical): the proof row in a window of its own next to the text, the column this far beyond it.
constexpr float kProofWindowGap = 6;
// 中／英 badge.
constexpr float kBadgeSide = 30, kBadgePadding = 11;
// Dictation in the badge (DictationView): while recording, kVoiceBars rounded bars in the text
// color, centered on the badge's middle and kBarMin to kBarMax tall as the voice is loud; its
// label kBarLabelGap after them.
constexpr int kVoiceBars = 5;
constexpr float kBarWidth = 3, kBarGap = 3, kBarMin = 3, kBarMax = 16, kBarLabelGap = 8;
constexpr float kBarsWidth = kVoiceBars * kBarWidth + (kVoiceBars - 1) * kBarGap;
// The badge's content as wide as it is: bars (when there are), then the label labelWidth wide.
inline float DictationWidth(bool bars, float labelWidth) {
  return (bars ? kBarsWidth : 0) + (bars && labelWidth > 0 ? kBarLabelGap : 0) + labelWidth;
}
// While transcribing, the label breathes: its alpha eases from 1 to kBreathLow and back every
// kBreathMs, elapsedMs after transcribing began. Held at 1 where the system asks for less motion.
constexpr int kBreathMs = 1600;
constexpr float kBreathLow = 0.35f;
inline float BreathAlpha(float elapsedMs) {
  return kBreathLow + (1 - kBreathLow) * (0.5f + 0.5f * std::cos(6.2831853f * elapsedMs / kBreathMs));
}
// Motion: the selection slides, the grid grows and folds; the badge fades, and so do the
// candidate and hint windows as they open and close.
constexpr int kSlideMs = 120, kResizeMs = 160, kBadgeFadeInMs = 120, kBadgeHoldMs = 800, kBadgeFadeOutMs = 250;
constexpr int kWindowFadeMs = 120;

// Right edge of the grid's last column, without a trailing inter-cell gap.
constexpr float GridRight(float columnWidth, int gridColumns) {
  return gridColumns > 0 ? kRowLeft + gridColumns * columnWidth + (gridColumns - 1) * kCellGap : kRowLeft;
}

// Where a row's cells sit. Unfolded they take their grid columns (a span of columnWidth), so the
// rows below line up; folded, the one row shown packs each cell at its own natural width, with no
// slack inside a cell for the grid's sake.
struct CellBox {
  float left, width;
  float top = 0;  // below its row's top: 0 but in a column (ColumnCells)
};
inline std::vector<CellBox> RowCells(const std::vector<int>& spans, const std::vector<float>& naturalWidths, float columnWidth, bool onGrid) {
  std::vector<CellBox> cells;
  float left = kRowLeft;
  for (size_t i = 0; i < spans.size(); i++) {
    float width = onGrid ? spans[i] * columnWidth + (spans[i] - 1) * kCellGap : naturalWidths[i];
    cells.push_back({left, width});
    left += width + kCellGap;
  }
  return cells;
}

// 直式 (PanelContent::vertical): the row's cells one under another, all as wide as the widest and
// at least minWidth, the page line's (PageLineWidth), so the column fills the window.
inline std::vector<CellBox> ColumnCells(const std::vector<float>& naturalWidths, float minWidth = 0) {
  float width = std::max(minWidth, naturalWidths.empty() ? 0 : *std::max_element(naturalWidths.begin(), naturalWidths.end()));
  std::vector<CellBox> cells;
  for (size_t i = 0; i < naturalWidths.size(); i++) cells.push_back({kRowLeft, width, i * (kCellTop + kCellLine + kCellBottom + kCellGap)});
  return cells;
}

// 直式's page label, with no grid to unfold and no chevron: on a line of its own under the column,
// its right edge as far in as the cells' text (kCellSide).
constexpr float kPageLine = 18;
inline float PageLineWidth(float labelWidth) {
  return kCellSide + labelWidth + kCellSide;
}

// Height of the rows shown: each row's line, or a column's lines, apart by kCellGap, and the padding;
// with pageLine, 直式's page line after them (its top is RowsHeight(rows) - kRowBottom).
inline float RowsHeight(const std::vector<std::vector<CellBox>>& rows, bool pageLine = false) {
  if (rows.empty()) return 0;
  float cell = kCellTop + kCellLine + kCellBottom, last = rows.back().empty() ? 0 : rows.back().back().top;
  return kRowTop + (rows.size() - 1) * (cell + kCellGap) + last + cell + (pageLine ? kPageLine : 0) + kRowBottom;
}

// Right edge of the cells: unfolded with a page label, the whole grid, as wide as its rows below
// need; otherwise the widest row shown, without a trailing inter-cell gap.
inline float CellsRight(const std::vector<std::vector<CellBox>>& rows, bool paged, bool expanded, float columnWidth, int gridColumns) {
  if (paged && expanded) return GridRight(columnWidth, gridColumns);
  float right = kRowLeft;
  for (const std::vector<CellBox>& row : rows) {
    if (!row.empty()) right = std::max(right, row.back().left + row.back().width);
  }
  return right;
}

// Which side of the text the candidate window sits on; true is above the text -- what the views
// call proofBelow, the proof row last, next to the text. spaceBelow and spaceAbove are the
// distances from the window's near edge (the text's edge, the gaps and any proof window beyond
// it counted) to the visible frame's edge on each side, in the direction away from the text.
// While the window stays on screen its side is latched: it crosses the text only when its own
// side no longer fits the current height and the other side does. Height changes at the screen's
// edge (a page of candidates more or fewer, the proof row coming and going) therefore move the
// window at most once across the text instead of swinging it back and forth at every keystroke,
// and the candidates already being read keep their place. A new window goes below unless below
// has no room; when neither side fits, a showing window stays where it is and a new one takes
// the side with more room.
inline bool PanelAboveText(float height, float spaceBelow, float spaceAbove, bool wasVisible, bool wasAbove) {
  bool fitsBelow = height <= spaceBelow;
  bool fitsAbove = height <= spaceAbove;
  if (wasVisible) {
    if (wasAbove ? fitsAbove : fitsBelow) return wasAbove;
    if (fitsAbove != fitsBelow) return fitsAbove;
    return wasAbove;
  }
  if (fitsBelow) return false;
  return fitsAbove || spaceAbove > spaceBelow;
}

// Widest page label for the current total page count (e.g. "1/26" -> "99/99", "1/6" -> "9/9"),
// so the tail does not change as the page does within one list.
inline std::string ReservedPageLabel(std::string_view pageLabel) {
  size_t slash = pageLabel.find('/');
  size_t digits = slash == std::string_view::npos ? 0 : pageLabel.size() - slash - 1;
  if (digits == 0) digits = 1;
  std::string widest(digits, '9');
  return widest + "/" + widest;
}

// What a click on the candidate rows lands on.
struct PanelHit {
  enum Kind { kNone, kCandidate, kChevron } kind = kNone;
  int row = 0, index = 0;  // kCandidate: in PanelContent::rows
};

// rows: where each shown candidate sits. x is from the window's left, y from the top of the rows.
// The chevron's target is all of the first row from chevronLeft (CellsRight), page label included.
inline PanelHit HitCandidates(const std::vector<std::vector<CellBox>>& rows, bool hasChevron, float chevronLeft, float x, float y) {
  float cell = kCellTop + kCellLine + kCellBottom;
  for (int r = 0; r < static_cast<int>(rows.size()); r++) {
    float top = kRowTop + r * (cell + kCellGap);
    if (r == 0 && hasChevron && x >= chevronLeft && y >= top && y < top + cell) return {PanelHit::kChevron, 0, 0};
    for (int i = 0; i < static_cast<int>(rows[r].size()); i++) {
      const CellBox& box = rows[r][i];
      if (y >= top + box.top && y < top + box.top + cell && x >= box.left && x < box.left + box.width) return {PanelHit::kCandidate, r, i};
    }
  }
  return {};
}

// sRGB colors, 0xRRGGBB, from the prototype's dark theme. In their own
// namespace so macOS can name its NSColors after them.
namespace Colors {
constexpr uint32_t kBackground = 0x23282c, kLine = 0x343b40, kText = 0xe8ecee, kMuted = 0x8e9aa3;
constexpr uint32_t kAccent = 0x14806f, kAccentSoft = 0x3fb9a3;
// The selection while the Delete that excludes a word waits for a second press.
constexpr uint32_t kDanger = 0xb3382c;
constexpr float kDoubtMarkAlpha = 0.7f;
// While typing, the guess sits on a highlight of kText at this alpha, not the accent of a choice.
constexpr float kGuessAlpha = 0.12f;
// A candidate under the pointer, not selected, sits on kText at this alpha.
constexpr float kHoverAlpha = 0.07f;
// The light theme (macOS 淺色): the same accent and danger; the soft accent darker, to read on white.
namespace Light {
constexpr uint32_t kBackground = 0xf7f8f9, kLine = 0xdde2e6, kText = 0x1d2226, kMuted = 0x66717a, kAccentSoft = 0x14806f;
}  // namespace Light

// Setting::kThemeColor: 主題色. The presets, kTeal (the colors above) first, then the system's
// accent color and Setting::kCustomThemeColor.
enum ThemeColor { kTeal, kBlue, kPurple, kPink, kOrange, kGreen, kGraphite, kSystemTheme, kCustomTheme };
// Setting::kBadgeColor: 切換提示色, the mode badge's color. ThemeColor's choices (kCustomTheme for
// Setting::kCustomBadgeColor), then the theme's own and the text color (白).
enum BadgeColor { kFollowTheme = kCustomTheme + 1, kMonochrome };
constexpr uint32_t kNoColor = 0xffffffff;  // a system without an accent color

// The accent under white text, and the soft accent of the dark and light windows.
struct Theme {
  uint32_t accent, accentSoft, lightAccentSoft;
  bool operator==(const Theme&) const = default;
};

inline double ContrastRatio(uint32_t a, uint32_t b) {
  auto luminance = [](uint32_t color) {
    double sum = 0;
    for (auto [shift, weight] : {std::pair{16, 0.2126}, {8, 0.7152}, {0, 0.0722}}) {
      double c = ((color >> shift) & 0xff) / 255.0;
      sum += weight * (c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
    }
    return sum;
  };
  double x = luminance(a), y = luminance(b);
  return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

inline uint32_t Mix(uint32_t color, uint32_t to, double t) {
  uint32_t mixed = 0;
  for (int shift : {16, 8, 0}) {
    double c = (color >> shift) & 0xff, d = (to >> shift) & 0xff;
    mixed |= static_cast<uint32_t>(std::lround(c + (d - c) * t)) << shift;
  }
  return mixed;
}

// The theme of a choice; the system's or the user's own color, darkened until the light window's
// text contrast (4.5:1) is met, which white on it then exceeds, and lightened for the dark window.
inline Theme ThemeOf(int choice, uint32_t system = kNoColor, uint32_t custom = kNoColor) {
  static constexpr Theme kPresets[] = {
      {kAccent, kAccentSoft, Light::kAccentSoft},
      {0x1f6fd1, 0x5ea8f7, 0x1f6fd1},
      {0x7a4fc9, 0xad90f2, 0x7a4fc9},
      {0xb8336f, 0xf27fae, 0xb8336f},  // no red: kDanger marks the word Delete is about to exclude
      {0xb35509, 0xf39c4c, 0xb35509},
      {0x2e7d32, 0x6cc070, 0x2e7d32},
      {0x5b6670, 0xa7b1b9, 0x5b6670},
  };
  uint32_t own = choice == kSystemTheme ? system : choice == kCustomTheme ? custom : kNoColor;
  if (own == kNoColor) return kPresets[choice >= 0 && choice < kSystemTheme ? choice : kTeal];
  own &= 0xffffff;
  uint32_t accent = own;
  for (double t = 0.02; ContrastRatio(accent, Light::kBackground) < 4.5 && t <= 1; t += 0.02) accent = Mix(own, 0, t);
  double t = 0.3;
  while (t < 1 && ContrastRatio(Mix(accent, 0xffffff, t), kBackground) < 4.5) t += 0.02;
  return {accent, Mix(accent, 0xffffff, t), accent};
}
}  // namespace Colors

}  // namespace ProjectKey::Metrics
