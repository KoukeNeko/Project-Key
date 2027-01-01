#include <pwd.h>
#include <unistd.h>
#import "SettingsWindow.h"
#import "Updater/Client.h"

#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <UserNotifications/UserNotifications.h>

#include "model/LearningFile.h"
#include "common/InterfaceMessages.h"
#include "common/Settings.h"

void PKCheckRelease(void (^completion)(NSString *, NSString *, NSNumber *)) {
  PKProbe(completion);
}

NSString *const PKProofPreviewKey = @"ProofPreview";
NSString *const PKChoosingProofKey = @"ChoosingProof";
NSString *const PKAbbreviatedKey = @"Abbreviated";
NSString *const PKOmitTonesKey = @"OmitTones";
NSString *const PKFuzzySoundsKey = @"FuzzySounds";
NSString *const PKEmojiListKey = @"EmojiList";
NSString *const PKEmojiKeyCodeKey = @"EmojiKeyCode";
NSString *const PKEmojiModifiersKey = @"EmojiModifiers";
NSString *const PKAssociatedPhrasesKey = @"AssociatedPhrases";
NSString *const PKRememberChoicesKey = @"RememberChoices";
NSString *const PKEnglishModeKey = @"EnglishMode";
NSString *const PKShiftToggleKey = @"ShiftToggle";
NSString *const PKShiftSideKey = @"ShiftSide";
NSString *const PKFullWidthToggleKey = @"FullWidthToggle";
NSString *const PKModePerAppKey = @"ModePerApp";
NSString *const PKShowModeOnFocusKey = @"ShowModeOnFocus";
NSString *const PKShowWidthFillKey = @"ShowWidthFill";
NSString *const PKShowModeBadgeKey = @"ShowModeBadge";
NSString *const PKCapsLockToggleKey = @"CapsLockToggle";
NSString *const PKCangjieKey = @"Cangjie";
NSString *const PKJapaneseKey = @"Japanese";
NSString *const PKEnglishToZhuyinKey = @"EnglishToZhuyin";
NSString *const PKZhuyinToEnglishKey = @"ZhuyinToEnglish";
NSString *const PKTabInterceptKey = @"TabIntercept";
NSString *const PKTraditionalChineseKey = @"TraditionalChinese";
NSString *const PKSimplifiedKey = @"Simplified";
NSString *const PKSimplifiedToggleKey = @"SimplifiedToggle";
NSString *const PKSimplifiedKeyCodeKey = @"SimplifiedKeyCode";
NSString *const PKSimplifiedModifiersKey = @"SimplifiedModifiers";
NSString *const PKSimplifiedKeyboardLayoutKey = @"SimplifiedKeyboardLayout";
NSString *const PKDictationKey = @"Dictation";
NSString *const PKMicrophoneKey = @"Microphone";
NSString *const PKDictationKeyCodeKey = @"DictationKeyCode";
NSString *const PKDictationModifiersKey = @"DictationModifiers";
NSString *const PKSpeechModelKey = @"SpeechModel";
NSString *const PKCheckForUpdatesKey = @"CheckForUpdates";
NSString *const PKCandidatePositionKey = @"CandidatePosition";
NSString *const PKNextDoubtfulKey = @"NextDoubtful";
NSString *const PKSelectionKeysKey = @"SelectionKeys";
NSString *const PKCustomSelectionKeysKey = @"CustomSelectionKeys";
NSString *const PKKeypadPicksKey = @"KeypadPicks";
NSString *const PKWheelScrollKey = @"WheelScroll";
NSString *const PKSpaceActionKey = @"SpaceAction";
NSString *const PKReturnActionKey = @"ReturnAction";
NSString *const PKAddWordCursorKey = @"AddWordCursor";
NSString *const PKGridColumnsKey = @"GridColumns";
NSString *const PKRowWidthKey = @"RowWidth";
NSString *const PKTypingStatsKey = @"TypingStats";
NSString *const PKSwitchLifeKey = @"SwitchLife";
NSString *const PKTypingCandidatesKey = @"TypingCandidates";
NSString *const PKDigitPicksKey = @"DigitPicks";
NSString *const PKJucheKey = @"Juche";
NSString *const PKEnglishPhraseFirstKey = @"EnglishPhraseFirst";
NSString *const PKTabSwitchesModeKey = @"TabSwitchesMode";
NSString *const PKMixedInputKey = @"MixedInput";
NSString *const PKCjkSpacingKey = @"CjkSpacing";
NSString *const PKControlPunctuationKey = @"ControlPunctuation";
NSString *const PKHalfWidthPunctuationKey = @"HalfWidthPunctuation";
NSString *const PKCompositionLimitKey = @"CompositionLimit";
NSString *const PKShuangpinKeysKey = @"ShuangpinKeys";
NSString *const PKBoBanKey = @"BoBan";
NSString *const PKVerticalKey = @"Vertical";
NSString *const PKInputWindowKey = @"InputWindow";
NSString *const PKKeyboardLayoutKey = @"KeyboardLayout";
NSString *const PKInputMethodBundleID = @"org.projectkey.inputmethod.ProjectKey";
NSString *const PKSettingsAppBundleID = @"org.projectkey.Settings";
NSString *const PKClearChoicesNotification = @"org.projectkey.inputmethod.ProjectKey.ClearChoices";
NSString *const PKReloadModelsNotification = @"org.projectkey.inputmethod.ProjectKey.ReloadModels";
NSString *const PKSyncTabInterceptNotification = @"org.projectkey.inputmethod.ProjectKey.SyncTabIntercept";
NSString *const PKQueryTabPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.QueryTabPermission";
NSString *const PKRequestTabPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.RequestTabPermission";
NSString *const PKTabPermissionStatusNotification = @"org.projectkey.inputmethod.ProjectKey.TabPermissionStatus";
NSString *const PKQueryMicrophonesNotification = @"org.projectkey.inputmethod.ProjectKey.QueryMicrophones";
NSString *const PKMicrophonesNotification = @"org.projectkey.inputmethod.ProjectKey.Microphones";
NSString *const PKOpenSettingsNotification = @"org.projectkey.inputmethod.ProjectKey.OpenSettings";
NSString *const PKOpenWelcomeNotification = @"org.projectkey.inputmethod.ProjectKey.OpenWelcome";

// The settings app is the bundled process that is not the input method; the tests have no bundle.
static BOOL InSettingsApp(void) {
  NSString *identifier = NSBundle.mainBundle.bundleIdentifier;
  return identifier && ![identifier isEqualToString:PKInputMethodBundleID];
}

static NSString *const PKSettingsDomain = @"org.projectkey.SharedSettings";

NSUserDefaults *PKDefaults(void) {
  static NSUserDefaults *defaults;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    if (!NSBundle.mainBundle.bundleIdentifier) {
      defaults = NSUserDefaults.standardUserDefaults;
      return;
    }
    defaults = [[NSUserDefaults alloc] initWithSuiteName:PKSettingsDomain];
    // Only the input method can read its previous container's defaults.
    if (!InSettingsApp() && ![defaults boolForKey:@"MigratedInputMethodDefaults"]) {
      NSDictionary *old = [NSUserDefaults.standardUserDefaults persistentDomainForName:PKInputMethodBundleID];
      NSDictionary *existing = [defaults persistentDomainForName:PKSettingsDomain];
      for (NSString *key in old) {
        if (!existing[key]) [defaults setObject:old[key] forKey:key];
      }
      [defaults setBool:YES forKey:@"MigratedInputMethodDefaults"];
    }
  });
  return defaults;
}

NSBundle *PKInputMethodBundle(void) {
  if (!InSettingsApp()) return NSBundle.mainBundle;
  // When launched from ProjectKey.app/Contents/Helpers/Project Key 設定.app, use the enclosing bundle.
  NSURL *parent = NSBundle.mainBundle.bundleURL.URLByDeletingLastPathComponent;
  if ([parent.lastPathComponent isEqualToString:@"Helpers"]) {
    NSURL *contents = parent.URLByDeletingLastPathComponent;
    if ([contents.lastPathComponent isEqualToString:@"Contents"]) {
      NSBundle *enclosing = [NSBundle bundleWithURL:contents.URLByDeletingLastPathComponent];
      if ([enclosing.bundleIdentifier isEqualToString:PKInputMethodBundleID]) return enclosing;
    }
  }
  // Where install.sh, package.sh and the Homebrew cask put it.
  NSString *installed = [PKAccountHome() stringByAppendingPathComponent:@"Library/Input Methods/ProjectKey.app"];
  if (NSBundle *bundle = [NSBundle bundleWithPath:installed]) return bundle;
  return [NSBundle bundleWithPath:@"/Library/Input Methods/ProjectKey.app"];
}

NSString *PKAccountHome(void) {
  struct passwd entry, *result = nullptr;
  char buffer[16384];
  if (getpwuid_r(getuid(), &entry, buffer, sizeof(buffer), &result) == 0 && result) return @(entry.pw_dir);
  return NSHomeDirectory();
}

NSURL *PKSupportDirectory(void) {
  if (const char *overrideDir = getenv("PROJECTKEY_DATA_DIR"); overrideDir && overrideDir[0] != '\0') {
    return [NSURL fileURLWithPath:@(overrideDir) isDirectory:YES];
  }
  NSURL *support = [NSURL fileURLWithPath:[PKAccountHome() stringByAppendingPathComponent:@"Library/Application Support"] isDirectory:YES];
  return [support URLByAppendingPathComponent:@"ProjectKey" isDirectory:YES];
}

extern "C" intptr_t PKTransformStorage(int32_t, const uint8_t*, intptr_t, uint8_t*);

static NSString *StorageText(const char *key) {
  NSInteger index = [NSUserDefaults.standardUserDefaults integerForKey:@"InterfaceLanguage"];
  if (index < 1 || index > 4) {
    NSString *language = NSLocale.preferredLanguages.firstObject;
    index = [language hasPrefix:@"ja"] ? 4 : [language hasPrefix:@"zh-Hans"] ? 2 : [language hasPrefix:@"zh"] ? 1 : 3;
  }
  return [NSString stringWithUTF8String:Interface::Translate(key, static_cast<int>(index - 1))];
}

void PKEnableStorage(void) {
  using namespace ProjectKey::LearningFile;
  codec = [](bool encrypt, std::string_view input, std::string& output) {
    std::string buffer(input.size() + 28, '\0');
    auto n = PKTransformStorage(encrypt, reinterpret_cast<const uint8_t*>(input.data()), input.size(),
                                reinterpret_cast<uint8_t*>(buffer.data()));
    if (n < 0 || static_cast<size_t>(n) > buffer.size()) return false;
    buffer.resize(n);
    output.swap(buffer);
    return true;
  };
  notifyFailure = [](const std::string&, const char *reason) {
    dispatch_async(dispatch_get_main_queue(), ^{
      static NSDate *next;
      if (next.timeIntervalSinceNow > 0) return;
      next = [NSDate dateWithTimeIntervalSinceNow:300];
      if (!NSBundle.mainBundle.bundleIdentifier) return;  // UNUserNotificationCenter throws outside an app bundle
      UNMutableNotificationContent *content = [UNMutableNotificationContent new];
      content.title = @"Project Key";
      content.body = StorageText(reason);
      UNUserNotificationCenter *center = UNUserNotificationCenter.currentNotificationCenter;
      [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert completionHandler:^(BOOL granted, NSError *) {
        if (granted) [center addNotificationRequest:[UNNotificationRequest requestWithIdentifier:@"storage" content:content trigger:nil]
                              withCompletionHandler:nil];
      }];
    });
  };
  Migrate(PKSupportDirectory().fileSystemRepresentation);
}

static void EditUserFile(NSString *name, NSString *header) {
  using namespace ProjectKey::LearningFile;
  if (!NSBundle.mainBundle.bundleIdentifier || !Enabled()) return;
  std::string path = [PKSupportDirectory() URLByAppendingPathComponent:name].fileSystemRepresentation;
  std::string original;
  [NSApp activateIgnoringOtherApps:YES];
  while (!Read(path, original, true, Format::Phrases)) {
    NSAlert *error = [NSAlert new];
    error.messageText = StorageText(lastFailure ?: kReadError);
    [error addButtonWithTitle:StorageText("重試")];
    [error addButtonWithTitle:StorageText("取消")];
    if ([error runModal] != NSAlertFirstButtonReturn) return;
  }
  NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 520, 330)];
  scroll.hasVerticalScroller = YES;
  NSTextView *editor = [[NSTextView alloc] initWithFrame:scroll.bounds];
  editor.richText = NO;
  editor.allowsUndo = YES;
  editor.automaticQuoteSubstitutionEnabled = NO;
  editor.automaticDashSubstitutionEnabled = NO;
  editor.string = original.empty() ? header : [NSString stringWithUTF8String:original.c_str()];
  scroll.documentView = editor;
  NSAlert *alert = [NSAlert new];
  alert.messageText = StorageText([name containsString:@"exclude"] ? "排除詞" : "自訂詞");
  alert.accessoryView = scroll;
  [alert addButtonWithTitle:StorageText("儲存")].keyEquivalent = @"";
  [alert addButtonWithTitle:StorageText("取消")];
  alert.window.initialFirstResponder = editor;
  while ([alert runModal] == NSAlertFirstButtonReturn) {
    if (UpdatePhrases(path, original, editor.string.UTF8String)) return;
    alert.informativeText = StorageText(lastFailure ?: kSaveError);
  }
}

void PKEditUserPhrases(void) {
  EditUserFile(@"phrases.txt", @"# 自訂詞彙\n# 每行寫一個詞，輸入法會自動推算讀音。若讀音不符，可在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 加 @nospeech 停用語音提示，或加 @ja=と-う-きょ-う 指定日文讀音。\n# 加 @key=tokyo 可自訂縮寫。按 Ctrl+Shift+; 後可用縮寫、倉頡或速成查詞。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
}

void PKEditExcludedPhrases(void) {
  EditUserFile(@"exclude-phrases.txt", @"# 排除詞\n# 每行寫一個不想在候選列表看到的詞，輸入法會自動推算讀音。\n# 若要指定讀音，請在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 選字時按 ⌦ 也能將候選詞加入排除詞清單。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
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
  for (NSString *key in [defaults persistentDomainForName:PKSettingsDomain]) {
    if (![key isEqualToString:@"MigratedInputMethodDefaults"]) [defaults removeObjectForKey:key];
  }
}

NSString *PKSelectionKeysError(NSString *keys) {
  std::string error = ProjectKey::SelectionKeysError(keys.UTF8String);
  return error.empty() ? nil : @(error.c_str());
}

BOOL PKRemoveUserWords(void) {
  if (!NSBundle.mainBundle.bundleIdentifier) return YES;  // the tests must not touch the user's files
  BOOL removed = YES;
  for (NSString *name in @[ @"phrases.txt", @"exclude-phrases.txt", @"japanese-phrases.txt", @"japanese-exclude-phrases.txt", @"typing-stats.txt" ]) {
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

static NSURL *SettingsAppURL(void) {
  NSFileManager *files = NSFileManager.defaultManager;
  NSString *installed = [PKAccountHome() stringByAppendingPathComponent:@"Applications/Project Key 設定.app"];
  if ([files fileExistsAtPath:installed]) return [NSURL fileURLWithPath:installed isDirectory:YES];
  NSURL *helper = [NSBundle.mainBundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers/Project Key 設定.app" isDirectory:YES];
  if (helper && [files fileExistsAtPath:helper.path]) return helper;
  return nil;
}

void PKLaunchSettingsApp(BOOL welcome) {
  if (!NSBundle.mainBundle.bundleIdentifier) return;  // unit tests run without a bundle
  NSArray<NSRunningApplication *> *running = [NSRunningApplication runningApplicationsWithBundleIdentifier:PKSettingsAppBundleID];
  if (running.count > 0) {
    PostDistributedNotification(welcome ? PKOpenWelcomeNotification : PKOpenSettingsNotification);
    if (NSURL *url = running.firstObject.bundleURL ?: SettingsAppURL()) {
      NSWorkspaceOpenConfiguration *config = [NSWorkspaceOpenConfiguration configuration];
      config.activates = YES;
      [NSWorkspace.sharedWorkspace openApplicationAtURL:url configuration:config completionHandler:nil];
    }
    return;
  }
  NSURL *url = SettingsAppURL();
  if (!url) return;
  NSWorkspaceOpenConfiguration *config = [NSWorkspaceOpenConfiguration configuration];
  config.activates = YES;
  if (welcome) config.arguments = @[ @"--welcome" ];
  [NSWorkspace.sharedWorkspace openApplicationAtURL:url configuration:config completionHandler:nil];
}

@implementation PKSettingsWindow

+ (void)registerDefaults {
  // The engine's defaults (Settings::DefaultValue), except the settings whose absence means unset.
  NSMutableDictionary *defaults = [NSMutableDictionary dictionary];
  for (int i = 0; i < static_cast<int>(ProjectKey::Setting::kCount); ++i) {
    auto setting = static_cast<ProjectKey::Setting>(i);
    switch (setting) {
      case ProjectKey::Setting::kProofPreviewLastOn:   // Controller::toggleProof
      case ProjectKey::Setting::kChoosingProofLastOn:
      case ProjectKey::Setting::kCustomThemeColor:     // 自訂 is a + until a color is picked
      case ProjectKey::Setting::kCustomBadgeColor:
        continue;
      default:
        defaults[@(ProjectKey::Settings::Name(setting))] = @(ProjectKey::Settings::DefaultValue(setting));
    }
  }
  [defaults addEntriesFromDictionary:@{
    PKCandidatePositionKey : @1,  // before the cursor, as the system Zhuyin input does
    PKEmojiKeyCodeKey : @(kVK_ANSI_Grave),
    PKEmojiModifiersKey : @(NSEventModifierFlagShift),
    PKTabInterceptKey : @NO,
    PKSimplifiedKeyCodeKey : @(kVK_ANSI_F),
    PKSimplifiedModifiersKey : @(NSEventModifierFlagControl | NSEventModifierFlagShift),
    PKDictationKeyCodeKey : @(kVK_RightOption),
    PKDictationModifiersKey : @0,
    PKCandidateSizeKey : @0,
  }];
  [PKDefaults() registerDefaults:defaults];
}

@end
