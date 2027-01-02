// Drives PKInputController, the IMK side of the shared Controller, with real
// key events against a fake text client, covering what a user does: type a
// sentence, fix a doubtful word, commit.
// Expects data.txt and english-words.txt next to the executable (NSBundle.mainBundle's resources).
#import <Carbon/Carbon.h>
#import <InputMethodKit/InputMethodKit.h>

#import "../Sources/CandidatePanel.h"
#import "../Sources/Hotkey.h"
#import "../Sources/OnScreenKeyboardPanel.h"
#import "../Sources/SettingsWindow.h"

#include "../Sources/DiagLog.h"
#include "../Sources/SecureInputRecovery.h"
#include "../Sources/InputSourceRegistration.h"
#include "../Sources/IntlDataCache.h"
#include "../Sources/UIOrderPasteboardGuard.h"
#include "common/InputMenu.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <unistd.h>

extern void PKSetOcrPermissionHooksForTest(BOOL (^grantedHook)(void), BOOL (^requestHook)(void),
                                           NSString *statusNotificationName);
extern void PKHandleOcrPermissionNotificationForTest(BOOL requested);

@interface PKInputController : IMKInputController
- (BOOL)willInterceptTabWithShift:(BOOL)shift;
- (BOOL)syncCapsLockUnlessComposing;
+ (void)setCapsLockClearHook:(BOOL (^)(void))hook;
+ (void)setCapsLockQueryHook:(BOOL (^)(void))hook;
+ (void)setSecureInputOverrideForTest:(int)overrideState;
+ (void)setEventCapsLockOverrideForTest:(int)overrideState;
- (BOOL)handleInterceptedTabWithShift:(BOOL)shift;
- (void)toggleOnScreenKeyboard:(id)sender;
- (void)toggleFullWidth:(id)sender;
@end

@interface FakeClient : NSObject
@property(nonatomic, strong) NSMutableString *committed;
@property(nonatomic, copy) NSString *marked;
@property(nonatomic) NSUInteger markedCaret;
@property(nonatomic) NSRange layoutRange;
@property(nonatomic, copy) NSRect (^documentRect)(NSRange);
@property(nonatomic, copy) NSString *bundle;
@property(nonatomic) BOOL throwOnSubstring;
@property(nonatomic) BOOL throwOnSelectedRange;
@property(nonatomic) BOOL caretAtStart;
@property(nonatomic) BOOL throwOnLineRect;
@property(nonatomic) BOOL verticalText;
@property(nonatomic) BOOL returnNonAttributedSubstring;
@property(nonatomic) BOOL terminalView;  // iTerm2's: ignores setMarkedText's replacement range, and sends DEL on
@property(nonatomic) BOOL slateEditor;  // Discord's: see setMarkedText
@property(nonatomic) BOOL inKey;  // Chromium's keyDown: only the last marked text set in it arrives, in endKey
@property(nonatomic) BOOL chromiumView;  // Models RenderWidgetHostViewCocoa + xterm.js keyDown/kChar/IME rules
@property(nonatomic) NSUInteger bundleLookupCount;
@property(nonatomic) NSUInteger emptyInsertCount;
@property(nonatomic) NSUInteger emptyMarkedClearCount;
@property(nonatomic) NSUInteger setMarkedCount;
@property(nonatomic) NSRange lastInsertReplacementRange;
@property(nonatomic) NSRange lastSetMarkedReplacementRange;
@property(nonatomic, copy) NSRect (^lineRectForIndex)(NSUInteger index);
@end

// The fake iTerm2 screen: rows of cells, with the rows above the shell's line blank after their text.
constexpr NSUInteger kTerminalWidth = 80;

@implementation FakeClient {
  void (^_keyMarkedText)(void);
  BOOL _chromiumHandlingKeyDown;
  BOOL _chromiumHasMarkedText;
  NSMutableString *_chromiumTextToBeInserted;
  NSString *_chromiumMarkedText;
}
- (instancetype)init {
  if ((self = [super init])) {
    _committed = [NSMutableString string];
    _marked = @"";
    _bundle = @"org.projectkey.test";
    _lastInsertReplacementRange = NSMakeRange(0, 0);
    _lastSetMarkedReplacementRange = NSMakeRange(0, 0);
  }
  return self;
}
- (void)insertText:(id)string replacementRange:(NSRange)range {
  _lastInsertReplacementRange = range;
  NSString *text = [string isKindOfClass:NSAttributedString.class] ? [string string] : string;
  if (!text.length) _emptyInsertCount++;
  if (_chromiumView) {
    if (_chromiumHandlingKeyDown && range.location == NSNotFound) {
      [_chromiumTextToBeInserted appendString:text];
    } else {
      if (range.location == NSNotFound) {
        [_committed appendString:text];
      } else {
        [_committed replaceCharactersInRange:range withString:text];
      }
      _marked = @"";
    }
    // Mirrors RenderWidgetHostViewCocoa::insertText:replacementRange: line 3787.
    _chromiumHasMarkedText = NO;
    return;
  }
  if (_terminalView) {
    assert(range.location == NSNotFound);  // iTerm2 deletes nothing for a range in the alternate screen
    for (NSUInteger i = 0; i < text.length; i++) {
      if ([text characterAtIndex:i] != 0x7f) {
        [_committed appendString:[text substringWithRange:NSMakeRange(i, 1)]];
      } else if (_committed.length) {
        [_committed deleteCharactersInRange:[_committed rangeOfComposedCharacterSequenceAtIndex:_committed.length - 1]];
      }
    }
    _marked = @"";
    return;
  }
  if (range.location == NSNotFound) {
    [_committed appendString:text];
  } else {
    [_committed replaceCharactersInRange:range withString:text];
  }
  _marked = @"";
}
- (NSRange)selectedRange {
  if (_throwOnSelectedRange) [NSException raise:NSRangeException format:@"simulated selectedRange failure"];
  return NSMakeRange(_caretAtStart ? 0 : _committed.length + (_terminalView ? 2 * kTerminalWidth : 0), 0);
}
- (void)endKey {
  _inKey = NO;
  if (_keyMarkedText) _keyMarkedText();
  _keyMarkedText = nil;
}
- (void)setMarkedText:(id)string selectionRange:(NSRange)selection replacementRange:(NSRange)range {
  if (_chromiumView) {
    _setMarkedCount++;
    _lastSetMarkedReplacementRange = range;
    _markedCaret = selection.location;
    NSString *text = [string isKindOfClass:NSAttributedString.class] ? [string string] : string;
    _chromiumMarkedText = [text copy];
    _chromiumHasMarkedText = text.length > 0;
    if (!text.length) _emptyMarkedClearCount++;
    if (!_chromiumHandlingKeyDown) _marked = _chromiumMarkedText;
    return;
  }
  if (_inKey) {
    _keyMarkedText = ^{ [self setMarkedText:string selectionRange:selection replacementRange:range]; };
    return;
  }
  if (_slateEditor && range.location != NSNotFound) {
    // Slate deletes one character at its caret for an empty marked text, and nothing for any other.
    if (![string length] && _committed.length) [_committed deleteCharactersInRange:NSMakeRange(_committed.length - 1, 1)];
    range = NSMakeRange(NSNotFound, 0);
  }
  _setMarkedCount++;
  _lastSetMarkedReplacementRange = range;
  // The marked text takes its place; like Chromium, ignore the part past the text.
  if (range.location != NSNotFound && !_terminalView) {
    [_committed deleteCharactersInRange:NSIntersectionRange(range, NSMakeRange(0, _committed.length))];
  }
  _markedCaret = selection.location;
  _marked = [string isKindOfClass:NSAttributedString.class] ? [string string] : string;
  if (!_marked.length) _emptyMarkedClearCount++;
}
- (NSAttributedString *)attributedSubstringFromRange:(NSRange)range {
  if (_throwOnSubstring) [NSException raise:NSRangeException format:@"simulated attributedSubstringFromRange failure"];
  if (_terminalView) {
    // As iTerm2 has it: a row's blank end is padded in full wherever the range starts in it, and what that
    // puts over the length goes from the end.
    NSMutableString *text = [NSMutableString string];
    NSUInteger line = 2 * kTerminalWidth;
    for (NSUInteger start = range.location; start < MIN(NSMaxRange(range), line); start += kTerminalWidth - start % kTerminalWidth) {
      [text appendString:[@"" stringByPaddingToLength:kTerminalWidth withString:@" " startingAtIndex:0]];
    }
    NSUInteger from = MAX(range.location, line) - line;
    if (NSMaxRange(range) > line) [text appendString:[_committed substringWithRange:NSMakeRange(from, NSMaxRange(range) - line - from)]];
    return [[NSAttributedString alloc] initWithString:[text substringToIndex:MIN(text.length, range.length)]];
  }
  if (_returnNonAttributedSubstring) return (id)[_committed substringWithRange:range];
  return [[NSAttributedString alloc] initWithString:[_committed substringWithRange:range]];
}
- (NSRange)markedRange {
  return _documentRect ? _layoutRange : NSMakeRange(NSNotFound, 0);
}
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual {
  if (actual) *actual = range;
  // Like native views seen through IMK, report the line one line height too high.
  NSRect rect = _documentRect(range);
  rect.origin.y += NSHeight(rect);
  return rect;
}
- (NSDictionary *)attributesForCharacterIndex:(NSUInteger)index lineHeightRectangle:(NSRect *)rect {
  if (_throwOnLineRect) [NSException raise:NSGenericException format:@"simulated lineRect failure"];
  *rect = _lineRectForIndex ? _lineRectForIndex(index) : NSMakeRect(200, 600, 0, 20);
  return _verticalText ? @{IMKTextOrientationName : @0} : @{};
}
- (NSArray *)validAttributesForMarkedText {
  if (_chromiumView) {
    return @[
      NSUnderlineStyleAttributeName,
      NSUnderlineColorAttributeName,
      NSMarkedClauseSegmentAttributeName,
      @"NSTextInputReplacementRangeAttributeName",
    ];
  }
  return _terminalView ? @[ NSUnderlineStyleAttributeName ]
                       : @[ NSUnderlineStyleAttributeName, NSMarkedClauseSegmentAttributeName ];
}
// Simulates Chromium RenderWidgetHostViewCocoa::keyEvent: + xterm.js _keyDown/_keyPress.
- (BOOL)dispatchChromiumKeyDown:(NSEvent *)event
                     controller:(PKInputController *)controller
                     domKeyCode:(int)domKeyCode
                      xtermMode:(BOOL)xtermMode {
  assert(_chromiumView);
  const BOOL oldHasMarkedText = _chromiumHasMarkedText;
  _chromiumHandlingKeyDown = YES;
  _chromiumTextToBeInserted = [NSMutableString string];
  _chromiumMarkedText = nil;
  BOOL handled = [controller handleEvent:event client:self];
  const NSEventModifierFlags mods = event.modifierFlags;
  const BOOL hasCtrl = (mods & NSEventModifierFlagControl) != 0;
  const BOOL hasAlt = (mods & NSEventModifierFlagOption) != 0;
  const BOOL hasMeta = (mods & NSEventModifierFlagCommand) != 0;
  const BOOL hasEditCommand = !handled && (event.keyCode == kVK_Return || event.keyCode == kVK_Delete);
  // AppKit's interpretKeyEvents: inserts unhandled printable characters synchronously during keyDown.
  if (!handled && !hasEditCommand && !hasCtrl && !hasAlt && !hasMeta && event.characters.length > 0) {
    unichar ch = [event.characters characterAtIndex:0];
    if (ch >= 0x20 && ch != 0x7f) {
      [self insertText:event.characters replacementRange:NSMakeRange(NSNotFound, 0)];
    }
  }
  _chromiumHandlingKeyDown = NO;

  const BOOL imeProcessKey = _chromiumHasMarkedText || oldHasMarkedText || _chromiumTextToBeInserted.length > 1;
  BOOL delayCommandUntilAfterIme = NO;
  BOOL keyDownPrevented = NO;

  if (imeProcessKey) {
    if (hasEditCommand && !_chromiumHasMarkedText) delayCommandUntilAfterIme = YES;
  } else if (xtermMode) {
    // xterm.js _keyDown / evaluateKeyboardEvent: printable non-229 keys (except A-Z) emit raw ASCII and preventDefault.
    NSString *raw = event.characters ?: @"";
    if (raw.length == 1 && !hasCtrl && !hasAlt && !hasMeta && domKeyCode >= 48) {
      unichar ch = [raw characterAtIndex:0];
      if (!(ch >= 'A' && ch <= 'Z')) {
        [_committed appendString:raw];
        keyDownPrevented = YES;
      }
    }
  }

  BOOL textInserted = NO;
  if (_chromiumTextToBeInserted.length > ((_chromiumHasMarkedText || oldHasMarkedText) ? 0u : 1u)) {
    [_committed appendString:_chromiumTextToBeInserted];
    _marked = @"";
    textInserted = YES;
  }

  if (_chromiumHasMarkedText && _chromiumMarkedText.length) {
    _marked = [_chromiumMarkedText copy];
  } else if (oldHasMarkedText && !_chromiumHasMarkedText && !textInserted) {
    _marked = @"";
  }

  if (delayCommandUntilAfterIme && event.keyCode == kVK_Return) {
    [_committed appendString:@"\n"];
  } else if (!imeProcessKey && hasEditCommand && event.keyCode == kVK_Return) {
    [_committed appendString:@"\n"];
  }

  if (!_chromiumHasMarkedText && !textInserted && _chromiumTextToBeInserted.length == 1) {
    // Chromium sends kChar (keypress). xterm.js drops it if keyDown prevented default or Ctrl/Alt/Meta was held.
    if (!xtermMode || (!keyDownPrevented && !hasCtrl && !hasAlt && !hasMeta)) {
      [_committed appendString:_chromiumTextToBeInserted];
      _marked = @"";
    }
  }
  return handled;
}
- (NSString *)bundleIdentifier {
  _bundleLookupCount++;
  return _bundle;
}
@end

@interface SpyPlainTextView : PKPlainTextView
@property(nonatomic, strong) NSMutableArray<NSString *> *invokedActions;
@end

@implementation SpyPlainTextView
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    _invokedActions = [NSMutableArray array];
  }
  return self;
}
- (void)cut:(id)sender {
  [_invokedActions addObject:@"cut:"];
}
- (void)copy:(id)sender {
  [_invokedActions addObject:@"copy:"];
}
- (void)paste:(id)sender {
  [_invokedActions addObject:@"paste:"];
}
- (void)selectAll:(id)sender {
  [_invokedActions addObject:@"selectAll:"];
}
@end

namespace {

NSEvent *Key(NSString *characters, unsigned short keyCode = 0, NSEventModifierFlags flags = 0,
             NSEventType type = NSEventTypeKeyDown) {
  return [NSEvent keyEventWithType:type
                          location:NSZeroPoint
                     modifierFlags:flags
                         timestamp:0
                      windowNumber:0
                           context:nil
                        characters:characters
       charactersIgnoringModifiers:characters
                         isARepeat:NO
                           keyCode:keyCode];
}

NSEvent *CapsLock(BOOL on, NSTimeInterval timestamp) {
  return [NSEvent keyEventWithType:NSEventTypeFlagsChanged
                          location:NSZeroPoint
                     modifierFlags:on ? NSEventModifierFlagCapsLock : 0
                         timestamp:timestamp
                      windowNumber:0
                           context:nil
                        characters:@""
       charactersIgnoringModifiers:@""
                         isARepeat:NO
                           keyCode:kVK_CapsLock];
}

NSEvent *Shift(BOOL down) {
  return [NSEvent keyEventWithType:NSEventTypeFlagsChanged
                          location:NSZeroPoint
                     modifierFlags:down ? NSEventModifierFlagShift : 0
                         timestamp:0
                      windowNumber:0
                           context:nil
                        characters:@""
       charactersIgnoringModifiers:@""
                         isARepeat:NO
                           keyCode:kVK_Shift];
}

NSTimeInterval gCapsLockTimestamp = 100;

// Caps Lock pressed, leaving the lock `on`; the system reports the change twice.
void PressCapsLock(PKInputController *controller, FakeClient *client, BOOL on) {
  gCapsLockTimestamp += 10;
  [controller handleEvent:CapsLock(on, gCapsLockTimestamp) client:client];
  [controller handleEvent:CapsLock(on, gCapsLockTimestamp + 0.002) client:client];
}

void Type(PKInputController *controller, FakeClient *client, NSString *keys) {
  for (NSUInteger i = 0; i < keys.length; i++) {
    NSString *key = [keys substringWithRange:NSMakeRange(i, 1)];
    NSEvent *event = [key isEqualToString:@" "] ? Key(key, kVK_Space) : Key(key);
    assert([controller handleEvent:event client:client]);
  }
}

}  // namespace

// Inspect the animation destination so the test is independent of Reduce Motion.
static void CheckCandidateAnchor() {
  NSRect screen = NSScreen.mainScreen.visibleFrame;
  NSRect line = NSMakeRect(NSMidX(screen), NSMinY(screen) + 75, 1, 18);
  PKCandidatePanel *panel = PKCandidatePanel.shared;
  auto target = [&] { return [[panel valueForKey:@"target"] rectValue]; };
  PKPanelContent *page = [PKPanelContent new];
  page.columns = 6;
  page.vertical = YES;
  page.rows = @[@[@"一", @"二", @"三", @"四", @"五", @"六"]];
  page.pageLabel = @"1/2";
  [panel show:page below:line];
  CGFloat firstRowTop = NSMaxY(target());
  assert(NSMinY(target()) > NSMaxY(line));
  PKPanelContent *shortPage = [PKPanelContent new];
  shortPage.columns = 6;
  shortPage.vertical = YES;
  shortPage.rows = @[@[@"七"]];
  shortPage.pageLabel = @"2/2";
  // #65: a new caret position snaps immediately while the page still resizes.
  line.origin.x += 24;
  [panel show:shortPage below:line];
  assert(NSMaxY(target()) == firstRowTop);
  NSWindow *window = [panel valueForKey:@"panel"];
  assert(NSMinX(window.frame) == NSMinX(target()));
  if (!NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion) {
    assert([panel valueForKey:@"morphTimer"] != nil);
  }
  PKPanelContent *proof = [PKPanelContent new];
  proof.showsProof = YES;
  proof.segments = @[@"七"];
  proof.pendingReading = @"";
  proof.vertical = YES;
  proof.columns = 6;
  [panel show:shortPage proof:proof below:line];
  assert(NSMaxY(target()) == firstRowTop);
  [PKCandidatePanel.proof hide];

  constexpr CGFloat expectedGap = 8;
  for (CGFloat y : {NSMinY(screen) + 10, NSMidY(screen)}) {
    line.origin.y = y;
    PKPanelContent *row = [PKPanelContent new];
    row.rows = shortPage.rows;
    [panel show:row below:line];
    NSRect before = target();
    proof.vertical = NO;
    [panel show:row proof:proof below:line];
    NSRect candidates = target();
    assert(NSEqualRects(before, candidates));
    NSRect island = [[PKCandidatePanel.proof valueForKey:@"target"] rectValue];
    if (y < NSMidY(screen)) {
      assert(NSMinY(candidates) == NSMaxY(line) + expectedGap);
      assert(NSMinY(island) > NSMaxY(candidates));
    } else {
      assert(NSMaxY(candidates) == NSMinY(line) - expectedGap);
      assert(NSMaxY(island) < NSMinY(candidates));
    }
    [PKCandidatePanel.proof hide];
  }
  [panel show:shortPage proof:proof below:line];
  NSArray<NSString *> *beforeProof = PKCandidatePanel.proof.content.segments;
  PKPanelContent *toast = [PKPanelContent new];
  toast.showsProof = YES;
  toast.segments = @[@"已加入自訂詞「七」"];
  toast.pendingReading = @"";
  toast.transient = YES;
  [PKCandidatePanel.hint show:toast beside:PKCandidatePanel.proof];
  assert(PKCandidatePanel.hint.visible);
  assert([PKCandidatePanel.proof.content.segments isEqualToArray:beforeProof]);
  [PKCandidatePanel.hint hide];
  assert(!PKCandidatePanel.hint.visible);
  [PKCandidatePanel.proof hide];
  [panel hide];
}

static void CheckSecureInputRecovery() {
  using Recovery = ProjectKey::SecureInputRecovery;
  using Source = Recovery::Source;
  Recovery recovery;
  auto update = [&](Source source, bool secure, double now, bool expected = false) {
    assert(recovery.shouldShow(source, secure, now) == expected);
  };
  update(Source::ABC, true, 0);  // Already in ABC at startup.
  update(Source::ProjectKey, false, 1);
  update(Source::ABC, false, 2);  // Deliberate switch.
  assert(!recovery.watching());
  update(Source::ProjectKey, false, 3);
  update(Source::ABC, true, 4);
  assert(recovery.watching());
  update(Source::ABC, true, 40);
  update(Source::ABC, false, 41);
  update(Source::Other, false, 42);
  assert(!recovery.watching());
  update(Source::ProjectKey, false, 43);
  update(Source::ABC, true, 44);
  update(Source::ABC, false, 45);
  update(Source::ABC, false, 47.9);
  update(Source::ABC, true, 48);  // Secure input restarted during the grace period.
  update(Source::ABC, false, 49);
  update(Source::ABC, false, 51.9);
  update(Source::ABC, false, 52, true);
  assert(!recovery.watching());
  update(Source::ABC, false, 53);  // Only once per switch.
  update(Source::ABC, true, 54);
  update(Source::ABC, false, 60);
  assert(!recovery.watching());
}

// Mode badge skips invalid caret rects (e.g. Chrome window activation before an input box is
// focused) so it never flashes at the bottom-left corner, while non-mode status messages and
// dictation fall back to bottom-center of the visible screen.
static void CheckModeIndicatorAnchor() {
  NSRect screen = NSScreen.mainScreen.visibleFrame;
  PKModeIndicator *badge = PKModeIndicator.shared;
  [badge hide];
  assert(!badge.visible);

  for (NSRect invalid : {NSZeroRect, NSMakeRect(0, 0, 0, 20), NSMakeRect(200, 600, 0, 0)}) {
    [badge show:@"ㄅ繁" below:invalid verticalText:NO];
    assert(!badge.visible);
  }
  [badge show:@"ａ" below:NSZeroRect verticalText:NO];
  assert(!badge.visible);

  NSRect line = NSMakeRect(NSMidX(screen), NSMidY(screen), 0, 20);
  [badge show:@"ㄅ繁" below:line verticalText:NO];
  assert(badge.visible && NSMinX(badge.frame) == NSMinX(line) && NSMaxY(badge.frame) < NSMinY(line));
  [badge hide];

  // Negative coordinates on a secondary display to the left of the primary screen are still valid.
  NSRect leftDisplay = NSMakeRect(-400, NSMidY(screen), 0, 20);
  [badge show:@"ㄅ繁" below:leftDisplay verticalText:NO];
  assert(badge.visible && NSMinX(badge.frame) == -400);
  [badge hide];

  // Non-mode messages and dictation still appear at a fallback anchor instead of (0, 0).
  [badge show:@"未下載語音模型" below:NSZeroRect verticalText:NO];
  assert(badge.visible && NSMinX(badge.frame) > NSMinX(screen) && NSMinY(badge.frame) >= NSMinY(screen) + 48);
  [badge hide];

  [badge showRecoveryHint:@"Switch back"];
  assert(badge.showingRecoveryHint && NSHeight(badge.frame) > NSHeight(line));
  [badge hideRecoveryHint];
  assert(!badge.visible);
  [badge showRecoveryHint:@"Switch back"];
  [badge show:@"ㄅ繁" below:line verticalText:NO];
  assert(!badge.showingRecoveryHint);
  [badge hideRecoveryHint];
  assert(badge.visible);  // A late cancellation must not dismiss a newer badge.
  [badge hide];

  [badge showDictationLevels:@[@0.5] label:@"" below:NSZeroRect verticalText:NO];
  [badge showRecoveryHint:@"Switch back"];
  [badge hideRecoveryHint];
  assert(badge.visible && NSMinX(badge.frame) > NSMinX(screen) && NSMinY(badge.frame) >= NSMinY(screen) + 48);
  [badge hide];
}

// Vertical writing: the windows stand beside the column, right of it until the screen ends.
static void CheckVerticalPlacement() {
  NSRect screen = NSScreen.mainScreen.visibleFrame;
  PKCandidatePanel *panel = PKCandidatePanel.shared;
  auto target = [&] { return [[panel valueForKey:@"target"] rectValue]; };
  PKPanelContent *row = [PKPanelContent new];
  row.columns = 6;
  row.rows = @[@[@"一", @"二"]];
  row.verticalText = YES;
  PKPanelContent *proof = [PKPanelContent new];
  proof.showsProof = YES;
  proof.segments = @[@"一"];
  proof.pendingReading = @"";
  proof.columns = 6;
  proof.verticalText = YES;
  NSRect line = NSMakeRect(NSMinX(screen) + 40, NSMidY(screen), 40, 1);
  [panel show:row proof:proof below:line];
  assert(NSMinX(target()) > NSMaxX(line) && NSMaxY(target()) == NSMaxY(line));
  NSRect sentence = [[PKCandidatePanel.proof valueForKey:@"target"] rectValue];
  assert(NSMinX(sentence) == NSMinX(target()) && NSMaxY(sentence) < NSMinY(target()));
  line.origin.x = NSMaxX(screen) - 80;
  [panel show:row proof:proof below:line];
  assert(NSMaxX(target()) < NSMinX(line));
  sentence = [[PKCandidatePanel.proof valueForKey:@"target"] rectValue];
  assert(NSMaxX(sentence) == NSMaxX(target()));
  line.origin.x = NSMaxX(screen) - 50;  // no room right of the column even for the badge
  [PKModeIndicator.shared show:@"ㄅ繁" below:line verticalText:YES];
  assert(NSMaxX(PKModeIndicator.shared.frame) < NSMinX(line));
  [PKModeIndicator.shared hide];
  [PKCandidatePanel.proof hide];
  [panel hide];
}

// Under PROJECTKEY_TEST, floating panels track visibility without ordering real NSPanels onto
// macOS WindowServer so test runs (or pauses under a debugger) never leave overlays on screen.
static NSUInteger OnScreenWindowCountForCurrentProcess() {
  pid_t selfPid = getpid();
  NSArray *windows = CFBridgingRelease(
      CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
  NSUInteger count = 0;
  for (NSDictionary *window in windows) {
    if ([window[(id)kCGWindowOwnerPID] intValue] == selfPid) count++;
  }
  return count;
}

static void CheckTestPanelsStayOffScreen() {
  NSRect screen = NSScreen.mainScreen.visibleFrame;
  NSRect line = NSMakeRect(NSMidX(screen), NSMidY(screen), 0, 20);
  PKPanelContent *row = [PKPanelContent new];
  row.rows = @[@[@"一"]];
  PKPanelContent *proof = [PKPanelContent new];
  proof.showsProof = YES;
  proof.segments = @[@"一"];
  proof.pendingReading = @"";
  PKPanelContent *hint = [PKPanelContent new];
  hint.showsProof = YES;
  hint.segments = @[@"提示"];
  hint.pendingReading = @"";

  [PKCandidatePanel.shared show:row proof:proof below:line];
  [PKCandidatePanel.hint show:hint beside:PKCandidatePanel.proof];
  [PKModeIndicator.shared show:@"ㄅ繁" below:line verticalText:NO];
  [PKOnScreenKeyboard.shared show];

  assert(PKCandidatePanel.shared.visible);
  assert(PKCandidatePanel.proof.visible);
  assert(PKCandidatePanel.hint.visible);
  assert(PKModeIndicator.shared.visible);
  assert(PKOnScreenKeyboard.shared.visible);
  assert(OnScreenWindowCountForCurrentProcess() == 0);

  [PKOnScreenKeyboard.shared hide];
  [PKModeIndicator.shared hide];
  [PKCandidatePanel.hint hide];
  [PKCandidatePanel.proof hide];
  [PKCandidatePanel.shared hide];

  assert(!PKOnScreenKeyboard.shared.visible);
  assert(!PKModeIndicator.shared.visible);
  assert(!PKCandidatePanel.hint.visible);
  assert(!PKCandidatePanel.proof.visible);
  assert(!PKCandidatePanel.shared.visible);
  assert(OnScreenWindowCountForCurrentProcess() == 0);
}

int main() {
  @autoreleasepool {
    // A failed assert ends a run before it takes its settings back, and they stay for the next run on this Mac.
    for (NSString *key in NSUserDefaults.standardUserDefaults.dictionaryRepresentation) {
      [NSUserDefaults.standardUserDefaults removeObjectForKey:key];
    }
    [NSApplication sharedApplication];
    CheckTestPanelsStayOffScreen();
    CheckCandidateAnchor();
    CheckVerticalPlacement();
    CheckSecureInputRecovery();
    CheckModeIndicatorAnchor();
    // These steps choose after the cursor; macOS defaults to before it.
    [NSUserDefaults.standardUserDefaults setInteger:0 forKey:@"CandidatePosition"];
    // These steps type toneless syllables in a row.
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:@"Abbreviated"];
    FakeClient *client = [[FakeClient alloc] init];
    PKInputController *controller = [[PKInputController alloc] init];

    // 我們把舊的程式重構成模組: the engine guesses 城市 and nothing is committed yet.
    Type(controller, client, @"ji3ap7183ru.42k7t/6g4tj/6e.4t/6ai6yj3");
    assert(client.committed.length == 0);
    assert([client.marked containsString:@"城市"]);

    // Space opens candidates on the doubtful 城市; 2 picks the second one, 程式.
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);
    assert([controller handleEvent:Key(@"2") client:client]);
    assert([client.marked containsString:@"的程式"]);

    // Enter commits the sentence as shown.
    assert([controller handleEvent:Key(@"\r", kVK_Return) client:client]);
    assert([client.committed containsString:@"的程式重"] && client.marked.length == 0);
    NSUInteger before = client.committed.length;

    // Punctuation without Shift: ' and \ both give 、, [ and ] the corner brackets.
    Type(controller, client, @"rup wu0 '\\[]");
    assert([client.marked isEqualToString:@"今天、、「」"]);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    assert(client.marked.length == 0);

    // Tone 1 via space, shifted punctuation, Delete, Esc.
    Type(controller, client, @"rup wu0 ");
    assert([controller handleEvent:Key(@"<", 0, NSEventModifierFlagShift) client:client]);
    assert([client.marked isEqualToString:@"今天，"]);
    assert([controller handleEvent:Key(@"\x7f", kVK_Delete) client:client]);
    assert([client.marked isEqualToString:@"今天"]);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    assert(client.marked.length == 0 && client.committed.length == before);

    // With the cursor inside the phrase 今天, Space offers the syllables from
    // the cursor on, so its second character can be replaced alone.
    Type(controller, client, @"rup wu0 ");
    assert([controller handleEvent:Key(@"", kVK_Home) client:client]);
    assert([controller handleEvent:Key(@"", kVK_RightArrow) client:client]);
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);
    NSString *second = PKCandidatePanel.shared.content.rows[0][1];
    assert(second.length == 1);
    assert([controller handleEvent:Key(@"2") client:client]);
    assert([client.marked hasSuffix:second] && client.marked.length == 2);
    while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);


    // Arrows move the cursor between syllables; typing and Forward Delete act there.
    Type(controller, client, @"rup wu0 ");
    [NSUserDefaults.standardUserDefaults setInteger:0 forKey:@"ProofPreview"];  // always show the proof row
    assert([controller handleEvent:Key(@"", kVK_LeftArrow) client:client]);
    assert(PKCandidatePanel.proof.content.caret == 1);
    Type(controller, client, @"c");
    assert(PKCandidatePanel.proof.content.caret == 2 && PKCandidatePanel.proof.content.pendingReading.length == 0);
    Type(controller, client, @"l3");
    assert(PKCandidatePanel.proof.content.caret == 2);
    assert([client.marked isEqualToString:@"今好天"]);
    assert([controller handleEvent:Key(@"", kVK_ForwardDelete) client:client]);
    assert([client.marked isEqualToString:@"今好"]);
    assert([controller handleEvent:Key(@"", kVK_Home) client:client]);
    assert([controller handleEvent:Key(@"", kVK_ForwardDelete) client:client]);
    assert([client.marked isEqualToString:@"好"]);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);

    // 直式: the proof row in its own window, the column without it.
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:@"Vertical"];
    Type(controller, client, @"rup wu0 ");
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);
    assert(PKCandidatePanel.proof.content.showsProof && PKCandidatePanel.proof.content.rows == nil);
    assert(PKCandidatePanel.shared.content.rows.count == 1 && !PKCandidatePanel.shared.content.showsProof);
    while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    assert(!PKCandidatePanel.proof.visible);
    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"Vertical"];

    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"ProofPreview"];

    // Down expands the rows into a grid; Up walks back up, folds the grid on
    // its first row, and closes the candidates after that.
    Type(controller, client, @"rup wu0 ");
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);
    assert(PKCandidatePanel.shared.content.rows.count == 1);
    for (NSArray<NSString *> *row in PKCandidatePanel.shared.content.rows) {
      NSInteger columns = 0;
      for (NSString *candidate in row) columns += [PKCandidatePanel columnsSpannedBy:candidate];
      assert(columns <= PKMaxGridColumns);
    }
    assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
    PKPanelContent *grid = PKCandidatePanel.shared.content;
    assert(grid.rows.count > 1 && grid.selectedRow == 1 && [grid.pageLabel hasPrefix:@"2/"]);
    assert([controller handleEvent:Key(@"", kVK_UpArrow) client:client]);
    assert(PKCandidatePanel.shared.content.rows.count > 1 && PKCandidatePanel.shared.content.selectedRow == 0);
    assert([controller handleEvent:Key(@"", kVK_UpArrow) client:client]);
    assert(PKCandidatePanel.shared.content.rows.count == 1);
    assert([controller handleEvent:Key(@"", kVK_UpArrow) client:client]);
    assert((!PKCandidatePanel.shared.visible || PKCandidatePanel.shared.content.rows == nil) && [client.marked isEqualToString:@"今天"]);

    // In the grid, number keys pick from the selection's row.
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);
    assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
    NSArray<NSString *> *secondRow = PKCandidatePanel.shared.content.rows[1];  // its first is the Zhuyin, which commits
    assert([controller handleEvent:Key([NSString stringWithFormat:@"%lu", (unsigned long)secondRow.count]) client:client]);
    assert([client.marked hasPrefix:secondRow.lastObject]);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    assert(client.marked.length == 0 && client.committed.length == before);

    // With nothing composed, editing keys belong to the app.
    assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:client]);
    assert(![controller handleEvent:Key(@"\r", kVK_Return) client:client]);

    // A shortcut commits the composition first and passes through.
    // (Not checking for 今: the grid test above taught the user model another ㄐㄧㄣ.)
    NSUInteger committed = client.committed.length;
    Type(controller, client, @"rup ");
    assert(![controller handleEvent:Key(@"c", kVK_ANSI_C, NSEventModifierFlagCommand) client:client]);
    assert(client.committed.length == committed + 1 && client.marked.length == 0);

    // Tapping Shift switches to English: keys pass through; tapping again switches back.
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];
    assert(![controller handleEvent:Key(@"r") client:client]);
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];
    assert([controller handleEvent:Key(@"r") client:client]);
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];

    // Zhuyin typed in English mode: Tab turns the whole syllables at
    // the end (ji3cl3, 我好) into a composition and leaves the English alone.
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];
    for (NSString *key in @[ @"h", @"e", @"l", @"l", @"o", @" ", @"j", @"i", @"3", @"c", @"l", @"3" ]) {
      assert(![controller handleEvent:Key(key) client:client]);
      [client.committed appendString:key];  // what the app does with a key passed through
      // No preview for plain English; with a tone key in it, the preview shows the result and ⇥.
      if ([key isEqualToString:@"o"]) assert(!PKCandidatePanel.shared.visible);
    }
    PKPanelContent *hint = PKCandidatePanel.proof.content;
    assert(PKCandidatePanel.proof.visible && [hint.keyHint isEqualToString:@"⇥ 轉換"]);
    assert([[hint.segments componentsJoinedByString:@""] isEqualToString:@"我好"] && [hint.replacedText isEqualToString:@"ji3cl3"]);
    assert([controller handleEvent:Key(@"\t", kVK_Tab) client:client]);
    assert([client.committed hasSuffix:@"hello "] && [client.marked isEqualToString:@"我好"]);
    assert(!PKCandidatePanel.proof.visible || PKCandidatePanel.proof.content.replacedText == nil);
    assert([controller handleEvent:Key(@"r") client:client]);  // back in 中
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];

    // A terminal cannot take back what it sent to the shell: no preview, and Tab stays a Tab.
    // An IMK client belongs to one app, so another app is another client.
    FakeClient *shell = [[FakeClient alloc] init];
    shell.bundle = @"com.apple.Terminal";
    [controller handleEvent:Shift(YES) client:shell];
    [controller handleEvent:Shift(NO) client:shell];
    for (NSString *key in @[ @"j", @"i", @"3" ]) {
      assert(![controller handleEvent:Key(key) client:shell]);
      [shell.committed appendString:key];
    }
    assert(!PKCandidatePanel.shared.visible);
    assert(![controller handleEvent:Key(@"\t", kVK_Tab) client:shell]);
    assert([shell.committed hasSuffix:@"ji3"] && shell.marked.length == 0);
    [controller handleEvent:Shift(YES) client:shell];
    [controller handleEvent:Shift(NO) client:shell];

    // iTerm2 can, with a DEL for each key: from IMK's Tab and from the event tap's, in its terminal view.
    // Its text fields take the replacement range as any app's do.
    for (NSString *prompt in @[ @"", @"$ 好 ", @"user@host ~/Documents/GitHub/project % " ]) {
      for (BOOL terminalView : {YES, NO}) {
        for (BOOL tapped : {NO, YES}) {
          FakeClient *iterm = [[FakeClient alloc] init];
          iterm.bundle = @"com.googlecode.iterm2";
          iterm.terminalView = terminalView;
          [iterm.committed appendString:prompt];
          [controller handleEvent:Shift(YES) client:iterm];
          [controller handleEvent:Shift(NO) client:iterm];
          assert(![controller willInterceptTabWithShift:NO]);  // no preview: Tab is the shell's
          assert(![controller handleEvent:Key(@"\t", kVK_Tab) client:iterm]);
          for (NSString *key in @[ @"s", @"u", @"3", @"c", @"l", @"3" ]) {
            assert(![controller handleEvent:Key(key) client:iterm]);
            [iterm.committed appendString:key];
          }
          assert(PKCandidatePanel.proof.visible);
          assert([[PKCandidatePanel.proof.content.segments componentsJoinedByString:@""] isEqualToString:@"你好"]);
          assert([controller willInterceptTabWithShift:NO] && ![controller willInterceptTabWithShift:YES]);
          assert(tapped ? [controller handleInterceptedTabWithShift:NO]
                        : [controller handleEvent:Key(@"\t", kVK_Tab) client:iterm]);
          assert([iterm.committed isEqualToString:prompt] && [iterm.marked isEqualToString:@"你好"]);
          assert([controller handleEvent:Key(@"\r", kVK_Return) client:iterm]);
          assert([iterm.committed isEqualToString:[prompt stringByAppendingString:@"你好"]] && iterm.marked.length == 0);
        }
      }
    }

    // Discord's editor ignores the range: the keys go one by one once the key is over, from IMK's Tab and the event tap's.
    for (NSString *before in @[ @"", @"哈囉 " ]) {
      for (BOOL tapped : {NO, YES}) {
        FakeClient *discord = [[FakeClient alloc] init];
        discord.bundle = @"com.hnc.Discord";
        discord.slateEditor = YES;
        [discord.committed appendString:before];
        [controller handleEvent:Shift(YES) client:discord];
        [controller handleEvent:Shift(NO) client:discord];
        for (NSString *key in @[ @"s", @"u", @"3", @"c", @"l", @"3" ]) {
          assert(![controller handleEvent:Key(key) client:discord]);
          [discord.committed appendString:key];
        }
        discord.inKey = !tapped;
        assert(tapped ? [controller handleInterceptedTabWithShift:NO]
                      : [controller handleEvent:Key(@"\t", kVK_Tab) client:discord]);
        [discord endKey];
        assert([discord.marked isEqualToString:@"你好"]);  // else Chromium lets Tab move the focus
        // The keys are replaced in a block on the main queue; a busy machine delivers it later than a fixed wait.
        for (NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:5];
             ![discord.committed isEqualToString:before] && limit.timeIntervalSinceNow > 0;) {
          [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
        if (![discord.committed isEqualToString:before] || ![discord.marked isEqualToString:@"你好"]) {
          NSLog(@"Discord, tapped %d: committed \"%@\", marked \"%@\"", tapped, discord.committed, discord.marked);
        }
        assert([discord.committed isEqualToString:before] && [discord.marked isEqualToString:@"你好"]);
        assert([controller handleEvent:Key(@"\r", kVK_Return) client:discord]);
        assert([discord.committed isEqualToString:[before stringByAppendingString:@"你好"]] && discord.marked.length == 0);
      }
    }

    // The reverse: English typed in 中 decodes inline without needing Tab (Return commits in 中),
    // while Tab still commits the English and switches to 英.
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
    Type(controller, client, @"hello");
    assert([client.marked isEqualToString:@"hello"]);
    assert(!PKCandidatePanel.hint.visible && PKCandidatePanel.shared.visible);
    assert([controller handleEvent:Key(@"\r", kVK_Return) client:client]);
    assert([client.committed hasSuffix:@"hello"] && client.marked.length == 0);
    assert([controller handleEvent:Key(@"r") client:client]);  // still in 中
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
    Type(controller, client, @"hello");
    assert([client.marked isEqualToString:@"hello"]);
    assert([controller handleEvent:Key(@"\t", kVK_Tab) client:client]);
    assert([client.committed hasSuffix:@"hello"] && client.marked.length == 0 && !PKCandidatePanel.hint.visible);
    assert(![controller handleEvent:Key(@"r") client:client]);  // now in 英
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];
    // With MixedInput on, inline English stays active even if ZhuyinToEnglish was turned off earlier.
    [NSUserDefaults.standardUserDefaults setBool:NO forKey:@"ZhuyinToEnglish"];
    Type(controller, client, @"hello");
    assert([client.marked isEqualToString:@"hello"] && !PKCandidatePanel.hint.visible);
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
    // With both MixedInput and ZhuyinToEnglish off: no inline English and no Tab preview.
    [NSUserDefaults.standardUserDefaults setBool:NO forKey:@"MixedInput"];
    Type(controller, client, @"hello");
    assert(![client.marked isEqualToString:@"hello"]);
    assert(!PKCandidatePanel.hint.visible && (!PKCandidatePanel.proof.visible || PKCandidatePanel.proof.content.replacedText == nil));
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"MixedInput"];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"ZhuyinToEnglish"];
    // Real Zhuyin is left alone, even when it spells something: "su " is ㄋㄧ as well as "su".
    Type(controller, client, @"su ");
    assert(!PKCandidatePanel.proof.visible || PKCandidatePanel.proof.content.replacedText == nil);
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];

    // System-level intercepted Tab (CGEventTap path): consumes Tab during 中→英 and 英→中,
    // and passes through when nothing would be handled.
    assert(![controller willInterceptTabWithShift:NO]);
    assert(![controller handleInterceptedTabWithShift:NO]);
    Type(controller, client, @"hello");
    assert([controller willInterceptTabWithShift:NO]);
    assert([controller handleInterceptedTabWithShift:NO]);
    assert([client.committed hasSuffix:@"hello"] && client.marked.length == 0);
    assert(![controller willInterceptTabWithShift:NO]);
    assert(![controller handleInterceptedTabWithShift:NO]);
    for (NSString *key in @[ @"j", @"i", @"3" ]) {
      assert(![controller handleEvent:Key(key) client:client]);
      [client.committed appendString:key];
    }
    assert(![controller willInterceptTabWithShift:YES]);
    assert([controller willInterceptTabWithShift:NO]);
    assert(![controller handleInterceptedTabWithShift:YES]);
    assert([controller handleInterceptedTabWithShift:NO]);
    assert([client.marked isEqualToString:@"我"]);
    assert(![controller syncCapsLockUnlessComposing]);  // the light waits for the composition's end
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
    assert([controller syncCapsLockUnlessComposing]);
    // Terminals cannot replace text before the caret: English hint/Tab intercept must stay off.
    FakeClient *terminal = [[FakeClient alloc] init];
    terminal.bundle = @"com.apple.Terminal";
    [controller handleEvent:Shift(YES) client:terminal];
    [controller handleEvent:Shift(NO) client:terminal];
    for (NSString *key in @[ @"j", @"i", @"3" ]) {
      assert(![controller handleEvent:Key(key) client:terminal]);
      [terminal.committed appendString:key];
    }
    assert(![controller willInterceptTabWithShift:NO]);
    assert(![controller handleInterceptedTabWithShift:NO]);
    [controller handleEvent:Shift(YES) client:terminal];
    [controller handleEvent:Shift(NO) client:terminal];

    // With its setting on (off by default), each Caps Lock press switches 中/英; the lock it
    // leaves on does not capitalize.
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:@"CapsLockToggle"];
    PressCapsLock(controller, client, YES);
    NSUInteger beforeCaps = client.committed.length;
    assert([controller handleEvent:Key(@"R", 0, NSEventModifierFlagCapsLock) client:client]);
    assert([client.committed hasSuffix:@"r"] && client.committed.length == beforeCaps + 1);
    assert(![controller handleEvent:Key(@"R", 0, NSEventModifierFlagCapsLock | NSEventModifierFlagShift) client:client]);
    PressCapsLock(controller, client, NO);
    assert([controller handleEvent:Key(@"r") client:client] && client.marked.length);  // back in 中
    NSString *typedR = client.marked;
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
    // Back in 中 with the lock on (after Shift switched), letters are still Zhuyin keys.
    PressCapsLock(controller, client, YES);
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];
    assert([controller handleEvent:Key(@"R", 0, NSEventModifierFlagCapsLock) client:client] && [client.marked isEqualToString:typedR]);
    while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
    PressCapsLock(controller, client, NO);
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];  // leave it in 中

    // Issue #261 root-cause tests: never synthetically turn Caps Lock ON on Shift/Tab/focus;
    // only clear a hardware lock left ON by a physical Caps Lock press when leaving English or Project Key.
    {
      __block BOOL hardwareCapsLock = NO;
      __block int clearCalls = 0;
      [PKInputController setCapsLockClearHook:^BOOL {
        if (!hardwareCapsLock) return NO;
        hardwareCapsLock = NO;
        clearCalls++;
        return YES;
      }];
      [PKInputController setCapsLockQueryHook:^BOOL {
        return hardwareCapsLock;
      }];

      auto isEnglish = [&]() -> BOOL {
        BOOL handled = [controller handleEvent:Key(@"r") client:client];
        if (handled) {
          while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
          return NO;
        }
        [client.committed appendString:@"r"];
        [controller handleEvent:Key(@" ", kVK_Space) client:client];
        [client.committed appendString:@" "];
        return YES;
      };

      // 1. Shift-only switching with CapsLockToggle=ON must NEVER mutate system Caps Lock.
      assert(!isEnglish());
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // 中 -> 英
      assert(isEnglish() && !hardwareCapsLock && clearCalls == 0);
      [controller deactivateServer:client];
      [controller activateServer:client];
      assert(isEnglish() && !hardwareCapsLock && clearCalls == 0);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // 英 -> 中
      assert(!isEnglish() && !hardwareCapsLock && clearCalls == 0);

      // 2. Pure physical Caps Lock 中 <-> 英 keeps LED ON in 英 and OFF in 中 with 0 synthetic clears.
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // 中 -> 英
      assert(isEnglish() && hardwareCapsLock && clearCalls == 0);
      hardwareCapsLock = NO;
      PressCapsLock(controller, client, NO);  // 英 -> 中
      assert(!isEnglish() && !hardwareCapsLock && clearCalls == 0);

      // 3. Caps Lock (中 -> 英, lock ON) then Shift (英 -> 中): clears lock once and suppresses OFF echo.
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // 中 -> 英
      assert(isEnglish() && hardwareCapsLock && clearCalls == 0);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // 英 -> 中
      assert(!isEnglish() && !hardwareCapsLock && clearCalls == 1);
      PressCapsLock(controller, client, NO);  // synthetic OFF echo must be ignored
      assert(!isEnglish() && clearCalls == 1);
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // next physical press works: 中 -> 英
      assert(isEnglish() && hardwareCapsLock && clearCalls == 1);
      hardwareCapsLock = NO;
      PressCapsLock(controller, client, NO);  // back to 中
      assert(!isEnglish() && clearCalls == 1);

      // 4. Shift (中 -> 英, lock OFF) then physical Caps Lock (英 -> 中, hardware turns ON):
      //    clears lock once; 2ms duplicate lock=ON must NOT break suppression of the following lock=0 echo.
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // 中 -> 英 (lock stays OFF)
      assert(isEnglish() && !hardwareCapsLock && clearCalls == 1);
      hardwareCapsLock = YES;
      gCapsLockTimestamp += 10;
      [controller handleEvent:CapsLock(YES, gCapsLockTimestamp) client:client];  // clears hardwareCapsLock -> NO
      assert(!isEnglish() && !hardwareCapsLock && clearCalls == 2);
      [controller handleEvent:CapsLock(YES, gCapsLockTimestamp + 0.002) client:client];  // 2ms duplicate of physical press
      [controller handleEvent:CapsLock(NO, gCapsLockTimestamp + 0.005) client:client];   // synthetic OFF echo
      [controller handleEvent:CapsLock(NO, gCapsLockTimestamp + 0.007) client:client];   // duplicate of synthetic OFF echo
      assert(!isEnglish() && clearCalls == 2);  // stayed in 中
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // next physical press still switches 中 -> 英
      assert(isEnglish() && hardwareCapsLock && clearCalls == 2);

      // 5. Deactivate while lock ON (in 英) clears lock; delayed OFF echo after reactivate stays suppressed.
      [controller deactivateServer:client];
      assert(!hardwareCapsLock && clearCalls == 3);
      [controller activateServer:client];
      assert(isEnglish() && !hardwareCapsLock && clearCalls == 3);
      PressCapsLock(controller, client, NO);  // delayed echo from deactivateServer:
      assert(isEnglish() && clearCalls == 3);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // back to 中
      assert(!isEnglish() && clearCalls == 3);

      // 6. Electron Tab conversion (英 -> 中 with lock ON) defers clear until composition ends.
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // 中 -> 英
      assert(isEnglish() && hardwareCapsLock && clearCalls == 3);
      assert(![controller handleEvent:Key(@"\r", kVK_Return) client:client]);
      [client.committed setString:@""];
      for (NSString *key in @[ @"j", @"i", @"3" ]) {
        assert(![controller handleEvent:Key(key) client:client]);
        [client.committed appendString:key];
      }
      assert([controller handleInterceptedTabWithShift:NO]);
      assert([client.marked isEqualToString:@"我"]);
      assert(![controller syncCapsLockUnlessComposing]);
      assert(hardwareCapsLock && clearCalls == 3);  // still waiting while composing
      while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
      assert([controller syncCapsLockUnlessComposing]);
      assert(!hardwareCapsLock && clearCalls == 4);
      PressCapsLock(controller, client, NO);  // synthetic OFF echo
      assert(!isEnglish() && clearCalls == 4);

      // 7. ShowModeBadge=NO still clears lock when leaving English mode.
      [NSUserDefaults.standardUserDefaults setBool:NO forKey:@"ShowModeBadge"];
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // 中 -> 英
      assert(isEnglish() && hardwareCapsLock && clearCalls == 4);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // 英 -> 中
      assert(!isEnglish() && !hardwareCapsLock && clearCalls == 5);
      PressCapsLock(controller, client, NO);  // synthetic OFF echo (also clears gCapsLockClearedToOff)
      assert(!isEnglish() && clearCalls == 5);
      [NSUserDefaults.standardUserDefaults removeObjectForKey:@"ShowModeBadge"];

      // 8. After a synthetic OFF echo is consumed, a subsequent real lock=0 (e.g. external tool
      //    toggled Caps Lock ON without sending flagsChanged(ON)) is NOT swallowed as a stale echo.
      PressCapsLock(controller, client, NO);  // switches 中 -> 英 because gCapsLockClearedToOff was reset
      assert(isEnglish() && clearCalls == 5);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // back to 中
      assert(!isEnglish() && clearCalls == 5);

      // 9. Password / Secure Input field: entering clears an inherited lock once, then pressing
      //    Caps Lock inside the password field leaves Caps Lock ON so users can type uppercase passwords.
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // 中 -> 英 (lock ON)
      assert(isEnglish() && hardwareCapsLock && clearCalls == 5);
      [PKInputController setSecureInputOverrideForTest:1];
      [controller handleEvent:Key(@"a") client:client];  // triggers syncContextPolicy -> enters password field
      assert(!hardwareCapsLock && clearCalls == 6);
      PressCapsLock(controller, client, NO);  // synthetic OFF echo from entering password field
      // User presses Caps Lock inside the password field (in 英, then also verify in 中): must stay ON!
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);
      assert(hardwareCapsLock && clearCalls == 6);
      hardwareCapsLock = NO;
      PressCapsLock(controller, client, NO);
      [PKInputController setSecureInputOverrideForTest:0];
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];  // leave password & return to 中
      assert(!isEnglish() && clearCalls == 6);
      // Enter password field directly from 中 and press Caps Lock: must NOT clear it back OFF!
      [PKInputController setSecureInputOverrideForTest:1];
      [controller handleEvent:Key(@"a") client:client];
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);
      assert(hardwareCapsLock && clearCalls == 6);
      hardwareCapsLock = NO;
      PressCapsLock(controller, client, NO);
      [PKInputController setSecureInputOverrideForTest:-1];
      [controller handleEvent:Key(@"a") client:client];  // sync back to normal field
      while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];

      // 10. Stale [NSEvent modifierFlags] reporting CapsLock=ON during activateServer: right after
      //     deactivateServer: or syncContextPolicy:(secureInput=YES) cleared HID Caps Lock must NOT
      //     erase echo suppression for the in-flight lock=0 flagsChanged.
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // 中 -> 英 (lock ON)
      assert(isEnglish() && hardwareCapsLock && clearCalls == 6);
      [PKInputController setEventCapsLockOverrideForTest:1];  // simulate stale WindowServer modifierFlags
      [controller deactivateServer:client];                   // clears hardwareCapsLock -> NO, sets echo
      assert(!hardwareCapsLock && clearCalls == 7);
      [controller activateServer:client];                     // must consult live HID state and keep echo
      [PKInputController setEventCapsLockOverrideForTest:0];
      PressCapsLock(controller, client, NO);                  // in-flight synthetic lock=0 echo: suppressed!
      assert(isEnglish() && clearCalls == 7);
      // Direct activation into a password field with stale modifierFlags=ON also preserves echo suppression.
      hardwareCapsLock = YES;
      [PKInputController setEventCapsLockOverrideForTest:1];
      [PKInputController setSecureInputOverrideForTest:1];
      [controller activateServer:client];                     // syncContextPolicy clears lock -> NO
      assert(!hardwareCapsLock && clearCalls == 8);
      [PKInputController setEventCapsLockOverrideForTest:0];
      [PKInputController setSecureInputOverrideForTest:0];
      [controller handleEvent:Key(@"a") client:client];       // leave password field (in 英)
      PressCapsLock(controller, client, NO);                  // in-flight synthetic lock=0 echo: suppressed!
      assert(isEnglish() && clearCalls == 8);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];       // back to 中
      assert(!isEnglish() && clearCalls == 8);

      // 11. Secure input becomes active without activateServer:, and the VERY FIRST event is a
      //     physical Caps Lock ON press: must preserve the lock the user just turned on for their password.
      [PKInputController setSecureInputOverrideForTest:1];
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);
      assert(hardwareCapsLock && clearCalls == 8);
      [controller handleEvent:Key(@"a") client:client];
      assert(hardwareCapsLock && clearCalls == 8);
      hardwareCapsLock = NO;
      PressCapsLock(controller, client, NO);
      [PKInputController setSecureInputOverrideForTest:0];
      [controller handleEvent:Key(@"a") client:client];       // sync back to normal field (in 中)
      while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];

      // 12. IMK commitComposition: ending a Tab-converted composition clears the deferred Caps Lock.
      hardwareCapsLock = YES;
      PressCapsLock(controller, client, YES);  // 中 -> 英
      assert(isEnglish() && hardwareCapsLock && clearCalls == 8);
      assert(![controller handleEvent:Key(@"\r", kVK_Return) client:client]);
      [client.committed setString:@""];
      for (NSString *key in @[ @"j", @"i", @"3" ]) {
        assert(![controller handleEvent:Key(key) client:client]);
        [client.committed appendString:key];
      }
      assert([controller handleInterceptedTabWithShift:NO]);
      assert([client.marked isEqualToString:@"我"]);
      assert(hardwareCapsLock && clearCalls == 8);  // deferred while composing
      [controller commitComposition:client];
      assert(!hardwareCapsLock && clearCalls == 9);
      PressCapsLock(controller, client, NO);  // synthetic OFF echo
      assert(!isEnglish() && clearCalls == 9);

      [PKInputController setEventCapsLockOverrideForTest:-1];
      [PKInputController setSecureInputOverrideForTest:-1];
      [PKInputController setCapsLockQueryHook:nil];
      [PKInputController setCapsLockClearHook:nil];
    }
    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"CapsLockToggle"];

    // Faulty IMK clients (throwing attributedSubstringFromRange:, selectedRange, or lineHeightRectangle:,
    // or returning a plain NSString) must never abort handleEvent: or swallow Delete / English keys.
    [client.committed setString:@"m"];
    client.marked = @"";
    client.throwOnSubstring = YES;
    client.throwOnLineRect = YES;
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];  // now in 英
    for (NSString *key in @[ @"a", @"s", @"d", @"f", @"j", @"i", @"3" ]) {
      assert(![controller handleEvent:Key(key) client:client]);
    }
    assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:client]);
    [controller handleEvent:Shift(YES) client:client];
    [controller handleEvent:Shift(NO) client:client];  // back in 中
    assert([controller handleEvent:Key(@"j") client:client]);
    assert([controller handleEvent:Key(@"i") client:client]);
    assert([controller handleEvent:Key(@"3") client:client]);
    assert([client.marked isEqualToString:@"我"]);
    assert(client.lastSetMarkedReplacementRange.location == NSNotFound &&
           client.lastSetMarkedReplacementRange.length == 0);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    client.throwOnSubstring = NO;
    client.throwOnLineRect = NO;
    client.throwOnSelectedRange = YES;
    assert([controller handleEvent:Key(@"j") client:client]);
    assert([controller handleEvent:Key(@"i") client:client]);
    assert([controller handleEvent:Key(@"3") client:client]);
    assert([client.marked isEqualToString:@"我"]);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    client.throwOnSelectedRange = NO;
    client.returnNonAttributedSubstring = YES;
    assert([controller handleEvent:Key(@"j") client:client]);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    client.returnNonAttributedSubstring = NO;

    // Pending-reading-only commit ends the composition via setMarkedText:@"" rather than insertText:@"".
    [NSUserDefaults.standardUserDefaults setBool:NO forKey:@"Abbreviated"];
    client.emptyInsertCount = 0;
    client.emptyMarkedClearCount = 0;
    assert([controller handleEvent:Key(@"m") client:client]);  // ㄩ pending only
    assert([client.marked isEqualToString:@"ㄩ"]);
    [controller commitComposition:client];
    assert(client.marked.length == 0 && client.emptyInsertCount == 0 && client.emptyMarkedClearCount > 0);
    assert(client.lastSetMarkedReplacementRange.location == NSNotFound &&
           client.lastSetMarkedReplacementRange.length == 0);

    // A host clearing its display alone leaves the first reading in the engine.
    Type(controller, client, @"j");
    assert([client.marked isEqualToString:@"ㄨ"]);
    client.marked = @"";
    Type(controller, client, @"i");
    assert([client.marked isEqualToString:@"ㄨㄛ"]);
    Type(controller, client, @"3");
    assert([client.marked isEqualToString:@"我"]);
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);

    // In contrast, each session boundary drops the pending first reading.
    auto checkInterruptedReading = [&](auto interrupt) {
      Type(controller, client, @"j");
      assert([client.marked isEqualToString:@"ㄨ"]);
      interrupt();
      Type(controller, client, @"i");
      assert([client.marked isEqualToString:@"ㄛ"]);
      assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    };
    checkInterruptedReading([&] { [controller commitComposition:client]; });
    checkInterruptedReading([&] { assert(![controller handleEvent:nil client:client]); });
    checkInterruptedReading([&] { [controller activateServer:client]; });
    checkInterruptedReading([&] {
      [controller deactivateServer:client];
      [controller activateServer:client];
    });

    // Browser search fields can end the mark immediately after the first input.
    FakeClient *search = [[FakeClient alloc] init];
    search.bundle = @"com.google.Chrome";
    auto interruptSearch = [&] {
      [search.committed setString:@""];
      Type(controller, search, @"j");
      assert([search.marked isEqualToString:@"ㄨ"]);
      [controller commitComposition:search];
    };
    interruptSearch();
    Type(controller, search, @"i3");
    assert([search.marked isEqualToString:@"我"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    interruptSearch();
    [search.committed setString:@"ㄨ"];
    Type(controller, search, @"i");
    assert(search.committed.length == 0 && [search.marked isEqualToString:@"ㄨㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    // Chromium never lets IMK read the kept symbol back; a caret still before it
    // shows that only the focus moved.
    [search.committed setString:@""];
    Type(controller, search, @"j");
    assert([search.marked isEqualToString:@"ㄨ"] && search.markedCaret == 0);
    [controller commitComposition:search];
    [search.committed setString:@"ㄨ"];
    search.caretAtStart = YES;
    search.throwOnSubstring = YES;
    Type(controller, search, @"i");
    assert(search.committed.length == 0 && [search.marked isEqualToString:@"ㄨㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    // Instagram swaps in a new field with an icon beside the text, which moves it sideways.
    interruptSearch();
    [search.committed setString:@"ㄨ"];
    search.lineRectForIndex = ^NSRect(NSUInteger) { return NSMakeRect(246, 600, 0, 20); };
    Type(controller, search, @"i");
    assert(search.committed.length == 0 && [search.marked isEqualToString:@"ㄨㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    // Another field on the same line is farther away.
    search.lineRectForIndex = nil;
    interruptSearch();
    search.lineRectForIndex = ^NSRect(NSUInteger) { return NSMakeRect(355, 600, 0, 20); };
    Type(controller, search, @"i");
    assert([search.marked isEqualToString:@"ㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    search.lineRectForIndex = nil;
    search.caretAtStart = NO;
    search.throwOnSubstring = NO;
    // Safari does not report the lost mark: the symbol is plain text by the next key.
    search.bundle = @"com.apple.Safari";
    [controller activateServer:search];
    [search.committed setString:@""];
    Type(controller, search, @"j");
    [search.committed setString:@"ㄨ"];
    search.lineRectForIndex = ^NSRect(NSUInteger) { return NSMakeRect(246, 600, 0, 20); };
    Type(controller, search, @"i");
    assert(search.committed.length == 0 && [search.marked isEqualToString:@"ㄨㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    search.lineRectForIndex = nil;
    search.bundle = @"com.google.Chrome";
    [controller activateServer:search];
    interruptSearch();
    [search.committed setString:@"X"];
    Type(controller, search, @"i");
    assert([search.committed isEqualToString:@"X"] && [search.marked isEqualToString:@"ㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    interruptSearch();
    [search.committed setString:@"漢"];
    search.throwOnSubstring = YES;
    search.lineRectForIndex = ^NSRect(NSUInteger) { return NSMakeRect(218, 600, 0, 20); };
    Type(controller, search, @"i");
    assert([search.committed isEqualToString:@"漢"] && [search.marked isEqualToString:@"ㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    search.throwOnSubstring = NO;
    interruptSearch();
    search.lineRectForIndex = ^NSRect(NSUInteger) { return NSMakeRect(400, 600, 0, 20); };
    Type(controller, search, @"i");
    assert([search.marked isEqualToString:@"ㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    interruptSearch();
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    Type(controller, search, @"i");
    assert([search.marked isEqualToString:@"ㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];

    interruptSearch();
    [controller deactivateServer:search];
    [controller activateServer:search];
    Type(controller, search, @"i3");
    assert([search.marked isEqualToString:@"我"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:search];
    interruptSearch();
    FakeClient *another = [[FakeClient alloc] init];
    another.bundle = search.bundle;
    another.lineRectForIndex = search.lineRectForIndex;
    Type(controller, another, @"i");
    assert([another.marked isEqualToString:@"ㄛ"]);
    [controller handleEvent:Key(@"\x1b", kVK_Escape) client:another];

    // Floating panels (e.g. Raycast) may re-activate without a prior deactivateServer:;
    // activateServer: must clear stale composition/choosing state so Delete passes through to the app.
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:@"Abbreviated"];
    Type(controller, client, @"ji3");
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);
    assert(PKCandidatePanel.shared.visible);
    [controller activateServer:client];
    assert(!PKCandidatePanel.shared.visible);
    assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:client]);

    // nil event (FB11472618) commits safely and returns NO; hidePalettes hides open panels.
    Type(controller, client, @"ji3");
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);
    assert(PKCandidatePanel.shared.visible);
    [controller hidePalettes];
    assert(!PKCandidatePanel.shared.visible);
    assert(![controller handleEvent:nil client:client]);
    assert(client.marked.length == 0);

    // The bundle identifier is a synchronous XPC call: read once per client and on activation,
    // not on every key, while privacy and terminal policy still follow each new client at once.
    {
      client.bundleLookupCount = 0;
      for (int i = 0; i < 2; i++) {
        assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:client]);
        assert(![controller handleEvent:Key(@"\x7f", kVK_Delete, 0, NSEventTypeKeyUp) client:client]);
        [controller handleEvent:Shift(YES) client:client];
        [controller handleEvent:Shift(NO) client:client];
      }
      assert(client.bundleLookupCount == 0);
      assert([controller handleEvent:Key(@"r") client:client]);  // an even number of Shift presses: back in 中
      while (client.marked.length) [controller handleEvent:Key(@"\x1b", kVK_Escape) client:client];
      assert(client.bundleLookupCount == 0);

      [controller activateServer:client];
      assert(client.bundleLookupCount == 1);
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:client]);
      assert(client.bundleLookupCount == 1);

      FakeClient *vault = [[FakeClient alloc] init];
      vault.bundle = @"com.1password.1password";
      ProjectKey::DiagLog::Shared().clear();
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:vault]);
      assert(vault.bundleLookupCount == 1);
      assert(ProjectKey::DiagLog::Shared().formatReport().find("privacy_pause\tcom.1password.1password") != std::string::npos);
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:vault]);
      assert(vault.bundleLookupCount == 1);

      FakeClient *shell = [[FakeClient alloc] init];
      shell.bundle = @"com.apple.Terminal";
      ProjectKey::DiagLog::Shared().clear();
      [controller handleEvent:Shift(YES) client:shell];
      [controller handleEvent:Shift(NO) client:shell];
      assert(shell.bundleLookupCount == 1);
      assert(ProjectKey::DiagLog::Shared().formatReport().find("privacy_resume\tcom.apple.Terminal") != std::string::npos);
      for (NSString *key in @[ @"j", @"i", @"3" ]) {
        assert(![controller handleEvent:Key(key) client:shell]);
        [shell.committed appendString:key];
      }
      assert(![controller willInterceptTabWithShift:NO]);
      [controller handleEvent:Shift(YES) client:shell];
      [controller handleEvent:Shift(NO) client:shell];
      assert(shell.bundleLookupCount == 1);

      // An unreadable identifier is not kept: each event asks again, and learning stays paused until it reads.
      FakeClient *unknown = [[FakeClient alloc] init];
      unknown.bundle = nil;
      ProjectKey::DiagLog::Shared().clear();
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:unknown]);
      assert(ProjectKey::DiagLog::Shared().formatReport().find("privacy_pause") != std::string::npos);
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:unknown]);
      NSUInteger unreadLookups = unknown.bundleLookupCount;
      assert(unreadLookups >= 2);
      unknown.bundle = @"org.projectkey.test";
      ProjectKey::DiagLog::Shared().clear();
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:unknown]);
      assert(ProjectKey::DiagLog::Shared().formatReport().find("privacy_resume\torg.projectkey.test") != std::string::npos);
      NSUInteger readLookups = unknown.bundleLookupCount;
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:unknown]);
      assert(unknown.bundleLookupCount == readLookups);
      ProjectKey::DiagLog::Shared().clear();
    }

    // The menu opens with the current mode, read-only, as the Windows language bar words it.
    {
      NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
      [prefs setInteger:1 forKey:@"InterfaceLanguage"];  // 繁體中文 interface
      [prefs setBool:NO forKey:PKFullWidthToggleKey];
      auto modeStatus = [&] {
        NSMenu *menu = [controller menu];
        assert(menu.itemArray.count >= 2);
        NSMenuItem *status = menu.itemArray[0];
        assert(!status.enabled && status.action == nil);
        assert(menu.itemArray[1].separatorItem);
        return status.title;
      };
      assert(![controller handleEvent:Key(@"\x7f", kVK_Delete) client:client]);
      assert([modeStatus() isEqualToString:@"繁體中文"]);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];
      assert([modeStatus() isEqualToString:@"英文"]);
      [controller handleEvent:Shift(YES) client:client];
      [controller handleEvent:Shift(NO) client:client];
      [prefs setBool:YES forKey:PKSimplifiedKey];
      [prefs setBool:NO forKey:PKTraditionalChineseKey];
      assert([modeStatus() isEqualToString:@"簡體中文"]);
      [prefs removeObjectForKey:PKSimplifiedKey];
      [prefs removeObjectForKey:PKTraditionalChineseKey];
      [prefs setBool:YES forKey:PKFullWidthToggleKey];
      assert([modeStatus() isEqualToString:@"繁體中文 · 半形"]);
      assert([controller handleEvent:Key(@" ", kVK_Space, NSEventModifierFlagShift) client:client]);
      assert([modeStatus() isEqualToString:@"繁體中文 · 全形"]);
      [prefs setInteger:2 forKey:@"InterfaceLanguage"];  // 简体中文 interface
      assert([modeStatus() isEqualToString:@"繁体中文 · 全角"]);
      [prefs setInteger:3 forKey:@"InterfaceLanguage"];  // English interface
      assert([modeStatus() isEqualToString:@"Traditional Chinese · Full width"]);
      [prefs setInteger:4 forKey:@"InterfaceLanguage"];  // Japanese interface
      assert([modeStatus() isEqualToString:@"繁体字中国語 · 全角"]);
      assert([controller handleEvent:Key(@" ", kVK_Space, NSEventModifierFlagShift) client:client]);
      assert([modeStatus() isEqualToString:@"繁体字中国語 · 半角"]);
      [prefs setInteger:3 forKey:@"InterfaceLanguage"];
      assert([modeStatus() isEqualToString:@"Traditional Chinese · Half width"]);
      [prefs removeObjectForKey:PKFullWidthToggleKey];
      [prefs removeObjectForKey:@"InterfaceLanguage"];
    }

    // Track the insertion point on the same line, across wraps and after cursor movement.
    [NSUserDefaults.standardUserDefaults setInteger:0 forKey:@"ProofPreview"];
    client.lineRectForIndex = ^NSRect(NSUInteger index) {
      return NSMakeRect(200 + index * 14, 600, 0, 20);
    };
    // 電腦, not 今天: by now 今天 may come out as the date macro, whose length the indices below can't assume.
    Type(controller, client, @"2u04sl3");  // 電腦: all on one line
    assert(PKCandidatePanel.shared.visible);
    assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, NSMakeRect(200 + 2 * 14, 600, 0, 20)));
    client.lineRectForIndex = ^NSRect(NSUInteger index) {
      if (index < 2) return NSMakeRect(700 + index * 14, 600, 0, 20);
      return NSMakeRect(40 + (index - 2) * 14, 580, 0, 20);
    };
    Type(controller, client, @"su3cl3");  // 電腦你好: wrapped onto line 2 (y = 580)
    assert([client.marked length] == 4);
    assert(PKCandidatePanel.shared.visible);
    assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, NSMakeRect(40 + 2 * 14, 580, 0, 20)));
    assert([controller handleEvent:Key(@"", kVK_LeftArrow) client:client]);
    assert([controller handleEvent:Key(@" ", kVK_Space) client:client]);  // choosing on line 2
    assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, client.lineRectForIndex(client.markedCaret)));
    assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);  // close candidates
    assert([controller handleEvent:Key(@"", kVK_Home) client:client]);
    assert([controller handleEvent:Key(@"", kVK_RightArrow) client:client]);  // caret back on line 1
    assert(NSEqualRects(PKCandidatePanel.proof.anchorRect, NSMakeRect(700 + 14, 600, 0, 20)));
    // A client may reject the end offset but know the final character's position.
    client.lineRectForIndex = ^NSRect(NSUInteger index) {
      return index == 4 ? NSZeroRect : NSMakeRect(700 + index * 14, 600, 0, 20);
    };
    assert([controller handleEvent:Key(@"", kVK_End) client:client]);
    assert(NSEqualRects(PKCandidatePanel.proof.anchorRect, NSMakeRect(700 + 4 * 14, 600, 0, 20)));
    assert([controller handleEvent:Key(@"", kVK_Home) client:client]);
    client.lineRectForIndex = ^NSRect(NSUInteger index) {
      return index == 0 ? NSMakeRect(700, 600, 0, 20) : NSMakeRect(0, 0, 0, 20);
    };
    assert([controller handleEvent:Key(@"", kVK_End) client:client]);
    assert(NSEqualRects(PKCandidatePanel.proof.anchorRect, NSMakeRect(700 + 4 * 20, 600, 0, 20)));
    while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    // A web editor can return the previous layout until the key event finishes.
    // Its inline coordinates point near the start, not at the insertion point.
    client.layoutRange = NSMakeRange(37, 2);
    client.documentRect = ^NSRect(NSRange range) {
      assert(range.length == 0 && range.location >= 37);
      return NSMakeRect(753 + (range.location - 37) * 14, 600, 0, 20);
    };
    Type(controller, client, @"2u04sl3");  // 電腦
    assert(NSMinX(PKCandidatePanel.shared.anchorRect) == 781);
    Type(controller, client, @"u");  // ㄧ
    assert(client.markedCaret == 3);
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == 781);
    client.layoutRange = NSMakeRange(37, 3);
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.08]];
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == 781);
    if (PKCandidatePanel.shared.visible) assert(NSMinX(PKCandidatePanel.shared.anchorRect) == 781);
    client.documentRect = ^NSRect(NSRange range) {
      if (!range.length) return NSZeroRect;
      return NSMakeRect(753 + (range.location - 37) * 14, 600, 14, 20);
    };
    client.layoutRange = NSMakeRange(37, 2);
    assert([controller handleEvent:Key(@"", kVK_Delete) client:client]);
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == 781);
    while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    client.documentRect = nil;
    // Electron exposes the two converted characters, but no inline geometry
    // for the pending reading or the insertion point, even after layout.
    client.lineRectForIndex = ^NSRect(NSUInteger index) {
      return index < 2 ? NSMakeRect(555 + index * 14, 622, 1, 13) : NSZeroRect;
    };
    Type(controller, client, @"2u04sl3");
    assert(NSMinX(PKCandidatePanel.shared.anchorRect) == 583);
    Type(controller, client, @"u");
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == 583);
    Type(controller, client, @"0");
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == 583);
    while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    // A nonempty but stale rectangle must not pull the panel back to the
    // beginning of the line. The next layout notification supplies the real x.
    __block CGFloat reported = 600;
    client.lineRectForIndex = ^NSRect(NSUInteger index) {
      return NSMakeRect(reported, 500, 1, 20);
    };
    Type(controller, client, @"2u04sl3");
    CGFloat beforeX = NSMinX(PKCandidatePanel.shared.anchorRect);
    reported = beforeX - 50;
    Type(controller, client, @"su3");  // converted syllable advances even if the host stalls
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) > beforeX);
    reported = beforeX + 14;
    // The recheck is a dispatch_after on the main queue; a busy machine delivers it later than a fixed wait.
    for (NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:5];
         NSMinX(PKCandidatePanel.proof.anchorRect) != reported && limit.timeIntervalSinceNow > 0;) {
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    }
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == reported);
    while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    // The independent input window stays at the placeholder even as the
    // sentence grows, and follows the field if the host scrolls.
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:PKInputWindowKey];
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:PKTypingCandidatesKey];
    // #65: the placeholder can have a plausible but stale position during keyDown.
    __block int samples = 0;
    client.lineRectForIndex = ^NSRect(NSUInteger) {
      if (++samples == 1) return NSMakeRect(8, 24, 1, 20);
      return NSMakeRect(reported, 500, 1, 20);
    };
    Type(controller, client, @"su3");
    assert(!PKCandidatePanel.shared.visible && !PKCandidatePanel.proof.visible);
    reported = 620;
    for (NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:5];
         !PKCandidatePanel.proof.visible && limit.timeIntervalSinceNow > 0;) {
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    }
    assert(PKCandidatePanel.proof.visible);
    if (PKCandidatePanel.shared.visible) assert(NSMinX(PKCandidatePanel.shared.anchorRect) == reported);
    assert(client.markedCaret == 0 && NSMinX(PKCandidatePanel.proof.anchorRect) == reported);
    Type(controller, client, @"cl3u");
    assert([client.marked isEqualToString:@"\u3000"] && NSMinX(PKCandidatePanel.proof.anchorRect) == reported);
    // A transient terminal coordinate during the next key must not move either panel.
    reported = 8;
    Type(controller, client, @"0");
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == 620);
    if (PKCandidatePanel.shared.visible) assert(NSMinX(PKCandidatePanel.shared.anchorRect) == 620);
    reported = 650;  // genuine scroll after layout
    for (NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:5];
         NSMinX(PKCandidatePanel.proof.anchorRect) != reported && limit.timeIntervalSinceNow > 0;) {
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    }
    assert(NSMinX(PKCandidatePanel.proof.anchorRect) == reported);
    while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKInputWindowKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKTypingCandidatesKey];
    client.lineRectForIndex = nil;
    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"ProofPreview"];

    // Switching to an app (e.g. Chrome) before an input field is focused fires activateServer:
    // with an invalid lineRect: the mode indicator must not flash at the bottom-left corner,
    // and should appear once when the user subsequently clicks an input field.
    id savedShowMode = [NSUserDefaults.standardUserDefaults objectForKey:PKShowModeOnFocusKey];
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:PKShowModeOnFocusKey];
    [PKModeIndicator.shared hide];
    client.lineRectForIndex = ^NSRect(NSUInteger) { return NSZeroRect; };
    [controller activateServer:client];
    assert(!PKModeIndicator.shared.visible);
    client.lineRectForIndex = ^NSRect(NSUInteger) { return NSMakeRect(0, 0, 0, 20); };
    [controller activateServer:client];
    assert(!PKModeIndicator.shared.visible);
    client.throwOnLineRect = YES;
    [controller activateServer:client];
    assert(!PKModeIndicator.shared.visible);
    client.throwOnLineRect = NO;
    client.lineRectForIndex = ^NSRect(NSUInteger) { return NSMakeRect(320, 520, 0, 20); };
    [controller activateServer:client];
    assert(PKModeIndicator.shared.visible && NSMinX(PKModeIndicator.shared.frame) == 320);
    [PKModeIndicator.shared hide];
    client.lineRectForIndex = nil;
    if (savedShowMode) {
      [NSUserDefaults.standardUserDefaults setObject:savedShowMode forKey:PKShowModeOnFocusKey];
    } else {
      [NSUserDefaults.standardUserDefaults removeObjectForKey:PKShowModeOnFocusKey];
    }

    // Issue #65: with inline candidates off in an async-layout host (e.g. LINE), the first
    // candidate lookup can receive NSZeroRect before layout settles. Wait for the deferred
    // anchor check instead of flashing at (0, 0) and gliding up from the bottom-left corner.
    {
      [NSUserDefaults.standardUserDefaults setBool:NO forKey:PKTypingCandidatesKey];
      [NSUserDefaults.standardUserDefaults setInteger:2 forKey:@"ProofPreview"];
      [NSUserDefaults.standardUserDefaults setInteger:2 forKey:@"ChoosingProof"];
      [PKCandidatePanel.shared hide];
      [PKCandidatePanel.proof hide];
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];

      auto waitForCandidates = [] {
        for (NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:5];
             !PKCandidatePanel.shared.visible && limit.timeIntervalSinceNow > 0;) {
          [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
        assert(PKCandidatePanel.shared.visible);
      };
      __block NSRect asyncRect = NSZeroRect;
      client.lineRectForIndex = ^NSRect(NSUInteger) { return asyncRect; };
      Type(controller, client, @"su3");  // 你
      assert(!PKCandidatePanel.shared.visible);
      assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
      assert(!PKCandidatePanel.shared.visible);  // deferred while anchor is NSZeroRect

      asyncRect = NSMakeRect(620, 420, 0, 20);
      waitForCandidates();
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, asyncRect));
      assert([PKCandidatePanel.shared valueForKey:@"morphTimer"] == nil);
      while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];

      // A host that never reports valid geometry still shows the panel after the retry,
      // and a subsequent valid anchor snaps instead of gliding from (0, 0).
      asyncRect = NSZeroRect;
      Type(controller, client, @"su3");
      assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
      assert(!PKCandidatePanel.shared.visible);
      waitForCandidates();
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, NSZeroRect));
      [PKCandidatePanel.shared show:PKCandidatePanel.shared.content below:NSMakeRect(620, 420, 0, 20)];
      assert([PKCandidatePanel.shared valueForKey:@"morphTimer"] == nil);
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, NSMakeRect(620, 420, 0, 20)));
      while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);

      // LINE can initially return nonzero screen coordinates for the first character.
      asyncRect = NSMakeRect(8, 24, 0, 20);
      Type(controller, client, @"su3cl3");
      assert([controller handleEvent:Key(@"", kVK_Home) client:client]);
      assert(client.markedCaret == 0);
      assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
      assert(!PKCandidatePanel.shared.visible);
      asyncRect = NSMakeRect(620, 420, 0, 20);
      waitForCandidates();
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, asyncRect));
      [PKCandidatePanel.shared show:PKCandidatePanel.shared.content below:NSMakeRect(680, 450, 0, 20)];
      assert([PKCandidatePanel.shared valueForKey:@"morphTimer"] == nil);
      while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);

      // #163: moving through an open list at the first character keeps the panel in place while the
      // host reports a stale position during keyDown, and still follows a real move while the key repeats.
      const NSRect settled = NSMakeRect(620, 420, 0, 20);
      asyncRect = settled;
      Type(controller, client, @"su3cl3");
      assert([controller handleEvent:Key(@"", kVK_Home) client:client]);
      assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
      waitForCandidates();
      asyncRect = NSMakeRect(4, -20, 0, 20);
      assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, settled));
      // Nor does one that lasts until the first check after each key (24 ms), but not the second (48 ms).
      __block NSDate *pressed;
      client.lineRectForIndex = ^NSRect(NSUInteger) {
        return -pressed.timeIntervalSinceNow < 0.04 ? NSMakeRect(4, -20, 0, 20) : settled;
      };
      for (int press = 0; press < 2; ++press) {
        pressed = NSDate.date;
        assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
        assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, settled));
      }
      // Repeated keys can confirm it, but releasing the key brings the panel back.
      for (int press = 0; press < 5; ++press) {
        pressed = NSDate.date;
        assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.03]];
      }
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, settled));
      client.lineRectForIndex = ^NSRect(NSUInteger) { return asyncRect; };
      asyncRect = NSMakeRect(620, 460, 0, 20);
      for (int press = 0; press < 10 && !NSEqualRects(PKCandidatePanel.shared.anchorRect, asyncRect); ++press) {
        assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.03]];  // the fastest key repeat
      }
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, asyncRect));
      while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);

      // At the start of a composition (panelCaret == 0), fall back to the first grapheme's
      // glyph bounds when zero-length firstRectForCharacterRange: returns NSZeroRect.
      [PKCandidatePanel.shared hide];
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
      client.lineRectForIndex = ^NSRect(NSUInteger) { return NSZeroRect; };
      client.layoutRange = NSMakeRange(10, 1);
      client.documentRect = ^NSRect(NSRange range) {
        if (!range.length) return NSZeroRect;
        return NSMakeRect(500, 480, 16, 20);
      };
      Type(controller, client, @"su3");
      assert([controller handleEvent:Key(@"", kVK_LeftArrow) client:client]);
      assert(client.markedCaret == 0);
      assert([controller handleEvent:Key(@"", kVK_DownArrow) client:client]);
      waitForCandidates();
      assert(NSEqualRects(PKCandidatePanel.shared.anchorRect, NSMakeRect(500, 480, 0, 20)));
      while (client.marked.length) assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);

      client.documentRect = nil;
      client.lineRectForIndex = nil;
      [NSUserDefaults.standardUserDefaults removeObjectForKey:PKTypingCandidatesKey];
      [NSUserDefaults.standardUserDefaults removeObjectForKey:@"ProofPreview"];
      [NSUserDefaults.standardUserDefaults removeObjectForKey:@"ChoosingProof"];
    }

    // deactivateServer: drops the retained client proxy so a stale Tab intercept cannot touch it.
    Type(controller, client, @"hello");
    [controller deactivateServer:client];
    assert(![controller willInterceptTabWithShift:NO]);
    assert(![controller handleInterceptedTabWithShift:NO]);

    // Bare test executables have no bundle identifier: Tab intercept and OCR permission services stay inactive.
    PKStartInputServices();
    assert(!PKTabEventTapActive());
    {
      NSString *prefix = [PKInputMethodBundleID stringByAppendingString:@"."];
      assert([PKQueryOcrPermissionNotification hasPrefix:prefix]);
      assert([PKRequestOcrPermissionNotification hasPrefix:prefix]);
      assert([PKOcrPermissionStatusNotification hasPrefix:prefix]);
      assert(![PKQueryOcrPermissionNotification isEqualToString:PKRequestOcrPermissionNotification]);
      assert(![PKQueryOcrPermissionNotification isEqualToString:PKOcrPermissionStatusNotification]);
      assert(![PKRequestOcrPermissionNotification isEqualToString:PKOcrPermissionStatusNotification]);

      __block BOOL queryObserved = NO;
      id observer = [NSDistributedNotificationCenter.defaultCenter
          addObserverForName:PKQueryOcrPermissionNotification
                      object:nil
                       queue:NSOperationQueue.mainQueue
                  usingBlock:^(NSNotification *) { queryObserved = YES; }];
      PKQueryOcrPermission();
      NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:1.0];
      while (!queryObserved && [deadline timeIntervalSinceNow] > 0) {
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
      }
      [NSDistributedNotificationCenter.defaultCenter removeObserver:observer];
      assert(queryObserved);

      // Verify the reply path and JSON payload keys ("granted", "requested") for both query and request
      // on a test-scoped notification channel so live Settings windows never receive synthetic states.
      NSString *testStatusNotification =
          [NSString stringWithFormat:@"%@.TestOcrPermissionStatus.%d", PKInputMethodBundleID, getpid()];
      auto checkReply = ^(BOOL requested, BOOL expectedGranted) {
        __block BOOL hookCalled = NO;
        __block NSDictionary *reply = nil;
        PKSetOcrPermissionHooksForTest(
            requested ? ^BOOL { assert(false && "query hook must not run for request"); return NO; }
                      : ^BOOL { hookCalled = YES; return expectedGranted; },
            requested ? ^BOOL { hookCalled = YES; return expectedGranted; }
                      : ^BOOL { assert(false && "request hook must not run for query"); return NO; },
            testStatusNotification);
        id statusObserver = [NSDistributedNotificationCenter.defaultCenter
            addObserverForName:testStatusNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *note) {
                      NSString *json = [note.object isKindOfClass:NSString.class] ? note.object : nil;
                      if (!json) return;
                      NSData *data = [json dataUsingEncoding:NSUTF8StringEncoding];
                      id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
                      if ([parsed isKindOfClass:NSDictionary.class]) reply = parsed;
                    }];
        PKHandleOcrPermissionNotificationForTest(requested);
        NSDate *replyDeadline = [NSDate dateWithTimeIntervalSinceNow:1.0];
        while (!reply && [replyDeadline timeIntervalSinceNow] > 0) {
          [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
        [NSDistributedNotificationCenter.defaultCenter removeObserver:statusObserver];
        PKSetOcrPermissionHooksForTest(nil, nil, nil);
        assert(hookCalled);
        assert(reply != nil);
        assert([reply[@"granted"] isKindOfClass:NSNumber.class]);
        assert([reply[@"requested"] isKindOfClass:NSNumber.class]);
        assert([reply[@"granted"] boolValue] == expectedGranted);
        assert([reply[@"requested"] boolValue] == requested);
      };
      checkReply(NO, NO);
      checkReply(NO, YES);
      checkReply(YES, NO);
      checkReply(YES, YES);
    }

    // Hotkey matching helpers: lone modifiers (distinguishing left/right), function keys, and combos.
    {
      ProjectKey::HotkeyBinding rightOpt{kVK_RightOption, 0};
      assert(ProjectKey::MatchesDictationDown(rightOpt, kVK_RightOption, NSEventModifierFlagOption | 0x40, true));
      assert(!ProjectKey::MatchesDictationDown(rightOpt, kVK_Option, NSEventModifierFlagOption | 0x20, true));
      assert(!ProjectKey::MatchesDictationDown(rightOpt, kVK_RightOption, NSEventModifierFlagOption | NSEventModifierFlagShift | 0x40, true));
      assert(ProjectKey::MatchesDictationUp(rightOpt, kVK_RightOption, 0, true));
      assert(!ProjectKey::MatchesDictationUp(rightOpt, kVK_RightOption, NSEventModifierFlagOption | 0x40, true));

      ProjectKey::HotkeyBinding f5{kVK_F5, 0};
      assert(ProjectKey::MatchesDictationDown(f5, kVK_F5, 0, false));
      assert(!ProjectKey::MatchesDictationDown(f5, kVK_F5, 0, true));
      assert(ProjectKey::MatchesDictationUp(f5, kVK_F5, 0, false));

      ProjectKey::HotkeyBinding combo{kVK_ANSI_D, NSEventModifierFlagControl | NSEventModifierFlagOption};
      assert(ProjectKey::MatchesDictationDown(combo, kVK_ANSI_D, NSEventModifierFlagControl | NSEventModifierFlagOption, false));
      assert(!ProjectKey::MatchesDictationDown(combo, kVK_ANSI_D, NSEventModifierFlagControl, false));
      assert(ProjectKey::MatchesDictationUp(combo, kVK_ANSI_D, NSEventModifierFlagControl | NSEventModifierFlagOption, false));
      assert(ProjectKey::MatchesDictationUp(combo, kVK_Control, NSEventModifierFlagOption, true));
      assert(!ProjectKey::MatchesDictationUp(combo, kVK_Shift, NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagShift, true));

      assert(ProjectKey::IsDefaultEmojiHotkey({kVK_ANSI_Grave, NSEventModifierFlagShift}));
      assert(!ProjectKey::IsDefaultEmojiHotkey({kVK_ANSI_E, NSEventModifierFlagControl}));
      assert(!ProjectKey::MatchesShortcut({kVK_RightOption, 0}, kVK_RightOption, NSEventModifierFlagOption));
    }

    // Custom SimplifiedKey: old Ctrl+Shift+F passes through; custom Ctrl+Opt+S toggles 繁/簡.
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:PKSimplifiedKey];
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:PKSimplifiedToggleKey];
    [NSUserDefaults.standardUserDefaults setInteger:kVK_ANSI_S forKey:PKSimplifiedKeyCodeKey];
    [NSUserDefaults.standardUserDefaults setInteger:(NSEventModifierFlagControl | NSEventModifierFlagOption)
                                             forKey:PKSimplifiedModifiersKey];
    assert(![controller handleEvent:Key(@"f", kVK_ANSI_F, NSEventModifierFlagControl | NSEventModifierFlagShift) client:client]);
    assert([controller handleEvent:Key(@"s", kVK_ANSI_S, NSEventModifierFlagControl | NSEventModifierFlagOption) client:client]);
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKSimplifiedKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKSimplifiedToggleKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKSimplifiedKeyCodeKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKSimplifiedModifiersKey];

    // #182: Ctrl+Shift+; types ： from the characters the system's layout gives the key, not the test's.
    {
      [NSUserDefaults.standardUserDefaults setInteger:1 forKey:PKControlPunctuationKey];
      CGEventRef press = CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_Semicolon, true);
      CGEventSetFlags(press, static_cast<CGEventFlags>(kCGEventFlagMaskControl | kCGEventFlagMaskShift));
      NSEvent *colon = [NSEvent eventWithCGEvent:press];
      CFRelease(press);
      Type(controller, client, @"2u04sl3");  // 電腦, not 今天, which can expand to a date
      BOOL handled = [controller handleEvent:colon client:client];
      [NSUserDefaults.standardUserDefaults removeObjectForKey:PKControlPunctuationKey];
      assert(handled && [client.marked isEqualToString:@"電腦："]);
      assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client]);
      assert(client.marked.length == 0);
    }

    // #240: Option-layer ASCII punctuation on non-US macOS layouts (e.g. German ⌥5/6/8/9/⇧7 -> [ ] { } \)
    // types Chinese punctuation instead of passing through as an Option shortcut; US non-ASCII Option
    // symbols (e.g. ⌥8 -> •) still pass through untouched.
    {
      [client.committed setString:@""];
      assert([controller handleEvent:Key(@"[", kVK_ANSI_5, NSEventModifierFlagOption) client:client]);
      assert([client.marked isEqualToString:@"「"]);
      assert([controller handleEvent:Key(@"]", kVK_ANSI_6, NSEventModifierFlagOption) client:client]);
      assert([client.marked isEqualToString:@"「」"]);
      assert([controller handleEvent:Key(@"\r", kVK_Return) client:client]);
      assert([client.committed isEqualToString:@"「」"] && client.marked.length == 0);
      assert([controller handleEvent:Key(@"\\", kVK_ANSI_7, NSEventModifierFlagOption | NSEventModifierFlagShift) client:client]);
      assert([client.committed isEqualToString:@"「」、"]);
      assert([controller handleEvent:Key(@"{", kVK_ANSI_8, NSEventModifierFlagOption) client:client]);
      assert([client.marked isEqualToString:@"『"]);
      assert([controller handleEvent:Key(@"\x1b", kVK_Escape) client:client] && client.marked.length == 0);
      assert(![controller handleEvent:Key(@"•", kVK_ANSI_8, NSEventModifierFlagOption) client:client]);
      assert(![controller handleEvent:Key(@"5", kVK_ANSI_Keypad5, NSEventModifierFlagOption | NSEventModifierFlagNumericPad) client:client]);
    }

    // Custom EmojiKey: ~ commits standalone ～ immediately, while custom Ctrl+E sets KeyEvent::emojiList.
    [NSUserDefaults.standardUserDefaults setBool:YES forKey:PKEmojiListKey];
    [NSUserDefaults.standardUserDefaults setInteger:kVK_ANSI_E forKey:PKEmojiKeyCodeKey];
    [NSUserDefaults.standardUserDefaults setInteger:NSEventModifierFlagControl forKey:PKEmojiModifiersKey];
    [client.committed setString:@""];
    assert([controller handleEvent:Key(@"~", kVK_ANSI_Grave, NSEventModifierFlagShift) client:client]);
    assert(client.marked.length == 0);
    assert(!PKCandidatePanel.shared.visible);
    assert([client.committed isEqualToString:@"～"]);
    assert(ProjectKey::MatchesShortcut(
        {static_cast<uint16_t>([NSUserDefaults.standardUserDefaults integerForKey:PKEmojiKeyCodeKey]),
         static_cast<NSEventModifierFlags>([NSUserDefaults.standardUserDefaults integerForKey:PKEmojiModifiersKey])},
        kVK_ANSI_E, NSEventModifierFlagControl));
    assert(!ProjectKey::IsDefaultEmojiHotkey(
        {static_cast<uint16_t>([NSUserDefaults.standardUserDefaults integerForKey:PKEmojiKeyCodeKey]),
         static_cast<NSEventModifierFlags>([NSUserDefaults.standardUserDefaults integerForKey:PKEmojiModifiersKey])}));
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKEmojiListKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKEmojiKeyCodeKey];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:PKEmojiModifiersKey];

    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"CandidatePosition"];
    [NSUserDefaults.standardUserDefaults removeObjectForKey:@"Abbreviated"];
    // Exercise the settings through the same defaults and IMK events as the input method.
    NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
    [prefs setInteger:5 forKey:PKKeyboardLayoutKey];
    [prefs setBool:YES forKey:PKTypingCandidatesKey];
    [prefs setBool:YES forKey:PKDigitPicksKey];
    FakeClient *pinyinClient = [FakeClient new];
    PKInputController *pinyin = [[PKInputController alloc] init];
    Type(pinyin, pinyinClient, @"shi");
    PKPanelContent *numbered = PKCandidatePanel.shared.content;
    assert(numbered.selectedRow == 0 && numbered.rows.firstObject.count > 1);
    NSString *picked = numbered.rows.firstObject[1];
    assert([pinyin handleEvent:Key(@"2", kVK_ANSI_2) client:pinyinClient]);
    assert([pinyinClient.committed isEqualToString:picked] && !pinyinClient.marked.length);
    [prefs setBool:NO forKey:PKDigitPicksKey];
    [prefs setInteger:2 forKey:PKCompositionLimitKey];
    [pinyinClient.committed setString:@""];
    Type(pinyin, pinyinClient, @"nihaonihaonihao");
    assert(pinyinClient.committed.length && pinyinClient.marked.length);
    [pinyin handleEvent:Key(@"\x1b", kVK_Escape) client:pinyinClient];
    for (NSString *key in @[PKKeyboardLayoutKey, PKTypingCandidatesKey, PKDigitPicksKey, PKCompositionLimitKey]) {
      [prefs removeObjectForKey:key];
    }
    // On-screen keyboard (#38): menu toggle, full Zhuyin sentence typing + commit, idle punctuation,
    // idle backspace, ABC + Shift page, and ensuring hardware typing is unaffected when hidden.
    {
      [prefs setInteger:0 forKey:@"ProofPreview"];  // exercise the composing keyboard with its proof row visible
      FakeClient *oskClient = [FakeClient new];
      PKInputController *oskController = [[PKInputController alloc] init];
      [oskController activateServer:oskClient];
      // Prime client binding as a focused field does.
      assert(![oskController handleEvent:Key(@"", 0) client:oskClient]);

      // By its action, as its title follows the system's language.
      auto oskItem = [&] {
        NSMenu *menu = [oskController menu];
        NSInteger at = [menu indexOfItemWithTarget:nil andAction:@selector(toggleOnScreenKeyboard:)];
        assert(at >= 0);
        return [menu itemAtIndex:at];
      };
      assert(oskItem().state == NSControlStateValueOff);
      assert(!PKOnScreenKeyboard.shared.visible);

      [oskController toggleOnScreenKeyboard:nil];
      assert(PKOnScreenKeyboard.shared.visible);
      assert(oskItem().state == NSControlStateValueOn);

      PKOnScreenKeyboard *osk = PKOnScreenKeyboard.shared;
      // Avoid 今天, which can expand to a date macro.
      for (NSString *k in @[ @"ㄉ", @"ㄧ", @"ㄢ", @"ˋ", @"ㄋ", @"ㄠ", @"ˇ" ]) {
        assert([osk tapKeyWithLabel:k]);
      }
      assert(oskClient.marked.length > 0);
      assert(!PKCandidatePanel.shared.visible);
      assert([osk tapKeyWithLabel:@"送出 ⏎"]);
      assert(!oskClient.marked.length);
      assert([oskClient.committed isEqualToString:@"電腦"]);

      assert([osk tapIdlePunctuation:@"！"]);
      assert([oskClient.committed isEqualToString:@"電腦！"]);
      assert([osk tapKeyWithLabel:@"⌫"]);
      assert([oskClient.committed isEqualToString:@"電腦"]);

      assert([osk tapKeyWithLabel:@"ABC"]);
      assert([osk tapKeyWithLabel:@"⇧"]);
      assert([osk tapKeyWithLabel:@"H"]);
      assert([osk tapKeyWithLabel:@"i"]);
      assert([oskClient.committed isEqualToString:@"電腦Hi"]);
      assert([osk tapKeyWithLabel:@"中"]);

      // The keyboard follows the layout set while it is open: 許氏 types ㄅ with b.
      [prefs setInteger:2 forKey:PKKeyboardLayoutKey];
      [oskController activateServer:oskClient];
      assert([osk tapKeyWithLabel:@"ㄅ"]);
      assert([oskClient.marked isEqualToString:@"ㄅ"]);
      [oskController handleEvent:Key(@"\x1b", kVK_Escape) client:oskClient];

      // So does switching 繁簡 to a layout of its own, without the badge too: 大千 types ㄅ with 1.
      [prefs setBool:YES forKey:PKSimplifiedKey];
      [prefs setBool:YES forKey:PKSimplifiedToggleKey];
      [prefs setInteger:0 forKey:PKSimplifiedKeyboardLayoutKey];
      [prefs setBool:NO forKey:PKShowModeBadgeKey];
      for (int i = 0; i < 2; i++) {  // whichever of 繁 and 簡 it starts in
        assert([oskController handleEvent:Key(@"f", kVK_ANSI_F, NSEventModifierFlagControl | NSEventModifierFlagShift) client:oskClient]);
        assert([osk tapKeyWithLabel:@"ㄅ"]);
        assert([oskClient.marked isEqualToString:@"ㄅ"]);
        [oskController handleEvent:Key(@"\x1b", kVK_Escape) client:oskClient];
      }
      for (NSString *key in @[ PKSimplifiedKey, PKSimplifiedToggleKey, PKSimplifiedKeyboardLayoutKey, PKShowModeBadgeKey, PKKeyboardLayoutKey ]) {
        [prefs removeObjectForKey:key];
      }

      [oskController toggleOnScreenKeyboard:nil];
      assert(!PKOnScreenKeyboard.shared.visible);
      assert(oskItem().state == NSControlStateValueOff);

      // Opened while composing, it takes over the Tab hint beside the candidates too.
      [prefs setBool:YES forKey:PKTypingCandidatesKey];
      [prefs setBool:NO forKey:@"MixedInput"];  // which would show the English itself
      [prefs setBool:YES forKey:@"ZhuyinToEnglish"];
      Type(oskController, oskClient, @"jam");
      assert(PKCandidatePanel.hint.visible);
      NSString *offered = PKCandidatePanel.hint.content.keyHint;
      [oskController toggleOnScreenKeyboard:nil];
      PKPanelContent *moved = [osk valueForKeyPath:@"view.panelContent"];
      assert(!PKCandidatePanel.hint.visible && moved.rows.count && moved.replacedText.length);
      assert([moved.keyHint isEqualToString:offered]);
      [oskController handleEvent:Key(@"\x1b", kVK_Escape) client:oskClient];
      [oskController toggleOnScreenKeyboard:nil];
      for (NSString *key in @[ PKTypingCandidatesKey, @"MixedInput", @"ZhuyinToEnglish" ]) [prefs removeObjectForKey:key];
      [prefs removeObjectForKey:@"ProofPreview"];
    }

    // Keypad keys type themselves even without the numeric pad flag, as Deskflow sends them;
    // the digit row stays Zhuyin.
    FakeClient *keypadClient = [FakeClient new];
    PKInputController *keypad = [[PKInputController alloc] init];
    struct { NSString *characters; unsigned short keyCode; } keypadKeys[] = {
        {@"0", kVK_ANSI_Keypad0}, {@"1", kVK_ANSI_Keypad1}, {@"2", kVK_ANSI_Keypad2}, {@"3", kVK_ANSI_Keypad3},
        {@"4", kVK_ANSI_Keypad4}, {@"5", kVK_ANSI_Keypad5}, {@"6", kVK_ANSI_Keypad6}, {@"7", kVK_ANSI_Keypad7},
        {@"8", kVK_ANSI_Keypad8}, {@"9", kVK_ANSI_Keypad9}, {@".", kVK_ANSI_KeypadDecimal},
        {@"*", kVK_ANSI_KeypadMultiply}, {@"+", kVK_ANSI_KeypadPlus}, {@"/", kVK_ANSI_KeypadDivide},
        {@"-", kVK_ANSI_KeypadMinus}, {@"=", kVK_ANSI_KeypadEquals}};
    for (auto &key : keypadKeys) {
      for (NSEventModifierFlags flags : {NSEventModifierFlags(0), NSEventModifierFlags(NSEventModifierFlagNumericPad)}) {
        assert(![keypad handleEvent:Key(key.characters, key.keyCode, flags) client:keypadClient]);
        assert(!keypadClient.marked.length);
      }
    }
    assert([keypad handleEvent:Key(@"1", kVK_ANSI_1) client:keypadClient]);
    assert([keypadClient.marked isEqualToString:@"ㄅ"]);
    [keypad handleEvent:Key(@"\x1b", kVK_Escape) client:keypadClient];

    // 送出後重選注音詞: Shift+Delete right after a sentence is sent replaces a word of it in the document.
    {
      [prefs setBool:YES forKey:@"ZhuyinReconversion"];
      FakeClient *reviewClient = [FakeClient new];
      PKInputController *review = [[PKInputController alloc] init];
      [reviewClient.committed setString:@"前"];
      Type(review, reviewClient, @"t/6g4");
      assert([review handleEvent:Key(@"\r", kVK_Return) client:reviewClient]);
      NSString *sent = [reviewClient.committed copy];
      assert(sent.length == 3);
      assert([review handleEvent:Key(@"\x7f", kVK_Delete, NSEventModifierFlagShift) client:reviewClient]);
      assert(PKCandidatePanel.shared.visible && [reviewClient.committed isEqualToString:sent]);
      NSString *word = PKCandidatePanel.shared.content.rows[0][0];
      assert([review handleEvent:Key(@"\r", kVK_Return) client:reviewClient]);
      assert([reviewClient.committed isEqualToString:[@"前" stringByAppendingString:word]]);
      assert(![reviewClient.committed isEqualToString:sent] && !reviewClient.marked.length);
      assert(!PKCandidatePanel.shared.visible);
      [prefs removeObjectForKey:@"ZhuyinReconversion"];
    }

    // Sandboxed per-app IntlDataCache invalidation (Issue #77): removes only stale per-app pairs
    // missing Project Key NUL-terminated markers while leaving global, up-to-date, unrelated,
    // non-regular, unreadable, oversized, and symlinked files alone.
    {
      namespace fs = std::filesystem;
      fs::path systemCacheDir = ProjectKey::DarwinUserCacheDirectory();
      assert(!systemCacheDir.empty() && fs::is_directory(systemCacheDir));

      std::string tmpl = (fs::temp_directory_path() / "projectkey-intlcache-XXXXXX").string();
      char *created = mkdtemp(tmpl.data());
      assert(created != nullptr);
      fs::path root(created);
      auto writeBytes = [](const fs::path &path, const std::string &bytes) {
        std::ofstream out(path, std::ios::binary);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        assert(out.good());
      };

      const std::string bundleID = "org.projectkey.inputmethod.ProjectKey";
      const std::string bundlePath = "/Users/test/Library/Input Methods/ProjectKey.app";
      const std::string modeID = "org.projectkey.inputmethod.ProjectKey.Bopomofo";
      const std::vector<std::string> markers = {bundleID, bundlePath, modeID};

      // Top-level global cache (missing markers) must never be removed.
      writeBytes(root / ProjectKey::kIntlDataCacheHeader, "global-header");
      writeBytes(root / ProjectKey::kIntlDataCacheIndex, "global-stale-index");

      // 1. Stale sandboxed app cache: both .le and .le.kbdx removed; sibling files preserved.
      fs::path staleApp = root / "com.example.stale";
      fs::create_directory(staleApp);
      writeBytes(staleApp / ProjectKey::kIntlDataCacheHeader, "stale-header");
      writeBytes(staleApp / ProjectKey::kIntlDataCacheIndex, std::string("hdr\0other.ime\0", 14));
      writeBytes(staleApp / "com.apple.scriptmanager2.le.cache", "keep-me");

      // 2. Prefix collision / relocated bundle path: modeID alone must not satisfy bundleID, and
      //    old /Library path or .app.staging suffix must not satisfy bundlePath.
      fs::path prefixApp = root / "com.example.prefix";
      fs::create_directory(prefixApp);
      writeBytes(prefixApp / ProjectKey::kIntlDataCacheHeader, "prefix-header");
      std::string prefixIndex("\x18\0", 2);
      prefixIndex += modeID;
      prefixIndex.push_back('\0');
      prefixIndex += bundlePath;
      prefixIndex.push_back('\0');
      writeBytes(prefixApp / ProjectKey::kIntlDataCacheIndex, prefixIndex);

      fs::path stagingApp = root / "com.example.staging";
      fs::create_directory(stagingApp);
      writeBytes(stagingApp / ProjectKey::kIntlDataCacheHeader, "staging-header");
      writeBytes(stagingApp / ProjectKey::kIntlDataCacheIndex,
                 bundleID + '\0' + modeID + '\0' + bundlePath + ".staging" + '\0');

      fs::path relocatedApp = root / "com.example.relocated";
      fs::create_directory(relocatedApp);
      writeBytes(relocatedApp / ProjectKey::kIntlDataCacheHeader, "reloc-header");
      std::string relocatedIndex;
      relocatedIndex += bundleID;
      relocatedIndex.push_back('\0');
      relocatedIndex += modeID;
      relocatedIndex.push_back('\0');
      relocatedIndex += "/Library/Input Methods/ProjectKey.app";
      relocatedIndex.push_back('\0');
      writeBytes(relocatedApp / ProjectKey::kIntlDataCacheIndex, relocatedIndex);

      // 3. Up-to-date sandboxed app cache (binary NULs and non-NUL padding before strings): preserved.
      fs::path freshApp = root / "com.example.fresh";
      fs::create_directory(freshApp);
      writeBytes(freshApp / ProjectKey::kIntlDataCacheHeader, "fresh-header");
      std::string freshIndex("\0\0hdr\x18", 6);
      freshIndex += bundleID;
      freshIndex.push_back('\0');
      freshIndex += bundlePath;
      freshIndex.push_back('\0');
      freshIndex += modeID;
      freshIndex.push_back('\0');
      writeBytes(freshApp / ProjectKey::kIntlDataCacheIndex, freshIndex);

      // 4. Incomplete pairs (orphan .le, orphan .le.kbdx) and 0-byte .le.kbdx: removed.
      fs::path orphanHeaderApp = root / "com.example.orphan.le";
      fs::create_directory(orphanHeaderApp);
      writeBytes(orphanHeaderApp / ProjectKey::kIntlDataCacheHeader, "orphan-header");

      fs::path orphanIndexApp = root / "com.example.orphan.kbdx";
      fs::create_directory(orphanIndexApp);
      writeBytes(orphanIndexApp / ProjectKey::kIntlDataCacheIndex, freshIndex);

      fs::path emptyIndexApp = root / "com.example.empty";
      fs::create_directory(emptyIndexApp);
      writeBytes(emptyIndexApp / ProjectKey::kIntlDataCacheHeader, "empty-header");
      writeBytes(emptyIndexApp / ProjectKey::kIntlDataCacheIndex, "");

      // 5. Unrelated app dir and depth-2 nested cache: untouched (1-level scan only).
      fs::path otherApp = root / "com.example.nocache";
      fs::create_directory(otherApp);
      writeBytes(otherApp / "other.dat", "data");
      fs::path nestedDir = otherApp / "nested";
      fs::create_directory(nestedDir);
      writeBytes(nestedDir / ProjectKey::kIntlDataCacheHeader, "nested-header");
      writeBytes(nestedDir / ProjectKey::kIntlDataCacheIndex, "nested-stale");

      // 6. Symlinked subdirectory, symlinked cache files, mixed symlink+regular pairs, and
      //    non-regular cache entry (directory): never followed or unlinked.
      std::string extTmpl = (fs::temp_directory_path() / "projectkey-intlcache-ext-XXXXXX").string();
      char *extCreated = mkdtemp(extTmpl.data());
      assert(extCreated != nullptr);
      fs::path extDir(extCreated);
      writeBytes(extDir / ProjectKey::kIntlDataCacheHeader, "ext-header");
      writeBytes(extDir / ProjectKey::kIntlDataCacheIndex, "ext-stale");
      fs::create_directory_symlink(extDir, root / "com.example.symlinkdir");

      fs::path symFileApp = root / "com.example.symlinkfile";
      fs::create_directory(symFileApp);
      fs::create_symlink(extDir / ProjectKey::kIntlDataCacheHeader, symFileApp / ProjectKey::kIntlDataCacheHeader);
      fs::create_symlink(extDir / ProjectKey::kIntlDataCacheIndex, symFileApp / ProjectKey::kIntlDataCacheIndex);

      fs::path mixedHeaderSymApp = root / "com.example.mixed.headersym";
      fs::create_directory(mixedHeaderSymApp);
      fs::create_symlink(extDir / ProjectKey::kIntlDataCacheHeader,
                         mixedHeaderSymApp / ProjectKey::kIntlDataCacheHeader);
      writeBytes(mixedHeaderSymApp / ProjectKey::kIntlDataCacheIndex, std::string("hdr\0other.ime\0", 14));

      fs::path mixedIndexSymApp = root / "com.example.mixed.indexsym";
      fs::create_directory(mixedIndexSymApp);
      writeBytes(mixedIndexSymApp / ProjectKey::kIntlDataCacheHeader, "mixed-header");
      fs::create_symlink(extDir / ProjectKey::kIntlDataCacheIndex,
                         mixedIndexSymApp / ProjectKey::kIntlDataCacheIndex);

      fs::path dirEntryApp = root / "com.example.direntry";
      fs::create_directory(dirEntryApp);
      writeBytes(dirEntryApp / ProjectKey::kIntlDataCacheHeader, "dir-entry-header");
      fs::create_directory(dirEntryApp / ProjectKey::kIntlDataCacheIndex);

      // 7. Oversized .le.kbdx (> kMaxIntlDataCacheIndexBytes): skipped rather than deleted.
      fs::path oversizedApp = root / "com.example.oversized";
      fs::create_directory(oversizedApp);
      writeBytes(oversizedApp / ProjectKey::kIntlDataCacheHeader, "oversized-header");
      fs::path oversizedIndex = oversizedApp / ProjectKey::kIntlDataCacheIndex;
      writeBytes(oversizedIndex, "x");
      assert(truncate(oversizedIndex.c_str(), static_cast<off_t>(ProjectKey::kMaxIntlDataCacheIndexBytes + 1)) == 0);

      // 8. Unreadable .le.kbdx: skipped rather than deleted blindly (when not running as root).
      fs::path unreadableApp = root / "com.example.unreadable";
      if (geteuid() != 0) {
        fs::create_directory(unreadableApp);
        writeBytes(unreadableApp / ProjectKey::kIntlDataCacheHeader, "unreadable-header");
        writeBytes(unreadableApp / ProjectKey::kIntlDataCacheIndex, "unreadable-index");
        assert(chmod((unreadableApp / ProjectKey::kIntlDataCacheIndex).c_str(), 0) == 0);
      }

      // Guard checks: empty root, non-existent root, empty markers, all-empty markers.
      assert(ProjectKey::InvalidateStaleSandboxedIntlCachesIn({}, markers) == 0);
      assert(ProjectKey::InvalidateStaleSandboxedIntlCachesIn(root / "does-not-exist", markers) == 0);
      assert(ProjectKey::InvalidateStaleSandboxedIntlCachesIn(root, {}) == 0);
      assert(ProjectKey::InvalidateStaleSandboxedIntlCachesIn(root, {"", ""}) == 0);

      size_t count = ProjectKey::InvalidateStaleSandboxedIntlCachesIn(root, markers);
      assert(count == 7);  // Four stale pairs, two orphans, and one empty index.

      assert(fs::exists(root / ProjectKey::kIntlDataCacheHeader));
      assert(fs::exists(root / ProjectKey::kIntlDataCacheIndex));
      assert(!fs::exists(staleApp / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(staleApp / ProjectKey::kIntlDataCacheIndex));
      assert(fs::exists(staleApp / "com.apple.scriptmanager2.le.cache"));
      assert(!fs::exists(prefixApp / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(prefixApp / ProjectKey::kIntlDataCacheIndex));
      assert(!fs::exists(stagingApp / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(stagingApp / ProjectKey::kIntlDataCacheIndex));
      assert(!fs::exists(relocatedApp / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(relocatedApp / ProjectKey::kIntlDataCacheIndex));
      assert(fs::exists(freshApp / ProjectKey::kIntlDataCacheHeader));
      assert(fs::exists(freshApp / ProjectKey::kIntlDataCacheIndex));
      assert(!fs::exists(orphanHeaderApp / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(orphanIndexApp / ProjectKey::kIntlDataCacheIndex));
      assert(!fs::exists(emptyIndexApp / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(emptyIndexApp / ProjectKey::kIntlDataCacheIndex));
      assert(fs::exists(otherApp / "other.dat"));
      assert(fs::exists(nestedDir / ProjectKey::kIntlDataCacheHeader));
      assert(fs::exists(nestedDir / ProjectKey::kIntlDataCacheIndex));
      assert(fs::exists(extDir / ProjectKey::kIntlDataCacheHeader));
      assert(fs::exists(extDir / ProjectKey::kIntlDataCacheIndex));
      assert(fs::is_symlink(symFileApp / ProjectKey::kIntlDataCacheHeader));
      assert(fs::is_symlink(symFileApp / ProjectKey::kIntlDataCacheIndex));
      assert(fs::is_symlink(mixedHeaderSymApp / ProjectKey::kIntlDataCacheHeader));
      assert(fs::exists(mixedHeaderSymApp / ProjectKey::kIntlDataCacheIndex));
      assert(fs::exists(mixedIndexSymApp / ProjectKey::kIntlDataCacheHeader));
      assert(fs::is_symlink(mixedIndexSymApp / ProjectKey::kIntlDataCacheIndex));
      assert(fs::exists(dirEntryApp / ProjectKey::kIntlDataCacheHeader));
      assert(fs::is_directory(dirEntryApp / ProjectKey::kIntlDataCacheIndex));
      assert(fs::exists(oversizedApp / ProjectKey::kIntlDataCacheHeader));
      assert(fs::exists(oversizedIndex));
      if (geteuid() != 0) {
        assert(fs::exists(unreadableApp / ProjectKey::kIntlDataCacheHeader));
        assert(fs::exists(unreadableApp / ProjectKey::kIntlDataCacheIndex));
      }

      // Second pass is a no-op once stale caches are cleared.
      assert(ProjectKey::InvalidateStaleSandboxedIntlCachesIn(root, markers) == 0);

      // Detailed invalidation reports whether KeyboardSettings.appex was stale (Issue #96),
      // and single-app invalidation targets only the named directory safely.
      fs::path keyboardSettingsDir = root / ProjectKey::kKeyboardSettingsBundleID;
      fs::create_directory(keyboardSettingsDir);
      writeBytes(keyboardSettingsDir / ProjectKey::kIntlDataCacheHeader, "ks-stale-header");
      writeBytes(keyboardSettingsDir / ProjectKey::kIntlDataCacheIndex, std::string("hdr\0other\0", 10));
      auto detailedStale = ProjectKey::InvalidateStaleSandboxedIntlCachesDetailedIn(root, markers);
      assert(detailedStale.invalidated == 1);
      assert(detailedStale.keyboardSettingsInvalidated);
      assert(!fs::exists(keyboardSettingsDir / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(keyboardSettingsDir / ProjectKey::kIntlDataCacheIndex));

      // Up-to-date KeyboardSettings cache must not trigger keyboardSettingsInvalidated.
      assert(!ProjectKey::IsSandboxedIntlCacheUpToDateForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      assert(!ProjectKey::HasStaleSandboxedIntlCacheForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      std::string keyboardSettingsFreshIndex;
      for (const std::string &marker : markers) {
        keyboardSettingsFreshIndex += marker;
        keyboardSettingsFreshIndex.push_back('\0');
      }
      writeBytes(keyboardSettingsDir / ProjectKey::kIntlDataCacheHeader, "ks-fresh-header");
      writeBytes(keyboardSettingsDir / ProjectKey::kIntlDataCacheIndex, keyboardSettingsFreshIndex);
      assert(ProjectKey::IsSandboxedIntlCacheUpToDateForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      assert(!ProjectKey::HasStaleSandboxedIntlCacheForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      auto detailedFresh = ProjectKey::InvalidateStaleSandboxedIntlCachesDetailedIn(root, markers);
      assert(detailedFresh.invalidated == 0);
      assert(!detailedFresh.keyboardSettingsInvalidated);
      assert(fs::exists(keyboardSettingsDir / ProjectKey::kIntlDataCacheHeader));
      assert(fs::exists(keyboardSettingsDir / ProjectKey::kIntlDataCacheIndex));

      // Single-app helpers reject path traversal and remove only stale caches.
      assert(!ProjectKey::IsSandboxedIntlCacheUpToDateForAppIn(root, "../escape", markers));
      assert(!ProjectKey::HasStaleSandboxedIntlCacheForAppIn(root, "../escape", markers));
      assert(!ProjectKey::InvalidateStaleSandboxedIntlCacheForAppIn(root, "../escape", markers));
      assert(!ProjectKey::InvalidateStaleSandboxedIntlCacheForAppIn(root, ".", markers));
      assert(!ProjectKey::InvalidateStaleSandboxedIntlCacheForAppIn(root, "..", markers));
      assert(!ProjectKey::InvalidateStaleSandboxedIntlCacheForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      writeBytes(keyboardSettingsDir / ProjectKey::kIntlDataCacheIndex, std::string("stale\0", 6));
      assert(ProjectKey::HasStaleSandboxedIntlCacheForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      assert(ProjectKey::InvalidateStaleSandboxedIntlCacheForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      assert(!ProjectKey::HasStaleSandboxedIntlCacheForAppIn(
          root, ProjectKey::kKeyboardSettingsBundleID, markers));
      assert(!fs::exists(keyboardSettingsDir / ProjectKey::kIntlDataCacheHeader));
      assert(!fs::exists(keyboardSettingsDir / ProjectKey::kIntlDataCacheIndex));

      if (geteuid() != 0) chmod((unreadableApp / ProjectKey::kIntlDataCacheIndex).c_str(), 0600);
      std::error_code ec;
      fs::remove_all(root, ec);
      fs::remove_all(extDir, ec);
    }
    // UI-order pasteboard detection, invalidation, and repair (Issue #120): tested against an
    // isolated private pasteboard name so the live AppleInputSourcesInUIOrderPasteboard is never
    // touched.
    {
      NSString *bundleID = @"org.projectkey.inputmethod.ProjectKey";
      NSDictionary *abcEntry = @{
        @"InputSourceKind" : @"Keyboard Layout",
        @"KeyboardLayout ID" : @252,
        @"KeyboardLayout Name" : @"ABC",
      };
      NSDictionary *pkEntry = @{
        @"Bundle ID" : bundleID,
        @"Input Mode" : @"org.projectkey.inputmethod.ProjectKey.Bopomofo",
        @"InputSourceKind" : @"Input Mode",
      };
      assert(ProjectKey::UIOrderPasteboardArrayContainsBundleID(@[ abcEntry, pkEntry ], bundleID));
      assert(!ProjectKey::UIOrderPasteboardArrayContainsBundleID(@[ abcEntry ], bundleID));
      assert(!ProjectKey::UIOrderPasteboardArrayContainsBundleID(@[], bundleID));
      assert(!ProjectKey::UIOrderPasteboardArrayContainsBundleID(nil, bundleID));
      assert(!ProjectKey::UIOrderPasteboardArrayContainsBundleID(@[ pkEntry ], @""));

      NSString *testPBNameStr =
          [NSString stringWithFormat:@"org.projectkey.test.UIOrderPasteboard.%d", (int)getpid()];
      CFStringRef testPBName = (__bridge CFStringRef)testPBNameStr;
      PasteboardRef testPB = nullptr;
      assert(PasteboardCreate(testPBName, &testPB) == noErr && testPB != nullptr);
      PasteboardItemID testItemID = reinterpret_cast<PasteboardItemID>(static_cast<uintptr_t>(0x4b62644d));

      auto writePlist = [&](id plistObj) {
        assert(PasteboardClear(testPB) == noErr);
        NSError *plistErr = nil;
        NSData *data = [NSPropertyListSerialization dataWithPropertyList:plistObj
                                                                  format:NSPropertyListBinaryFormat_v1_0
                                                                 options:0
                                                                   error:&plistErr];
        assert(data != nil && plistErr == nil);
        assert(PasteboardPutItemFlavor(testPB, testItemID, ProjectKey::UIOrderPasteboardFlavor(),
                                       (__bridge CFDataRef)data, kPasteboardFlavorNoFlags) == noErr);
      };

      // 1. Fresh install (not enabled): never clears pasteboard or posts notifications.
      writePlist(@[ abcEntry ]);
      int notifyCount = 0;
      auto recordNotify = [&]() { ++notifyCount; };
      assert(!ProjectKey::RepairUIOrderPasteboardDetailedIn(
                  testPBName, bundleID, false, nullptr, nullptr, recordNotify)
                  .invalidated);
      assert(notifyCount == 0);
      bool hasValidArray = false;
      assert(!ProjectKey::UIOrderPasteboardContainsBundleID(testPBName, bundleID, &hasValidArray));
      assert(hasValidArray);

      // 2. Poisoned pasteboard (enabled, only ABC): clears pasteboard and notifies.
      assert(ProjectKey::RepairUIOrderPasteboardDetailedIn(
                 testPBName, bundleID, true, nullptr, nullptr, recordNotify)
                 .invalidated);
      assert(notifyCount == 1);
      hasValidArray = true;
      assert(!ProjectKey::UIOrderPasteboardContainsBundleID(testPBName, bundleID, &hasValidArray));
      assert(!hasValidArray);
      PasteboardSynchronize(testPB);
      ItemCount count = 0;
      assert(PasteboardGetItemCount(testPB, &count) == noErr && count == 0);

      // 3. Empty pasteboard + enabled: no pasteboard clear needed, still notifies stale agents.
      assert(!ProjectKey::RepairUIOrderPasteboardDetailedIn(
                  testPBName, bundleID, true, nullptr, nullptr, recordNotify)
                  .invalidated);
      assert(notifyCount == 2);

      // 4. Non-array sentinel (0) + enabled: no pasteboard clear needed, still notifies stale agents.
      writePlist(@0);
      assert(!ProjectKey::RepairUIOrderPasteboardDetailedIn(
                  testPBName, bundleID, true, nullptr, nullptr, recordNotify)
                  .invalidated);
      assert(notifyCount == 3);

      // 5. Healthy pasteboard (ABC + Project Key) + enabled: keeps pasteboard intact, still notifies
      //    so any agent with a stale in-process UI-order cache reloads.
      writePlist(@[ abcEntry, pkEntry ]);
      assert(!ProjectKey::RepairUIOrderPasteboardDetailedIn(
                  testPBName, bundleID, true, nullptr, nullptr, recordNotify)
                  .invalidated);
      assert(notifyCount == 4);
      hasValidArray = false;
      assert(ProjectKey::UIOrderPasteboardContainsBundleID(testPBName, bundleID, &hasValidArray));
      assert(hasValidArray);

      PasteboardClear(testPB);
      CFRelease(testPB);
    }

    // Issue #220: global IntlDataCache verification, RepairUIOrderPasteboardDetailedIn ordering,
    // and PKUIOrderPasteboardGuard startup self-healing against isolated test pasteboards and
    // private distributed notification names.
    {
      namespace fs = std::filesystem;
      fs::path globalRoot = fs::temp_directory_path() /
                            ("pk-global-intlcache-" + std::to_string(getpid()) + "-" +
                             std::to_string(arc4random()));
      fs::create_directories(globalRoot);
      auto writeFile = [](const fs::path &path, const std::string &bytes) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      };
      std::vector<std::string> markers = {
        "org.projectkey.inputmethod.ProjectKey",
        "/Users/test/Library/Input Methods/ProjectKey.app",
      };
      std::string validIndex =
          std::string("org.projectkey.inputmethod.ProjectKey\0", 38) +
          std::string("/Users/test/Library/Input Methods/ProjectKey.app\0", 49);
      std::string prefixOnlyIndex =
          std::string("org.projectkey.inputmethod.ProjectKey.Bopomofo\0", 47) +
          std::string("/Users/test/Library/Input Methods/ProjectKey.app.staging\0", 57);

      assert(!ProjectKey::IsGlobalIntlCacheUpToDateIn(globalRoot / "missing", markers));
      writeFile(globalRoot / ProjectKey::kIntlDataCacheHeader, "hdr");
      assert(!ProjectKey::IsGlobalIntlCacheUpToDateIn(globalRoot, markers));
      fs::remove(globalRoot / ProjectKey::kIntlDataCacheHeader);
      writeFile(globalRoot / ProjectKey::kIntlDataCacheIndex, validIndex);
      assert(!ProjectKey::IsGlobalIntlCacheUpToDateIn(globalRoot, markers));
      writeFile(globalRoot / ProjectKey::kIntlDataCacheHeader, "hdr");
      assert(ProjectKey::IsGlobalIntlCacheUpToDateIn(globalRoot, markers));
      writeFile(globalRoot / ProjectKey::kIntlDataCacheIndex, std::string("other.ime\0", 10));
      assert(!ProjectKey::IsGlobalIntlCacheUpToDateIn(globalRoot, markers));
      writeFile(globalRoot / ProjectKey::kIntlDataCacheIndex, prefixOnlyIndex);
      assert(!ProjectKey::IsGlobalIntlCacheUpToDateIn(globalRoot, markers));
      std::error_code globalEc;
      fs::remove_all(globalRoot, globalEc);

      NSString *bundleID = @"org.projectkey.inputmethod.ProjectKey";
      NSDictionary *abcEntry = @{
        @"InputSourceKind" : @"Keyboard Layout",
        @"KeyboardLayout ID" : @252,
        @"KeyboardLayout Name" : @"ABC",
      };
      NSDictionary *pkEntry = @{
        @"Bundle ID" : bundleID,
        @"Input Mode" : @"org.projectkey.inputmethod.ProjectKey.Bopomofo",
        @"InputSourceKind" : @"Input Mode",
      };
      NSString *detailPBNameStr =
          [NSString stringWithFormat:@"org.projectkey.test.UIOrderDetail.%d", (int)getpid()];
      CFStringRef detailPBName = (__bridge CFStringRef)detailPBNameStr;
      PasteboardRef detailPB = nullptr;
      assert(PasteboardCreate(detailPBName, &detailPB) == noErr && detailPB != nullptr);
      PasteboardItemID detailItemID =
          reinterpret_cast<PasteboardItemID>(static_cast<uintptr_t>(0x4b62644e));
      auto writeDetailPlist = [&](id plistObj) {
        assert(PasteboardClear(detailPB) == noErr);
        NSError *plistErr = nil;
        NSData *data = [NSPropertyListSerialization dataWithPropertyList:plistObj
                                                                  format:NSPropertyListBinaryFormat_v1_0
                                                                 options:0
                                                                   error:&plistErr];
        assert(data != nil && plistErr == nil);
        assert(PasteboardPutItemFlavor(detailPB, detailItemID, ProjectKey::UIOrderPasteboardFlavor(),
                                       (__bridge CFDataRef)data, kPasteboardFlavorNoFlags) == noErr);
      };

      std::vector<std::string> events;
      auto recordRebuild = [&]() -> bool {
        events.push_back("rebuild");
        writeDetailPlist(@[ abcEntry, pkEntry ]);
        return true;
      };
      auto recordInstalled = [&]() { events.push_back("installed"); };
      auto recordEnabled = [&]() { events.push_back("enabled"); };

      // Poisoned + enabled + rebuild succeeds: clear -> rebuild -> installed -> enabled.
      events.clear();
      writeDetailPlist(@[ abcEntry ]);
      auto rep = ProjectKey::RepairUIOrderPasteboardDetailedIn(
          detailPBName, bundleID, true, recordRebuild, recordInstalled, recordEnabled);
      assert(rep.isEnabled && rep.beforeHasValidArray && !rep.beforePresent);
      assert(rep.invalidated && rep.rebuiltInProcess && rep.afterHasValidArray && rep.afterPresent);
      assert((events == std::vector<std::string>{"rebuild", "installed", "enabled"}));

      // Poisoned + enabled without rebuild (fallback): clears and notifies in order.
      events.clear();
      writeDetailPlist(@[ abcEntry ]);
      rep = ProjectKey::RepairUIOrderPasteboardDetailedIn(detailPBName, bundleID, true, nullptr,
                                                          recordInstalled, recordEnabled);
      assert(rep.invalidated && !rep.rebuiltInProcess && !rep.afterHasValidArray && !rep.afterPresent);
      assert((events == std::vector<std::string>{"installed", "enabled"}));

      // Empty + enabled + rebuild: no clear needed, rebuilds and notifies in order.
      events.clear();
      assert(PasteboardClear(detailPB) == noErr);
      rep = ProjectKey::RepairUIOrderPasteboardDetailedIn(
          detailPBName, bundleID, true, recordRebuild, recordInstalled, recordEnabled);
      assert(!rep.beforeHasValidArray && !rep.invalidated && rep.rebuiltInProcess &&
             rep.afterHasValidArray && rep.afterPresent);
      assert((events == std::vector<std::string>{"rebuild", "installed", "enabled"}));

      // Healthy + enabled: keeps pasteboard, skips rebuild, still notifies in order.
      events.clear();
      writeDetailPlist(@[ abcEntry, pkEntry ]);
      rep = ProjectKey::RepairUIOrderPasteboardDetailedIn(
          detailPBName, bundleID, true, recordRebuild, recordInstalled, recordEnabled);
      assert(rep.beforeHasValidArray && rep.beforePresent && !rep.invalidated &&
             !rep.rebuiltInProcess && rep.afterHasValidArray && rep.afterPresent);
      assert((events == std::vector<std::string>{"installed", "enabled"}));

      // Disabled: no clear, no rebuild, no notifications.
      events.clear();
      writeDetailPlist(@[ abcEntry ]);
      rep = ProjectKey::RepairUIOrderPasteboardDetailedIn(
          detailPBName, bundleID, false, recordRebuild, recordInstalled, recordEnabled);
      assert(!rep.isEnabled && !rep.invalidated && !rep.rebuiltInProcess && events.empty());
      PasteboardClear(detailPB);
      CFRelease(detailPB);

      // PKUIOrderPasteboardGuard tests with isolated pasteboard and private notifications.
      NSString *guardPBNameStr =
          [NSString stringWithFormat:@"org.projectkey.test.StartupGuard.%d", (int)getpid()];
      CFStringRef guardPBName = (__bridge CFStringRef)guardPBNameStr;
      PasteboardRef guardPB = nullptr;
      assert(PasteboardCreate(guardPBName, &guardPB) == noErr && guardPB != nullptr);
      auto writeGuardPlist = [&](id plistObj) {
        assert(PasteboardClear(guardPB) == noErr);
        NSError *plistErr = nil;
        NSData *data = [NSPropertyListSerialization dataWithPropertyList:plistObj
                                                                  format:NSPropertyListBinaryFormat_v1_0
                                                                 options:0
                                                                   error:&plistErr];
        assert(data != nil && plistErr == nil);
        assert(PasteboardPutItemFlavor(guardPB, detailItemID, ProjectKey::UIOrderPasteboardFlavor(),
                                       (__bridge CFDataRef)data, kPasteboardFlavorNoFlags) == noErr);
      };
      auto pumpRunLoopUntil = [](NSTimeInterval timeout, BOOL (^done)(void)) {
        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:timeout];
        while (!done() && [deadline timeIntervalSinceNow] > 0) {
          [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode
                                 beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
        }
      };
      auto makeGuardConfig = ^(NSString *token, BOOL (^enabledBlock)(void),
                               NSMutableArray<NSString *> *log) {
        PKUIOrderPasteboardGuardConfig *cfg = [[PKUIOrderPasteboardGuardConfig alloc] init];
        cfg.bundleID = bundleID;
        cfg.pasteboardName = guardPBNameStr;
        cfg.enabledNotificationName =
            [NSString stringWithFormat:@"org.projectkey.test.guard.%@.enabled.%d", token, (int)getpid()];
        cfg.installedNotificationName =
            [NSString stringWithFormat:@"org.projectkey.test.guard.%@.installed.%d", token, (int)getpid()];
        cfg.windowDuration = 2.0;
        cfg.checkDelays = @[];
        cfg.eventDebounce = 0.04;
        cfg.postInstalledDelay = 0.03;
        cfg.selfNotifyIgnoreWindow = 0.25;
        cfg.maxRepairs = 4;
        cfg.maxInstalledNudges = 2;
        cfg.isEnabledCheck = enabledBlock;
        __weak PKUIOrderPasteboardGuardConfig *weakCfg = cfg;
        cfg.notifyInstalled = ^{
          [log addObject:@"installed"];
          NSString *name = weakCfg.installedNotificationName;
          if (!name) return;
          [NSDistributedNotificationCenter.defaultCenter postNotificationName:name
                                                                       object:nil
                                                                     userInfo:nil
                                                           deliverImmediately:YES];
        };
        cfg.notifyEnabled = ^{
          [log addObject:@"enabled"];
          NSString *name = weakCfg.enabledNotificationName;
          if (!name) return;
          [NSDistributedNotificationCenter.defaultCenter postNotificationName:name
                                                                       object:nil
                                                                     userInfo:nil
                                                           deliverImmediately:YES];
        };
        return cfg;
      };

      // 1. Late poisoning via enabled notification clears pasteboard and posts installed -> enabled.
      {
        NSMutableArray<NSString *> *log = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cfg = makeGuardConfig(@"late-enabled", ^BOOL { return YES; }, log);
        PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
        writeGuardPlist(@[ abcEntry, pkEntry ]);
        [guard start];
        writeGuardPlist(@[ abcEntry ]);
        [NSDistributedNotificationCenter.defaultCenter
            postNotificationName:cfg.enabledNotificationName
                          object:nil
                        userInfo:nil
              deliverImmediately:YES];
        pumpRunLoopUntil(1.0, ^BOOL { return log.count >= 2; });
        pumpRunLoopUntil(0.15, ^BOOL { return NO; });
        bool valid = true;
        assert(!ProjectKey::UIOrderPasteboardContainsBundleID(guardPBName, bundleID, &valid));
        assert(!valid);
        assert(guard.repairCount == 1);
        assert([log isEqualToArray:(@[ @"installed", @"enabled" ])]);
        [guard stop];
      }

      // 2. Silent late poisoning caught by scheduled timer check without any notification.
      {
        NSMutableArray<NSString *> *log = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cfg = makeGuardConfig(@"scheduled", ^BOOL { return YES; }, log);
        cfg.checkDelays = @[ @0.06 ];
        PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
        writeGuardPlist(@[ abcEntry ]);
        [guard start];
        pumpRunLoopUntil(1.0, ^BOOL { return log.count >= 2; });
        bool valid = true;
        assert(!ProjectKey::UIOrderPasteboardContainsBundleID(guardPBName, bundleID, &valid));
        assert(!valid);
        assert(guard.repairCount == 1);
        assert([log isEqualToArray:(@[ @"installed", @"enabled" ])]);
        [guard stop];
      }

      // 3. Installed notification on healthy pasteboard sends bounded enabled nudges (cap = 2).
      {
        NSMutableArray<NSString *> *log = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cfg = makeGuardConfig(@"nudge", ^BOOL { return YES; }, log);
        cfg.selfNotifyIgnoreWindow = 0.0;
        PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
        writeGuardPlist(@[ abcEntry, pkEntry ]);
        [guard start];
        for (int i = 0; i < 3; ++i) {
          [NSDistributedNotificationCenter.defaultCenter
              postNotificationName:cfg.installedNotificationName
                            object:nil
                          userInfo:nil
                deliverImmediately:YES];
          if (i < 2) {
            int expected = i + 1;
            pumpRunLoopUntil(1.0, ^BOOL { return guard.installedNudgeCount >= expected; });
          } else {
            pumpRunLoopUntil(0.15, ^BOOL { return NO; });
          }
        }
        assert(guard.repairCount == 0);
        assert(guard.installedNudgeCount == 2);
        assert([log isEqualToArray:(@[ @"enabled", @"enabled" ])]);
        [guard stop];
      }

      // 4. Genuine user disable: never clears pasteboard and sends zero notifications.
      {
        NSMutableArray<NSString *> *log = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cfg = makeGuardConfig(@"disabled", ^BOOL { return NO; }, log);
        cfg.checkDelays = @[ @0.05 ];
        PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
        writeGuardPlist(@[ abcEntry ]);
        [guard start];
        [NSDistributedNotificationCenter.defaultCenter
            postNotificationName:cfg.enabledNotificationName
                          object:nil
                        userInfo:nil
              deliverImmediately:YES];
        pumpRunLoopUntil(0.2, ^BOOL { return NO; });
        bool valid = false;
        assert(!ProjectKey::UIOrderPasteboardContainsBundleID(guardPBName, bundleID, &valid));
        assert(valid);
        assert(guard.repairCount == 0 && log.count == 0);
        [guard stop];
      }

      // 5. Auto-shutdown after windowDuration stops observing notifications.
      {
        NSMutableArray<NSString *> *log = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cfg = makeGuardConfig(@"shutdown", ^BOOL { return YES; }, log);
        cfg.windowDuration = 0.08;
        PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
        writeGuardPlist(@[ abcEntry, pkEntry ]);
        [guard start];
        pumpRunLoopUntil(0.5, ^BOOL { return !guard.active; });
        assert(!guard.active);
        writeGuardPlist(@[ abcEntry ]);
        [NSDistributedNotificationCenter.defaultCenter
            postNotificationName:cfg.enabledNotificationName
                          object:nil
                        userInfo:nil
              deliverImmediately:YES];
        pumpRunLoopUntil(0.15, ^BOOL { return NO; });
        bool valid = false;
        assert(!ProjectKey::UIOrderPasteboardContainsBundleID(guardPBName, bundleID, &valid));
        assert(valid);
        assert(guard.repairCount == 0 && log.count == 0);
      }

      // 6. Active guard has no NSTimer retain cycle (deallocates when dropped) and stop cancels
      //    any in-flight post-installed delayed enabled notification.
      {
        __weak PKUIOrderPasteboardGuard *weakGuard = nil;
        @autoreleasepool {
          NSMutableArray<NSString *> *log = [NSMutableArray array];
          PKUIOrderPasteboardGuardConfig *cfg = makeGuardConfig(@"dealloc", ^BOOL { return YES; }, log);
          cfg.windowDuration = 60.0;
          cfg.checkDelays = @[ @10.0, @20.0 ];
          PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
          weakGuard = guard;
          [guard start];
          assert(guard.active);
        }
        assert(weakGuard == nil);

        NSMutableArray<NSString *> *cancelLog = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cancelCfg =
            makeGuardConfig(@"cancel-after", ^BOOL { return YES; }, cancelLog);
        cancelCfg.checkDelays = @[ @0.02 ];
        cancelCfg.postInstalledDelay = 0.08;
        PKUIOrderPasteboardGuard *cancelGuard =
            [[PKUIOrderPasteboardGuard alloc] initWithConfig:cancelCfg];
        writeGuardPlist(@[ abcEntry ]);
        [cancelGuard start];
        pumpRunLoopUntil(1.0, ^BOOL { return cancelLog.count >= 1; });
        [cancelGuard stop];
        pumpRunLoopUntil(0.15, ^BOOL { return NO; });
        assert(cancelGuard.repairCount == 1);
        assert([cancelLog isEqualToArray:(@[ @"installed" ])]);
      }

      // 7. External overwrite arriving during selfNotifyIgnoreWindow is coalesced into a check
      //    after the ignore window expires, while still honoring maxRepairs.
      {
        NSMutableArray<NSString *> *log = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cfg =
            makeGuardConfig(@"ignore-coalesce", ^BOOL { return YES; }, log);
        cfg.windowDuration = 2.0;
        cfg.checkDelays = @[];
        cfg.eventDebounce = 0.04;
        cfg.postInstalledDelay = 0.03;
        cfg.selfNotifyIgnoreWindow = 0.20;
        cfg.maxRepairs = 2;
        PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
        writeGuardPlist(@[ abcEntry ]);
        [guard start];
        [NSDistributedNotificationCenter.defaultCenter
            postNotificationName:cfg.enabledNotificationName
                          object:nil
                        userInfo:nil
              deliverImmediately:YES];
        pumpRunLoopUntil(1.0, ^BOOL { return log.count >= 2; });
        assert(guard.repairCount == 1);

        // Immediately re-poison inside the 0.20s self-notify ignore window.
        writeGuardPlist(@[ abcEntry ]);
        [NSDistributedNotificationCenter.defaultCenter
            postNotificationName:cfg.enabledNotificationName
                          object:nil
                        userInfo:nil
              deliverImmediately:YES];
        pumpRunLoopUntil(1.5, ^BOOL { return log.count >= 4; });
        bool valid = true;
        assert(!ProjectKey::UIOrderPasteboardContainsBundleID(guardPBName, bundleID, &valid));
        assert(!valid);
        assert(guard.repairCount == 2);
        assert([log isEqualToArray:(@[ @"installed", @"enabled", @"installed", @"enabled" ])]);

        // A third overwrite hits maxRepairs = 2 and must not clear or notify again.
        writeGuardPlist(@[ abcEntry ]);
        [NSDistributedNotificationCenter.defaultCenter
            postNotificationName:cfg.enabledNotificationName
                          object:nil
                        userInfo:nil
              deliverImmediately:YES];
        pumpRunLoopUntil(0.4, ^BOOL { return NO; });
        valid = false;
        assert(!ProjectKey::UIOrderPasteboardContainsBundleID(guardPBName, bundleID, &valid));
        assert(valid);
        assert(guard.repairCount == 2);
        assert(log.count == 4);
        [guard stop];
      }

      // 8. Auto-shutdown stops observing new checks without aborting an already-cleared repair's
      //    delayed enabled notification.
      {
        NSMutableArray<NSString *> *log = [NSMutableArray array];
        PKUIOrderPasteboardGuardConfig *cfg =
            makeGuardConfig(@"shutdown-inflight", ^BOOL { return YES; }, log);
        cfg.windowDuration = 0.08;
        cfg.checkDelays = @[ @0.02 ];
        cfg.postInstalledDelay = 0.12;
        PKUIOrderPasteboardGuard *guard = [[PKUIOrderPasteboardGuard alloc] initWithConfig:cfg];
        writeGuardPlist(@[ abcEntry ]);
        [guard start];
        pumpRunLoopUntil(1.0, ^BOOL { return !guard.active; });
        assert(!guard.active);
        assert(guard.repairCount == 1);
        assert([log isEqualToArray:(@[ @"installed" ])]);

        pumpRunLoopUntil(1.0, ^BOOL { return log.count >= 2; });
        bool valid = true;
        assert(!ProjectKey::UIOrderPasteboardContainsBundleID(guardPBName, bundleID, &valid));
        assert(!valid);
        assert([log isEqualToArray:(@[ @"installed", @"enabled" ])]);
      }

      PasteboardClear(guardPB);
      CFRelease(guardPB);
    }

    // Issue #119: SettingsApp main menu includes standard Edit shortcuts, and the custom-phrase
    // plain-text editor handles Command edit shortcuts when no Edit menu is installed.
    {
      NSMenu *savedMainMenu = NSApp.mainMenu;

      // 1. SettingsApp main menu structure, key equivalents, and localization refresh.
      NSMenu *settingsMenu = PKCreateSettingsMainMenu();
      assert(settingsMenu.numberOfItems == 2);

      NSMenuItem *appItem = [settingsMenu itemAtIndex:0];
      assert(appItem.hasSubmenu);
      NSMenu *appSubmenu = appItem.submenu;
      assert(appSubmenu.numberOfItems == 2);
      assert([appSubmenu itemAtIndex:0].action == @selector(performClose:));
      assert([[appSubmenu itemAtIndex:0].keyEquivalent isEqualToString:@"w"]);
      assert([appSubmenu itemAtIndex:1].action == @selector(terminate:));
      assert([[appSubmenu itemAtIndex:1].keyEquivalent isEqualToString:@"q"]);

      NSMenuItem *editItem = [settingsMenu itemAtIndex:1];
      assert(editItem.hasSubmenu);
      NSMenu *editSubmenu = editItem.submenu;
      auto findEditItem = ^NSMenuItem *(SEL action) {
        for (NSMenuItem *item in editSubmenu.itemArray) {
          if (item.action == action) return item;
        }
        return nil;
      };
      NSMenuItem *undoItem = findEditItem(@selector(undo:));
      NSMenuItem *redoItem = findEditItem(@selector(redo:));
      NSMenuItem *cutItem = findEditItem(@selector(cut:));
      NSMenuItem *copyItem = findEditItem(@selector(copy:));
      NSMenuItem *pasteItem = findEditItem(@selector(paste:));
      NSMenuItem *selectAllItem = findEditItem(@selector(selectAll:));
      assert(undoItem && [undoItem.keyEquivalent isEqualToString:@"z"] &&
             undoItem.keyEquivalentModifierMask == NSEventModifierFlagCommand && undoItem.target == nil);
      assert(redoItem && [redoItem.keyEquivalent isEqualToString:@"z"] &&
             redoItem.keyEquivalentModifierMask == (NSEventModifierFlagCommand | NSEventModifierFlagShift) &&
             redoItem.target == nil);
      assert(cutItem && [cutItem.keyEquivalent isEqualToString:@"x"] &&
             cutItem.keyEquivalentModifierMask == NSEventModifierFlagCommand && cutItem.target == nil);
      assert(copyItem && [copyItem.keyEquivalent isEqualToString:@"c"] &&
             copyItem.keyEquivalentModifierMask == NSEventModifierFlagCommand && copyItem.target == nil);
      assert(pasteItem && [pasteItem.keyEquivalent isEqualToString:@"v"] &&
             pasteItem.keyEquivalentModifierMask == NSEventModifierFlagCommand && pasteItem.target == nil);
      assert(selectAllItem && [selectAllItem.keyEquivalent isEqualToString:@"a"] &&
             selectAllItem.keyEquivalentModifierMask == NSEventModifierFlagCommand && selectAllItem.target == nil);

      PKUpdateSettingsMainMenuTitles(settingsMenu, ^(NSString *key) {
        return [@"L:" stringByAppendingString:key];
      });
      assert([editItem.title isEqualToString:@"L:編輯"]);
      assert([editSubmenu.title isEqualToString:@"L:編輯"]);
      assert([[appSubmenu itemAtIndex:0].title isEqualToString:@"L:關閉視窗"]);
      assert([[appSubmenu itemAtIndex:1].title isEqualToString:@"L:結束 Project Key 設定"]);
      assert([undoItem.title isEqualToString:@"L:還原"]);
      assert([redoItem.title isEqualToString:@"L:重做"]);
      assert([cutItem.title isEqualToString:@"L:剪下"]);
      assert([copyItem.title isEqualToString:@"L:拷貝"]);
      assert([pasteItem.title isEqualToString:@"L:貼上"]);
      assert([selectAllItem.title isEqualToString:@"L:全選"]);

      // 2. PKCreatePlainTextEditor configuration and real selectAll / undo / redo fallback.
      NSApp.mainMenu = nil;
      NSWindow *editorWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 240)
                                                           styleMask:NSWindowStyleMaskTitled
                                                             backing:NSBackingStoreBuffered
                                                               defer:NO];
      NSTextView *editor = PKCreatePlainTextEditor(NSMakeRect(0, 0, 400, 240));
      assert(!editor.richText);
      assert(editor.allowsUndo);
      assert(!editor.automaticQuoteSubstitutionEnabled);
      assert(!editor.automaticDashSubstitutionEnabled);
      editorWindow.contentView = editor;
      assert([editorWindow makeFirstResponder:editor]);

      [editor insertText:@"簽入 ㄑㄧㄢ-ㄖㄨˋ" replacementRange:NSMakeRange(0, 0)];
      assert([editor.string isEqualToString:@"簽入 ㄑㄧㄢ-ㄖㄨˋ"]);
      assert([editor performKeyEquivalent:Key(@"a", kVK_ANSI_A, NSEventModifierFlagCommand)]);
      assert(NSEqualRanges(editor.selectedRange, NSMakeRange(0, editor.string.length)));

      // Caps Lock active must not break Command edit shortcuts.
      [editor setSelectedRange:NSMakeRange(0, 0)];
      assert([editor performKeyEquivalent:Key(@"a", kVK_ANSI_A,
                                              NSEventModifierFlagCommand | NSEventModifierFlagCapsLock)]);
      assert(NSEqualRanges(editor.selectedRange, NSMakeRange(0, editor.string.length)));

      // Undo and Redo (with both uppercase and lowercase shift+cmd+z characters).
      assert([editor performKeyEquivalent:Key(@"z", kVK_ANSI_Z, NSEventModifierFlagCommand)]);
      assert(editor.string.length == 0);
      assert([editor performKeyEquivalent:Key(@"Z", kVK_ANSI_Z,
                                              NSEventModifierFlagCommand | NSEventModifierFlagShift)]);
      assert([editor.string isEqualToString:@"簽入 ㄑㄧㄢ-ㄖㄨˋ"]);

      // Unrelated modifier combinations and unfocused editors are ignored.
      assert(![editor performKeyEquivalent:Key(@"v", kVK_ANSI_V,
                                               NSEventModifierFlagCommand | NSEventModifierFlagOption)]);
      assert([editorWindow makeFirstResponder:editorWindow]);
      assert(![editor performKeyEquivalent:Key(@"a", kVK_ANSI_A, NSEventModifierFlagCommand)]);

      // 3. SpyPlainTextView verifies cut/copy/paste/selectAll dispatch without modifying
      // the user's real pasteboard, and verifies yielding when NSApp.mainMenu provides them.
      SpyPlainTextView *spy = [[SpyPlainTextView alloc] initWithFrame:NSMakeRect(0, 0, 400, 240)];
      editorWindow.contentView = spy;
      assert([editorWindow makeFirstResponder:spy]);

      NSApp.mainMenu = nil;
      assert([spy performKeyEquivalent:Key(@"x", kVK_ANSI_X, NSEventModifierFlagCommand)]);
      assert([spy performKeyEquivalent:Key(@"c", kVK_ANSI_C, NSEventModifierFlagCommand)]);
      assert([spy performKeyEquivalent:Key(@"v", kVK_ANSI_V, NSEventModifierFlagCommand)]);
      assert([spy performKeyEquivalent:Key(@"v", kVK_ANSI_V,
                                           NSEventModifierFlagCommand | NSEventModifierFlagCapsLock)]);
      assert([spy performKeyEquivalent:Key(@"a", kVK_ANSI_A, NSEventModifierFlagCommand)]);
      // Non-Latin / Dvorak-QWERTY ⌘ layouts: Command maps `characters` to Latin while
      // `charactersIgnoringModifiers` retains the unmodified layout glyph.
      NSEvent *zhuyinCmdV = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                             location:NSZeroPoint
                                        modifierFlags:NSEventModifierFlagCommand
                                            timestamp:0
                                         windowNumber:0
                                              context:nil
                                           characters:@"v"
                          charactersIgnoringModifiers:@"ㄒ"
                                            isARepeat:NO
                                              keyCode:kVK_ANSI_V];
      assert([spy performKeyEquivalent:zhuyinCmdV]);
      NSEvent *dvorakNonCmdV = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                                location:NSZeroPoint
                                           modifierFlags:NSEventModifierFlagCommand
                                               timestamp:0
                                            windowNumber:0
                                                 context:nil
                                              characters:@"k"
                             charactersIgnoringModifiers:@"v"
                                               isARepeat:NO
                                                 keyCode:kVK_ANSI_V];
      assert(![spy performKeyEquivalent:dvorakNonCmdV]);
      NSArray<NSString *> *expectedActions = @[ @"cut:", @"copy:", @"paste:", @"paste:", @"selectAll:", @"paste:" ];
      assert([spy.invokedActions isEqualToArray:expectedActions]);

      // When SettingsApp's main menu is installed, PKPlainTextView yields to the Edit menu.
      [spy.invokedActions removeAllObjects];
      NSApp.mainMenu = settingsMenu;
      assert(![spy performKeyEquivalent:Key(@"x", kVK_ANSI_X, NSEventModifierFlagCommand)]);
      assert(![spy performKeyEquivalent:Key(@"c", kVK_ANSI_C, NSEventModifierFlagCommand)]);
      assert(![spy performKeyEquivalent:Key(@"v", kVK_ANSI_V, NSEventModifierFlagCommand)]);
      assert(![spy performKeyEquivalent:Key(@"a", kVK_ANSI_A, NSEventModifierFlagCommand)]);
      assert(![spy performKeyEquivalent:Key(@"z", kVK_ANSI_Z, NSEventModifierFlagCommand)]);
      assert(![spy performKeyEquivalent:Key(@"Z", kVK_ANSI_Z,
                                            NSEventModifierFlagCommand | NSEventModifierFlagShift)]);
      assert(spy.invokedActions.count == 0);

      // When a partial main menu lacks Edit actions, PKPlainTextView still handles them.
      NSMenu *partialMenu = [[NSMenu alloc] init];
      NSMenuItem *onlyAppItem = [[NSMenuItem alloc] init];
      NSMenu *onlyAppSubmenu = [[NSMenu alloc] init];
      [onlyAppSubmenu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
      onlyAppItem.submenu = onlyAppSubmenu;
      [partialMenu addItem:onlyAppItem];
      NSApp.mainMenu = partialMenu;
      assert([spy performKeyEquivalent:Key(@"v", kVK_ANSI_V, NSEventModifierFlagCommand)]);
      assert([spy.invokedActions isEqualToArray:@[ @"paste:" ]]);

      NSApp.mainMenu = savedMainMenu;
    }

    // Issue #122: committing on Return (原樣送出) must not send a redundant setMarkedText:
    // before insertText:, and both calls must use NSTextInputClient's {NSNotFound, 0}
    // no-replacement range.
    {
      NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
      NSArray<NSString *> *savedKeys = @[ PKReturnActionKey, PKProofPreviewKey, PKTypingCandidatesKey,
                                          PKInputWindowKey, PKAbbreviatedKey, PKCjkSpacingKey,
                                          PKKeyboardLayoutKey, PKMixedInputKey, PKOmitTonesKey, PKBoBanKey ];
      NSMutableDictionary<NSString *, id> *saved = [NSMutableDictionary dictionary];
      for (NSString *key in savedKeys) {
        id value = [defaults objectForKey:key];
        if (value) saved[key] = value;
      }
      [defaults setInteger:0 forKey:PKReturnActionKey];
      [defaults setInteger:2 forKey:PKProofPreviewKey];
      [defaults setBool:NO forKey:PKTypingCandidatesKey];
      [defaults setBool:NO forKey:PKInputWindowKey];
      [defaults setBool:NO forKey:PKAbbreviatedKey];
      [defaults setBool:NO forKey:PKCjkSpacingKey];
      [defaults setInteger:0 forKey:PKKeyboardLayoutKey];
      [defaults setBool:NO forKey:PKMixedInputKey];
      [defaults setBool:NO forKey:PKOmitTonesKey];
      [defaults setBool:NO forKey:PKBoBanKey];

      FakeClient *outlook = [[FakeClient alloc] init];
      outlook.bundle = @"com.microsoft.Outlook";
      PKInputController *outlookController = [[PKInputController alloc] init];
      Type(outlookController, outlook, @"ji3rup wu0 ");
      assert([outlook.marked isEqualToString:@"我今天"]);
      NSUInteger markedBeforeReturn = outlook.setMarkedCount;
      assert([outlookController handleEvent:Key(@"\r", kVK_Return) client:outlook]);
      assert([outlook.committed isEqualToString:@"我今天"] && outlook.marked.length == 0);
      assert(outlook.setMarkedCount == markedBeforeReturn);
      assert(outlook.lastInsertReplacementRange.location == NSNotFound &&
             outlook.lastInsertReplacementRange.length == 0);
      assert(outlook.lastSetMarkedReplacementRange.location == NSNotFound &&
             outlook.lastSetMarkedReplacementRange.length == 0);

      for (NSString *key in savedKeys) {
        if (saved[key]) [defaults setObject:saved[key] forKey:key];
        else [defaults removeObjectForKey:key];
      }
    }

    // Issue #330: macOS Chromium/Electron (RenderWidgetHostViewCocoa) + xterm.js drops single-UTF-16
    // direct insertText: calls when no marked text is active because Chromium forwards raw keyDown
    // instead of VKEY_PROCESSKEY (229), allowing xterm.js to emit ASCII and cancel kChar.
    {
      NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
      NSArray<NSString *> *savedKeys = @[ PKKeyboardLayoutKey, PKControlPunctuationKey, PKHalfWidthPunctuationKey,
                                          PKInputWindowKey, PKTypingCandidatesKey, PKCjkSpacingKey,
                                          PKMixedInputKey, PKBoBanKey, PKCangjieKey, PKReturnActionKey,
                                          PKRememberChoicesKey, PKOmitTonesKey, PKAbbreviatedKey,
                                          PKFullWidthToggleKey, PKShiftToggleKey ];
      NSMutableDictionary<NSString *, id> *saved = [NSMutableDictionary dictionary];
      for (NSString *key in savedKeys) {
        id value = [defaults objectForKey:key];
        if (value) saved[key] = value;
      }
      auto drainMainQueue = ^{
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
      };

      [defaults setInteger:1 forKey:PKKeyboardLayoutKey];        // 倚天 (ETen)
      [defaults setInteger:0 forKey:PKControlPunctuationKey];    // Shift
      [defaults setInteger:0 forKey:PKHalfWidthPunctuationKey];  // 全形
      [defaults setBool:YES forKey:PKInputWindowKey];
      [defaults setBool:YES forKey:PKTypingCandidatesKey];
      [defaults setBool:NO forKey:PKCjkSpacingKey];
      [defaults setBool:NO forKey:PKMixedInputKey];
      [defaults setBool:NO forKey:PKBoBanKey];
      [defaults setInteger:0 forKey:PKCangjieKey];
      [defaults setInteger:0 forKey:PKReturnActionKey];
      [defaults setBool:NO forKey:PKRememberChoicesKey];
      [defaults setBool:NO forKey:PKOmitTonesKey];
      [defaults setBool:NO forKey:PKAbbreviatedKey];
      [defaults setBool:YES forKey:PKFullWidthToggleKey];
      [defaults setBool:YES forKey:PKShiftToggleKey];

      FakeClient *vscodium = [[FakeClient alloc] init];
      vscodium.bundle = @"com.vscodium";
      vscodium.chromiumView = YES;
      PKInputController *termController = [[PKInputController alloc] init];
      [termController activateServer:vscodium];

      // 1. Exact #330 repro: ETen idle Shift+< and Shift+> and composing + Shift+<.
      assert([vscodium dispatchChromiumKeyDown:Key(@"<", kVK_ANSI_Comma, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:188
                                     xtermMode:YES]);
      drainMainQueue();
      if (vscodium.marked.length) {
        assert([vscodium dispatchChromiumKeyDown:Key(@"\r", kVK_Return)
                                      controller:termController
                                      domKeyCode:13
                                       xtermMode:YES]);
      }
      assert([vscodium.committed isEqualToString:@"，"] && vscodium.marked.length == 0);

      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@">", kVK_ANSI_Period, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:190
                                     xtermMode:YES]);
      assert(vscodium.marked.length > 0);
      assert([vscodium dispatchChromiumKeyDown:Key(@"\r", kVK_Return)
                                    controller:termController
                                    domKeyCode:13
                                     xtermMode:YES]);
      assert([vscodium.committed isEqualToString:@"。"] && vscodium.marked.length == 0);

      // 2. Single-candidate direct commits in ETen (Shift+! and \) must commit full-width, not ASCII.
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！"] && vscodium.marked.length == 0);

      assert([vscodium dispatchChromiumKeyDown:Key(@"\\", kVK_ANSI_Backslash)
                                    controller:termController
                                    domKeyCode:220
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！、"] && vscodium.marked.length == 0);

      // 3. KeyUp flushes pending direct commit immediately before the async runloop tick.
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      [termController handleEvent:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift, NSEventTypeKeyUp) client:vscodium];
      assert([vscodium.committed isEqualToString:@"！"] && vscodium.marked.length == 0);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！"]);  // no duplicate commit after async tick

      // 4. Rapid back-to-back direct commits before runloop tick (!! -> ！！ without drops or duplicates).
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！！"] && vscodium.marked.length == 0);

      // 5. Rapid direct commit followed immediately by unhandled Return (preserves order: ！\n).
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      assert(![vscodium dispatchChromiumKeyDown:Key(@"\r", kVK_Return)
                                     controller:termController
                                     domKeyCode:13
                                      xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！\n"] && vscodium.marked.length == 0);

      // 6. Rapid direct commit followed immediately by a Zhuyin reading key (commits ！ then starts composition).
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      assert([vscodium dispatchChromiumKeyDown:Key(@"b", kVK_ANSI_B)  // ETen ㄅ
                                    controller:termController
                                    domKeyCode:66
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！"] && vscodium.marked.length > 0);
      assert([vscodium dispatchChromiumKeyDown:Key(@"\x1b", kVK_Escape)
                                    controller:termController
                                    domKeyCode:53
                                     xtermMode:YES]);

      // 7. HanyuPinyin single-candidate punctuation (, . ; : ? !) in xterm.js.
      [defaults setInteger:5 forKey:PKKeyboardLayoutKey];  // HanyuPinyin
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@",", kVK_ANSI_Comma)
                                    controller:termController
                                    domKeyCode:188
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium dispatchChromiumKeyDown:Key(@".", kVK_ANSI_Period)
                                    controller:termController
                                    domKeyCode:190
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"，。"] && vscodium.marked.length == 0);

      // 8. Half-width shifted comma (ETen Shift+< with HalfWidthPunctuation=1 -> ',' instead of '<').
      [defaults setInteger:1 forKey:PKKeyboardLayoutKey];        // ETen
      [defaults setInteger:1 forKey:PKHalfWidthPunctuationKey];  // 半形
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"<", kVK_ANSI_Comma, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:188
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@","] && vscodium.marked.length == 0);

      // 9. Ctrl punctuation in half-width mode (Ctrl+, -> ',').
      [defaults setInteger:1 forKey:PKControlPunctuationKey];  // Ctrl
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@",", kVK_ANSI_Comma, NSEventModifierFlagControl)
                                    controller:termController
                                    domKeyCode:188
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@","] && vscodium.marked.length == 0);

      // 10. Full-width mode (Shift+Space) in xterm.js (non-Zhuyin ASCII digit '5' -> '５').
      [defaults setInteger:0 forKey:PKControlPunctuationKey];
      [defaults setInteger:0 forKey:PKHalfWidthPunctuationKey];
      [termController toggleFullWidth:nil];
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"5", kVK_ANSI_5)
                                    controller:termController
                                    domKeyCode:53
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"５"] && vscodium.marked.length == 0);
      [termController toggleFullWidth:nil];

      // 11. Hsu single-candidate comma (',' -> '，') in xterm.js.
      [defaults setInteger:2 forKey:PKKeyboardLayoutKey];  // 許氏 (Hsu)
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@",", kVK_ANSI_Comma)
                                    controller:termController
                                    domKeyCode:188
                                     xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"，"] && vscodium.marked.length == 0);
      [defaults setInteger:1 forKey:PKKeyboardLayoutKey];  // back to ETen

      // 12. Non-Chromium client (AppKit/Outlook) keeps synchronous single insertText: with zero setMarkedText:.
      FakeClient *nativeApp = [[FakeClient alloc] init];
      nativeApp.bundle = @"com.apple.Notes";
      PKInputController *nativeController = [[PKInputController alloc] init];
      [nativeController activateServer:nativeApp];
      NSUInteger markedBefore = nativeApp.setMarkedCount;
      assert([nativeController handleEvent:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift) client:nativeApp]);
      assert([nativeApp.committed isEqualToString:@"！"] && nativeApp.marked.length == 0);
      assert(nativeApp.setMarkedCount == markedBefore);

      // 13. commitComposition:, activateServer:, and deactivateServer: flush pending direct commit cleanly.
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      [termController commitComposition:vscodium];
      assert([vscodium.committed isEqualToString:@"！"] && vscodium.marked.length == 0);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！"]);

      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"!", kVK_ANSI_1, NSEventModifierFlagShift)
                                    controller:termController
                                    domKeyCode:49
                                     xtermMode:YES]);
      [termController activateServer:vscodium];
      assert([vscodium.committed isEqualToString:@"！"] && vscodium.marked.length == 0);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"！"]);

      // 14. CjkSpacing: space inserted before an unhandled English letter must stay BEFORE the letter ("我 a").
      [defaults setBool:YES forKey:PKCjkSpacingKey];
      [defaults setInteger:0 forKey:PKKeyboardLayoutKey];  // Standard
      vscodium.committed = [NSMutableString string];
      assert([vscodium dispatchChromiumKeyDown:Key(@"j", kVK_ANSI_J) controller:termController domKeyCode:74 xtermMode:YES]);
      assert([vscodium dispatchChromiumKeyDown:Key(@"i", kVK_ANSI_I) controller:termController domKeyCode:73 xtermMode:YES]);
      assert([vscodium dispatchChromiumKeyDown:Key(@"3", kVK_ANSI_3) controller:termController domKeyCode:51 xtermMode:YES]);
      assert([vscodium dispatchChromiumKeyDown:Key(@"\r", kVK_Return) controller:termController domKeyCode:13 xtermMode:YES]);
      assert([vscodium.committed isEqualToString:@"我"]);
      // Switch to English mode with Shift tap, then type 'a'.
      [termController handleEvent:Shift(YES) client:vscodium];
      [termController handleEvent:Shift(NO) client:vscodium];
      assert(![vscodium dispatchChromiumKeyDown:Key(@"a", kVK_ANSI_A)
                                     controller:termController
                                     domKeyCode:65
                                      xtermMode:YES]);
      drainMainQueue();
      assert([vscodium.committed isEqualToString:@"我 a"] && vscodium.marked.length == 0);
      // Switch back to Chinese mode.
      [termController handleEvent:Shift(YES) client:vscodium];
      [termController handleEvent:Shift(NO) client:vscodium];
      [defaults setBool:NO forKey:PKCjkSpacingKey];

      [termController deactivateServer:vscodium];

      for (NSString *key in savedKeys) {
        if (saved[key]) [defaults setObject:saved[key] forKey:key];
        else [defaults removeObjectForKey:key];
      }
    }

    std::printf("IMKControllerTest passed\n");
  }
  return 0;
}
