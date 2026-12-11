// The input method's key handling, shared by both platforms: the macOS
// PKInputController and the Windows engine server each feed it key events and
// carry out what it does to the app through Client.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Composer.h"
#include "MixedWords.h"
#include "UserChoices.h"

namespace ProjectKey {

// Grid columns per candidate row: the default, and all iOS shows, up to the most Setting::kGridColumns allows.
constexpr int kGridColumns = 6, kMaxGridColumns = 9;

// What the candidate window shows; mirrors the macOS PKPanelContent. Strings
// are UTF-8; caret and ranges count UTF-16 code units, as TSF does.
struct PanelContent {
  std::vector<std::string> segments;
  std::vector<bool> doubtful;   // per segment
  int activeSegment = -1;       // -1 when not choosing
  std::string pendingReading;
  uint32_t caret = 0;           // UTF-16 units of the joined segments before the cursor
  bool showsProof = false;
  std::string spelling;         // a line over the proof row: the letters typed, ‸ at a cursor inside them (獨立輸入視窗 with pinyin); empty for none
  std::string keyHint;          // a key drawn as a keycap at the end of the proof row; empty for none
  std::string replacedText;     // struck out before the proof text, with an arrow; empty for none
  // Visible rows of the candidate grid; empty hides the candidate area.
  std::vector<std::vector<std::string>> rows;
  int columns = kGridColumns;   // grid columns per row, Setting::kGridColumns
  int selectedRow = 0;          // only this row carries the 1-9 labels; -1 while typing, none does
  int selection = 0;            // index within the selected row; while typing, the guess in row 0 (-1 for none)
  std::string pageLabel;        // "1/3", empty for a single page
  bool expanded = false;        // several rows unfold; otherwise a page label means ↓ unfolds them
  bool gridAligned = false;     // candidates sit on the grid's columns, and the window is as wide as the grid: expanded, or Setting::kRowWidth 固定
  bool excluding = false;       // the selection is drawn in Colors::kDanger: Delete again excludes it
  bool vertical = false;        // Setting::kVertical: the one row shown stands as a column, a candidate per line
};

// What dictation (Setting::kDictation) shows in the badge's place under the caret, which stays
// until the next one instead of fading (Client::showDictation).
struct DictationView {
  enum State { kHidden, kRecording, kTranscribing } state = kHidden;
  std::vector<float> bars;  // while recording, Metrics::kVoiceBars of them: each bar's height, 0 to 1
  std::string label;        // after the bars, or alone: the seconds left, 未偵測到聲音, 辨識中; empty for none
};

// What the platform does with the microphone and the speech model (Client::dictate).
enum class DictationStep {
  kRecord,      // start recording
  kTranscribe,  // stop, and transcribe what was recorded; the text goes to Controller::insertDictation
  kCancel,      // stop and drop the recording, or the transcription under way
};

// The marked text in the document.
struct Composition {
  std::string text;             // empty ends the composition
  uint32_t caret = 0;           // UTF-16 units
  uint32_t activeStart = 0, activeLength = 0;  // the segment being chosen; length 0 for none
  uint32_t replaceBefore = 0;   // UTF-16 units before the caret this composition takes the place of
};

class Client {
 public:
  virtual ~Client() = default;
  // Inserts committed text in place of the composition, ending it.
  virtual void insertText(const std::string& text) = 0;
  virtual void setComposition(const Composition& composition) = 0;
  virtual void showPanel(const PanelContent& content) = 0;
  virtual void hidePanel() = 0;
  // The 中／英 badge under the caret.
  virtual void showIndicator(const std::string& label) = 0;
  virtual void beep() = 0;
  // Up to a few dozen characters before the caret; empty when unknown.
  virtual std::string textBeforeCaret() = 0;
  // Whether textBeforeCaret() reflects the document (even when empty), rather than being unavailable.
  virtual bool knowsTextBeforeCaret() const { return true; }
  // The Tab hint in a window of its own beside the candidate window, on platforms that set
  // Environment::hintWindow; elsewhere the hint takes the panel's proof row.
  virtual void showHint(const PanelContent&) {}
  virtual void hideHint() {}
  // Dictation in the badge's place; kHidden lets it fade.
  virtual void showDictation(const DictationView&) {}
  // Carries out a step of dictation; false when kRecord cannot open the microphone.
  virtual bool dictate(DictationStep) { return false; }
};

// Settings, stored by the platform (the registry on Windows). Same names as
// the macOS NSUserDefaults keys.
enum class Setting {
  kProofPreview,        // proof row while typing: 0 always, 1 when doubtful, 2 off
  kChoosingProof,       // proof row while choosing, same values
  kProofPreviewLastOn,  // the mode ⌃⇧P turns back on; absent until first toggled
  kChoosingProofLastOn,
  kAbbreviated,         // 簡拼: a lone symbol stands for a syllable, and a key that cannot extend the open one starts the next
  kOmitTones,           // without 簡拼, a Zhuyin key in the place a whole syllable ends in starts the next, instead of replacing it
  kFuzzySounds,         // 近似音: a word of ㄓ/ㄗ, ㄔ/ㄘ, ㄕ/ㄙ, ㄣ/ㄥ or ㄢ/ㄤ swapped is offered as well
  kRememberChoices,     // the user override model
  kShiftToggle,         // a lone Shift switches 中/英
  kFullWidthToggle,     // Shift+Space switches full-width
  kCapsLockToggle,      // Caps Lock switches 中/英 and letters stay lowercase
  kEnglishToZhuyin,     // that Tab turns Zhuyin typed in 英 into a composition
  kZhuyinToEnglish,     // and English typed in 中 back into English
  kAppearance,          // candidate window: 0 dark; Windows 1 Acrylic, 2 Mica, 3 Mica Alt, 4 light, 5 自動 (as the system is);
                        // macOS and Linux 1 Liquid Glass or blur, 2 light, 3 自動
  kCandidatePosition,   // candidates for the word: 0 after the cursor (Windows), 1 before it (macOS)
  kNextDoubtful,        // picking a candidate moves on to the next doubtful word
  kKeypadPicks,         // the keypad's digits pick from the row shown while typing
  kGridColumns,         // candidates per row: 0 to 3 for 6 to 9 columns
  kRowWidth,            // 候選列寬度: 0 自動, the row shown folded packs its candidates at their own width; 1 固定, always on the grid's
  kKeyboardLayout,      // 0 大千, 1 倚天, 2 許氏, 3 倚天 26 鍵, 4 IBM; from 5 the romanizations in Romanization's
                        // order: 5 漢語拼音 to 15 德式拼音, then 16 微軟雙拼 to 23 國標雙拼
  kAssociatedPhrases,   // 聯想詞: after Enter or Tab commits, a row offers the phrases that commonly follow its last word
  kDictation,           // 語音輸入: holding the right Alt (Option) key records, and what was said is typed (SpeechModel.h)
  kSimplified,          // 簡體中文: the switch between 繁 and 簡 is offered, and what goes to the app is Simplified (SimplifiedClient) unless kTraditional
  kSimplifiedToggle,    // the platform's shortcut switches kTraditional
  kCheckForUpdates,     // the input method asks GitHub for a newer release at start and daily, and its menu offers it
  kTraditional,         // with 簡體中文 on, switched to Traditional by the shortcut or the input menu
  kSimplifiedKeyboardLayout,  // 簡體中文's keyboard layout, in kKeyboardLayout's values; -1, the default, for kKeyboardLayout's
  kThemeColor,          // 主題色, Metrics::Colors::ThemeColor: 0 青綠 to 6 石墨, 7 the system's accent, 8 kCustomThemeColor
  kCustomThemeColor,    // the user's own 主題色, 0xRRGGBB
  kEnglishMode,         // 英文模式: 英 can be switched to; off, kShiftToggle and kCapsLockToggle do nothing
  kModePerApp,          // each app keeps its own 中/英 and full-width (Controller::showMode); off, one mode for all
  kInputWindow,         // 獨立輸入視窗: the sentence shows only in the panel's proof row, and the app a placeholder (Controller::refresh)
  kBadgeColor,          // 切換提示色, Metrics::Colors::BadgeColor; 9, the default, follows kThemeColor
  kCustomBadgeColor,    // the user's own 切換提示色, 0xRRGGBB
  kVertical,            // 候選字排列 直式: a page of kGridColumns' count, one per line; ↑↓ move, ←→ turn pages, never unfolds
  kJapanese,            // 日文: 0 off; 1 romaji, 2 Zhuyin: Shift switches among 中, 英 and 日, Caps Lock between 英 and
                        // the other; in 日 they type kana (shi or ㄒㄧ: し) that japanese.txt's words take the place of
  kSpaceAction,         // 空白鍵, with a composition and no syllable pending (one pending takes it as the first tone):
                        // 0 選字 opens the candidates, 1 輸入空白 commits and types a space, 2 送出整句 commits as Tab does,
                        // 3 無動作 does nothing
  kReturnAction,        // Enter 鍵, with a composition: 0 原樣送出 sends it as shown (pinyin's letters, an untoned syllable's
                        // Zhuyin), 1 送出整句 commits as Tab does
  kSpeechModel,         // 語音模型 dictation uses, each downloaded into a folder of its own (SpeechFolder): 0 台灣黑熊
                        // BlackBear-ASR, 1 Qwen3-ASR
  kEmojiList,           // 表情符號表: ~ opens the emoji groups; off, it types ～ as any punctuation. A platform with a
                        // key of its own for them turns this off and sets KeyEvent::emojiList
  kWheelScroll,         // 滾輪捲動候選列: the wheel over the candidate window moves a row at a time (scrollCandidates);
                        // off on Windows, which does not offer it yet
};

// The folder, under the platform's user data, of the speech model Setting::kSpeechModel names; the
// settings windows download it from <folder>-YYYY-MM-DD releases.
inline const char* SpeechFolder(int model) { return model == 1 ? "speech" : "blackbear"; }

class Settings {
 public:
  virtual ~Settings() = default;
  virtual std::optional<int> stored(Setting setting) const = 0;
  virtual void set(Setting setting, int value) = 0;
  int get(Setting setting) const { return stored(setting).value_or(DefaultValue(setting)); }
  bool flag(Setting setting) const { return get(setting) != 0; }
  static int DefaultValue(Setting setting);
  static const char* Name(Setting setting);
};

// At startup: an install from before 台灣黑熊 keeps the Qwen3-ASR it downloaded, as does any whose 語音模型 is
// 台灣黑熊 without it, saved as chosen so the settings windows show it. downloaded(model): whether
// SpeechFolder(model) has a download.
inline void KeepQwen3ASR(Settings& settings, const std::function<bool(int)>& downloaded) {
  if (settings.get(Setting::kSpeechModel) == 0 && !downloaded(0) && downloaded(1)) settings.set(Setting::kSpeechModel, 1);
}

// The remembered choices, empty, with McBopomofo's capacity and 1.5-hour half-life;
// every platform starts from it and clears to it.
inline std::shared_ptr<McBopomofo::UserOverrideModel> NewUserModel() {
  return std::make_shared<McBopomofo::UserOverrideModel>(500, 5400.0);
}

// Dictation under way, shared by the sessions as the one microphone and speech model are
// (Controller::dictationKey).
struct DictationState {
  enum Phase {
    kIdle,
    kHolding,       // recording while the key is held
    kHandsFree,     // recording after a double tap, until the key is pressed again
    kTranscribing,  // until Controller::insertDictation
  } phase = kIdle;
  std::chrono::steady_clock::time_point since;   // recording started
  std::chrono::steady_clock::time_point tapped;  // a tap ended: a press soon after records hands-free
  float level = 0;          // the bars', smoothed from the microphone's
  bool heard = false;       // the microphone rose above kSilentLevel since recording started
  bool confirming = false;  // Escape once in a long hands-free recording: a second cancels it
};

enum class InputMode { kChinese, kEnglish, kJapanese };

// What every session shares: the models, settings and the 中/英 switch.
struct Environment {
  std::shared_ptr<Lexicon> lm;
  std::shared_ptr<const Bigram> bigram;
  std::shared_ptr<const CharModel> chars;
  std::shared_ptr<const SentenceModel> sentences;  // reranks whole sentences (Composer::setSentenceModel)
  unsigned models = 0;  // counts UseNewestModels loads; controllers make a new composer when it changes
  std::shared_ptr<McBopomofo::UserOverrideModel> userModel;  // replaced by value to clear it
  // What the user typed, learned while choices are remembered (Setting::kRememberChoices) and
  // saved to personalPath after a commit, at most every kPersonalSaveSeconds and when a controller
  // deactivates; with an empty path it lives in memory only.
  std::shared_ptr<PersonalModel> personal;
  std::string personalPath;
  bool personalDirty = false;  // learned since the last save
  std::chrono::steady_clock::time_point personalSaved;
  // Persistent user correction memory (choices.txt, mode 0600, 14-day half-life).
  std::shared_ptr<UserChoices> userChoices;
  std::string userChoicesPath;
  bool userChoicesDirty = false;
  // Taiwan mixed English+Chinese words and official brand/technical casing.
  std::shared_ptr<MixedWords> mixedWords;
  // The user's own words (Lexicon::loadUserPhrases), edited by the user in any text editor and
  // read again by the next composition after the file changes; empty for none. The words the
  // user never wants offered are in exclude-phrases.txt beside it.
  std::string userPhrasesPath;
  // When the loaded files, phrases.txt and exclude-phrases.txt, were written and how long they were: a
  // write within one tick of a coarse clock (Windows') changes the length, if not the time.
  std::optional<std::pair<std::filesystem::file_time_type, std::uintmax_t>> userPhrasesStamp, excludedPhrasesStamp;
  uint64_t userPhrasesVersion = 0;  // changes with each load
  Romanization userPhrasesRomanization = Romanization::kNone;  // the layout's they were read in (Lexicon::loadUserPhrases)
  Settings* settings = nullptr;
  // Whether text (letters and spaces) is correctly spelled English.
  std::function<bool(const std::string&)> isEnglish;
  // Grid columns a candidate takes, 1 to kMaxGridColumns.
  std::function<int(const std::string&)> columnsSpannedBy;
  DictationState dictation;
  bool englishMode = false;  // one switch for all sessions, like a keyboard's own layout toggle
  // 日 (Setting::kJapanese): the lexicon is japanesePath's (japanese.txt beside the bundled models) and the
  // word pairs japanese-bigram.bin's beside it, read the first time the mode is switched to, so they cost
  // nothing until then.
  bool japaneseMode = false;
  // A lone Shift goes back to the mode typed in before this one, and Caps Lock from 英 to the other one last typed
  // in; Shift taps with no key or focus between go on through the others (shiftWalk: where the taps started, then
  // their first stop), like a system's recent input sources.
  InputMode typedIn = InputMode::kChinese, typedBefore = InputMode::kChinese;
  std::optional<std::pair<InputMode, InputMode>> shiftWalk;
  std::shared_ptr<Lexicon> japanese;
  std::shared_ptr<const Bigram> japaneseBigram;  // null without the file: words are then ranked alone
  std::string japanesePath;
  bool fullWidth = false;    // Shift+Space: letters, digits, symbols and spaces typed outside a composition are full-width
  // With Setting::kModePerApp: the app englishMode and fullWidth are now for, and what each other app left them at.
  std::string modeApp;
  std::unordered_map<std::string, std::pair<bool, bool>> appModes;
  // Traditional characters to Simplified ones, for Setting::kSimplified; null when the table is missing.
  std::shared_ptr<const std::unordered_map<char32_t, char32_t>> simplified;
  std::string tabKeycap = "Tab";  // the key the conversion previews end with
  std::string backspaceKeycap = "Backspace";  // the key that takes back the exclusion, named in the notice
  std::string deleteKeycap = "Delete";  // the key that excludes the selected candidate, as the proof row shows it
  std::string shiftTabKeycap = "Shift+Tab";  // the proof row's, while Tab offers English
  // macOS lets the app type a key the input method returns; TSF does not
  // deliver a key once its test phase handed it on, so there the input method types it.
  bool appTypesUnhandledKeys = false;
  // While a syllable is open, the Tab hint goes to Client::showHint and the panel keeps
  // the guess in its proof row.
  bool hintWindow = false;
  // The candidates stay open while typing (iOS): the syllable still open shows as its Zhuyin even
  // while choosing, and choosing starts at the first candidate.
  bool candidatesAlwaysOpen = false;
};

// Whether what goes to the app is in Simplified Chinese: 簡體中文 on and not switched to Traditional.
inline bool WritesSimplified(const Settings& settings) {
  return settings.flag(Setting::kSimplified) && !settings.flag(Setting::kTraditional);
}

// Whether a 中/英 switch, kShiftToggle or kCapsLockToggle, is on: itself on, with 英文模式.
inline bool SwitchesMode(const Settings& settings, Setting toggle) {
  return settings.flag(Setting::kEnglishMode) && settings.flag(toggle);
}

// Whether 英文模式 is currently active: enabled in settings and switched to 英.
inline bool EnglishModeActive(const Environment& env) {
  return env.englishMode && env.settings && env.settings->flag(Setting::kEnglishMode);
}

// Whether 日 is what is typed: switched to, with its lexicon read, and not turned off since.
inline bool JapaneseModeActive(const Environment& env) {
  return env.japaneseMode && env.japanese && !EnglishModeActive(env) && env.settings && env.settings->flag(Setting::kJapanese);
}

inline InputMode CurrentMode(const Environment& env) {
  return EnglishModeActive(env) ? InputMode::kEnglish : JapaneseModeActive(env) ? InputMode::kJapanese : InputMode::kChinese;
}

// The keyboard layout typed with: 簡體中文's own while Simplified is written, kKeyboardLayout otherwise.
inline int KeyboardLayoutInUse(const Settings& settings) {
  int simplified = settings.get(Setting::kSimplifiedKeyboardLayout);
  return WritesSimplified(settings) && simplified >= 0 ? simplified : settings.get(Setting::kKeyboardLayout);
}

// The romanization Setting::kKeyboardLayout names from 5 on; none for the Zhuyin layouts.
inline Romanization RomanizationOf(int keyboardLayout) {
  return keyboardLayout >= 5 && keyboardLayout <= 4 + kRomanizations ? static_cast<Romanization>(keyboardLayout - 4) : Romanization::kNone;
}

// The badge's text: the language, the width and, with 簡體中文 on, the script: ㄅ半, Ａ全簡, ㄅ半繁, or
// 拼半 with a romanization. Ａ is full-width so both letters are as wide.
inline std::string ModeLabel(const Environment& env) {
  const char* chinese = RomanizationOf(KeyboardLayoutInUse(*env.settings)) == Romanization::kNone ? "ㄅ" : "拼";
  bool japanese = JapaneseModeActive(env);
  std::string label = std::string(EnglishModeActive(env) ? "Ａ" : japanese ? "あ" : chinese) + (env.fullWidth ? "全" : "半");
  if (env.settings->flag(Setting::kSimplified) && !japanese) label += WritesSimplified(*env.settings) ? "簡" : "繁";
  return label;
}

// What the badge draws for a ModeLabel: 繁, 簡 or A over a fill of its left half (半形) or all of it (全形).
struct ModeGlyph {
  std::string glyph;
  bool fullWidth = false;
};

// None for anything ModeLabel does not give, such as dictation and status messages.
inline std::optional<ModeGlyph> ModeGlyphOf(const std::string& label) {
  // Every character ModeLabel uses is 3 bytes in UTF-8.
  if (label.size() != 6 && label.size() != 9) return std::nullopt;
  std::string mode = label.substr(0, 3), width = label.substr(3, 3), script = label.substr(6);
  if (mode == "あ" && script.empty()) return ModeGlyph{"あ", width == "全"};
  if (mode != "Ａ" && mode != "ㄅ" && mode != "拼") return std::nullopt;
  if (width != "半" && width != "全") return std::nullopt;
  if (!script.empty() && script != "簡" && script != "繁") return std::nullopt;
  return ModeGlyph{mode == "Ａ" ? "A" : script == "簡" ? "簡" : "繁", width == "全"};
}

// Forgets what the user chose and typed, in memory and in the saved file.
void ClearChoices(Environment& env);
// exclude-phrases.txt, beside Environment::userPhrasesPath.
std::string ExcludedPhrasesPath(const Environment& env);
// Loads Environment::userPhrasesPath into the lexicon when it was written since the last load,
// or was removed.
void ReloadUserPhrases(Environment& env);

// The user's own words (phrases.txt), newest first, that the speech model is asked to spell as they do.
std::vector<std::string> DictationWords(const Environment& env);
// A transcription without the fillers said between clauses (嗯、呃、欸), and without spaces at its end;
// one that is nothing but a filler stays as it is.
std::string CleanDictation(const std::string& text);

// The longest recording: dictation stops and transcribes at it.
constexpr std::chrono::seconds kDictationLimit{60};
// The microphone's RMS level (Microphone::level) below which nothing is being said.
constexpr float kSilentLevel = 0.006f;  // about -44 dBFS
// A recording without its silence at either end (kSilentLevel, in 20 ms frames), keeping a little
// around what was said; empty when it is silent throughout.
std::vector<float> TrimSilence(const std::vector<float>& samples, int sampleRate);

// OpenCC's table of Traditional characters to Simplified ones (core/data/TSCharacters.txt), each to
// its first: one-to-one, and only where the UTF-16 length stays, so a composition's caret and
// ranges hold as they are. Null when the file cannot be read.
std::shared_ptr<const std::unordered_map<char32_t, char32_t>> LoadSimplified(const std::string& path);
std::string ToSimplified(const std::unordered_map<char32_t, char32_t>& table, const std::string& text);

// What the controller does to the app, its text in Simplified Chinese while Setting::kSimplified is
// on. The controller itself keeps to Traditional Chinese, which the dictionary and models are in.
class SimplifiedClient final : public Client {
 public:
  SimplifiedClient(const Environment& env, Client& app) : env_(env), app_(app) {}
  void insertText(const std::string& text) override { app_.insertText(convert(text)); }
  void setComposition(const Composition& composition) override;
  void showPanel(const PanelContent& content) override { app_.showPanel(convert(content)); }
  void hidePanel() override { app_.hidePanel(); }
  void showIndicator(const std::string& label) override { app_.showIndicator(label); }
  void beep() override { app_.beep(); }
  std::string textBeforeCaret() override { return app_.textBeforeCaret(); }
  bool knowsTextBeforeCaret() const override { return app_.knowsTextBeforeCaret(); }
  void showHint(const PanelContent& content) override { app_.showHint(convert(content)); }
  void hideHint() override { app_.hideHint(); }
  void showDictation(const DictationView& view) override { app_.showDictation(view); }
  bool dictate(DictationStep step) override { return app_.dictate(step); }

 private:
  bool on() const;
  std::string convert(const std::string& text) const;
  PanelContent convert(const PanelContent& content) const;
  const Environment& env_;
  Client& app_;
};

// Loads data.txt, bigram.bin and chars.bin from ModelsDirectory(bundled, downloaded) (Models.h)
// into env, at start and after the settings window downloads a release; controllers switch on
// their next composition. Then removes the downloaded releases it did not choose, except one still
// downloading. False, leaving env as it was, when that folder's data.txt cannot be loaded.
bool UseNewestModels(Environment& env, const std::string& bundled, const std::string& downloaded);

enum class Key {
  kCharacter,  // anything else; see KeyEvent::characters
  kSpace, kReturn, kTab, kBackspace, kEscape, kLeft, kRight, kUp, kDown,
  kHome, kEnd, kPageUp, kPageDown, kForwardDelete,
};

struct KeyEvent {
  Key key = Key::kCharacter;
  // What the key types in the system's layout, with Shift and Caps Lock applied: what its key cap says,
  // as the app would type it; empty for none.
  std::string characters;
  bool shift = false, control = false, alt = false, win = false, capsLock = false;
  bool isP = false;  // the P key, for ⌃⇧P whatever it types
  bool numpad = false;  // a key on the numeric keypad
  char digitKey = 0;    // '1' to '9' for the digit row's keys, whatever the layout types with them
  bool dead = false;    // the system's layout types nothing with it alone, but with the key after it (^ then e: ê)
  bool emojiList = false;  // the platform's own key for the emoji groups, which opens them where ~ would (Setting::kEmojiList)
};

class Controller {
 public:
  // Without personal, it neither ranks by nor learns from Environment::personal (for an app
  // that could read what the user typed elsewhere back from the candidates).
  Controller(Environment& environment, Client& client, bool personal = true);

  // A key press; true when the input method takes it, false when the app should.
  bool handleKey(const KeyEvent& event);
  // Pure in-memory check of whether a plain or shifted Tab may be consumed right now
  // (used by macOS's CGEventTap to avoid IPC on unrelated Tabs).
  bool willHandleTab(bool shift) const;
  // Shift pressed or released: a press and release with no key in between switches 中/英.
  void handleShift(bool down);
  // Caps Lock pressed: each press switches 中/英.
  void handleCapsLock();
  // Another modifier (Control, Alt, Windows) pressed; it ends a lone Shift.
  void handleOtherModifier();
  // The dictation key (right Alt, or right Option on macOS) pressed or released, which the platform
  // takes while Setting::kDictation is on and its model is loaded; Client::dictate carries out
  // each step. Held for kDictationHold or longer, it records until released; a shorter tap
  // records nothing, and a second press within kDictationDoubleTap of it records hands-free until
  // the key is pressed again (within kDictationUndo of the start, that cancels). Another key or a
  // reset while the key is held drops the recording; hands-free goes on through them. Escape, once
  // nothing is being composed, cancels a recording or a transcription, twice for a hands-free
  // recording past kDictationConfirm.
  void dictationKey(bool down, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
  // The dictation key while Setting::kDictation is on but its model is not loaded: still loading
  // (loading), or never downloaded.
  void dictationUnavailable(bool loading);
  // While recording, about 30 times a second: the microphone's RMS level (Microphone::level) for
  // the bars. Stops and transcribes at kDictationLimit.
  void dictationTick(float level, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
  // What was said, cleaned of fillers: typed now, or once the composition being typed is committed.
  // Empty text shows that nothing was recognized.
  void insertDictation(const std::string& text);
  static constexpr std::chrono::milliseconds kDictationHold{250}, kDictationDoubleTap{400}, kDictationUndo{500},
      kDictationSilent{1500};
  static constexpr std::chrono::seconds kDictationConfirm{30}, kDictationCountdown{10};
  // The 中/英 button in the taskbar: commits and switches modes.
  void toggleMode();
  // Shift+Space, or the input menu: switches full-width.
  void toggleFullWidth();
  // The platform's shortcut, or the input menu: switches between 繁 and 簡 (Setting::kTraditional), the
  // composition too, or commits it first when the keyboard layout changes with the script; nothing while
  // 簡體中文 is off.
  void toggleSimplified();
  // Focus left the document: commit what is composed.
  void deactivate();
  // Dynamically enables or pauses personal learning/ranking (e.g. Secure Input or password manager).
  void setPersonalEnabled(bool enabled);
  bool personalEnabled() const { return personal_; }
  // App-aware decoding profile (chat apps vs formal writing).
  void setProfile(Composer::Profile profile);
  Composer::Profile profile() const { return profile_; }
  // The app this controller's fields are in (bundle ID, program name), for Setting::kModePerApp.
  void setApp(std::string app) { app_ = std::move(app); }
  // A field took focus: the badge shows the current mode without switching it; with Setting::kModePerApp,
  // that is the mode this app left, or 中 and half-width in an app not typed in before.
  void showMode();
  // The app ended the composition itself: forget it without committing.
  void reset();
  // Deferred reranking (Composer::setDeferredRerank), for a front end that can change the composition
  // after a key: once it has shown a key's result and refinePending() holds, it calls refine(), which
  // shows the composition again if the sentence model changed it. The next key refines first by itself.
  void setDeferredRerank(bool deferred);
  bool refinePending() const { return composer_->refinePending(); }
  void refine();

  bool isComposing() const { return !composer_->isEmpty(); }
  // A syllable is still being typed: Space gives it tone 1.
  bool isTypingSyllable() const { return composer_->hasPendingReading(); }
  // The syllable being typed, its Zhuyin without a tone; empty when none is.
  std::string typingReading() const { return composer_->pendingReading() + composer_->shownReading(); }
  bool englishMode() const { return EnglishModeActive(env_); }
  // The candidate window's last content, if shown; for tests.
  const std::optional<PanelContent>& panel() const { return panel_; }
  // While choosing, every candidate, and picking one by its index there: for a
  // touch screen grid that shows them all, past the rows the panel holds.
  const std::vector<std::string>& candidates() const { return candidates_; }
  void choose(int index);
  // A touch screen's pick: the candidate at that index, then the whole composition committed, with
  // the phrases that follow its last word offered as after Enter (Setting::kAssociatedPhrases).
  void chooseAndCommit(int index);
  // A click on the candidate window: the candidate at PanelContent::rows[row][index], picked
  // as the keypad's digits pick from the row shown while typing, or the chevron.
  void clickCandidate(int row, int index);
  void toggleGrid();
  // The wheel over the candidate window: that many rows on, or back when negative, stopping at the ends.
  // Whether the selection moved.
  bool scrollCandidates(int rows);

  static constexpr int kExpandedRows = 5;  // rows the expanded grid shows at once

 private:
  enum ProofMode { kProofAlways = 0, kProofWhenDoubtful = 1, kProofOff = 2 };

  void makeComposer();
  Setting proofKey() const;
  ProofMode proofMode() const;
  void toggleProof();
  bool proofVisible() const;

  void forgetEnglishRun();
  void clearTransientState();
  void trackEnglish(const KeyEvent& event);
  // What Tab makes of the end of the English run (englishRunOffer): its keys and the spaces after them,
  // as a composition in `mode` that shows `text`.
  struct RunOffer {
    InputMode mode;
    std::string keys;
    size_t spaces;
    std::string text;
  };
  std::optional<RunOffer> englishRunOffer();
  void showEnglishHint();
  void trackZhuyin(const KeyEvent& event);
  std::optional<std::string> englishTyped();
  std::optional<std::string> englishOf(const std::string& typed) const;
  std::optional<std::pair<InputMode, std::string>> compositionOffer();
  bool convertComposition();
  // 日 typed in romaji, with a Zhuyin layout: romaji typed in 英 or 中 is offered as 日.
  bool offersJapanese() const;
  // 日 typed in romaji, with a Zhuyin layout: Zhuyin syllables typed in it are offered as 中.
  bool keepsTones() const { return japanese_ == 1 && RomanizationOf(keyboardLayout_) == Romanization::kNone; }
  // The kana romaji keys spell with nothing left open, or none.
  std::optional<std::string> romajiKana(const std::string& keys);
  // Whether the kana are words of 日's lexicon (read if it was not yet), each a reading of two kana or more,
  // or one kana right after one (は, を).
  bool japaneseWords(const std::string& kana);
  // The kana as 日's lexicon writes them.
  std::string japaneseText(const std::string& kana);
  // A composer of 中 on the layout, for what Tab would make of 日's keys while composer_ is 日's.
  Composer& mandarin();
  // 中's composer, made with the settings makeComposer last read.
  std::unique_ptr<Composer> makeMandarin() const;
  std::unique_ptr<Composer> mandarin_;
  // The composer spells syllables in a romanization: Space commits, Return sends the letters.
  bool romanized() const { return !japanese_ && RomanizationOf(keyboardLayout_) != Romanization::kNone; }
  // 日: what a key adds to the spelling of a kana: a romaji letter (- for ー, ' after n), or the Zhuyin
  // symbol the layout has on the key; empty for a key that is neither.
  std::string kanaUnit(const KeyEvent& event, char key) const;
  // The letters or symbols still open stand in the composition as themselves, and turn into kana once
  // they spell one that no longer spelling begins with (chu waits for chuu); a doubled consonant is っ,
  // and n before another consonant ん.
  void typeKana(const std::string& unit);
  // Runs `unit` on into the open spelling: the kana it completes go to `kana`, what stays open in `open`.
  // False for a unit that spells no kana, which is left out.
  bool spellKana(std::vector<std::string>& open, std::string& kana, const std::string& unit) const;
  // The open spelling as the kana it spells so far (n: ん), or left as it is.
  void endRomaji();
  std::string kanaOf(const std::string& spelling) const;
  // The first `units` of romaji_ become `kana`, a reading each.
  void putKana(size_t units, const std::string& kana);
  // kana_ for Setting::kJapanese's `japanese`: McBopomofo's romaji table, or the Zhuyin that writes each
  // spelling's sounds.
  void loadKana(int japanese);
  // Reads 日's lexicon the first time, and with `pairs` its word pairs; false without the lexicon.
  bool loadJapanese(bool pairs);
  // Switches to `mode`; 日 reads its lexicon the first time, and is 中 without it.
  void setMode(InputMode mode);
  std::vector<std::string> romaji_;
  std::map<std::string, std::string> kana_;  // a spelling, and the hiragana it types
  int kanaTable_ = 0;  // the kJapanese value kana_ is for
  int japanese_ = 0;  // Setting::kJapanese's value while composer_ is 日's (Environment::japanese alone); 0 otherwise
  bool convertEnglishRun();
  void switchMode(bool english);
  // A key, a modifier or a reset while the dictation key is held: what it recorded is dropped.
  void breakDictation();
  void startDictation(DictationState::Phase phase, std::chrono::steady_clock::time_point now);
  void transcribeDictation();
  void cancelDictation();
  // Escape while dictating: true when it was dictation's.
  bool escapeDictation(std::chrono::steady_clock::time_point now);
  void showDictation(std::chrono::steady_clock::time_point now);
  // Types what was said while a composition was being typed, once it is no longer.
  void flushDictation();
  std::string dictated_;
  bool handleKeyEvent(const KeyEvent& event);
  // The selected candidate is never offered again: it goes in exclude-phrases.txt.
  void excludeSelected();
  // Forgets persistent learned records for the selected candidate (Option+Backspace).
  void forgetSelectedLearned();
  // ` puts the list of symbols in the composition and chooses from it; a capital letter or a
  // symbol key then swaps it for that key's list (Ａ ａ Ⓐ for A), Escape and Backspace take it out again.
  // ~ opens the emoji groups the same way, and picking a group swaps them for its emoji.
  bool openSymbolList(const std::string& reading);
  // Takes an open symbol or emoji list, never picked from, back out of the composition.
  void dropSymbolList();
  std::string symbolReading_;  // while choosing from such a list, its reading
  std::string emojiGroups_;    // the groups' reading a group's emoji go back to: with ～ for ~, alone for a key of its own
  bool excludeConfirm_ = false;  // Delete was pressed once on the selected candidate
  std::string notice_;           // shown in the proof row until the next key, after a word was excluded
  std::string undoLine_;         // the line that Backspace takes out again, while notice_ is shown,
  std::string undoPath_;         // of this file: exclude-phrases.txt or phrases.txt
  void undoLastLine(const std::string& path, const std::string& line);
  // The selected candidate becomes one of the user's own words (phrases.txt), which win over the dictionary's.
  void promoteSelected();
  // Shift+Left and Shift+Right select syllables of the composition, and Enter then adds them as a word
  // of the user's own (phrases.txt) instead of committing.
  std::optional<size_t> selectAnchor_;
  bool addSelectedWord();
  // Types the full-width form of a printable ASCII character, when full-width is on.
  bool typeFullWidth(char c);
  // Forces 中 when 英文模式 is turned off in settings so neither typing nor the mode UI shows Ａ.
  void syncEnglishMode();

  bool handleComposing(const KeyEvent& event);
  bool handleChoosing(const KeyEvent& event);
  int rowOf(int index) const;
  int rowEnd(int row) const;
  int indexInRow(int row, int column) const;
  size_t defaultSegment() const;
  // The segment holding the syllable still open without a tone, while its word shows.
  std::optional<size_t> openSegment() const;
  std::optional<size_t> segmentBeforeCursor() const;
  // Grid columns per row, as Setting::kGridColumns says.
  int columns() const;
  // Grid columns a candidate takes in a grid of `limit` columns.
  int span(const std::string& candidate, int limit) const;
  // How many of words, from the first, fit one grid row.
  size_t firstRowSize(const std::vector<std::string>& words) const;
  std::optional<size_t> doubtfulAfter(size_t start, bool backwards) const;
  // The segment's candidates as the grid lists them, with its Zhuyin at *readingIndex (-1 for none).
  std::vector<std::string> choicesFor(const Segment& segment, int* readingIndex) const;
  // Choosing the word before the cursor (Setting::kCandidatePosition 1), whose shorter
  // candidates are the ones that end at the cursor.
  bool choosesFromEnd() const;
  // The segment being chosen: from activeStart_, up to activeEnd_.
  std::optional<Segment> activeSegment() const;
  // words packed into grid rows: where each row starts, and the column each word starts at.
  void pack(const std::vector<std::string>& words, std::vector<int>* rowStarts, std::vector<int>* columns) const;
  void startChoosingAt(size_t start, bool render = true);
  // moveOn: then to the next doubtful segment, as Setting::kNextDoubtful says.
  void pick(int index, bool moveOn = true);
  void pickFromTypingRow(int index);  // typing goes on

  void commit();
  // Commits `text`, the composition as Enter or Tab sends it, then offers the phrases that commonly
  // follow its last word in a row of their own (Setting::kAssociatedPhrases).
  void commitWithAssociated(const std::string& text);
  // While that row shows: Shift with a digit, or a keypad digit as Setting::kKeypadPicks says, commits that
  // phrase, and Escape closes the row; true for those. Any other key closes the row and goes on (false).
  bool handleAssociated(const KeyEvent& event);
  void pickAssociated(int index);
  std::vector<std::string> associated_;  // the row's phrases, while it shows
  // Text the composition put in the document, for what the user typed (Environment::personal).
  void learn(const std::string& committed);
  void rememberCommitted(const std::string& text);
  void refresh();
  // A romanization's composition: the syllables as their letters, spaced apart, but the words
  // picked from the candidates and punctuation as they are; the proof row has the sentence.
  void spell(Composition& composition) const;
  void showPanel(PanelContent content);
  void hidePanel();

  Environment& env_;
  bool personal_;
  Composer::Profile profile_ = Composer::Profile::kDefault;
  bool deferRerank_ = false;
  std::string app_;
  SimplifiedClient output_;
  Client& client_;  // output_
  std::unique_ptr<Composer> composer_;
  bool choosing_ = false;
  size_t activeStart_ = 0;  // start reading of the segment being chosen
  size_t activeEnd_ = SIZE_MAX;  // where it ends, when only its part before the cursor is chosen
  std::vector<std::string> candidates_;
  int readingIndex_ = -1;  // where the syllables' Zhuyin sits in candidates_; -1 for none
  int selection_ = 0;
  // Candidates packed into grid rows of columns() columns: where each row
  // starts, and the column each candidate starts at.
  std::vector<int> rowStarts_;
  std::vector<int> columns_;
  bool expanded_ = false;  // several rows shown; collapsed shows only the selection's row
  int firstRow_ = 0;       // first grid row on screen
  bool shiftAlone_ = false;
  bool cursorMoved_ = false;  // arrows moved the cursor since the last typed key
  bool typed_ = false;        // this key typed or deleted at the cursor
  std::optional<size_t> rowSegment_;  // the segment whose words the row shown while typing offers
  // First-row order frozen for the current segment while picking from it, so picking
  // candidate 2 slides the selection box to 2 instead of swapping 1 and 2.
  struct PinnedRow {
    size_t start = 0;
    size_t length = 0;
    int columns = 0;
    std::string reading;
    std::vector<std::string> words;
    std::string page;
  };
  std::optional<PinnedRow> pinnedRow_;
  std::string shown_;  // the composition as last shown, pending reading included
  bool composerPersonal_ = true;  // personal_ when composer_ was made
  bool abbreviated_ = false, omitTones_ = false, fuzzy_ = false, rememberChoices_ = false, openWord_ = false;  // the settings composer_ was made with
  int keyboardLayout_ = 0;
  unsigned models_ = 0;                                // and Environment::models
  uint64_t userPhrasesVersion_ = 0;                    // and Environment::userPhrasesVersion
  // What English mode let through since the last other key, so Tab
  // can turn Zhuyin typed in the wrong mode back into a composition.
  std::string englishRun_;
  bool englishHintReplaceable_ = false;
  bool englishHintJapanese_ = false;  // the hint is of 日, not 中
  // The keys behind the composition while it is only typed syllables, so
  // Tab can turn English typed in the wrong mode back into English, and a romanization's Return send them.
  std::string zhuyinKeys_;
  bool zhuyinEdited_ = false;  // another key changed the composition apart from zhuyinKeys_
  char capital_ = 0;  // a capital the app typed right before zhuyinKeys_ (Shift+P, then "roject")
  uint32_t replacing_ = 0;     // UTF-16 units before the caret the next composition replaces
  // Text recently committed by this session, used as context when the app does not expose textBeforeCaret().
  std::string recentText_;
  std::optional<PanelContent> panel_;
};

// UTF-16 length of UTF-8 text.
uint32_t Utf16Length(const std::string& utf8);
// Bytes of UTF-8 text that hold its first `units` UTF-16 code units, for
// platforms that count in bytes (Fcitx5, Pango); all of it when it is shorter.
size_t Utf8Bytes(const std::string& utf8, uint32_t units);

}  // namespace ProjectKey
