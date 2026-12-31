#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <InputMethodKit/InputMethodKit.h>

#import "CandidatePanel.h"
#import "SettingsWindow.h"
#include <stdlib.h>
#include <unistd.h>

#include "engines/Composer.h"
#include "DiagLog.h"
#include "InputSourceRegistration.h"
#include "UIOrderPasteboardGuard.h"
#include "model/MixedWords.h"
#include "model/UserChoices.h"

// Opening the running input method again (from Spotlight or Finder) shows the settings, which
// stay reachable when the input menu is gone, for example after the source was removed.
// shortcut: a first launch from Spotlight looks like the system's own and shows only the
// welcome window; the system starts the input method with the session, so that is rare.
@interface PKAppDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) PKUIOrderPasteboardGuard *uiOrderGuard;
@end

@implementation PKAppDelegate
- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)visible {
  PKShowSettings();
  return NO;
}
@end

// Let macOS Installer write to the two installation directories outside the sandbox.
static bool InstallFromOutside(NSBundle *bundle) {
  NSString *path = bundle.bundleURL.URLByStandardizingPath.path;
  NSString *home = [PKAccountHome() stringByAppendingPathComponent:@"Library/Input Methods"];
  if ([path hasPrefix:[home stringByAppendingString:@"/"]] || [path hasPrefix:@"/Library/Input Methods/"]) return false;
  [NSApplication sharedApplication];
  [NSApp activateIgnoringOtherApps:YES];
  NSAlert *ask = [[NSAlert alloc] init];
  ask.messageText = @"下載 Project Key 安裝程式？";
  ask.informativeText = @"請打開下載的 .pkg 檔，依照指示安裝輸入法和設定 App。";
  [ask addButtonWithTitle:@"下載"];
  [ask addButtonWithTitle:@"取消"];
  if ([ask runModal] == NSAlertFirstButtonReturn) {
    NSString *version = bundle.infoDictionary[@"CFBundleShortVersionString"];
    NSString *url = [NSString stringWithFormat:@"https://github.com/KoukeNeko/Project-Key/releases/download/v%@/ProjectKey-%@-macos.pkg", version, version];
    [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:url]];
  }
  return true;
}

int main(int argc, const char *argv[]) {
  @autoreleasepool {
    NSBundle *bundle = NSBundle.mainBundle;
    // `ProjectKey --register` is retained only for unsandboxed runs; inside App Sandbox it cannot
    // update top-level or peer TIS caches, so fail loudly and point to ProjectKeyRegister.
    if (argc > 1 && strcmp(argv[1], "--register") == 0) {
      if (getenv("APP_SANDBOX_CONTAINER_ID") != nullptr) {
        fprintf(stderr,
                "ProjectKey --register cannot run inside App Sandbox; run "
                "Contents/Helpers/ProjectKeyRegister instead.\n");
        return 1;
      }
      OSStatus status = ProjectKey::RegisterInputSourceAndRefreshCaches(bundle, bundle.bundleURL);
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
      auto bidirectional = std::make_shared<ProjectKey::SentenceModel>();
      NSString *bidirPath = [resDir stringByAppendingPathComponent:@"bidir.bin"];
      bool hasBidirectional = [NSFileManager.defaultManager fileExistsAtPath:bidirPath] &&
                              bidirectional->load(bidirPath.fileSystemRepresentation) &&
                              bidirectional->isBidirectional();
      auto reward = std::make_shared<ProjectKey::SentenceModel>();
      NSString *rewardPath = [resDir stringByAppendingPathComponent:@"reward.bin"];
      bool hasReward = [NSFileManager.defaultManager fileExistsAtPath:rewardPath] &&
                       reward->load(rewardPath.fileSystemRepresentation) &&
                       reward->isRewardReranker();
      auto pkbpe = std::make_shared<ProjectKey::PKBPEModel>();
      NSString *pkbpePath = [resDir stringByAppendingPathComponent:@"pkbpe.bin"];
      bool hasPkbpe = [NSFileManager.defaultManager fileExistsAtPath:pkbpePath] &&
                      pkbpe->load(pkbpePath.fileSystemRepresentation);

      ProjectKey::Composer composer(lm, hasBigram ? bigram : nullptr, nullptr, ProjectKey::Composer::kContextWeight,
                                    ProjectKey::Composer::kTrigramWeight, hasChars ? chars : nullptr);
      if (hasSentences) composer.setSentenceModel(sentences);
      if (hasBidirectional) composer.setBidirectionalModel(bidirectional);
      if (hasReward) composer.setRewardModel(reward);
      if (hasPkbpe) composer.setPKBPEModel(pkbpe);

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
      NSString *mixedPath = [resDir stringByAppendingPathComponent:@"mixed-words"];
      if (!mixed.load(mixedPath.fileSystemRepresentation)) {
        mixed.load([resDir stringByAppendingPathComponent:@"mixed-words.txt"].fileSystemRepresentation);
      }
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
      content.tabs = @[ @"詞頻", @"部首", @"表情", @"拆字" ];
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"expanded.png"] atomically:YES];
      content.rows = nil;
      content.tabs = nil;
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
      content.keyHint = @"⇥ 轉換";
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
      content.keyHint = @"⇥ 轉換";
      content.replacedText = @"我ㄇ";
      content.rows = @[ @[ @"我們", @"我沒", @"外面", @"文明" ] ];
      content.selection = 0;
      [[PKCandidatePanel pngForContent:content proofBelow:NO] writeToFile:[dir stringByAppendingPathComponent:@"typing-hint.png"] atomically:YES];
      NSURL *settingsExec = [bundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers/Project Key 設定.app/Contents/MacOS/ProjectKeySettings"];
      if (settingsExec && [NSFileManager.defaultManager isExecutableFileAtPath:settingsExec.path]) {
        NSTask *preview = [NSTask launchedTaskWithLaunchPath:settingsExec.path arguments:@[ @"--preview", dir ]];
        [preview waitUntilExit];
      }
      return 0;
    }
    if (InstallFromOutside(bundle)) return 0;
    PKEnableStorage();
    NSString *connection = bundle.infoDictionary[@"InputMethodConnectionName"];
    IMKServer *server = [[IMKServer alloc] initWithName:connection bundleIdentifier:bundle.bundleIdentifier];
    if (!server) {
      NSLog(@"Project Key: cannot start the input method server %@", connection);
      return 1;
    }
    [NSApplication sharedApplication];
    [PKSettingsWindow registerDefaults];
    // Start microphone and Tab observers at launch so Project Key 設定.app can query or request
    // permissions even before the first IMK typing session initializes SharedEnvironment().
    PKStartInputServices();
    NS_VALID_UNTIL_END_OF_SCOPE PKAppDelegate *delegate =
        [[PKAppDelegate alloc] init];  // NSApp holds its delegate weakly
    NSApp.delegate = delegate;
    delegate.uiOrderGuard = [[PKUIOrderPasteboardGuard alloc]
        initWithConfig:[PKUIOrderPasteboardGuardConfig defaultConfigForBundleID:bundle.bundleIdentifier]];
    [delegate.uiOrderGuard start];
    if (!ProjectKey::IsBundleInputSourceEnabled(bundle.bundleIdentifier)) PKLaunchSettingsApp(YES);
    [NSApp run];
  }
  return 0;
}
