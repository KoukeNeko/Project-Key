// The iOS keyboard: Gboard's Zhuyin layout (Dachen keys in rows of ten, with
// the tone keys on the number row), or the letters for a romanization, drawn
// in the system keyboard's colors over its own background, driving the shared
// Controller. A key sends the key it stands on, as a hardware keyboard would.
#import <UIKit/UIKit.h>
#import <os/log.h>
#import <os/proc.h>
#import <os/signpost.h>

#import "GIFPanel.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/FileReads.h"
#include "controller/Controller.h"
#include "controller/InPlaceReview.h"
#include "engines/GlideDecoder.h"
#include "model/EnglishWords.h"
#include "KeyOdds.h"

using ProjectKey::Key;

@class PKKeyButton;

@interface PKKeyboardViewController : UIInputViewController <UIScrollViewDelegate, UICollectionViewDataSource, UICollectionViewDelegateFlowLayout>
- (void)reloadCandidates;
- (void)updateKeyOdds;
- (void)drainPendingCommits;
- (void)enqueuePreviewCommit:(PKKeyButton *)key atPoint:(CGPoint)point;
- (void)handleLongPressForKey:(PKKeyButton *)key;
- (void)commitGlidePoints:(const std::vector<ProjectKey::GlidePoint> &)points;
@end

namespace {

NSString *String(const std::string &s) {
  return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding] ?: @"";
}

std::string Std(NSString *s) {
  return s.UTF8String ?: "";
}

void TruncateUtf8Tail(std::string &s, size_t maxBytes = 96) {
  if (s.size() <= maxBytes) return;
  size_t cut = s.size() - maxBytes;
  while (cut < s.size() && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut++;
  s.erase(0, cut);
}

os_log_t KeyboardLog() {
  static os_log_t log = os_log_create("org.projectkey.ios.keyboard", OS_LOG_CATEGORY_POINTS_OF_INTEREST);
  return log;
}

size_t AvailableMemoryBytes() {
  return os_proc_available_memory();  // 0 on environments that do not report it (treat as sufficient)
}

constexpr int64_t kReleasePagesAfterIdle = 15 * NSEC_PER_SEC;
static dispatch_source_t gIdlePages, gMemoryPressure;

static void ReleasePagesWhenIdle() {
  if (gIdlePages) {
    dispatch_source_set_timer(gIdlePages, dispatch_time(DISPATCH_TIME_NOW, kReleasePagesAfterIdle),
                              DISPATCH_TIME_FOREVER, 2 * NSEC_PER_SEC);
  }
}

// The settings the app writes (App/ProjectKeyApp.swift), in the app group named in Info.plist.
// Without full access the keyboard cannot read the group, and the defaults serve.
NSUserDefaults *SharedDefaults() {
  static NSUserDefaults *defaults = [[NSUserDefaults alloc]
      initWithSuiteName:[NSBundle bundleForClass:PKKeyboardViewController.class].infoDictionary[@"PKAppGroup"]];
  return defaults;
}

// The app asks to clear the choices by raising this count; the keyboard clears them when it next shows.
NSString *const kClearChoicesRequestKey = @"ClearChoicesRequest";
NSString *const kClearedChoicesKey = @"ClearedChoices";  // the last request done, in the keyboard's own defaults
NSString *const kIOS18StyleKey = @"IOS18Style";
NSString *const kHapticsKey = @"Haptics";  // 0 off, 1 light, 2 medium, 3 heavy; light when unset
NSString *const kCharacterPreviewKey = @"CharacterPreview";  // on when unset
NSString *const kGlideTypingKey = @"GlideTyping";          // on when unset
// The 顏文字 page's 自訂 section: one item a line. App/ProjectKeyApp.swift has the same default.
NSString *const kCustomSymbolsKey = @"CustomSymbols",
             *const kDefaultCustomSymbols = @"(´・ω・`)\n(╯°□°)╯︵ ┻━┻\n¯\\_(ツ)_/¯\n(｡•̀ᴗ-)✧\nಠ_ಠ";
// 最近 of the emoji and the 顏文字 pages, in the keyboard's own defaults, newest first.
NSString *const kRecentSymbolsKey = @"RecentSymbols", *const kRecentKaomojiKey = @"RecentKaomoji";
constexpr NSUInteger kRecentCount = 32;

// What covers the keyboard, opened from the bar's tools when nothing is typed.
enum class PanelPage : NSInteger { kNone, kEmoji, kGIF, kKaomoji, kSettings };

NSArray<NSString *> *Lines(NSString *key, NSString *fallback) {
  NSString *text = [SharedDefaults() stringForKey:key] ?: fallback;
  return text.length ? [text componentsSeparatedByString:@"\n"] : @[];
}

class DefaultsSettings : public ProjectKey::Settings {
 public:
  std::optional<int> stored(ProjectKey::Setting setting) const override {
    // Candidates are for the word just typed, as on the system keyboard.
    if (setting == ProjectKey::Setting::kCandidatePosition) return 1;
    NSString *name = @(Name(setting));
    if (![SharedDefaults() objectForKey:name]) {
      if (setting == ProjectKey::Setting::kAbbreviated) return 1;  // on a phone's small keys, fewer of them: 簡拼
      return std::nullopt;
    }
    return static_cast<int>([SharedDefaults() integerForKey:name]);
  }
  void set(ProjectKey::Setting setting, int value) override {
    [SharedDefaults() setInteger:value forKey:@(Name(setting))];
  }
};

KeyOdds &SharedKeyOddsWithEnv(ProjectKey::Environment *initEnv);
ProjectKey::GlideDecoder &SharedGlideDecoderWithEnv(ProjectKey::Environment *initEnv,
                                                    std::shared_ptr<ProjectKey::EnglishWords> initEnglish = nullptr);

static std::shared_ptr<ProjectKey::EnglishWords> &SharedEnglishWordsStorage() {
  static std::shared_ptr<ProjectKey::EnglishWords> words;
  return words;
}

// Loaded once per extension process; the system relaunches the process often.
ProjectKey::Environment &SharedEnvironment() {
  static ProjectKey::Environment *environment = [] {
    auto *env = new ProjectKey::Environment();
    env->lm = std::make_shared<ProjectKey::Lexicon>();
    NSBundle *bundle = [NSBundle bundleForClass:PKKeyboardViewController.class];
    NSString *data = [bundle pathForResource:@"data" ofType:@"txt"];
    env->lm->loadLanguageModel(data.fileSystemRepresentation);
    if (!env->lm->isDataModelLoaded()) NSLog(@"Project Key: cannot load %@", data);
    if (NSString *emoji = [bundle pathForResource:@"emoji" ofType:@"txt"]) {
      env->lm->loadEmoji(emoji.fileSystemRepresentation);
    } else {
      NSLog(@"Project Key: no emoji.txt");
    }
    if (NSString *path = [bundle pathForResource:@"bigram" ofType:@"bin"]) {
      auto bigram = std::make_shared<ProjectKey::Bigram>();
      if (bigram->load(path.fileSystemRepresentation)) {
        env->bigram = bigram;
      } else {
        NSLog(@"Project Key: cannot load %@", path);
      }
    }
    if (NSString *path = [bundle pathForResource:@"chars" ofType:@"bin"]) {
      auto chars = std::make_shared<ProjectKey::CharModel>();
      if (chars->load(path.fileSystemRepresentation)) {
        env->chars = chars;
      } else {
        NSLog(@"Project Key: cannot load %@", path);
      }
    }
    // Optional compact sentence model (PKSM0002 INT8 read-only mmap), gated by available memory headroom.
    const size_t avail = AvailableMemoryBytes();
    if (avail == 0 || avail >= 24u * 1024u * 1024u) {
      if (NSString *path = [bundle pathForResource:@"sentence" ofType:@"bin"]) {
        auto sentences = std::make_shared<ProjectKey::SentenceModel>();
        if (sentences->load(path.fileSystemRepresentation)) {
          env->sentences = sentences;
        } else {
          NSLog(@"Project Key: cannot load %@", path);
        }
      }
    }
    // 日's lexicon, read when 日 is first switched to (Controller::setJapaneseMode); its other files beside it.
    if (NSString *japanese = [bundle pathForResource:@"japanese" ofType:@"txt"]) env->japanesePath = japanese.fileSystemRepresentation;
    env->mixedWords = std::make_shared<ProjectKey::MixedWords>();
    if (NSString *mixed = [bundle pathForResource:@"mixed-words" ofType:nil]) {
      env->mixedWords->load(mixed.fileSystemRepresentation);
    } else if (NSString *mixed = [bundle pathForResource:@"mixed-words" ofType:@"txt"]) {
      env->mixedWords->load(mixed.fileSystemRepresentation);
    }
    auto englishWords = std::make_shared<ProjectKey::EnglishWords>();
    if (NSString *en = [bundle pathForResource:@"english-words" ofType:@"txt"]) {
      if (englishWords->load(en.fileSystemRepresentation)) {
        SharedEnglishWordsStorage() = englishWords;
        env->isEnglish = [englishWords](const std::string &text) { return englishWords->contains(text); };
        env->isEnglishPrefix = [englishWords](const std::string &prefix) { return englishWords->hasPrefix(prefix); };
      }
    }
    env->userModel = ProjectKey::NewUserModel();
    // What the user typed, learned in the keyboard's own container on this device. The
    // system ends the extension at any time, so the model is saved after every commit.
    NSURL *support = [NSFileManager.defaultManager URLForDirectory:NSApplicationSupportDirectory
                                                         inDomain:NSUserDomainMask
                                                appropriateForURL:nil
                                                           create:YES
                                                            error:nil];
    if (support) {
      env->personalPath = [support URLByAppendingPathComponent:@"personal.txt"].fileSystemRepresentation;
      env->userChoicesPath = [support URLByAppendingPathComponent:@"choices.txt"].fileSystemRepresentation;
    }
    env->personal = std::make_shared<ProjectKey::PersonalModel>();
    if (!env->personalPath.empty()) env->personal->load(env->personalPath);
    env->userChoices = std::make_shared<ProjectKey::UserChoices>();
    if (!env->userChoicesPath.empty()) env->userChoices->load(env->userChoicesPath);
    static DefaultsSettings settings;
    env->settings = &settings;
    ProjectKey::KeepKeyboardLayout(settings);
    env->candidatesAlwaysOpen = true;  // the bar lists them as soon as a syllable is typed
    gIdlePages = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(gIdlePages, ^{
      ProjectKey::ReleaseModelPages(*env);
      ProjectKey::FileReads::DropCache();
    });
    dispatch_resume(gIdlePages);
    gMemoryPressure = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                             DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
                                             dispatch_get_main_queue());
    dispatch_source_set_event_handler(gMemoryPressure, ^{
      ProjectKey::ReleaseModelPages(*env);
      ProjectKey::FileReads::DropCache();
    });
    dispatch_resume(gMemoryPressure);
    std::weak_ptr<ProjectKey::RefineCoordinator> refines = env->refines;
    env->refines->setPost([refines] {
      dispatch_async(dispatch_get_main_queue(), ^{
        if (auto coordinator = refines.lock()) coordinator->deliver();
      });
    });
    // Warm mapped models, KeyOdds, and GlideDecoder off the main thread so the first taps/glides do not stall.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      if (env->bigram) env->bigram->readAhead();
      if (env->chars) env->chars->readAhead();
      (void)SharedKeyOddsWithEnv(env);
      SharedGlideDecoderWithEnv(env, SharedEnglishWordsStorage()).warmUp();
    });
    return env;
  }();
  return *environment;
}

KeyOdds &SharedKeyOddsWithEnv(ProjectKey::Environment *initEnv) {
  static KeyOdds *odds = nullptr;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    ProjectKey::Environment &env = initEnv ? *initEnv : SharedEnvironment();
    odds = new KeyOdds(*env.lm, env.chars.get());
  });
  return *odds;
}

ProjectKey::GlideDecoder &SharedGlideDecoderWithEnv(ProjectKey::Environment *initEnv,
                                                    std::shared_ptr<ProjectKey::EnglishWords> initEnglish) {
  static ProjectKey::GlideDecoder *decoder = nullptr;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    ProjectKey::Environment &env = initEnv ? *initEnv : SharedEnvironment();
    auto english = initEnglish ? initEnglish : SharedEnglishWordsStorage();
    decoder = new ProjectKey::GlideDecoder(env.lm, env.chars, english, env.mixedWords);
  });
  return *decoder;
}

class ClientAdapter : public ProjectKey::Client {
 public:
  struct ProxyWriteGuard {
    bool &flag;
    bool prev;
    explicit ProxyWriteGuard(bool &f) : flag(f), prev(f) { flag = true; }
    ~ProxyWriteGuard() { flag = prev; }
  };

  __weak PKKeyboardViewController *owner;
  std::string marked;  // the composition as last shown
  std::string cachedBeforeCaret;
  bool beforeCaretValid = false;
  bool inProxyWrite = false;
  ProjectKey::PanelContent panel;  // as last shown, for the review's (Controller::reviewing), which Controller::panel leaves out
  // While a key is handled, the compositions it goes through are held back and only the last is shown.
  bool deferring = false;
  std::optional<ProjectKey::Composition> pending;

  id<UITextDocumentProxy> proxy() { return owner.textDocumentProxy; }

  void invalidateBeforeCaret() {
    beforeCaretValid = false;
    cachedBeforeCaret.clear();
  }

  void appendBeforeCaret(const std::string &text) {
    if (!beforeCaretValid || text.empty()) return;
    cachedBeforeCaret += text;
    TruncateUtf8Tail(cachedBeforeCaret);
  }

  void flush() {
    if (!pending) return;
    ProjectKey::Composition composition = *pending;
    pending.reset();
    show(composition);
    [owner updateKeyOdds];
  }

  void clearMarked() {
    if (marked.empty()) return;
    NSString *nsMarked = String(marked);
    [proxy() unmarkText];
    NSUInteger end = nsMarked.length;
    while (end > 0) {
      NSRange seq = [nsMarked rangeOfComposedCharacterSequenceAtIndex:end - 1];
      [proxy() deleteBackward];
      end = seq.location;
    }
    marked.clear();
  }

  void show(const ProjectKey::Composition &composition) {
    ProxyWriteGuard write(inProxyWrite);
    // Each deletes a whole character, of any number of UTF-16 units.
    if (composition.replaceBefore) {
      NSString *before = proxy().documentContextBeforeInput;
      for (NSUInteger units = composition.replaceBefore, end = before.length; units > 0;) {
        NSUInteger length = end ? [before rangeOfComposedCharacterSequenceAtIndex:end - 1].length : 1;
        [proxy() deleteBackward];
        end -= std::min(end, length);
        units -= std::min(units, length);
      }
      invalidateBeforeCaret();
    }
    if (composition.text.empty()) {
      clearMarked();
      return;
    }
    marked = composition.text;
    NSString *nsText = String(composition.text);
    NSUInteger caret = std::min<NSUInteger>(composition.caret, nsText.length);
    [proxy() setMarkedText:nsText selectedRange:NSMakeRange(caret, 0)];
  }

  void insertText(const std::string &text) override {
    pending.reset();  // the commit replaces it
    {
      ProxyWriteGuard write(inProxyWrite);
      // Drop the mark via unmarkText + deleteBackward rather than setMarkedText:@"", which
      // UITextDocumentProxy ignores in several host apps (leaving marked Zhuyin behind).
      clearMarked();
      if (!text.empty()) {
        [proxy() insertText:String(text)];
        appendBeforeCaret(text);
      }
    }
    [owner updateKeyOdds];
  }

  void setComposition(const ProjectKey::Composition &composition) override {
    if (deferring && composition.replaceBefore == 0) {
      pending = composition;
      return;  // the bar and key odds reload when the key is done
    }
    [owner updateKeyOdds];
    pending.reset();
    show(composition);
    [owner reloadCandidates];
  }

  void showPanel(const ProjectKey::PanelContent &content) override {
    panel = content;
    [owner reloadCandidates];
  }
  void hidePanel() override { [owner reloadCandidates]; }
  void showIndicator(const std::string &) override {}
  void beep() override {}
  std::string textBeforeCaret() override {
    if (!beforeCaretValid) {
      cachedBeforeCaret = Std(proxy().documentContextBeforeInput);
      TruncateUtf8Tail(cachedBeforeCaret);
      beforeCaretValid = true;
    }
    return cachedBeforeCaret;
  }
  bool hasSelection() const override { return owner.textDocumentProxy.selectedText.length > 0; }
};

ProjectKey::KeyEvent Press(const std::string &characters, Key key = Key::kCharacter, bool shift = false) {
  ProjectKey::KeyEvent event;
  event.key = key;
  event.characters = characters;
  event.shift = shift;
  return event;
}

// The buttons of the bar while a word sent is reselected (InPlaceReview), and the hardware keys they stand for.
struct ReviewTool {
  NSString *symbol;
  NSString *label;
  Key key;
  bool control;
};

const ReviewTool kReviewTools[] = {
    {@"xmark", @"取消", Key::kEscape, false},
    {@"chevron.left", @"上一個詞", Key::kLeft, true},
    {@"chevron.right", @"下一個詞", Key::kRight, true},
    {@"ellipsis", @"下一頁", Key::kPageDown, false},
};

// One key: what it shows, the Dachen key it sends, and what a long press types.
struct KeySpec {
  NSString *label;
  NSString *keys;
  NSString *hint;
};

const KeySpec kRows[4][10] = {
    {{@"ㄅ", @"1", @"1"}, {@"ㄉ", @"2", @"2"}, {@"ˇ", @"3", @"3"}, {@"ˋ", @"4", @"4"}, {@"ㄓ", @"5", @"5"},
     {@"ˊ", @"6", @"6"}, {@"˙", @"7", @"7"}, {@"ㄚ", @"8", @"8"}, {@"ㄞ", @"9", @"9"}, {@"ㄢ", @"0", @"0"}},
    {{@"ㄆ", @"q", @"q"}, {@"ㄊ", @"w", @"w"}, {@"ㄍ", @"e", @"e"}, {@"ㄐ", @"r", @"r"}, {@"ㄔ", @"t", @"t"},
     {@"ㄗ", @"y", @"y"}, {@"ㄧ", @"u", @"u"}, {@"ㄛ", @"i", @"i"}, {@"ㄟ", @"o", @"o"}, {@"ㄣ", @"p", @"p"}},
    {{@"ㄇ", @"a", @"a"}, {@"ㄋ", @"s", @"s"}, {@"ㄎ", @"d", @"d"}, {@"ㄑ", @"f", @"f"}, {@"ㄕ", @"g", @"g"},
     {@"ㄘ", @"h", @"h"}, {@"ㄨ", @"j", @"j"}, {@"ㄜ", @"k", @"k"}, {@"ㄠ", @"l", @"l"}, {@"ㄤ", @";", @"："}},
    {{@"ㄈ", @"z", @"z"}, {@"ㄌ", @"x", @"x"}, {@"ㄏ", @"c", @"c"}, {@"ㄒ", @"v", @"v"}, {@"ㄖ", @"b", @"b"},
     {@"ㄙ", @"n", @"n"}, {@"ㄩ", @"m", @"m"}, {@"ㄝ", @",", @"…"}, {@"ㄡ", @".", @"！"}, {@"ㄥ", @"/", @"？"}},
};

// The English page, typed as they are; its last row starts with Shift.
NSArray<NSArray<NSString *> *> *EnglishRows() {
  return @[
    @[ @"1", @"2", @"3", @"4", @"5", @"6", @"7", @"8", @"9", @"0" ],
    @[ @"q", @"w", @"e", @"r", @"t", @"y", @"u", @"i", @"o", @"p" ],
    @[ @"a", @"s", @"d", @"f", @"g", @"h", @"j", @"k", @"l", @"'" ],
    @[ @"", @"z", @"x", @"c", @"v", @"b", @"n", @"m", @"?", @"!" ],
  ];
}

// The pinyin page, in Zhuyin's place with a romanization (Setting::kKeyboardLayout): its keys go to
// the engine as a hardware keyboard's would, the tones on the top row, ; for 雙拼 and ' to end a syllable.
NSArray<NSArray<NSString *> *> *PinyinRows() {
  return @[
    @[ @"1", @"2", @"3", @"4", @"5", @"6", @"7", @"8", @"9", @"0" ],
    @[ @"q", @"w", @"e", @"r", @"t", @"y", @"u", @"i", @"o", @"p" ],
    @[ @"a", @"s", @"d", @"f", @"g", @"h", @"j", @"k", @"l", @";" ],
    @[ @"'", @"z", @"x", @"c", @"v", @"b", @"n", @"m", @"?", @"!" ],
  ];
}

// The ?123 page: typed as they are, after what is composed.
NSArray<NSArray<NSString *> *> *SymbolRows() {
  return @[
    @[ @"1", @"2", @"3", @"4", @"5", @"6", @"7", @"8", @"9", @"0" ],
    @[ @"＠", @"＃", @"＄", @"％", @"＆", @"－", @"＋", @"（", @"）", @"／" ],
    @[ @"＊", @"「", @"」", @"：", @"；", @"、", @"～", @"『", @"』", @"＝" ],
    @[ @"，", @"。", @"？", @"！", @"…", @"—", @"《", @"》", @"〈", @"〉" ],
  ];
}

constexpr CGFloat kKeyHeight = 46, kKeyGap = 6, kSideInset = 3, kTopInset = 2, kBottomInset = 2;
// Set YES only while tuning touch areas: tints each Zhuyin key's hit region.
constexpr BOOL kShowsTouchAreas = NO;
// A row gap is this share of a row's pitch, so the rows keep their shape at any height.
constexpr CGFloat kRowGapShare = 0.12;
// The candidate bar takes one row of keys: a key's height and the gap below it, with a candidate's box,
// shorter than a key, at the top. After a switch from Apple's English keyboard, iOS 26 and 27 add a strip
// of about 17pt above the extension (FB21449121), and the bar's rest below the box matches it.
constexpr CGFloat kBarHeight = kKeyHeight / (1 - kRowGapShare), kChipHeight = 34;
// The iOS 18 style (kIOS18StyleKey) leaves the strip be: a shorter bar, the box in its middle.
constexpr CGFloat kShortBarHeight = 40;
constexpr CGFloat kExpandWidth = 44, kGridRowHeight = 44;
using ProjectKey::kGridColumns;  // the engine packs rows to the same width
// Candidate buttons are tagged from here with their index, so viewWithTag: never finds the view itself (tag 0).
constexpr NSInteger kCandidateTag = 1;

// The system keyboard's key colors: character keys light, the others a step darker.
UIColor *KeyColor(BOOL function) {
  return [UIColor colorWithDynamicProvider:^UIColor *(UITraitCollection *traits) {
    if (traits.userInterfaceStyle == UIUserInterfaceStyleDark) {
      return [UIColor colorWithWhite:1 alpha:function ? 0.12 : 0.30];
    }
    return function ? [UIColor colorWithRed:0.67 green:0.70 blue:0.74 alpha:1] : UIColor.whiteColor;
  }];
}

// A character key's color drawn over the keyboard's background, for what floats over other keys.
UIColor *OpaqueKeyColor() {
  return [UIColor colorWithDynamicProvider:^UIColor *(UITraitCollection *traits) {
    return traits.userInterfaceStyle == UIUserInterfaceStyleDark ? [UIColor colorWithWhite:0.35 alpha:1] : UIColor.whiteColor;
  }];
}

UIColor *PressedColor(BOOL function) {
  return KeyColor(!function);
}

}  // namespace

// A key drawn as the system draws one: a rounded face with a hairline shadow below.
@interface PKKeyButton : UIButton
@property(nonatomic) BOOL function;
@property(nonatomic, copy) NSString *keys;
@property(nonatomic, copy) NSString *hint;
@property(nonatomic, strong) UILabel *hintLabel;
@property(nonatomic) BOOL previews;  // shows what it types above the finger, as the system's letter keys do
@property(nonatomic, weak) PKKeyButton *tracked;  // the key under the finger, which may have slid off this one
@property(nonatomic) CGPoint lastTouchPoint;
@property(nonatomic) BOOL longPressFired;
- (void)pressUp;
@end

// The character key a finger is on. Visual/haptic feedback fires immediately on TouchDown,
// while committing the previous held key is queued asynchronously in strict FIFO order.
static __weak PKKeyButton *gHeld;
static BOOL gShowsPreview = YES;  // kCharacterPreviewKey
static BOOL gGlideEnabled = YES;  // kGlideTypingKey
static BOOL gGlideActive = NO;
static CGFloat gGlideThreshold = 50.0;  // 1.3 * pitchX; updated on layout
static CGFloat gGlidePathLength = 0.0;
static std::vector<ProjectKey::GlidePoint> gGlidePoints;
static UILabel *gSharedPreview;
static CGSize gSharedPreviewShadowSize;
static __weak PKKeyButton *gSharedPreviewOwner;
static NSTimer *gLongPressTimer;
static __weak PKKeyButton *gLongPressKey;
static void (^gCommitPreview)(PKKeyButton *key, CGPoint point);
static void (^gLongPressHandler)(PKKeyButton *key);
static BOOL (^gCanGlide)(void);
static void (^gGlideUpdate)(const std::vector<ProjectKey::GlidePoint> &points);
static void (^gGlideCommit)(const std::vector<ProjectKey::GlidePoint> &points);
static void (^gGlideCancel)(void);
// The Zhuyin key a touch at this point of the keys' view goes to, weighing how likely each is
// (KeyOdds); nil leaves it to the keys' frames.
static PKKeyButton *(^gKeyAt)(CGPoint point);

static void EnsureSharedPreview(UIView *host) {
  if (!host) return;
  if (!gSharedPreview) {
    gSharedPreview = [[UILabel alloc] init];
    gSharedPreview.font = [UIFont systemFontOfSize:32];
    gSharedPreview.textAlignment = NSTextAlignmentCenter;
    gSharedPreview.textColor = UIColor.labelColor;
    gSharedPreview.layer.cornerRadius = 10;
    gSharedPreview.layer.cornerCurve = kCACornerCurveContinuous;
    gSharedPreview.layer.shadowColor = UIColor.blackColor.CGColor;
    gSharedPreview.layer.shadowOffset = CGSizeMake(0, 1);
    gSharedPreview.layer.shadowRadius = 2;
    gSharedPreview.layer.shadowOpacity = 0.3;
    gSharedPreview.userInteractionEnabled = NO;
    gSharedPreview.hidden = YES;
  }
  if (gSharedPreview.superview != host) [host addSubview:gSharedPreview];
}

static void CancelLongPressTimer() {
  [gLongPressTimer invalidate];
  gLongPressTimer = nil;
  gLongPressKey = nil;
}

static void StartLongPressTimer(PKKeyButton *key) {
  CancelLongPressTimer();
  if (!key || key.hint.length == 0) return;
  gLongPressKey = key;
  gLongPressTimer = [NSTimer scheduledTimerWithTimeInterval:0.35 repeats:NO block:^(NSTimer *) {
    PKKeyButton *target = gLongPressKey;
    gLongPressTimer = nil;
    gLongPressKey = nil;
    if (!target) return;
    target.longPressFired = YES;
    if (gHeld == target || gHeld.tracked == target) gHeld = nil;
    [target pressUp];
    if (gLongPressHandler) gLongPressHandler(target);
  }];
}

@implementation PKKeyButton

+ (instancetype)keyWithTitle:(NSString *)title symbol:(NSString *)symbol function:(BOOL)function {
  PKKeyButton *key = [PKKeyButton buttonWithType:UIButtonTypeCustom];
  key.function = function;
  key.layer.cornerRadius = 8.5;
  key.layer.cornerCurve = kCACornerCurveContinuous;
  key.layer.shadowColor = UIColor.blackColor.CGColor;
  key.layer.shadowOffset = CGSizeMake(0, 1);
  key.layer.shadowRadius = 0;
  key.layer.shadowOpacity = 0.3;
  key.backgroundColor = KeyColor(function);
  [key setTitleColor:UIColor.labelColor forState:UIControlStateNormal];
  key.titleLabel.font = [UIFont systemFontOfSize:title.length > 2 ? 16 : 22];
  if (symbol) {
    UIImageSymbolConfiguration *style = [UIImageSymbolConfiguration configurationWithPointSize:19 weight:UIImageSymbolWeightRegular];
    [key setImage:[UIImage systemImageNamed:symbol withConfiguration:style] forState:UIControlStateNormal];
    key.tintColor = UIColor.labelColor;
  } else {
    [key setTitle:title forState:UIControlStateNormal];
  }
  [key addTarget:key action:@selector(pressDown) forControlEvents:UIControlEventTouchDown];
  [key addTarget:key action:@selector(pressUp) forControlEvents:UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];
  return key;
}

- (void)setHint:(NSString *)hint {
  _hint = [hint copy];
  if (!self.hintLabel) {
    self.hintLabel = [[UILabel alloc] init];
    self.hintLabel.font = [UIFont systemFontOfSize:10];
    self.hintLabel.textColor = UIColor.secondaryLabelColor;
    [self addSubview:self.hintLabel];
  }
  self.hintLabel.text = hint;
}

- (void)layoutSubviews {
  [super layoutSubviews];
  [self.hintLabel sizeToFit];
  CGSize size = self.hintLabel.bounds.size;
  self.hintLabel.frame = CGRectMake(CGRectGetWidth(self.bounds) - size.width - 4, 2, size.width, size.height);
  self.layer.shadowPath = [UIBezierPath bezierPathWithRoundedRect:self.bounds cornerRadius:self.layer.cornerRadius].CGPath;
}

- (void)pressDown {
  self.backgroundColor = PressedColor(self.function);
  if (!self.previews || !gShowsPreview || !self.superview) return;
  EnsureSharedPreview(self.superview);
  gSharedPreviewOwner = self;
  gSharedPreview.text = [self titleForState:UIControlStateNormal];
  // On the layer, which the corners round; a label's own background ignores them.
  gSharedPreview.layer.backgroundColor = [OpaqueKeyColor() resolvedColorWithTraitCollection:self.traitCollection].CGColor;
  // Above the key, within the keyboard; the top row's reaches over the candidate bar.
  CGRect key = self.frame;
  CGFloat width = CGRectGetWidth(key) + 16, height = CGRectGetHeight(key) + 4;
  CGFloat x = MIN(MAX(CGRectGetMidX(key) - width / 2, 0), CGRectGetWidth(self.superview.bounds) - width);
  CGRect frame = CGRectMake(x, MAX(0, CGRectGetMinY(key) - height), width, height);
  gSharedPreview.frame = frame;
  if (!CGSizeEqualToSize(gSharedPreviewShadowSize, frame.size)) {
    gSharedPreviewShadowSize = frame.size;
    gSharedPreview.layer.shadowPath =
        [UIBezierPath bezierPathWithRoundedRect:gSharedPreview.bounds cornerRadius:gSharedPreview.layer.cornerRadius].CGPath;
  }
  [self.superview bringSubviewToFront:gSharedPreview];
  gSharedPreview.hidden = NO;
}

- (void)pressUp {
  self.backgroundColor = KeyColor(self.function);
  if (gSharedPreviewOwner == self) {
    gSharedPreview.hidden = YES;
    gSharedPreviewOwner = nil;
  }
}

// Character keys track the finger themselves: visual/haptic feedback fires immediately on
// touch-down, and committing the previous or released key runs asynchronously in FIFO order.
- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  os_log_t log = KeyboardLog();
  os_signpost_id_t spid = os_signpost_id_generate(log);
  os_signpost_interval_begin(log, spid, "TouchDownFeedback");
  if (gHeld) [gHeld commit];
  self.longPressFired = NO;
  if (!self.previews) {
    [super touchesBegan:touches withEvent:event];
    if (self.hint.length > 0) StartLongPressTimer(self);
    os_signpost_interval_end(log, spid, "TouchDownFeedback");
    return;
  }
  gHeld = self;
  self.tracked = self;
  UITouch *touch = touches.anyObject;
  CGPoint p0 = [touch locationInView:self.superview];
  self.lastTouchPoint = p0;
  gGlideActive = NO;
  gGlidePathLength = 0.0;
  gGlidePoints.clear();
  gGlidePoints.push_back({static_cast<float>(p0.x), static_cast<float>(p0.y), touch.timestamp});
  [self sendActionsForControlEvents:UIControlEventTouchDown];
  if (self.hint.length > 0) StartLongPressTimer(self);
  os_signpost_interval_end(log, spid, "TouchDownFeedback");
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  if (!self.previews) return [super touchesMoved:touches withEvent:event];
  if (gHeld != self) return;
  UITouch *touch = touches.anyObject;
  CGPoint point = [touch locationInView:self.superview];
  self.lastTouchPoint = point;
  if (!gGlidePoints.empty()) {
    CGFloat dx = point.x - gGlidePoints.back().x;
    CGFloat dy = point.y - gGlidePoints.back().y;
    CGFloat step = hypot(dx, dy);
    if (step >= 2.5) {
      gGlidePathLength += step;
      gGlidePoints.push_back({static_cast<float>(point.x), static_cast<float>(point.y), touch.timestamp});
    }
  }
  if (!gGlideActive && gGlideEnabled && gCanGlide && gCanGlide() && gGlidePathLength > gGlideThreshold) {
    gGlideActive = YES;
    CancelLongPressTimer();
    [self.tracked pressUp];
    self.tracked = nil;
  }
  if (gGlideActive) {
    if (gGlideUpdate) gGlideUpdate(gGlidePoints);
    return;
  }
  PKKeyButton *weighed = gKeyAt ? gKeyAt(point) : nil;
  if (weighed) {
    if (weighed != self.tracked) {
      CancelLongPressTimer();
      [self.tracked pressUp];
      self.tracked = weighed;
      [weighed pressDown];
      if (weighed.hint.length > 0) StartLongPressTimer(weighed);
    }
    return;
  }
  for (UIView *view in self.superview.subviews) {
    if (![view isKindOfClass:PKKeyButton.class] || view.hidden || view.alpha < 0.01) continue;
    PKKeyButton *key = (PKKeyButton *)view;
    if (!key.previews || key == self.tracked || !CGRectContainsPoint(key.frame, point)) continue;
    CancelLongPressTimer();
    [self.tracked pressUp];
    self.tracked = key;
    [key pressDown];
    if (key.hint.length > 0) StartLongPressTimer(key);
    break;
  }
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  if (!self.previews) {
    if (gLongPressKey == self) CancelLongPressTimer();
    if (self.longPressFired) {
      self.longPressFired = NO;
      [super touchesCancelled:touches withEvent:event];
      return;
    }
    return [super touchesEnded:touches withEvent:event];
  }
  if (gHeld == self) {
    UITouch *touch = touches.anyObject;
    CGPoint point = [touch locationInView:self.superview];
    self.lastTouchPoint = point;
    if (gGlideActive) {
      gGlidePoints.push_back({static_cast<float>(point.x), static_cast<float>(point.y), touch.timestamp});
    }
    [self commit];
  }
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
  if (gLongPressKey == self || gLongPressKey == self.tracked) CancelLongPressTimer();
  if (!self.previews) return [super touchesCancelled:touches withEvent:event];
  if (gHeld != self) return;
  gHeld = nil;
  if (gGlideActive) {
    gGlideActive = NO;
    gGlidePathLength = 0.0;
    gGlidePoints.clear();
    if (gGlideCancel) gGlideCancel();
  }
  [self.tracked pressUp];
}

- (void)commit {
  if (gGlideActive) {
    std::vector<ProjectKey::GlidePoint> points;
    points.swap(gGlidePoints);
    gGlideActive = NO;
    gGlidePathLength = 0.0;
    CancelLongPressTimer();
    gHeld = nil;
    [self.tracked pressUp];
    self.tracked = nil;
    if (gGlideCommit) gGlideCommit(points);
    return;
  }
  PKKeyButton *target = self.tracked ?: self;
  CGPoint point = self.lastTouchPoint;
  BOOL fired = self.longPressFired || target.longPressFired;
  self.longPressFired = target.longPressFired = NO;
  if (gLongPressKey == self || gLongPressKey == target) CancelLongPressTimer();
  gHeld = nil;
  gGlidePoints.clear();
  gGlidePathLength = 0.0;
  [target pressUp];
  if (!fired && gCommitPreview) gCommitPreview(target, point);
}

@end

// Smooth trail drawn over the keys during a glide gesture; fades out on lift.
@interface PKGlideTrailView : UIView
- (void)updateWithPoints:(const std::vector<ProjectKey::GlidePoint> &)points;
- (void)fadeOutAndClear;
@end

@implementation PKGlideTrailView
+ (Class)layerClass {
  return CAShapeLayer.class;
}

- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.userInteractionEnabled = NO;
    self.opaque = NO;
    self.backgroundColor = UIColor.clearColor;
    self.hidden = YES;
    CAShapeLayer *shape = (CAShapeLayer *)self.layer;
    shape.fillColor = nil;
    shape.lineWidth = 5.0;
    shape.lineCap = kCALineCapRound;
    shape.lineJoin = kCALineJoinRound;
  }
  return self;
}

- (void)updateWithPoints:(const std::vector<ProjectKey::GlidePoint> &)points {
  if (points.size() < 2) return;
  [self.layer removeAllAnimations];
  self.alpha = 1.0;
  self.hidden = NO;
  UIBezierPath *path = [UIBezierPath bezierPath];
  [path moveToPoint:CGPointMake(points[0].x, points[0].y)];
  for (size_t i = 1; i + 1 < points.size(); ++i) {
    CGPoint p1 = CGPointMake(points[i].x, points[i].y);
    CGPoint mid = CGPointMake((points[i].x + points[i + 1].x) * 0.5f, (points[i].y + points[i + 1].y) * 0.5f);
    [path addQuadCurveToPoint:mid controlPoint:p1];
  }
  [path addLineToPoint:CGPointMake(points.back().x, points.back().y)];
  CAShapeLayer *shape = (CAShapeLayer *)self.layer;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  shape.strokeColor = [UIColor.systemBlueColor colorWithAlphaComponent:0.55].CGColor;
  shape.path = path.CGPath;
  [CATransaction commit];
}

- (void)fadeOutAndClear {
  if (self.hidden) return;
  [UIView animateWithDuration:0.14 delay:0 options:UIViewAnimationOptionBeginFromCurrentState | UIViewAnimationOptionCurveEaseOut
    animations:^{ self.alpha = 0.0; }
    completion:^(BOOL finished) {
      if (!finished) return;
      CAShapeLayer *shape = (CAShapeLayer *)self.layer;
      [CATransaction begin];
      [CATransaction setDisableActions:YES];
      shape.path = nil;
      [CATransaction commit];
      self.hidden = YES;
      self.alpha = 1.0;
    }];
}
@end

// The keys, over the whole keyboard and above the candidate bar so the top row's previews
// show over it; a touch on no key passes to the bar.
@interface PKKeysView : UIView
@end

@implementation PKKeysView
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
  UIView *hit = [super hitTest:point withEvent:event];
  BOOL character = hit == self || ([hit isKindOfClass:PKKeyButton.class] && ((PKKeyButton *)hit).previews);
  PKKeyButton *weighed = character && gKeyAt ? gKeyAt(point) : nil;
  if (weighed) return weighed;
  return hit == self ? nil : hit;
}
@end

struct TouchHit {
  int primary = -1;
  int alternate = -1;
  float altPenalty = 0.0f;
};

// The Zhuyin key a touch goes to: O(1) 3x3 neighbor lookup over the 4x10 grid plus ㄦ.
// Also reports a runner-up neighbor key when the touch falls close to a key boundary.
struct TouchMap {
  static constexpr double kReach = 0.25, kOddsWeight = 0.25, kSpread = 0.5;
  static constexpr double kAltScoreMargin = 1.2;
  std::vector<CGRect> others;  // the other keys, which keep their own face
  std::array<PKKeyButton *, KeyOdds::kKeyCount> keys{};
  std::array<CGRect, KeyOdds::kKeyCount> frames{};
  std::array<char, KeyOdds::kKeyCount> keyChars{};
  std::array<float, KeyOdds::kKeyCount> logOdds{};
  bool hasKeys = false;
  CGFloat left = 0, top = 0, rowTop = 0, pitchX = 0, pitchY = 0, reachX = 0, reachY = 0;

  TouchHit hitAt(CGPoint point) const {
    TouchHit hit;
    if (!hasKeys || point.y < top || pitchX <= 0 || pitchY <= 0) return hit;  // above: the candidate bar's
    for (const CGRect &other : others) {
      if (CGRectContainsPoint(other, point)) return hit;
    }
    const int centerCol = std::clamp(static_cast<int>(std::floor((point.x - left) / pitchX)), 0, 9);
    const int centerRow = std::clamp(static_cast<int>(std::floor((point.y - rowTop) / pitchY)), 0, 3);
    double bestScore = -INFINITY, secondScore = -INFINITY;
    auto consider = [&](int i) {
      const size_t idx = static_cast<size_t>(i);
      if (!keys[idx] || !CGRectContainsPoint(CGRectInset(frames[idx], -reachX, -reachY), point)) return;
      const double dx = (point.x - CGRectGetMidX(frames[idx])) / pitchX;
      const double dy = (point.y - CGRectGetMidY(frames[idx])) / pitchY;
      const double score = kOddsWeight * static_cast<double>(logOdds[idx]) - (dx * dx + dy * dy) / (2 * kSpread * kSpread);
      if (score > bestScore) {
        secondScore = bestScore;
        hit.alternate = hit.primary;
        bestScore = score;
        hit.primary = i;
      } else if (score > secondScore) {
        secondScore = score;
        hit.alternate = i;
      }
    };
    for (int r = std::max(0, centerRow - 1); r <= std::min(3, centerRow + 1); ++r) {
      for (int c = std::max(0, centerCol - 1); c <= std::min(9, centerCol + 1); ++c) {
        consider(r * 10 + c);
      }
    }
    consider(40);  // _erKey on the bottom row
    if (hit.primary >= 0 && hit.alternate >= 0 && (bestScore - secondScore) < kAltScoreMargin) {
      hit.altPenalty = std::max(0.05f, static_cast<float>((bestScore - secondScore) * 0.43429448));
    } else {
      hit.alternate = -1;
      hit.altPenalty = 0.0f;
    }
    return hit;
  }

  // -1 leaves the touch to the keys' frames.
  int indexAt(CGPoint point) const { return hitAt(point).primary; }
};

struct PendingCommit {
  __weak PKKeyButton *button = nil;
  CGPoint point = CGPointZero;
};

// Each Zhuyin key's touch area tinted over the keys, to tune KeyOdds by eye (kShowsTouchAreas).
@interface PKTouchAreasView : UIView
@property(nonatomic, copy) TouchMap (^touchMap)(void);
@end

@implementation PKTouchAreasView
- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.userInteractionEnabled = NO;
    self.opaque = NO;
    self.backgroundColor = UIColor.clearColor;
  }
  return self;
}

- (void)drawRect:(CGRect)rect {
  if (!self.touchMap) return;
  const TouchMap map = self.touchMap();
  constexpr CGFloat kCell = 3;
  CGContextRef context = UIGraphicsGetCurrentContext();
  CGFloat width = CGRectGetWidth(self.bounds);
  // A run of cells going to the same key is filled at once.
  auto fill = [&](int index, CGFloat from, CGFloat to, CGFloat y) {
    if (index < 0) return;
    // Keys go row by row, so neighbors are the golden ratio apart and differ.
    UIColor *color = [UIColor colorWithHue:fmod(index * 0.618034, 1) saturation:0.8 brightness:0.9 alpha:0.3];
    CGContextSetFillColorWithColor(context, color.CGColor);
    CGContextFillRect(context, CGRectMake(from, y, to - from, kCell));
  };
  for (CGFloat y = 0; y < CGRectGetHeight(self.bounds); y += kCell) {
    int run = -1;
    CGFloat start = 0;
    for (CGFloat x = 0; x < width; x += kCell) {
      int index = map.indexAt(CGPointMake(x + kCell / 2, y + kCell / 2));
      if (index == run) continue;
      fill(run, start, x, y);
      run = index;
      start = x;
    }
    fill(run, start, width, y);
  }
}
@end

// The system keyboard's background, and its click sound.
@interface PKKeyboardView : UIInputView <UIInputViewAudioFeedback>
@property(nonatomic, weak) UIView *keys;
@end

@implementation PKKeyboardView
- (BOOL)enableInputClicksWhenVisible {
  return YES;
}

// A touch in the gap between keys goes to the nearest key, as on the system keyboard, rather than nowhere.
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
  UIView *hit = [super hitTest:point withEvent:event];
  if (hit != self || self.keys.hidden || self.keys.alpha < 0.01) return hit;
  point = [self convertPoint:point toView:self.keys];
  constexpr CGFloat kReach = 8;  // a gap is 6pt wide; farther than this is no key's
  PKKeyButton *nearest = nil;
  CGFloat best = kReach * kReach;
  for (UIView *view in self.keys.subviews) {
    if (![view isKindOfClass:PKKeyButton.class] || view.hidden || view.alpha < 0.01) continue;
    CGRect frame = view.frame;
    CGFloat dx = MAX(0, MAX(CGRectGetMinX(frame) - point.x, point.x - CGRectGetMaxX(frame)));
    CGFloat dy = MAX(0, MAX(CGRectGetMinY(frame) - point.y, point.y - CGRectGetMaxY(frame)));
    if (dx * dx + dy * dy <= best) {
      best = dx * dx + dy * dy;
      nearest = (PKKeyButton *)view;
    }
  }
  return nearest ?: hit;
}
@end

// One item of the emoji panel: an emoji large, a longer item (顏文字, a phrase) at text size.
@interface PKSymbolCell : UICollectionViewCell
@property(nonatomic, readonly) UILabel *label;
@end

static UIFont *SymbolFont(NSString *symbol) {
  if (symbol.length == 0) return [UIFont systemFontOfSize:17];
  BOOL single = [symbol rangeOfComposedCharacterSequenceAtIndex:0].length == symbol.length;
  return [UIFont systemFontOfSize:single ? 30 : 17];
}

@implementation PKSymbolCell
- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    _label = [[UILabel alloc] init];
    _label.textAlignment = NSTextAlignmentCenter;
    [self.contentView addSubview:_label];
    UIView *pressed = [[UIView alloc] init];
    pressed.backgroundColor = UIColor.tertiarySystemFillColor;
    pressed.layer.cornerRadius = 8;
    pressed.layer.cornerCurve = kCACornerCurveContinuous;
    self.selectedBackgroundView = pressed;
  }
  return self;
}

- (void)layoutSubviews {
  [super layoutSubviews];
  _label.frame = self.contentView.bounds;
}
@end

// Rows start at the left, as on the system's emoji keyboard, rather than spread to both edges.
@interface PKLeftAlignedLayout : UICollectionViewFlowLayout
@end

@implementation PKLeftAlignedLayout
- (NSArray<UICollectionViewLayoutAttributes *> *)layoutAttributesForElementsInRect:(CGRect)rect {
  NSArray<UICollectionViewLayoutAttributes *> *attributes =
      [[NSArray alloc] initWithArray:[super layoutAttributesForElementsInRect:rect] copyItems:YES];
  CGFloat x = 0, row = -1;
  for (UICollectionViewLayoutAttributes *item in attributes) {
    if (item.representedElementCategory != UICollectionElementCategoryCell) continue;
    CGRect frame = item.frame;
    if (fabs(CGRectGetMinY(frame) - row) > 1) {
      row = CGRectGetMinY(frame);
      x = self.sectionInset.left;
    }
    frame.origin.x = x;
    item.frame = frame;
    x += CGRectGetWidth(frame) + self.minimumInteritemSpacing;
  }
  return attributes;
}
@end

// A section's title in the emoji and 顏文字 pages.
@interface PKSectionHeader : UICollectionReusableView
@property(nonatomic, readonly) UILabel *label;
@end

@implementation PKSectionHeader
- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    _label = [[UILabel alloc] init];
    _label.font = [UIFont systemFontOfSize:12];
    _label.textColor = UIColor.secondaryLabelColor;
    [self addSubview:_label];
  }
  return self;
}

- (void)layoutSubviews {
  [super layoutSubviews];
  _label.frame = CGRectInset(self.bounds, 12, 0);
}
@end

@implementation PKKeyboardViewController {
  std::unique_ptr<ClientAdapter> _client;
  std::unique_ptr<ProjectKey::Controller> _controller;
  std::unique_ptr<ProjectKey::InPlaceReview> _review;
  UIScrollView *_bar, *_grid;
  UIView *_keys;  // masked while the grid unfolds over it
  UIButton *_expandKey;
  BOOL _expanded;  // the candidates spread over the keys
  BOOL _batching;  // a key is being handled: the bar reloads once it is done
  BOOL _gridShown;  // what the views last showed of _expanded
  BOOL _sliding;  // the grid opening or folding
  CGFloat _barHeight, _chipTop;  // by the style, kIOS18StyleKey
  NSLayoutConstraint *_height;
  // How far the bar and the grid are filled: a lone symbol has over a thousand candidates,
  // too many to make at once, so they are made as the view scrolls toward them.
  size_t _barCount, _gridCount;
  CGFloat _barX, _gridX;
  int _gridRow, _gridColumn;
  NSArray<NSArray<PKKeyButton *> *> *_zhuyinRows, *_pinyinRows, *_englishRows, *_symbolRows;
  PKKeyButton *_pageKey, *_modeKey, *_commaKey, *_globeKey, *_spaceKey, *_erKey, *_deleteKey, *_returnKey, *_shiftKey;
  BOOL _english;  // the letters page in place of Zhuyin's
  BOOL _fieldForcedEnglish;  // _english set automatically for a password/email/ASCII field
  BOOL _fieldSavedJapanese;  // _japanese before _fieldForcedEnglish switched to the letters page
  BOOL _japanese;  // 日: kana typed through the Controller, on the letters page (romaji) or Zhuyin's
  BOOL _romanized;  // the pinyin page in place of Zhuyin's, for a romanization
  BOOL _shift;    // the next letter is a capital
  BOOL _symbols;
  NSTimer *_deleteRepeat;
  UIImpactFeedbackGenerator *_haptics;  // nil when off (kHapticsKey)
  NSArray<NSString *> *_customSymbols;  // kCustomSymbolsKey
  UIButton *_hideKey;  // in ⌄'s place when nothing is typed
  // The panel over the whole keyboard, showing _page. The emoji and 顏文字 pages scroll
  // through their sections, which the icons above the bottom row jump to.
  PanelPage _page;
  UIView *_panel;
  UICollectionView *_symbolGrid;
  NSArray<NSString *> *_sectionTitles;
  NSArray<NSArray<NSString *> *> *_sections;
  UIStackView *_categories, *_pageSwitch;
  PKGIFPanel *_gifPanel;
  UIView *_settingsPanel;
  UILabel *_settingsWarning;
  UISegmentedControl *_hapticsControl;
  NSArray<UISwitch *> *_settingSwitches;  // SettingSwitches()' order
  PKKeyButton *_panelBackKey, *_panelDeleteKey;
  std::array<float, KeyOdds::kKeyCount> _logOdds;  // updated asynchronously on _oddsQueue
  std::string _oddsReading;
  std::string _oddsContext;
  BOOL _hasOddsRequest;
  std::atomic<uint64_t> _oddsGeneration;
  dispatch_queue_t _oddsQueue;
  std::vector<PendingCommit> _pendingCommits;
  BOOL _commitDrainScheduled;
  BOOL _drainingCommits;
  NSMutableArray<UIButton *> *_barPool;
  NSMutableArray<UIButton *> *_barCandidates;
  NSMutableArray<UIView *> *_barOtherViews;
  int _lastBarKind;  // 0 other, 1 candidates
  std::vector<std::string> _lastBarRow0;
  int _lastBarSelection;
  std::string _lastBarPageLabel;
  size_t _lastBarCandCount;
  BOOL _lastBarReviewReady;
  BOOL _lastBarExpanded;
  CGFloat _lastBarWidth;
  PKTouchAreasView *_touchAreas;
  PKGlideTrailView *_glideTrail;
  std::vector<std::string> _englishGlideWords;
  NSUInteger _englishGlideInsertedLength;
  NSInteger _englishGlideSelected;
  std::vector<std::string> _nextPredictions;
  BOOL _forceIdleTools;
  TouchMap _cachedTouchMap;
  BOOL _touchMapValid;
  NSSet<PKKeyButton *> *_weighedKeys;  // the Zhuyin keys, which weighedKeyAt: chooses among
}

- (void)loadView {
  self.inputView = [[PKKeyboardView alloc] initWithFrame:CGRectZero inputViewStyle:UIInputViewStyleKeyboard];
  // The system passes touches on fully transparent pixels to the app behind, so a
  // swipe that starts between candidates never arrived.
  self.inputView.backgroundColor = [UIColor colorWithWhite:0 alpha:0.001];
  self.inputView.clipsToBounds = YES;  // the scrolled grid's rows would show in the strip iOS adds above
  self.view = self.inputView;
}

- (void)viewDidLoad {
  [super viewDidLoad];
  _client = std::make_unique<ClientAdapter>();
  _client->owner = self;
  _controller = std::make_unique<ProjectKey::Controller>(SharedEnvironment(), *_client);
  _controller->setDeferredRerank(true);
  _review = std::make_unique<ProjectKey::InPlaceReview>(*_controller, *_client, *SharedEnvironment().settings);
  _controller->setJapaneseMode(false);  // a new keyboard starts in 中, whatever the shared environment last had
  _logOdds.fill(0.0f);
  _oddsGeneration.store(0, std::memory_order_relaxed);
  _oddsQueue = dispatch_queue_create("org.projectkey.ios.keyodds",
                                     dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
  _barPool = [NSMutableArray array];
  _barCandidates = [NSMutableArray array];
  _barOtherViews = [NSMutableArray array];

  _bar = [[UIScrollView alloc] init];
  _grid = [[UIScrollView alloc] init];
  for (UIScrollView *scroll in @[ _bar, _grid ]) {
    scroll.showsHorizontalScrollIndicator = NO;
    scroll.showsVerticalScrollIndicator = NO;
    scroll.delegate = self;
    if (@available(iOS 26.0, *)) {
      // The default edge blur would cover the candidates near the edges.
      scroll.topEdgeEffect.hidden = YES;
      scroll.bottomEdgeEffect.hidden = YES;
      scroll.leftEdgeEffect.hidden = YES;
      scroll.rightEdgeEffect.hidden = YES;
    }
  }
  [self.view addSubview:_bar];
  _keys = [[PKKeysView alloc] init];
  ((PKKeyboardView *)self.view).keys = _keys;
  [self.view addSubview:_keys];

  NSMutableArray *zhuyin = [NSMutableArray array];
  for (const auto &row : kRows) {
    NSMutableArray *keys = [NSMutableArray array];
    for (const KeySpec &spec : row) {
      PKKeyButton *key = [PKKeyButton keyWithTitle:spec.label symbol:nil function:NO];
      key.keys = spec.keys;
      key.hint = spec.hint;
      key.previews = YES;
      [keys addObject:key];
      [_keys addSubview:key];
    }
    [zhuyin addObject:keys];
  }
  _zhuyinRows = zhuyin;

  NSMutableArray *pinyin = [NSMutableArray array];
  for (NSArray<NSString *> *row in PinyinRows()) {
    NSMutableArray *keys = [NSMutableArray array];
    for (NSString *text in row) {
      PKKeyButton *key = [PKKeyButton keyWithTitle:text symbol:nil function:NO];
      key.keys = text;
      key.previews = YES;
      [key addTarget:self action:@selector(typeZhuyin:) forControlEvents:UIControlEventTouchUpInside];
      key.hidden = YES;
      [keys addObject:key];
      [_keys addSubview:key];
    }
    [pinyin addObject:keys];
  }
  _pinyinRows = pinyin;

  NSMutableArray *symbols = [NSMutableArray array];
  for (NSArray<NSString *> *row in SymbolRows()) {
    NSMutableArray *keys = [NSMutableArray array];
    for (NSString *text in row) {
      PKKeyButton *key = [PKKeyButton keyWithTitle:text symbol:nil function:NO];
      key.keys = text;
      key.previews = YES;
      [key addTarget:self action:@selector(typeSymbol:) forControlEvents:UIControlEventTouchUpInside];
      key.hidden = YES;
      [keys addObject:key];
      [_keys addSubview:key];
    }
    [symbols addObject:keys];
  }
  _symbolRows = symbols;

  NSMutableArray *english = [NSMutableArray array];
  for (NSArray<NSString *> *row in EnglishRows()) {
    NSMutableArray *keys = [NSMutableArray array];
    for (NSString *text in row) {
      PKKeyButton *key;
      if (text.length) {
        key = [PKKeyButton keyWithTitle:text symbol:nil function:NO];
        key.keys = text;
        key.previews = YES;
        [key addTarget:self action:@selector(typeLetter:) forControlEvents:UIControlEventTouchUpInside];
      } else {
        key = _shiftKey = [PKKeyButton keyWithTitle:@"" symbol:@"shift" function:YES];
        [key addTarget:self action:@selector(toggleShift) forControlEvents:UIControlEventTouchUpInside];
      }
      key.hidden = YES;
      [keys addObject:key];
      [_keys addSubview:key];
    }
    [english addObject:keys];
  }
  _englishRows = english;

  _pageKey = [PKKeyButton keyWithTitle:@"?123" symbol:nil function:YES];
  [_pageKey addTarget:self action:@selector(switchPage) forControlEvents:UIControlEventTouchUpInside];
  _modeKey = [PKKeyButton keyWithTitle:@"ABC" symbol:nil function:YES];
  [_modeKey addTarget:self action:@selector(switchMode) forControlEvents:UIControlEventTouchUpInside];
  _modeKey.hidden = NO;
  for (PKKeyButton *key in @[ _pageKey, _modeKey ]) {
    key.titleLabel.adjustsFontSizeToFitWidth = YES;  // ㄅㄆㄇ is wider than ?123
    key.titleLabel.minimumScaleFactor = 0.7;
  }
  _commaKey = [PKKeyButton keyWithTitle:@"，" symbol:nil function:YES];
  _commaKey.keys = @"<";  // Shift+, is the full-width comma
  _commaKey.hint = @"。";
  [_commaKey addTarget:self action:@selector(typeComma) forControlEvents:UIControlEventTouchUpInside];
  _globeKey = [PKKeyButton keyWithTitle:@"" symbol:@"globe" function:YES];
  [_globeKey addTarget:self action:@selector(handleInputModeListFromView:withEvent:) forControlEvents:UIControlEventAllTouchEvents];
  _spaceKey = [PKKeyButton keyWithTitle:@"注音" symbol:nil function:NO];
  _spaceKey.titleLabel.font = [UIFont systemFontOfSize:16];
  [_spaceKey addTarget:self action:@selector(typeSpace) forControlEvents:UIControlEventTouchUpInside];
  _erKey = [PKKeyButton keyWithTitle:@"ㄦ" symbol:nil function:NO];
  _erKey.keys = @"-";
  _erKey.previews = YES;
  _deleteKey = [PKKeyButton keyWithTitle:@"" symbol:@"delete.left" function:YES];
  [_deleteKey addTarget:self action:@selector(startDelete) forControlEvents:UIControlEventTouchDown];
  [_deleteKey addTarget:self action:@selector(stopDelete) forControlEvents:UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];
  _returnKey = [PKKeyButton keyWithTitle:@"" symbol:@"return.left" function:YES];
  [_returnKey addTarget:self action:@selector(typeReturn) forControlEvents:UIControlEventTouchUpInside];
  for (PKKeyButton *key in @[ _pageKey, _modeKey, _commaKey, _globeKey, _spaceKey, _erKey, _deleteKey, _returnKey ]) {
    [key addTarget:self action:@selector(click) forControlEvents:UIControlEventTouchDown];
    [_keys addSubview:key];
  }
  for (NSArray<PKKeyButton *> *row in
       [[[_zhuyinRows arrayByAddingObjectsFromArray:_pinyinRows] arrayByAddingObjectsFromArray:_englishRows] arrayByAddingObjectsFromArray:_symbolRows]) {
    for (PKKeyButton *key in row) [key addTarget:self action:@selector(click) forControlEvents:UIControlEventTouchDown];
  }

  [self.view addSubview:_grid];
  _expandKey = [UIButton buttonWithType:UIButtonTypeSystem];
  _expandKey.tintColor = UIColor.labelColor;
  UIView *divider = [[UIView alloc] initWithFrame:CGRectMake(0, 6, 0.5, kChipHeight - 12)];  // between the row and ⌄
  divider.backgroundColor = UIColor.separatorColor;
  [_expandKey addSubview:divider];
  [_expandKey addTarget:self action:@selector(toggleGrid) forControlEvents:UIControlEventTouchUpInside];
  [self.view addSubview:_expandKey];

  _hideKey = [UIButton buttonWithType:UIButtonTypeSystem];
  [_hideKey setImage:[UIImage systemImageNamed:@"keyboard.chevron.compact.down"] forState:UIControlStateNormal];
  _hideKey.tintColor = UIColor.secondaryLabelColor;
  _hideKey.accessibilityLabel = @"隱藏鍵盤";
  [_hideKey addTarget:self action:@selector(hideKeyboard) forControlEvents:UIControlEventTouchUpInside];
  [self.view addSubview:_hideKey];

  // The panel: its page above, and the bottom row where the keys' is: ㄅㄆㄇ, the pages, delete.
  _panel = [[UIView alloc] init];
  _panel.hidden = YES;
  UICollectionViewFlowLayout *layout = [[PKLeftAlignedLayout alloc] init];
  layout.minimumInteritemSpacing = layout.minimumLineSpacing = 0;
  layout.sectionInset = UIEdgeInsetsMake(0, kSideInset, 6, kSideInset);
  _symbolGrid = [[UICollectionView alloc] initWithFrame:CGRectZero collectionViewLayout:layout];
  _symbolGrid.backgroundColor = UIColor.clearColor;
  _symbolGrid.showsVerticalScrollIndicator = NO;
  _symbolGrid.dataSource = self;
  _symbolGrid.delegate = self;
  [_symbolGrid registerClass:PKSymbolCell.class forCellWithReuseIdentifier:@"symbol"];
  [_symbolGrid registerClass:PKSectionHeader.class forSupplementaryViewOfKind:UICollectionElementKindSectionHeader withReuseIdentifier:@"header"];
  if (@available(iOS 26.0, *)) {
    _symbolGrid.topEdgeEffect.hidden = _symbolGrid.bottomEdgeEffect.hidden = YES;
  }
  _categories = [[UIStackView alloc] init];
  _categories.distribution = UIStackViewDistributionFillEqually;

  _gifPanel = [[PKGIFPanel alloc] init];
  __weak PKKeyboardViewController *weakSelf = self;
  _gifPanel.onTap = ^{ [weakSelf click]; };

  _settingsPanel = [self makeSettingsPanel];

  _panelBackKey = [PKKeyButton keyWithTitle:@"ㄅㄆㄇ" symbol:nil function:YES];
  _panelBackKey.titleLabel.adjustsFontSizeToFitWidth = YES;  // as on ?123 and ABC
  _panelBackKey.titleLabel.minimumScaleFactor = 0.7;
  [_panelBackKey addTarget:self action:@selector(closePanel) forControlEvents:UIControlEventTouchUpInside];
  _pageSwitch = [[UIStackView alloc] init];
  _pageSwitch.spacing = 4;
  _pageSwitch.distribution = UIStackViewDistributionFillEqually;
  for (UIButton *page in @[ [self tool:@"face.smiling" title:nil label:@"表情符號" page:PanelPage::kEmoji],
                            [self tool:nil title:@"GIF" label:@"GIF" page:PanelPage::kGIF],
                            [self tool:nil title:@":-)" label:@"顏文字" page:PanelPage::kKaomoji] ]) {
    page.layer.cornerRadius = 15;
    page.layer.cornerCurve = kCACornerCurveContinuous;
    [_pageSwitch addArrangedSubview:page];
  }
  _panelDeleteKey = [PKKeyButton keyWithTitle:@"" symbol:@"delete.left" function:YES];
  [_panelDeleteKey addTarget:self action:@selector(click) forControlEvents:UIControlEventTouchDown];
  [_panelDeleteKey addTarget:self action:@selector(startDelete) forControlEvents:UIControlEventTouchDown];
  [_panelDeleteKey addTarget:self action:@selector(stopDelete) forControlEvents:UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];
  for (UIView *view in @[ _symbolGrid, _categories, _gifPanel, _settingsPanel, _panelBackKey, _pageSwitch, _panelDeleteKey ]) {
    [_panel addSubview:view];
  }
  [self.view addSubview:_panel];

  // The system takes the keyboard's height from what its content needs, not from a
  // constraint on the view itself, so an invisible column asks for it (applyStyle).
  UIView *strut = [[UIView alloc] init];
  strut.translatesAutoresizingMaskIntoConstraints = NO;
  strut.userInteractionEnabled = NO;
  [self.view insertSubview:strut atIndex:0];
  _height = [strut.heightAnchor constraintEqualToConstant:0];
  _height.priority = UILayoutPriorityRequired - 1;  // a height the system insists on still wins
  [self applyStyle];
  [NSLayoutConstraint activateConstraints:@[
    _height, [strut.topAnchor constraintEqualToAnchor:self.view.topAnchor],
    [strut.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    [strut.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor], [strut.widthAnchor constraintEqualToConstant:0]
  ]];

  _englishGlideInsertedLength = 0;
  _englishGlideSelected = 0;
  _forceIdleTools = NO;
  _glideTrail = [[PKGlideTrailView alloc] init];
  [_keys addSubview:_glideTrail];
  EnsureSharedPreview(_keys);
  NSMutableSet *weighed = [NSMutableSet setWithObject:_erKey];
  for (NSArray<PKKeyButton *> *row in _zhuyinRows) [weighed addObjectsFromArray:row];
  _weighedKeys = weighed;
  gKeyAt = ^PKKeyButton *(CGPoint point) {
    return [weakSelf weighedKeyAt:point];
  };
  gCommitPreview = ^(PKKeyButton *key, CGPoint point) {
    [weakSelf enqueuePreviewCommit:key atPoint:point];
  };
  gLongPressHandler = ^(PKKeyButton *key) {
    [weakSelf handleLongPressForKey:key];
  };
  gCanGlide = ^BOOL {
    PKKeyboardViewController *strong = weakSelf;
    return strong && !strong->_symbols && !strong->_japanese && strong->_page == PanelPage::kNone && !strong->_expanded;
  };
  gGlideUpdate = ^(const std::vector<ProjectKey::GlidePoint> &points) {
    PKKeyboardViewController *strong = weakSelf;
    if (strong) [strong->_glideTrail updateWithPoints:points];
  };
  gGlideCommit = ^(const std::vector<ProjectKey::GlidePoint> &points) {
    [weakSelf commitGlidePoints:points];
  };
  gGlideCancel = ^{
    PKKeyboardViewController *strong = weakSelf;
    if (strong) [strong->_glideTrail fadeOutAndClear];
  };
  if (kShowsTouchAreas) {
    _touchAreas = [[PKTouchAreasView alloc] init];
    _touchAreas.touchMap = ^TouchMap {
      return weakSelf ? [weakSelf touchMap] : TouchMap();
    };
    [_keys addSubview:_touchAreas];
  }

  [self reloadCandidates];
  [self showGridAnimated:NO];  // folded
}

- (void)viewDidAppear:(BOOL)animated {
  [super viewDidAppear:animated];
  [self updateKeyOdds];  // after the keyboard shows: reading the syllables takes a moment the first time
}

static ProjectKey::FieldKind FieldKindOfProxy(id<UITextDocumentProxy> proxy) {
  if (!proxy) return ProjectKey::FieldKind::kNormal;
  if ([proxy respondsToSelector:@selector(isSecureTextEntry)] && proxy.isSecureTextEntry) {
    return ProjectKey::FieldKind::kPassword;
  }
  if ([proxy respondsToSelector:@selector(keyboardType)]) {
    UIKeyboardType type = proxy.keyboardType;
    if (type == UIKeyboardTypeEmailAddress || type == UIKeyboardTypeASCIICapable ||
        type == UIKeyboardTypeASCIICapableNumberPad || type == UIKeyboardTypeURL ||
        type == UIKeyboardTypeNumberPad || type == UIKeyboardTypePhonePad || type == UIKeyboardTypeDecimalPad) {
      return ProjectKey::FieldKind::kLatin;
    }
  }
  return ProjectKey::FieldKind::kNormal;
}

- (void)syncFieldKind {
  if (!_controller) return;
  ProjectKey::FieldKind kind = FieldKindOfProxy(self.textDocumentProxy);
  if (kind == _controller->fieldKind()) return;
  _controller->setPersonalEnabled(kind != ProjectKey::FieldKind::kPassword);
  _controller->setFieldKind(kind);
  if (kind != ProjectKey::FieldKind::kNormal) {
    if (!_english) {
      _fieldForcedEnglish = YES;
      _fieldSavedJapanese = _japanese;
    }
    _english = YES;
    _japanese = NO;
    _symbols = NO;
    [self updatePage];
  } else if (_fieldForcedEnglish) {
    _fieldForcedEnglish = NO;
    _english = NO;
    if (_fieldSavedJapanese && [self japaneseSetting]) {
      _japanese = YES;
    } else {
      _japanese = NO;
      if (_fieldSavedJapanese) _controller->setJapaneseMode(false);
    }
    _fieldSavedJapanese = NO;
    [self updatePage];
  }
}

- (void)viewWillAppear:(BOOL)animated {
  [super viewWillAppear:animated];
  [self syncFieldKind];
  if (_client) _client->invalidateBeforeCaret();
  _hasOddsRequest = NO;
  _lastBarKind = 0;
  NSInteger request = [SharedDefaults() integerForKey:kClearChoicesRequestKey];
  if (request != [NSUserDefaults.standardUserDefaults integerForKey:kClearedChoicesKey]) {
    ProjectKey::ClearChoices(SharedEnvironment(), /*clearStats=*/false);
    [NSUserDefaults.standardUserDefaults setInteger:request forKey:kClearedChoicesKey];
  }
  NSUserDefaults *defaults = SharedDefaults();
  gShowsPreview = [defaults objectForKey:kCharacterPreviewKey] ? [defaults boolForKey:kCharacterPreviewKey] : YES;
  gGlideEnabled = [defaults objectForKey:kGlideTypingKey] ? [defaults boolForKey:kGlideTypingKey] : YES;
  _forceIdleTools = NO;
  [self clearEnglishGlide];
  [self applyHaptics:[defaults objectForKey:kHapticsKey] ? [defaults integerForKey:kHapticsKey] : 1];
  _customSymbols = Lines(kCustomSymbolsKey, kDefaultCustomSymbols);
  _romanized = ProjectKey::RomanizationOf(ProjectKey::KeyboardLayoutInUse(SharedEnvironment())) !=
               ProjectKey::Romanization::kNone;
  if (_japanese && ![self japaneseSetting]) {  // 日 turned off in the app
    _controller->setJapaneseMode(false);
    _japanese = NO;
  }
  [self updatePage];
  [self applyStyle];
  [self.view setNeedsLayout];
  [self reloadCandidates];
}

- (void)updateKeyOdds {
  if (!self.viewIfLoaded.window || _romanized || _english || _japanese || _symbols) return;
  std::string reading = _controller->typingReading();
  std::string context = _client ? (_client->cachedBeforeCaret + _client->marked) : "";
  if (_hasOddsRequest && reading == _oddsReading && context == _oddsContext) return;
  _hasOddsRequest = YES;
  _oddsReading = reading;
  _oddsContext = context;
  const uint64_t generation = _oddsGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
  __weak PKKeyboardViewController *weakSelf = self;
  dispatch_async(_oddsQueue, ^{
    PKKeyboardViewController *strong = weakSelf;
    if (!strong || strong->_oddsGeneration.load(std::memory_order_acquire) != generation) return;
    os_log_t log = KeyboardLog();
    os_signpost_id_t spid = os_signpost_id_generate(log);
    os_signpost_interval_begin(log, spid, "KeyOddsAsync");
    ProjectKey::Environment &env = SharedEnvironment();
    const std::array<float, KeyOdds::kKeyCount> result =
        SharedKeyOddsWithEnv(nullptr).logOddsAfter(reading, context, env.chars.get());
    os_signpost_interval_end(log, spid, "KeyOddsAsync");
    if (strong->_oddsGeneration.load(std::memory_order_acquire) != generation) return;
    dispatch_async(dispatch_get_main_queue(), ^{
      PKKeyboardViewController *mainSelf = weakSelf;
      if (!mainSelf || mainSelf->_oddsGeneration.load(std::memory_order_acquire) != generation) return;
      mainSelf->_logOdds = result;
      mainSelf->_cachedTouchMap.logOdds = result;
      if (kShowsTouchAreas) [mainSelf->_touchAreas setNeedsDisplay];
    });
  });
}

- (TouchMap)rebuildTouchMapGeometry {
  TouchMap map;
  map.logOdds = _logOdds;
  if (_english || _japanese || _symbols || _romanized || _keys.hidden) {
    _cachedTouchMap = map;
    _touchMapValid = YES;
    return _cachedTouchMap;
  }
  CGRect first = _zhuyinRows[0][0].frame, below = _zhuyinRows[1][0].frame;
  CGFloat width = CGRectGetWidth(first), height = CGRectGetHeight(first);
  CGFloat pitchY = CGRectGetMinY(below) - CGRectGetMinY(first);
  if (width <= 0 || pitchY <= height) {
    _cachedTouchMap = map;
    _touchMapValid = NO;
    return map;  // not laid out yet
  }
  map.left = CGRectGetMinX(first) - kKeyGap / 2;
  map.rowTop = CGRectGetMinY(first) - (pitchY - height) / 2;
  map.top = map.rowTop;
  map.pitchX = width + kKeyGap;
  map.pitchY = pitchY;
  map.reachX = kKeyGap / 2 + TouchMap::kReach * width;
  map.reachY = (pitchY - height) / 2 + TouchMap::kReach * height;
  for (UIView *view in _keys.subviews) {
    if ([view isKindOfClass:PKKeyButton.class] && !view.hidden && ![_weighedKeys containsObject:(PKKeyButton *)view]) {
      map.others.push_back(view.frame);
    }
  }
  size_t idx = 0;
  for (NSArray<PKKeyButton *> *row in _zhuyinRows) {
    for (PKKeyButton *key in row) {
      map.keys[idx] = key;
      map.frames[idx] = key.frame;
      std::string k = Std(key.keys);
      map.keyChars[idx] = k.empty() ? 0 : k[0];
      ++idx;
    }
  }
  map.keys[40] = _erKey;
  map.frames[40] = _erKey.frame;
  std::string erKey = Std(_erKey.keys);
  map.keyChars[40] = erKey.empty() ? 0 : erKey[0];
  map.hasKeys = true;
  _cachedTouchMap = map;
  _touchMapValid = YES;
  return _cachedTouchMap;
}

- (TouchMap)touchMap {
  if (!_touchMapValid) return [self rebuildTouchMapGeometry];
  return _cachedTouchMap;
}

- (PKKeyButton *)weighedKeyAt:(CGPoint)point {
  if (_english || _japanese || _symbols || _romanized || _keys.hidden) return nil;
  if (!_touchMapValid) [self rebuildTouchMapGeometry];
  int index = _cachedTouchMap.indexAt(point);
  return (index < 0 || static_cast<size_t>(index) >= KeyOdds::kKeyCount) ? nil : _cachedTouchMap.keys[static_cast<size_t>(index)];
}

- (void)applyStyle {
  BOOL ios18 = [SharedDefaults() boolForKey:kIOS18StyleKey];
  _barHeight = ios18 ? kShortBarHeight : kBarHeight;
  _chipTop = ios18 ? (kShortBarHeight + kTopInset - kChipHeight) / 2 : 0;
  _height.constant = _barHeight + kTopInset + (5 - kRowGapShare) * kKeyHeight / (1 - kRowGapShare) + kBottomInset;
}

- (void)viewWillDisappear:(BOOL)animated {
  [super viewWillDisappear:animated];
  CancelLongPressTimer();
  gGlideActive = NO;
  gGlidePathLength = 0.0;
  gGlidePoints.clear();
  [_glideTrail fadeOutAndClear];
  [self clearEnglishGlide];
  if (gHeld) {
    PKKeyButton *target = gHeld.tracked ?: gHeld;
    gHeld = nil;
    [target pressUp];
  }
  [self drainPendingCommits];
  [self stopDelete];
  _controller->dropRefine();
  _controller->deactivate();
  [self showPanel:PanelPage::kNone];
  ProjectKey::ReleaseModelPages(SharedEnvironment());
  ProjectKey::FileReads::DropCache();
}

- (void)didReceiveMemoryWarning {
  [super didReceiveMemoryWarning];
  _controller->dropRefine();
  ProjectKey::ReleaseModelPages(SharedEnvironment());
  ProjectKey::FileReads::DropCache();
  [_barPool removeAllObjects];
}

- (void)selectionDidChange:(id<UITextInput>)textInput {
  [super selectionDidChange:textInput];
  if (_client && !_client->inProxyWrite && !_controller->isComposing()) {
    _client->invalidateBeforeCaret();
    _forceIdleTools = NO;
    [self reloadCandidates];
  }
}

- (void)textDidChange:(id<UITextInput>)textInput {
  [super textDidChange:textInput];
  [self syncFieldKind];
  if (_client && !_client->inProxyWrite && !_controller->isComposing()) {
    _client->invalidateBeforeCaret();
    _forceIdleTools = NO;
    [self reloadCandidates];
  }
  [self updateReturnKey];
}

- (void)viewDidLayoutSubviews {
  [super viewDidLayoutSubviews];
  // Moving the grid asks for layout, which would set the grid's frame back mid-slide;
  // the slide lays out again when it ends.
  if (_sliding) return;
  _touchMapValid = NO;
  CGFloat width = CGRectGetWidth(self.view.bounds);
  CGFloat unit = (width - 2 * kSideInset - 9 * kKeyGap) / 10;
  // Rows share the height the system gave, which can differ from the one asked for.
  CGFloat pitch = (CGRectGetHeight(self.view.bounds) - _barHeight - kTopInset - kBottomInset) / (5 - kRowGapShare);
  CGFloat rowGap = round(pitch * kRowGapShare), keyHeight = pitch - rowGap;
  _bar.frame = CGRectMake(0, 0, width - kExpandWidth, _barHeight);
  _expandKey.frame = _hideKey.frame = CGRectMake(width - kExpandWidth, _chipTop, kExpandWidth, kChipHeight);
  _grid.frame = _keys.frame = self.view.bounds;
  if (_expanded) [self reloadCandidates];
  CGFloat y = _barHeight + kTopInset;
  for (NSUInteger r = 0; r < 4; r++) {
    for (NSUInteger c = 0; c < 10; c++) {
      CGRect frame = CGRectMake(kSideInset + c * (unit + kKeyGap), y, unit, keyHeight);
      _zhuyinRows[r][c].frame = frame;
      _pinyinRows[r][c].frame = frame;
      _englishRows[r][c].frame = frame;
      _symbolRows[r][c].frame = frame;
    }
    y += pitch;
  }
  // Bottom row in key widths; the space bar takes what is left.
  BOOL globe = self.needsInputModeSwitchKey;
  _globeKey.hidden = !globe;
  NSMutableArray<PKKeyButton *> *bottom = [(globe ? @[ _pageKey, _commaKey, _globeKey, _spaceKey, _erKey, _deleteKey, _returnKey ]
                                                : @[ _pageKey, _commaKey, _spaceKey, _erKey, _deleteKey, _returnKey ]) mutableCopy];
  if (!_modeKey.hidden) [bottom insertObject:_modeKey atIndex:1];  // あ or ㄅㄆㄇ, beside ?123
  NSDictionary<NSValue *, NSNumber *> *wide = @{[NSValue valueWithNonretainedObject:_pageKey] : @1.4,
                                                [NSValue valueWithNonretainedObject:_deleteKey] : @1.4,
                                                [NSValue valueWithNonretainedObject:_returnKey] : @1.4};
  CGFloat fixed = 0;
  for (PKKeyButton *key in bottom) {
    if (key != _spaceKey) fixed += unit * ([wide[[NSValue valueWithNonretainedObject:key]] doubleValue] ?: 1);
  }
  CGFloat space = width - 2 * kSideInset - fixed - (bottom.count - 1) * kKeyGap;
  CGFloat x = kSideInset;
  for (PKKeyButton *key in bottom) {
    CGFloat w = key == _spaceKey ? space : unit * ([wide[[NSValue valueWithNonretainedObject:key]] doubleValue] ?: 1);
    key.frame = CGRectMake(x, y, w, keyHeight);
    x += w + kKeyGap;
  }
  _touchAreas.frame = _keys.bounds;
  [_touchAreas setNeedsDisplay];
  _glideTrail.frame = _keys.bounds;
  gGlideThreshold = (unit + kKeyGap) * 1.3;
  // The panel's bottom row stands where the keys' does: ㄅㄆㄇ, the tabs, delete.
  _panel.frame = self.view.bounds;
  CGFloat side = unit * 1.4, pageTop = y - rowGap;  // the pages end above the bottom row
  _panelBackKey.frame = CGRectMake(kSideInset, y, side, keyHeight);
  _panelDeleteKey.frame = CGRectMake(width - kSideInset - side, y, side, keyHeight);
  CGFloat switchWidth = 3 * 56 + 2 * 4, switchHeight = MIN(keyHeight, 30);
  _pageSwitch.frame = CGRectMake((width - switchWidth) / 2, y + (keyHeight - switchHeight) / 2, switchWidth, switchHeight);
  CGFloat categories = MIN(width - 2 * kSideInset, _categories.arrangedSubviews.count * 48.0);  // 顏文字 has two
  _categories.frame = CGRectMake(kSideInset, pageTop - 32, categories, 32);
  _symbolGrid.frame = CGRectMake(0, kTopInset, width, CGRectGetMinY(_categories.frame) - kTopInset);
  [_symbolGrid.collectionViewLayout invalidateLayout];
  _gifPanel.frame = CGRectMake(0, kTopInset, width, pageTop - kTopInset);
  _settingsPanel.frame = CGRectMake(0, kTopInset, width, pageTop - kTopInset);
  [self rebuildTouchMapGeometry];
  [self updateReturnKey];
}

#pragma mark - Keys

- (void)enqueuePreviewCommit:(PKKeyButton *)key atPoint:(CGPoint)point {
  if (!key) return;
  _pendingCommits.push_back({key, point});
  if (_commitDrainScheduled) return;
  _commitDrainScheduled = YES;
  __weak PKKeyboardViewController *weakSelf = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    [weakSelf drainPendingCommits];
  });
}

- (void)drainPendingCommits {
  if (_drainingCommits) return;
  _commitDrainScheduled = NO;
  if (_pendingCommits.empty()) return;
  _drainingCommits = YES;
  std::vector<PendingCommit> queue;
  queue.swap(_pendingCommits);
  for (const PendingCommit &item : queue) {
    PKKeyButton *key = item.button;
    if (!key) continue;
    if (key == _erKey) {
      [self typeErAtPoint:item.point];
    } else if ([_weighedKeys containsObject:key]) {
      [self typeZhuyin:key atPoint:item.point];
    } else {
      [key sendActionsForControlEvents:UIControlEventTouchUpInside];
    }
  }
  _drainingCommits = NO;
  if (!_pendingCommits.empty() && !_commitDrainScheduled) {
    _commitDrainScheduled = YES;
    __weak PKKeyboardViewController *weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
      [weakSelf drainPendingCommits];
    });
  }
}

- (void)click {
  [UIDevice.currentDevice playInputClick];
  [_haptics impactOccurred];
  [_haptics prepare];  // keeps the next one prompt
}

- (BOOL)hasCandidates {
  const auto &panel = _controller->panel();
  return panel && !panel->rows.empty();
}

- (int)activeCandidateRow:(const ProjectKey::PanelContent &)panel {
  if (panel.rows.empty()) return -1;
  if (panel.selectedRow >= 0 && static_cast<size_t>(panel.selectedRow) < panel.rows.size()) return panel.selectedRow;
  return 0;
}

// A key takes the engine through several compositions; the app and the bar get only the last.
- (void)batch:(void (^)(void))work {
  _batching = YES;
  _client->deferring = true;
  work();
  _client->deferring = false;
  _batching = NO;
  _client->flush();
  [self reloadCandidates];
}

- (void)send:(const ProjectKey::KeyEvent &)event {
  [self clearEnglishGlide];
  _forceIdleTools = NO;
  os_log_t log = KeyboardLog();
  os_signpost_id_t spid = os_signpost_id_generate(log);
  os_signpost_interval_begin(log, spid, "KeyCommitEngine");
  [self batch:^{
    // The review's candidates are tapped here: the keys that number them on a keyboard type Zhuyin.
    if (event.key == Key::kCharacter) self->_controller->finishReview(false);
    if (!self->_review->handleKey(event)) {
      self->_client->flush();
      ClientAdapter::ProxyWriteGuard write(self->_client->inProxyWrite);
      switch (event.key) {
        case Key::kSpace:
          [self.textDocumentProxy insertText:@" "];
          self->_client->appendBeforeCaret(" ");
          break;
        case Key::kReturn:
          [self.textDocumentProxy insertText:@"\n"];
          self->_client->appendBeforeCaret("\n");
          break;
        case Key::kBackspace:
          [self.textDocumentProxy deleteBackward];
          self->_client->invalidateBeforeCaret();
          break;
        default:
          [self.textDocumentProxy insertText:String(event.characters)];
          self->_client->appendBeforeCaret(event.characters);
          break;
      }
    }
  }];
  os_signpost_interval_end(log, spid, "KeyCommitEngine");
  ReleasePagesWhenIdle();
  if (_controller->canRefine()) {
    const size_t avail = AvailableMemoryBytes();
    if (avail == 0 || avail >= 18u * 1024u * 1024u) {
      __weak PKKeyboardViewController *weakSelf = self;
      dispatch_async(dispatch_get_main_queue(), ^{
        PKKeyboardViewController *strong = weakSelf;
        if (!strong) return;
        const size_t nowAvail = AvailableMemoryBytes();
        if (nowAvail != 0 && nowAvail < 18u * 1024u * 1024u) return;
        if (strong->_controller->canRefine()) strong->_controller->refine();
      });
    }
  }
}

- (void)typeZhuyin:(PKKeyButton *)key {
  [self send:Press(Std(key.keys))];
}

- (void)typeZhuyin:(PKKeyButton *)key atPoint:(CGPoint)point {
  ProjectKey::KeyEvent event = Press(Std(key.keys));
  if (!_romanized && !_english && !_japanese && !_symbols) {
    if (!_touchMapValid) [self rebuildTouchMapGeometry];
    const TouchHit hit = _cachedTouchMap.hitAt(point);
    if (hit.primary >= 0 && _cachedTouchMap.keys[static_cast<size_t>(hit.primary)] == key && hit.alternate >= 0) {
      event.altKey = _cachedTouchMap.keyChars[static_cast<size_t>(hit.alternate)];
      event.altPenalty = hit.altPenalty;
    }
  }
  [self send:event];
}

- (void)typeComma {
  [self drainPendingCommits];
  if (_english) {
    [self typeText:@","];
  } else if (_romanized || [self letters]) {
    [self send:Press(",")];  // the pinyin punctuation's Shift+, is 〈
  } else {
    [self send:Press("<", Key::kCharacter, true)];
  }
}

- (void)typeErAtPoint:(CGPoint)point {
  if (_english) {
    [self typeText:@"."];
  } else if (_japanese) {
    [self send:Press("-")];  // ー: romaji's -, and 大千's ㄦ key
  } else if (_romanized) {
    [self send:Press(".")];  // 。
  } else {
    [self typeZhuyin:_erKey atPoint:point];
  }
}

- (void)typeLetter:(PKKeyButton *)key {
  if (_japanese) {  // romaji, as a hardware keyboard's keys
    [self send:Press(Std(key.keys))];
    return;
  }
  [self typeText:_shift ? key.keys.uppercaseString : key.keys];
  if (_shift) [self toggleShift];
}

- (void)toggleShift {
  [self drainPendingCommits];
  _shift = !_shift;
  [self updatePage];
}

// Space applies 1st tone while a syllable can take it; otherwise confirms the highlighted candidate.
- (void)typeSpace {
  [self drainPendingCommits];
  if (_controller->reviewing()) {
    [self pressReview:Press("", Key::kReturn)];
    return;
  }
  _expanded = NO;
  if ([self hasCandidates] && !_controller->isTypingSyllable()) {
    int index = static_cast<int>([self selectedCandidate]);
    [self batch:^{ self->_review->chooseAndCommit(index); }];
    return;
  }
  [self send:Press(" ", Key::kSpace)];
}

- (void)typeReturn {
  [self drainPendingCommits];
  [self send:Press("", Key::kReturn)];
}

- (void)typeSymbol:(PKKeyButton *)key {
  [self typeText:key.keys];
}

- (void)clearEnglishGlide {
  _englishGlideWords.clear();
  _englishGlideInsertedLength = 0;
  _englishGlideSelected = 0;
}

- (void)commitGlidePoints:(const std::vector<ProjectKey::GlidePoint> &)points {
  [_glideTrail fadeOutAndClear];
  [self drainPendingCommits];
  if (points.size() < 2 || _symbols || _japanese || _page != PanelPage::kNone) return;

  std::vector<ProjectKey::GlideKey> layoutKeys;
  auto addButton = [&](PKKeyButton *key, BOOL lettersOnly, BOOL allowSemicolon) {
    if (!key || key.hidden || !key.keys.length) return;
    std::string k = Std(key.keys);
    if (k.size() != 1) return;
    char ch = k[0];
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    if (lettersOnly) {
      const bool ok = (ch >= 'a' && ch <= 'z') || (allowSemicolon && ch == ';');
      if (!ok) return;
    }
    CGRect f = key.frame;
    layoutKeys.push_back({ch, static_cast<float>(CGRectGetMidX(f)), static_cast<float>(CGRectGetMidY(f)),
                          static_cast<float>(CGRectGetWidth(f)), static_cast<float>(CGRectGetHeight(f))});
  };

  auto &decoder = SharedGlideDecoderWithEnv(nullptr);
  if (_english) {
    for (NSArray<PKKeyButton *> *row in _englishRows) {
      for (PKKeyButton *key in row) addButton(key, YES, NO);
    }
    auto results = decoder.decodeEnglish(points, layoutKeys, 5);
    if (results.empty()) return;
    [_haptics impactOccurred];
    [_haptics prepare];

    BOOL capitalize = _shift;
    if (_shift) {
      _shift = NO;
      [self updatePage];
    }
    std::vector<std::string> words;
    words.reserve(results.size());
    for (const auto &cand : results) {
      std::string w = cand.text;
      if (capitalize && !w.empty() && w[0] >= 'a' && w[0] <= 'z') {
        w[0] = static_cast<char>(w[0] - 'a' + 'A');
      }
      words.push_back(std::move(w));
    }
    std::string before = _client->textBeforeCaret();
    BOOL needSpace = NO;
    if (!before.empty()) {
      unsigned char last = static_cast<unsigned char>(before.back());
      needSpace = std::isalnum(last) || last == ',' || last == '.' || last == '!' || last == '?' ||
                  last == ';' || last == ':' || last == ')' || last == ']';
    }
    std::string insertion = (needSpace ? " " : "") + words.front();
    NSString *nsWord = String(words.front());
    NSString *nsInsert = String(insertion);
    {
      ClientAdapter::ProxyWriteGuard write(_client->inProxyWrite);
      [self.textDocumentProxy insertText:nsInsert];
      _client->appendBeforeCaret(insertion);
    }
    _englishGlideWords = std::move(words);
    _englishGlideInsertedLength = nsWord.length;
    _englishGlideSelected = 0;
    [self reloadCandidates];
    return;
  }

  BOOL abbreviated = SharedEnvironment().settings->flag(ProjectKey::Setting::kAbbreviated);
  std::vector<ProjectKey::GlideCandidate> results;
  if (_romanized) {
    for (NSArray<PKKeyButton *> *row in _pinyinRows) {
      for (PKKeyButton *key in row) addButton(key, YES, YES);
    }
    ProjectKey::Romanization rom = ProjectKey::RomanizationOf(ProjectKey::KeyboardLayoutInUse(SharedEnvironment()));
    results = decoder.decodePinyin(points, layoutKeys, rom, abbreviated, 3);
  } else {
    for (NSArray<PKKeyButton *> *row in _zhuyinRows) {
      for (PKKeyButton *key in row) addButton(key, NO, NO);
    }
    addButton(_erKey, NO, NO);
    std::string context = _client ? (_client->cachedBeforeCaret + _client->marked) : "";
    results = decoder.decodeZhuyin(points, layoutKeys, abbreviated, context, 3);
  }
  if (results.empty()) return;
  [_haptics impactOccurred];
  [_haptics prepare];

  const std::string seq = results.front().text;
  [self clearEnglishGlide];
  _forceIdleTools = NO;
  [self batch:^{
    self->_controller->finishReview(false);
    for (char ch : seq) {
      ProjectKey::KeyEvent event = Press(std::string(1, ch));
      if (!self->_review->handleKey(event)) {
        self->_client->flush();
        ClientAdapter::ProxyWriteGuard write(self->_client->inProxyWrite);
        [self.textDocumentProxy insertText:String(event.characters)];
        self->_client->appendBeforeCaret(event.characters);
      }
    }
  }];
  ReleasePagesWhenIdle();
  if (_controller->canRefine()) {
    const size_t avail = AvailableMemoryBytes();
    if (avail == 0 || avail >= 18u * 1024u * 1024u) {
      __weak PKKeyboardViewController *weakSelf = self;
      dispatch_async(dispatch_get_main_queue(), ^{
        PKKeyboardViewController *strong = weakSelf;
        if (!strong) return;
        const size_t nowAvail = AvailableMemoryBytes();
        if (nowAvail != 0 && nowAvail < 18u * 1024u * 1024u) return;
        if (strong->_controller->canRefine()) strong->_controller->refine();
      });
    }
  }
}

// Text as it is, after what is composed.
- (void)typeText:(NSString *)text {
  [self drainPendingCommits];
  [self clearEnglishGlide];
  _controller->deactivate();
  {
    ClientAdapter::ProxyWriteGuard write(_client->inProxyWrite);
    [self.textDocumentProxy insertText:text];
    _client->appendBeforeCaret(Std(text));
  }
  [self reloadCandidates];
}

// A long press types the key's small label as it is, after what is composed.
- (void)handleLongPressForKey:(PKKeyButton *)key {
  [self drainPendingCommits];
  if (key == _commaKey && !_english) {
    [self send:_romanized || [self letters] ? Press(".") : Press(">", Key::kCharacter, true)];  // 。: Shift+. in Zhuyin's punctuation, . in pinyin's and romaji's
    return;
  }
  [self typeText:key.hint];
}

- (void)startDelete {
  [self drainPendingCommits];
  [self stopDelete];
  [self deleteOnce];
  __weak PKKeyboardViewController *weakSelf = self;
  _deleteRepeat = [NSTimer scheduledTimerWithTimeInterval:0.45 repeats:NO block:^(NSTimer *) {
    PKKeyboardViewController *strong = weakSelf;
    if (!strong) return;
    strong->_deleteRepeat = [NSTimer scheduledTimerWithTimeInterval:0.08 repeats:YES block:^(NSTimer *timer) {
      PKKeyboardViewController *inner = weakSelf;
      if (!inner) {
        [timer invalidate];
        return;
      }
      if (inner->_controller->isComposing() || inner.textDocumentProxy.hasText) {
        [inner click];
      }
      [inner deleteOnce];
    }];
  }];
}

- (void)deleteOnce {
  [self send:Press("", Key::kBackspace)];
}

- (void)stopDelete {
  [_deleteRepeat invalidate];
  _deleteRepeat = nil;
}

- (void)switchPage {
  [self drainPendingCommits];
  [self clearEnglishGlide];
  _forceIdleTools = NO;
  _controller->deactivate();
  _symbols = !_symbols;
  [self updatePage];
  [self reloadCandidates];
}

// Setting::kJapanese as this keyboard types it: 1 romaji on the letters page, 2 Zhuyin on 大千's; 0 when off,
// or Zhuyin while the keyboard shows pinyin.
- (int)japaneseSetting {
  int japanese = SharedEnvironment().settings->get(ProjectKey::Setting::kJapanese);
  return japanese == 1 || (japanese == 2 && !_romanized) ? japanese : 0;
}

// The letters page shows: for English, or for 日's romaji.
- (BOOL)letters {
  return _english || (_japanese && [self japaneseSetting] == 1);
}

// Cycles 中 ↔ ABC (or 中 → 日 → ABC → 中 when Japanese is enabled).
- (void)switchMode {
  if (_controller && _controller->fieldKind() == ProjectKey::FieldKind::kPassword) return;
  [self drainPendingCommits];
  [self clearEnglishGlide];
  _forceIdleTools = NO;
  _fieldForcedEnglish = NO;
  _fieldSavedJapanese = NO;
  if (_english && _controller && _controller->fieldKind() == ProjectKey::FieldKind::kLatin && _controller->fieldDirect()) {
    _controller->toggleMode();
  }
  if ([self japaneseSetting]) {
    if (!_japanese && !_english) {
      _controller->deactivate();
      if (_controller->setJapaneseMode(true)) {
        _japanese = YES;
      } else {
        _english = YES;
      }
    } else if (_japanese) {
      _controller->setJapaneseMode(false);
      _japanese = NO;
      _english = YES;
    } else {
      _controller->deactivate();
      _controller->setJapaneseMode(false);
      _english = NO;
    }
    _symbols = _shift = NO;
    [self updatePage];
    [self reloadCandidates];
    return;
  }
  _controller->deactivate();
  _controller->setJapaneseMode(false);
  _english = !_english;
  _symbols = _shift = NO;
  [self updatePage];
  [self reloadCandidates];
}

- (void)updatePage {
  _touchMapValid = NO;
  BOOL letters = [self letters];
  for (NSArray<PKKeyButton *> *row in _zhuyinRows) for (PKKeyButton *key in row) key.hidden = _symbols || letters || _romanized;
  for (NSArray<PKKeyButton *> *row in _pinyinRows) for (PKKeyButton *key in row) key.hidden = _symbols || letters || !_romanized;
  for (NSArray<PKKeyButton *> *row in _englishRows) {
    for (PKKeyButton *key in row) {
      key.hidden = _symbols || !letters;
      if (key.keys) [key setTitle:_shift && _english ? key.keys.uppercaseString : key.keys forState:UIControlStateNormal];
    }
  }
  for (NSArray<PKKeyButton *> *row in _symbolRows) for (PKKeyButton *key in row) key.hidden = !_symbols;
  _touchAreas.hidden = _symbols || letters || _romanized || _japanese;
  _modeKey.hidden = NO;
  UIImageSymbolConfiguration *style = [_shiftKey imageForState:UIControlStateNormal].symbolConfiguration;
  [_shiftKey setImage:[UIImage systemImageNamed:_shift ? @"shift.fill" : @"shift" withConfiguration:style] forState:UIControlStateNormal];
  NSString *chinese = _romanized ? @"拼音" : @"ㄅㄆㄇ";
  NSString *typing = _english ? @"ABC" : _japanese ? @"あ" : chinese;
  [_pageKey setTitle:_symbols ? typing : @"?123" forState:UIControlStateNormal];
  NSString *nextMode = _english ? chinese : (_japanese ? @"ABC" : ([self japaneseSetting] ? @"あ" : @"ABC"));
  [_modeKey setTitle:nextMode forState:UIControlStateNormal];
  [_panelBackKey setTitle:_japanese ? @"あ" : chinese forState:UIControlStateNormal];
  [_commaKey setTitle:_english ? @"," : _japanese ? @"、" : @"，" forState:UIControlStateNormal];
  _commaKey.hint = _english ? @";" : @"。";
  [_erKey setTitle:_english ? @"." : _japanese ? @"ー" : _romanized ? @"。" : @"ㄦ" forState:UIControlStateNormal];
  [_spaceKey setTitle:_english ? @"English" : _japanese ? @"日文" : _romanized ? @"拼音" : @"注音" forState:UIControlStateNormal];
  [self rebuildTouchMapGeometry];
}

- (void)updateReturnKey {
  // Like the system keyboard: the app's own return label, blue when it is an action.
  UIReturnKeyType type = self.textDocumentProxy.returnKeyType;
  BOOL action = type != UIReturnKeyDefault && !_controller->isComposing();
  _returnKey.backgroundColor = action ? UIColor.systemBlueColor : KeyColor(YES);
  _returnKey.tintColor = action ? UIColor.whiteColor : UIColor.labelColor;
}

#pragma mark - Candidates

// Where the candidate the Controller selects is among all of them; they are distinct, so it is found by its text.
- (size_t)selectedCandidate {
  const auto &panel = _controller->panel();
  const auto &candidates = _controller->candidates();
  if (!panel || candidates.empty()) return 0;
  const int rowIndex = [self activeCandidateRow:*panel];
  if (rowIndex < 0) return 0;
  const auto &row = panel->rows[static_cast<size_t>(rowIndex)];
  if (panel->selection < 0 || static_cast<size_t>(panel->selection) >= row.size()) return 0;
  auto it = std::find(candidates.begin(), candidates.end(), row[static_cast<size_t>(panel->selection)]);
  return it == candidates.end() ? 0 : static_cast<size_t>(it - candidates.begin());
}

// While choosing: every candidate in one row that scrolls sideways, tapped
// to pick, and ⌄ to spread them over the keys. While composing: the
// sentence, tapped to commit.
- (void)reloadCandidates {
  if (!_bar || _batching) return;
  os_log_t log = KeyboardLog();
  os_signpost_id_t spid = os_signpost_id_generate(log);
  os_signpost_interval_begin(log, spid, "CandidatesReload");
  const auto &panel = _controller->panel();
  BOOL choosing = [self hasCandidates], idle = NO;
  BOOL reviewReady = _controller->reviewReady();
  BOOL reviewing = _controller->reviewing();
  CGFloat barWidth = CGRectGetWidth(_bar.bounds);
  if (!reviewing && choosing && _page == PanelPage::kNone && _lastBarKind == 1 &&
      _lastBarReviewReady == reviewReady && _lastBarExpanded == _expanded &&
      _lastBarSelection == panel->selection && _lastBarPageLabel == panel->pageLabel &&
      _lastBarCandCount == _controller->candidates().size() && _lastBarWidth == barWidth &&
      _lastBarRow0 == panel->rows[0] && _expanded == _gridShown) {
    BOOL more = choosing && !panel->pageLabel.empty();
    _expandKey.hidden = !more;
    _hideKey.hidden = YES;
    [self updateReturnKey];
    os_signpost_interval_end(log, spid, "CandidatesReload");
    return;
  }
  for (UIButton *button in _barCandidates) {
    [button removeFromSuperview];
    if (_barPool.count < 32) [_barPool addObject:button];
  }
  [_barCandidates removeAllObjects];
  for (UIView *view in _barOtherViews) [view removeFromSuperview];
  [_barOtherViews removeAllObjects];
  _barCount = 0;
  _barX = 10;  // inset so the gray box stays inside the keyboard's rounded corner
  _bar.contentSize = CGSizeZero;
  _bar.contentOffset = CGPointZero;
  _lastBarKind = 0;
  if (reviewReady) [self addReviewButton];  // before the tools below
  if (reviewing) {
    [self fillReviewBar];
  } else if (choosing) {
    // The bar starts at the first candidate, even when the word as typed is further on.
    [self extendBarTo:2 * barWidth count:0];
    if (_page == PanelPage::kNone) {
      _lastBarKind = 1;
      _lastBarRow0 = panel->rows[0];
      _lastBarSelection = panel->selection;
      _lastBarPageLabel = panel->pageLabel;
      _lastBarCandCount = _controller->candidates().size();
      _lastBarReviewReady = reviewReady;
      _lastBarExpanded = _expanded;
      _lastBarWidth = barWidth;
    }
  } else if (!_client->marked.empty()) {
    UIButton *button = [self candidate:String(_client->marked) selected:NO];
    [button addTarget:self action:@selector(typeReturn) forControlEvents:UIControlEventTouchUpInside];
    [self addToBar:button pooled:NO];
  } else if (_english && !_englishGlideWords.empty()) {
    for (size_t i = 0; i < _englishGlideWords.size(); ++i) {
      UIButton *button = [UIButton buttonWithType:UIButtonTypeCustom];
      button.titleLabel.font = [UIFont systemFontOfSize:19];
      [button setTitleColor:UIColor.labelColor forState:UIControlStateNormal];
      [button setTitleColor:[UIColor.labelColor colorWithAlphaComponent:0.35] forState:UIControlStateHighlighted];
      [button setTitle:String(_englishGlideWords[i]) forState:UIControlStateNormal];
      button.layer.cornerRadius = 8;
      button.layer.cornerCurve = kCACornerCurveContinuous;
      button.backgroundColor = static_cast<NSInteger>(i) == _englishGlideSelected ? UIColor.tertiarySystemFillColor : UIColor.clearColor;
      button.tag = kCandidateTag + static_cast<NSInteger>(i);
      [button addTarget:self action:@selector(pickEnglishGlideCandidate:) forControlEvents:UIControlEventTouchUpInside];
      [self addToBar:button pooled:NO];
    }
  } else {
    [self fillIdleBar];
    idle = YES;
  }

  BOOL more = choosing && !panel->pageLabel.empty();
  if (!more) _expanded = NO;
  _expandKey.hidden = !more;
  _hideKey.hidden = !idle || _page != PanelPage::kNone;
  [self fillGrid];
  if (_expanded != _gridShown) [self showGridAnimated:NO];
  [self updateReturnKey];
  os_signpost_interval_end(log, spid, "CandidatesReload");
}

// Reselects a word of the sentence just sent, while that can still be opened.
- (void)addReviewButton {
  UIButton *button = [self tool:nil title:@"重選" label:@"重選注音詞"];
  [button addTarget:self action:@selector(openReview) forControlEvents:UIControlEventTouchUpInside];
  [self addToBar:button pooled:NO];
  __weak PKKeyboardViewController *weakSelf = self;
  __weak UIButton *shown = button;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ProjectKey::CommitReview::kOpenSeconds * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
    if (shown.superview) [weakSelf reloadCandidates];
  });
}

- (void)fillReviewBar {
  const auto &panel = _client->panel;
  for (NSInteger i = 0; i < static_cast<NSInteger>(std::size(kReviewTools)); i++) {
    const ReviewTool &tool = kReviewTools[i];
    if (tool.key == Key::kPageDown) {  // after the candidates it turns the page of
      for (size_t c = 0; c < panel.rows[0].size(); c++) {
        UIButton *button = [self candidate:String(panel.rows[0][c]) selected:static_cast<int>(c) == panel.selection];
        button.tag = kCandidateTag + static_cast<NSInteger>(c);
        [button addTarget:self action:@selector(pickFromRow:) forControlEvents:UIControlEventTouchUpInside];
        [self addToBar:button pooled:NO];
      }
      if (panel.pageLabel.empty()) break;
    }
    UIButton *button = [self tool:tool.symbol title:nil label:tool.label];
    button.tag = i;
    [button addTarget:self action:@selector(useReviewTool:) forControlEvents:UIControlEventTouchUpInside];
    [self addToBar:button pooled:NO];
  }
}

// With nothing typed, on Chinese pages show next-word predictions (with a compact tools toggle)
// just like Apple's native iOS keyboard; fall back to the 4 tool icons when no context exists.
- (void)fillIdleBar {
  _nextPredictions.clear();
  if (!_english && !_japanese && !_symbols && !_forceIdleTools && _client) {
    _nextPredictions = _controller->nextWordPredictions(_client->textBeforeCaret(), 16);
  }
  if (!_nextPredictions.empty()) {
    UIButton *tools = [self tool:@"square.grid.2x2" title:nil label:@"工具"];
    [tools addTarget:self action:@selector(showIdleTools) forControlEvents:UIControlEventTouchUpInside];
    [self addToBar:tools pooled:NO];
    for (size_t i = 0; i < _nextPredictions.size(); ++i) {
      UIButton *button = [UIButton buttonWithType:UIButtonTypeCustom];
      button.titleLabel.font = [UIFont systemFontOfSize:20];
      [button setTitleColor:UIColor.labelColor forState:UIControlStateNormal];
      [button setTitleColor:[UIColor.labelColor colorWithAlphaComponent:0.35] forState:UIControlStateHighlighted];
      [button setTitle:String(_nextPredictions[i]) forState:UIControlStateNormal];
      button.layer.cornerRadius = 8;
      button.layer.cornerCurve = kCACornerCurveContinuous;
      button.tag = kCandidateTag + static_cast<NSInteger>(i);
      [button addTarget:self action:@selector(pickPrediction:) forControlEvents:UIControlEventTouchUpInside];
      [self addToBar:button pooled:NO];
    }
    return;
  }
  for (UIButton *tool in @[ [self tool:@"face.smiling" title:nil label:@"表情符號" page:PanelPage::kEmoji],
                            [self tool:nil title:@"GIF" label:@"GIF" page:PanelPage::kGIF],
                            [self tool:nil title:@":-)" label:@"顏文字" page:PanelPage::kKaomoji],
                            [self tool:@"gearshape" title:nil label:@"設定" page:PanelPage::kSettings] ]) {
    [self addToBar:tool pooled:NO];
  }
}

- (void)showIdleTools {
  [self click];
  _forceIdleTools = YES;
  [self reloadCandidates];
}

- (void)pickPrediction:(UIButton *)button {
  [self drainPendingCommits];
  [self click];
  NSInteger index = button.tag - kCandidateTag;
  if (index < 0 || static_cast<size_t>(index) >= _nextPredictions.size()) return;
  const std::string word = _nextPredictions[static_cast<size_t>(index)];
  {
    ClientAdapter::ProxyWriteGuard write(_client->inProxyWrite);
    [self.textDocumentProxy insertText:String(word)];
    _client->appendBeforeCaret(word);
  }
  [self updateKeyOdds];
  [self reloadCandidates];
}

- (UIButton *)tool:(NSString *)symbol title:(NSString *)title label:(NSString *)label page:(PanelPage)page {
  UIButton *button = [self tool:symbol title:title label:label];
  button.tag = static_cast<NSInteger>(page);
  [button addTarget:self action:@selector(openPanel:) forControlEvents:UIControlEventTouchUpInside];
  return button;
}

- (UIButton *)tool:(NSString *)symbol title:(NSString *)title label:(NSString *)label {
  UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
  if (symbol) {
    UIImageSymbolConfiguration *size = [UIImageSymbolConfiguration configurationWithPointSize:19];
    [button setImage:[UIImage systemImageNamed:symbol withConfiguration:size] forState:UIControlStateNormal];
  } else {
    [button setTitle:title forState:UIControlStateNormal];
    button.titleLabel.font = [UIFont systemFontOfSize:14 weight:UIFontWeightBold];
  }
  button.accessibilityLabel = label;
  button.tintColor = UIColor.secondaryLabelColor;
  return button;
}

- (void)hideKeyboard {
  [self click];
  [self dismissKeyboard];
}

#pragma mark - Panel

- (void)openPanel:(UIButton *)tool {
  [self drainPendingCommits];
  [self clearEnglishGlide];
  [self click];
  [self showPanel:static_cast<PanelPage>(tool.tag)];
}

- (void)closePanel {
  [self drainPendingCommits];
  [self click];
  _forceIdleTools = NO;
  [self showPanel:PanelPage::kNone];
}

// Shown at once over the bar and the keys, which come back as they were when it closes.
- (void)showPanel:(PanelPage)page {
  if (page == _page) return;
  _touchMapValid = NO;
  _page = page;
  BOOL open = page != PanelPage::kNone, symbols = page == PanelPage::kEmoji || page == PanelPage::kKaomoji;
  _panel.hidden = !open;
  _keys.hidden = _bar.hidden = open;
  _symbolGrid.hidden = _categories.hidden = !symbols;
  _gifPanel.hidden = page != PanelPage::kGIF;
  _settingsPanel.hidden = page != PanelPage::kSettings;
  _pageSwitch.hidden = _panelDeleteKey.hidden = page == PanelPage::kSettings;
  for (UIButton *button in _pageSwitch.arrangedSubviews) {
    BOOL selected = button.tag == static_cast<NSInteger>(page);
    button.backgroundColor = selected ? UIColor.tertiarySystemFillColor : nil;
    button.tintColor = selected ? UIColor.labelColor : UIColor.secondaryLabelColor;
  }
  if (symbols) [self loadSections];
  if (page == PanelPage::kGIF) {
    _gifPanel.hasFullAccess = self.hasFullAccess;
    [_gifPanel show];
  }
  if (page == PanelPage::kSettings) [self updateSettings];
  [self reloadCandidates];
}

- (NSString *)recentKey {
  return _page == PanelPage::kEmoji ? kRecentSymbolsKey : kRecentKaomojiKey;
}

// 最近, then the emoji table's groups, or the user's 自訂 on the 顏文字 page.
- (void)loadSections {
  NSArray<NSString *> *recent = [NSUserDefaults.standardUserDefaults stringArrayForKey:[self recentKey]] ?: @[];
  NSMutableArray<NSString *> *titles = [NSMutableArray arrayWithObject:@"最近"], *icons = [NSMutableArray arrayWithObject:@"clock"];
  NSMutableArray<NSArray<NSString *> *> *sections = [NSMutableArray arrayWithObject:recent];
  if (_page == PanelPage::kEmoji) {
    NSArray<NSString *> *groupIcons = @[ @"face.smiling", @"person", @"leaf", @"fork.knife", @"car", @"soccerball", @"lightbulb", @"heart", @"flag" ];
    auto &lm = *SharedEnvironment().lm;
    auto groups = lm.getUnigrams("_emoji_groups");
    for (size_t i = 0; i < groups.size(); i++) {
      [titles addObject:String(groups[i].value())];
      [icons addObject:i < groupIcons.count ? groupIcons[i] : @"circle"];
      NSMutableArray<NSString *> *emoji = [NSMutableArray array];
      for (const auto &unigram : lm.getUnigrams("_emoji_list_" + std::to_string(i))) [emoji addObject:String(unigram.value())];
      [sections addObject:emoji];
    }
  } else {
    [titles addObject:@"自訂"];
    [icons addObject:@"star"];
    [sections addObject:_customSymbols];
  }
  _sectionTitles = titles;
  _sections = sections;
  for (UIView *view in _categories.arrangedSubviews) [view removeFromSuperview];
  for (NSUInteger i = 0; i < icons.count; i++) {
    UIButton *category = [UIButton buttonWithType:UIButtonTypeSystem];
    UIImageSymbolConfiguration *size = [UIImageSymbolConfiguration configurationWithPointSize:16];
    [category setImage:[UIImage systemImageNamed:icons[i] withConfiguration:size] forState:UIControlStateNormal];
    category.accessibilityLabel = titles[i];
    category.tag = static_cast<NSInteger>(i);
    [category addTarget:self action:@selector(jumpToSection:) forControlEvents:UIControlEventTouchUpInside];
    [_categories addArrangedSubview:category];
  }
  [self.view setNeedsLayout];
  [_symbolGrid reloadData];
  _symbolGrid.contentOffset = CGPointZero;
  [self highlightCategory:recent.count ? 0 : 1];
}

- (void)highlightCategory:(NSInteger)section {
  for (UIButton *category in _categories.arrangedSubviews) {
    category.tintColor = category.tag == section ? UIColor.labelColor : UIColor.tertiaryLabelColor;
  }
}

- (void)jumpToSection:(UIButton *)category {
  [self click];
  [_symbolGrid layoutIfNeeded];
  NSIndexPath *first = [NSIndexPath indexPathForItem:0 inSection:category.tag];
  UICollectionViewLayoutAttributes *header =
      [_symbolGrid layoutAttributesForSupplementaryElementOfKind:UICollectionElementKindSectionHeader atIndexPath:first];
  CGFloat end = MAX(0, _symbolGrid.contentSize.height - CGRectGetHeight(_symbolGrid.bounds));
  [_symbolGrid setContentOffset:CGPointMake(0, MIN(end, CGRectGetMinY(header.frame))) animated:NO];
  [self highlightCategory:category.tag];
}

// While the finger scrolls, the icon of the section at the top lights.
- (void)followCategory {
  CGFloat top = _symbolGrid.contentOffset.y + 30;
  NSInteger section = -1;
  for (NSIndexPath *path in _symbolGrid.indexPathsForVisibleItems) {
    UICollectionViewLayoutAttributes *item = [_symbolGrid layoutAttributesForItemAtIndexPath:path];
    if (CGRectGetMaxY(item.frame) > top && (section < 0 || path.section < section)) section = path.section;
  }
  if (section >= 0) [self highlightCategory:section];
}

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView *)collectionView {
  return static_cast<NSInteger>(_sections.count);
}

- (NSInteger)collectionView:(UICollectionView *)collectionView numberOfItemsInSection:(NSInteger)section {
  return static_cast<NSInteger>(_sections[static_cast<NSUInteger>(section)].count);
}

- (NSString *)symbolAt:(NSIndexPath *)indexPath {
  return _sections[static_cast<NSUInteger>(indexPath.section)][static_cast<NSUInteger>(indexPath.item)];
}

- (UICollectionViewCell *)collectionView:(UICollectionView *)collectionView cellForItemAtIndexPath:(NSIndexPath *)indexPath {
  PKSymbolCell *cell = [collectionView dequeueReusableCellWithReuseIdentifier:@"symbol" forIndexPath:indexPath];
  NSString *symbol = [self symbolAt:indexPath];
  cell.label.text = symbol;
  cell.label.font = SymbolFont(symbol);
  return cell;
}

- (UICollectionReusableView *)collectionView:(UICollectionView *)collectionView viewForSupplementaryElementOfKind:(NSString *)kind atIndexPath:(NSIndexPath *)indexPath {
  PKSectionHeader *header = [collectionView dequeueReusableSupplementaryViewOfKind:kind withReuseIdentifier:@"header" forIndexPath:indexPath];
  header.label.text = _sectionTitles[static_cast<NSUInteger>(indexPath.section)];
  return header;
}

// An empty section, 最近 before anything is typed from the page, has no title either.
- (CGSize)collectionView:(UICollectionView *)collectionView layout:(UICollectionViewLayout *)layout referenceSizeForHeaderInSection:(NSInteger)section {
  return _sections[static_cast<NSUInteger>(section)].count ? CGSizeMake(CGRectGetWidth(collectionView.bounds), 26) : CGSizeZero;
}

// Eight emoji a row; a longer item takes the width it needs.
- (CGSize)collectionView:(UICollectionView *)collectionView layout:(UICollectionViewLayout *)layout sizeForItemAtIndexPath:(NSIndexPath *)indexPath {
  CGFloat width = CGRectGetWidth(collectionView.bounds) - 2 * kSideInset, cell = floor(width / 8);
  NSString *symbol = [self symbolAt:indexPath];
  if ([symbol rangeOfComposedCharacterSequenceAtIndex:0].length == symbol.length) return CGSizeMake(cell, 44);
  CGFloat text = ceil([symbol sizeWithAttributes:@{NSFontAttributeName : SymbolFont(symbol)}].width) + 20;
  return CGSizeMake(MIN(width, MAX(cell, text)), 44);
}

// Typed, and kept first among 最近, which shows it when the page next opens: the page
// stays as it is under the finger.
- (void)collectionView:(UICollectionView *)collectionView didSelectItemAtIndexPath:(NSIndexPath *)indexPath {
  [collectionView deselectItemAtIndexPath:indexPath animated:NO];
  [self click];
  NSString *symbol = [self symbolAt:indexPath];
  [self typeText:symbol];
  NSMutableArray<NSString *> *recent = [([NSUserDefaults.standardUserDefaults stringArrayForKey:[self recentKey]] ?: @[]) mutableCopy];
  [recent removeObject:symbol];
  [recent insertObject:symbol atIndex:0];
  if (recent.count > kRecentCount) [recent removeObjectsInRange:NSMakeRange(kRecentCount, recent.count - kRecentCount)];
  [NSUserDefaults.standardUserDefaults setObject:recent forKey:[self recentKey]];
}

#pragma mark - Settings

// The app's settings that matter while typing, set from the keyboard. Writing them needs full
// access, as reading them does.
- (UIView *)makeSettingsPanel {
  UIStackView *rows = [[UIStackView alloc] init];
  rows.axis = UILayoutConstraintAxisVertical;
  rows.layoutMargins = UIEdgeInsetsMake(0, 16, 0, 16);
  rows.layoutMarginsRelativeArrangement = YES;
  _settingsWarning = [[UILabel alloc] init];
  _settingsWarning.text = @"未開啟完整取用，設定無法儲存";
  _settingsWarning.font = [UIFont systemFontOfSize:13];
  _settingsWarning.textColor = UIColor.secondaryLabelColor;
  [_settingsWarning.heightAnchor constraintEqualToConstant:28].active = YES;
  [rows addArrangedSubview:_settingsWarning];
  _hapticsControl = [[UISegmentedControl alloc] initWithItems:@[ @"關閉", @"輕", @"中", @"重" ]];
  [_hapticsControl.widthAnchor constraintEqualToConstant:200].active = YES;
  [_hapticsControl addTarget:self action:@selector(changeHaptics) forControlEvents:UIControlEventValueChanged];
  [rows addArrangedSubview:[self settingRow:@"觸覺回饋" control:_hapticsControl]];
  NSMutableArray<UISwitch *> *switches = [NSMutableArray array];
  for (NSString *title in @[ @"字元預覽", @"滑動輸入", @"簡拼", @"近似音" ]) {
    UISwitch *control = [[UISwitch alloc] init];
    control.tag = static_cast<NSInteger>(switches.count);
    [control addTarget:self action:@selector(changeSwitch:) forControlEvents:UIControlEventValueChanged];
    [switches addObject:control];
    [rows addArrangedSubview:[self settingRow:title control:control]];
  }
  _settingSwitches = switches;
  return rows;
}

- (UIView *)settingRow:(NSString *)title control:(UIControl *)control {
  UILabel *label = [[UILabel alloc] init];
  label.text = title;
  label.font = [UIFont systemFontOfSize:16];
  UIStackView *row = [[UIStackView alloc] initWithArrangedSubviews:@[ label, control ]];
  row.alignment = UIStackViewAlignmentCenter;
  [label setContentHuggingPriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
  [row.heightAnchor constraintEqualToConstant:40].active = YES;
  return row;
}

// The engine's settings behind 簡拼 and 近似音, the switches after 字元預覽 and 滑動輸入.
static const ProjectKey::Setting kSwitchSettings[] = {ProjectKey::Setting::kAbbreviated, ProjectKey::Setting::kFuzzySounds};

- (void)updateSettings {
  BOOL access = self.hasFullAccess;
  _settingsWarning.hidden = access;
  NSUserDefaults *defaults = SharedDefaults();
  _hapticsControl.selectedSegmentIndex = [defaults objectForKey:kHapticsKey] ? [defaults integerForKey:kHapticsKey] : 1;
  _hapticsControl.enabled = access;
  _settingSwitches[0].on = gShowsPreview;
  _settingSwitches[1].on = gGlideEnabled;
  for (NSUInteger i = 2; i < _settingSwitches.count; i++) {
    _settingSwitches[i].on = SharedEnvironment().settings->flag(kSwitchSettings[i - 2]);
  }
  for (UISwitch *control in _settingSwitches) control.enabled = access;
}

- (void)changeHaptics {
  NSInteger haptics = _hapticsControl.selectedSegmentIndex;
  [SharedDefaults() setInteger:haptics forKey:kHapticsKey];
  [self applyHaptics:haptics];
  [self click];  // how it now feels
}

- (void)changeSwitch:(UISwitch *)control {
  if (control.tag == 0) {
    gShowsPreview = control.on;
    [SharedDefaults() setBool:control.on forKey:kCharacterPreviewKey];
  } else if (control.tag == 1) {
    gGlideEnabled = control.on;
    [SharedDefaults() setBool:control.on forKey:kGlideTypingKey];
  } else {
    SharedEnvironment().settings->set(kSwitchSettings[control.tag - 2], control.on ? 1 : 0);
  }
}

- (void)applyHaptics:(NSInteger)haptics {
  const UIImpactFeedbackStyle styles[] = {UIImpactFeedbackStyleLight, UIImpactFeedbackStyleMedium, UIImpactFeedbackStyleHeavy};
  _haptics = haptics >= 1 && haptics <= 3 ? [[UIImpactFeedbackGenerator alloc] initWithStyle:styles[haptics - 1]] : nil;
  [_haptics prepare];
}

// Opens or folds the grid as _expanded says. Open, it covers the keys; it unfolds down from
// the bar, its first row, over keys that stay where they are, hidden above its edge, and
// folds back up the same way.
- (void)showGridAnimated:(BOOL)animated {
  BOOL open = _expanded;
  _gridShown = open;
  [_expandKey setImage:[UIImage systemImageNamed:open ? @"chevron.up" : @"chevron.down"] forState:UIControlStateNormal];
  CGRect full = self.view.bounds, folded = CGRectMake(0, 0, CGRectGetWidth(full), _barHeight);
  // What of the keys shows: below the grid's edge.
  CGRect keysFolded = CGRectMake(0, _barHeight, CGRectGetWidth(full), CGRectGetHeight(full) - _barHeight);
  CGRect keysCovered = CGRectMake(0, CGRectGetHeight(full), CGRectGetWidth(full), 0);
  void (^settle)(void) = ^{
    self->_grid.frame = full;
    self->_grid.hidden = !open;
    self->_bar.alpha = open ? 0 : 1;
    self->_keys.maskView = nil;
    self->_keys.alpha = open ? 0 : 1;
  };
  // A slide under way stops; its completion then reports unfinished.
  [_grid.layer removeAllAnimations];
  [_keys.maskView.layer removeAllAnimations];
  if (!animated) {
    settle();
    _sliding = NO;
    [self.view setNeedsLayout];
    return;
  }
  _sliding = YES;
  _grid.hidden = NO;
  _grid.frame = open ? folded : full;
  _bar.alpha = 0;  // the grid's first row stands in for it
  UIView *mask = [[UIView alloc] initWithFrame:open ? keysFolded : keysCovered];
  mask.backgroundColor = UIColor.blackColor;
  _keys.maskView = mask;
  _keys.alpha = 1;
  [UIView animateWithDuration:0.25 delay:0 options:UIViewAnimationOptionCurveEaseOut
    animations:^{
      self->_grid.frame = open ? full : folded;
      mask.frame = open ? keysCovered : keysFolded;
    }
    completion:^(BOOL finished) {
      if (!finished) return;  // stopped by the next opening or folding, which sets the views
      settle();
      self->_sliding = NO;
      [self.view setNeedsLayout];
    }];
}

// Adds candidates to the bar until it reaches `right` and holds the first `count`.
- (void)extendBarTo:(CGFloat)right count:(size_t)count {
  const auto &panel = _controller->panel();
  std::string current;
  if (panel) {
    const int rowIndex = [self activeCandidateRow:*panel];
    if (rowIndex >= 0) {
      const auto &row = panel->rows[static_cast<size_t>(rowIndex)];
      if (panel->selection >= 0 && static_cast<size_t>(panel->selection) < row.size()) current = row[static_cast<size_t>(panel->selection)];
    }
  }
  const auto &candidates = _controller->candidates();
  for (; _barCount < candidates.size() && (_barX < right || _barCount < count); _barCount++) {
    UIButton *button = [self pooledCandidate:String(candidates[_barCount]) selected:candidates[_barCount] == current];
    button.tag = kCandidateTag + static_cast<NSInteger>(_barCount);
    [self addToBar:button pooled:YES];
  }
}

static CGFloat ChipWidth(UIButton *button) {
  [button sizeToFit];
  return MAX(40, CGRectGetWidth(button.bounds) + 20);
}

- (void)addToBar:(UIButton *)button pooled:(BOOL)pooled {
  CGFloat w = ChipWidth(button);
  button.frame = CGRectMake(_barX, _chipTop, w, kChipHeight);
  [_bar addSubview:button];
  if (pooled) [_barCandidates addObject:button];
  else [_barOtherViews addObject:button];
  _barX += w + 4;
  _bar.contentSize = CGSizeMake(_barX + 6, _barHeight);
}

- (void)fillGrid {
  for (UIView *view in _grid.subviews) [view removeFromSuperview];
  _gridCount = 0;
  _gridRow = _gridColumn = 0;
  _gridX = 10;
  if (_expanded) [self extendGridTo:2 * CGRectGetHeight(self.view.bounds)];  // the grid itself may be mid-slide
}

// The first row is the bar as it was, so expanding and folding leave those
// candidates where they are; below it, like the system keyboard, six columns
// with lines between the rows, a long word taking more than one column, all left
// of the ⌃ column. Adds candidates until the grid's rows reach `bottom`.
- (void)extendGridTo:(CGFloat)bottom {
  CGFloat width = CGRectGetWidth(self.view.bounds), cell = (width - kExpandWidth) / kGridColumns;
  CGFloat line = 1 / self.traitCollection.displayScale;
  const auto &panel = _controller->panel();
  std::string current;
  if (panel) {
    const int rowIndex = [self activeCandidateRow:*panel];
    if (rowIndex >= 0) {
      const auto &row = panel->rows[static_cast<size_t>(rowIndex)];
      if (panel->selection >= 0 && static_cast<size_t>(panel->selection) < row.size()) current = row[static_cast<size_t>(panel->selection)];
    }
  }
  const auto &candidates = _controller->candidates();
  for (; _gridCount < candidates.size() && _barHeight + (_gridRow - 1) * kGridRowHeight < bottom; _gridCount++) {
    UIButton *button = [self candidate:String(candidates[_gridCount]) selected:candidates[_gridCount] == current];
    button.tag = kCandidateTag + static_cast<NSInteger>(_gridCount);
    [button addTarget:self action:@selector(pickCandidate:) forControlEvents:UIControlEventTouchUpInside];
    [_grid addSubview:button];
    CGFloat w = ChipWidth(button);
    if (_gridRow == 0 && _gridX + w <= width - kExpandWidth) {
      button.frame = CGRectMake(_gridX, _chipTop, w, kChipHeight);
      _gridX += w + 4;
      continue;
    }
    int span = MIN(kGridColumns, static_cast<int>(ceil((CGRectGetWidth(button.bounds) + 16) / cell)));
    if (_gridRow == 0 || _gridColumn + span > kGridColumns) {
      _gridRow++;
      _gridColumn = 0;
      CGFloat top = _barHeight + (_gridRow - 1) * kGridRowHeight;
      UIView *separator = [[UIView alloc] initWithFrame:CGRectMake(0, top - line, width - kExpandWidth, line)];
      separator.backgroundColor = UIColor.separatorColor;
      [_grid addSubview:separator];
    }
    button.frame = CGRectMake(_gridColumn * cell, _barHeight + (_gridRow - 1) * kGridRowHeight, span * cell, kGridRowHeight);
    _gridColumn += span;
  }
  _grid.contentSize = CGSizeMake(width, _barHeight + _gridRow * kGridRowHeight);
}

- (void)scrollViewDidScroll:(UIScrollView *)scrollView {
  if (scrollView == _symbolGrid) {
    if (scrollView.isDragging || scrollView.isDecelerating) [self followCategory];  // a jump lights its own
    return;
  }
  if (![self hasCandidates]) return;
  if (scrollView == _bar) {
    [self extendBarTo:_bar.contentOffset.x + 2 * CGRectGetWidth(_bar.bounds) count:0];
  } else if (_expanded) {
    [self extendGridTo:_grid.contentOffset.y + 2 * CGRectGetHeight(_grid.bounds)];
  }
}

- (UIButton *)pooledCandidate:(NSString *)title selected:(BOOL)selected {
  UIButton *button = _barPool.lastObject;
  if (button) {
    [_barPool removeLastObject];
  } else {
    button = [UIButton buttonWithType:UIButtonTypeCustom];
    button.titleLabel.font = [UIFont systemFontOfSize:20];
    [button setTitleColor:UIColor.labelColor forState:UIControlStateNormal];
    [button setTitleColor:[UIColor.labelColor colorWithAlphaComponent:0.35] forState:UIControlStateHighlighted];
    button.layer.cornerRadius = 8;
    button.layer.cornerCurve = kCACornerCurveContinuous;
    [button addTarget:self action:@selector(pickCandidate:) forControlEvents:UIControlEventTouchUpInside];
  }
  [button setTitle:title forState:UIControlStateNormal];
  button.backgroundColor = selected ? UIColor.tertiarySystemFillColor : UIColor.clearColor;
  return button;
}

// The selected candidate sits in a gray box, as the system keyboard marks the one Space takes.
- (UIButton *)candidate:(NSString *)title selected:(BOOL)selected {
  UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
  [button setTitle:title forState:UIControlStateNormal];
  button.titleLabel.font = [UIFont systemFontOfSize:20];
  button.tintColor = UIColor.labelColor;
  if (selected) {
    button.backgroundColor = UIColor.tertiarySystemFillColor;
    button.layer.cornerRadius = 8;
    button.layer.cornerCurve = kCACornerCurveContinuous;
  }
  return button;
}

- (void)pickEnglishGlideCandidate:(UIButton *)button {
  [self drainPendingCommits];
  [self click];
  NSInteger index = button.tag - kCandidateTag;
  if (index < 0 || static_cast<size_t>(index) >= _englishGlideWords.size()) return;
  if (index == _englishGlideSelected) return;
  NSString *replacement = String(_englishGlideWords[static_cast<size_t>(index)]);
  {
    ClientAdapter::ProxyWriteGuard write(_client->inProxyWrite);
    for (NSUInteger i = 0; i < _englishGlideInsertedLength; ++i) {
      [self.textDocumentProxy deleteBackward];
    }
    [self.textDocumentProxy insertText:replacement];
    _client->invalidateBeforeCaret();
  }
  _englishGlideInsertedLength = replacement.length;
  _englishGlideSelected = index;
  [self reloadCandidates];
}

- (void)pickCandidate:(UIButton *)button {
  [self drainPendingCommits];
  [self click];
  _expanded = NO;
  int index = static_cast<int>(button.tag - kCandidateTag);
  [self batch:^{ self->_review->chooseAndCommit(index); }];
}

// A candidate of the word reselected.
- (void)pickFromRow:(UIButton *)button {
  [self drainPendingCommits];
  [self click];
  int index = static_cast<int>(button.tag - kCandidateTag);
  [self batch:^{ self->_review->clickCandidate(0, index); }];
}

- (void)openReview {
  [self drainPendingCommits];
  [self click];
  [self batch:^{ self->_review->open(); }];
}

- (void)useReviewTool:(UIButton *)button {
  [self drainPendingCommits];
  [self click];
  const ReviewTool &tool = kReviewTools[button.tag];
  ProjectKey::KeyEvent event = Press("", tool.key);
  event.control = tool.control;
  [self pressReview:event];
}

- (void)pressReview:(const ProjectKey::KeyEvent &)event {
  [self batch:^{ self->_review->press(event); }];
}

- (void)toggleGrid {
  [self drainPendingCommits];
  [self click];
  _expanded = !_expanded;
  if (_expanded) {
    _grid.contentOffset = CGPointZero;
    [self fillGrid];
  }  // folding keeps the grid's candidates to slide away
  [self showGridAnimated:YES];
}

@end
