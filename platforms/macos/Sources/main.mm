#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <InputMethodKit/InputMethodKit.h>

#import "CandidatePanel.h"
#import "ProjectKey-Swift.h"
#import "SettingsWindow.h"
#include "Composer.h"
#include "DiagLog.h"
#include "MixedWords.h"
#include "UserChoices.h"

// The settings preview's models: the bundled ones, with nothing newer downloaded.
@interface PKPreviewModels : NSObject <PKModels>
@end

@implementation PKPreviewModels
- (NSString *)version {
  NSString *path = [NSBundle.mainBundle pathForResource:@"models-version" ofType:@"txt"];
  NSString *text = path ? [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil] : nil;
  return [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
}
- (BOOL)loaded {
  return [NSBundle.mainBundle pathForResource:@"bigram" ofType:@"bin"] && [NSBundle.mainBundle pathForResource:@"chars" ofType:@"bin"];
}
- (NSURL *)downloads {
  return [NSURL fileURLWithPath:NSTemporaryDirectory()];
}
- (BOOL)reload {
  return NO;
}
- (BOOL)advancedSupported {
  return NO;
}
- (NSString *)speechVersionIn:(NSString *)folder {
  return @"";
}
- (NSURL *)speechDownloadsIn:(NSString *)folder {
  return [NSURL fileURLWithPath:NSTemporaryDirectory()];
}
- (void)reloadAdvanced {
}
@end

// Opening the running input method again (from Spotlight or Finder) shows the settings, which
// stay reachable when the input menu is gone, for example after the source was removed.
// shortcut: a first launch from Spotlight looks like the system's own and shows only the
// welcome window; the system starts the input method with the session, so that is rare.
@interface PKAppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation PKAppDelegate
- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)visible {
  PKShowSettings();
  return NO;
}
@end

// Opened from where its zip was unpacked (Downloads, or the read-only copy Gatekeeper runs it
// from), the input method installs itself and the settings app it carries in Contents/Helpers as
// the pkg and install.sh do: an input method runs only from an Input Methods folder. True when it
// was outside one, and this process is done.
static bool InstallFromOutside(NSBundle *bundle) {
  NSString *path = bundle.bundleURL.URLByStandardizingPath.path;
  NSString *home = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Input Methods/"];
  if ([path hasPrefix:home] || [path hasPrefix:@"/Library/Input Methods/"]) return false;
  [NSApplication sharedApplication];
  [NSApp activateIgnoringOtherApps:YES];
  NSAlert *ask = [[NSAlert alloc] init];
  ask.messageText = @"將 Project Key 安裝到輸入法資料夾？";
  [ask addButtonWithTitle:@"安裝"];
  [ask addButtonWithTitle:@"取消"];
  if ([ask runModal] != NSAlertFirstButtonReturn) return true;

  NSFileManager *files = NSFileManager.defaultManager;
  NSURL *settings = [bundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers/Project Key 設定.app" isDirectory:YES];
  NSString *settingsID = [NSBundle bundleWithURL:settings].bundleIdentifier;
  // A running copy keeps the old binary loaded, as install.sh's pkill says.
  for (NSString *identifier in @[ bundle.bundleIdentifier, settingsID ?: @"" ]) {
    for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier]) {
      if (app.processIdentifier != getpid()) kill(app.processIdentifier, SIGTERM);
    }
  }
  NSString *applications = [NSHomeDirectory() stringByAppendingPathComponent:@"Applications"];
  NSURL *dest = [NSURL fileURLWithPath:[home stringByAppendingPathComponent:@"ProjectKey.app"] isDirectory:YES];
  NSURL *settingsDest = [NSURL fileURLWithPath:[applications stringByAppendingPathComponent:settings.lastPathComponent] isDirectory:YES];
  NSError *error = nil;
  [files removeItemAtURL:dest error:nil];  // none there yet, or the old copy
  [files removeItemAtURL:settingsDest error:nil];
  bool copied = [files createDirectoryAtPath:home withIntermediateDirectories:YES attributes:nil error:&error] &&
                [files copyItemAtURL:bundle.bundleURL toURL:dest error:&error] &&
                (!settingsID || ([files createDirectoryAtPath:applications withIntermediateDirectories:YES attributes:nil error:&error] &&
                                 [files copyItemAtURL:settings toURL:settingsDest error:&error]));
  OSStatus status = copied ? TISRegisterInputSource((__bridge CFURLRef)dest) : noErr;
  if (!copied || status != noErr) {
    NSAlert *failed = [[NSAlert alloc] init];
    failed.messageText = @"無法安裝";
    failed.informativeText = copied ? [NSString stringWithFormat:@"無法註冊輸入法（%d）", (int)status] : error.localizedDescription;
    [failed runModal];
    return true;
  }
  // As the Homebrew cask does: the system starts an input method only once it is out of quarantine.
  NSTask *unquarantine = [NSTask launchedTaskWithLaunchPath:@"/usr/bin/xattr"
                                                  arguments:@[ @"-dr", @"com.apple.quarantine", dest.path, settingsDest.path ]];
  [unquarantine waitUntilExit];
  NSTask *open = [NSTask launchedTaskWithLaunchPath:@"/usr/bin/open" arguments:@[ @"-g", dest.path ]];
  [open waitUntilExit];
  return true;
}

int main(int argc, const char *argv[]) {
  @autoreleasepool {
    NSBundle *bundle = NSBundle.mainBundle;
    // `ProjectKey --register` makes the installed bundle known to the system,
    // so it appears under System Settings > Keyboard > Input Sources.
    if (argc > 1 && strcmp(argv[1], "--register") == 0) {
      OSStatus status = TISRegisterInputSource((__bridge CFURLRef)bundle.bundleURL);
      if (status != noErr) fprintf(stderr, "TISRegisterInputSource failed: %d\n", (int)status);
      return status == noErr ? 0 : 1;
    }
    // `ProjectKey --selftest` runs end-to-end engine & resource health checks and exits 0 on success.
    if (argc > 1 && strcmp(argv[1], "--selftest") == 0) {
      auto typeKeys = [](ProjectKey::Composer &c, const std::string &keys) {
        for (char k : keys) {
          if (k == ' ') c.completeWithFirstTone();
          else c.typeReadingKey(k);
        }
      };
      NSString *resDir = bundle.resourcePath;
      NSString *dataPath = [resDir stringByAppendingPathComponent:@"data.txt"];
      auto lm = std::make_shared<ProjectKey::Lexicon>();
      lm->loadLanguageModel(dataPath.fileSystemRepresentation);
      if (!lm->isDataModelLoaded()) {
        fprintf(stderr, "selftest FAIL: cannot load %s\n", dataPath.fileSystemRepresentation);
        return 1;
      }
      auto bigram = std::make_shared<ProjectKey::Bigram>();
      NSString *bigramPath = [resDir stringByAppendingPathComponent:@"bigram.bin"];
      bool hasBigram = [NSFileManager.defaultManager fileExistsAtPath:bigramPath] &&
                       bigram->load(bigramPath.fileSystemRepresentation);
      auto chars = std::make_shared<ProjectKey::CharModel>();
      NSString *charsPath = [resDir stringByAppendingPathComponent:@"chars.bin"];
      bool hasChars = [NSFileManager.defaultManager fileExistsAtPath:charsPath] &&
                      chars->load(charsPath.fileSystemRepresentation);
      auto sentences = std::make_shared<ProjectKey::SentenceModel>();
      NSString *sentPath = [resDir stringByAppendingPathComponent:@"sentence.bin"];
      bool hasSentences = [NSFileManager.defaultManager fileExistsAtPath:sentPath] &&
                          sentences->load(sentPath.fileSystemRepresentation);

      ProjectKey::Composer composer(lm, hasBigram ? bigram : nullptr, nullptr, ProjectKey::Composer::kContextWeight,
                                    ProjectKey::Composer::kTrigramWeight, hasChars ? chars : nullptr);
      if (hasSentences) composer.setSentenceModel(sentences);

      // 1. Basic Zhuyin decoding.
      typeKeys(composer, "rup wu0 ");
      if (composer.text() != "今天") {
        fprintf(stderr, "selftest FAIL: expected 今天, got %s\n", composer.text().c_str());
        return 1;
      }
      // 2. Reading prior (手機快沒電了 -> 快, not 會; ㄎㄨㄞˋ = dj94).
      if (hasBigram) {
        composer.clear();
        typeKeys(composer, "g.3ru dj94ao62u04xk7");
        if (composer.text().find("快") == std::string::npos) {
          fprintf(stderr, "selftest FAIL: reading prior regression: %s\n", composer.text().c_str());
          return 1;
        }
      }
      // 3. MixedWords & official casing.
      ProjectKey::MixedWords mixed;
      NSString *mixedPath = [resDir stringByAppendingPathComponent:@"mixed-words.txt"];
      mixed.load(mixedPath.fileSystemRepresentation);
      auto cpMatches = mixed.matches("cp", "ㄓˊ");
      auto gptCase = mixed.officialCase("chatgpt");
      if (cpMatches.empty() || cpMatches[0] != "CP值" || !gptCase || *gptCase != "ChatGPT") {
        fprintf(stderr, "selftest FAIL: MixedWords check failed\n");
        return 1;
      }
      // 4. DiagLog privacy check.
      ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kSelfTest, "org.projectkey.selftest");
      std::string diag = ProjectKey::DiagLog::Shared().formatReport();
      if (diag.find("selftest") == std::string::npos || diag.find("今天") != std::string::npos) {
        fprintf(stderr, "selftest FAIL: DiagLog check failed\n");
        return 1;
      }
      printf("Project Key selftest OK (lexicon=1, bigram=%d, chars=%d, sentence=%d, v%u)\n",
             hasBigram ? 1 : 0, hasChars ? 1 : 0, hasSentences ? 1 : 0,
             hasSentences ? sentences->formatVersion() : 0u);
      return 0;
    }
    // `ProjectKey --preview <dir>` writes the candidate window states as PNGs.
    if (argc > 2 && strcmp(argv[1], "--preview") == 0) {
      NSString *dir = @(argv[2]);
      PKPanelContent *content = [[PKPanelContent alloc] init];
      content.segments = @[ @"我們", @"把", @"舊的", @"程式", @"重構", @"成", @"模組" ];
      content.doubtful = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(3, 2)];
      content.pendingReading = @"";
      content.caret = 12;
      content.showsProof = YES;
      content.activeSegment = 3;
      content.rows = @[ @[ @"程式", @"城市", @"成事", @"乘勢", @"呈示", @"程" ] ];
      content.columns = 6;
      content.selectedRow = 0;
      content.selection = 0;
      content.pageLabel = @"1/9";
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"default.png"] atomically:YES];
      [[PKCandidatePanel pngForContent:content proofBelow:YES] writeToFile:[dir stringByAppendingPathComponent:@"flip.png"] atomically:YES];
      content.showsProof = NO;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"proof-off.png"] atomically:YES];
      content.vertical = YES;
      content.selection = 2;
      content.pageLabel = @"4/30";
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"vertical.png"] atomically:YES];
      content.vertical = NO;
      content.selection = 0;
      content.pageLabel = @"1/9";
      content.showsProof = YES;
      content.rows = @[ @[ @"程式", @"城市", @"成事", @"乘勢", @"呈示", @"程" ], @[ @"程式設計", @"城市", @"成事", @"乘", @"承" ],
                        @[ @"程式語言設計", @"城", @"成", @"乘" ], @[ @"誠", @"呈", @"盛", @"橙", @"懲", @"澄" ] ];
      content.selectedRow = 1;
      content.selection = 1;
      content.pageLabel = @"2/9";
      content.expanded = YES;
      content.gridAligned = YES;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"expanded.png"] atomically:YES];
      content.rows = nil;
      content.expanded = NO;
      content.gridAligned = NO;
      content.activeSegment = -1;
      content.segments = @[ @"我們", @"把", @"舊的", @"程式", @"重構", @"成" ];
      content.pendingReading = @"ㄇㄛˊ";
      content.caret = 10;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"composing.png"] atomically:YES];
      content.caret = 4;  // inside 舊的
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"cursor-reading.png"] atomically:YES];
      content.pendingReading = @"";
      content.caret = 3;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"cursor.png"] atomically:YES];
      content.segments = @[ @"促進" ];
      content.doubtful = [NSIndexSet indexSet];
      content.caret = 2;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"plain.png"] atomically:YES];
      content.segments = @[ @"我好" ];
      content.caret = 2;
      content.keyHint = @"⇥";
      content.replacedText = @"ji3cl3";
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"hint.png"] atomically:YES];
      // Typing a syllable without a tone: the guess marked in the sentence and in the row below.
      content.segments = @[ @"好像", @"有", @"衝突" ];
      content.activeSegment = 2;
      content.caret = 5;
      content.keyHint = nil;
      content.replacedText = nil;
      content.rows = @[ @[ @"傳統", @"衝突", @"春天", @"常態", @"出土", @"出頭" ] ];
      content.selectedRow = -1;
      content.selection = 1;
      content.pageLabel = nil;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"typing.png"] atomically:YES];
      content.segments = @[ @"ja" ];
      content.activeSegment = -1;
      content.caret = 2;
      content.keyHint = @"⇥";
      content.replacedText = @"我ㄇ";
      content.rows = @[ @[ @"我們", @"我沒", @"外面", @"文明" ] ];
      content.selection = 0;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"typing-hint.png"] atomically:YES];
      NSView *form = [PKSettingsForm makeViewWithClearChoices:^{
      }
                                                       models:[[PKPreviewModels alloc] init]];
      NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, form.fittingSize.width, form.fittingSize.height)
                                                     styleMask:NSWindowStyleMaskBorderless
                                                       backing:NSBackingStoreBuffered
                                                         defer:NO];
      window.contentView = form;
      [form layoutSubtreeIfNeeded];
      [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
      NSBitmapImageRep *rep = [form bitmapImageRepForCachingDisplayInRect:form.bounds];
      [form cacheDisplayInRect:form.bounds toBitmapImageRep:rep];
      [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[dir stringByAppendingPathComponent:@"settings.png"] atomically:YES];
      [PKWelcome previewInto:dir models:[[PKPreviewModels alloc] init]];
      return 0;
    }
    if (InstallFromOutside(bundle)) return 0;
    NSString *connection = bundle.infoDictionary[@"InputMethodConnectionName"];
    IMKServer *server = [[IMKServer alloc] initWithName:connection bundleIdentifier:bundle.bundleIdentifier];
    if (!server) {
      NSLog(@"Project Key: cannot start the input method server %@", connection);
      return 1;
    }
    [NSApplication sharedApplication];
    [PKSettingsWindow registerDefaults];
    // Start Tab interception observers at launch so Project Key 設定.app can query or request
    // permissions even before the first IMK typing session initializes SharedEnvironment().
    PKStartTabInterceptService();
    PKAppDelegate *delegate = [[PKAppDelegate alloc] init];  // NSApp holds its delegate weakly
    NSApp.delegate = delegate;
    [PKWelcome showIfNeededWithModels:PKInputMethodModels()];
    [NSApp run];
  }
  return 0;
}
