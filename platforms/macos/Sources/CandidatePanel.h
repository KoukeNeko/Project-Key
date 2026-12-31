// The Direction A candidate window: an optional whole-sentence proof row
// below a grid of numbered candidates. Metrics and colors follow
// docs/design/candidate-window/a-full (round 02).
#import <Cocoa/Cocoa.h>

NS_ASSUME_NONNULL_BEGIN

// NSUserDefaults key for the window style: 0 dark, 1 Liquid Glass (macOS 26 and later), 2 light,
// 3 light or dark as the system is (the default).
FOUNDATION_EXPORT NSString *const PKAppearanceKey;
FOUNDATION_EXPORT NSString *const PKCandidateSizeKey;  // the window's size in percent; 0, the default, follows the text size
FOUNDATION_EXPORT BOOL PKGlassAvailable(void);  // C linkage, for SettingsForm.swift
// 主題色 (Setting::kThemeColor): 0 青綠 to 6 石墨, 7 the system's accent color, 8 PKCustomThemeColorKey's.
FOUNDATION_EXPORT NSString *const PKThemeColorKey;
FOUNDATION_EXPORT NSString *const PKCustomThemeColorKey;  // 0xRRGGBB
// 切換提示色 (Setting::kBadgeColor): 主題色's values (8 for PKCustomBadgeColorKey's), 9 the theme's, 10 白.
FOUNDATION_EXPORT NSString *const PKBadgeColorKey;
FOUNDATION_EXPORT NSString *const PKCustomBadgeColorKey;  // 0xRRGGBB
// A preset's accent, for the settings' swatches.
FOUNDATION_EXPORT NSColor *PKThemePresetColor(NSInteger choice);

@interface PKPanelContent : NSObject
@property(nonatomic, copy) NSArray<NSString *> *segments;
@property(nonatomic, copy) NSIndexSet *doubtful;
@property(nonatomic) NSInteger activeSegment;  // -1 when not choosing
@property(nonatomic, copy) NSString *pendingReading;
@property(nonatomic) NSUInteger caret;  // characters of the joined segments before the cursor
@property(nonatomic) BOOL showsProof;
@property(nonatomic, copy, nullable) NSString *spelling;  // a line over the proof row: the letters typed
@property(nonatomic) CGFloat textSize;  // points of the text being typed into; 0 when the app does not say
@property(nonatomic) BOOL verticalText;  // vertical writing: the window stands beside the line
@property(nonatomic, copy, nullable) NSString *keyHint;  // a key and what it does, drawn as a keycap at the end of the proof row
@property(nonatomic, copy, nullable) NSString *replacedText;  // struck out before the proof text, with an arrow
// Visible rows of the candidate grid; nil hides the candidate area. Each row
// holds `columns` columns, and a long candidate spans several.
@property(nonatomic, copy, nullable) NSArray<NSArray<NSString *> *> *rows;
@property(nonatomic) NSInteger columns;      // grid columns per row, 6 to PKMaxGridColumns
@property(nonatomic) NSInteger selectedRow;  // index into rows; only this row carries the labels
@property(nonatomic, copy) NSString *labels;  // the selected row's labels, a key each in column order
@property(nonatomic) NSInteger selection;    // index within the selected row
@property(nonatomic, copy, nullable) NSString *pageLabel;               // "1/3", nil for a single page
@property(nonatomic) BOOL expanded;  // several rows unfold; otherwise a page label means ↓ unfolds them
@property(nonatomic) BOOL gridAligned;  // candidates sit on the grid's columns, the window as wide as the grid: expanded, or 固定 row width
@property(nonatomic, copy, nullable) NSArray<NSString *> *tabs;  // under the unfolded grid; nil for none
@property(nonatomic) NSInteger tab;  // the one shown
@property(nonatomic) BOOL excluding;  // the selection is drawn as a warning: Delete again excludes it
@property(nonatomic) BOOL vertical;   // 直式: the one row shown stands as a column, a candidate per line
@property(nonatomic) BOOL transient;  // hint auto-fades like the badge
@property(nonatomic, copy, nullable) NSArray<NSString *> *symbolTabs;
@property(nonatomic) NSInteger symbolActiveTab;
@property(nonatomic, copy, nullable) NSArray<NSString *> *symbolKeys;
@property(nonatomic) NSInteger symbolSelectedSlot;
@property(nonatomic) BOOL symbolPinned;
@end

extern const NSInteger PKMaxGridColumns;

@interface PKCandidatePanel : NSObject
+ (instancetype)shared;
// Grid columns `candidate` takes, 1 to PKMaxGridColumns.
+ (NSInteger)columnsSpannedBy:(NSString *)candidate;
// lineRect is the insertion point in screen coordinates. In vertical writing (verticalText) it spans
// the column from side to side, and its top is the insertion point.
- (void)show:(PKPanelContent *)content below:(NSRect)lineRect;
// The proof window sits beyond the candidates, or next to the input line when rows is nil.
+ (instancetype)proof;
- (void)show:(nullable PKPanelContent *)rows proof:(PKPanelContent *)proof below:(NSRect)lineRect;
// The Tab hint's own window, and placing it beside `panel` on the side away from the text.
+ (instancetype)hint;
- (void)show:(PKPanelContent *)content beside:(PKCandidatePanel *)panel;
- (void)hide;
@property(nonatomic, readonly, getter=isVisible) BOOL visible;
@property(nonatomic, readonly, nullable) PKPanelContent *content;
@property(nonatomic, readonly) NSRect anchorRect;
// A left click on the candidate at rows[row][index], on tabs[index] (row Metrics::kTabRow) or on the chevron (row -1). While nil, clicks go to the app.
@property(nonatomic, copy, nullable) void (^clicked)(NSInteger row, NSInteger index);
// A left click on the keyboard-style symbol table (PanelHit::Kind and index).
@property(nonatomic, copy, nullable) void (^symbolClicked)(NSInteger kind, NSInteger index);
// The wheel or a two-finger swipe over it, while it takes clicks: that many rows on, back when negative.
// Returns whether the selection moved, which a trackpad then feels.
@property(nonatomic, copy, nullable) BOOL (^scrolled)(NSInteger rows);
// Renders the window without showing it, at 2x, for design review.
+ (NSData *)pngForContent:(PKPanelContent *)content proofBelow:(BOOL)proofBelow;
@end

// The 中／英 badge shown under the caret when Shift switches modes; it fades out by itself.
@interface PKModeIndicator : NSObject
+ (instancetype)shared;
- (void)show:(NSString *)label below:(NSRect)lineRect verticalText:(BOOL)verticalText;
- (void)showRecoveryHint:(NSString *)label;
@property(nonatomic, readonly) BOOL showingRecoveryHint;
- (void)hideRecoveryHint;
- (void)hide;
@property(nonatomic, readonly, getter=isVisible) BOOL visible;
@property(nonatomic, readonly) NSRect frame;
// Dictation (DictationView) in the badge's place: the bars at levels (none while transcribing), then
// the label. It stays, changing with each call, until hideDictation fades it out.
- (void)showDictationLevels:(NSArray<NSNumber *> *)levels
                      label:(NSString *)label
                      below:(NSRect)lineRect
               verticalText:(BOOL)verticalText;
- (void)hideDictation;
// Moves a showing badge out of `rect`, the candidate window's frame.
- (void)avoid:(NSRect)rect;
@end

NS_ASSUME_NONNULL_END
