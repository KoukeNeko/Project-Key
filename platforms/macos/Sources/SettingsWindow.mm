#include <ctime>
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#import "SettingsWindow.h"
#import "Updater/Client.h"

#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <UserNotifications/UserNotifications.h>

#include "common/LearningFile.h"
#include "common/InterfaceMessages.h"
#include "common/Settings.h"
#include "common/SettingsSearch.h"
#include "common/SymbolKeyboard.h"
#include "common/TextSnippets.h"
#include "model/ThirdPartyModels.h"
#include "ocr/OcrModel.h"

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
NSString *const PKAutomaticSpeechKey = @"AutomaticSpeech";
NSString *const PKSpeechChineseKey = @"SpeechChinese";
NSString *const PKSpeechEnglishKey = @"SpeechEnglish";
NSString *const PKSpeechJapaneseKey = @"SpeechJapanese";
NSString *const PKOcrKey = @"Ocr";
NSString *const PKOcrKeyCodeKey = @"OcrKeyCode";
NSString *const PKOcrModifiersKey = @"OcrModifiers";
NSString *const PKOcrActionKey = @"OcrAction";
NSString *const PKOcrKeepLineBreaksKey = @"OcrKeepLineBreaks";
NSString *const PKOcrQrCodeKey = @"OcrQrCode";
NSString *const PKOcrEngineKey = @"OcrEngine";
NSString *const PKTextSnippetsKey = @"TextSnippets";
NSString *const PKTextSnippetsInEnglishKey = @"TextSnippetsInEnglish";
NSString *const PKCheckForUpdatesKey = @"CheckForUpdates";
NSString *const PKSelectionModelKey = @"SelectionModel";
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
NSString *const PKZhuyinKeysKey = @"ZhuyinKeys";
NSString *const PKCjkSpacingKey = @"CjkSpacing";
NSString *const PKControlPunctuationKey = @"ControlPunctuation";
NSString *const PKHalfWidthPunctuationKey = @"HalfWidthPunctuation";
NSString *const PKHalfWidthMarksKey = @"HalfWidthMarks";
NSString *const PKBackslashKeyKey = @"BackslashKey";
NSString *const PKSymbolKeyboardKey = @"SymbolKeyboard";
NSString *const PKCompositionLimitKey = @"CompositionLimit";
NSString *const PKShuangpinKeysKey = @"ShuangpinKeys";
NSString *const PKBoBanKey = @"BoBan";
NSString *const PKVerticalKey = @"Vertical";
NSString *const PKInputWindowKey = @"InputWindow";
NSString *const PKInputWindowScaleKey = @"InputWindowScale";
NSString *const PKKeyboardLayoutKey = @"KeyboardLayout";
NSString *const PKInputMethodBundleID = @"org.projectkey.inputmethod.ProjectKey";
NSString *const PKSettingsAppBundleID = @"org.projectkey.Settings";
NSString *const PKClearChoicesNotification = @"org.projectkey.inputmethod.ProjectKey.ClearChoices";
NSString *const PKStorageReadyNotification = @"org.projectkey.inputmethod.ProjectKey.StorageReady";
NSString *const PKReloadModelsNotification = @"org.projectkey.inputmethod.ProjectKey.ReloadModels";
NSString *const PKSyncTabInterceptNotification = @"org.projectkey.inputmethod.ProjectKey.SyncTabIntercept";
NSString *const PKQueryTabPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.QueryTabPermission";
NSString *const PKRequestTabPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.RequestTabPermission";
NSString *const PKTabPermissionStatusNotification = @"org.projectkey.inputmethod.ProjectKey.TabPermissionStatus";
NSString *const PKQueryMicrophonesNotification = @"org.projectkey.inputmethod.ProjectKey.QueryMicrophones";
NSString *const PKMicrophonesNotification = @"org.projectkey.inputmethod.ProjectKey.Microphones";
NSString *const PKOpenSettingsNotification = @"org.projectkey.inputmethod.ProjectKey.OpenSettings";
NSString *const PKOpenWelcomeNotification = @"org.projectkey.inputmethod.ProjectKey.OpenWelcome";
NSString *const PKReloadOcrNotification = @"org.projectkey.inputmethod.ProjectKey.ReloadOcr";
NSString *const PKPauseOcrHotkeyNotification = @"org.projectkey.inputmethod.ProjectKey.PauseOcrHotkey";
NSString *const PKTriggerOcrNotification = @"org.projectkey.inputmethod.ProjectKey.TriggerOcr";
NSString *const PKQueryOcrPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.QueryOcrPermission";
NSString *const PKRequestOcrPermissionNotification = @"org.projectkey.inputmethod.ProjectKey.RequestOcrPermission";
NSString *const PKOcrPermissionStatusNotification = @"org.projectkey.inputmethod.ProjectKey.OcrPermissionStatus";

NSString *PKOcrModelFolder(void) { return @(ProjectKey::OcrModel::kFolder); }
NSString *PKOcrModelPrefix(void) { return @(ProjectKey::OcrModel::kReleasePrefix); }
NSArray<NSString *> *PKOcrModelRequiredFiles(void) {
  NSMutableArray<NSString *> *files = [NSMutableArray arrayWithCapacity:ProjectKey::OcrModel::kRequiredFiles.size()];
  for (const char *name : ProjectKey::OcrModel::kRequiredFiles) [files addObject:@(name)];
  return files;
}
NSString *PKOcrModelRunnerName(void) { return @(ProjectKey::OcrModel::kRunnerName); }

NSString *PKShanjieModelManifest(void) {
  std::string text = std::string(ProjectKey::ThirdPartyModels::kRootFolder) + '\t' +
                     ProjectKey::ThirdPartyModels::kShanjieFolder + '\t' +
                     ProjectKey::ThirdPartyModels::kShanjieVersion;
  for (const auto &asset : ProjectKey::ThirdPartyModels::kShanjieAssets) {
    text += '\n';
    text += asset.file;
    text += '\t';
    text += asset.url;
    text += '\t';
    text += asset.sha256;
    text += '\t';
    text += std::to_string(asset.size);
  }
  return @(text.c_str());
}

NSString *PKInstalledShanjieModelVersion(void) {
  NSURL *support = PKSupportDirectory();
  if (!support.path) return @"";
  return @(ProjectKey::ThirdPartyModels::InstalledShanjieVersion(support.fileSystemRepresentation).c_str());
}

NSString *PKImportShanjieModelDir(NSURL *url) {
  NSURL *support = PKSupportDirectory();
  if (!url.path || !support.path) return @"無效的路徑";
  std::string error;
  if (ProjectKey::ThirdPartyModels::ImportShanjieDirectory(url.fileSystemRepresentation,
                                                           support.fileSystemRepresentation, error)) {
    return nil;
  }
  return @(error.empty() ? "匯入失敗" : error.c_str());
}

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

static NSString *const kClearAllTokenFile = @".clear-stats";
static NSString *const kClearAllTokenPrefix = @"all:";
static constexpr size_t kClearAllTokenBytes = 16;
static constexpr size_t kClearAllTokenHexLen = kClearAllTokenBytes * 2;
static constexpr time_t kClearAllTokenMaxAgeSeconds = 60;

static NSString *ClearAllTokenPath(void) {
  return [PKSupportDirectory() URLByAppendingPathComponent:kClearAllTokenFile].path;
}

static BOOL IsLowerHexToken(NSString *token) {
  if (token.length != kClearAllTokenHexLen) return NO;
  for (NSUInteger i = 0; i < kClearAllTokenHexLen; ++i) {
    unichar c = [token characterAtIndex:i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return NO;
  }
  return YES;
}

NSString *PKWriteClearAllToken(void) {
  NSURL *dir = PKSupportDirectory();
  if (!dir.path) return nil;
  NSError *error = nil;
  if (![NSFileManager.defaultManager createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:nil error:&error]) {
    NSLog(@"Project Key: cannot create %@: %@", dir.path, error);
    return nil;
  }
  unsigned char randomBytes[kClearAllTokenBytes];
  arc4random_buf(randomBytes, sizeof(randomBytes));
  static const char kHex[] = "0123456789abcdef";
  char hex[kClearAllTokenHexLen + 1];
  for (size_t i = 0; i < kClearAllTokenBytes; ++i) {
    hex[i * 2] = kHex[randomBytes[i] >> 4];
    hex[i * 2 + 1] = kHex[randomBytes[i] & 0x0f];
  }
  hex[kClearAllTokenHexLen] = '\0';

  const char *path = ClearAllTokenPath().fileSystemRepresentation;
  unlink(path);
  int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
  if (fd < 0) return nil;
  size_t written = 0;
  while (written < kClearAllTokenHexLen) {
    ssize_t n = write(fd, hex + written, kClearAllTokenHexLen - written);
    if (n <= 0) {
      close(fd);
      unlink(path);
      return nil;
    }
    written += static_cast<size_t>(n);
  }
  if (close(fd) != 0) {
    unlink(path);
    return nil;
  }
  return [kClearAllTokenPrefix stringByAppendingString:@(hex)];
}

void PKDiscardClearAllToken(void) {
  const char *path = ClearAllTokenPath().fileSystemRepresentation;
  if (path) unlink(path);
}

BOOL PKConsumeClearAllToken(id object) {
  if (![object isKindOfClass:NSString.class]) return NO;
  NSString *note = object;
  if (![note hasPrefix:kClearAllTokenPrefix]) return NO;
  NSString *token = [note substringFromIndex:kClearAllTokenPrefix.length];
  if (!IsLowerHexToken(token)) return NO;

  const char *path = ClearAllTokenPath().fileSystemRepresentation;
  if (!path) return NO;
  int fd = open(path, O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return NO;
  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 077) != 0) {
    close(fd);
    return NO;
  }
  time_t now = std::time(nullptr);
  bool expired = st.st_mtime > now + 5 || now - st.st_mtime > kClearAllTokenMaxAgeSeconds;
  char stored[kClearAllTokenHexLen + 1];
  size_t total = 0;
  while (total < sizeof(stored)) {
    ssize_t n = read(fd, stored + total, sizeof(stored) - total);
    if (n < 0) {
      close(fd);
      return NO;
    }
    if (n == 0) break;
    total += static_cast<size_t>(n);
  }
  close(fd);
  if (expired) {
    unlink(path);
    return NO;
  }
  const char *expected = token.UTF8String;
  if (total != kClearAllTokenHexLen || !expected) return NO;
  unsigned char diff = 0;
  for (size_t i = 0; i < kClearAllTokenHexLen; ++i) {
    diff |= static_cast<unsigned char>(stored[i] ^ expected[i]);
  }
  if (diff != 0) return NO;
  unlink(path);
  return YES;
}

extern "C" intptr_t PKTransformStorage(int32_t, const uint8_t*, intptr_t, uint8_t*);

static NSString *StorageText(const char *key) {
  NSInteger index = [PKDefaults() integerForKey:@"InterfaceLanguage"];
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
    if (PKStorageUnavailable()) return;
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
}

extern "C" bool PKPrepareStorage(bool interactive, bool create);

// A missing key for existing ciphertext must be recovered, never replaced.
static bool CanCreateStorageKey(const std::filesystem::path& folder) {
  using namespace ProjectKey::LearningFile;
  for (auto name : kLearningFiles) {
    std::error_code error;
    auto path = folder / name;
    if (!std::filesystem::exists(path, error) && !error) continue;
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    char header[sizeof(kHeader) - 1];
    file.read(header, sizeof(header));
    if (file.bad() || std::string_view(header, file.gcount()).starts_with("PK-AESGCM-")) return false;
  }
  return true;
}

void PKRequestStorage(BOOL interactive, void (^completion)(BOOL)) {
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    BOOL ready = PKPrepareStorage(interactive, CanCreateStorageKey(PKSupportDirectory().fileSystemRepresentation));
    dispatch_async(dispatch_get_main_queue(), ^{
      if (ready) ProjectKey::LearningFile::Migrate(PKSupportDirectory().fileSystemRepresentation);
      [NSNotificationCenter.defaultCenter postNotificationName:@"PKStorageFinished" object:nil];
      completion(ready);
    });
  });
}

static const NSEventModifierFlags kEditShortcutModifierMask =
    NSEventModifierFlagCommand | NSEventModifierFlagShift | NSEventModifierFlagOption | NSEventModifierFlagControl;

static BOOL MenuHasAction(NSMenu *menu, SEL action) {
  for (NSMenuItem *item in menu.itemArray) {
    if (item.action == action) return YES;
    if (item.hasSubmenu && MenuHasAction(item.submenu, action)) return YES;
  }
  return NO;
}

static NSMenuItem *AddLocalizedMenuItem(NSMenu *menu, NSString *titleKey, SEL action, NSString *keyEquivalent,
                                        NSEventModifierFlags modifiers) {
  NSMenuItem *item = [menu addItemWithTitle:@"" action:action keyEquivalent:keyEquivalent];
  item.keyEquivalentModifierMask = modifiers;
  item.representedObject = titleKey;
  return item;
}

NSMenu *PKCreateSettingsMainMenu(void) {
  NSMenu *mainMenu = [[NSMenu alloc] init];

  NSMenu *appMenu = [[NSMenu alloc] init];
  AddLocalizedMenuItem(appMenu, @"關閉視窗", @selector(performClose:), @"w", NSEventModifierFlagCommand);
  AddLocalizedMenuItem(appMenu, @"結束 Project Key 設定", @selector(terminate:), @"q", NSEventModifierFlagCommand);
  NSMenuItem *appItem = [[NSMenuItem alloc] init];
  appItem.submenu = appMenu;
  [mainMenu addItem:appItem];

  NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@""];
  AddLocalizedMenuItem(editMenu, @"還原", @selector(undo:), @"z", NSEventModifierFlagCommand);
  AddLocalizedMenuItem(editMenu, @"重做", @selector(redo:), @"z", NSEventModifierFlagCommand | NSEventModifierFlagShift);
  [editMenu addItem:NSMenuItem.separatorItem];
  AddLocalizedMenuItem(editMenu, @"剪下", @selector(cut:), @"x", NSEventModifierFlagCommand);
  AddLocalizedMenuItem(editMenu, @"拷貝", @selector(copy:), @"c", NSEventModifierFlagCommand);
  AddLocalizedMenuItem(editMenu, @"貼上", @selector(paste:), @"v", NSEventModifierFlagCommand);
  [editMenu addItem:NSMenuItem.separatorItem];
  AddLocalizedMenuItem(editMenu, @"全選", @selector(selectAll:), @"a", NSEventModifierFlagCommand);
  NSMenuItem *editItem = [[NSMenuItem alloc] init];
  editItem.representedObject = @"編輯";
  editItem.submenu = editMenu;
  [mainMenu addItem:editItem];

  return mainMenu;
}

void PKUpdateSettingsMainMenuTitles(NSMenu *mainMenu, NSString * (^localize)(NSString *)) {
  if (!mainMenu || !localize) return;
  for (NSMenuItem *item in mainMenu.itemArray) {
    if ([item.representedObject isKindOfClass:NSString.class]) {
      NSString *title = localize(item.representedObject);
      item.title = title;
      if (item.hasSubmenu) item.submenu.title = title;
    }
    if (item.hasSubmenu) PKUpdateSettingsMainMenuTitles(item.submenu, localize);
  }
}

@implementation PKPlainTextView

- (SEL)editActionForEvent:(NSEvent *)event {
  NSEventModifierFlags modifiers = event.modifierFlags & kEditShortcutModifierMask;
  // Use `characters` rather than `charactersIgnoringModifiers`: on non-Latin layouts (e.g. Zhuyin,
  // Russian) and Dvorak-QWERTY ⌘, macOS maps Command shortcuts onto `characters` while
  // `charactersIgnoringModifiers` retains the unmodified layout glyph (e.g. ㄒ or k).
  NSString *key = event.characters.lowercaseString;
  if (modifiers == NSEventModifierFlagCommand) {
    if ([key isEqualToString:@"x"]) return @selector(cut:);
    if ([key isEqualToString:@"c"]) return @selector(copy:);
    if ([key isEqualToString:@"v"]) return @selector(paste:);
    if ([key isEqualToString:@"a"]) return @selector(selectAll:);
    if ([key isEqualToString:@"z"]) return @selector(undo:);
  } else if (modifiers == (NSEventModifierFlagCommand | NSEventModifierFlagShift)) {
    if ([key isEqualToString:@"z"]) return @selector(redo:);
  }
  return nullptr;
}

- (BOOL)performKeyEquivalent:(NSEvent *)event {
  if ([super performKeyEquivalent:event]) return YES;
  if (event.type != NSEventTypeKeyDown || self.window.firstResponder != self) return NO;
  SEL action = [self editActionForEvent:event];
  if (!action) return NO;
  // Let AppKit's Edit menu dispatch standard shortcuts when one is installed so menu bar feedback
  // and user-customized key equivalents stay intact.
  if (NSApp.mainMenu && MenuHasAction(NSApp.mainMenu, action)) return NO;
  if (action == @selector(undo:)) {
    if (self.undoManager.canUndo) [self.undoManager undo];
    return YES;
  }
  if (action == @selector(redo:)) {
    if (self.undoManager.canRedo) [self.undoManager redo];
    return YES;
  }
  if (action == @selector(cut:)) {
    [self cut:nil];
    return YES;
  }
  if (action == @selector(copy:)) {
    [self copy:nil];
    return YES;
  }
  if (action == @selector(paste:)) {
    [self paste:nil];
    return YES;
  }
  if (action == @selector(selectAll:)) {
    [self selectAll:nil];
    return YES;
  }
  return NO;
}

@end

NSTextView *PKCreatePlainTextEditor(NSRect frame) {
  PKPlainTextView *editor = [[PKPlainTextView alloc] initWithFrame:frame];
  editor.richText = NO;
  editor.allowsUndo = YES;
  editor.automaticQuoteSubstitutionEnabled = NO;
  editor.automaticDashSubstitutionEnabled = NO;
  return editor;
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
  NSTextView *editor = PKCreatePlainTextEditor(scroll.bounds);
  editor.string = original.empty() ? header : [NSString stringWithUTF8String:original.c_str()];
  scroll.documentView = editor;
  NSAlert *alert = [NSAlert new];
  alert.messageText = StorageText([name containsString:@"exclude"] ? "排除詞" : [name hasPrefix:@"english"] ? "英文自訂詞" : "自訂詞");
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

void PKEditEnglishPhrases(void) {
  EditUserFile(@"english-phrases.txt", @"# 英文自訂詞\n# 每行寫一個英文詞，中英混打時會認成英文，並照這裡的大小寫輸入。\n# 使用範例時，請移除行首的 # 和空格。\n# Orca\n# Orca Slicer\n#\n# 只能用英文字母、數字、半形符號和空格，字母和數字合計至少兩個，其中要有字母。\n# 詞中的符號不必輸入，如 Node.js 輸入 nodejs 即可。\n# 按鍵同時能拼成完整注音時，以注音優先。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
}

void PKEditJapanesePhrases(void) {
  EditUserFile(@"japanese-phrases.txt", @"# 每行一個日文詞：詞、空白、平假名讀音\n# 讀音的假名以 - 連接，中間不留空白\n# 例：漢字 か-ん-じ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

void PKEditJapaneseExcludedPhrases(void) {
  EditUserFile(@"japanese-exclude-phrases.txt", @"# 每行一個不要出現的日文詞：詞、空白、讀音，格式同日文自訂詞\n# 選字時按 ⌦ 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

void PKEditSymbolKeyboard(void) {
  if (!NSBundle.mainBundle.bundleIdentifier) return;
  NSURL *folder = PKSupportDirectory();
  NSURL *url = [folder URLByAppendingPathComponent:@(ProjectKey::kSymbolKeyboardFile)];
  const std::string utf8Path(url.fileSystemRepresentation);
  [NSApp activateIgnoringOtherApps:YES];
  std::string original;
  bool existed = false;
  while (YES) {
    auto status = ProjectKey::ReadSymbolKeyboardFile(utf8Path, original, existed);
    if (status == ProjectKey::SymbolFileStatus::kOk) break;
    NSAlert *error = [NSAlert new];
    error.messageText = StorageText("自訂鍵盤符號表");
    error.informativeText = StorageText(ProjectKey::SymbolFileErrorMessage(status));
    [error addButtonWithTitle:StorageText("重試")];
    [error addButtonWithTitle:StorageText("取消")];
    if ([error runModal] != NSAlertFirstButtonReturn) return;
  }
  const std::string initialUtf8 = original.empty() ? ProjectKey::DefaultSymbolTableTemplate() : original;
  NSString *initial = [[NSString alloc] initWithBytes:initialUtf8.data() length:initialUtf8.size() encoding:NSUTF8StringEncoding];
  NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 560, 360)];
  scroll.hasVerticalScroller = YES;
  NSTextView *editor = PKCreatePlainTextEditor(scroll.bounds);
  editor.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
  editor.string = initial ?: @"";
  scroll.documentView = editor;
  NSAlert *alert = [NSAlert new];
  alert.messageText = StorageText("自訂鍵盤符號表");
  alert.accessoryView = scroll;
  [alert addButtonWithTitle:StorageText("儲存")].keyEquivalent = @"";
  [alert addButtonWithTitle:StorageText("取消")];
  alert.window.initialFirstResponder = editor;
  while ([alert runModal] == NSAlertFirstButtonReturn) {
    NSData *data = [editor.string dataUsingEncoding:NSUTF8StringEncoding];
    std::string body = data ? std::string(static_cast<const char *>(data.bytes), data.length) : std::string();
    auto status = ProjectKey::SaveSymbolKeyboardFile(utf8Path, original, existed, body);
    if (status == ProjectKey::SymbolFileStatus::kOk) return;
    alert.informativeText = StorageText(ProjectKey::SymbolFileErrorMessage(status));
  }
}

BOOL PKResetSymbolKeyboard(void) {
  if (!NSBundle.mainBundle.bundleIdentifier) return YES;
  NSURL *file = [PKSupportDirectory() URLByAppendingPathComponent:@(ProjectKey::kSymbolKeyboardFile)];
  if (!ProjectKey::ResetSymbolKeyboardFile(file.fileSystemRepresentation)) {
    NSLog(@"Project Key: cannot remove %@", file.path);
    return NO;
  }
  return YES;
}

static std::vector<ProjectKey::TextSnippet> SnippetsFromArrays(NSArray<NSString *> *codes, NSArray<NSString *> *texts) {
  std::vector<ProjectKey::TextSnippet> list;
  const NSUInteger count = MIN(codes.count, texts.count);
  list.reserve(count);
  for (NSUInteger i = 0; i < count; ++i) {
    list.push_back({codes[i].UTF8String ?: "", texts[i].UTF8String ?: ""});
  }
  return list;
}

static std::string SnippetsFilePath(void) {
  return [PKSupportDirectory() URLByAppendingPathComponent:@(ProjectKey::kTextSnippetsFile)].fileSystemRepresentation;
}

NSInteger PKMaxSnippetCount(void) {
  return static_cast<NSInteger>(ProjectKey::kMaxSnippetCount);
}

NSData *PKLoadSnippets(NSString **rawOut, NSString **errorOut) {
  if (rawOut) *rawOut = @"";
  if (errorOut) *errorOut = nil;
  if (!NSBundle.mainBundle.bundleIdentifier) {
    return [NSData dataWithBytes:"[]" length:2];
  }
  std::vector<ProjectKey::TextSnippet> snippets;
  std::string raw;
  if (!ProjectKey::ReadSnippetsFile(SnippetsFilePath(), snippets, raw)) {
    if (errorOut) *errorOut = @(ProjectKey::LearningFile::lastFailure ?: ProjectKey::LearningFile::kReadError);
    return nil;
  }
  if (rawOut) *rawOut = [[NSString alloc] initWithBytes:raw.data() length:raw.size() encoding:NSUTF8StringEncoding] ?: @"";
  std::string json = ProjectKey::SnippetsToJson(snippets);
  return [NSData dataWithBytes:json.data() length:json.size()];
}

BOOL PKSaveSnippets(NSString *rawOriginal, NSArray<NSString *> *codes, NSArray<NSString *> *texts,
                    NSString **savedRawOut, NSString **errorOut) {
  if (savedRawOut) *savedRawOut = rawOriginal;
  if (errorOut) *errorOut = nil;
  if (!NSBundle.mainBundle.bundleIdentifier) return YES;
  if (PKStorageUnavailable()) {
    if (errorOut) *errorOut = @"請先授權存取鑰匙圈，才能讀寫加密的文字範本。";
    return NO;
  }
  std::string saved;
  auto list = SnippetsFromArrays(codes, texts);
  if (!ProjectKey::SaveSnippetsFile(SnippetsFilePath(), rawOriginal.UTF8String ?: "", list, &saved)) {
    if (errorOut) *errorOut = @(ProjectKey::LearningFile::lastFailure ?: ProjectKey::LearningFile::kSaveError);
    return NO;
  }
  if (savedRawOut) *savedRawOut = [[NSString alloc] initWithBytes:saved.data() length:saved.size() encoding:NSUTF8StringEncoding] ?: @"";
  return YES;
}

NSString *PKValidateSnippetCode(NSString *code) {
  const char *err = ProjectKey::ValidateSnippetCode(code.UTF8String ?: "");
  return err ? @(err) : nil;
}

NSString *PKValidateSnippetText(NSString *text) {
  const char *err = ProjectKey::ValidateSnippetText(text.UTF8String ?: "");
  return err ? @(err) : nil;
}

NSString *PKNormalizeSnippetCode(NSString *code) {
  std::string norm = ProjectKey::NormalizeSnippetCode(code.UTF8String ?: "");
  return @(norm.c_str());
}

BOOL PKDetectSnippetCsvHeader(NSData *csvData) {
  std::string_view bytes(static_cast<const char *>(csvData.bytes), csvData.length);
  return ProjectKey::DetectSnippetCsvHeader(bytes) ? YES : NO;
}

NSData *PKPreviewSnippetsCsv(NSData *csvData, NSArray<NSString *> *existingCodes,
                             NSArray<NSString *> *existingTexts, BOOL skipHeader) {
  std::string_view bytes(static_cast<const char *>(csvData.bytes), csvData.length);
  auto existing = SnippetsFromArrays(existingCodes, existingTexts);
  auto preview = ProjectKey::PreviewSnippetsCsv(bytes, existing, skipHeader != NO);
  std::string json = ProjectKey::SnippetCsvPreviewToJson(preview);
  return [NSData dataWithBytes:json.data() length:json.size()];
}

NSData *PKApplySnippetsCsvImport(NSData *csvData, NSArray<NSString *> *existingCodes,
                                 NSArray<NSString *> *existingTexts, BOOL skipHeader,
                                 NSInteger policy) {
  std::string_view bytes(static_cast<const char *>(csvData.bytes), csvData.length);
  auto existing = SnippetsFromArrays(existingCodes, existingTexts);
  auto preview = ProjectKey::PreviewSnippetsCsv(bytes, existing, skipHeader != NO);
  if (preview.status != ProjectKey::SnippetCsvStatus::kOk) return nil;
  auto applied = ProjectKey::ApplySnippetsImport(existing, preview, static_cast<ProjectKey::SnippetConflictPolicy>(policy));
  if (applied.limitReached) return nil;
  std::string json = ProjectKey::SnippetsToJson(applied.snippets);
  return [NSData dataWithBytes:json.data() length:json.size()];
}

NSData *PKFormatSnippetsCsv(NSArray<NSString *> *codes, NSArray<NSString *> *texts) {
  std::string csv = ProjectKey::FormatSnippetsCsv(SnippetsFromArrays(codes, texts));
  return [NSData dataWithBytes:csv.data() length:csv.size()];
}

NSData *PKPickAndReadCsvFile(NSString **fileNameOut, NSString **errorOut) {
  if (fileNameOut) *fileNameOut = @"";
  if (errorOut) *errorOut = nil;
  NSOpenPanel *panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = YES;
  panel.canChooseDirectories = NO;
  panel.allowsMultipleSelection = NO;
  panel.allowedContentTypes = @[ UTTypeCommaSeparatedText ];
  if ([panel runModal] != NSModalResponseOK || !panel.URL) return nil;
  NSURL *url = panel.URL;
  if (fileNameOut) *fileNameOut = url.lastPathComponent ?: @"";
  BOOL scoped = [url startAccessingSecurityScopedResource];
  std::string bytes;
  const char *errKey = nullptr;
  bool ok = ProjectKey::ReadCsvImportFile(url.fileSystemRepresentation, bytes, errKey);
  if (scoped) [url stopAccessingSecurityScopedResource];
  if (!ok) {
    if (errorOut) *errorOut = @(errKey ?: ProjectKey::LearningFile::kReadError);
    return nil;
  }
  return [NSData dataWithBytes:bytes.data() length:bytes.size()];
}

BOOL PKSaveCsvFile(NSData *csvData, NSString *defaultName, NSString **errorOut) {
  if (errorOut) *errorOut = nil;
  NSSavePanel *panel = [NSSavePanel savePanel];
  panel.allowedContentTypes = @[ UTTypeCommaSeparatedText ];
  panel.nameFieldStringValue = defaultName;
  if ([panel runModal] != NSModalResponseOK || !panel.URL) return NO;
  NSURL *url = panel.URL;
  BOOL scoped = [url startAccessingSecurityScopedResource];
  std::string_view bytes(static_cast<const char *>(csvData.bytes), csvData.length);
  bool ok = ProjectKey::WriteCsvExportFile(url.fileSystemRepresentation, bytes);
  if (scoped) [url stopAccessingSecurityScopedResource];
  if (!ok && errorOut) *errorOut = @"匯出失敗，請確認寫入權限後重試。";
  return ok ? YES : NO;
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
  [NSDistributedNotificationCenter.defaultCenter postNotificationName:PKReloadModelsNotification
                                                               object:nil
                                                             userInfo:nil
                                                   deliverImmediately:YES];
  [NSDistributedNotificationCenter.defaultCenter postNotificationName:PKReloadOcrNotification
                                                               object:nil
                                                             userInfo:nil
                                                   deliverImmediately:YES];
}

NSString *PKSelectionKeysError(NSString *keys) {
  std::string error = ProjectKey::SelectionKeysError(keys.UTF8String);
  return error.empty() ? nil : @(error.c_str());
}

const NSInteger PKDefaultHalfWidthMarks = ProjectKey::kDefaultHalfWidthMarks;

NSArray<NSArray<NSArray<NSString *> *> *> *PKWidthMarks(void) {
  NSMutableArray *marks = [NSMutableArray array], *symbols = [NSMutableArray array];
  for (const auto &mark : ProjectKey::kWidthMarks) {
    NSMutableArray *group = marks.count < ProjectKey::kPunctuationMarks ? marks : symbols;
    [group addObject:@[ @(mark[0]), @(mark[1]), @(mark[2]) ]];
  }
  return @[ marks, symbols ];
}

NSArray<NSNumber *> *PKFindSettings(NSString *query, NSString *settings) {
  NSMutableArray<NSNumber *> *lines = [NSMutableArray array];
  for (size_t line : ProjectKey::FindSettings(query.UTF8String, settings.UTF8String)) [lines addObject:@(line)];
  return lines;
}

BOOL PKRemoveUserWords(void) {
  if (!NSBundle.mainBundle.bundleIdentifier) return YES;  // the tests must not touch the user's files
  NSURL *support = PKSupportDirectory();
  std::error_code dirError;
  if (!std::filesystem::exists(ProjectKey::Path(support.fileSystemRepresentation), dirError)) {
    return dirError ? NO : YES;
  }
  ProjectKey::LearningFile::Lock lock(SnippetsFilePath());
  if (!lock) return NO;
  BOOL removed = YES;
  for (NSString *name in @[ @"phrases.txt", @"exclude-phrases.txt", @"english-phrases.txt", @"japanese-phrases.txt", @"japanese-exclude-phrases.txt", @(ProjectKey::kTextSnippetsFile), @"typing-stats.txt", @(ProjectKey::kSymbolKeyboardFile) ]) {
    NSURL *file = [support URLByAppendingPathComponent:name];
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

BOOL PKOcrPermissionGranted(void) {
  // Screen Recording permission belongs to ProjectKey.app (which spawns ProjectKeyOCR), never Project Key 設定.app.
  if (InSettingsApp()) return NO;
  return CGPreflightScreenCaptureAccess();
}

BOOL PKRequestOcrPermission(void) {
  if (InSettingsApp()) {
    if (PKIsInputMethodRunning()) {
      PostDistributedNotification(PKRequestOcrPermissionNotification);
    } else {
      PKOpenScreenCaptureSettings();
    }
    return NO;
  }
  return CGRequestScreenCaptureAccess();
}

void PKQueryOcrPermission(void) {
  PostDistributedNotification(PKQueryOcrPermissionNotification);
}

void PKOpenScreenCaptureSettings(void) {
  OpenSystemSettingsPane(@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture");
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
      case ProjectKey::Setting::kSpeechModel:          // KeepSpeechModel, which only a stored choice moves
      case ProjectKey::Setting::kAutomaticSpeech:
      case ProjectKey::Setting::kSpeechChinese:
      case ProjectKey::Setting::kSpeechEnglish:
      case ProjectKey::Setting::kSpeechJapanese:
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
    PKOcrKeyCodeKey : @(kVK_ANSI_2),
    PKOcrModifiersKey : @(NSEventModifierFlagOption | NSEventModifierFlagShift),
    PKCandidateSizeKey : @0,
  }];
  [PKDefaults() registerDefaults:defaults];
  // 標點寬度 was the switch 半形標點: its stored YES becomes 半形, a number as the settings window reads it.
  if ([PKDefaults() objectForKey:PKHalfWidthPunctuationKey] == (__bridge id)kCFBooleanTrue) {
    [PKDefaults() setInteger:1 forKey:PKHalfWidthPunctuationKey];
  }
}

@end
