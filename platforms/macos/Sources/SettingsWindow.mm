#import "SettingsWindow.h"

#import <ApplicationServices/ApplicationServices.h>

#import "ProjectKey-Swift.h"

NSString *const PKProofPreviewKey = @"ProofPreview";
NSString *const PKChoosingProofKey = @"ChoosingProof";
NSString *const PKAbbreviatedKey = @"Abbreviated";
NSString *const PKOmitTonesKey = @"OmitTones";
NSString *const PKFuzzySoundsKey = @"FuzzySounds";
NSString *const PKAssociatedPhrasesKey = @"AssociatedPhrases";
NSString *const PKRememberChoicesKey = @"RememberChoices";
NSString *const PKEnglishModeKey = @"EnglishMode";
NSString *const PKShiftToggleKey = @"ShiftToggle";
NSString *const PKFullWidthToggleKey = @"FullWidthToggle";
NSString *const PKModePerAppKey = @"ModePerApp";
NSString *const PKCapsLockToggleKey = @"CapsLockToggle";
NSString *const PKJapaneseKey = @"Japanese";
NSString *const PKEnglishToZhuyinKey = @"EnglishToZhuyin";
NSString *const PKZhuyinToEnglishKey = @"ZhuyinToEnglish";
NSString *const PKTabInterceptKey = @"TabIntercept";
NSString *const PKTraditionalChineseKey = @"TraditionalChinese";
NSString *const PKSimplifiedKey = @"Simplified";
NSString *const PKSimplifiedToggleKey = @"SimplifiedToggle";
NSString *const PKSimplifiedKeyboardLayoutKey = @"SimplifiedKeyboardLayout";
NSString *const PKDictationKey = @"Dictation";
NSString *const PKCheckForUpdatesKey = @"CheckForUpdates";
NSString *const PKCandidatePositionKey = @"CandidatePosition";
NSString *const PKNextDoubtfulKey = @"NextDoubtful";
NSString *const PKKeypadPicksKey = @"KeypadPicks";
NSString *const PKGridColumnsKey = @"GridColumns";
NSString *const PKRowWidthKey = @"RowWidth";
NSString *const PKVerticalKey = @"Vertical";
NSString *const PKInputWindowKey = @"InputWindow";
NSString *const PKKeyboardLayoutKey = @"KeyboardLayout";
NSString *const PKInputMethodBundleID = @"org.projectkey.inputmethod.ProjectKey";
NSString *const PKClearChoicesNotification = @"org.projectkey.inputmethod.ProjectKey.ClearChoices";
NSString *const PKReloadModelsNotification = @"org.projectkey.inputmethod.ProjectKey.ReloadModels";
NSString *const PKSyncTabInterceptNotification = @"org.projectkey.inputmethod.ProjectKey.SyncTabIntercept";
NSString *const PKQueryTabPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.QueryTabPermission";
NSString *const PKRequestTabPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.RequestTabPermission";
NSString *const PKTabPermissionStatusNotification = @"org.projectkey.inputmethod.ProjectKey.TabPermissionStatus";

// The settings app is the bundled process that is not the input method; the tests have no bundle.
static BOOL InSettingsApp(void) {
  NSString *identifier = NSBundle.mainBundle.bundleIdentifier;
  return identifier && ![identifier isEqualToString:PKInputMethodBundleID];
}

NSUserDefaults *PKDefaults(void) {
  static NSUserDefaults *defaults;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    defaults = InSettingsApp() ? [[NSUserDefaults alloc] initWithSuiteName:PKInputMethodBundleID] : NSUserDefaults.standardUserDefaults;
  });
  return defaults;
}

NSBundle *PKInputMethodBundle(void) {
  if (!InSettingsApp()) return NSBundle.mainBundle;
  // Where install.sh and the Homebrew cask put it.
  NSString *installed = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Input Methods/ProjectKey.app"];
  return [NSBundle bundleWithPath:installed];
}

NSURL *PKSupportDirectory(void) {
  if (const char *overrideDir = getenv("PROJECTKEY_DATA_DIR"); overrideDir && overrideDir[0] != '\0') {
    return [NSURL fileURLWithPath:@(overrideDir) isDirectory:YES];
  }
  NSURL *support = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
  return [support URLByAppendingPathComponent:@"ProjectKey" isDirectory:YES];
}

// Opens one of the user's word files in their text editor, made first with `header` when missing;
// the next composition after a save reads it. The tests have no bundle and must not touch the user's files.
static void EditUserFile(NSString *name, NSString *header) {
  if (!NSBundle.mainBundle.bundleIdentifier) return;
  NSString *path = [PKSupportDirectory() URLByAppendingPathComponent:name].path;
  NSFileManager *files = NSFileManager.defaultManager;
  if (![files fileExistsAtPath:path]) {
    [files createDirectoryAtPath:path.stringByDeletingLastPathComponent withIntermediateDirectories:YES attributes:nil error:nil];
    NSError *error = nil;
    if (![header writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:&error]) {
      NSLog(@"Project Key: cannot create %@: %@", path, error);
      return;
    }
  }
  [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:path]];
}

void PKEditUserPhrases(void) {
  EditUserFile(@"phrases.txt", @"# 每行一個詞：詞、空白、注音\n# 注音的音節以 - 連接，中間不留空白\n# 一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

void PKEditExcludedPhrases(void) {
  EditUserFile(@"exclude-phrases.txt", @"# 每行一個不要出現的詞：詞、空白、注音，格式同自訂詞\n# 選字時按 ⌦ 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

void PKEditJapanesePhrases(void) {
  EditUserFile(@"japanese-phrases.txt", @"# 每行一個日文詞：詞、空白、平假名讀音\n# 讀音的假名以 - 連接，中間不留空白\n# 例：漢字 か-ん-じ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

void PKEditJapaneseExcludedPhrases(void) {
  EditUserFile(@"japanese-exclude-phrases.txt", @"# 每行一個不要出現的日文詞：詞、空白、讀音，格式同日文自訂詞\n# 選字時按 ⌦ 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

void PKShowDataFolder(void) {
  if (!NSBundle.mainBundle.bundleIdentifier) return;
  NSURL *folder = PKSupportDirectory();
  [NSFileManager.defaultManager createDirectoryAtURL:folder withIntermediateDirectories:YES attributes:nil error:nil];
  [NSWorkspace.sharedWorkspace openURL:folder];
}

void PKRestoreSettings(void) {
  NSUserDefaults *defaults = PKDefaults();
  for (NSString *key in [defaults persistentDomainForName:PKInputMethodBundleID]) [defaults removeObjectForKey:key];
}

BOOL PKRemoveUserWords(void) {
  if (!NSBundle.mainBundle.bundleIdentifier) return YES;  // the tests must not touch the user's files
  BOOL removed = YES;
  for (NSString *name in @[ @"phrases.txt", @"exclude-phrases.txt", @"japanese-phrases.txt", @"japanese-exclude-phrases.txt" ]) {
    NSURL *file = [PKSupportDirectory() URLByAppendingPathComponent:name];
    NSError *error = nil;
    if (![NSFileManager.defaultManager removeItemAtURL:file error:&error] && !(error.domain == NSCocoaErrorDomain && error.code == NSFileNoSuchFileError)) {
      NSLog(@"Project Key: cannot remove %@: %@", file.path, error);
      removed = NO;
    }
  }
  return removed;
}

static void PostDistributedNotification(NSString *name) {
  [NSDistributedNotificationCenter.defaultCenter postNotificationName:name object:nil userInfo:nil deliverImmediately:YES];
}

static void OpenSystemSettingsPane(NSString *urlString) {
  NSURL *url = [NSURL URLWithString:urlString];
  if (url) [NSWorkspace.sharedWorkspace openURL:url];
}

BOOL PKIsRunningInSettingsApp(void) {
  return InSettingsApp();
}

BOOL PKIsInputMethodRunning(void) {
  if (!InSettingsApp()) return NSBundle.mainBundle.bundleIdentifier != nil;
  return [NSRunningApplication runningApplicationsWithBundleIdentifier:PKInputMethodBundleID].count > 0;
}

BOOL PKAccessibilityGranted(void) {
  return AXIsProcessTrusted();
}

NSURL *PKInputMethodBundleURL(void) {
  return PKInputMethodBundle().bundleURL;
}

void PKRequestTabPermissions(void) {
  if (InSettingsApp()) {
    if (PKIsInputMethodRunning()) {
      PostDistributedNotification(PKRequestTabPermissionNotification);
    } else {
      PKOpenAccessibilitySettings();
    }
    return;
  }
  NSDictionary *options = @{(__bridge id)kAXTrustedCheckOptionPrompt : @YES};
  AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
  PostDistributedNotification(PKSyncTabInterceptNotification);
}

void PKNotifyTabInterceptChanged(void) {
  PostDistributedNotification(PKSyncTabInterceptNotification);
}

void PKQueryTabPermissions(void) {
  PostDistributedNotification(PKQueryTabPermissionNotification);
}

void PKOpenAccessibilitySettings(void) {
  OpenSystemSettingsPane(@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility");
}

void PKRevealInputMethodInFinder(void) {
  NSURL *bundleURL = PKInputMethodBundleURL();
  if (!bundleURL) return;
  [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[ bundleURL ]];
}

@implementation PKSettingsWindow

+ (void)registerDefaults {
  [PKDefaults() registerDefaults:@{
    PKAbbreviatedKey : @NO,
    PKOmitTonesKey : @NO,
    PKFuzzySoundsKey : @NO,
    PKAssociatedPhrasesKey : @NO,
    PKRememberChoicesKey : @YES,
    PKEnglishModeKey : @YES,
    PKShiftToggleKey : @YES,
    PKFullWidthToggleKey : @YES,
    PKModePerAppKey : @NO,
    PKCapsLockToggleKey : @NO,
    PKJapaneseKey : @0,
    PKEnglishToZhuyinKey : @YES,
    PKZhuyinToEnglishKey : @YES,
    PKTabInterceptKey : @NO,
    PKTraditionalChineseKey : @YES,
    PKSimplifiedKey : @NO,
    PKSimplifiedToggleKey : @NO,
    PKDictationKey : @NO,
    PKCheckForUpdatesKey : @YES,
    PKAppearanceKey : @3,  // 自動
    PKThemeColorKey : @0,  // 青綠
    PKBadgeColorKey : @9,  // 跟隨主題色
    PKProofPreviewKey : @1,
    PKChoosingProofKey : @1,
    PKInputWindowKey : @NO,
    PKCandidatePositionKey : @1,  // before the cursor, as the system Zhuyin input does
    PKNextDoubtfulKey : @YES,
    PKKeypadPicksKey : @YES,
    PKGridColumnsKey : @0,
    PKCandidateSizeKey : @0,
    PKRowWidthKey : @0,
    PKVerticalKey : @0,
    PKKeyboardLayoutKey : @0,
    PKSimplifiedKeyboardLayoutKey : @-1,
  }];
}

+ (void)showWithClearChoices:(void (^)(void))clearChoices models:(id<PKModels>)models {
  static NSWindow *window;
  // A new form each time: one opened again offers 清除 again and checks for an update again.
  NSView *form = [PKSettingsForm makeViewWithClearChoices:clearChoices models:models];
  if (!window) {
    window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, form.fittingSize.width, form.fittingSize.height)
                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                   NSWindowStyleMaskFullSizeContentView
                                           backing:NSBackingStoreBuffered
                                             defer:YES];
    window.title = @"Project Key 設定";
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
  // The input method is a background app; it has to come forward for the window to take keys.
  [NSApp activateIgnoringOtherApps:YES];
  [window makeKeyAndOrderFront:nil];
}

@end
