#import "SettingsWindow.h"
#import "CandidatePanel.h"

#import <QuartzCore/QuartzCore.h>

#include <algorithm>

#include "common/Client.h"
#include "common/PanelMetrics.h"
#include "common/SymbolKeyboard.h"

NSString *const PKAppearanceKey = @"Appearance";
NSString *const PKCandidateSizeKey = @"CandidateSize";
NSString *const PKThemeColorKey = @"ThemeColor";
NSString *const PKCustomThemeColorKey = @"CustomThemeColor";
NSString *const PKBadgeColorKey = @"BadgeColor";
NSString *const PKCustomBadgeColorKey = @"CustomBadgeColor";
const NSInteger PKMaxGridColumns = 9;

BOOL PKGlassAvailable(void) {
  if (@available(macOS 26.0, *)) return YES;
  return NO;
}

@implementation PKPanelContent
- (instancetype)init {
  if ((self = [super init])) _labels = @"123456789";  // as ProjectKey::PanelContent's
  return self;
}
@end

namespace {

using namespace ProjectKey::Metrics;

// Design tokens from the prototype's dark theme.
NSColor *Hex(uint32_t rgb, CGFloat alpha = 1) {
  return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xff) / 255.0
                             green:((rgb >> 8) & 0xff) / 255.0
                              blue:(rgb & 0xff) / 255.0
                             alpha:alpha];
}
NSColor *const kBackground = Hex(Colors::kBackground);
NSColor *const kLine = Hex(Colors::kLine);
NSColor *const kText = Hex(Colors::kText);
NSColor *const kMuted = Hex(Colors::kMuted);
NSColor *const kDanger = Hex(Colors::kDanger);
NSColor *const kEdge = Hex(0x000000, 0.5);
NSColor *const kLightBackground = Hex(Colors::Light::kBackground);
NSColor *const kLightLine = Hex(Colors::Light::kLine);
NSColor *const kLightText = Hex(Colors::Light::kText);
NSColor *const kLightMuted = Hex(Colors::Light::kMuted);
NSColor *const kLightEdge = Hex(0x000000, 0.12);

// macOS corners; the other metrics are PanelMetrics.h's, shared with Windows and Linux.
constexpr CGFloat kRadius = 14, kPillRadius = 8;
NSString *const kReplacedArrow = @" → ";
constexpr NSTimeInterval kSlideDuration = kSlideMs / 1000.0, kResizeDuration = kResizeMs / 1000.0,
                         kWindowFadeDuration = kWindowFadeMs / 1000.0;

BOOL ReducesMotion() {
  return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

// Ease-out cubic.
CGFloat Ease(CGFloat t) {
  return 1 - pow(1 - t, 3);
}

// A color choice's theme (主題色's or 切換提示色's), read at each show as the appearance is;
// 跟隨系統 takes the system's accent color.
Colors::Theme ThemeFrom(NSString *choiceKey, NSString *customKey) {
  NSUserDefaults *defaults = PKDefaults();
  NSInteger choice = [defaults integerForKey:choiceKey];
  uint32_t system = Colors::kNoColor, custom = Colors::kNoColor;
  if (choice == Colors::kSystemTheme) {
    NSColor *accent = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (accent) {
      system = static_cast<uint32_t>(lround(accent.redComponent * 255)) << 16 |
               static_cast<uint32_t>(lround(accent.greenComponent * 255)) << 8 | static_cast<uint32_t>(lround(accent.blueComponent * 255));
    }
  }
  if ([defaults objectForKey:customKey]) custom = static_cast<uint32_t>([defaults integerForKey:customKey]);
  return Colors::ThemeOf(static_cast<int>(choice), system, custom);
}

Colors::Theme CurrentTheme() {
  return ThemeFrom(PKThemeColorKey, PKCustomThemeColorKey);
}

BOOL UsesGlass() {
  return PKGlassAvailable() && [PKDefaults() integerForKey:PKAppearanceKey] == 1;
}

// The whole window is drawn at the shared metrics and scaled, so it keeps its proportions: to the
// size the settings give, or, as 自動, to the text being typed into (14 pt text, common on web
// pages, keeps the metrics as designed). With 獨立輸入視窗 on, the separate input window uses its
// own scale independently of CandidateSize.
CGFloat ScaleFor(PKPanelContent *content, BOOL isProof = NO) {
  if (isProof && [PKDefaults() boolForKey:PKInputWindowKey]) {
    return InputWindowScale(static_cast<int>([PKDefaults() integerForKey:PKInputWindowScaleKey]));
  }
  NSInteger percent = [PKDefaults() integerForKey:PKCandidateSizeKey];
  if (percent > 0) return percent / 100.0;
  if (content.textSize <= 0) return 1;
  return std::clamp<CGFloat>(content.textSize / 14, 0.8, 1.25);
}

// 淺色, or 自動 while the system is in light mode; read at each show, so a switch of the system's
// mode takes effect with the next candidates.
BOOL UsesLight() {
  NSInteger appearance = [PKDefaults() integerForKey:PKAppearanceKey];
  if (appearance != 3) return appearance == 2;
  NSAppearance *system = NSApp ? NSApp.effectiveAppearance : NSAppearance.currentDrawingAppearance;
  return ![[system bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]] isEqualToString:NSAppearanceNameDarkAqua];
}

// Wraps `content` in a Liquid Glass view, or returns it as is for the dark style.
NSView *Container(NSView *content, BOOL glass, CGFloat radius) {
  if (@available(macOS 26.0, *)) {
    if (glass) {
      NSGlassEffectView *view = [[NSGlassEffectView alloc] init];
      view.cornerRadius = radius;
      view.contentView = content;
      return view;
    }
  }
  return content;
}

NSFont *TextFont(CGFloat size) {
  return [NSFont fontWithName:@"PingFang TC" size:size] ?: [NSFont systemFontOfSize:size];
}

NSFont *CandidateFont() {
  static NSFont *font = TextFont(20);
  return font;
}

NSFont *LabelFont() {
  static NSFont *font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightMedium];
  return font;
}

CGFloat WidthOf(NSString *string, NSFont *font) {
  return ceil([string sizeWithAttributes:@{NSFontAttributeName : font}].width);
}

// A cell's natural width: side padding, label, gap, text, side padding.
CGFloat CellPadding() {
  static CGFloat padding = kCellSide + WidthOf(@"6", LabelFont()) + kLabelGap + kCellSide;
  return padding;
}

CGFloat EmWidth() {
  static CGFloat width = WidthOf(@"國", CandidateFont());
  return width;
}

CGFloat CellWidth(NSString *candidate) {
  return CellPadding() + WidthOf(candidate, CandidateFont());
}

// Every column fits a two-character word; longer words span more columns.
CGFloat ColumnWidth() {
  static CGFloat width = CellWidth(@"國國");
  return width;
}

NSInteger Span(NSString *candidate) {
  if (const char *utf8 = candidate.UTF8String) {
    if (int units = EstimatedFullWidthUnits(utf8); units > 0) {
      return EstimatedColumns(units, static_cast<float>(CellPadding()), static_cast<float>(EmWidth()),
                              static_cast<float>(ColumnWidth()), static_cast<int>(PKMaxGridColumns));
    }
  }
  NSInteger span = (NSInteger)ceil((CellWidth(candidate) + kCellGap) / (ColumnWidth() + kCellGap));
  return MAX(1, MIN(PKMaxGridColumns, span));
}

NSDictionary *Attributes(NSFont *font, NSColor *color) {
  return @{NSFontAttributeName : font, NSForegroundColorAttributeName : color};
}

// Core Graphics retains rasterized glyphs at every panel scale and subpixel
// position. Draw common Han runs as outlines instead. Leave shaping, fallback
// fonts, variation selectors and color emoji to AppKit.
void DrawPanelText(NSString *text, NSPoint point, NSDictionary *attributes) {
  NSFont *font = attributes[NSFontAttributeName];
  CTFontRef face = (__bridge CTFontRef)font;
  constexpr NSUInteger limit = 64;
  UniChar chars[limit];
  CGGlyph glyphs[limit];
  NSUInteger n = text.length;
  if (!n) return;
  bool han = n <= limit;
  if (han) {
    [text getCharacters:chars range:NSMakeRange(0, n)];
    for (NSUInteger i = 0; i < n; ++i) han &= chars[i] >= 0x4e00 && chars[i] <= 0x9fff;
  }
  if (!han || !CTFontGetGlyphsForCharacters(face, chars, glyphs, n)) {
    [text drawAtPoint:point withAttributes:attributes];
    return;
  }
  CGSize advances[limit];
  CTFontGetAdvancesForGlyphs(face, kCTFontOrientationHorizontal, glyphs, advances, n);
  CGMutablePathRef run = CGPathCreateMutable();
  CGAffineTransform transform = CGAffineTransformMake(1, 0, 0, -1, point.x, point.y + round(font.ascender));
  for (NSUInteger i = 0; i < n; ++i) {
    CGPathRef path = CTFontCreatePathForGlyph(face, glyphs[i], nullptr);
    if (!path) {
      CGPathRelease(run);
      [text drawAtPoint:point withAttributes:attributes];
      return;
    }
    CGPathAddPath(run, &transform, path);
    CGPathRelease(path);
    transform.tx += advances[i].width;
  }
  CGContextRef ctx = NSGraphicsContext.currentContext.CGContext;
  CGContextSaveGState(ctx);
  [attributes[NSForegroundColorAttributeName] setFill];
  CGContextAddPath(ctx, run);
  [attributes[NSForegroundColorAttributeName] setStroke];
  CGContextSetLineJoin(ctx, kCGLineJoinRound);
  // Match the weight of smoothed AppKit text at the panel’s design scale.
  CGContextSetLineWidth(ctx, 0.25);
  CGContextDrawPath(ctx, kCGPathFillStroke);
  CGContextRestoreGState(ctx);
  CGPathRelease(run);
}

// Top of a single line of `font` centered in a line box starting at `top`.
CGFloat TextTop(NSFont *font, CGFloat top, CGFloat lineHeight) {
  return top + (lineHeight - (font.ascender - font.descender)) / 2;
}

}  // namespace

NSColor *PKThemePresetColor(NSInteger choice) {
  return Hex(Colors::ThemeOf(static_cast<int>(choice)).accent);
}

@interface PKCandidateView : NSView
@property(nonatomic, strong) PKPanelContent *content;
@property(nonatomic) BOOL isProof;     // the separate proof / input window
@property(nonatomic) BOOL proofBelow;  // draw the proof after the candidates
@property(nonatomic) BOOL glass;  // on Liquid Glass: no fill, system label colors
@property(nonatomic) BOOL light;  // the light fill and colors (淺色)
@property(nonatomic) Colors::Theme theme;  // 主題色
- (NSSize)fittingSize;
// Moves the selection highlight to the content's selection, sliding there when animated.
- (void)moveSelectionAnimated:(BOOL)animated;
// Where the rows start, as drawn now.
- (CGFloat)rowTop;
- (CGFloat)shownRowTop;
// The page label and chevron after the first row.
- (CGFloat)tailWidth;
// What a click at this point in the window lands on.
- (PanelHit)hitAt:(NSPoint)location;
- (BOOL)isDragHandleAt:(NSPoint)location;
@property(nonatomic) BOOL draggingSymbol;
// A change of shape, as the window moves and resizes to the new content: the rows move from
// rowTop to where the content puts them, and a proof row that comes, goes or changes sides
// fades out of its old place and into its new one. progress runs from 0 to 1.
- (void)morphFrom:(PKPanelContent *)old proofBelow:(BOOL)oldProofBelow rowTop:(CGFloat)rowTop;
- (void)releaseCachedDisplay;
@property(nonatomic) CGFloat progress;
@end

@implementation PKCandidateView {
  NSFont *_proofFont, *_candidateFont, *_labelFont, *_pageFont;
  NSFont *_symbolTabFont, *_symbolKeyFont, *_symbolGlyphFont, *_symbolSmallFont;
  NSRect _pillFrom, _pillTo;  // the highlight slides from one to the other, relative to the rows
  NSTimeInterval _slideStart;
  NSTimer *_slideTimer;
  PKPanelContent *_oldContent;  // what morphFrom: started from
  BOOL _oldProofBelow;
  CGFloat _oldRowTop;
  PanelHit _hover;  // the candidate under the pointer
  BOOL _hoverDrag;
  NSTrackingArea *_tracking;
  PKPanelContent *_cellsContent;
  CGFloat _cellsReservedPageWidth;
  std::vector<std::vector<CellBox>> _cachedCells;
  PKPanelContent *_symbolContent;
  ProjectKey::SymbolKeyboardLayout _cachedSymbolLayout;
}

- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    _proofFont = TextFont(14);
    _candidateFont = CandidateFont();
    _labelFont = LabelFont();
    _pageFont = [NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightRegular];
    _symbolTabFont = TextFont(13);
    _symbolKeyFont = [NSFont systemFontOfSize:10.5 weight:NSFontWeightMedium];
    _symbolGlyphFont = TextFont(14);
    _symbolSmallFont = TextFont(11);
    _progress = 1;
  }
  return self;
}

// The panel is never key, so only a tracking area that is always active hears the pointer move.
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_tracking) [self removeTrackingArea:_tracking];
  _tracking = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:_tracking];
}

- (void)mouseMoved:(NSEvent *)event {
  [self hoverAt:event.locationInWindow];
}

- (void)mouseExited:(NSEvent *)event {
  [self hoverAt:NSMakePoint(-1, -1)];
}

- (BOOL)hasSymbolKeyboard {
  return self.content.symbolTabs.count > 0 && self.content.symbolKeys.count == ProjectKey::kSymbolSlotCount;
}

- (const ProjectKey::SymbolKeyboardLayout &)symbolLayout {
  if (_symbolContent == self.content && self.content != nil) return _cachedSymbolLayout;
  ProjectKey::SymbolKeyboardView view;
  for (NSString *tab in self.content.symbolTabs) {
    view.tabs.push_back(tab.UTF8String ?: "");
  }
  view.activeTab = static_cast<int>(self.content.symbolActiveTab);
  for (NSUInteger i = 0; i < self.content.symbolKeys.count && i < ProjectKey::kSymbolSlotCount; ++i) {
    view.symbols[i] = self.content.symbolKeys[i].UTF8String ?: "";
  }
  view.selectedSlot = static_cast<int>(self.content.symbolSelectedSlot);
  view.pinned = self.content.symbolPinned;
  NSFont *tabFont = _symbolTabFont;
  _cachedSymbolLayout = ProjectKey::BuildSymbolKeyboardLayout(view, [tabFont](const std::string &label) {
    NSString *str = [[NSString alloc] initWithBytes:label.data() length:label.size() encoding:NSUTF8StringEncoding] ?: @"";
    return static_cast<float>(WidthOf(str, tabFont));
  });
  _symbolContent = self.content;
  return _cachedSymbolLayout;
}

- (BOOL)isDragHandleAt:(NSPoint)location {
  if (!self.hasSymbolKeyboard) return NO;
  NSPoint point = [self convertPoint:location fromView:nil];
  return ProjectKey::IsSymbolDragArea(self.symbolLayout, static_cast<float>(point.x), static_cast<float>(point.y - self.shownRowTop));
}

- (void)hoverAt:(NSPoint)location {
  BOOL nextHoverDrag = self.content && [self isDragHandleAt:location];
  PanelHit hit = (self.content && !nextHoverDrag) ? [self hitAt:location] : PanelHit{};
  BOOL hoverable = hit.kind == PanelHit::kCandidate ||
                   (hit.kind >= PanelHit::kSymbolTab && hit.kind <= PanelHit::kSymbolActionEnter);
  if (!hoverable) hit = PanelHit{};
  if (nextHoverDrag != _hoverDrag) {
    _hoverDrag = nextHoverDrag;
    if (!self.draggingSymbol) {
      [(nextHoverDrag ? NSCursor.openHandCursor : NSCursor.arrowCursor) set];
    }
    _hover = hit;
    self.needsDisplay = YES;
    return;
  }
  if (hit.kind == _hover.kind && hit.row == _hover.row && hit.index == _hover.index) return;
  _hover = hit;
  self.needsDisplay = YES;
}

// New rows move other candidates under a pointer that has not moved, and the window has not
// taken its new place yet: the highlight waits for the pointer to move.
- (void)setContent:(PKPanelContent *)content {
  _content = content;
  _hover = PanelHit{};
  _hoverDrag = NO;
}

- (void)morphFrom:(PKPanelContent *)old proofBelow:(BOOL)oldProofBelow rowTop:(CGFloat)rowTop {
  _oldContent = old;
  _oldProofBelow = oldProofBelow;
  _oldRowTop = rowTop;
  self.progress = 0;
}

- (void)setProgress:(CGFloat)progress {
  _progress = progress;
  if (progress >= 1) _oldContent = nil;
  self.needsDisplay = YES;
}

- (CGFloat)shownRowTop {
  return _oldRowTop + (self.rowTop - _oldRowTop) * _progress;
}

- (std::vector<std::vector<CellBox>>)cells {
  if (_cellsContent == self.content && self.content != nil && _cellsReservedPageWidth == self.reservedPageWidth) return _cachedCells;
  std::vector<std::vector<CellBox>> rows;
  for (NSArray<NSString *> *row in self.content.rows) {
    std::vector<int> spans;
    std::vector<float> naturalWidths;
    for (NSString *word in row) {
      spans.push_back(static_cast<int>(Span(word)));
      naturalWidths.push_back(static_cast<float>(CellWidth(word)));
    }
    rows.push_back(self.content.vertical ? ColumnCells(naturalWidths, self.content.pageLabel ? PageLineWidth(self.reservedPageWidth) : 0)
                                         : RowCells(spans, naturalWidths, static_cast<float>(ColumnWidth()), self.content.gridAligned));
  }
  _cellsContent = self.content;
  _cellsReservedPageWidth = self.reservedPageWidth;
  _cachedCells = rows;
  return _cachedCells;
}

- (CGFloat)cellsRight:(const std::vector<std::vector<CellBox>> &)cells {
  return CellsRight(cells, self.content.pageLabel != nil, self.content.gridAligned, static_cast<float>(ColumnWidth()),
                    static_cast<int>(self.content.columns));
}

- (PanelHit)hitAt:(NSPoint)location {
  NSPoint point = [self convertPoint:location fromView:nil];
  if (self.hasSymbolKeyboard) {
    return ProjectKey::HitSymbolKeyboard(self.symbolLayout, static_cast<float>(point.x), static_cast<float>(point.y - self.shownRowTop));
  }
  std::vector<std::vector<CellBox>> cells = self.cells;
  return HitCandidates(cells, self.content.pageLabel != nil && !self.content.vertical, static_cast<float>([self cellsRight:cells]), point.x, point.y - self.shownRowTop,
                       static_cast<int>(self.content.tabs.count), static_cast<float>(self.bounds.size.width));
}

// Whether the proof row fades between two places rather than staying where it is.
- (BOOL)proofMoves {
  return _oldContent && (_oldContent.showsProof != self.content.showsProof || _oldProofBelow != self.proofBelow);
}

- (BOOL)isFlipped {
  return YES;
}

- (CGFloat)proofHeight {
  return self.content.showsProof ? ProofRowHeight(self.content.spelling != nil) : 0;
}

- (CGFloat)rowHeight {
  if (self.hasSymbolKeyboard) return self.symbolLayout.height;
  return RowsHeight(self.cells, self.content.vertical && self.content.pageLabel, self.content.tabs.count > 0);
}

- (CGFloat)widthOf:(NSString *)string font:(NSFont *)font {
  return WidthOf(string, font);
}

- (NSColor *)textColor {
  return self.glass ? NSColor.labelColor : self.light ? kLightText : kText;
}

- (NSColor *)mutedColor {
  return self.glass ? NSColor.secondaryLabelColor : self.light ? kLightMuted : kMuted;
}

- (NSColor *)accentSoftColor {
  return Hex(self.light ? self.theme.lightAccentSoft : self.theme.accentSoft);
}

- (NSSize)fittingSize {
  CGFloat width = 0;
  if (self.content.showsProof) {
    NSString *sentence = [[self.content.segments componentsJoinedByString:@""] stringByAppendingString:self.content.pendingReading];
    CGFloat key = self.content.keyHint ? kKeyGap + [self keyWidth] : 0;
    if (self.content.replacedText) key += [self widthOf:[self.content.replacedText stringByAppendingString:kReplacedArrow] font:_proofFont];
    width = MAX(width, kProofLeft + [self widthOf:sentence font:_proofFont] + key + kProofRight);
    if (self.content.spelling) width = MAX(width, kProofLeft + [self widthOf:self.content.spelling font:_proofFont] + kProofRight);
  }
  if (self.hasSymbolKeyboard) {
    width = MAX(width, self.symbolLayout.width);
  } else if (self.content.rows.count) {
    // The same from typing to choosing: a row is as wide as its cells, and a page label and chevron follow;
    // 直式's page label is under the column.
    BOOL tail = self.content.pageLabel && !self.content.vertical;
    width = MAX(width, [self cellsRight:self.cells] + (tail ? self.tailWidth : kRowLeft));
  }
  CGFloat separator = self.content.showsProof && (self.content.rows || self.hasSymbolKeyboard) ? 1 : 0;
  CGFloat scale = ScaleFor(self.content, self.isProof);
  return NSMakeSize(ceil(width * scale), ceil((self.proofHeight + separator + self.rowHeight) * scale));
}

// Drawing and hit testing stay in unscaled metrics; the bounds map them onto the scaled frame.
- (void)setFrameSize:(NSSize)size {
  [super setFrameSize:size];
  CGFloat scale = ScaleFor(self.content, self.isProof);
  [self setBoundsSize:NSMakeSize(size.width / scale, size.height / scale)];
}

// The first row's end: with more rows, the page label and a chevron, down while folded and
// up while unfolded. Width reserves the widest label for the current page count (e.g. 99/99
// for two-digit totals), so the tail does not change as the page does.
- (CGFloat)tailWidth {
  return kPageLeft + self.reservedPageWidth + kChevronGap + kChevronWidth + kChevronInset;
}

- (CGFloat)reservedPageWidth {
  std::string reserved = ReservedPageLabel(self.content.pageLabel.UTF8String ?: "");
  return [self widthOf:[NSString stringWithUTF8String:reserved.c_str()] font:_pageFont];
}

- (CGFloat)rowTop {
  BOOL both = self.content.showsProof && (self.content.rows || self.hasSymbolKeyboard);
  return self.proofBelow ? 0 : self.proofHeight + (both ? 1 : 0);
}

// The row with digits and the highlight; while typing (selectedRow -1), the one row, which looks
// the same though its digits type Zhuyin, so choosing from it changes nothing on screen.
- (NSInteger)labeledRow {
  return MAX(0, self.content.selectedRow);
}

- (NSRect)selectionRect {
  NSArray<NSArray<NSString *> *> *rows = self.content.rows;
  if (self.labeledRow >= (NSInteger)rows.count) return NSZeroRect;
  NSArray<NSString *> *row = rows[self.labeledRow];
  if (self.content.selection < 0 || self.content.selection >= (NSInteger)row.count) return NSZeroRect;
  CellBox box = self.cells[self.labeledRow][self.content.selection];
  return NSMakeRect(box.left, kRowTop + self.labeledRow * (kCellHeight + kCellGap) + box.top, box.width, kCellHeight);
}

- (NSRect)shownSelectionRect {
  if (!_slideTimer) return _pillTo;
  CGFloat t = Ease(MIN(1, (NSDate.timeIntervalSinceReferenceDate - _slideStart) / kSlideDuration));
  return NSMakeRect(NSMinX(_pillFrom) + (NSMinX(_pillTo) - NSMinX(_pillFrom)) * t,
                    NSMinY(_pillFrom) + (NSMinY(_pillTo) - NSMinY(_pillFrom)) * t,
                    NSWidth(_pillFrom) + (NSWidth(_pillTo) - NSWidth(_pillFrom)) * t,
                    NSHeight(_pillFrom) + (NSHeight(_pillTo) - NSHeight(_pillFrom)) * t);
}

- (void)moveSelectionAnimated:(BOOL)animated {
  NSRect from = self.shownSelectionRect;
  NSRect to = self.selectionRect;
  [_slideTimer invalidate];
  _slideTimer = nil;
  _pillTo = to;
  if (animated && !NSIsEmptyRect(from) && !NSIsEmptyRect(to) && !NSEqualRects(from, to) && !ReducesMotion()) {
    _pillFrom = from;
    _slideStart = NSDate.timeIntervalSinceReferenceDate;
    __weak PKCandidateView *weakSelf = self;
    _slideTimer = [NSTimer timerWithTimeInterval:1.0 / 120 repeats:YES block:^(NSTimer *timer) {
      PKCandidateView *view = weakSelf;
      if (!view || NSDate.timeIntervalSinceReferenceDate - view->_slideStart >= kSlideDuration) {
        [timer invalidate];
        if (view) view->_slideTimer = nil;
      }
      view.needsDisplay = YES;
    }];
    [NSRunLoop.currentRunLoop addTimer:_slideTimer forMode:NSRunLoopCommonModes];
  }
  self.needsDisplay = YES;
}

- (void)drawRect:(NSRect)dirtyRect {
  NSRect bounds = self.bounds;
  if (!self.glass) {
    NSBezierPath *shape = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bounds, 0.25, 0.25) xRadius:kRadius yRadius:kRadius];
    [(self.light ? kLightBackground : kBackground) setFill];
    [shape fill];
    [(self.light ? kLightEdge : kEdge) setStroke];
    shape.lineWidth = 0.5;
    [shape stroke];
  }

  // Fade the proof in and out while the candidates stay at the top.
  BOOL moves = self.proofMoves;
  if (moves && _oldContent.showsProof) [self drawProofOf:_oldContent below:_oldProofBelow alpha:1 - _progress];
  if (self.content.showsProof) [self drawProofOf:self.content below:self.proofBelow alpha:moves ? _progress : 1];
  if (self.hasSymbolKeyboard) {
    [NSGraphicsContext saveGraphicsState];
    if (!moves && self.proofBelow && self.content.showsProof) {
      NSRectClip(NSMakeRect(0, 0, NSWidth(bounds), NSHeight(bounds) - self.proofHeight - 1));
    }
    [self drawSymbolKeyboardAt:self.shownRowTop];
    [NSGraphicsContext restoreGraphicsState];
  } else if (self.content.rows) {
    // While the window grows above the text, rows laid out for the final size
    // would run over the pinned proof row; keep them above it.
    [NSGraphicsContext saveGraphicsState];
    if (!moves && self.proofBelow && self.content.showsProof) {
      NSRectClip(NSMakeRect(0, 0, NSWidth(bounds), NSHeight(bounds) - self.proofHeight - 1));
    }
    [self drawCandidatesAt:self.shownRowTop width:NSWidth(bounds)];
    [NSGraphicsContext restoreGraphicsState];
  }
}

// A proof row, with the line between it and the rows, at the requested edge.
- (void)drawProofOf:(PKPanelContent *)content below:(BOOL)below alpha:(CGFloat)alpha {
  CGFloat height = ProofRowHeight(content.spelling != nil);
  CGFloat top = below ? NSHeight(self.bounds) - height : 0;
  CGContextRef context = NSGraphicsContext.currentContext.CGContext;
  CGContextSaveGState(context);
  CGContextSetAlpha(context, alpha);
  CGContextBeginTransparencyLayer(context, NULL);
  if (content.rows || (content.symbolTabs.count > 0 && content.symbolKeys.count == ProjectKey::kSymbolSlotCount)) {
    [(self.glass ? NSColor.separatorColor : self.light ? kLightLine : kLine) setFill];
    NSRectFill(NSMakeRect(0, below ? top - 1 : height, NSWidth(self.bounds), 1));
  }
  // drawProofAt: draws self.content; an old proof row fading out is drawn from the old content.
  PKPanelContent *shown = _content;
  _content = content;
  [self drawProofAt:top];
  _content = shown;
  CGContextEndTransparencyLayer(context);
  CGContextRestoreGState(context);
}

- (CGFloat)keyWidth {
  return MAX(kKeyHeight, [self widthOf:self.content.keyHint font:_labelFont] + 2 * kKeyPadding);
}

- (void)drawKeyHintAt:(CGFloat)lineTop {
  CGFloat width = [self keyWidth];
  NSRect cap = NSMakeRect(NSWidth(self.bounds) - kProofRight - width, lineTop + (kProofLine - kKeyHeight) / 2, width, kKeyHeight);
  // A key: a face with a hairline edge, raised on a darker lip that shows below it.
  NSBezierPath *face = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(cap, 0.25, 0.25) xRadius:kKeyRadius yRadius:kKeyRadius];
  [NSGraphicsContext saveGraphicsState];
  NSBezierPath *outside = [NSBezierPath bezierPathWithRect:self.bounds];
  [outside appendBezierPath:face];
  outside.windingRule = NSWindingRuleEvenOdd;
  [outside addClip];
  [[NSColor.blackColor colorWithAlphaComponent:self.light ? 0.15 : 0.35] setFill];
  [[NSBezierPath bezierPathWithRoundedRect:NSOffsetRect(cap, 0, kKeyLip) xRadius:kKeyRadius yRadius:kKeyRadius] fill];
  [NSGraphicsContext restoreGraphicsState];
  [[self.mutedColor colorWithAlphaComponent:0.16] setFill];
  [face fill];
  face.lineWidth = 0.5;
  [[self.mutedColor colorWithAlphaComponent:0.35] setStroke];
  [face stroke];
  NSDictionary *attributes = Attributes(_labelFont, self.mutedColor);
  // Centered on its ink, not its line box: a symbol such as ⇥ sits high in the line.
  NSRect ink = [self.content.keyHint boundingRectWithSize:NSZeroSize options:NSStringDrawingUsesDeviceMetrics attributes:attributes];
  CGFloat baseline = NSMidY(cap) + NSMinY(ink) + NSHeight(ink) / 2;
  [self.content.keyHint drawAtPoint:NSMakePoint(NSMidX(cap) - NSMinX(ink) - NSWidth(ink) / 2, baseline - _labelFont.ascender) withAttributes:attributes];
}

- (void)drawProofAt:(CGFloat)top {
  CGFloat x = kProofLeft;
  // The line stays centered; marks sit in the space below it, so they come and
  // go without moving the text.
  CGFloat lineTop = top + kProofPad;
  NSDictionary *muted = Attributes(_proofFont, self.mutedColor);
  if (self.content.spelling) {
    [self.content.spelling drawAtPoint:NSMakePoint(x, TextTop(_proofFont, lineTop, kProofLine)) withAttributes:muted];
    lineTop += kProofLine;
  }
  CGFloat textTop = TextTop(_proofFont, lineTop, kProofLine);
  CGFloat markTop = lineTop + kProofLine + kMarkGap;
  if (self.content.keyHint) [self drawKeyHintAt:lineTop];
  if (self.content.replacedText) {
    NSMutableDictionary *struck = [muted mutableCopy];
    struck[NSStrikethroughStyleAttributeName] = @(NSUnderlineStyleSingle);
    [self.content.replacedText drawAtPoint:NSMakePoint(x, textTop) withAttributes:struck];
    x += [self widthOf:self.content.replacedText font:_proofFont];
    [kReplacedArrow drawAtPoint:NSMakePoint(x, textTop) withAttributes:muted];
    x += [self widthOf:kReplacedArrow font:_proofFont];
  }
  NSUInteger length = [self.content.segments componentsJoinedByString:@""].length;
  NSUInteger start = 0;
  // The pending reading, or a caret line when there is none, sits at the cursor.
  void (^drawCursor)(CGFloat *) = ^(CGFloat *at) {
    NSString *reading = self.content.pendingReading;
    if (reading.length) {
      [reading drawAtPoint:NSMakePoint(*at, textTop) withAttributes:muted];
      *at += [self widthOf:reading font:self->_proofFont];
    } else if (self.content.caret < length && self.content.activeSegment < 0) {
      [self.accentSoftColor setFill];
      NSRectFill(NSMakeRect(*at, lineTop + 1, 1, kProofLine - 2));
    }
  };
  if (self.content.caret == 0) drawCursor(&x);
  for (NSUInteger i = 0; i < self.content.segments.count; i++) {
    NSString *segment = self.content.segments[i];
    BOOL active = (NSInteger)i == self.content.activeSegment;
    NSDictionary *attributes = Attributes(_proofFont, active ? self.accentSoftColor : self.mutedColor);
    CGFloat left = x;
    NSUInteger split = self.content.caret > start && self.content.caret < start + segment.length ? self.content.caret - start : 0;
    if (split) {
      NSString *head = [segment substringToIndex:split];
      DrawPanelText(head, NSMakePoint(x, textTop), attributes);
      x += [self widthOf:head font:_proofFont];
      drawCursor(&x);
      NSString *tail = [segment substringFromIndex:split];
      DrawPanelText(tail, NSMakePoint(x, textTop), attributes);
      x += [self widthOf:tail font:_proofFont];
    } else {
      DrawPanelText(segment, NSMakePoint(x, textTop), attributes);
      x += [self widthOf:segment font:_proofFont];
    }
    NSColor *mark = active ? self.accentSoftColor
                    : [self.content.doubtful containsIndex:i] ? [self.accentSoftColor colorWithAlphaComponent:Colors::kDoubtMarkAlpha]
                                                              : nil;
    if (mark) {
      [mark setFill];
      NSRect line = NSMakeRect(left + kMarkInset, markTop, x - left - 2 * kMarkInset, kMarkHeight);
      [[NSBezierPath bezierPathWithRoundedRect:line xRadius:1 yRadius:1] fill];
    }
    start += segment.length;
    if (self.content.caret == start && start > 0) drawCursor(&x);
  }
}

- (void)drawCandidatesAt:(CGFloat)top width:(CGFloat)width {
  NSRect pill = NSOffsetRect(self.shownSelectionRect, 0, top);
  if (!NSIsEmptyRect(pill)) {
    BOOL chosen = self.content.selectedRow >= 0;
    [(chosen ? (self.content.excluding ? kDanger : Hex(self.theme.accent)) : [self.textColor colorWithAlphaComponent:Colors::kGuessAlpha]) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:kPillRadius yRadius:kPillRadius] fill];
  }
  std::vector<std::vector<CellBox>> cells = self.cells;
  for (NSUInteger r = 0; r < self.content.rows.count; r++) {
    CGFloat rowTop = top + kRowTop + r * (kCellHeight + kCellGap);
    BOOL labeled = (NSInteger)r == self.labeledRow;
    NSArray<NSString *> *row = self.content.rows[r];
    for (NSUInteger i = 0; i < row.count; i++) {
      CGFloat x = cells[r][i].left, cellTop = rowTop + cells[r][i].top;
      CGFloat textTop = TextTop(_candidateFont, cellTop + kCellTop, kCellLine);
      CGFloat labelTop = textTop + _candidateFont.ascender - _labelFont.ascender;  // share the baseline
      BOOL on = labeled && self.content.selectedRow >= 0 && (NSInteger)i == self.content.selection;  // on the accent
      if (!on && _hover.kind == PanelHit::kCandidate && _hover.row == (int)r && _hover.index == (int)i) {
        [[self.textColor colorWithAlphaComponent:Colors::kHoverAlpha] setFill];
        NSRect cell = NSMakeRect(x, cellTop, cells[r][i].width, kCellHeight);
        [[NSBezierPath bezierPathWithRoundedRect:cell xRadius:kPillRadius yRadius:kPillRadius] fill];
      }
      NSString *label = i < self.content.labels.length ? [self.content.labels substringWithRange:NSMakeRange(i, 1)] : @"";
      if (labeled) {
        [label drawAtPoint:NSMakePoint(x + kCellSide, labelTop)
            withAttributes:Attributes(_labelFont, on ? [NSColor colorWithWhite:1 alpha:0.72] : self.mutedColor)];
      }
      CGFloat textX = x + kCellSide + [self widthOf:@"6" font:_labelFont] + kLabelGap;
      NSColor *color = on ? NSColor.whiteColor : self.textColor;
      DrawPanelText(row[i], NSMakePoint(textX, textTop), Attributes(_candidateFont, color));
    }
  }
  if (self.content.tabs.count) [self drawTabsAt:top + RowsHeight(cells) width:width];
  CGFloat cellTop = top + kRowTop;  // the chevron and page label sit on the first row
  if (self.content.pageLabel && self.content.vertical) {  // no grid to unfold: ←→ turn the pages, so the label alone, under the column
    const CellBox &first = cells[0][0];
    CGFloat right = first.left + first.width - kCellSide, labelWidth = [self widthOf:self.content.pageLabel font:_pageFont];
    [self.content.pageLabel drawAtPoint:NSMakePoint(right - labelWidth, TextTop(_pageFont, top + RowsHeight(cells) - kRowBottom, kPageLine))
                         withAttributes:Attributes(_pageFont, self.mutedColor)];
  } else if (self.content.pageLabel) {
    CGFloat x = width - kChevronInset - kChevronWidth, middle = top + kChevronMiddle;
    CGFloat tip = self.content.expanded ? -kChevronHeight / 2 : kChevronHeight / 2;  // up or down
    NSBezierPath *chevron = [NSBezierPath bezierPath];
    [chevron moveToPoint:NSMakePoint(x, middle - tip)];
    [chevron lineToPoint:NSMakePoint(x + kChevronWidth / 2, middle + tip)];
    [chevron lineToPoint:NSMakePoint(x + kChevronWidth, middle - tip)];
    chevron.lineWidth = kChevronLine;
    chevron.lineCapStyle = NSLineCapStyleRound;
    chevron.lineJoinStyle = NSLineJoinStyleRound;
    [self.mutedColor setStroke];
    [chevron stroke];
    CGFloat labelWidth = [self widthOf:self.content.pageLabel font:_pageFont];
    CGFloat pageTop = TextTop(_pageFont, cellTop + kCellTop, kCellLine);
    [self.content.pageLabel drawAtPoint:NSMakePoint(x - kChevronGap - labelWidth, pageTop)
                         withAttributes:Attributes(_pageFont, self.mutedColor)];
  }
}

- (void)drawTabsAt:(CGFloat)top width:(CGFloat)width {
  auto fill = [self](NSRect rect, CGFloat radius, CGFloat alpha) {
    [[self.textColor colorWithAlphaComponent:alpha] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:radius yRadius:radius] fill];
  };
  int count = static_cast<int>(self.content.tabs.count), shown = static_cast<int>(self.content.tab);
  fill(NSMakeRect(kRowLeft, top, width - 2 * kRowLeft, kTabHeight), kPillRadius, Colors::kHoverAlpha);
  for (int i = 0; i < count; i++) {
    CellBox box = TabBox(i, count, static_cast<float>(width));
    BOOL hovered = _hover.kind == PanelHit::kCandidate && _hover.row == kTabRow && _hover.index == i;
    if (i == shown || hovered) {
      fill(NSInsetRect(NSMakeRect(box.left, top, box.width, kTabHeight), kTabInset, kTabInset), kPillRadius - kTabInset,
           i == shown ? Colors::kGuessAlpha : Colors::kHoverAlpha);
    }
    if (i > 0 && i != shown && i - 1 != shown) fill(NSMakeRect(box.left, top + (kTabHeight - kTabLine) / 2, 1, kTabLine), 0, Colors::kGuessAlpha);
    NSString *tab = self.content.tabs[i];
    [tab drawAtPoint:NSMakePoint(box.left + (box.width - [self widthOf:tab font:_proofFont]) / 2, TextTop(_proofFont, top, kTabHeight))
        withAttributes:Attributes(_proofFont, i == shown ? self.textColor : self.mutedColor)];
  }
}

- (void)drawSymbolKeyboardAt:(CGFloat)top {
  const ProjectKey::SymbolKeyboardLayout &layout = self.symbolLayout;
  NSColor *accent = Hex(self.theme.accent);
  NSColor *accentSoft = self.accentSoftColor;
  NSColor *textColor = self.textColor;
  NSColor *mutedColor = self.mutedColor;
  NSColor *hoverColor = [textColor colorWithAlphaComponent:Colors::kHoverAlpha];
  NSColor *keyFill = self.glass ? [textColor colorWithAlphaComponent:0.08]
                                : self.light ? Hex(0xffffff, 0.95) : Hex(0x2d3338, 0.92);
  NSColor *fnKeyFill = self.glass ? [textColor colorWithAlphaComponent:0.04]
                                  : self.light ? Hex(0xe7ebee, 0.90) : Hex(0x262b30, 0.85);
  NSColor *keyBorder = self.glass ? [NSColor.separatorColor colorWithAlphaComponent:0.6]
                                  : (self.light ? kLightLine : kLine);
  const CGFloat tabRadius = ProjectKey::SymbolMetrics::kTabRadius;
  const CGFloat keyRadius = ProjectKey::SymbolMetrics::kKeyRadius;

  // 0. Top centered drag handle pill (grab anywhere on top bar / empty header to move keyboard)
  {
    BOOL active = self.draggingSymbol || _hoverDrag;
    CGFloat cx = layout.dragRect.x + layout.dragRect.w / 2.0;
    CGFloat cy = top + layout.dragRect.y + ProjectKey::SymbolMetrics::kDragBarHeight / 2.0 + 1.0;
    CGFloat hw = ProjectKey::SymbolMetrics::kDragPillWidth / 2.0;
    CGFloat hh = ProjectKey::SymbolMetrics::kDragPillHeight / 2.0;
    NSRect pill = NSMakeRect(cx - hw, cy - hh, hw * 2.0, hh * 2.0);
    [(active ? textColor : [mutedColor colorWithAlphaComponent:0.55]) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:hh yRadius:hh] fill];
  }

  // 1. Category tabs
  for (const auto &tab : layout.tabs) {
    BOOL active = tab.index == self.content.symbolActiveTab;
    BOOL hovered = _hover.kind == PanelHit::kSymbolTab && _hover.index == tab.index;
    NSRect rect = NSMakeRect(tab.rect.x, top + tab.rect.y, tab.rect.w, tab.rect.h);
    if (active || hovered) {
      [(active ? accent : hoverColor) setFill];
      [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:tabRadius yRadius:tabRadius] fill];
    }
    NSString *label = [[NSString alloc] initWithBytes:tab.label.data() length:tab.label.size() encoding:NSUTF8StringEncoding] ?: @"";
    CGFloat w = WidthOf(label, _symbolTabFont);
    NSDictionary *attrs = Attributes(_symbolTabFont, active ? NSColor.whiteColor : hovered ? textColor : mutedColor);
    DrawPanelText(label, NSMakePoint(NSMinX(rect) + (NSWidth(rect) - w) / 2, TextTop(_symbolTabFont, NSMinY(rect), NSHeight(rect))), attrs);
  }

  // 2. Pin button
  {
    BOOL pinned = self.content.symbolPinned;
    BOOL hovered = _hover.kind == PanelHit::kSymbolPin;
    NSRect rect = NSMakeRect(layout.pinRect.x, top + layout.pinRect.y, layout.pinRect.w, layout.pinRect.h);
    if (pinned) {
      [[accent colorWithAlphaComponent:0.22] setFill];
      NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(rect, 0.5, 0.5) xRadius:tabRadius yRadius:tabRadius];
      [path fill];
      [accentSoft setStroke];
      path.lineWidth = 1.0;
      [path stroke];
    } else if (hovered) {
      [hoverColor setFill];
      [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:tabRadius yRadius:tabRadius] fill];
    }
    NSString *pinLabel = @"釘選";
    CGFloat w = WidthOf(pinLabel, _symbolKeyFont);
    NSDictionary *attrs = Attributes(_symbolKeyFont, pinned ? accentSoft : hovered ? textColor : mutedColor);
    DrawPanelText(pinLabel, NSMakePoint(NSMinX(rect) + (NSWidth(rect) - w) / 2, TextTop(_symbolKeyFont, NSMinY(rect), NSHeight(rect))), attrs);
  }

  // 3. Close button
  {
    BOOL hovered = _hover.kind == PanelHit::kSymbolClose;
    NSRect rect = NSMakeRect(layout.closeRect.x, top + layout.closeRect.y, layout.closeRect.w, layout.closeRect.h);
    if (hovered) {
      [hoverColor setFill];
      [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:tabRadius yRadius:tabRadius] fill];
    }
    NSString *closeLabel = @"✕";
    CGFloat w = WidthOf(closeLabel, _symbolTabFont);
    NSDictionary *attrs = Attributes(_symbolTabFont, hovered ? textColor : mutedColor);
    [closeLabel drawAtPoint:NSMakePoint(NSMinX(rect) + (NSWidth(rect) - w) / 2, TextTop(_symbolTabFont, NSMinY(rect), NSHeight(rect))) withAttributes:attrs];
  }

  // 4. 4-row ANSI keyboard
  for (const auto &item : layout.keys) {
    BOOL isSlot = item.kind == ProjectKey::SymbolKeyItem::Kind::kSlot;
    BOOL selected = isSlot && item.slot == self.content.symbolSelectedSlot;
    BOOL hovered = (isSlot && _hover.kind == PanelHit::kSymbolKey && _hover.index == item.slot) ||
                   (item.kind == ProjectKey::SymbolKeyItem::Kind::kTab && _hover.kind == PanelHit::kSymbolActionTab) ||
                   (item.kind == ProjectKey::SymbolKeyItem::Kind::kEnter && _hover.kind == PanelHit::kSymbolActionEnter) ||
                   (item.kind == ProjectKey::SymbolKeyItem::Kind::kBackspace && _hover.kind == PanelHit::kSymbolClose);
    NSString *sym = (isSlot && item.slot >= 0 && item.slot < (int)self.content.symbolKeys.count) ? self.content.symbolKeys[item.slot] : @"";
    BOOL emptySlot = isSlot && sym.length == 0;

    NSRect rect = NSMakeRect(item.rect.x, top + item.rect.y, item.rect.w, item.rect.h);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(rect, 0.5, 0.5) xRadius:keyRadius yRadius:keyRadius];
    [(selected ? accent : isSlot ? (emptySlot ? fnKeyFill : keyFill) : fnKeyFill) setFill];
    [path fill];
    if (!selected && hovered) {
      [hoverColor setFill];
      [path fill];
    }
    if (!selected) {
      [keyBorder setStroke];
      path.lineWidth = 1.0;
      [path stroke];
    }

    if (!item.legend.empty()) {
      NSString *legend = [[NSString alloc] initWithBytes:item.legend.data() length:item.legend.size() encoding:NSUTF8StringEncoding] ?: @"";
      NSDictionary *attrs = Attributes(_symbolKeyFont, selected ? [NSColor colorWithWhite:1 alpha:0.78] : mutedColor);
      [legend drawAtPoint:NSMakePoint(NSMinX(rect) + 4.5, TextTop(_symbolKeyFont, NSMinY(rect) + 1.5, 13.0)) withAttributes:attrs];
    }

    if (isSlot && sym.length > 0) {
      NSFont *font = _symbolGlyphFont;
      CGFloat maxW = NSWidth(rect) - 6.0;
      CGFloat w = WidthOf(sym, font);
      if (w > maxW) {
        font = _symbolSmallFont;
        w = WidthOf(sym, font);
      }
      NSDictionary *attrs = Attributes(font, selected ? NSColor.whiteColor : textColor);
      CGFloat symX = NSMinX(rect) + MAX(3.0, (NSWidth(rect) - MIN(w, maxW)) / 2.0 + 2.0);
      CGFloat symY = TextTop(font, NSMinY(rect) + 11.0, NSHeight(rect) - 12.0);
      if (w > maxW) {
        NSMutableParagraphStyle *style = [[NSMutableParagraphStyle alloc] init];
        style.lineBreakMode = NSLineBreakByTruncatingTail;
        NSMutableDictionary *trunc = [attrs mutableCopy];
        trunc[NSParagraphStyleAttributeName] = style;
        [sym drawInRect:NSMakeRect(symX, symY, maxW, NSHeight(rect) - 12.0) withAttributes:trunc];
      } else {
        DrawPanelText(sym, NSMakePoint(symX, symY), attrs);
      }
    }
  }
}

- (void)releaseCachedDisplay {
  [_slideTimer invalidate];
  _slideTimer = nil;
  _oldContent = nil;
  _cellsContent = nil;
  _symbolContent = nil;
  _cachedCells.clear();
  _cachedCells.shrink_to_fit();
}

@end

// Never the key window, so it hears of a click here rather than through its views' responder chain.
@interface PKClickablePanel : NSPanel
@property(nonatomic, copy) void (^pressed)(NSEvent *event);
@property(nonatomic, copy) void (^dragged)(NSEvent *event);
@property(nonatomic, copy) void (^released)(NSPoint location);
@property(nonatomic, copy) void (^wheeled)(NSEvent *event);
@end

@implementation PKClickablePanel

- (void)sendEvent:(NSEvent *)event {
  if (event.type == NSEventTypeLeftMouseDown && self.pressed) self.pressed(event);
  if (event.type == NSEventTypeLeftMouseDragged && self.dragged) self.dragged(event);
  if (event.type == NSEventTypeLeftMouseUp && self.released) self.released(event.locationInWindow);
  if (event.type == NSEventTypeScrollWheel && self.wheeled) self.wheeled(event);
  [super sendEvent:event];
}

@end

@implementation PKCandidatePanel {
  NSPanel *_panel;
  PKCandidateView *_view;
  NSRect _anchorRect;  // the text line rect this panel was anchored to
  NSRect _target;  // where the last show put the window, before any resize animation ends
  BOOL _aboveText;  // independent of the order of rows inside the window
  LineSide _lineSide;  // which side of a vertical line
  BOOL _hiding;     // fading out; a show before it ends fades back in
  NSUInteger _fades;  // counts fades, so a fade-out that ends after a show does not order the window out
  NSTimer *_morphTimer;  // resizes the window at _target, with the view's progress
  NSString *_announced;  // what VoiceOver last read of the selection; nil while typing or hidden
  CGFloat _scale;  // the size the container's corners were made for
  CGFloat _wheelRest;  // what the wheel or swipe moved short of a row
  NSUInteger _autoHideGeneration;
  BOOL _draggingSymbol;
  BOOL _swallowNextRelease;
  NSPoint _dragOffset;
  BOOL _hasSymbolDraggedOrigin;
  NSPoint _symbolDraggedOrigin;
}

+ (instancetype)shared {
  static PKCandidatePanel *shared;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    shared = [[PKCandidatePanel alloc] init];
  });
  return shared;
}

+ (instancetype)proof {
  static PKCandidatePanel *proof;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    proof = [[PKCandidatePanel alloc] init];
    proof->_view.isProof = YES;
  });
  return proof;
}

+ (instancetype)hint {
  static PKCandidatePanel *hint;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    hint = [[PKCandidatePanel alloc] init];
  });
  return hint;
}

- (void)setClicked:(void (^)(NSInteger, NSInteger))clicked {
  _clicked = [clicked copy];
  _panel.ignoresMouseEvents = !_clicked && !_symbolClicked;
}

- (void)setSymbolClicked:(void (^)(NSInteger, NSInteger))symbolClicked {
  _symbolClicked = [symbolClicked copy];
  _panel.ignoresMouseEvents = !_clicked && !_symbolClicked;
}

- (void)pressedEvent:(NSEvent *)event {
  if (_hiding) return;
  if ([_view isDragHandleAt:event.locationInWindow]) {
    if (_morphTimer) {
      [_morphTimer invalidate];
      _morphTimer = nil;
      _view.progress = 1;
      NSRect settled = NSMakeRect(_panel.frame.origin.x, _panel.frame.origin.y, _target.size.width, _target.size.height);
      [_panel setFrame:settled display:YES];
      [_panel invalidateShadow];
      _target = settled;
    }
    NSPoint screenPoint = NSEvent.mouseLocation;
    _draggingSymbol = YES;
    _swallowNextRelease = YES;
    _view.draggingSymbol = YES;
    _dragOffset = NSMakePoint(screenPoint.x - _panel.frame.origin.x, screenPoint.y - _panel.frame.origin.y);
    [NSCursor.closedHandCursor set];
    _view.needsDisplay = YES;
  } else {
    _swallowNextRelease = NO;
  }
}

- (void)draggedEvent:(NSEvent *)event {
  (void)event;
  if (!_draggingSymbol || _hiding) return;
  NSPoint screenPoint = NSEvent.mouseLocation;
  NSPoint origin = NSMakePoint(screenPoint.x - _dragOffset.x, screenPoint.y - _dragOffset.y);
  _hasSymbolDraggedOrigin = YES;
  _symbolDraggedOrigin = origin;
  [_panel setFrameOrigin:origin];
  _target.origin = origin;
  [PKModeIndicator.shared avoid:_panel.frame];
  if (self == PKCandidatePanel.shared && PKCandidatePanel.proof.isVisible) {
    PKCandidatePanel *proof = PKCandidatePanel.proof;
    NSSize pSize = proof->_panel.frame.size;
    CGFloat py = _aboveText ? NSMaxY(_target) + kProofWindowGap : NSMinY(_target) - kProofWindowGap - pSize.height;
    proof->_target = NSMakeRect(NSMinX(_target), py, pSize.width, pSize.height);
    [proof->_panel setFrameOrigin:proof->_target.origin];
    [PKModeIndicator.shared avoid:proof->_target];
  }
}

- (void)releasedAt:(NSPoint)location {
  if (_draggingSymbol || _swallowNextRelease) {
    _draggingSymbol = NO;
    _swallowNextRelease = NO;
    _view.draggingSymbol = NO;
    [([_view isDragHandleAt:location] ? NSCursor.openHandCursor : NSCursor.arrowCursor) set];
    _view.needsDisplay = YES;
    return;
  }
  if (_hiding) return;
  PanelHit hit = [_view hitAt:location];
  if (hit.kind >= PanelHit::kSymbolTab && hit.kind <= PanelHit::kSymbolActionEnter) {
    if (self.symbolClicked) self.symbolClicked(static_cast<NSInteger>(hit.kind), hit.index);
    return;
  }
  if (!self.clicked) return;
  if (hit.kind == PanelHit::kCandidate) self.clicked(hit.row, hit.index);
  if (hit.kind == PanelHit::kChevron) self.clicked(-1, -1);
}

// Down the list as the system scrolls a document, so natural scrolling holds here too.
- (void)wheeled:(NSEvent *)event {
  if (_hiding || !self.clicked || !self.scrolled) return;
  if (event.momentumPhase != NSEventPhaseNone) return;  // a flick's coasting would run on past the row it aimed at
  if (event.phase == NSEventPhaseBegan) _wheelRest = 0;
  CGFloat step = event.hasPreciseScrollingDeltas ? 24 : 1;  // points from a trackpad, lines from a wheel
  _wheelRest -= event.scrollingDeltaY;
  NSInteger rows = static_cast<NSInteger>(_wheelRest / step);
  if (rows == 0) return;
  _wheelRest -= rows * step;
  if (self.scrolled(rows) && event.hasPreciseScrollingDeltas) {
    [NSHapticFeedbackManager.defaultPerformer performFeedbackPattern:NSHapticFeedbackPatternGeneric
                                                     performanceTime:NSHapticFeedbackPerformanceTimeNow];
  }
}

- (instancetype)init {
  if ((self = [super init])) {
    PKClickablePanel *clickable = [PKClickablePanel alloc];
    __weak PKCandidatePanel *weakSelf = self;
    _panel = clickable = [clickable initWithContentRect:NSZeroRect
                                        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                          backing:NSBackingStoreBuffered
                                            defer:YES];
    _panel.level = NSPopUpMenuWindowLevel + 1;
    _panel.opaque = NO;
    _panel.backgroundColor = NSColor.clearColor;
    _panel.hasShadow = YES;
    _panel.ignoresMouseEvents = YES;
    clickable.pressed = ^(NSEvent *event) {
      [weakSelf pressedEvent:event];
    };
    clickable.dragged = ^(NSEvent *event) {
      [weakSelf draggedEvent:event];
    };
    clickable.released = ^(NSPoint location) {
      [weakSelf releasedAt:location];
    };
    clickable.wheeled = ^(NSEvent *event) {
      [weakSelf wheeled:event];
    };
    // "Hide Others" in the app being typed into hides this background process too.
    _panel.canHide = NO;
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _view = [[PKCandidateView alloc] initWithFrame:NSZeroRect];
    _panel.contentView = _view;
  }
  return self;
}

- (void)useCurrentAppearanceFor:(PKPanelContent *)content {
  BOOL glass = UsesGlass(), light = !glass && UsesLight();
  CGFloat scale = ScaleFor(content, _view.isProof);
  Colors::Theme theme = CurrentTheme();
  if (light != _view.light || theme != _view.theme) {
    _view.light = light;
    _view.theme = theme;
    _view.needsDisplay = YES;
  }
  if (glass != _view.glass || scale != _scale) {
    _view.glass = glass;
    _scale = scale;
    [_view removeFromSuperview];
    _panel.contentView = Container(_view, glass, kRadius * scale);
    if (!NSIsEmptyRect(_view.frame)) [_view setFrameSize:_view.frame.size];
    _view.needsDisplay = YES;
  }
}

- (void)show:(PKPanelContent *)content beside:(PKCandidatePanel *)panel {
  NSUInteger generation = ++_autoHideGeneration;
  [self useCurrentAppearanceFor:content];
  _view.content = content;
  NSSize size = [_view fittingSize];
  NSRect next = panel->_target;
  CGFloat y = panel->_aboveText ? NSMaxY(next) + kHintGap : NSMinY(next) - kHintGap - size.height;
  CGFloat x = panel->_lineSide == LineSide::kLeft ? NSMaxX(next) - size.width : NSMinX(next);
  _target = NSMakeRect(x, y, size.width, size.height);
  [_panel setFrame:_target display:NO];
  [_panel invalidateShadow];
  _view.needsDisplay = YES;
  [self orderFront];
  if (content.transient) {
    constexpr CGFloat kHold = (kBadgeFadeInMs + kBadgeHoldMs) / 1000.0;
    __weak PKCandidatePanel *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kHold * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      PKCandidatePanel *strongSelf = weakSelf;
      if (strongSelf && strongSelf->_autoHideGeneration == generation) {
        [strongSelf hideWithDuration:kBadgeFadeOutMs / 1000.0];
      }
    });
  }
}

- (void)orderFront {
  BOOL appearing = !self.isVisible;
  _hiding = NO;
  if (!appearing) {
    [_panel orderFront:nil];
    return;
  }
  _fades++;
  if (ReducesMotion()) {
    _panel.alphaValue = 1;
    [_panel orderFront:nil];
    return;
  }
  if (!_panel.visible) _panel.alphaValue = 0;  // else it is fading out, and turns back from where it is
  [_panel orderFront:nil];
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
    context.duration = kWindowFadeDuration;
    self->_panel.animator.alphaValue = 1;
  }];
}

// A caret/line rect from IMK has positive height and a real screen origin; apps with no
// focused text field (e.g. Chrome right after window activation, or LINE before layout settles)
// report NSZeroRect or (0, 0).
static BOOL HasValidLineRect(NSRect lineRect) {
  return NSHeight(lineRect) > 0 && !NSEqualPoints(lineRect.origin, NSZeroPoint);
}

// The visible frame of the screen the text is on.
static NSRect VisibleFrame(NSRect lineRect) {
  NSScreen *screen = NSScreen.mainScreen;
  for (NSScreen *candidate in NSScreen.screens) {
    if (NSPointInRect(lineRect.origin, candidate.frame)) screen = candidate;
  }
  return screen.visibleFrame;
}

// Reserve space for a full page and the optional proof even on a short last page.
// Only placement uses the reserve. The visible window still fits its contents.
static CGFloat PlacementHeight(PKPanelContent *content, CGFloat actual) {
  if (content.symbolTabs.count > 0) return actual;
  CGFloat scale = ScaleFor(content, NO);
  CGFloat proofScale = ScaleFor(content, YES);
  CGFloat rows = FullPageHeight(content.vertical, content.columns, scale);
  CGFloat proof = ProofRowHeight(content.spelling != nil);
  CGFloat reserve = rows + kProofWindowGap + ceil(proof * proofScale);
  return MAX(actual, reserve);
}

static BOOL PlaceAbove(NSRect line, NSRect visible, CGFloat height) {
  CGFloat below = NSMinY(line) - kGapToText;
  CGFloat upper = NSMaxY(line) + kGapToText;
  CGFloat room = below - NSMinY(visible);
  return room < height && NSMaxY(visible) - upper > room;
}

// The side of a vertical line that has room for `width`; kNone for horizontal writing.
static LineSide VerticalLineSide(BOOL verticalText, NSRect line, CGFloat width) {
  if (!verticalText) return LineSide::kNone;
  NSRect visible = VisibleFrame(line);
  return SideOfLine(NSMaxX(visible) - NSMaxX(line) - kGapToText, NSMinX(line) - kGapToText - NSMinX(visible),
                    ceil(width));
}

static CGFloat BesideX(LineSide side, NSRect line, CGFloat width) {
  return side == LineSide::kLeft ? NSMinX(line) - kGapToText - width : NSMaxX(line) + kGapToText;
}

- (void)show:(PKPanelContent *)rows proof:(PKPanelContent *)proof below:(NSRect)lineRect {
  PKCandidatePanel *window = PKCandidatePanel.proof;
  [window useCurrentAppearanceFor:proof];
  window->_view.content = proof;
  NSSize size = [window->_view fittingSize];
  NSRect visible = VisibleFrame(lineRect);
  if (rows) {
    [self show:rows below:lineRect proofSize:size];
  } else {
    [self hide];
  }
  LineSide side = rows ? _lineSide : VerticalLineSide(proof.verticalText, lineRect, size.width);
  BOOL above = rows ? _aboveText
                    : side == LineSide::kNone && PlaceAbove(lineRect, visible, PlacementHeight(proof, size.height));
  CGFloat y = above ? NSMaxY(lineRect) + kGapToText : NSMinY(lineRect) - kGapToText - size.height;
  if (side != LineSide::kNone) y = MAX(NSMinY(visible), MIN(NSMaxY(lineRect), NSMaxY(visible)) - size.height);
  if (rows) y = above ? NSMaxY(_target) + kProofWindowGap : NSMinY(_target) - kProofWindowGap - size.height;
  CGFloat x = rows ? NSMinX(_target) : MAX(NSMinX(visible), MIN(NSMinX(lineRect) - kAnchorInset, NSMaxX(visible) - size.width));
  if (side != LineSide::kNone && !(rows && _hasSymbolDraggedOrigin)) x = BesideX(side, lineRect, size.width);
  window->_lineSide = side;
  window->_aboveText = above;
  window->_anchorRect = lineRect;
  window->_target = NSMakeRect(x, y, size.width, size.height);
  [PKModeIndicator.shared avoid:window->_target];
  [window->_panel setFrame:window->_target display:NO];
  [window->_panel invalidateShadow];
  window->_view.needsDisplay = YES;
  [window orderFront];
}

- (void)show:(PKPanelContent *)content below:(NSRect)lineRect {
  [self show:content below:lineRect proofSize:NSZeroSize];
}

// Include the separate proof window when checking available space.
- (void)show:(PKPanelContent *)content below:(NSRect)lineRect proofSize:(NSSize)proofSize {
  [self useCurrentAppearanceFor:content];
  // A deferred layout correction reuses the displayed content. Snap to the corrected
  // caret even when both coordinates look valid. New edits still animate normally.
  PKPanelContent *old = _view.content;
  BOOL animate = old != content && self.isVisible && HasValidLineRect(_anchorRect) &&
                 HasValidLineRect(lineRect) && !ReducesMotion();
  NSRect from = _panel.frame;
  BOOL oldProofBelow = _view.proofBelow;
  CGFloat oldRowTop = _view.shownRowTop;
  _view.content = content;
  NSSize size = [_view fittingSize];
  NSRect visible = VisibleFrame(lineRect);
  CGFloat extra = proofSize.height > 0 ? proofSize.height + kProofWindowGap : 0;
  CGFloat needed = PlacementHeight(content, size.height + extra);
  // As above or below, the side holds what the window grows into: the unfolded grid.
  CGFloat grid = content.vertical || content.symbolTabs.count > 0
                     ? 0
                     : (GridRight(static_cast<float>(ColumnWidth()), static_cast<int>(content.columns)) + _view.tailWidth) * ScaleFor(content, _view.isProof);
  LineSide side = VerticalLineSide(content.verticalText, lineRect, MAX(MAX(size.width, proofSize.width), grid));
  BOOL sideChanged = side != _lineSide;
  _lineSide = side;
  _aboveText = side == LineSide::kNone && PlaceAbove(lineRect, visible, needed);
  CGFloat edge = _aboveText ? NSMaxY(lineRect) + kGapToText : NSMinY(lineRect) - kGapToText;
  int fullPage = FullPageHeight(content.vertical, content.columns, ScaleFor(content, _view.isProof));
  BOOL pagedColumn = content.vertical && content.pageLabel != nil;
  CGFloat top = edge - CandidateTopOffset(_aboveText, pagedColumn, fullPage, size.height);
  NSRect frame = NSMakeRect(NSMinX(lineRect) - kAnchorInset, top - size.height, size.width, size.height);
  _view.proofBelow = YES;
  if (content.symbolTabs.count > 0 && _hasSymbolDraggedOrigin) {
    frame.origin = _symbolDraggedOrigin;
  } else {
    if (content.symbolTabs.count == 0) {
      _hasSymbolDraggedOrigin = NO;
      _draggingSymbol = NO;
      _view.draggingSymbol = NO;
    }
    frame.origin.x = MAX(NSMinX(visible), MIN(NSMinX(frame), NSMaxX(visible) - MAX(size.width, proofSize.width)));
    if (side != LineSide::kNone) {
      CGFloat highest = MIN(NSMaxY(lineRect), NSMaxY(visible));
      frame.origin.x = BesideX(side, lineRect, size.width);
      frame.origin.y = MAX(highest, NSMinY(visible) + needed) - size.height;
    }
  }
  // Snap the anchor immediately, but animate size and selection in local coordinates.
  // The proof is already at its final position, so keep its adjoining edge fixed.
  BOOL pinMaxY = !_aboveText || pagedColumn;
  // The edge facing a vertical line stays put; a change of side does not glide across the line.
  animate = animate && !sideChanged;
  from.origin.x = side == LineSide::kLeft ? NSMaxX(frame) - NSWidth(from) : NSMinX(frame);
  if (proofSize.height > 0) from.size.height = NSHeight(frame);
  from.origin.y = pinMaxY ? NSMaxY(frame) - NSHeight(from) : NSMinY(frame);
  _anchorRect = lineRect;
  _target = frame;
  [PKModeIndicator.shared avoid:frame];  // both sit under the caret
  // A post-layout correction must not cancel a selection slide already in progress.
  if (old != content || !self.isVisible) [_view moveSelectionAnimated:animate];
  [_morphTimer invalidate];
  _morphTimer = nil;
  const PanelResize<CGFloat> resize{{NSMinX(frame), NSMinY(frame), size.width, size.height}, {NSMinX(from), NSMinY(from), NSWidth(from), NSHeight(from)}, pinMaxY};
  if (animate && (resize.changes() || oldRowTop != _view.rowTop || old.showsProof != content.showsProof || oldProofBelow != _view.proofBelow)) {
    const auto initial = resize.at(0);
    [_panel setFrame:NSMakeRect(initial.x, initial.y, initial.width, initial.height) display:NO];
    [_view morphFrom:old proofBelow:oldProofBelow rowTop:oldRowTop];
    NSTimeInterval start = NSDate.timeIntervalSinceReferenceDate;
    __weak PKCandidatePanel *weakSelf = self;
    _morphTimer = [NSTimer timerWithTimeInterval:1.0 / 120 repeats:YES block:^(NSTimer *timer) {
      PKCandidatePanel *panel = weakSelf;
      CGFloat t = MIN(1, (NSDate.timeIntervalSinceReferenceDate - start) / kResizeDuration);
      if (!panel || t >= 1) [timer invalidate];
      if (!panel) return;
      CGFloat e = Ease(t);
      const auto bounds = resize.at(e);
      [panel->_panel setFrame:NSMakeRect(bounds.x, bounds.y, bounds.width, bounds.height) display:YES];
      panel->_view.progress = e;
      if (t >= 1) {
        [panel->_panel invalidateShadow];
        panel->_morphTimer = nil;
      }
    }];
    [NSRunLoop.currentRunLoop addTimer:_morphTimer forMode:NSRunLoopCommonModes];
  } else {
    _view.progress = 1;
    [_panel setFrame:frame display:NO];
    [_panel invalidateShadow];
  }
  _view.needsDisplay = YES;
  [self orderFront];
  [self announceSelection];
}

// VoiceOver follows the focus, which stays in the app being typed into, and this panel never
// becomes key: an announcement reads the selected candidate and its place in the row instead.
- (void)announceSelection {
  PKPanelContent *content = _view.content;
  NSString *text = nil;
  if (content.symbolTabs.count > 0 && content.symbolSelectedSlot >= 0 && content.symbolSelectedSlot < (NSInteger)content.symbolKeys.count) {
    NSString *sym = content.symbolKeys[content.symbolSelectedSlot];
    if (sym.length > 0) {
      if (content.symbolActiveTab >= 0 && content.symbolActiveTab < (NSInteger)content.symbolTabs.count) {
        text = [NSString stringWithFormat:@"%@，%@", sym, content.symbolTabs[content.symbolActiveTab]];
      } else {
        text = sym;
      }
    }
  } else if (content.selectedRow >= 0 && content.selectedRow < (NSInteger)content.rows.count) {
    NSArray<NSString *> *row = content.rows[content.selectedRow];
    if (content.selection >= 0 && content.selection < (NSInteger)row.count) {
      text = [NSString stringWithFormat:@"%@，%ld/%lu", row[content.selection], (long)content.selection + 1, (unsigned long)row.count];
    }
  }
  BOOL changed = text && ![text isEqualToString:_announced];
  _announced = text;
  if (!changed) return;
  NSAccessibilityPostNotificationWithUserInfo(_panel, NSAccessibilityAnnouncementRequestedNotification, @{
    NSAccessibilityAnnouncementKey : text,
    NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh),
  });
}

- (void)releaseBackingStore {
  [_morphTimer invalidate];
  _morphTimer = nil;
  [_panel orderOut:nil];
  // Shrink hidden buffered panels so macOS releases their Retina IOSurface backing stores.
  NSRect frame = _panel.frame;
  if (NSWidth(frame) > 1 || NSHeight(frame) > 1) {
    [_panel setFrame:NSMakeRect(NSMinX(frame), NSMinY(frame), 1, 1) display:NO];
  }
  [_view releaseCachedDisplay];
}

- (void)hideWithDuration:(NSTimeInterval)duration {
  ++_autoHideGeneration;
  _draggingSymbol = NO;
  _swallowNextRelease = NO;
  _view.draggingSymbol = NO;
  _hasSymbolDraggedOrigin = NO;
  if (!self.isVisible) return;
  _announced = nil;
  _hiding = YES;
  NSUInteger fade = ++_fades;
  if (ReducesMotion()) {
    [self releaseBackingStore];
    return;
  }
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
    context.duration = duration;
    self->_panel.animator.alphaValue = 0;
  } completionHandler:^{
    if (self->_fades == fade) [self releaseBackingStore];
  }];
}

- (void)hide {
  [self hideWithDuration:kWindowFadeDuration];
}

- (NSRect)frame {
  return _panel.frame;
}

- (BOOL)isVisible {
  return _panel.visible && !_hiding;
}

- (PKPanelContent *)content {
  return _view.content;
}

+ (NSInteger)columnsSpannedBy:(NSString *)candidate {
  return Span(candidate);
}

+ (NSData *)pngForContent:(PKPanelContent *)content proofBelow:(BOOL)proofBelow {
  PKCandidateView *view = [[PKCandidateView alloc] initWithFrame:NSZeroRect];
  view.content = content;
  view.proofBelow = proofBelow;
  view.light = UsesLight();  // Liquid Glass needs a window; a picture of it is drawn dark
  view.theme = CurrentTheme();
  [view moveSelectionAnimated:NO];
  NSSize size = [view fittingSize];
  view.frame = NSMakeRect(0, 0, size.width, size.height);
  NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                  pixelsWide:(NSInteger)size.width * 2
                                                                  pixelsHigh:(NSInteger)size.height * 2
                                                               bitsPerSample:8
                                                             samplesPerPixel:4
                                                                    hasAlpha:YES
                                                                    isPlanar:NO
                                                              colorSpaceName:NSDeviceRGBColorSpace
                                                                 bytesPerRow:0
                                                                bitsPerPixel:0];
  rep.size = view.bounds.size;  // the unscaled bounds drawn into the frame's pixels, as the window shows them
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
  return [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
}

@end

@interface PKCandidatePanel (Frame)
- (NSRect)frame;
@end

// Dictation's bars (DictationView), drawn in the badge's text color.
@interface PKVoiceBars : NSView
@property(nonatomic, copy) NSArray<NSNumber *> *levels;
@property(nonatomic, strong) NSColor *color;
@end

@implementation PKVoiceBars

- (BOOL)isFlipped {
  return YES;
}

- (void)drawRect:(NSRect)dirtyRect {
  [self.color setFill];
  CGFloat x = 0, middle = NSHeight(self.bounds) / 2;
  for (NSNumber *level in self.levels) {
    CGFloat height = kBarMin + (kBarMax - kBarMin) * level.doubleValue;
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x, middle - height / 2, kBarWidth, height) xRadius:kBarWidth / 2 yRadius:kBarWidth / 2] fill];
    x += kBarWidth + kBarGap;
  }
}

@end

// A mode (ModeGlyph) as the Windows badge draws it: the glyph knocked out of a theme-colored fill of
// the left half (半形) or all of it (全形), so the backdrop shows through, and in the theme color past the fill.
@interface PKModeGlyphView : NSView
@property(nonatomic, copy) NSString *glyph;
@property(nonatomic) CGFloat fillFraction;
@property(nonatomic) NSColor *color;
@end

@implementation PKModeGlyphView

- (void)drawRect:(NSRect)dirtyRect {
  if (self.glyph.length == 0) return;
  NSRect bounds = self.bounds;
  CGFloat size = ([self.glyph isEqualToString:@"A"] || [self.glyph isEqualToString:@"a"]) ? 18 : 17.5;
  NSFont *font = [NSFont fontWithName:@"PingFang TC Semibold" size:size] ?: [NSFont boldSystemFontOfSize:size];
  // The glyph's outline, centered: text drawn with a knockout erases past the clip, a path does not.
  CTFontRef ctFont = (__bridge CTFontRef)font;
  UniChar character = [self.glyph characterAtIndex:0];
  CGGlyph index = 0;
  CTFontGetGlyphsForCharacters(ctFont, &character, &index, 1);
  CGPathRef outline = CTFontCreatePathForGlyph(ctFont, index, nullptr);
  if (!outline) return;
  CGRect box = CGPathGetPathBoundingBox(outline);
  CGAffineTransform center = CGAffineTransformMakeTranslation(NSMidX(bounds) - CGRectGetMidX(box), NSMidY(bounds) - CGRectGetMidY(box));
  CGPathRef glyph = CGPathCreateCopyByTransformingPath(outline, &center);
  CGPathRelease(outline);
  CGFloat split = NSWidth(bounds) * self.fillFraction;
  CGContextRef context = NSGraphicsContext.currentContext.CGContext;
  [[NSBezierPath bezierPathWithRoundedRect:bounds xRadius:kPillRadius yRadius:kPillRadius] addClip];
  CGContextSetFillColorWithColor(context, self.color.CGColor);
  CGContextSaveGState(context);
  CGContextClipToRect(context, CGRectMake(split, 0, NSWidth(bounds) - split, NSHeight(bounds)));
  CGContextAddPath(context, glyph);
  CGContextFillPath(context);
  CGContextRestoreGState(context);
  CGContextClipToRect(context, CGRectMake(0, 0, split, NSHeight(bounds)));
  CGContextFillRect(context, bounds);
  CGContextSetBlendMode(context, kCGBlendModeClear);
  CGContextAddPath(context, glyph);
  CGContextFillPath(context);
  CGPathRelease(glyph);
}

@end

@implementation PKModeIndicator {
  NSPanel *_panel;
  NSView *_labelHost;
  NSTextField *_label;
  PKModeGlyphView *_mode;
  PKVoiceBars *_bars;
  NSUInteger _generation, _recoveryGeneration;
  BOOL _glass;
  BOOL _dictating;  // showing dictation, which stays until hideDictation
  LineSide _lineSide;  // which side of a vertical line
  NSString *_said;  // dictation's state as VoiceOver last heard it
}

+ (instancetype)shared {
  static PKModeIndicator *shared;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    shared = [[PKModeIndicator alloc] init];
  });
  return shared;
}

- (instancetype)init {
  if ((self = [super init])) {
    _panel = [[NSPanel alloc] initWithContentRect:NSZeroRect
                                        styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                          backing:NSBackingStoreBuffered
                                            defer:YES];
    _panel.level = NSPopUpMenuWindowLevel + 1;
    _panel.opaque = NO;
    _panel.backgroundColor = NSColor.clearColor;
    _panel.hasShadow = YES;
    _panel.ignoresMouseEvents = YES;
    _panel.canHide = NO;
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _labelHost = [[NSView alloc] init];
    _labelHost.wantsLayer = YES;
    _labelHost.layer.cornerRadius = kPillRadius;
    _label = [NSTextField labelWithString:@""];
    _label.font = [NSFont fontWithName:@"PingFang TC Medium" size:15] ?: [NSFont systemFontOfSize:15 weight:NSFontWeightMedium];
    _label.alignment = NSTextAlignmentCenter;
    _label.wantsLayer = YES;  // to breathe
    [_labelHost addSubview:_label];
    _bars = [[PKVoiceBars alloc] init];
    [_labelHost addSubview:_bars];
    _mode = [[PKModeGlyphView alloc] init];
    [_labelHost addSubview:_mode];
    _panel.contentView = _labelHost;
  }
  return self;
}

// The badge's frame moved beside `rect` when it overlaps it: right of it, or
// left when the screen ends. Both hang from the text, so their tops already line up.
// `side` is the side of a vertical line the badge stands on: it moves further from the line, not onto it.
static NSRect Beside(NSRect badge, NSRect rect, LineSide side) {
  if (!NSIntersectsRect(badge, rect)) return badge;
  NSScreen *screen = NSScreen.mainScreen;
  for (NSScreen *candidate in NSScreen.screens) {
    if (NSIntersectsRect(rect, candidate.frame)) screen = candidate;
  }
  CGFloat left = NSMinX(rect) - kGapToText - NSWidth(badge), right = NSMaxX(rect) + kGapToText;
  if (side == LineSide::kLeft) badge.origin.x = left >= NSMinX(screen.visibleFrame) ? left : right;
  else badge.origin.x = right + NSWidth(badge) <= NSMaxX(screen.visibleFrame) ? right : left;
  return badge;
}

- (void)avoid:(NSRect)rect {
  if (_panel.visible) [_panel setFrame:Beside(_panel.frame, rect, _lineSide) display:NO];
}

// After ABC takes over, the last IMK caret may belong to a different app.
// Use only window geometry, without asking for Accessibility access.
static NSRect FrontWindowFrame() {
  pid_t pid = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
  NSArray *windows = CFBridgingRelease(CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
  for (NSDictionary *window in windows) {
    if ([window[(id)kCGWindowOwnerPID] intValue] != pid || [window[(id)kCGWindowLayer] intValue] != 0) continue;
    CGRect rect;
    if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)window[(id)kCGWindowBounds], &rect) ||
        CGRectIsEmpty(rect)) continue;
    rect.origin.y = NSMaxY(NSScreen.screens.firstObject.frame) - CGRectGetMaxY(rect);
    return rect;
  }
  return NSZeroRect;
}

static NSRect RecoveryFrame(NSRect window, CGFloat width, CGFloat height) {
  NSPoint center = NSMakePoint(NSMidX(window), NSMidY(window));
  NSRect visible = NSIsEmptyRect(window) ? NSScreen.mainScreen.visibleFrame : VisibleFrame((NSRect){center, NSZeroSize});
  NSRect area = NSIntersectionRect(window, visible);
  if (NSIsEmptyRect(area)) area = visible;
  CGFloat x = round(NSMidX(area) - width / 2);
  // Stay outside small dialogs. In a large editor, leave the bottom rows clear for typing.
  CGFloat y = NSMinY(area) - height - 8;
  if (NSHeight(area) > NSHeight(visible) / 2) y = NSMinY(area) + NSHeight(area) / 4;
  else if (y < NSMinY(visible)) y = NSMaxY(area) + 8;
  return NSMakeRect(MAX(NSMinX(visible), MIN(x, NSMaxX(visible) - width)),
                    MAX(NSMinY(visible), MIN(round(y), NSMaxY(visible) - height)), width, height);
}

// Styles the badge, lays out the label after the bars (levels, none when empty), and places it under the line.
- (void)setLabel:(NSString *)label
          levels:(NSArray<NSNumber *> *)levels
           below:(NSRect)lineRect
    verticalText:(BOOL)verticalText {
  constexpr CGFloat kSide = kBadgeSide;
  BOOL glass = UsesGlass(), light = !glass && UsesLight();
  _labelHost.layer.backgroundColor = glass ? nil : (light ? kLightBackground : kBackground).CGColor;
  _labelHost.layer.borderColor = glass ? nil : (light ? kLightEdge : kEdge).CGColor;
  _labelHost.layer.borderWidth = glass ? 0 : 0.5;
  _label.textColor = glass ? NSColor.labelColor : light ? kLightText : kText;
  if (glass != _glass) {
    _glass = glass;
    [_labelHost removeFromSuperview];
    _panel.contentView = Container(_labelHost, glass, kPillRadius);
  }
  std::optional<ProjectKey::ModeGlyph> mode = levels.count ? std::nullopt : ProjectKey::ModeGlyphOf(label.UTF8String ?: "");
  _mode.hidden = !mode;
  _label.hidden = mode.has_value();
  if (mode) {
    NSInteger choice = [PKDefaults() integerForKey:PKBadgeColorKey];
    Colors::Theme theme = choice == Colors::kFollowTheme ? CurrentTheme() : ThemeFrom(PKBadgeColorKey, PKCustomBadgeColorKey);
    _mode.glyph = @(mode->glyph.c_str());
    _mode.fillFraction = mode->fill;
    _mode.color = choice == Colors::kMonochrome ? _label.textColor : Hex(UsesLight() ? theme.lightAccentSoft : theme.accentSoft);
    _mode.frame = NSMakeRect(0, 0, kSide, kSide);
    _mode.needsDisplay = YES;
  }
  _label.stringValue = label;
  [_label sizeToFit];
  CGFloat labelWidth = label.length && !mode ? NSWidth(_label.frame) : 0;
  CGFloat content = levels.count ? DictationWidth(true, labelWidth) : labelWidth;
  CGFloat width = mode ? kSide : MAX(kSide, content + 2 * kCellSide);
  CGFloat left = (width - content) / 2;
  _bars.hidden = levels.count == 0;
  _bars.levels = levels;
  _bars.color = _label.textColor;
  _bars.frame = NSMakeRect(left, 0, kBarsWidth, kSide);
  _bars.needsDisplay = YES;
  CGFloat labelLeft = levels.count ? left + kBarsWidth + kBarLabelGap : 0;
  _label.frame = NSMakeRect(labelLeft, (kSide - NSHeight(_label.frame)) / 2, levels.count ? labelWidth : width, NSHeight(_label.frame));
  NSRect frame;
  _lineSide = HasValidLineRect(lineRect) ? VerticalLineSide(verticalText, lineRect, width) : LineSide::kNone;
  if (_lineSide != LineSide::kNone) {
    NSRect visible = VisibleFrame(lineRect);
    frame = NSMakeRect(BesideX(_lineSide, lineRect, width),
                       MAX(NSMinY(visible), MIN(NSMaxY(lineRect), NSMaxY(visible)) - kSide), width, kSide);
  } else if (HasValidLineRect(lineRect)) {
    frame = NSMakeRect(NSMinX(lineRect), NSMinY(lineRect) - kGapToText - kSide, width, kSide);
    NSScreen *screen = NSScreen.mainScreen;
    for (NSScreen *candidate in NSScreen.screens) {
      if (NSPointInRect(lineRect.origin, candidate.frame)) screen = candidate;
    }
    if (NSMinY(frame) < NSMinY(screen.visibleFrame)) frame.origin.y = NSMaxY(lineRect) + kGapToText;
  } else {
    NSScreen *screen = NSScreen.mainScreen ?: NSScreen.screens.firstObject;
    NSRect visible = screen ? screen.visibleFrame : NSMakeRect(0, 0, 800, 600);
    frame = NSMakeRect(round(NSMidX(visible) - width / 2), NSMinY(visible) + 48, width, kSide);
  }
  if (PKCandidatePanel.shared.visible) frame = Beside(frame, PKCandidatePanel.shared.frame, _lineSide);
  if (PKCandidatePanel.proof.visible) frame = Beside(frame, PKCandidatePanel.proof.frame, _lineSide);
  [_panel setFrame:frame display:YES];
}

// A zero hold keeps the badge visible until explicitly dismissed.
- (void)fadeInFor:(NSTimeInterval)hold {
  constexpr CGFloat kFadeIn = kBadgeFadeInMs / 1000.0;
  BOOL still = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
  NSUInteger generation = ++_generation;
  _panel.alphaValue = still ? 1 : 0;
  [_panel orderFront:nil];
  if (!still) {
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
      context.duration = kFadeIn;
      self->_panel.animator.alphaValue = 1;
    }];
  }
  if (hold == 0) return;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((kFadeIn + hold) * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    if (generation == self->_generation) [self fadeOut];
  });
}

- (void)releaseBackingStore {
  [_panel orderOut:nil];
  NSRect frame = _panel.frame;
  if (NSWidth(frame) > 1 || NSHeight(frame) > 1) {
    [_panel setFrame:NSMakeRect(NSMinX(frame), NSMinY(frame), 1, 1) display:NO];
  }
  _bars.levels = nil;
}

- (void)fadeOut {
  NSUInteger generation = ++_generation;
  BOOL still = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
    context.duration = still ? 0 : kBadgeFadeOutMs / 1000.0;
    self->_panel.animator.alphaValue = 0;
  } completionHandler:^{
    if (generation == self->_generation) [self releaseBackingStore];
  }];
}

// The label breathes (BreathAlpha) while dictation transcribes, unless the system asks for less motion.
- (void)breathe:(BOOL)breathes {
  CALayer *layer = _label.layer;
  if (!breathes || NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) return [layer removeAnimationForKey:@"breath"];
  if ([layer animationForKey:@"breath"]) return;
  CABasicAnimation *breath = [CABasicAnimation animationWithKeyPath:@"opacity"];
  breath.fromValue = @1;
  breath.toValue = @(kBreathLow);
  breath.duration = kBreathMs / 2000.0;
  breath.autoreverses = YES;
  breath.repeatCount = HUGE_VALF;
  breath.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
  [layer addAnimation:breath forKey:@"breath"];
}

- (BOOL)isVisible {
  return _panel.visible;
}

- (NSRect)frame {
  return _panel.frame;
}

- (void)hide {
  ++_generation;
  _dictating = NO;
  _said = nil;
  [self releaseBackingStore];
}

- (void)show:(NSString *)label below:(NSRect)lineRect verticalText:(BOOL)verticalText {
  // Skip the mode badge when the app has no valid caret rect (matching Windows) so switching
  // to a window without a focused text field never flashes it at the bottom-left corner.
  if (!HasValidLineRect(lineRect) && ProjectKey::ModeGlyphOf(label.UTF8String ?: "").has_value()) return;
  _dictating = NO;
  [self breathe:NO];
  [self setLabel:label levels:@[] below:lineRect verticalText:verticalText];
  [self fadeInFor:kBadgeHoldMs / 1000.0];
}

- (void)showRecoveryHint:(NSString *)label {
  if (_dictating) return;
  [self breathe:NO];
  [self setLabel:label levels:@[] below:NSZeroRect verticalText:NO];
  [_panel setFrame:RecoveryFrame(FrontWindowFrame(), NSWidth(_panel.frame), NSHeight(_panel.frame)) display:YES];
  [self fadeInFor:4];
  _recoveryGeneration = _generation;
}

- (BOOL)showingRecoveryHint {
  return _recoveryGeneration == _generation && _panel.visible;
}

- (void)hideRecoveryHint {
  if (self.showingRecoveryHint) [self hide];
}

- (void)showDictationLevels:(NSArray<NSNumber *> *)levels
                      label:(NSString *)label
                      below:(NSRect)lineRect
               verticalText:(BOOL)verticalText {
  [self setLabel:label levels:levels below:lineRect verticalText:verticalText];
  [self breathe:levels.count == 0];  // transcribing
  // VoiceOver says what dictation is doing as it starts and as it transcribes.
  NSString *said = levels.count ? @"錄音中" : label;
  if (![said isEqualToString:_said]) {
    _said = said;
    NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification,
                                                @{NSAccessibilityAnnouncementKey : said, NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)});
  }
  if (_dictating && _panel.visible) return;
  _dictating = YES;
  [self fadeInFor:0];
}

- (void)hideDictation {
  if (!_dictating) return;
  _dictating = NO;
  _said = nil;
  [self fadeOut];
}

@end
