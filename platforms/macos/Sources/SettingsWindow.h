// The settings window opened from the input menu, and the defaults it edits.
// Also the Objective-C header SettingsForm.swift imports.
#import <Cocoa/Cocoa.h>

#import "CandidatePanel.h"

NS_ASSUME_NONNULL_BEGIN

// Proof row modes: 0 always, 1 when something is doubtful, 2 off.
FOUNDATION_EXPORT NSString *const PKProofPreviewKey;     // the bubble beside the text while typing
FOUNDATION_EXPORT NSString *const PKChoosingProofKey;    // the row under the candidates while choosing
FOUNDATION_EXPORT NSString *const PKAbbreviatedKey;      // 簡拼: a lone symbol stands for a syllable
FOUNDATION_EXPORT NSString *const PKOmitTonesKey;        // a key in the place a whole syllable ends in starts the next
FOUNDATION_EXPORT NSString *const PKFuzzySoundsKey;       // 近似音: the words of a near sound are offered too
FOUNDATION_EXPORT NSString *const PKEmojiListKey;         // 表情符號表: ~ opens the emoji; off, it types ～
FOUNDATION_EXPORT NSString *const PKAssociatedPhrasesKey;  // 聯想詞: after a commit, the phrases that follow it are offered
FOUNDATION_EXPORT NSString *const PKRememberChoicesKey;  // the user override model
FOUNDATION_EXPORT NSString *const PKEnglishModeKey;      // 英文模式: 英 can be switched to, by the two keys below
FOUNDATION_EXPORT NSString *const PKShiftToggleKey;      // a lone Shift switches 中/英
FOUNDATION_EXPORT NSString *const PKFullWidthToggleKey;  // ⇧ Space switches full-width
FOUNDATION_EXPORT NSString *const PKModePerAppKey;       // each app keeps its own 中/英 and full-width
FOUNDATION_EXPORT NSString *const PKCapsLockToggleKey;   // Caps Lock switches 中/英 and letters stay lowercase
FOUNDATION_EXPORT NSString *const PKJapaneseKey;         // 日文輸入: 0 off; 1 romaji, 2 Zhuyin (Setting::kJapanese)
FOUNDATION_EXPORT NSString *const PKEnglishToZhuyinKey;  // that Tab turns Zhuyin typed in 英 into a composition
FOUNDATION_EXPORT NSString *const PKZhuyinToEnglishKey;  // and English typed in 中 back into English
FOUNDATION_EXPORT NSString *const PKTabInterceptKey;     // macOS CGEventTap intercepts Tab before Electron/Chromium apps see it
FOUNDATION_EXPORT NSString *const PKCandidatePositionKey;  // candidates for the word: 0 after the cursor, 1 before it
FOUNDATION_EXPORT NSString *const PKNextDoubtfulKey;       // picking a candidate moves on to the next doubtful word
FOUNDATION_EXPORT NSString *const PKKeypadPicksKey;        // the keypad's digits pick from the row shown while typing
FOUNDATION_EXPORT NSString *const PKWheelScrollKey;        // the wheel or a swipe over the candidate window moves a row at a time
FOUNDATION_EXPORT NSString *const PKSpaceActionKey;        // Space with a composition: 0 選字, 1 輸入空白, 2 送出整句, 3 無動作
FOUNDATION_EXPORT NSString *const PKReturnActionKey;       // Return with a composition: 0 原樣送出, 1 送出整句
FOUNDATION_EXPORT NSString *const PKGridColumnsKey;        // candidates per row: 0 to 3 for 6 to 9
FOUNDATION_EXPORT NSString *const PKInputWindowKey;        // the sentence shows only in the candidate window, the app a placeholder
FOUNDATION_EXPORT NSString *const PKRowWidthKey;           // the row shown folded: 0 packs its candidates, 1 keeps the grid's width
FOUNDATION_EXPORT NSString *const PKVerticalKey;           // 候選字排列: 0 橫式, 1 直式, a candidate per line
FOUNDATION_EXPORT NSString *const PKKeyboardLayoutKey;    // 0 大千, 1 倚天, 2 許氏, 3 倚天 26 鍵, 4 IBM, 5 to 23 the romanizations
FOUNDATION_EXPORT NSString *const PKSimplifiedKey;         // 簡體中文: Simplified goes to the app, and 繁/簡 can be switched
FOUNDATION_EXPORT NSString *const PKSimplifiedToggleKey;   // ⌃⇧F switches 繁/簡
FOUNDATION_EXPORT NSString *const PKSimplifiedKeyboardLayoutKey;  // 簡體中文's, as PKKeyboardLayoutKey's; -1 for the same
FOUNDATION_EXPORT NSString *const PKDictationKey;          // 語音輸入: holding the right ⌥ records, and what was said is typed
FOUNDATION_EXPORT NSString *const PKSpeechModelKey;        // 語音模型: 0 台灣黑熊 BlackBear-ASR, 1 Qwen3-ASR (Setting::kSpeechModel)
FOUNDATION_EXPORT NSString *const PKCheckForUpdatesKey;    // the input method asks GitHub for a newer release daily, offered in its menu

// The dictionary and context models the engine uses, and where the settings window puts a
// newer release for it (core/engine/Models.h).
@protocol PKModels <NSObject>
@property(readonly, copy) NSString *version;  // models-version.txt of the models in use; empty when they have none
@property(readonly) BOOL loaded;              // bigram.bin and chars.bin are in use
@property(readonly, copy) NSURL *downloads;
- (BOOL)reload;  // switches to the newest release in downloads; NO when it cannot be loaded
// The speech models for dictation (core/engine/SpeechModel.h), each downloaded apart from them into
// its own folder (SpeechFolder in core/engine/Controller.h) as they are; nothing bundles them.
@property(readonly) BOOL advancedSupported;  // this input method was built with llama.cpp (speech model)
- (NSString *)speechVersionIn:(NSString *)folder NS_SWIFT_NAME(speechVersion(in:));
- (NSURL *)speechDownloadsIn:(NSString *)folder NS_SWIFT_NAME(speechDownloads(in:));
- (void)reloadAdvanced;  // after a download, a removal or another choice: loads the chosen speech model's newest, or drops it
@end

// The input method's bundle identifier (Resources/Info.plist). The settings app
// (Sources/SettingsApp) has its own, so the system never takes it for a second input method.
FOUNDATION_EXPORT NSString *const PKInputMethodBundleID;
// What the settings app posts to the input method, as distributed notifications.
FOUNDATION_EXPORT NSString *const PKClearChoicesNotification;  // after removing personal.txt
FOUNDATION_EXPORT NSString *const PKReloadModelsNotification;  // after downloading models, or the advanced model or removing it
FOUNDATION_EXPORT NSString *const PKSyncTabInterceptNotification;      // settings toggled TabIntercept
FOUNDATION_EXPORT NSString *const PKQueryTabPermissionNotification;    // settings app asks ProjectKey.app for permission state
FOUNDATION_EXPORT NSString *const PKRequestTabPermissionNotification;  // settings app asks ProjectKey.app to prompt macOS permissions
FOUNDATION_EXPORT NSString *const PKTabPermissionStatusNotification;   // ProjectKey.app replies with accessibility/active booleans
// The input method's defaults: the standard ones in the input method, its domain in the settings app.
FOUNDATION_EXPORT NSUserDefaults *PKDefaults(void);
// The input method's bundle: this one, or the installed one in the settings app (nil when not installed).
FOUNDATION_EXPORT NSBundle *_Nullable PKInputMethodBundle(void);
// ~/Library/Application Support/ProjectKey: personal.txt, phrases.txt and the downloaded models.
FOUNDATION_EXPORT NSURL *PKSupportDirectory(void);

// Opens the settings window, as the input menu's 設定… does (InputController.mm), or at the
// settings app's launch (SettingsApp/main.mm).
FOUNDATION_EXPORT void PKShowSettings(void);
// The input method's models (InputController.mm), for its welcome window; the settings app has none.
FOUNDATION_EXPORT id<PKModels> PKInputMethodModels(void);
// Opens the user's words (Lexicon::loadUserPhrases) in their text editor, made first when missing;
// as the input menu's 編輯自訂詞… does. Nothing without a place to keep them (outside the app bundle).
FOUNDATION_EXPORT void PKEditUserPhrases(void);
// The same for the words that are never offered (exclude-phrases.txt), as the input menu's 編輯排除詞… does.
FOUNDATION_EXPORT void PKEditExcludedPhrases(void);
// Shows the folder of the user's files (phrases.txt, exclude-phrases.txt, personal.txt) in Finder.
FOUNDATION_EXPORT void PKShowDataFolder(void);
// 恢復原廠設定: every setting back to its default, the obsolete ones gone too; the input method
// reads them at its next composition. The words, the choices and the downloaded models stay.
FOUNDATION_EXPORT void PKRestoreSettings(void);
// And with 一併刪除資料: removes phrases.txt and exclude-phrases.txt; NO when one could not be removed.
FOUNDATION_EXPORT BOOL PKRemoveUserWords(void);

// macOS Accessibility permission helpers for system-level Tab interception.
FOUNDATION_EXPORT BOOL PKIsRunningInSettingsApp(void);
FOUNDATION_EXPORT BOOL PKIsInputMethodRunning(void);
FOUNDATION_EXPORT BOOL PKAccessibilityGranted(void);
FOUNDATION_EXPORT BOOL PKTabEventTapActive(void);
FOUNDATION_EXPORT NSURL *_Nullable PKInputMethodBundleURL(void);
FOUNDATION_EXPORT void PKStartTabInterceptService(void);
FOUNDATION_EXPORT void PKRequestTabPermissions(void);
FOUNDATION_EXPORT void PKNotifyTabInterceptChanged(void);
FOUNDATION_EXPORT void PKQueryTabPermissions(void);
FOUNDATION_EXPORT void PKOpenAccessibilitySettings(void);
FOUNDATION_EXPORT void PKRevealInputMethodInFinder(void);

@interface PKSettingsWindow : NSObject
+ (void)registerDefaults;
+ (void)showWithClearChoices:(void (^)(void))clearChoices models:(id<PKModels>)models;
@end

NS_ASSUME_NONNULL_END
