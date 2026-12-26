// Project Key 設定.app: the input method's settings window as an app of its own, for when Project
// Key is not in the menu bar. It edits the input method's defaults domain, which the input method
// reads at its next composition, and tells it about what it keeps in memory with distributed
// notifications, as the Windows settings app tells the engine server through its pipe.
#import <Cocoa/Cocoa.h>

#include <cstring>

#import "ProjectKey-Swift.h"
#import "SettingsWindow.h"
#include "model/Models.h"
#include "common/TypingStats.h"
#include "model/LearningRecords.h"

NSData *PKTypingReport(NSInteger shape, NSInteger legends) {
  NSURL *file = [PKSupportDirectory() URLByAppendingPathComponent:@"typing-stats.txt"];
  ProjectKey::TypingStats stats(file.path.UTF8String);
  if (!stats.saved()) return nil;
  auto json = stats.report(static_cast<int>(shape), static_cast<int>(legends));
  return [NSData dataWithBytes:json.data() length:json.size()];
}

NSData *PKLearningReport(void) {
  ProjectKey::LearningFile::lastFailure = nullptr;
  auto json = ProjectKey::LearningRecords::Report(PKSupportDirectory().fileSystemRepresentation);
  if (ProjectKey::LearningFile::lastFailure) return nil;
  return [NSData dataWithBytes:json.data() length:json.size()];
}

BOOL PKForgetChoices(NSArray<NSString *> *words, NSArray<NSString *> *readings, NSArray<NSNumber *> *pinyin) {
  std::vector<ProjectKey::LearningRecords::Choice> choices;
  for (NSUInteger i = 0; i < words.count; i++) {
    ProjectKey::LearningRecords::Choice choice;
    choice.word = words[i].UTF8String;
    choice.reading = readings[i].UTF8String;
    choice.pinyin = pinyin[i].boolValue;
    choices.push_back(choice);
  }
  return ProjectKey::LearningRecords::ForgetChoices(PKSupportDirectory().fileSystemRepresentation, choices);
}

BOOL PKForgetTyped(NSArray<NSString *> *triples) {
  std::vector<std::string> list;
  for (NSString *triple in triples) list.push_back(triple.UTF8String);
  return ProjectKey::LearningRecords::ForgetTyped(PKSupportDirectory().fileSystemRepresentation, list);
}

namespace {

std::filesystem::path ModelsDirectory() {
  return PKInputMethodBundle().resourcePath.fileSystemRepresentation ?: "";
}

void Post(NSString *name, NSString *object = nil) {
  [NSDistributedNotificationCenter.defaultCenter postNotificationName:name object:object userInfo:nil deliverImmediately:YES];
}

}  // namespace

BOOL PKClearLearning(void) {
  BOOL cleared = ProjectKey::LearningRecords::Clear(PKSupportDirectory().fileSystemRepresentation);
  Post(PKClearChoicesNotification);  // the input method also forgets the choices it holds in memory
  return cleared;
}

// The models the input method loads: the bundled selection models.
@interface PKInstalledModels : NSObject <PKModels>
@end

@implementation PKInstalledModels
- (NSString *)version {
  return @(ProjectKey::ModelsVersion(ModelsDirectory()).c_str());
}
- (BOOL)loaded {
  std::error_code error;
  return std::filesystem::exists(ModelsDirectory() / "bigram.bin", error) && std::filesystem::exists(ModelsDirectory() / "chars.bin", error);
}
- (BOOL)advancedSupported {
#ifdef PROJECTKEY_ADVANCED_MODEL  // build.sh builds the input method and this app alike
  return YES;
#else
  return NO;
#endif
}
- (NSString *)speechVersionIn:(NSString *)folder {
  std::filesystem::path dir = ProjectKey::NewestDownload([self speechDownloadsIn:folder].fileSystemRepresentation);
  return dir.empty() ? @"" : @(ProjectKey::ModelsVersion(dir).c_str());
}
- (NSURL *)speechDownloadsIn:(NSString *)folder {
  return [PKSupportDirectory() URLByAppendingPathComponent:folder isDirectory:YES];
}
- (void)reloadAdvanced {
  Post(PKReloadModelsNotification);  // the input method reloads both
}
@end

// The settings preview's models: the bundled ones, with nothing newer downloaded.
@interface PKPreviewModels : NSObject <PKModels>
@end

@implementation PKPreviewModels
- (NSString *)version {
  NSBundle *imBundle = PKInputMethodBundle();
  NSString *path = [imBundle pathForResource:@"models-version" ofType:@"txt"];
  NSString *text = path ? [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil] : nil;
  return [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
}
- (BOOL)loaded {
  NSBundle *imBundle = PKInputMethodBundle();
  return [imBundle pathForResource:@"bigram" ofType:@"bin"] && [imBundle pathForResource:@"chars" ofType:@"bin"];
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

BOOL PKTabEventTapActive(void) {
  return NO;
}

static void ShowSettingsWindow(void (^clearChoices)(void), id<PKModels> models) {
  static NSWindow *window;
  // A new form each time: one opened again offers 清除 again and checks for an update again.
  NSView *form = [PKSettingsForm makeViewWithClearChoices:clearChoices models:models];
  if (!window) {
    window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, form.fittingSize.width, form.fittingSize.height)
                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                   NSWindowStyleMaskFullSizeContentView
                                           backing:NSBackingStoreBuffered
                                             defer:YES];
    window.title = [PKSettingsForm menuText:@"Project Key 設定"];
    window.identifier = @"ProjectKeySettingsWindow";
    window.toolbarStyle = NSWindowToolbarStyleUnified;  // the sidebar runs up beside the traffic lights
    // SwiftUI puts the split view's title in a toolbar only when the window has one. Icon only:
    // the default leaves a row for labels under the items, 14pt taller than System Settings'.
    window.toolbar = [[NSToolbar alloc] init];
    window.toolbar.displayMode = NSToolbarDisplayModeIconOnly;
    window.releasedWhenClosed = NO;
    [window center];
  }
  if (!window.visible) window.contentView = form;  // an open window keeps its state
  [NSApp activateIgnoringOtherApps:YES];
  [window makeKeyAndOrderFront:nil];
}

void PKShowSettings(void) {
  ShowSettingsWindow(^{
    for (NSString *name in @[ @"personal.txt", @"choices.txt", @"pinyin-choices.txt" ]) {
      NSURL *file = [PKSupportDirectory() URLByAppendingPathComponent:name];
      NSError *error = nil;
      if (![NSFileManager.defaultManager removeItemAtURL:file error:&error] && !(error.domain == NSCocoaErrorDomain && error.code == NSFileNoSuchFileError)) {
        NSLog(@"Project Key: cannot remove %@: %@", file.path, error);
        return;
      }
    }
    Post(PKClearChoicesNotification, PKWriteClearAllToken());  // the input method also forgets choices and unsaved stats
  }, [[PKInstalledModels alloc] init]);
}

@interface PKSettingsApp : NSObject <NSApplicationDelegate>
@end

@implementation PKSettingsApp
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
  return YES;
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)visible {
  if (!visible) PKShowSettings();
  return YES;
}
- (void)applicationWillTerminate:(NSNotification *)notification {
  Post(PKReloadOcrNotification);
}
@end

int main(int argc, const char *argv[]) {
  @autoreleasepool {
    if (argc > 2 && strcmp(argv[1], "--preview") == 0) {
      [NSApplication sharedApplication];
      [PKSettingsWindow registerDefaults];
    Post(PKReloadOcrNotification);  // recover from any prior crash while recording an OCR hotkey
      NSString *dir = @(argv[2]);
      PKPreviewModels *previewModels = [[PKPreviewModels alloc] init];
      NSView *form = [PKSettingsForm makeViewWithClearChoices:^{
      } models:previewModels];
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
      [PKWelcome previewInto:dir models:previewModels];
      return 0;
    }
    bool welcomeOnly = false;
    bool whatsNewOnly = false;
    for (int i = 1; i < argc; i++) {
      if (strcmp(argv[i], "--welcome") == 0) welcomeOnly = true;
      if (strcmp(argv[i], "--whats-new") == 0) whatsNewOnly = true;
    }
    NSApplication *app = NSApplication.sharedApplication;
    PKEnableStorage();
    // The input method may have been refused the keychain when it started.
    [NSNotificationCenter.defaultCenter addObserverForName:@"PKStorageFinished" object:nil
        queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
          if (!PKStorageUnavailable()) Post(PKStorageReadyNotification);
        }];
    PKRequestStorage(NO, ^(BOOL) {});
    static PKSettingsApp *delegate = [[PKSettingsApp alloc] init];
    app.delegate = delegate;
    app.mainMenu = PKCreateSettingsMainMenu();
    void (^refreshMenu)(void) = ^{
      PKUpdateSettingsMainMenuTitles(app.mainMenu, ^(NSString *key) {
        return [PKSettingsForm menuText:key];
      });
    };
    refreshMenu();
    [NSNotificationCenter.defaultCenter addObserverForName:NSUserDefaultsDidChangeNotification object:PKDefaults()
        queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) { refreshMenu(); }];
    if (!PKInputMethodBundle()) {
      NSAlert *alert = [[NSAlert alloc] init];
      alert.messageText = @"找不到 Project Key";
      alert.informativeText = @"請先安裝 Project Key 輸入法。";
      [alert runModal];
      return 1;
    }
    [PKSettingsWindow registerDefaults];
    Post(PKReloadOcrNotification);  // recover from any prior crash while recording an OCR hotkey
    NSDistributedNotificationCenter *center = NSDistributedNotificationCenter.defaultCenter;
    [center addObserverForName:PKOpenSettingsNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
      PKShowSettings();
    }];
    [center addObserverForName:PKOpenWelcomeNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
      [PKWelcome showIfNeededWithModels:[[PKInstalledModels alloc] init]];
    }];
    if (whatsNewOnly) {
      [PKWhatsNew show];
      if (app.windows.count == 0) return 0;
    } else if (welcomeOnly) {
      [PKWelcome showIfNeededWithModels:[[PKInstalledModels alloc] init]];
      if (app.windows.count == 0) return 0;
    } else {
      PKShowSettings();
    }
    [app run];
  }
  return 0;
}
