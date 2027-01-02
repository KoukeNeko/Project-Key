#import "SettingsWindow.h"
#import "OnScreenKeyboardPanel.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "common/PanelMetrics.h"

namespace {

using namespace ProjectKey;
using namespace ProjectKey::OskMetrics;
namespace Colors = ProjectKey::Metrics::Colors;

constexpr CGFloat kBottomMargin = 48.0;
constexpr CGFloat kExpandedRowHeight = 36.0;
constexpr CGFloat kExpandedGridGap = 5.0;
constexpr CGFloat kExpandedPad = 8.0;
constexpr int kExpandedColumns = 6;
constexpr int kMaxInlineCandidates = 6;
constexpr CGFloat kChromeBtnHeight = 22.0;
constexpr CGFloat kChromeBtnGap = 4.0;
constexpr CGFloat kExpandButtonWidth = 32.0;
constexpr CGFloat kCandCellPadX = 10.0;
constexpr CGFloat kCandCellGap = 3.0;
constexpr CGFloat kCandCellRadius = 8.0;
constexpr CGFloat kProofPadX = 14.0;
constexpr CGFloat kIdlePuncWidth = 34.0;
constexpr CGFloat kIdlePuncHeight = 32.0;
constexpr CGFloat kIdlePuncGap = 4.0;

NSColor *HexColor(uint32_t rgb, CGFloat alpha = 1.0) {
  return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xff) / 255.0
                             green:((rgb >> 8) & 0xff) / 255.0
                              blue:(rgb & 0xff) / 255.0
                             alpha:alpha];
}

BOOL UsesLightAppearance() {
  NSInteger appearance = [PKDefaults() integerForKey:PKAppearanceKey];
  if (appearance != 3) return appearance == 2;
  NSAppearance *system = NSApp ? NSApp.effectiveAppearance : NSAppearance.currentDrawingAppearance;
  return ![[system bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]]
      isEqualToString:NSAppearanceNameDarkAqua];
}

Colors::Theme ActiveTheme() {
  NSUserDefaults *defaults = PKDefaults();
  NSInteger choice = [defaults integerForKey:PKThemeColorKey];
  uint32_t system = Colors::kNoColor;
  uint32_t custom = Colors::kNoColor;
  if (choice == Colors::kSystemTheme) {
    NSColor *accent = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (accent) {
      system = (static_cast<uint32_t>(lround(accent.redComponent * 255)) << 16) |
               (static_cast<uint32_t>(lround(accent.greenComponent * 255)) << 8) |
               static_cast<uint32_t>(lround(accent.blueComponent * 255));
    }
  }
  if ([defaults objectForKey:PKCustomThemeColorKey]) {
    custom = static_cast<uint32_t>([defaults integerForKey:PKCustomThemeColorKey]);
  }
  return Colors::ThemeOf(static_cast<int>(choice), system, custom);
}

NSFont *UiFont(CGFloat size, NSFontWeight weight = NSFontWeightRegular) {
  if (weight == NSFontWeightRegular) {
    return [NSFont fontWithName:@"PingFang TC" size:size] ?: [NSFont systemFontOfSize:size];
  }
  return [NSFont systemFontOfSize:size weight:weight];
}

NSFont *MonoFont(CGFloat size) {
  return [NSFont monospacedSystemFontOfSize:size weight:NSFontWeightMedium];
}

struct Palette {
  NSColor *bg;
  NSColor *surface;
  NSColor *key;
  NSColor *keyHover;
  NSColor *keyActive;
  NSColor *keyFn;
  NSColor *keyFnHover;
  NSColor *keyTone;
  NSColor *keyEdge;
  NSColor *keyLip;
  NSColor *fg;
  NSColor *muted;
  NSColor *sub;
  NSColor *rule;
  NSColor *edge;
  NSColor *accent;
  NSColor *soft;
};

Palette CurrentPalette() {
  const BOOL light = UsesLightAppearance();
  const Colors::Theme theme = ActiveTheme();
  if (light) {
    return {
        HexColor(OskMetrics::Light::kBackground),
        HexColor(OskMetrics::Light::kSurface),
        HexColor(OskMetrics::Light::kKey),
        HexColor(OskMetrics::Light::kKeyHover),
        HexColor(OskMetrics::Light::kKeyActive),
        HexColor(OskMetrics::Light::kKeyFn),
        HexColor(OskMetrics::Light::kKeyFnHover),
        HexColor(OskMetrics::Light::kKeyTone),
        HexColor(0x000000, 0.06),
        HexColor(0x000000, 0.16),
        HexColor(Colors::Light::kText),
        HexColor(Colors::Light::kMuted),
        HexColor(OskMetrics::Light::kSubLabel),
        HexColor(Colors::Light::kLine),
        HexColor(0x000000, 0.12),
        HexColor(theme.accent),
        HexColor(theme.lightAccentSoft),
    };
  }
  return {
      HexColor(Colors::kBackground),
      HexColor(OskMetrics::Dark::kSurface),
      HexColor(OskMetrics::Dark::kKey),
      HexColor(OskMetrics::Dark::kKeyHover),
      HexColor(OskMetrics::Dark::kKeyActive),
      HexColor(OskMetrics::Dark::kKeyFn),
      HexColor(OskMetrics::Dark::kKeyFnHover),
      HexColor(OskMetrics::Dark::kKeyTone),
      HexColor(0xffffff, 0.07),
      HexColor(0x000000, 0.38),
      HexColor(Colors::kText),
      HexColor(Colors::kMuted),
      HexColor(OskMetrics::Dark::kSubLabel),
      HexColor(Colors::kLine),
      HexColor(0xffffff, 0.08),
      HexColor(theme.accent),
      HexColor(theme.accentSoft),
  };
}

enum class HitKind {
  kNone,
  kChromeDrag,
  kChromePin,
  kChromeClose,
  kExpandButton,
  kCandidate,
  kIdlePunctuation,
  kKey,
};

struct HitItem {
  HitKind kind = HitKind::kNone;
  NSRect rect = NSZeroRect;
  int row = -1;
  int index = -1;
  OskKey key;
  std::string text;
};

struct PageMeta {
  NSString *badge;
  NSString *title;
};

PageMeta MetaForPage(OskPage page) {
  switch (page) {
    case OskPage::kZhuyin: return {@"ㄅ", @"注音"};
    case OskPage::kPinyin: return {@"拼", @"拼音"};
    case OskPage::kEnglish: return {@"A", @"英文 ABC"};
    case OskPage::kSymbols: return {@"符", @"標點符號"};
  }
  return {@"ㄅ", @"注音"};
}

void DrawCenteredText(NSString *text, NSRect rect, NSDictionary<NSAttributedStringKey, id> *attrs, CGFloat yOffset = 0) {
  NSSize size = [text sizeWithAttributes:attrs];
  NSPoint origin = NSMakePoint(NSMidX(rect) - size.width / 2.0, NSMidY(rect) - size.height / 2.0 + yOffset);
  [text drawAtPoint:origin withAttributes:attrs];
}

}  // namespace

@interface PKNonActivatingOskPanel : NSPanel
@end

@implementation PKNonActivatingOskPanel
- (BOOL)canBecomeKeyWindow {
  return NO;
}
- (BOOL)canBecomeMainWindow {
  return NO;
}
@end

@class PKOskView;

@protocol PKOskViewDelegate <NSObject>
- (void)oskViewDidTapKey:(const OskKey &)key;
- (void)oskViewDidTapIdlePunctuation:(NSString *)punctuation;
- (void)oskViewDidTapCandidateRow:(NSInteger)row index:(NSInteger)index;
- (void)oskViewDidToggleExpand;
- (void)oskViewDidTogglePin;
- (void)oskViewDidRequestClose;
- (void)oskViewDidDragByDelta:(NSPoint)delta;
@end

@interface PKOskView : NSView
@property(nonatomic, weak) id<PKOskViewDelegate> delegate;
@property(nonatomic) OskPage page;
@property(nonatomic) int keyboardLayout;
@property(nonatomic) BOOL shifted;
@property(nonatomic) BOOL pinned;
@property(nonatomic, strong, nullable) PKPanelContent *panelContent;
- (CGFloat)preferredHeight;
- (void)rebuildLayout;
@end

@implementation PKOskView {
  std::vector<HitItem> _items;
  int _hoveredIndex;
  int _pressedIndex;
  BOOL _dragging;
  NSPoint _lastScreenPoint;
  NSTrackingArea *_trackingArea;
}

- (instancetype)initWithFrame:(NSRect)frameRect {
  if ((self = [super initWithFrame:frameRect])) {
    _hoveredIndex = -1;
    _pressedIndex = -1;
    _pinned = YES;
    _page = OskPage::kZhuyin;
    [self rebuildLayout];
  }
  return self;
}

- (BOOL)isFlipped {
  return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event {
  return YES;
}

- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_trackingArea) [self removeTrackingArea:_trackingArea];
  _trackingArea = [[NSTrackingArea alloc]
      initWithRect:self.bounds
           options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:_trackingArea];
}

- (BOOL)isComposing {
  if (!_panelContent) return NO;
  return _panelContent.segments.count > 0 || _panelContent.pendingReading.length > 0 || _panelContent.rows.count > 0;
}

- (NSArray<NSString *> *)flattenedCandidates {
  if (!_panelContent || !_panelContent.rows.count) return @[];
  NSMutableArray<NSString *> *all = [NSMutableArray array];
  for (NSArray<NSString *> *row in _panelContent.rows) {
    [all addObjectsFromArray:row];
  }
  return all;
}

- (CGFloat)drawerHeight {
  if (![self isComposing] || !_panelContent.expanded) return 0;
  NSUInteger count = [self flattenedCandidates].count;
  if (count == 0) return 0;
  NSUInteger rows = std::min<NSUInteger>(3, (count + kExpandedColumns - 1) / kExpandedColumns);
  return kExpandedPad * 2 + rows * kExpandedRowHeight + (rows > 1 ? (rows - 1) * kExpandedGridGap : 0);
}

- (CGFloat)proofHeight {
  if (![self isComposing]) return 0;
  return kProofHeight + (_panelContent.spelling.length ? kSpellingHeight : 0);
}

- (CGFloat)preferredHeight {
  CGFloat height = kChromeHeight + [self proofHeight];
  height += kCandRowHeight;
  height += [self drawerHeight];
  height += kBodyPadTop + (kMainRowCount + 1) * kKeyHeight + kMainRowCount * kRowGap + kBodyPadBottom;
  return height;
}

- (void)rebuildLayout {
  _items.clear();
  const CGFloat width = kPanelWidth;
  const BOOL composing = [self isComposing];

  // 1. Top chrome buttons (right-aligned)
  CGFloat btnY = (kChromeHeight - kChromeBtnHeight) / 2.0;
  CGFloat rightX = width - 10.0;
  auto pushChromeBtn = [&](HitKind kind, CGFloat btnWidth) {
    rightX -= btnWidth;
    _items.push_back({kind, NSMakeRect(rightX, btnY, btnWidth, kChromeBtnHeight)});
    rightX -= kChromeBtnGap;
  };
  pushChromeBtn(HitKind::kChromeClose, 24.0);
  pushChromeBtn(HitKind::kChromePin, 38.0);
  _items.push_back({HitKind::kChromeDrag, NSMakeRect(0, 0, rightX, kChromeHeight)});

  CGFloat y = kChromeHeight + [self proofHeight];

  // 2. Candidate row or idle punctuation strip
  if (composing) {
    NSRect expandRect = NSMakeRect(width - 8.0 - kExpandButtonWidth, y + (kCandRowHeight - 32.0) / 2.0, kExpandButtonWidth, 32.0);
    if (_panelContent.rows.count > 1 || _panelContent.pageLabel.length > 0 || _panelContent.expanded) {
      _items.push_back({HitKind::kExpandButton, expandRect});
    }
    NSArray<NSString *> *firstRow = _panelContent.rows.count > 0 ? _panelContent.rows[0] : @[];
    NSInteger shownCount = std::min<NSInteger>(firstRow.count, kMaxInlineCandidates);
    NSDictionary *wordAttrs = @{NSFontAttributeName : UiFont(18)};
    NSDictionary *numAttrs = @{NSFontAttributeName : MonoFont(11.5)};
    CGFloat x = 8.0;
    CGFloat maxX = NSMinX(expandRect) - 6.0;
    for (NSInteger i = 0; i < shownCount; i++) {
      NSString *word = firstRow[i];
      NSString *num = [NSString stringWithFormat:@"%ld", (long)(i + 1)];
      CGFloat cellW = kCandCellPadX * 2 + [num sizeWithAttributes:numAttrs].width + 5.0 + [word sizeWithAttributes:wordAttrs].width;
      if (x + cellW > maxX) break;
      HitItem item;
      item.kind = HitKind::kCandidate;
      item.rect = NSMakeRect(x, y + 5.0, cellW, kCandRowHeight - 10.0);
      item.row = 0;
      item.index = static_cast<int>(i);
      item.text = word.UTF8String;
      _items.push_back(std::move(item));
      x += cellW + kCandCellGap;
    }
  } else {
    CGFloat x = 8.0;
    const auto &puncs = OskIdlePunctuations();
    for (size_t i = 0; i < puncs.size(); i++) {
      HitItem item;
      item.kind = HitKind::kIdlePunctuation;
      item.rect = NSMakeRect(x, y + (kCandRowHeight - kIdlePuncHeight) / 2.0, kIdlePuncWidth, kIdlePuncHeight);
      item.index = static_cast<int>(i);
      item.text = puncs[i];
      _items.push_back(std::move(item));
      x += kIdlePuncWidth + kIdlePuncGap;
    }
  }
  y += kCandRowHeight;

  // 3. Optional expanded candidate drawer
  CGFloat drawerH = [self drawerHeight];
  if (drawerH > 0) {
    CGFloat cellW = (width - kExpandedPad * 2 - (kExpandedColumns - 1) * kExpandedGridGap) / kExpandedColumns;
    int flatIdx = 0;
    for (NSInteger r = 0; r < static_cast<NSInteger>(_panelContent.rows.count); r++) {
      NSArray<NSString *> *rowWords = _panelContent.rows[r];
      for (NSInteger c = 0; c < static_cast<NSInteger>(rowWords.count); c++) {
        int gridRow = flatIdx / kExpandedColumns;
        int gridCol = flatIdx % kExpandedColumns;
        if (gridRow >= 3) break;
        HitItem item;
        item.kind = HitKind::kCandidate;
        item.rect = NSMakeRect(kExpandedPad + gridCol * (cellW + kExpandedGridGap),
                               y + kExpandedPad + gridRow * (kExpandedRowHeight + kExpandedGridGap),
                               cellW, kExpandedRowHeight);
        item.row = static_cast<int>(r);
        item.index = static_cast<int>(c);
        item.text = rowWords[c].UTF8String;
        _items.push_back(std::move(item));
        flatIdx++;
      }
    }
    y += drawerH;
  }

  // 4. Main 4x10 key matrix
  y += kBodyPadTop;
  auto mainRows = OskMainRows(_page, _shifted, _keyboardLayout);
  CGFloat availW = width - kBodyPadX * 2;
  CGFloat keyW = (availW - (kMainColumnCount - 1) * kKeyGap) / kMainColumnCount;
  for (int r = 0; r < static_cast<int>(mainRows.size()); r++) {
    CGFloat x = kBodyPadX;
    for (int c = 0; c < static_cast<int>(mainRows[r].size()); c++) {
      HitItem item;
      item.kind = HitKind::kKey;
      item.rect = NSMakeRect(x, y, keyW, kKeyHeight);
      item.row = r;
      item.index = c;
      item.key = mainRows[r][c];
      _items.push_back(std::move(item));
      x += keyW + kKeyGap;
    }
    y += kKeyHeight + kRowGap;
  }

  // 5. Bottom row (weighted widths)
  auto bottomKeys = OskBottomRow(_page, composing, _keyboardLayout);
  float totalWeight = 0;
  for (const auto &k : bottomKeys) totalWeight += k.weight;
  CGFloat bottomAvail = availW - (bottomKeys.size() - 1) * kKeyGap;
  CGFloat x = kBodyPadX;
  for (int i = 0; i < static_cast<int>(bottomKeys.size()); i++) {
    CGFloat w = bottomAvail * (bottomKeys[i].weight / totalWeight);
    HitItem item;
    item.kind = HitKind::kKey;
    item.rect = NSMakeRect(x, y, w, kKeyHeight);
    item.row = kMainRowCount;
    item.index = i;
    item.key = bottomKeys[i];
    _items.push_back(std::move(item));
    x += w + kKeyGap;
  }
}

- (int)hitIndexAtPoint:(NSPoint)point {
  for (int i = 0; i < static_cast<int>(_items.size()); i++) {
    if (NSPointInRect(point, _items[i].rect)) return i;
  }
  return -1;
}

- (void)drawRect:(NSRect)dirtyRect {
  const Palette p = CurrentPalette();
  const NSRect bounds = self.bounds;
  const BOOL composing = [self isComposing];

  // Outer rounded background
  NSBezierPath *clip = [NSBezierPath bezierPathWithRoundedRect:bounds xRadius:kCornerRadius yRadius:kCornerRadius];
  [NSGraphicsContext saveGraphicsState];
  [clip addClip];
  [p.bg setFill];
  NSRectFill(bounds);

  // Body surface background behind keyboard rows
  CGFloat y = kChromeHeight + [self proofHeight] + kCandRowHeight;
  CGFloat drawerH = [self drawerHeight];
  [p.surface setFill];
  NSRectFill(NSMakeRect(0, y, NSWidth(bounds), NSHeight(bounds) - y));

  // 1. Chrome bar
  [self drawChromeWithPalette:p];
  [p.rule setFill];
  NSRectFill(NSMakeRect(0, kChromeHeight - 1, NSWidth(bounds), 1));

  // 2. Proof row (when composing)
  if (composing) {
    [self drawProofRowAtY:kChromeHeight palette:p];
    [p.rule setFill];
    NSRectFill(NSMakeRect(0, kChromeHeight + [self proofHeight] - 1, NSWidth(bounds), 1));
  }

  // 3. Candidate row / Idle punctuation strip
  CGFloat candY = kChromeHeight + [self proofHeight];
  if (!composing) {
    NSDictionary *hintAttrs = @{NSFontAttributeName : UiFont(11.5), NSForegroundColorAttributeName : p.muted};
    NSString *hint = @"滑鼠點擊開始輸入";
    NSSize hintSize = [hint sizeWithAttributes:hintAttrs];
    [hint drawAtPoint:NSMakePoint(NSWidth(bounds) - 12.0 - hintSize.width, candY + (kCandRowHeight - hintSize.height) / 2.0)
       withAttributes:hintAttrs];
  }
  [p.rule setFill];
  NSRectFill(NSMakeRect(0, candY + kCandRowHeight - 1, NSWidth(bounds), 1));

  if (drawerH > 0) {
    [p.rule setFill];
    NSRectFill(NSMakeRect(0, candY + kCandRowHeight + drawerH - 1, NSWidth(bounds), 1));
  }

  // 4. Interactive items (chrome buttons, candidates, idle puncs, keys)
  for (int i = 0; i < static_cast<int>(_items.size()); i++) {
    const HitItem &item = _items[i];
    const BOOL hovered = (i == _hoveredIndex);
    const BOOL pressed = (i == _pressedIndex);
    switch (item.kind) {
      case HitKind::kChromePin:
      case HitKind::kChromeClose:
        [self drawChromeButton:item hovered:hovered palette:p];
        break;
      case HitKind::kExpandButton:
        [self drawExpandButton:item hovered:hovered palette:p];
        break;
      case HitKind::kCandidate:
        [self drawCandidate:item hovered:hovered palette:p];
        break;
      case HitKind::kIdlePunctuation:
        [self drawIdlePunctuation:item hovered:hovered palette:p];
        break;
      case HitKind::kKey:
        [self drawKey:item hovered:hovered pressed:pressed composing:composing palette:p];
        break;
      case HitKind::kChromeDrag:
      case HitKind::kNone:
        break;
    }
  }

  // Outer 1px hairline border
  [p.edge setStroke];
  NSBezierPath *border = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 0.5, 0.5)
                                                         xRadius:kCornerRadius - 0.5
                                                         yRadius:kCornerRadius - 0.5];
  border.lineWidth = 1.0;
  [border stroke];
  [NSGraphicsContext restoreGraphicsState];
}

- (void)drawChromeWithPalette:(const Palette &)p {
  PageMeta meta = MetaForPage(_page);
  NSRect badgeRect = NSMakeRect(12.0, (kChromeHeight - 18.0) / 2.0, 18.0, 18.0);
  [p.accent setFill];
  [[NSBezierPath bezierPathWithRoundedRect:badgeRect xRadius:5.0 yRadius:5.0] fill];
  DrawCenteredText(meta.badge, badgeRect, @{
    NSFontAttributeName : UiFont(11.0, NSFontWeightSemibold),
    NSForegroundColorAttributeName : NSColor.whiteColor,
  });

  NSDictionary *titleAttrs = @{NSFontAttributeName : UiFont(11.5), NSForegroundColorAttributeName : p.muted};
  NSSize tSize = [meta.title sizeWithAttributes:titleAttrs];
  [meta.title drawAtPoint:NSMakePoint(NSMaxX(badgeRect) + 7.0, (kChromeHeight - tSize.height) / 2.0) withAttributes:titleAttrs];

  // Center drag grip pill
  NSRect gripRect = NSMakeRect((NSWidth(self.bounds) - 34.0) / 2.0, (kChromeHeight - 4.0) / 2.0, 34.0, 4.0);
  [p.rule setFill];
  [[NSBezierPath bezierPathWithRoundedRect:gripRect xRadius:2.0 yRadius:2.0] fill];
}

- (void)drawChromeButton:(const HitItem &)item hovered:(BOOL)hovered palette:(const Palette &)p {
  if (hovered) {
    [p.keyHover setFill];
    [[NSBezierPath bezierPathWithRoundedRect:item.rect xRadius:5.0 yRadius:5.0] fill];
  }
  PageMeta meta = MetaForPage(_page);
  NSString *label = @"";
  NSColor *color = hovered ? p.fg : p.muted;
  if (item.kind == HitKind::kChromePin) {
    label = _pinned ? @"釘選" : @"浮動";
    if (_pinned && !hovered) color = p.soft;
  } else if (item.kind == HitKind::kChromeClose) {
    label = @"✕";
  }
  DrawCenteredText(label, item.rect, @{
    NSFontAttributeName : UiFont(11.5, NSFontWeightMedium),
    NSForegroundColorAttributeName : color,
  });
}

- (void)drawProofRowAtY:(CGFloat)y palette:(const Palette &)p {
  CGFloat x = kProofPadX;
  NSDictionary *normalAttrs = @{NSFontAttributeName : UiFont(13.5), NSForegroundColorAttributeName : p.fg};
  NSDictionary *activeAttrs = @{NSFontAttributeName : UiFont(13.5), NSForegroundColorAttributeName : p.soft};
  NSDictionary *readingAttrs = @{NSFontAttributeName : UiFont(12.0, NSFontWeightMedium), NSForegroundColorAttributeName : p.soft};

  const CGFloat room = NSWidth(self.bounds) - 2.0 * kProofPadX;
  [NSGraphicsContext saveGraphicsState];
  NSRectClip(NSMakeRect(x - 1.0, y, room + 2.0, [self proofHeight]));
  if (_panelContent.spelling.length) {
    NSDictionary *spellingAttrs = @{NSFontAttributeName : UiFont(12.0), NSForegroundColorAttributeName : p.muted};
    NSSize size = [_panelContent.spelling sizeWithAttributes:spellingAttrs];
    const CGFloat scroll = ProjectKey::OskSpellingScroll(_panelContent.spelling.UTF8String, room, [&](const std::string &text) {
      return static_cast<float>([@(text.c_str()) sizeWithAttributes:spellingAttrs].width);
    });
    [_panelContent.spelling drawAtPoint:NSMakePoint(x - scroll, y + (kSpellingHeight - size.height) / 2.0 + 2.0) withAttributes:spellingAttrs];
    y += kSpellingHeight;
  }

  ProjectKey::PanelContent content;
  for (NSUInteger i = 0; i < _panelContent.segments.count; i++) {
    content.segments.push_back(_panelContent.segments[i].UTF8String);
    content.doubtful.push_back([_panelContent.doubtful containsIndex:i]);
  }
  content.activeSegment = static_cast<int>(_panelContent.activeSegment);
  if (_panelContent.pendingReading.length) content.pendingReading = _panelContent.pendingReading.UTF8String;
  content.caret = static_cast<uint32_t>(_panelContent.caret);
  if (_panelContent.replacedText.length) content.replacedText = _panelContent.replacedText.UTF8String;
  if (_panelContent.keyHint.length) content.keyHint = _panelContent.keyHint.UTF8String;

  NSString *hint = @(ProjectKey::OskProofHint(content).c_str());
  NSDictionary *hintAttrs = @{NSFontAttributeName : UiFont(11.0), NSForegroundColorAttributeName : p.muted};
  NSSize hSize = [hint sizeWithAttributes:hintAttrs];
  [hint drawAtPoint:NSMakePoint(x + room - hSize.width, y + (kProofHeight - hSize.height) / 2.0) withAttributes:hintAttrs];
  const CGFloat rowRoom = room - hSize.width - 12.0;
  NSRectClip(NSMakeRect(x - 1.0, y, rowRoom + 2.0, kProofHeight));

  const std::vector<ProjectKey::OskProofPart> parts = ProjectKey::OskProof(content);
  x -= ProjectKey::OskProofScroll(parts, rowRoom, [&](const ProjectKey::OskProofPart &part) {
    if (part.kind == ProjectKey::OskProofPart::Kind::kCursor) return 0.f;
    const bool reading = part.kind == ProjectKey::OskProofPart::Kind::kReading;
    const CGFloat width = [@(part.text.c_str()) sizeWithAttributes:reading ? readingAttrs : normalAttrs].width;
    return static_cast<float>(reading ? width + 20.0 : width);
  });
  for (const ProjectKey::OskProofPart &part : parts) {
    if (part.kind == ProjectKey::OskProofPart::Kind::kCursor) {
      [p.soft setFill];
      NSRectFill(NSMakeRect(x - 0.75, y + (kProofHeight - 16.0) / 2.0, 1.5, 16.0));
      continue;
    }
    NSString *text = @(part.text.c_str());
    if (part.kind == ProjectKey::OskProofPart::Kind::kReading) {
      NSSize rSize = [text sizeWithAttributes:readingAttrs];
      if (&part != &parts.front()) x += 8.0;
      NSRect pill = NSMakeRect(x, y + (kProofHeight - (rSize.height + 4.0)) / 2.0, rSize.width + 12.0, rSize.height + 4.0);
      [p.surface setFill];
      [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:4.0 yRadius:4.0] fill];
      DrawCenteredText(text, pill, readingAttrs);
      x += NSWidth(pill) + 8.0;
      continue;
    }
    NSDictionary *attrs = part.active ? activeAttrs : normalAttrs;
    NSSize size = [text sizeWithAttributes:attrs];
    CGFloat textY = y + (kProofHeight - size.height) / 2.0;
    [text drawAtPoint:NSMakePoint(x, textY) withAttributes:attrs];
    if (part.active || part.doubtful) {
      [(part.active ? p.soft : [p.soft colorWithAlphaComponent:0.7]) setFill];
      NSRectFill(NSMakeRect(x + 1.0, textY + size.height + 2.0, std::max<CGFloat>(size.width - 2.0, 2.0), 2.0));
    }
    x += size.width;
  }

  [NSGraphicsContext restoreGraphicsState];
}

- (void)drawExpandButton:(const HitItem &)item hovered:(BOOL)hovered palette:(const Palette &)p {
  if (hovered) {
    [p.keyHover setFill];
    [[NSBezierPath bezierPathWithRoundedRect:item.rect xRadius:7.0 yRadius:7.0] fill];
  }
  NSBezierPath *chev = [NSBezierPath bezierPath];
  CGFloat cx = NSMidX(item.rect);
  CGFloat cy = NSMidY(item.rect);
  if (_panelContent.expanded) {
    [chev moveToPoint:NSMakePoint(cx - 4.0, cy + 2.0)];
    [chev lineToPoint:NSMakePoint(cx, cy - 2.0)];
    [chev lineToPoint:NSMakePoint(cx + 4.0, cy + 2.0)];
  } else {
    [chev moveToPoint:NSMakePoint(cx - 4.0, cy - 2.0)];
    [chev lineToPoint:NSMakePoint(cx, cy + 2.0)];
    [chev lineToPoint:NSMakePoint(cx + 4.0, cy - 2.0)];
  }
  chev.lineWidth = 1.6;
  chev.lineCapStyle = NSLineCapStyleRound;
  chev.lineJoinStyle = NSLineJoinStyleRound;
  [(hovered ? p.fg : p.muted) setStroke];
  [chev stroke];
}

- (void)drawCandidate:(const HitItem &)item hovered:(BOOL)hovered palette:(const Palette &)p {
  const BOOL isSelected = (item.row == _panelContent.selectedRow && item.index == _panelContent.selection) ||
                          (_panelContent.selectedRow < 0 && item.row == 0 && item.index == _panelContent.selection);
  const BOOL inDrawer = NSMinY(item.rect) >= kChromeHeight + [self proofHeight] + kCandRowHeight - 1.0;

  NSColor *bg = nil;
  if (isSelected) {
    bg = _panelContent.excluding ? HexColor(Colors::kDanger) : p.accent;
  } else if (hovered) {
    bg = p.keyHover;
  } else if (inDrawer) {
    bg = p.key;
  }

  if (bg) {
    [bg setFill];
    [[NSBezierPath bezierPathWithRoundedRect:item.rect xRadius:kCandCellRadius yRadius:kCandCellRadius] fill];
  }

  NSString *word = @(item.text.c_str());
  NSColor *textColor = isSelected ? NSColor.whiteColor : p.fg;
  if (inDrawer) {
    DrawCenteredText(word, item.rect, @{NSFontAttributeName : UiFont(17.0), NSForegroundColorAttributeName : textColor});
    return;
  }

  NSString *num = [NSString stringWithFormat:@"%d", item.index + 1];
  NSDictionary *numAttrs = @{
    NSFontAttributeName : MonoFont(11.5),
    NSForegroundColorAttributeName : isSelected ? [NSColor.whiteColor colorWithAlphaComponent:0.74] : p.muted,
  };
  NSDictionary *wordAttrs = @{NSFontAttributeName : UiFont(18.0), NSForegroundColorAttributeName : textColor};
  NSSize nSize = [num sizeWithAttributes:numAttrs];
  NSSize wSize = [word sizeWithAttributes:wordAttrs];
  CGFloat textX = NSMinX(item.rect) + kCandCellPadX;
  [num drawAtPoint:NSMakePoint(textX, NSMidY(item.rect) - nSize.height / 2.0 + 1.5) withAttributes:numAttrs];
  [word drawAtPoint:NSMakePoint(textX + nSize.width + 5.0, NSMidY(item.rect) - wSize.height / 2.0) withAttributes:wordAttrs];
}

- (void)drawIdlePunctuation:(const HitItem &)item hovered:(BOOL)hovered palette:(const Palette &)p {
  if (hovered) {
    [p.keyHover setFill];
    [[NSBezierPath bezierPathWithRoundedRect:item.rect xRadius:7.0 yRadius:7.0] fill];
  }
  DrawCenteredText(@(item.text.c_str()), item.rect, @{
    NSFontAttributeName : UiFont(16.0),
    NSForegroundColorAttributeName : p.fg,
  });
}

- (void)drawKey:(const HitItem &)item hovered:(BOOL)hovered pressed:(BOOL)pressed composing:(BOOL)composing palette:(const Palette &)p {
  const BOOL isEnterPrimary = (item.key.action == OskKeyAction::kReturn && composing);
  const BOOL isSpace = (item.key.action == OskKeyAction::kSpace);
  const BOOL isComma = (item.key.input == "，" || item.key.input == ",");

  NSRect rect = item.rect;
  if (pressed) rect.origin.y += 1.0;

  // Bottom lip shadow
  if (!pressed) {
    NSRect lipRect = NSOffsetRect(rect, 0, 1.5);
    [p.keyLip setFill];
    [[NSBezierPath bezierPathWithRoundedRect:lipRect xRadius:kKeyRadius yRadius:kKeyRadius] fill];
  }

  // Keycap fill
  NSColor *fill = p.key;
  if (isEnterPrimary) {
    fill = pressed ? [p.accent blendedColorWithFraction:0.15 ofColor:NSColor.blackColor]
                   : (hovered ? [p.accent blendedColorWithFraction:0.10 ofColor:NSColor.whiteColor] : p.accent);
  } else if (pressed) {
    fill = p.keyActive;
  } else if (hovered) {
    fill = item.key.isFunction ? p.keyFnHover : p.keyHover;
  } else if (item.key.isTone) {
    fill = p.keyTone;
  } else if (item.key.isFunction) {
    fill = p.keyFn;
  }
  [fill setFill];
  [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:kKeyRadius yRadius:kKeyRadius] fill];

  // Subtle top highlight edge
  [p.keyEdge setStroke];
  NSBezierPath *edge = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(rect, 0.5, 0.5)
                                                       xRadius:kKeyRadius - 0.5
                                                       yRadius:kKeyRadius - 0.5];
  edge.lineWidth = 1.0;
  [edge stroke];

  // Main keycap label
  CGFloat fontSize = 17.0;
  NSFontWeight weight = NSFontWeightMedium;
  CGFloat yOffset = 0;
  NSColor *fg = p.fg;
  if (isEnterPrimary) {
    fontSize = 13.5;
    weight = NSFontWeightSemibold;
    fg = NSColor.whiteColor;
  } else if (item.key.isTone) {
    fontSize = 21.0;
    yOffset = 3.0;
  } else if (isSpace) {
    fontSize = 13.0;
    weight = NSFontWeightRegular;
    fg = p.muted;
  } else if (isComma) {
    fontSize = 18.0;
  } else if (item.key.isFunction) {
    fontSize = 13.0;
  }

  DrawCenteredText(@(item.key.label.c_str()), rect, @{
    NSFontAttributeName : UiFont(fontSize, weight),
    NSForegroundColorAttributeName : fg,
  }, yOffset);

  // Tiny hardware keycap hint in bottom-right corner
  if (!item.key.subLabel.empty()) {
    NSString *sub = @(item.key.subLabel.c_str());
    NSDictionary *subAttrs = @{NSFontAttributeName : MonoFont(9.5), NSForegroundColorAttributeName : p.sub};
    NSSize sSize = [sub sizeWithAttributes:subAttrs];
    [sub drawAtPoint:NSMakePoint(NSMaxX(rect) - sSize.width - 5.0, NSMaxY(rect) - sSize.height - 2.0) withAttributes:subAttrs];
  }
}

- (void)mouseMoved:(NSEvent *)event {
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  int hit = [self hitIndexAtPoint:pt];
  if (hit != _hoveredIndex) {
    _hoveredIndex = hit;
    [self setNeedsDisplay:YES];
  }
}

- (void)mouseExited:(NSEvent *)event {
  if (_hoveredIndex != -1) {
    _hoveredIndex = -1;
    [self setNeedsDisplay:YES];
  }
}

- (void)mouseDown:(NSEvent *)event {
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  int hit = [self hitIndexAtPoint:pt];
  if (hit < 0) return;
  if (_items[hit].kind == HitKind::kChromeDrag) {
    _dragging = YES;
    _lastScreenPoint = NSEvent.mouseLocation;
    return;
  }
  _pressedIndex = hit;
  [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent *)event {
  if (!_dragging) return;
  NSPoint current = NSEvent.mouseLocation;
  NSPoint delta = NSMakePoint(current.x - _lastScreenPoint.x, current.y - _lastScreenPoint.y);
  _lastScreenPoint = current;
  [self.delegate oskViewDidDragByDelta:delta];
}

- (void)mouseUp:(NSEvent *)event {
  if (_dragging) {
    _dragging = NO;
    return;
  }
  int pressed = _pressedIndex;
  _pressedIndex = -1;
  [self setNeedsDisplay:YES];
  if (pressed < 0 || pressed >= static_cast<int>(_items.size())) return;

  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  if (!NSPointInRect(pt, _items[pressed].rect)) return;

  const HitItem item = _items[pressed];
  switch (item.kind) {
    case HitKind::kKey:
      [self.delegate oskViewDidTapKey:item.key];
      break;
    case HitKind::kIdlePunctuation:
      [self.delegate oskViewDidTapIdlePunctuation:@(item.text.c_str())];
      break;
    case HitKind::kCandidate:
      [self.delegate oskViewDidTapCandidateRow:item.row index:item.index];
      break;
    case HitKind::kExpandButton:
      [self.delegate oskViewDidToggleExpand];
      break;
    case HitKind::kChromePin:
      [self.delegate oskViewDidTogglePin];
      break;
    case HitKind::kChromeClose:
      [self.delegate oskViewDidRequestClose];
      break;
    case HitKind::kChromeDrag:
    case HitKind::kNone:
      break;
  }
}

@end

@interface PKOnScreenKeyboard () <PKOskViewDelegate>
@end

@implementation PKOnScreenKeyboard {
  PKNonActivatingOskPanel *_panel;
  PKOskView *_view;
  OskPage _prevLangPage;
  BOOL _hasCustomOrigin;
  NSPoint _savedOrigin;
#ifdef PROJECTKEY_TEST
  BOOL _ordered;  // tracks logical visibility without ordering a real NSPanel on screen
#endif
}

+ (instancetype)shared {
  static PKOnScreenKeyboard *instance = nil;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    instance = [[PKOnScreenKeyboard alloc] init];
  });
  return instance;
}

- (instancetype)init {
  if ((self = [super init])) {
    _prevLangPage = OskPage::kZhuyin;
    _view = [[PKOskView alloc] initWithFrame:NSMakeRect(0, 0, kPanelWidth, 340)];
    _view.delegate = self;
    NSRect initialFrame = NSMakeRect(0, 0, kPanelWidth, [_view preferredHeight]);
    _panel = [[PKNonActivatingOskPanel alloc]
        initWithContentRect:initialFrame
                  styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                    backing:NSBackingStoreBuffered
                      defer:YES];
    _panel.opaque = NO;
    _panel.backgroundColor = NSColor.clearColor;
    _panel.hasShadow = YES;
    _panel.hidesOnDeactivate = NO;
    _panel.floatingPanel = YES;
    _panel.level = NSStatusWindowLevel + 1;
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _panel.contentView = _view;
  }
  return self;
}

- (BOOL)isVisible {
#ifdef PROJECTKEY_TEST
  return _ordered;
#else
  return _panel.visible;
#endif
}

- (OskPage)currentPage {
  return _view.page;
}

- (void)resizePanelKeepingBottom {
  CGFloat newHeight = [_view preferredHeight];
  NSRect frame = _panel.frame;
  if (std::fabs(frame.size.height - newHeight) < 0.5 && std::fabs(frame.size.width - kPanelWidth) < 0.5) {
    [_view setNeedsDisplay:YES];
    return;
  }
  frame.size = NSMakeSize(kPanelWidth, newHeight);
  [_panel setFrame:frame display:YES];
  _view.frame = NSMakeRect(0, 0, kPanelWidth, newHeight);
  [_view rebuildLayout];
  [_view setNeedsDisplay:YES];
}

- (void)placeInitially {
  CGFloat height = [_view preferredHeight];
  NSRect visible = NSScreen.mainScreen ? NSScreen.mainScreen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
  NSPoint origin = _hasCustomOrigin
      ? _savedOrigin
      : NSMakePoint(std::round(NSMidX(visible) - kPanelWidth / 2.0), std::round(NSMinY(visible) + kBottomMargin));
  origin.x = std::clamp(origin.x, NSMinX(visible), std::max(NSMinX(visible), NSMaxX(visible) - kPanelWidth));
  origin.y = std::clamp(origin.y, NSMinY(visible), std::max(NSMinY(visible), NSMaxY(visible) - height));
  [_panel setFrame:NSMakeRect(origin.x, origin.y, kPanelWidth, height) display:YES];
  _view.frame = NSMakeRect(0, 0, kPanelWidth, height);
  [_view rebuildLayout];
  [_view setNeedsDisplay:YES];
}

- (void)show {
  [self placeInitially];
#ifdef PROJECTKEY_TEST
  _ordered = YES;
#else
  [_panel orderFrontRegardless];
#endif
}

- (void)hide {
  if (self.visible) {
    _savedOrigin = _panel.frame.origin;
    _hasCustomOrigin = YES;
  }
#ifdef PROJECTKEY_TEST
  _ordered = NO;
#else
  [_panel orderOut:nil];
#endif
}

- (void)toggle {
  if (self.visible) {
    [self hide];
  } else {
    [self show];
  }
}

- (void)updatePanel:(PKPanelContent *)content {
  _view.panelContent = content;
  [_view rebuildLayout];
  [self resizePanelKeepingBottom];
}

- (void)useLayout:(int)keyboardLayout {
  _view.keyboardLayout = keyboardLayout;
  _prevLangPage = ProjectKey::OskLanguagePage(keyboardLayout);
  if (_view.page == OskPage::kZhuyin || _view.page == OskPage::kPinyin) _view.page = _prevLangPage;
  [_view rebuildLayout];
  [_view setNeedsDisplay:YES];
}

#pragma mark - PKOskViewDelegate

- (void)oskViewDidTapKey:(const OskKey &)key {
  if (key.action == OskKeyAction::kToggleSymbols) {
    _view.page = (_view.page == OskPage::kSymbols) ? _prevLangPage : OskPage::kSymbols;
    _view.shifted = NO;
    [_view rebuildLayout];
    [_view setNeedsDisplay:YES];
    return;
  }
  if (key.action == OskKeyAction::kToggleEnglish) {
    if (_view.page == OskPage::kEnglish) {
      _view.page = _prevLangPage;
    } else {
      _view.page = OskPage::kEnglish;
    }
    _view.shifted = NO;
    [_view rebuildLayout];
    [_view setNeedsDisplay:YES];
    return;
  }
  if (key.action == OskKeyAction::kToggleShift) {
    _view.shifted = !_view.shifted;
    [_view rebuildLayout];
    [_view setNeedsDisplay:YES];
    return;
  }

  OskTapResult tap = OskTapForKey(key, _view.page, _view.shifted);
  if (_view.page == OskPage::kEnglish && _view.shifted) {
    _view.shifted = NO;
    [_view rebuildLayout];
    [_view setNeedsDisplay:YES];
  }
  if (self.onTap) self.onTap(tap);
}

- (void)oskViewDidTapIdlePunctuation:(NSString *)punctuation {
  OskTapResult tap;
  tap.hasKeyEvent = false;
  tap.directText = punctuation.UTF8String;
  if (self.onTap) self.onTap(tap);
}

- (void)oskViewDidTapCandidateRow:(NSInteger)row index:(NSInteger)index {
  if (self.onCandidateClicked) self.onCandidateClicked(row, index);
}

- (void)oskViewDidToggleExpand {
  if (self.onCandidateClicked) self.onCandidateClicked(-1, 0);
}

- (void)oskViewDidTogglePin {
  _view.pinned = !_view.pinned;
  _panel.level = _view.pinned ? (NSStatusWindowLevel + 1) : NSFloatingWindowLevel;
  [_view setNeedsDisplay:YES];
}

- (void)oskViewDidRequestClose {
  [self hide];
  if (self.onClosed) self.onClosed();
}

- (void)oskViewDidDragByDelta:(NSPoint)delta {
  NSRect frame = _panel.frame;
  frame.origin.x += delta.x;
  frame.origin.y += delta.y;
  [_panel setFrameOrigin:frame.origin];
  _savedOrigin = frame.origin;
  _hasCustomOrigin = YES;
}

#pragma mark - Programmatic Tap Helpers (Tests)

- (BOOL)tapKeyWithLabel:(NSString *)label {
  std::string target = label.UTF8String;
  for (const auto &row : OskMainRows(_view.page, _view.shifted, _view.keyboardLayout)) {
    for (const auto &key : row) {
      if (key.label == target) {
        [self oskViewDidTapKey:key];
        return YES;
      }
    }
  }
  for (const auto &key : OskBottomRow(_view.page, [_view isComposing], _view.keyboardLayout)) {
    if (key.label == target) {
      [self oskViewDidTapKey:key];
      return YES;
    }
  }
  return NO;
}

- (BOOL)tapIdlePunctuation:(NSString *)punctuation {
  [self oskViewDidTapIdlePunctuation:punctuation];
  return YES;
}

- (BOOL)tapCandidateAtRow:(NSInteger)row index:(NSInteger)index {
  [self oskViewDidTapCandidateRow:row index:index];
  return YES;
}

@end
