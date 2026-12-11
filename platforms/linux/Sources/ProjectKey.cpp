// The Fcitx5 addon: each input context gets a Controller (core/engine), whose
// composition becomes the preedit. Its candidates, proof row and 中／英 badge go
// into Project Key's own windows (Panel.cpp), which look like the macOS and
// Windows ones: on X11, and on Wayland for apps that reach Fcitx5 through the
// compositor's input method (Wayland's text input). Where they cannot go at the
// caret, they go into Fcitx5's input panel and follow its theme.
#include <dbus_public.h>
#include <enchant.h>
#include <fcitx-config/configuration.h>
#include <fcitx-config/enum.h>
#include <fcitx-config/iniparser.h>
#include <fcitx-utils/dbus/objectvtable.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/i18n.h>
#include <fcitx-utils/color.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/misc.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/action.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/statusarea.h>
#include <fcitx/text.h>
#include <fcitx/userinterfacemanager.h>
#include <notifications_public.h>
#include <unistd.h>
#define explicit xkb_explicit  // xkb.h names a field explicit, a keyword in C++
#include <xcb/xkb.h>
#undef explicit

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <cctype>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef PROJECTKEY_ADVANCED_MODEL
#include "Microphone.h"
#include "SpeechModel.h"
#endif
#include "Controller.h"
#include "InputMenu.h"
#include "Update.h"
#include "Panel.h"
#include "../Settings/Rows.h"

namespace ProjectKey {

namespace {

constexpr char kConfigPath[] = "conf/projectkey.conf";
constexpr uint64_t kFirstUpdateCheckUs = 60000000;  // a minute after Fcitx5 starts
// Dictation's key is taken only where the speech model can run: built with llama.cpp.
#ifdef PROJECTKEY_ADVANCED_MODEL
constexpr bool kDictates = true;
#else
constexpr bool kDictates = false;
#endif
constexpr uint64_t kDictationTickUs = 33000;  // the bars move about 30 times a second

enum class ProofMode { Always, WhenDoubtful, Off };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(ProofMode, N_("永遠"), N_("有可疑字時"), N_("關閉"));
enum class GridColumns { Six, Seven, Eight, Nine };  // Setting::kGridColumns: 6 to 9 columns
FCITX_CONFIG_ENUM_NAME_WITH_I18N(GridColumns, N_("6"), N_("7"), N_("8"), N_("9"));
#define PROJECTKEY_LAYOUTS Standard, ETen, Hsu, ETen26, IBM, Hanyu, Secondary, Yale, Hualuo, Universal, WadeGiles, Gwoyeu, \
    Latinxua, Postal, EFEO, Lessing, Microsoft, Sogou, Xiaohe, Ziranma, Ziguang, ZhinengABC, PinyinJiajia, Guobiao
#define PROJECTKEY_LAYOUT_NAMES N_("大千"), N_("倚天"), N_("許氏"), N_("倚天 26 鍵"), N_("IBM"), N_("漢語拼音"), N_("注音二式"), \
    N_("耶魯拼音"), N_("華羅拼音"), N_("通用拼音"), N_("威妥瑪拼音"), N_("國語羅馬字"), N_("拉丁化新文字"), N_("郵政式拼音"), \
    N_("法式拼音"), N_("德式拼音"), N_("微軟雙拼"), N_("搜狗雙拼"), N_("小鶴雙拼"), N_("自然碼雙拼"), N_("紫光雙拼"), \
    N_("智能 ABC 雙拼"), N_("拼音加加雙拼"), N_("國標雙拼")
enum class KeyboardLayout { PROJECTKEY_LAYOUTS };  // Setting::kKeyboardLayout
FCITX_CONFIG_ENUM_NAME_WITH_I18N(KeyboardLayout, PROJECTKEY_LAYOUT_NAMES);
// Setting::kSimplifiedKeyboardLayout, one more than its value: Same for -1.
enum class SimplifiedKeyboardLayout { Same, PROJECTKEY_LAYOUTS };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(SimplifiedKeyboardLayout, N_("與繁體相同"), PROJECTKEY_LAYOUT_NAMES);
enum class SpaceAction { Choose, Space, Commit, Nothing };  // Setting::kSpaceAction
FCITX_CONFIG_ENUM_NAME_WITH_I18N(SpaceAction, N_("選字"), N_("輸入空白"), N_("送出整句"), N_("無動作"));
enum class ReturnAction { AsShown, Commit };  // Setting::kReturnAction
FCITX_CONFIG_ENUM_NAME_WITH_I18N(ReturnAction, N_("原樣送出"), N_("送出整句"));
enum class RowWidth { Auto, Fixed };  // Setting::kRowWidth
FCITX_CONFIG_ENUM_NAME_WITH_I18N(RowWidth, N_("自動"), N_("固定"));
enum class Arrangement { Horizontal, Vertical };  // Setting::kVertical
FCITX_CONFIG_ENUM_NAME_WITH_I18N(Arrangement, N_("橫式"), N_("直式"));
enum class CandidatePosition { AfterCursor, BeforeCursor };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(CandidatePosition, N_("游標後"), N_("游標前"));
// Setting::kAppearance, macOS's numbers: the dark window, a tint over the blurred windows behind it,
// the light window, and light or dark as the desktop is. The config keeps the names.
enum class Appearance { Dark, Blur, Light, Auto };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(Appearance, N_("深色"), N_("模糊"), N_("淺色"), N_("自動"));
// Setting::kJapanese's numbers: what 日 is typed in.
enum class Japanese { Off, Romaji, Zhuyin };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(Japanese, N_("關閉"), N_("羅馬字"), N_("注音"));
// Setting::kSpeechModel's numbers: what dictation listens with (SettingsRows::kSpeechModels).
enum class SpeechModelChoice { BlackBear, Qwen3ASR };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(SpeechModelChoice, N_("台灣黑熊"), N_("Qwen3-ASR"));
// Setting::kThemeColor, in Metrics::Colors::ThemeColor's order.
enum class ThemeColor { Teal, Blue, Purple, Pink, Orange, Green, Graphite, System, Custom };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(ThemeColor, N_("青綠"), N_("藍"), N_("紫"), N_("粉"), N_("橘"), N_("綠"), N_("石墨"), N_("跟隨系統"), N_("自訂"));
// Setting::kBadgeColor, in Metrics::Colors::BadgeColor's order: ThemeColor's, then two of its own.
enum class BadgeColor { Teal, Blue, Purple, Pink, Orange, Green, Graphite, System, Custom, FollowTheme, Monochrome };
FCITX_CONFIG_ENUM_NAME_WITH_I18N(BadgeColor, N_("青綠"), N_("藍"), N_("紫"), N_("粉"), N_("橘"), N_("綠"), N_("石墨"), N_("跟隨系統"), N_("自訂"),
                                 N_("跟隨主題色"), N_("白"));

// Switches to the newest of the installed models and those the settings windows downloaded.
bool UseNewestModels(Environment& env) {
  return UseNewestModels(env, PROJECTKEY_DATA_DIR, SettingsRows::DownloadedModels().string());
}

// phrases.txt or exclude-phrases.txt in the user's editor, made first as the settings windows make it.
void EditUserFile(const std::string& name) {
  std::filesystem::path file = SettingsRows::MadeUserFile(name);
  if (file.empty()) {
    FCITX_ERROR() << "Project Key: cannot make " << name;
    return;
  }
  fcitx::startProcess({"xdg-open", file.string()});
}

fcitx::Color RgbColor(int rgb) {
  return fcitx::Color(static_cast<unsigned short>((rgb >> 16) & 0xff), static_cast<unsigned short>((rgb >> 8) & 0xff),
                      static_cast<unsigned short>(rgb & 0xff));
}

bool DefaultFlag(Setting setting) {
  return Settings::DefaultValue(setting) != 0;
}

// The same settings as macOS and Windows, under the same names, edited in
// Fcitx5's configuration tool. The defaults are the engine's.
FCITX_CONFIGURATION(
    Config,
    fcitx::OptionWithAnnotation<CandidatePosition, CandidatePositionI18NAnnotation> candidatePosition{
        this, "CandidatePosition", "選字位置",
        static_cast<CandidatePosition>(Settings::DefaultValue(Setting::kCandidatePosition))};
    fcitx::OptionWithAnnotation<Arrangement, ArrangementI18NAnnotation> vertical{
        this, "Vertical", "候選字排列", static_cast<Arrangement>(Settings::DefaultValue(Setting::kVertical))};
    fcitx::OptionWithAnnotation<GridColumns, GridColumnsI18NAnnotation> gridColumns{
        this, "GridColumns", "每列欄數", static_cast<GridColumns>(Settings::DefaultValue(Setting::kGridColumns))};
    fcitx::OptionWithAnnotation<RowWidth, RowWidthI18NAnnotation> rowWidth{
        this, "RowWidth", "候選列寬度", static_cast<RowWidth>(Settings::DefaultValue(Setting::kRowWidth))};
    fcitx::OptionWithAnnotation<Appearance, AppearanceI18NAnnotation> appearance{
        this, "Appearance", "候選視窗外觀", static_cast<Appearance>(Settings::DefaultValue(Setting::kAppearance))};
    fcitx::OptionWithAnnotation<ThemeColor, ThemeColorI18NAnnotation> themeColor{
        this, "ThemeColor", "主題色", static_cast<ThemeColor>(Settings::DefaultValue(Setting::kThemeColor))};
    fcitx::Option<fcitx::Color> customThemeColor{this, "CustomThemeColor", "自訂主題色", RgbColor(Settings::DefaultValue(Setting::kCustomThemeColor))};
    fcitx::OptionWithAnnotation<BadgeColor, BadgeColorI18NAnnotation> badgeColor{
        this, "BadgeColor", "切換提示色", static_cast<BadgeColor>(Settings::DefaultValue(Setting::kBadgeColor))};
    fcitx::Option<fcitx::Color> customBadgeColor{this, "CustomBadgeColor", "自訂切換提示色", RgbColor(Settings::DefaultValue(Setting::kCustomBadgeColor))};
    fcitx::Option<bool> nextDoubtful{this, "NextDoubtful", "選完跳到下一個可疑處", DefaultFlag(Setting::kNextDoubtful)};
    fcitx::Option<bool> wheelScroll{this, "WheelScroll", "滾輪捲動候選列", DefaultFlag(Setting::kWheelScroll)};
    fcitx::Option<bool> omitTones{this, "OmitTones", "省略聲調", DefaultFlag(Setting::kOmitTones)};
    fcitx::Option<bool> abbreviated{this, "Abbreviated", "簡拼", DefaultFlag(Setting::kAbbreviated)};
    fcitx::Option<bool> fuzzySounds{this, "FuzzySounds", "近似音", DefaultFlag(Setting::kFuzzySounds)};
    fcitx::Option<bool> emojiList{this, "EmojiList", "表情符號表", DefaultFlag(Setting::kEmojiList)};
    // ~, the engine's own (Setting::kEmojiList), or any other the settings record (Settings/Rows.h's RecordedKey).
    fcitx::Option<fcitx::Key, fcitx::KeyConstrain> emojiKey{
        this, "EmojiKey", "表情符號表鍵", fcitx::Key(FcitxKey_asciitilde), fcitx::KeyConstrain(fcitx::KeyConstrainFlag::AllowModifierLess)};
    fcitx::Option<bool> associatedPhrases{this, "AssociatedPhrases", "聯想詞", DefaultFlag(Setting::kAssociatedPhrases)};
    fcitx::Option<bool> keypadPicks{this, "KeypadPicks", "數字鍵盤選字", DefaultFlag(Setting::kKeypadPicks)};
    fcitx::OptionWithAnnotation<SpaceAction, SpaceActionI18NAnnotation> spaceAction{
        this, "SpaceAction", "空白鍵", static_cast<SpaceAction>(Settings::DefaultValue(Setting::kSpaceAction))};
    fcitx::OptionWithAnnotation<ReturnAction, ReturnActionI18NAnnotation> returnAction{
        this, "ReturnAction", "Enter 鍵", static_cast<ReturnAction>(Settings::DefaultValue(Setting::kReturnAction))};
    fcitx::Option<bool> rememberChoices{this, "RememberChoices", "記住選過的字", DefaultFlag(Setting::kRememberChoices)};
    fcitx::OptionWithAnnotation<ProofMode, ProofModeI18NAnnotation> proofPreview{
        this, "ProofPreview", "輸入時的整句預覽", static_cast<ProofMode>(Settings::DefaultValue(Setting::kProofPreview))};
    fcitx::OptionWithAnnotation<ProofMode, ProofModeI18NAnnotation> choosingProof{
        this, "ChoosingProof", "選字時的整句預覽", static_cast<ProofMode>(Settings::DefaultValue(Setting::kChoosingProof))};
    fcitx::OptionWithAnnotation<KeyboardLayout, KeyboardLayoutI18NAnnotation> keyboardLayout{
        this, "KeyboardLayout", "鍵盤排列", static_cast<KeyboardLayout>(Settings::DefaultValue(Setting::kKeyboardLayout))};
    fcitx::Option<bool> englishMode{this, "EnglishMode", "英文模式", DefaultFlag(Setting::kEnglishMode)};
    fcitx::Option<bool> capsLockToggle{this, "CapsLockToggle", "Caps Lock 切換中英", DefaultFlag(Setting::kCapsLockToggle)};
    fcitx::Option<bool> shiftToggle{this, "ShiftToggle", "單按 Shift 切換中英", DefaultFlag(Setting::kShiftToggle)};
    fcitx::Option<bool> fullWidthToggle{this, "FullWidthToggle", "Shift+Space 切換全形", DefaultFlag(Setting::kFullWidthToggle)};
    fcitx::Option<bool> modePerApp{this, "ModePerApp", "各 App 分開記住中英與全形", DefaultFlag(Setting::kModePerApp)};
    fcitx::OptionWithAnnotation<Japanese, JapaneseI18NAnnotation> japanese{
        this, "Japanese", "日文輸入（Beta）", static_cast<Japanese>(Settings::DefaultValue(Setting::kJapanese))};
    fcitx::Option<bool> inputWindow{this, "InputWindow", "獨立輸入視窗", DefaultFlag(Setting::kInputWindow)};
    fcitx::Option<bool> englishToZhuyin{this, "EnglishToZhuyin", "Tab 英文轉注音", DefaultFlag(Setting::kEnglishToZhuyin)};
    fcitx::Option<bool> zhuyinToEnglish{this, "ZhuyinToEnglish", "Tab 注音轉英文", DefaultFlag(Setting::kZhuyinToEnglish)};
    fcitx::Option<bool> simplified{this, "Simplified", "簡體中文", DefaultFlag(Setting::kSimplified)};
    fcitx::OptionWithAnnotation<SimplifiedKeyboardLayout, SimplifiedKeyboardLayoutI18NAnnotation> simplifiedKeyboardLayout{
        this, "SimplifiedKeyboardLayout", "簡體中文的鍵盤排列",
        static_cast<SimplifiedKeyboardLayout>(Settings::DefaultValue(Setting::kSimplifiedKeyboardLayout) + 1)};
    fcitx::Option<bool> simplifiedToggle{this, "SimplifiedToggle", "快捷鍵切換繁簡", DefaultFlag(Setting::kSimplifiedToggle)};
    // Ctrl+Shift+F, as Fcitx5's own switch (chttrans) has it.
    fcitx::Option<fcitx::Key, fcitx::KeyConstrain> simplifiedKey{
        this, "SimplifiedKey", "繁簡切換鍵", fcitx::Key("Control+Shift+F"), fcitx::KeyConstrain(fcitx::KeyConstrainFlag::AllowModifierLess)};
    fcitx::Option<bool> dictation{this, "Dictation", "語音輸入", DefaultFlag(Setting::kDictation)};
    fcitx::OptionWithAnnotation<SpeechModelChoice, SpeechModelChoiceI18NAnnotation> speechModel{
        this, "SpeechModel", "語音模型", static_cast<SpeechModelChoice>(Settings::DefaultValue(Setting::kSpeechModel))};
    fcitx::Option<bool> checkForUpdates{this, "CheckForUpdates", "自動檢查更新", DefaultFlag(Setting::kCheckForUpdates)};
    // Held to dictate: a modifier alone, a key that types nothing, or a combination (Settings/Rows.h's RecordedKey).
    fcitx::Option<fcitx::Key, fcitx::KeyConstrain> dictationKey{
        this, "DictationKey", "語音輸入鍵", fcitx::Key(FcitxKey_Alt_R),
        fcitx::KeyConstrain({fcitx::KeyConstrainFlag::AllowModifierLess, fcitx::KeyConstrainFlag::AllowModifierOnly})};
    // The proof mode Ctrl+Shift+P turns back on; -1 until it is first toggled.
    fcitx::HiddenOption<int> proofPreviewLastOn{this, "ProofPreviewLastOn", "", -1};
    fcitx::HiddenOption<int> choosingProofLastOn{this, "ChoosingProofLastOn", "", -1};
    // With 簡體中文 on, switched to Traditional by the menu or the key (Setting::kTraditional).
    fcitx::HiddenOption<bool> traditional{this, "Traditional", "", DefaultFlag(Setting::kTraditional)};);

class ConfigSettings : public Settings {
 public:
  explicit ConfigSettings(Config& config) : config_(config) {}

  std::optional<int> stored(Setting setting) const override {
    switch (setting) {
      case Setting::kProofPreview: return static_cast<int>(*config_.proofPreview);
      case Setting::kChoosingProof: return static_cast<int>(*config_.choosingProof);
      case Setting::kProofPreviewLastOn: return LastOn(*config_.proofPreviewLastOn);
      case Setting::kChoosingProofLastOn: return LastOn(*config_.choosingProofLastOn);
      case Setting::kAbbreviated: return *config_.abbreviated;
      case Setting::kOmitTones: return *config_.omitTones;
      case Setting::kFuzzySounds: return *config_.fuzzySounds;
      // The engine opens the list on ~ itself; another key is KeyEvent::emojiList.
      case Setting::kEmojiList: return *config_.emojiList && *config_.emojiKey == fcitx::Key(FcitxKey_asciitilde);
      case Setting::kAssociatedPhrases: return *config_.associatedPhrases;
      case Setting::kKeypadPicks: return *config_.keypadPicks;
      case Setting::kSpaceAction: return static_cast<int>(*config_.spaceAction);
      case Setting::kReturnAction: return static_cast<int>(*config_.returnAction);
      case Setting::kRememberChoices: return *config_.rememberChoices;
      case Setting::kEnglishMode: return *config_.englishMode;
      case Setting::kShiftToggle: return *config_.shiftToggle;
      case Setting::kFullWidthToggle: return *config_.fullWidthToggle;
      case Setting::kModePerApp: return *config_.modePerApp;
      case Setting::kJapanese: return static_cast<int>(*config_.japanese);
      case Setting::kInputWindow: return *config_.inputWindow;
      case Setting::kCapsLockToggle: return *config_.capsLockToggle;
      case Setting::kEnglishToZhuyin: return *config_.englishToZhuyin;
      case Setting::kZhuyinToEnglish: return *config_.zhuyinToEnglish;
      case Setting::kCandidatePosition: return static_cast<int>(*config_.candidatePosition);
      case Setting::kNextDoubtful: return *config_.nextDoubtful;
      case Setting::kWheelScroll: return *config_.wheelScroll;
      case Setting::kAppearance: return static_cast<int>(*config_.appearance);
      case Setting::kGridColumns: return static_cast<int>(*config_.gridColumns);
      case Setting::kRowWidth: return static_cast<int>(*config_.rowWidth);
      case Setting::kKeyboardLayout: return static_cast<int>(*config_.keyboardLayout);
      case Setting::kDictation: return *config_.dictation;
      case Setting::kSpeechModel: return static_cast<int>(*config_.speechModel);
      case Setting::kSimplified: return *config_.simplified;
      case Setting::kSimplifiedToggle: return *config_.simplifiedToggle;
      case Setting::kCheckForUpdates: return *config_.checkForUpdates;
      case Setting::kTraditional: return *config_.traditional;
      case Setting::kSimplifiedKeyboardLayout: return static_cast<int>(*config_.simplifiedKeyboardLayout) - 1;
      case Setting::kThemeColor: return static_cast<int>(*config_.themeColor);
      case Setting::kBadgeColor: return static_cast<int>(*config_.badgeColor);
      case Setting::kCustomThemeColor:
      case Setting::kCustomBadgeColor: {
        const fcitx::Color& color = setting == Setting::kCustomThemeColor ? *config_.customThemeColor : *config_.customBadgeColor;
        int rgb = 0;
        for (float c : {color.redF(), color.greenF(), color.blueF()}) rgb = rgb << 8 | static_cast<int>(std::lround(c * 255));
        return rgb;
      }
      case Setting::kVertical: return static_cast<int>(*config_.vertical);
    }
    return std::nullopt;
  }

  // The engine sets only the proof modes, from Ctrl+Shift+P, 繁/簡 from its switch, and 語音模型 at startup (KeepQwen3ASR).
  void set(Setting setting, int value) override {
    switch (setting) {
      case Setting::kTraditional: config_.traditional.setValue(value != 0); break;
      case Setting::kSpeechModel: config_.speechModel.setValue(static_cast<SpeechModelChoice>(value)); break;
      case Setting::kProofPreview: config_.proofPreview.setValue(static_cast<ProofMode>(value)); break;
      case Setting::kChoosingProof: config_.choosingProof.setValue(static_cast<ProofMode>(value)); break;
      case Setting::kProofPreviewLastOn: config_.proofPreviewLastOn.setValue(value); break;
      case Setting::kChoosingProofLastOn: config_.choosingProofLastOn.setValue(value); break;
      default: return;
    }
    fcitx::safeSaveAsIni(config_, kConfigPath);
  }

 private:
  // The proof mode the switch turns back on: 永遠 or 有可疑字時; anything else (a file edited by hand) is unset.
  static std::optional<int> LastOn(int value) {
    return value == 0 || value == 1 ? std::optional<int>(value) : std::nullopt;  // ProofMode::kProofAlways, kProofWhenDoubtful
  }
  Config& config_;
};

// Grid columns a candidate takes without Project Key's window to measure it
// in: two Han characters to a column, as the candidate window packs them.
int Span(const std::string& candidate) {
  double width = 0;
  for (unsigned char c : candidate) {
    if (c < 0x80) width += 0.5;
    else if ((c & 0xc0) != 0x80) width += 1;
  }
  return std::clamp(static_cast<int>((width + 1.9) / 2), 1, kMaxGridColumns);
}

// English spelling, for the Tab conversion of English typed in 中: every word
// of the keys must be a word in the en_US dictionary.
class Spelling {
 public:
  Spelling() : broker_(enchant_broker_init()) {
    if (broker_) dict_ = enchant_broker_request_dict(broker_, "en_US");
  }
  ~Spelling() {
    if (dict_) enchant_broker_free_dict(broker_, dict_);
    if (broker_) enchant_broker_free(broker_);
  }
  bool ok() const { return dict_ != nullptr; }
  bool isEnglish(const std::string& text) const {
    if (!dict_) return false;
    bool any = false;
    for (size_t start = 0; start <= text.size();) {
      size_t end = std::min(text.find(' ', start), text.size());
      if (end > start) {
        // Hunspell knows abbreviations in capitals only (CD, OK); macOS's checker takes cd and ok too.
        std::string word = text.substr(start, end - start), upper = word;
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        auto known = [this](const std::string& w) { return enchant_dict_check(dict_, w.data(), static_cast<ssize_t>(w.size())) == 0; };
        if (!known(word) && !known(upper)) return false;
        any = true;
      }
      start = end + 1;
    }
    return any;
  }

 private:
  EnchantBroker* broker_ = nullptr;
  EnchantDict* dict_ = nullptr;
};

// Takes Fcitx5's announcement of the input method switched to out of its panel (the overlay message
// since 5.1.22, the panel's top line before) and returns its text.
template <typename InputPanel>
std::string TakeAnnouncement(InputPanel& panel) {
  if constexpr (requires { panel.setOverlayMessage(fcitx::Text()); }) {
    std::string text = panel.overlayMessage().toString();
    panel.setOverlayMessage(fcitx::Text());
    return text;
  } else {
    std::string text = panel.auxUp().toString();
    panel.setAuxUp(fcitx::Text());
    return text;
  }
}

// With Caps Lock the 中/英 switch, its light shows 英, as on the other platforms, and goes out when
// Project Key is left, or the next input method would type capitals. A press sets the lock unlike the
// mode it leaves, which the engine then switches to, so only the other switches change it here.
// shortcut: X11 only; under Wayland the compositor owns the lock and offers an input method no way to set it.
void SyncCapsLock(const Environment& env, bool leaving) {
  if (!SwitchesMode(*env.settings, Setting::kCapsLockToggle) || std::getenv("WAYLAND_DISPLAY") || !std::getenv("DISPLAY")) return;
  static xcb_connection_t* x11 = nullptr;
  if (!x11 || xcb_connection_has_error(x11)) {
    if (x11) xcb_disconnect(x11);
    x11 = xcb_connect(nullptr, nullptr);
    xcb_xkb_use_extension_reply_t* xkb =
        xcb_xkb_use_extension_reply(x11, xcb_xkb_use_extension(x11, XCB_XKB_MAJOR_VERSION, XCB_XKB_MINOR_VERSION), nullptr);
    bool supported = xkb && xkb->supported;
    free(xkb);
    if (!supported) return;
  }
  uint8_t lock = !leaving && EnglishModeActive(env) ? XCB_MOD_MASK_LOCK : 0;
  xcb_xkb_latch_lock_state(x11, XCB_XKB_ID_USE_CORE_KBD, XCB_MOD_MASK_LOCK, lock, 0, 0, 0, 0, 0);
  xcb_flush(x11);
}

}  // namespace

class Session;
// The session the engine is working for, set around each call into its controller:
// candidates packed into rows for Project Key's window are measured as the window
// draws them, for Fcitx5's panel as the text it shows (Span).
const Session* gActive = nullptr;
struct Active {
  explicit Active(const Session* session) : previous(std::exchange(gActive, session)) {}
  ~Active() { gActive = previous; }
  Active(const Active&) = delete;
  Active& operator=(const Active&) = delete;
  const Session* previous;
};

// One input context's composition: what the Controller does to the app goes
// into the context's preedit, commit and panel.
class Session : public fcitx::InputContextProperty, public Client {
 public:
  using Dictate = std::function<bool(DictationStep, fcitx::InputContext&)>;
  Session(Environment& environment, fcitx::Instance* instance, Panel& panel, fcitx::InputContext& ic, const Dictate& dictate)
      : instance_(instance), panel_(panel), ic_(ic), dictate_(dictate), environment_(environment), controller(environment, *this) {
    controller.setDeferredRerank(true);  // keyEvent asks for the reranking once the key's preedit is out
  }
  ~Session() override { panel_.hide(ic_); }

  bool ownPanel() const { return panel_.shows(ic_); }
  // The app moved the caret, as it does after each preedit change.
  void caretMoved() {
    if (ownPanel()) panel_.follow(ic_, anchor());
  }
  // Where the composition starts, as on the other platforms, so the panel
  // stays put while it grows; the caret when there is none or it wrapped.
  fcitx::Rect anchor() const {
    const fcitx::Rect& caret = ic_.cursorRect();
    return start_ && start_->top() == caret.top() && start_->left() <= caret.left() ? *start_ : caret;
  }

  void insertText(const std::string& text) override {
    clearPreedit();
    if (!text.empty()) ic_.commitString(text);
  }

  void setComposition(const Composition& composition) override {
    // Zhuyin typed in 英 becomes the composition in place of what the app shows.
    if (composition.replaceBefore && ic_.capabilityFlags().test(fcitx::CapabilityFlag::SurroundingText)) {
      ic_.deleteSurroundingText(-static_cast<int>(composition.replaceBefore), composition.replaceBefore);
    }
    if (composition.text.empty()) {
      clearPreedit();
      return;
    }
    // The app has not drawn the preedit yet, so its caret is where the composition starts.
    if (!start_) start_ = ic_.cursorRect();
    bool inApp = ic_.capabilityFlags().test(fcitx::CapabilityFlag::Preedit);
    fcitx::TextFormatFlags normal = inApp ? fcitx::TextFormatFlag::Underline : fcitx::TextFormatFlag::NoFlag;
    const std::string& text = composition.text;
    size_t activeStart = Utf8Bytes(text, composition.activeStart);
    size_t activeEnd = Utf8Bytes(text, composition.activeStart + composition.activeLength);
    fcitx::Text preedit;
    preedit.append(text.substr(0, activeStart), normal);
    if (activeEnd > activeStart) preedit.append(text.substr(activeStart, activeEnd - activeStart), fcitx::TextFormatFlag::HighLight);
    preedit.append(text.substr(activeEnd), normal);
    // On Wayland the compositor puts the window at the app's caret, so while choosing the caret goes to the
    // segment's start: Fcitx5 sends the highlight after it as the preedit's selection, and the window sits under it.
    bool choosingOnWayland = activeEnd > activeStart && std::string_view(ic_.frontend()).starts_with("wayland");
    preedit.setCursor(static_cast<int>(choosingOnWayland ? activeStart : Utf8Bytes(text, composition.caret)));
    if (inApp) {
      ic_.inputPanel().setClientPreedit(preedit);
    } else {
      ic_.inputPanel().setPreedit(preedit);
    }
    ic_.updatePreedit();
    ic_.updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
  }

  // Project Key's window, or else Fcitx5's panel: the proof row and page label on
  // its top line, then the selection's row as the candidate list, or the
  // expanded grid's rows as lines of text.
  void showPanel(const PanelContent& content) override {
    if (ownPanel()) {
      panel_.show(ic_, content, anchor());
      return;
    }
    shown_ = content;
    showInFcitx(content);
  }

  // The Tab hint beside Project Key's window. Fcitx5's panel has one top line, so
  // there the hint takes it over the candidates shown, as without a hint window.
  void showHint(const PanelContent& hint) override {
    if (ownPanel()) {
      panel_.showHint(ic_, hint);
      return;
    }
    PanelContent merged = hint;
    if (shown_) {
      merged.rows = shown_->rows;
      merged.selectedRow = shown_->selectedRow;
      merged.selection = shown_->selection;
      merged.pageLabel = shown_->pageLabel;
    }
    showInFcitx(merged);
  }
  // In Fcitx5's panel the next showPanel or hidePanel, which always follows, replaces the hint.
  void hideHint() override { panel_.hideHint(); }

  void showInFcitx(const PanelContent& content) {
    fcitx::InputPanel& panel = ic_.inputPanel();
    fcitx::Text aux;
    if (!content.spelling.empty()) aux.append(content.spelling + "  ");  // one line here: the letters lead the sentence
    if (!content.replacedText.empty()) {
      aux.append(content.replacedText, fcitx::TextFormatFlag::Strike);
      aux.append(" → ");
    }
    if (content.showsProof) {
      uint32_t at = 0;
      bool readingShown = content.pendingReading.empty();
      auto reading = [&] {
        if (!readingShown) aux.append(content.pendingReading, fcitx::TextFormatFlag::Underline);
        readingShown = true;
      };
      for (size_t i = 0; i < content.segments.size(); i++) {
        const std::string& segment = content.segments[i];
        // The word being chosen in the theme's highlight (the accent color, as the selected
        // cell; Fcitx5 has one highlight style), a doubtful one underlined.
        fcitx::TextFormatFlags format = fcitx::TextFormatFlag::NoFlag;
        if (static_cast<int>(i) == content.activeSegment) {
          format = fcitx::TextFormatFlag::HighLight;
        } else if (i < content.doubtful.size() && content.doubtful[i]) {
          format = fcitx::TextFormatFlag::Underline;
        }
        uint32_t length = Utf16Length(segment);
        if (content.caret == at) reading();
        if (content.caret > at && content.caret < at + length) {
          size_t split = Utf8Bytes(segment, content.caret - at);
          aux.append(segment.substr(0, split), format);
          reading();
          aux.append(segment.substr(split), format);
        } else {
          aux.append(segment, format);
        }
        at += length;
      }
      reading();
    }
    if (!content.keyHint.empty()) aux.append("  [" + content.keyHint + "]");
    // The page label ends the top line: Fcitx5 puts its second line (aux down) between it and the candidates.
    if (!content.pageLabel.empty()) aux.append((aux.empty() ? "" : "   ") + content.pageLabel);
    panel.setAuxUp(aux);
    panel.setAuxDown(fcitx::Text());

    if (content.rows.empty()) {
      panel.setCandidateList(nullptr);
    } else if (content.rows.size() > 1 && content.selectedRow >= 0) {
      // The expanded grid. Fcitx5's candidate list is one row or one column, so each
      // grid row is one candidate of a column. Fcitx5's own panel shows the selected
      // cell in the selection's colors, as the candidate window does; a panel the app
      // draws (GNOME on Wayland) takes each candidate as plain text, so there the
      // selected row takes the selection's colors and brackets mark the cell.
      bool plain = ic_.capabilityFlags().test(fcitx::CapabilityFlag::ClientSideInputPanel);
      auto list = std::make_unique<fcitx::CommonCandidateList>();
      list->setLayoutHint(fcitx::CandidateLayoutHint::Vertical);
      list->setPageSize(static_cast<int>(content.rows.size()));
      for (size_t r = 0; r < content.rows.size(); r++) list->append<GridRow>(RowText(content, r, plain));
      list->setLabels(std::vector<std::string>(content.rows.size(), ""));
      if (plain) list->setGlobalCursorIndex(content.selectedRow);
      panel.setCandidateList(std::move(list));
    } else {
      // The row shown while typing (selectedRow -1) has no digits: those keys type Zhuyin.
      bool typing = content.selectedRow < 0;
      const std::vector<std::string>& row = content.rows[typing ? 0 : content.selectedRow];
      auto list = std::make_unique<fcitx::CommonCandidateList>();
      list->setLayoutHint(content.vertical ? fcitx::CandidateLayoutHint::Vertical : fcitx::CandidateLayoutHint::Horizontal);
      list->setPageSize(static_cast<int>(row.size()));
      std::vector<std::string> labels;
      for (size_t i = 0; i < row.size(); i++) {
        labels.push_back(typing ? "" : std::to_string(i + 1) + " ");
        list->append<Word>(this, row[i], typing ? 0 : content.selectedRow, static_cast<int>(i));
      }
      list->setLabels(labels);
      if (!typing) list->setGlobalCursorIndex(content.selection);
      panel.setCandidateList(std::move(list));
    }
    ic_.updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
  }

  void hidePanel() override {
    panel_.hide(ic_);
    shown_.reset();
    fcitx::InputPanel& panel = ic_.inputPanel();
    panel.setAuxUp(fcitx::Text());
    panel.setAuxDown(fcitx::Text());
    panel.setCandidateList(nullptr);
    ic_.updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
  }

  // Without Project Key's window, Fcitx5's own input method popup stands in
  // for the badge; it shows the engine's subMode, which reads the same mode.
  void showIndicator(const std::string& label) override {
    SyncCapsLock(environment_, /*leaving=*/false);
    // The tray's icon shows the mode too (Fcitx5's, drawn from the subMode label).
    ic_.updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
    if (ownPanel()) {
      panel_.showBadge(ic_, label, anchor());
      return;
    }
    instance_->showInputMethodInformation(&ic_);
  }

  void beep() override {}

  // Without Project Key's window, Fcitx5's panel shows dictation as a line of text.
  void showDictation(const DictationView& view) override {
    if (ownPanel()) {
      panel_.showDictation(ic_, view, anchor());
      return;
    }
    std::string text = view.state == DictationView::kRecording ? "錄音中" + (view.label.empty() ? "" : "　" + view.label) : view.label;
    if (text == dictationText_) return;
    dictationText_ = text;
    ic_.inputPanel().setAuxUp(fcitx::Text(text));
    ic_.updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
  }
  bool dictate(DictationStep step) override { return dictate_(step, ic_); }

  std::string textBeforeCaret() override {
    if (!knowsTextBeforeCaret()) return {};
    const std::string& text = ic_.surroundingText().text();
    unsigned int cursor = ic_.surroundingText().cursor();  // in characters
    size_t end = fcitx::utf8::ncharByteLength(text.begin(), cursor);
    size_t start = cursor > 64 ? fcitx::utf8::ncharByteLength(text.begin(), cursor - 64) : 0;
    return text.substr(start, end - start);
  }

  bool knowsTextBeforeCaret() const override {
    return ic_.capabilityFlags().test(fcitx::CapabilityFlag::SurroundingText) && ic_.surroundingText().isValid();
  }

  void clearPreedit() {
    start_.reset();
    ic_.inputPanel().setClientPreedit(fcitx::Text());
    ic_.inputPanel().setPreedit(fcitx::Text());
    ic_.updatePreedit();
  }

 private:
  // A row of the expanded grid as text, its columns lined up as the candidate
  // window's: each cell is a label slot (a digit on the selected row, a figure
  // space elsewhere), an en space and two ideographic widths per column for the
  // word, between ideographic spaces. The selected cell is in the selection's
  // colors, or between brackets where the panel takes plain text.
  static fcitx::Text RowText(const PanelContent& content, size_t r, bool plain) {
    static const std::string kFigure = " ", kEn = " ", kIdeographic = "　";
    bool labeled = static_cast<int>(r) == content.selectedRow;
    fcitx::Text text;
    for (size_t i = 0; i < content.rows[r].size(); i++) {
      const std::string& word = content.rows[r][i];
      int columns = Span(word);
      // Widths in halves of an ideographic width: ASCII is one, anything else two (as Span counts).
      int halves = 0;
      for (unsigned char c : word) {
        if (c < 0x80) halves += 1;
        else if ((c & 0xc0) != 0x80) halves += 2;
      }
      bool on = labeled && static_cast<int>(i) == content.selection;
      std::string cell = (labeled ? std::to_string(i + 1) : kFigure) + kEn + word;
      for (int pad = std::max(0, 4 * columns - halves); pad > 0; pad -= pad >= 2 ? 2 : 1) cell += pad >= 2 ? kIdeographic : kEn;
      for (int extra = 1; extra < columns; extra++) cell += kIdeographic + kFigure + kEn + kIdeographic;  // the columns it spans past the first
      text.append(on && plain ? "［" : kIdeographic);
      text.append(cell, on && !plain ? fcitx::TextFormatFlag::HighLight : fcitx::TextFormatFlag::NoFlag);
      text.append(on && plain ? "］" : kIdeographic);
    }
    return text;
  }

  // A row of the expanded grid in Fcitx5's panel; the keys choose within it, as in the candidate window.
  class GridRow : public fcitx::CandidateWord {
   public:
    explicit GridRow(fcitx::Text text) : fcitx::CandidateWord(std::move(text)) {}
    void select(fcitx::InputContext*) const override {}
  };
  // A candidate clicked in the panel, picked as a click in Project Key's window picks it.
  class Word : public fcitx::CandidateWord {
   public:
    Word(Session* session, const std::string& text, int row, int index)
        : fcitx::CandidateWord(fcitx::Text(text)), session_(session), row_(row), index_(index) {}
    void select(fcitx::InputContext*) const override {
      Active active(session_);
      session_->controller.clickCandidate(row_, index_);
    }

   private:
    Session* session_;
    int row_, index_;
  };

  fcitx::Instance* instance_;
  Panel& panel_;
  fcitx::InputContext& ic_;
  const Dictate& dictate_;
  const Environment& environment_;
  std::string dictationText_;  // in Fcitx5's panel
  std::optional<PanelContent> shown_;  // in Fcitx5's panel, for a hint to join
  std::optional<fcitx::Rect> start_;  // the caret when the composition began

 public:
  Controller controller;  // after the members it calls back into
};

// Setting::kCheckForUpdates: GitHub's latest release, fetched by curl on a thread of its own so Fcitx5
// never waits on the network; a newer one is handed back on Fcitx5's thread.
// shortcut: needs the curl command, which the install instructions use too; link libcurl if a desktop lacks it.
class UpdateCheck {
 public:
  explicit UpdateCheck(fcitx::EventLoop& loop) { dispatcher_.attach(&loop); }
  ~UpdateCheck() {
    if (thread_.joinable()) thread_.join();
    dispatcher_.detach();
  }
  // found(version) once the release is newer; nothing when it is not, or the check failed. A check
  // still going is left to finish.
  void run(std::function<void(const std::string&)> found) {
    if (running_) return;
    if (thread_.joinable()) thread_.join();
    running_ = true;
    thread_ = std::thread([this, found = std::move(found)] {
      std::string release;
      std::string command = std::string("curl -fsSL --max-time 20 -H 'User-Agent: ProjectKey' ") + kLatestRelease + " 2>/dev/null";
      if (FILE* pipe = popen(command.c_str(), "r")) {
        char buffer[4096];
        for (size_t n; (n = fread(buffer, 1, sizeof buffer, pipe)) > 0;) release.append(buffer, n);
        pclose(pipe);
      }
      std::optional<std::string> newer = NewerRelease(release, PROJECTKEY_VERSION);
      dispatcher_.schedule([this, newer, found] {
        running_ = false;
        if (newer) found(*newer);
      });
    });
  }

 private:
  fcitx::EventDispatcher dispatcher_;
  std::thread thread_;
  bool running_ = false;  // on Fcitx5's thread only
};

// Dictation (Setting::kDictation): the microphone records on Fcitx5's thread while the dictation key is
// held, and the speech model (core/engine/SpeechModel.h) the settings windows download transcribes
// on a thread of its own; what was said goes back on Fcitx5's thread. Built without llama.cpp,
// there is never a model, and the dictation key stays an ordinary key.
class Dictation {
 public:
  using Answer = std::function<void(const std::string&)>;
  explicit Dictation(fcitx::EventLoop& loop) {
    dispatcher_.attach(&loop);
    thread_ = std::thread([this] { run(); });
  }
  ~Dictation() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
    dispatcher_.detach();
  }
  // Fcitx5's thread only, as the answer of reload says.
  bool loaded() const { return sampleRate_ > 0; }
  // Still loading the model, after dictation was turned on or a download replaced it.
  bool loading() const { return served_ < requests_; }
  // Loads the newest download while dictation is on, or drops the model.
  void reload() {
    std::lock_guard<std::mutex> lock(mutex_);
    reload_ = true;
    requests_++;
    wake_.notify_all();
  }
  // As dictation (Setting::kDictation) is turned on or off: the model takes about 1 GB, so it is
  // loaded only while dictation is on; and as Setting::kSpeechModel chooses another.
  void turn(bool on, int model) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (on == on_ && model == modelChosen_) return;
    on_ = on;
    modelChosen_ = model;
    reload_ = true;
    requests_++;
    wake_.notify_all();
  }
  // false when the microphone cannot be opened.
  bool record() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    return loaded() && microphone_.start(sampleRate_);
#else
    return false;
#endif
  }
  float level() const {
#ifdef PROJECTKEY_ADVANCED_MODEL
    return microphone_.level();
#else
    return 0;
#endif
  }
  // Stops recording and transcribes what was recorded, biased toward words.
  void transcribe(std::vector<std::string> words, Answer answer) {
#ifdef PROJECTKEY_ADVANCED_MODEL
    std::vector<float> samples = microphone_.stop();
    std::lock_guard<std::mutex> lock(mutex_);
    jobs_.push_back({std::move(samples), std::move(words), std::move(answer), generation_});
    wake_.notify_all();
#endif
  }
  // Stops recording, or drops the answer of the transcription under way.
  void cancel() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    microphone_.stop();
#endif
    generation_++;
  }

 private:
  struct Job {
    std::vector<float> samples;
    std::vector<std::string> words;
    Answer answer;
    unsigned generation;  // generation_ when it was asked; a cancel since drops its answer
  };
  void run() {
    for (;;) {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [&] { return stopping_ || reload_ || !jobs_.empty(); });
      if (stopping_) return;
      if (reload_) {
        reload_ = false;
        bool on = on_;
        int model = modelChosen_;
        unsigned served = requests_;
        lock.unlock();
        int rate = load(on, model);
        dispatcher_.schedule([this, rate, served] {
          sampleRate_ = rate;
          served_ = served;
        });
        continue;
      }
      Job job = std::move(jobs_.front());
      jobs_.erase(jobs_.begin());
      lock.unlock();
      std::string text;
#ifdef PROJECTKEY_ADVANCED_MODEL
      if (model_) text = model_->transcribe(job.samples, job.words);
#endif
      dispatcher_.schedule([this, answer = std::move(job.answer), text = std::move(text), generation = job.generation] {
        if (generation == generation_) answer(text);
      });
    }
  }
  // The model's sample rate, 0 for none.
  int load(bool on, int chosen) {
#ifdef PROJECTKEY_ADVANCED_MODEL
    model_.reset();
    if (!on) return 0;
    std::filesystem::path folder = SettingsRows::DownloadedSpeech(chosen);
    std::filesystem::path dir = NewestDownload(folder);
    if (dir.empty()) return 0;
    auto model = std::make_unique<SpeechModel>();
    int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 1, 8);
    if (!model->load(dir.string(), threads)) {
      FCITX_ERROR() << "Project Key: cannot load the speech model in " << dir;
      return 0;
    }
    model_ = std::move(model);
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
      if (entry.path().filename() < dir.filename() && entry.path().extension() != ".partial") std::filesystem::remove_all(entry.path(), error);
    }
    return model_->sampleRate();
#else
    return 0;
#endif
  }

  fcitx::EventDispatcher dispatcher_;
  int sampleRate_ = 0;  // Fcitx5's thread, as are the two below
  unsigned served_ = 0;  // the requests_ the model loaded last answers
  unsigned generation_ = 0;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stopping_ = false, reload_ = false, on_ = false;
  int modelChosen_ = 0;  // Setting::kSpeechModel's
  unsigned requests_ = 0;  // to load the model; written on Fcitx5's thread under mutex_
  std::vector<Job> jobs_;
#ifdef PROJECTKEY_ADVANCED_MODEL
  Microphone microphone_;                  // Fcitx5's thread
  std::unique_ptr<SpeechModel> model_;  // the thread's
#endif
  std::thread thread_;  // last: it runs on the members above
};

// What the settings windows (Settings/Qt.cpp, Settings/Gtk.cpp) ask of the engine over D-Bus,
// at /projectkey on Fcitx5's own bus name: forgetting the choices, which live
// only in this process, switching to models they downloaded, and every setting's default.
class SettingsObject : public fcitx::dbus::ObjectVTable<SettingsObject> {
 public:
  SettingsObject(Environment& environment, Config& config, std::function<void()> reloadAdvanced)
      : environment_(environment), config_(config), reloadAdvanced_(std::move(reloadAdvanced)) {}
  void clearChoices() { ClearChoices(environment_); }
  void resetSettings() {
    fcitx::RawConfig defaults;
    Config().save(defaults);
    config_.load(defaults);
    fcitx::safeSaveAsIni(config_, kConfigPath);
  }
  // Also after the advanced model was downloaded or removed.
  void reloadModels() {
    if (!UseNewestModels(environment_)) FCITX_ERROR() << "Project Key: cannot load the downloaded models";
    reloadAdvanced_();
  }

 private:
  Environment& environment_;
  Config& config_;
  std::function<void()> reloadAdvanced_;
  FCITX_OBJECT_VTABLE_METHOD(clearChoices, "ClearChoices", "", "");
  FCITX_OBJECT_VTABLE_METHOD(resetSettings, "ResetSettings", "", "");
  FCITX_OBJECT_VTABLE_METHOD(reloadModels, "ReloadModels", "", "");
};

class Engine : public fcitx::InputMethodEngineV2 {
  // Defined before its use in the constructor, which needs its deduced type.
  FCITX_ADDON_DEPENDENCY_LOADER(dbus, instance_->addonManager());
  FCITX_ADDON_DEPENDENCY_LOADER(notifications, instance_->addonManager());

 public:
  explicit Engine(fcitx::Instance* instance)
      : instance_(instance), settings_(config_), panel_(instance, settings_), factory_([this](fcitx::InputContext& ic) {
          return new Session(environment_, instance_, panel_, ic, dictate_);
        }) {
    fcitx::readAsIni(config_, kConfigPath);
    KeepQwen3ASR(settings_, [](int model) { return !NewestDownload(SettingsRows::DownloadedSpeech(model)).empty(); });
    // The installed models, or newer ones the settings windows downloaded.
    if (!UseNewestModels(environment_)) FCITX_ERROR() << "Project Key: cannot load " << PROJECTKEY_DATA_DIR << "/data.txt";
    environment_.userModel = NewUserModel();
    // What the user typed, learned on this computer only.
    if (std::filesystem::path data = SettingsRows::UserData(); !data.empty()) {
      environment_.personalPath = (data / "personal.txt").string();
      environment_.userPhrasesPath = (data / "phrases.txt").string();  // edited from the settings windows
    }
    environment_.personal = std::make_shared<PersonalModel>();
    if (!environment_.personalPath.empty()) environment_.personal->load(environment_.personalPath);
    environment_.settings = &settings_;
    environment_.isEnglish = [this](const std::string& text) { return spelling_.isEnglish(text); };
    environment_.hintWindow = true;  // beside the candidate window, as on macOS and Windows (Session::showHint)
    environment_.columnsSpannedBy = [this](const std::string& candidate) {
      return gActive && gActive->ownPanel() ? panel_.span(candidate) : Span(candidate);
    };
    environment_.appTypesUnhandledKeys = true;  // a key the engine does not filter reaches the app
    instance_->inputContextManager().registerProperty("projectkey", &factory_);
    panel_.clicked = [this](fcitx::InputContext& ic, const Metrics::PanelHit& hit) {
      Session* session = ic.propertyFor(&factory_);
      Active active(session);
      if (hit.kind == Metrics::PanelHit::kChevron) {
        session->controller.toggleGrid();
      } else {
        session->controller.clickCandidate(hit.row, hit.index);
      }
    };
    panel_.scrolled = [this](fcitx::InputContext& ic, int rows) {
      Session* session = ic.propertyFor(&factory_);
      Active active(session);
      session->controller.scrollCandidates(rows);
    };
    // Not at once: Fcitx5 starts with the session, often before the network is up.
    updateTimer_ = instance_->eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + kFirstUpdateCheckUs, 0, [this](fcitx::EventSourceTime* timer, uint64_t) {
          checkForUpdate();
          timer->setNextInterval(std::chrono::duration_cast<std::chrono::microseconds>(kUpdateCheckInterval).count());
          timer->setOneShot();
          return true;
        });
    checkAction_.setShortText("檢查 Project Key 安裝");
    checkAction_.connect<fcitx::SimpleAction::Activated>([this](fcitx::InputContext* ic) { checkInstall(ic); });
    instance_->userInterfaceManager().registerAction("projectkey-check", &checkAction_);
    if (fcitx::AddonInstance* dbus = this->dbus()) {
      dbus->call<fcitx::IDBusModule::bus>()->addObjectVTable("/projectkey", "org.projectkey.Engine", settingsObject_);
    }
    // Fcitx5 takes Left Shift to switch input methods before an engine sees it;
    // while Project Key is on and Shift switches 中／英, Shift is its instead.
    shiftWatcher_ = instance_->watchEvent(
        fcitx::EventType::InputContextKeyEvent, fcitx::EventWatcherPhase::PreInputMethod, [this](fcitx::Event& e) {
          auto& event = static_cast<fcitx::KeyEvent&>(e);
          fcitx::KeySym sym = event.rawKey().sym();
          if ((sym != FcitxKey_Shift_L && sym != FcitxKey_Shift_R) || instance_->inputMethodEngine(event.inputContext()) != this ||
              !SwitchesMode(settings_, Setting::kShiftToggle)) {
            return;
          }
          Session* session = event.inputContext()->propertyFor(&factory_);
          Active active(session);
          session->controller.handleShift(!event.isRelease());
          event.filter();  // the app still gets the key
        });
    caretWatcher_ = instance_->watchEvent(
        fcitx::EventType::InputContextCursorRectChanged, fcitx::EventWatcherPhase::Default, [this](fcitx::Event& e) {
          fcitx::InputContext* ic = static_cast<fcitx::InputContextEvent&>(e).inputContext();
          if (instance_->inputMethodEngine(ic) == this) ic->propertyFor(&factory_)->caretMoved();
        });
    // Fcitx5 announces the input method switched to in its own panel, which its theme draws away from
    // the caret on GNOME. Switching to or from Project Key where its window reaches, the announcement
    // is taken out before that panel is drawn (Fcitx5 sets it after this phase, in the same dispatch,
    // and draws later): the 中／英 badge shows Project Key (activate), and shows the text of any other.
    switchWatcher_ = instance_->watchEvent(
        fcitx::EventType::InputContextSwitchInputMethod, fcitx::EventWatcherPhase::PostInputMethod, [this](fcitx::Event& e) {
          auto& event = static_cast<fcitx::InputContextSwitchInputMethodEvent&>(e);
          fcitx::InputContext* ic = event.inputContext();
          bool to = instance_->inputMethodEngine(ic) == this;
          if ((!to && event.oldInputMethod() != SettingsRows::kInputMethod) || !panel_.shows(*ic)) return;
          announcing_ = ic;
          leaving_ = !to;
          announced_ = instance_->eventLoop().addDeferEvent([this](fcitx::EventSource*) {
            announcing_ = nullptr;
            announced_.reset();
            return true;
          });
        });
    dictation_.turn(settings_.flag(Setting::kDictation), settings_.get(Setting::kSpeechModel));
    announcementWatcher_ = instance_->watchEvent(
        fcitx::EventType::InputContextUpdateUI, fcitx::EventWatcherPhase::PreInputMethod, [this](fcitx::Event& e) {
          auto& event = static_cast<fcitx::InputContextUpdateUIEvent&>(e);
          fcitx::InputContext* ic = event.inputContext();
          if (ic != announcing_ || event.component() != fcitx::UserInterfaceComponent::InputPanel) return;
          announcing_ = nullptr;
          std::string text = TakeAnnouncement(ic->inputPanel());
          if (leaving_ && !text.empty()) ic->propertyFor(&factory_)->showIndicator(text);
        });
  }

  void keyEvent(const fcitx::InputMethodEntry&, fcitx::KeyEvent& event) override {
    Session* session = event.inputContext()->propertyFor(&factory_);
    Active active(session);
    Controller& controller = session->controller;
    fcitx::Key key = event.rawKey();
    fcitx::KeySym sym = key.sym();
    if (!event.isRelease() && settings_.flag(Setting::kSimplified) && settings_.flag(Setting::kSimplifiedToggle) &&
        event.key().check(config_.simplifiedKey->normalize())) {
      controller.toggleSimplified();
      syncMenu(event.inputContext());
      event.filterAndAccept();
      return;
    }
    // While dictation is on, its key is Project Key's, pressed and released.
    if (kDictates && settings_.flag(Setting::kDictation) && isDictationKey(event)) {
      if (dictation_.loaded()) {
        controller.dictationKey(!event.isRelease());
      } else if (!event.isRelease()) {
        controller.dictationUnavailable(dictation_.loading());
      }
      event.filterAndAccept();
      return;
    }
    switch (sym) {
      case FcitxKey_Shift_L:
      case FcitxKey_Shift_R:
        controller.handleShift(!event.isRelease());
        return;
      case FcitxKey_Caps_Lock:
        if (!event.isRelease()) controller.handleCapsLock();
        return;
      case FcitxKey_Control_L:
      case FcitxKey_Control_R:
      case FcitxKey_Alt_L:
      case FcitxKey_Alt_R:
      case FcitxKey_Super_L:
      case FcitxKey_Super_R:
      case FcitxKey_Meta_L:
      case FcitxKey_Meta_R:
      case FcitxKey_ISO_Level3_Shift:
        if (!event.isRelease()) controller.handleOtherModifier();
        return;
      default:
        break;
    }
    if (event.isRelease()) return;

    KeyEvent k;
    fcitx::KeyStates states = key.states();
    k.shift = states.test(fcitx::KeyState::Shift);
    k.control = states.test(fcitx::KeyState::Ctrl);
    k.alt = states.test(fcitx::KeyState::Alt);
    k.win = states.test(fcitx::KeyState::Super);
    k.capsLock = states.test(fcitx::KeyState::CapsLock);
    k.isP = sym == FcitxKey_p || sym == FcitxKey_P;
    k.emojiList = *config_.emojiList && *config_.emojiKey != fcitx::Key(FcitxKey_asciitilde) && event.key().check(config_.emojiKey->normalize());
    k.numpad = (sym >= FcitxKey_KP_Multiply && sym <= FcitxKey_KP_9) || sym == FcitxKey_KP_Equal;
    switch (sym) {
      case FcitxKey_space: k.key = Key::kSpace; k.characters = " "; break;
      case FcitxKey_Return:
      case FcitxKey_KP_Enter: k.key = Key::kReturn; break;
      case FcitxKey_Tab:
      case FcitxKey_ISO_Left_Tab: k.key = Key::kTab; break;
      case FcitxKey_BackSpace: k.key = Key::kBackspace; break;
      case FcitxKey_Escape: k.key = Key::kEscape; break;
      case FcitxKey_Left:
      case FcitxKey_KP_Left: k.key = Key::kLeft; break;
      case FcitxKey_Right:
      case FcitxKey_KP_Right: k.key = Key::kRight; break;
      case FcitxKey_Up:
      case FcitxKey_KP_Up: k.key = Key::kUp; break;
      case FcitxKey_Down:
      case FcitxKey_KP_Down: k.key = Key::kDown; break;
      case FcitxKey_Home:
      case FcitxKey_KP_Home: k.key = Key::kHome; break;
      case FcitxKey_End:
      case FcitxKey_KP_End: k.key = Key::kEnd; break;
      case FcitxKey_Page_Up:
      case FcitxKey_KP_Page_Up: k.key = Key::kPageUp; break;
      case FcitxKey_Page_Down:
      case FcitxKey_KP_Page_Down: k.key = Key::kPageDown; break;
      case FcitxKey_Delete:
      case FcitxKey_KP_Delete: k.key = Key::kForwardDelete; break;
      default:
        k.characters = fcitx::Key::keySymToUTF8(sym);  // the layout has applied Shift and Caps Lock
        k.dead = sym >= FcitxKey_dead_grave && sym <= FcitxKey_dead_longsolidusoverlay;
        // evdev's KEY_1 to KEY_9 (2 to 10), 8 below X's codes.
        if (key.code() >= 10 && key.code() <= 18) k.digitKey = static_cast<char>('1' + key.code() - 10);
        break;
    }
    if (controller.handleKey(k)) event.filterAndAccept();
    // The key's preedit has gone to the app: now the sentence model reads the composition (Controller::refine).
    if (controller.refinePending()) {
      refined_ = instance_->eventLoop().addDeferEvent([this, ic = event.inputContext()->watch()](fcitx::EventSource*) {
        if (fcitx::InputContext* context = ic.get()) {
          Session* refining = context->propertyFor(&factory_);
          Active active(refining);
          refining->controller.refine();
        }
        refined_.reset();
        return true;
      });
    }
    if (environment_.fullWidth != shownFullWidth_) syncMenu(event.inputContext());  // Shift+Space
  }

  // Focus left the field, or the app reset it (a click in the text): the app
  // keeps the preedit as text itself (Qt does), so the engine only forgets it;
  // committing too would type it twice. Any other reset (switching input
  // methods) commits it.
  void reset(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) override {
    Session* session = event.inputContext()->propertyFor(&factory_);
    if (event.type() == fcitx::EventType::InputContextFocusOut || event.type() == fcitx::EventType::InputContextReset) {
      session->controller.reset();
      session->clearPreedit();
    } else {
      session->controller.deactivate();
      SyncCapsLock(environment_, /*leaving=*/true);
    }
  }

  void activate(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) override {
    dictation_.turn(settings_.flag(Setting::kDictation), settings_.get(Setting::kSpeechModel));  // also after 恢復設定, which sets no config through setConfig
    Session* session = event.inputContext()->propertyFor(&factory_);
    Active active(session);
    session->controller.setApp(event.inputContext()->program());  // empty when the frontend cannot tell, as for some Wayland apps
    session->controller.showMode();
    if (unfocusedDictation_) {
      session->controller.insertDictation(*unfocusedDictation_);
      unfocusedDictation_.reset();
    }
    syncMenu(event.inputContext());
  }

  // COSMIC's panel tints a tray icon with its text color, which turns the colored icon into
  // a blank square: there it gets the one-color icon with the ㄅ cut out.
  std::string subModeIconImpl(const fcitx::InputMethodEntry&, fcitx::InputContext&) override {
    const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
    return desktop && std::strstr(desktop, "COSMIC") ? "fcitx-projectkey-symbolic" : "";
  }

  std::string subMode(const fcitx::InputMethodEntry&, fcitx::InputContext&) override {
    return ProjectKey::EnglishModeActive(environment_) ? "英" : ProjectKey::JapaneseModeActive(environment_) ? "日" : "中";
  }
  std::string subModeLabelImpl(const fcitx::InputMethodEntry&, fcitx::InputContext&) override {
    return ProjectKey::ModeLabel(environment_);
  }

  const fcitx::Configuration* getConfig() const override { return &config_; }
  void setConfig(const fcitx::RawConfig& raw) override {
    config_.load(raw, true);
    fcitx::safeSaveAsIni(config_, kConfigPath);
    if (!settings_.flag(Setting::kEnglishMode)) environment_.englishMode = false;
    dictation_.turn(settings_.flag(Setting::kDictation), settings_.get(Setting::kSpeechModel));  // the settings windows' toggle
    if (fcitx::InputContext* ic = instance_->mostRecentInputContext(); ic && instance_->inputMethodEngine(ic) == this) {
      ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
    }
  }
  void reloadConfig() override { fcitx::readAsIni(config_, kConfigPath); }

 private:
  // The dictation key pressed or released: a lone key whatever is held with it; a combination
  // (Ctrl+Space) pressed as itself, and then its key, repeating or released, whatever is let go first.
  // The settings save a letter as typed (Control+d); the event's key is normalized (Control+D), and its
  // raw letter is either case as Shift goes.
  bool isDictationKey(const fcitx::KeyEvent& event) {
    const fcitx::Key key = config_.dictationKey->normalize();
    auto upper = [](fcitx::KeySym sym) { return sym >= FcitxKey_a && sym <= FcitxKey_z ? static_cast<fcitx::KeySym>(sym - FcitxKey_a + FcitxKey_A) : sym; };
    if (upper(event.rawKey().sym()) != upper(key.sym())) return false;
    if (!key.states()) return true;
    bool held = dictationComboHeld_;
    dictationComboHeld_ = !event.isRelease() && (held || event.key().check(key));
    return event.isRelease() ? held : dictationComboHeld_;
  }

  // The input method menu (InputMenu.h), then 檢查 Project Key 安裝, Linux's own; each item's action is
  // made the first time it shows.
  void syncMenu(fcitx::InputContext* ic) {
    fcitx::StatusArea& menu = ic->statusArea();
    menu.clearGroup(fcitx::StatusGroup::InputMethod);
    std::string release = settings_.flag(Setting::kCheckForUpdates) ? newerRelease_ : "";
    for (const MenuItem& item : InputMenu(settings_.flag(Setting::kSimplified), WritesSimplified(settings_), environment_.fullWidth, release)) {
      auto [at, made] = menuActions_.try_emplace(item.command);
      fcitx::SimpleAction& action = at->second;
      if (made) {
        action.setSeparator(item.command == MenuCommand::kSeparator);
        action.connect<fcitx::SimpleAction::Activated>([this, command = item.command](fcitx::InputContext* ic) { runMenuCommand(command, ic); });
        instance_->userInterfaceManager().registerAction("projectkey-menu-" + std::to_string(static_cast<unsigned>(item.command)), &action);
      }
      action.setShortText(item.title);
      action.setCheckable(item.checkable);
      action.setChecked(item.checked);
      menu.addAction(fcitx::StatusGroup::InputMethod, &action);
    }
    menu.addAction(fcitx::StatusGroup::InputMethod, &checkAction_);
    shownFullWidth_ = environment_.fullWidth;
    ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
  }
  void runMenuCommand(MenuCommand command, fcitx::InputContext* ic) {
    switch (command) {
      case MenuCommand::kSimplified:
      case MenuCommand::kFullWidth: {
        if (!ic || instance_->inputMethodEngine(ic) != this) return;
        Session* session = ic->propertyFor(&factory_);
        Active active(session);
        if (command == MenuCommand::kSimplified) {
          session->controller.toggleSimplified();
        } else {
          session->controller.toggleFullWidth();
        }
        syncMenu(ic);
        return;
      }
      case MenuCommand::kUpdate:  // the settings window's 關於 updates to it
      case MenuCommand::kSettings:
        fcitx::startProcess({PROJECTKEY_SETTINGS});
        return;
      case MenuCommand::kEditPhrases:
        EditUserFile("phrases.txt");
        return;
      case MenuCommand::kEditExcluded:
        EditUserFile("exclude-phrases.txt");
        return;
      case MenuCommand::kSeparator:
        return;
    }
  }
  void checkForUpdate() {
    if (!settings_.flag(Setting::kCheckForUpdates)) return;
    updates_.run([this](const std::string& version) {
      newerRelease_ = version;
      // The menu of the app typed in now; others get the item as Project Key next turns on in them.
      fcitx::InputContext* ic = instance_->mostRecentInputContext();
      if (!ic || instance_->inputMethodEngine(ic) != this || !settings_.flag(Setting::kCheckForUpdates)) return;
      syncMenu(ic);
    });
  }
  void reloadAdvanced() {
    dictation_.reload();
  }
  // A step of dictation (Client::dictate), from the session of ic. While recording, the session that
  // has the focus (or else the one it started in) gets the microphone's level to draw.
  bool dictate(DictationStep step, fcitx::InputContext& ic) {
    switch (step) {
      case DictationStep::kRecord: {
        if (!dictation_.record()) return false;
        dictating_ = ic.watch();
        // Kept, not destroyed, between recordings: the tick may stop the recording it runs for.
        uint64_t next = fcitx::now(CLOCK_MONOTONIC) + kDictationTickUs;
        if (dictationTimer_) {
          dictationTimer_->setTime(next);
          dictationTimer_->setOneShot();
          return true;
        }
        // An accuracy of 0 means sd-event's default, 250ms, which would coalesce the ticks.
        dictationTimer_ = instance_->eventLoop().addTimeEvent(CLOCK_MONOTONIC, next, 1000, [this](fcitx::EventSourceTime* timer, uint64_t) {
          if (Session* session = dictationSession()) {
            Active active(session);
            session->controller.dictationTick(dictation_.level());
          }
          DictationState::Phase phase = environment_.dictation.phase;
          if (phase == DictationState::kHolding || phase == DictationState::kHandsFree) {
            timer->setNextInterval(kDictationTickUs);
            timer->setOneShot();
          }
          return true;
        });
        return true;
      }
      case DictationStep::kTranscribe:
        if (dictationTimer_) dictationTimer_->setEnabled(false);
        dictation_.transcribe(DictationWords(environment_), [this](const std::string& text) {
          // Wayland's input method drops what is committed to a field without the focus: there it
          // waits for one of Project Key's to have it. Elsewhere it goes where it was said.
          fcitx::InputContext* said = dictating_.get();
          bool dropsUnfocused = said && std::string_view(said->frontend()).starts_with("wayland");  // wayland, wayland_v2
          if (Session* session = dictationSession(dropsUnfocused)) {
            Active active(session);
            session->controller.insertDictation(text);
            return;
          }
          if (!text.empty()) unfocusedDictation_ = text;
          environment_.dictation = {};
          panel_.hideBadge();
        });
        return true;
      case DictationStep::kCancel:
        if (dictationTimer_) dictationTimer_->setEnabled(false);
        dictation_.cancel();
        return true;
    }
    return false;
  }
  // What dictation shows in and types into: the field that has the focus, else (unless focused) the
  // one it started in.
  Session* dictationSession(bool focused = false) {
    for (fcitx::InputContext* ic : {instance_->mostRecentInputContext(), dictating_.get()}) {
      if (ic && instance_->inputMethodEngine(ic) == this && (!focused || ic->hasFocus())) return ic->propertyFor(&factory_);
    }
    return nullptr;
  }

  // The Fcitx5 menu's 檢查 Project Key 安裝: what an install needs, as a notification. ic is
  // the app the menu was opened for, whose candidates may go to Fcitx5's panel instead.
  void checkInstall(fcitx::InputContext* ic) {
    std::vector<std::string> problems;
    if (!environment_.lm || !environment_.lm->isDataModelLoaded()) {
      problems.push_back(std::string("詞庫沒有載入（") + PROJECTKEY_DATA_DIR + "/data.txt）：請重新安裝");
    }
    if (!spelling_.ok()) problems.push_back("沒有英文字典（Debian／Ubuntu 的 hunspell-en-us）：不會出現 Tab 英文提示");
    if (access(PROJECTKEY_SETTINGS, X_OK) != 0) problems.push_back("找不到設定程式 " + std::string(PROJECTKEY_SETTINGS));
    for (std::string& problem : panel_.problems()) problems.push_back(std::move(problem));
    std::string notes;
    if (ic && panel_.ok() && !panel_.shows(*ic)) {
      notes = "這個 App 的候選字用 Fcitx5 的候選面板。";
      fcitx::RawConfig classicUi;
      fcitx::readAsIni(classicUi, "conf/classicui.conf");
      const std::string* theme = classicUi.valueByPath("Theme");
      if (!theme || *theme != "projectkey") {
        problems.push_back("Fcitx5 的主題不是 Project Key：在 Fcitx5 設定的「附加元件 → 經典使用者介面 → 主題」選 Project Key");
      }
    }
    std::string summary = problems.empty() ? "Project Key 已安裝完成" : "Project Key 安裝有 " + std::to_string(problems.size()) + " 個問題";
    // Lines between, none after: a notification server may show a trailing newline as an empty line.
    std::string body = problems.empty() ? "詞庫、英文字典、字型、候選字窗與設定程式都正常。" : "";
    for (const std::string& problem : problems) body += (body.empty() ? "• " : "\n• ") + problem;
    if (!notes.empty()) body += "\n" + notes;
    FCITX_INFO() << summary << "\n" << body;
    if (fcitx::AddonInstance* notifications = this->notifications()) {
      notifications->call<fcitx::INotifications::sendNotification>("Project Key", 0, "fcitx-projectkey", summary, body,
                                                                   std::vector<std::string>{}, -1, nullptr, nullptr);
    }
  }

  fcitx::Instance* instance_;
  Config config_;
  ConfigSettings settings_;
  Spelling spelling_;
  Panel panel_;  // before the sessions that show it
  Environment environment_;
  fcitx::FactoryFor<Session> factory_;
  std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>> shiftWatcher_, caretWatcher_, switchWatcher_, announcementWatcher_;
  fcitx::InputContext* announcing_ = nullptr;  // switched to or from Project Key, until Fcitx5 announces it
  bool leaving_ = false;                        // from it
  std::unique_ptr<fcitx::EventSource> announced_;
  std::unique_ptr<fcitx::EventSource> refined_;  // until the last key's composition is reranked
  std::map<MenuCommand, fcitx::SimpleAction> menuActions_;
  fcitx::SimpleAction checkAction_;
  bool shownFullWidth_ = false;  // what the menu's 全形 shows
  std::string newerRelease_;  // the version the menu offers to update to, once found
  std::unique_ptr<fcitx::EventSourceTime> updateTimer_;
  Dictation dictation_{instance_->eventLoop()};
  bool dictationComboHeld_ = false;  // isDictationKey's
  Session::Dictate dictate_ = [this](DictationStep step, fcitx::InputContext& ic) { return dictate(step, ic); };
  fcitx::TrackableObjectReference<fcitx::InputContext> dictating_;  // where the recording started
  std::optional<std::string> unfocusedDictation_;  // said while no field of Project Key's had the focus
  std::unique_ptr<fcitx::EventSourceTime> dictationTimer_;  // while recording
  UpdateCheck updates_{instance_->eventLoop()};
  SettingsObject settingsObject_{environment_, config_, [this] { reloadAdvanced(); }};
};

class Factory : public fcitx::AddonFactory {
  fcitx::AddonInstance* create(fcitx::AddonManager* manager) override { return new Engine(manager->instance()); }
};

}  // namespace ProjectKey

FCITX_ADDON_FACTORY(ProjectKey::Factory);
