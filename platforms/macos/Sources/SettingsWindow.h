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
FOUNDATION_EXPORT NSString *const PKEmojiListKey;         // 表情符號表: opens the emoji with EmojiKey (default ~); off, ~ types ～
FOUNDATION_EXPORT NSString *const PKEmojiKeyCodeKey;      // 表情符號表鍵: keyCode (default kVK_ANSI_Grave)
FOUNDATION_EXPORT NSString *const PKEmojiModifiersKey;    // 表情符號表鍵: NSEventModifierFlags (default Shift)
FOUNDATION_EXPORT NSString *const PKRememberChoicesKey;  // the user override model
FOUNDATION_EXPORT NSString *const PKEnglishModeKey;      // 英文模式: 英 can be switched to, by the two keys below
FOUNDATION_EXPORT NSString *const PKShiftToggleKey;      // a lone Shift switches 中/英
FOUNDATION_EXPORT NSString *const PKShiftSideKey;        // which Shift switches (Setting::kShiftSide)
FOUNDATION_EXPORT NSString *const PKFullWidthToggleKey;  // ⇧ Space switches full-width
FOUNDATION_EXPORT NSString *const PKModePerAppKey;       // each app keeps its language, script and width
FOUNDATION_EXPORT NSString *const PKShowModeOnFocusKey;
FOUNDATION_EXPORT NSString *const PKShowWidthFillKey;
FOUNDATION_EXPORT NSString *const PKShowModeBadgeKey;  // 顯示切換提示 (Setting::kShowModeBadge)
FOUNDATION_EXPORT NSString *const PKCapsLockToggleKey;   // Caps Lock switches 中/英 and letters stay lowercase
FOUNDATION_EXPORT NSString *const PKCangjieKey;          // 倉頡輸入: 0 off; 1 倉頡, 2 速成 (Setting::kCangjie)
FOUNDATION_EXPORT NSString *const PKJapaneseKey;         // 日文輸入: 0 off; 1 romaji, 2 Zhuyin (Setting::kJapanese)
FOUNDATION_EXPORT NSString *const PKEnglishToZhuyinKey;  // that Tab turns Zhuyin typed in 英 into a composition
FOUNDATION_EXPORT NSString *const PKZhuyinToEnglishKey;  // and English typed in 中 back into English
FOUNDATION_EXPORT NSString *const PKTabInterceptKey;     // macOS CGEventTap intercepts Tab before Electron/Chromium apps see it
FOUNDATION_EXPORT NSString *const PKCandidatePositionKey;  // candidates for the word: 0 after the cursor, 1 before it
FOUNDATION_EXPORT NSString *const PKNextDoubtfulKey;       // picking a candidate moves on to the next doubtful word
FOUNDATION_EXPORT NSString *const PKSelectionKeysKey;      // 選字鍵, ProjectKey::SelectionKeys: 0 the digits, 1 asdfghjkl, 2 asdfgzxcvb, 3 自訂
FOUNDATION_EXPORT NSString *const PKCustomSelectionKeysKey;  // 自訂選字鍵, as typed
FOUNDATION_EXPORT NSString *const PKKeypadPicksKey;        // the keypad's digits pick from the row shown while typing
FOUNDATION_EXPORT NSString *const PKWheelScrollKey;        // the wheel or a swipe over the candidate window moves a row at a time
FOUNDATION_EXPORT NSString *const PKSpaceActionKey;        // Space with a composition: 0 選字, 1 輸入空白, 2 送出整句, 3 無動作, 4 插入空白，繼續組字
FOUNDATION_EXPORT NSString *const PKReturnActionKey;       // Return with a composition: 0 原樣送出, 1 送出整句
FOUNDATION_EXPORT NSString *const PKAddWordCursorKey;      // Cursor after Shift+arrow+Enter adds a user word: 0 移到選取尾端, 1 移到句尾, 2 停在原地
FOUNDATION_EXPORT NSString *const PKGridColumnsKey;        // candidates per row: 0 to 3 for 6 to 9
FOUNDATION_EXPORT NSString *const PKInputWindowKey;        // the sentence shows only in the candidate window, the app a placeholder
FOUNDATION_EXPORT NSString *const PKInputWindowScaleKey;   // independent scale percent (80 to 200) for the separate input window
FOUNDATION_EXPORT NSString *const PKRowWidthKey;           // the row shown folded: 0 packs its candidates, 1 keeps the grid's width
FOUNDATION_EXPORT NSString *const PKTypingStatsKey;
FOUNDATION_EXPORT NSString *const PKSwitchLifeKey;
FOUNDATION_EXPORT NSString *const PKTypingCandidatesKey;
FOUNDATION_EXPORT NSString *const PKDigitPicksKey;
FOUNDATION_EXPORT NSString *const PKJucheKey;
FOUNDATION_EXPORT NSString *const PKEnglishPhraseFirstKey;
FOUNDATION_EXPORT NSString *const PKTabSwitchesModeKey;  // 轉換後切換語言 (Setting::kTabSwitchesMode)
FOUNDATION_EXPORT NSString *const PKMixedInputKey;       // 中英混打 (Setting::kMixedInput)
FOUNDATION_EXPORT NSString *const PKZhuyinKeysKey;       // 注音顯示按鍵 (Setting::kZhuyinKeys)
FOUNDATION_EXPORT NSString *const PKCjkSpacingKey;       // 中英間加空格 (Setting::kCjkSpacing)
FOUNDATION_EXPORT NSString *const PKControlPunctuationKey;
FOUNDATION_EXPORT NSString *const PKHalfWidthPunctuationKey;  // 標點寬度: 0 全形, 1 半形, 2 自訂 (Setting::kHalfWidthPunctuation)
FOUNDATION_EXPORT NSString *const PKHalfWidthMarksKey;  // 自訂標點寬度: a bit per PKWidthMarks (Setting::kHalfWidthMarks)
FOUNDATION_EXPORT NSString *const PKBackslashKeyKey;  // \ 鍵輸入反斜線 (Setting::kBackslashKey)
FOUNDATION_EXPORT NSString *const PKSymbolKeyboardKey;  // 鍵盤式符號表 (Setting::kSymbolKeyboard)
FOUNDATION_EXPORT NSString *const PKCompositionLimitKey;
FOUNDATION_EXPORT NSString *const PKShuangpinKeysKey;
FOUNDATION_EXPORT NSString *const PKBoBanKey;
FOUNDATION_EXPORT NSString *const PKVerticalKey;           // 候選字排列: 0 橫式, 1 直式, a candidate per line
FOUNDATION_EXPORT NSString *const PKKeyboardLayoutKey;    // 0 大千, 1 倚天, 2 許氏, 3 倚天 26 鍵, 4 IBM, 5 to 22 the romanizations
FOUNDATION_EXPORT NSString *const PKTraditionalChineseKey;  // 繁體中文: with 簡體中文 and 日文, at least one is on (TraditionalOn)
FOUNDATION_EXPORT NSString *const PKSimplifiedKey;         // 簡體中文: Simplified goes to the app, and 繁/簡 can be switched
FOUNDATION_EXPORT NSString *const PKSimplifiedToggleKey;   // 快捷鍵切換繁簡
FOUNDATION_EXPORT NSString *const PKSimplifiedKeyCodeKey;  // 繁簡切換鍵: keyCode (default kVK_ANSI_F)
FOUNDATION_EXPORT NSString *const PKSimplifiedModifiersKey;  // 繁簡切換鍵: NSEventModifierFlags (default Control | Shift)
FOUNDATION_EXPORT NSString *const PKSimplifiedKeyboardLayoutKey;  // 簡體中文's, as PKKeyboardLayoutKey's; -1 for the same
FOUNDATION_EXPORT NSString *const PKDictationKey;          // 語音輸入: holding DictationKey (default right ⌥) records, and what was said is typed
FOUNDATION_EXPORT NSString *const PKDictationKeyCodeKey;   // 語音輸入鍵: keyCode (default kVK_RightOption)
FOUNDATION_EXPORT NSString *const PKDictationModifiersKey; // 語音輸入鍵: NSEventModifierFlags (default 0)
FOUNDATION_EXPORT NSString *const PKMicrophoneKey;         // 麥克風: the name of the one dictation records from (Microphone::Names); none for the default
FOUNDATION_EXPORT NSString *const PKAutomaticSpeechKey;    // 依輸入模式自動選擇 (Setting::kAutomaticSpeech)
FOUNDATION_EXPORT NSString *const PKSpeechChineseKey;      // 中文、英文、日文的語音模型 by hand: 0 台灣黑熊 BlackBear-ASR, 1 Qwen3-ASR
FOUNDATION_EXPORT NSString *const PKSpeechEnglishKey;
FOUNDATION_EXPORT NSString *const PKSpeechJapaneseKey;
FOUNDATION_EXPORT NSString *const PKOcrKey;                // 螢幕取字（OCR）: Shottr-style region capture for text & QR
FOUNDATION_EXPORT NSString *const PKOcrKeyCodeKey;         // 螢幕取字快捷鍵: keyCode (default kVK_ANSI_2)
FOUNDATION_EXPORT NSString *const PKOcrModifiersKey;       // 螢幕取字快捷鍵: NSEventModifierFlags (default Option | Shift)
FOUNDATION_EXPORT NSString *const PKOcrActionKey;          // 辨識後動作 (OcrAction): 0 複製, 1 複製並輸入, 2 僅輸入
FOUNDATION_EXPORT NSString *const PKOcrKeepLineBreaksKey;  // 保留換行 (Setting::kOcrKeepLineBreaks)
FOUNDATION_EXPORT NSString *const PKOcrQrCodeKey;          // 同時辨識 QR Code (Setting::kOcrQrCode)
FOUNDATION_EXPORT NSString *const PKOcrEngineKey;          // 辨識引擎 (OcrEngineMode): 0 系統內建, 1 本機離線模型
FOUNDATION_EXPORT NSString *const PKTextSnippetsKey;       // 文字範本 (Setting::kTextSnippets)
FOUNDATION_EXPORT NSString *const PKTextSnippetsInEnglishKey;  // 英文模式也啟用 (Setting::kTextSnippetsInEnglish)
FOUNDATION_EXPORT NSString *const PKCheckForUpdatesKey;    // the update service checks for a newer release daily, offered in its menu
FOUNDATION_EXPORT NSString *const PKSelectionModelKey;     // 選字模型來源 (ThirdPartyModels::SelectionModel): 0 內建, 1 善解輸入法

FOUNDATION_EXPORT void PKCheckRelease(void (^completion)(NSString *_Nullable, NSString *_Nullable, NSNumber *_Nullable));

// Bundled selection models and optional speech downloads.
@protocol PKModels <NSObject>
@property(readonly, copy) NSString *version;  // models-version.txt of the models in use; empty when they have none
@property(readonly) BOOL loaded;              // bigram.bin and chars.bin are in use
// The speech models for dictation (core/engine/speech/SpeechModel.h), each downloaded apart from them into
// its own folder (SpeechFolder in core/engine/controller/Controller.h) as they are; nothing bundles them.
@property(readonly) BOOL advancedSupported;  // this input method was built with llama.cpp (speech model)
- (NSString *)speechVersionIn:(NSString *)folder NS_SWIFT_NAME(speechVersion(in:));
- (NSURL *)speechDownloadsIn:(NSString *)folder NS_SWIFT_NAME(speechDownloads(in:));
- (void)reloadAdvanced;  // after a download, a removal or another choice: loads the chosen speech model's newest, or drops it
@end

// The input method's bundle identifier (Resources/Info.plist). The settings app
// (Sources/SettingsApp) has its own, so the system never takes it for a second input method.
FOUNDATION_EXPORT NSString *const PKInputMethodBundleID;
FOUNDATION_EXPORT NSString *const PKSettingsAppBundleID;
// What the settings app and input method post to each other, as distributed notifications.
FOUNDATION_EXPORT NSString *const PKClearChoicesNotification;  // after removing personal.txt
FOUNDATION_EXPORT NSString *const PKStorageReadyNotification;  // the settings app can read the keychain
FOUNDATION_EXPORT NSString *const PKReloadModelsNotification;  // after a speech model download, removal or selection change
FOUNDATION_EXPORT NSString *const PKSyncTabInterceptNotification;      // settings toggled TabIntercept
FOUNDATION_EXPORT NSString *const PKQueryTabPermissionNotification;    // settings app asks ProjectKey.app for permission state
FOUNDATION_EXPORT NSString *const PKRequestTabPermissionNotification;  // settings app asks ProjectKey.app to prompt macOS permissions
FOUNDATION_EXPORT NSString *const PKTabPermissionStatusNotification;   // ProjectKey.app replies with accessibility/active booleans
FOUNDATION_EXPORT NSString *const PKQueryMicrophonesNotification;     // settings app asks ProjectKey.app which microphones it can record from
FOUNDATION_EXPORT NSString *const PKMicrophonesNotification;          // ProjectKey.app replies with their names
FOUNDATION_EXPORT NSString *const PKOpenSettingsNotification;          // ProjectKey.app asks Project Key 設定.app to show settings
FOUNDATION_EXPORT NSString *const PKOpenWelcomeNotification;           // ProjectKey.app asks Project Key 設定.app to show welcome
FOUNDATION_EXPORT NSString *const PKReloadOcrNotification;             // settings toggled OCR or changed its shortcut/model
FOUNDATION_EXPORT NSString *const PKPauseOcrHotkeyNotification;        // settings is recording a new OCR hotkey
FOUNDATION_EXPORT NSString *const PKTriggerOcrNotification;            // input menu or shortcut asks ProjectKey to start OCR capture
FOUNDATION_EXPORT NSString *const PKQueryOcrPermissionNotification;    // settings app asks ProjectKey.app for Screen Recording state
FOUNDATION_EXPORT NSString *const PKRequestOcrPermissionNotification;  // settings app asks ProjectKey.app to request Screen Recording
FOUNDATION_EXPORT NSString *const PKOcrPermissionStatusNotification;   // ProjectKey.app replies with granted/requested booleans
// Shared OCR release manifest (core/engine/ocr/OcrModel.h).
FOUNDATION_EXPORT NSString *PKOcrModelFolder(void);
FOUNDATION_EXPORT NSString *PKOcrModelPrefix(void);
FOUNDATION_EXPORT NSArray<NSString *> *PKOcrModelRequiredFiles(void);
FOUNDATION_EXPORT NSString *PKOcrModelRunnerName(void);
// Shared third-party Shanjie (BopoMola) model pack manifest & helpers (core/engine/model/ThirdPartyModels.h).
FOUNDATION_EXPORT NSString *PKShanjieModelManifest(void);
FOUNDATION_EXPORT NSString *PKInstalledShanjieModelVersion(void);
FOUNDATION_EXPORT NSString *_Nullable PKImportShanjieModelDir(NSURL *url);
// Shared preferences for both sandboxed apps. Tests use standard defaults.
FOUNDATION_EXPORT NSUserDefaults *PKDefaults(void);
// The input method's bundle: this one, or the installed one in the settings app (nil when not installed).
FOUNDATION_EXPORT NSBundle *_Nullable PKInputMethodBundle(void);
// What is wrong with 自訂選字鍵 (ProjectKey::SelectionKeysError); nil when they can pick.
FOUNDATION_EXPORT NSString *_Nullable PKSelectionKeysError(NSString *keys);
// 自訂標點寬度's marks, 標點 and 符號, each as full-width, half-width and name (ProjectKey::kWidthMarks).
FOUNDATION_EXPORT NSArray<NSArray<NSArray<NSString *> *> *> *PKWidthMarks(void);
FOUNDATION_EXPORT const NSInteger PKDefaultHalfWidthMarks;
// The settings a query means, best first, as the numbers of their lines (ProjectKey::FindSettings).
FOUNDATION_EXPORT NSArray<NSNumber *> *PKFindSettings(NSString *query, NSString *settings);
// The account home, even when the input method runs in its sandbox container.
FOUNDATION_EXPORT NSString *PKAccountHome(void);
// ~/Library/Application Support/ProjectKey: personal.txt, phrases.txt and the downloaded models.
FOUNDATION_EXPORT NSURL *PKSupportDirectory(void);
FOUNDATION_EXPORT void PKEnableStorage(void);
FOUNDATION_EXPORT bool PKStorageUnavailable(void);
FOUNDATION_EXPORT void PKRetryStorage(void);
FOUNDATION_EXPORT void PKRequestStorage(BOOL interactive, void (^completion)(BOOL));
FOUNDATION_EXPORT NSData * _Nullable PKTypingReport(NSInteger shape, NSInteger legends);
// 學習紀錄 (core/engine/model/LearningRecords.h): its JSON report, and deletions from the files in
// PKSupportDirectory; NO when a file could not be written.
FOUNDATION_EXPORT NSData * _Nullable PKLearningReport(void);
FOUNDATION_EXPORT BOOL PKForgetChoices(NSArray<NSString *> *words, NSArray<NSString *> *readings, NSArray<NSNumber *> *pinyin);
FOUNDATION_EXPORT BOOL PKForgetTyped(NSArray<NSString *> *triples);
FOUNDATION_EXPORT BOOL PKClearLearning(void);
// Single-use token in PKSupportDirectory proving 一併刪除資料 came from an app with the user's file access.
FOUNDATION_EXPORT NSString *_Nullable PKWriteClearAllToken(void);
FOUNDATION_EXPORT BOOL PKConsumeClearAllToken(id _Nullable object);
FOUNDATION_EXPORT void PKDiscardClearAllToken(void);

// Opens the settings window, as the input menu's 設定… does (InputController.mm, launching the
// settings app), or at the settings app's launch (SettingsApp/main.mm).
FOUNDATION_EXPORT void PKShowSettings(void);
// Launches or activates Project Key 設定.app from the input method process.
FOUNDATION_EXPORT void PKLaunchSettingsApp(BOOL welcome);
// Opens the user's words (Lexicon::loadUserPhrases) in their text editor, made first when missing;
// as the input menu's 編輯自訂詞… does. Nothing without a place to keep them (outside the app bundle).
FOUNDATION_EXPORT void PKEditUserPhrases(void);
// The same for the words that are never offered (exclude-phrases.txt), as the input menu's 編輯排除詞… does.
FOUNDATION_EXPORT void PKEditExcludedPhrases(void);
// English words for 中英混打 (english-phrases.txt).
FOUNDATION_EXPORT void PKEditEnglishPhrases(void);
// 日's, with kana readings (japanese-phrases.txt, japanese-exclude-phrases.txt).
FOUNDATION_EXPORT void PKEditJapanesePhrases(void);
FOUNDATION_EXPORT void PKEditJapaneseExcludedPhrases(void);
// Plain UTF-8 keyboard symbol table (symbol-keyboard.txt).
FOUNDATION_EXPORT void PKEditSymbolKeyboard(void);
FOUNDATION_EXPORT BOOL PKResetSymbolKeyboard(void);
// Text snippets (#275): encrypted storage + RFC 4180 CSV import/export (core/engine/common/TextSnippets.h).
FOUNDATION_EXPORT NSInteger PKMaxSnippetCount(void);
FOUNDATION_EXPORT NSData *_Nullable PKLoadSnippets(NSString *_Nonnull *_Nullable rawOut, NSString *_Nonnull *_Nullable errorOut);
FOUNDATION_EXPORT BOOL PKSaveSnippets(NSString *rawOriginal, NSArray<NSString *> *codes, NSArray<NSString *> *texts,
                                      NSString *_Nonnull *_Nullable savedRawOut, NSString *_Nonnull *_Nullable errorOut);
FOUNDATION_EXPORT NSString *_Nullable PKValidateSnippetCode(NSString *code);
FOUNDATION_EXPORT NSString *_Nullable PKValidateSnippetText(NSString *text);
FOUNDATION_EXPORT NSString *PKNormalizeSnippetCode(NSString *code);
FOUNDATION_EXPORT BOOL PKDetectSnippetCsvHeader(NSData *csvData);
FOUNDATION_EXPORT NSData *_Nullable PKPreviewSnippetsCsv(NSData *csvData, NSArray<NSString *> *existingCodes,
                                                         NSArray<NSString *> *existingTexts, BOOL skipHeader);
FOUNDATION_EXPORT NSData *_Nullable PKApplySnippetsCsvImport(NSData *csvData, NSArray<NSString *> *existingCodes,
                                                             NSArray<NSString *> *existingTexts, BOOL skipHeader,
                                                             NSInteger policy);
FOUNDATION_EXPORT NSData *PKFormatSnippetsCsv(NSArray<NSString *> *codes, NSArray<NSString *> *texts);
FOUNDATION_EXPORT NSData *_Nullable PKPickAndReadCsvFile(NSString *_Nonnull *_Nullable fileNameOut,
                                                         NSString *_Nonnull *_Nullable errorOut);
FOUNDATION_EXPORT BOOL PKSaveCsvFile(NSData *csvData, NSString *defaultName, NSString *_Nonnull *_Nullable errorOut);
// Shows the folder of the user's files (phrases.txt, exclude-phrases.txt, personal.txt) in Finder.
FOUNDATION_EXPORT void PKShowDataFolder(void);
// 恢復原廠設定: every setting back to its default, the obsolete ones gone too; the input method
// reads them at its next composition. The words, the choices and the downloaded models stay.
FOUNDATION_EXPORT void PKRestoreSettings(void);
// And with 一併刪除資料: removes phrases.txt and exclude-phrases.txt; NO when one could not be removed.
FOUNDATION_EXPORT BOOL PKRemoveUserWords(void);

// macOS Accessibility & Screen Recording permission helpers (always target ProjectKey.app).
FOUNDATION_EXPORT BOOL PKIsRunningInSettingsApp(void);
FOUNDATION_EXPORT BOOL PKIsInputMethodRunning(void);
FOUNDATION_EXPORT BOOL PKAccessibilityGranted(void);
FOUNDATION_EXPORT BOOL PKTabEventTapActive(void);
FOUNDATION_EXPORT BOOL PKOcrPermissionGranted(void);
FOUNDATION_EXPORT BOOL PKRequestOcrPermission(void);
FOUNDATION_EXPORT void PKQueryOcrPermission(void);
FOUNDATION_EXPORT void PKOpenScreenCaptureSettings(void);
FOUNDATION_EXPORT NSURL *_Nullable PKInputMethodBundleURL(void);
FOUNDATION_EXPORT void PKStartInputServices(void);
FOUNDATION_EXPORT void PKRequestTabPermissions(void);
FOUNDATION_EXPORT void PKNotifyTabInterceptChanged(void);
FOUNDATION_EXPORT void PKQueryTabPermissions(void);
FOUNDATION_EXPORT void PKOpenAccessibilitySettings(void);
FOUNDATION_EXPORT void PKRevealInputMethodInFinder(void);

// Plain-text editor for user phrase files; falls back to handling standard Command edit shortcuts
// when the hosting process has no main Edit menu (e.g. ProjectKey.app's IMK process).
@interface PKPlainTextView : NSTextView
@end

FOUNDATION_EXPORT NSTextView *PKCreatePlainTextEditor(NSRect frame);
FOUNDATION_EXPORT NSMenu *PKCreateSettingsMainMenu(void);
FOUNDATION_EXPORT void PKUpdateSettingsMainMenuTitles(NSMenu *mainMenu, NSString * (^localize)(NSString *));

@interface PKSettingsWindow : NSObject
+ (void)registerDefaults;
@end

NS_ASSUME_NONNULL_END
