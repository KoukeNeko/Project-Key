// Floating non-activating on-screen keyboard panel for macOS (#38).
// Shares key layouts and visual metrics with core/engine/OnScreenKeyboard.h and
// PanelMetrics.h so mouse clicks feed the exact same Controller::handleKey path.
#import <Cocoa/Cocoa.h>

#import "CandidatePanel.h"
#include "OnScreenKeyboard.h"

NS_ASSUME_NONNULL_BEGIN

@interface PKOnScreenKeyboard : NSObject
+ (instancetype)shared;

- (void)show;
- (void)hide;
- (void)toggle;

@property(nonatomic, readonly, getter=isVisible) BOOL visible;
@property(nonatomic, readonly) ProjectKey::OskPage currentPage;

// Syncs the integrated proof + candidate strip at the top of the keyboard.
// Pass nil to return to the idle quick-punctuation strip.
- (void)updatePanel:(nullable PKPanelContent *)content;
// Follows the engine's layout, in Setting::kKeyboardLayout's values.
- (void)useLayout:(int)keyboardLayout;

// Callbacks wired by PKInputController.
@property(nonatomic, copy, nullable) void (^onTap)(const ProjectKey::OskTapResult &tap);
@property(nonatomic, copy, nullable) void (^onCandidateClicked)(NSInteger row, NSInteger index);
@property(nonatomic, copy, nullable) void (^onClosed)(void);

// Programmatic tap helpers for automated testing.
- (BOOL)tapKeyWithLabel:(NSString *)label;
- (BOOL)tapIdlePunctuation:(NSString *)punctuation;
- (BOOL)tapCandidateAtRow:(NSInteger)row index:(NSInteger)index;
@end

NS_ASSUME_NONNULL_END
