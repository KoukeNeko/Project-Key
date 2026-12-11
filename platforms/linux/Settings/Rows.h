// The settings window's groups and rows, shared by the Qt window (Qt.cpp, for
// KDE) and the GTK window (Gtk.cpp, for GNOME and other GTK desktops), and
// matching the macOS and Windows settings. Keys and values are the addon's
// config names (Config in Sources/ProjectKey.cpp), which both windows read and
// write through Fcitx5's controller on D-Bus.
#pragma once

#include <algorithm>
#include <cctype>
#include <iterator>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "Models.h"
#include "PanelMetrics.h"

namespace ProjectKey::SettingsRows {

constexpr char kFcitx[] = "org.fcitx.Fcitx5";
constexpr char kConfig[] = "fcitx://config/addon/projectkey";
constexpr char kReleases[] = "https://api.github.com/repos/KoukeNeko/Project-Key/releases/latest";
constexpr char kAllReleases[] = "https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30";
constexpr char kEngineUrl[] = "https://github.com/openvanilla/McBopomofo";
// install.sh, which also updates whatever it or a package installed. It asks for the sudo
// password, so the settings window copies it for a terminal rather than running it.
constexpr char kInstallCommand[] =
    "curl -fsSL https://github.com/KoukeNeko/Project-Key/releases/latest/download/install.sh | sh";

// $XDG_DATA_HOME/projectkey, which the addon (Sources/ProjectKey.cpp) keeps personal.txt and phrases.txt in too; empty without a home.
inline std::filesystem::path UserData() {
  if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data) return std::filesystem::path(data) / "projectkey";
  if (const char* home = std::getenv("HOME")) return std::filesystem::path(home) / ".local/share/projectkey";
  return {};
}

// Where the models the settings windows download go; the engine uses the newest of them
// and the installed ones (core/engine/Models.h).
inline std::filesystem::path DownloadedModels() {
  std::filesystem::path data = UserData();
  return data.empty() ? data : data / "models";
}

// A model downloaded apart from the 選字模型 and never bundled: a speech model
// (core/engine/SpeechModel.h). It goes in a folder of its own, a release per folder as for the
// models, and the addon uses the newest (NewestDownload). Its row offers <prefix>YYYY-MM-DD
// releases published with all its files.
struct AddOn {
  const char* title;   // the row's
  const char* folder;  // under UserData()
  const char* prefix;
  std::vector<const char*> files;
  const char* removeTitle, *removeBody;  // 移除's question, as on macOS and Windows
  std::filesystem::path downloaded() const {
    std::filesystem::path data = UserData();
    return data.empty() ? data : data / folder;
  }
};
// The speech models Setting::kSpeechModel chooses between, in its order, in SpeechFolder's folders
// (core/engine/Controller.h).
inline const AddOn kSpeechModels[] = {
    {"台灣黑熊 BlackBear-ASR", "blackbear", "blackbear-", {"speech.gguf", "speech-encoder.gguf"}, "移除台灣黑熊？", "選用它時，按住語音輸入鍵不再錄音輸入。"},
    {"Qwen3-ASR 0.6B", "speech", "speech-", {"speech.gguf", "speech-encoder.gguf"}, "移除 Qwen3-ASR？", "選用它時，按住語音輸入鍵不再錄音輸入。"},
};

// A kSpeechModel row's, by its key: the folder.
inline const AddOn& SpeechAddOn(const std::string& folder) { return folder == kSpeechModels[1].folder ? kSpeechModels[1] : kSpeechModels[0]; }

inline std::filesystem::path DownloadedSpeech(int model) { return kSpeechModels[model == 1 ? 1 : 0].downloaded(); }

// The user's own words, phrases.txt (core/engine Lexicon::loadUserPhrases), or the words never
// offered, exclude-phrases.txt, which the addon reads again on the next composition after a
// save; made first when missing. Empty when it cannot be made.
inline std::filesystem::path MadeUserFile(const std::string& name) {
  std::filesystem::path data = UserData();
  if (data.empty()) return {};
  std::filesystem::path file = data / name;
  std::error_code error;
  if (std::filesystem::exists(file, error)) return file;
  std::filesystem::create_directories(data, error);
  std::ofstream out(file);
  if (name == "phrases.txt") {
    out << "# 每行一個詞：詞、空白、注音或拼音\n# 音節以 - 連接，中間不留空白\n# 注音一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 拼音依目前選用的方案；聲調寫成音節後的 1 到 5（輕聲寫 5），不寫則不限聲調\n# 例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ，或 小鍵 xiao3-jian4\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n";
  } else {
    out << "# 每行一個不要出現的詞：詞、空白、注音或拼音，格式同自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n";
  }
  return out.good() ? file : std::filesystem::path();
}

// The folder of the user's files, made first when missing; empty when it cannot be made.
inline std::filesystem::path MadeUserFolder() {
  std::filesystem::path data = UserData();
  std::error_code error;
  if (!data.empty()) std::filesystem::create_directories(data, error);
  return error ? std::filesystem::path() : data;
}

inline std::filesystem::path ModelsInUse() {
  return ProjectKey::ModelsDirectory(PROJECTKEY_DATA_DIR, DownloadedModels());
}

// The 選字模型 row while nothing newer is offered.
inline std::string InstalledModelsText() {
  std::filesystem::path dir = ModelsInUse();
  if (!std::filesystem::exists(dir / "bigram.bin") || !std::filesystem::exists(dir / "chars.bin")) return "未安裝";
  std::string version = ProjectKey::ModelsVersion(dir);
  return version.empty() ? "已安裝" : version;
}

struct ModelsFile {
  std::string name, digest, url;  // digest: sha256:<hex>, as GitHub gives it
  long long size = 0;
};

struct ModelsRelease {
  std::string tag;
  bool draft = false;
  std::vector<ModelsFile> files;
};

struct NewerModels {
  std::string date;  // empty when nothing newer is published
  std::vector<ModelsFile> files;
  long long bytes() const {
    long long total = 0;
    for (const ModelsFile& file : files) total += file.size;
    return total;
  }
};

// The release metadata is fetched, so what it names must stay inside the download folder and come over TLS.
inline bool SafeDate(const std::string& date) {
  if (date.size() != 10) return false;
  for (size_t i = 0; i < date.size(); i++) {
    if (!(i == 4 || i == 7 ? date[i] == '-' : std::isdigit(static_cast<unsigned char>(date[i])))) return false;
  }
  return true;
}

inline bool SafeFile(const ModelsFile& file) {
  return !file.name.empty() && file.name.find_first_of("/\\") == std::string::npos && file.name.find("..") == std::string::npos &&
         file.url.rfind("https://", 0) == 0;
}

// The newest <prefix>YYYY-MM-DD release with all the files named, when newer than inUse.
inline NewerModels FindNewer(const std::vector<ModelsRelease>& releases, const std::string& prefix,
                             const std::vector<std::string>& required, const std::string& inUse) {
  NewerModels newest;
  std::string newestTag;
  for (const ModelsRelease& release : releases) {
    auto has = [&](const std::string& name) {
      return std::any_of(release.files.begin(), release.files.end(), [&](const ModelsFile& file) { return file.name == name && SafeFile(file); });
    };
    if (release.tag.rfind(prefix, 0) != 0 || release.draft || release.tag <= newestTag) continue;
    if (!SafeDate(release.tag.substr(prefix.size())) || !std::all_of(required.begin(), required.end(), has)) continue;
    newestTag = release.tag;
    newest.files.clear();
    for (const ModelsFile& file : release.files) {
      if (SafeFile(file)) newest.files.push_back(file);
    }
  }
  newest.date = newestTag.empty() ? "" : newestTag.substr(prefix.size());
  if (newest.date <= inUse) return {};
  return newest;
}

// The newest models-YYYY-MM-DD release fetch-models.sh published with all three files, when newer
// than the models in use.
inline NewerModels FindNewerModels(const std::vector<ModelsRelease>& releases) {
  return FindNewer(releases, "models-", {"data.txt", "bigram.bin", "chars.bin"}, ProjectKey::ModelsVersion(ModelsInUse()));
}

// The add-on's version, empty when none is downloaded.
inline std::string AddOnVersion(const AddOn& addOn) {
  std::filesystem::path dir = ProjectKey::NewestDownload(addOn.downloaded());
  return dir.empty() ? "" : ProjectKey::ModelsVersion(dir);
}

// Its row while nothing newer is offered.
inline std::string InstalledAddOnText(const AddOn& addOn) {
  std::string version = AddOnVersion(addOn);
  return version.empty() ? "未安裝" : version;
}

inline NewerModels FindNewerAddOn(const std::vector<ModelsRelease>& releases, const AddOn& addOn) {
  return FindNewer(releases, addOn.prefix, std::vector<std::string>(addOn.files.begin(), addOn.files.end()), AddOnVersion(addOn));
}

// Removes every one of it downloaded; false when one could not be removed.
inline bool RemoveAddOn(const AddOn& addOn) {
  std::error_code error;
  std::filesystem::remove_all(addOn.downloaded(), error);
  return !error;
}

// An empty <folder>/<date>.partial to download into, after removing any download cut short
// before; empty on failure.
inline std::filesystem::path StartModels(const std::string& date, const std::filesystem::path& folder = DownloadedModels()) {
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
    if (entry.path().extension() == ".partial") std::filesystem::remove_all(entry.path(), error);
  }
  std::filesystem::path partial = folder / (date + ".partial");
  return std::filesystem::create_directories(partial, error) ? partial : std::filesystem::path();
}

// Completes the download: models-version.txt last, then the folder named after it (Models.h).
inline bool FinishModels(const std::string& date, const std::filesystem::path& folder = DownloadedModels()) {
  std::filesystem::path partial = folder / (date + ".partial"), done = folder / date;
  if (!(std::ofstream(partial / "models-version.txt") << date << "\n")) return false;
  std::error_code error;
  std::filesystem::remove_all(done, error);
  std::filesystem::rename(partial, done, error);
  return !error;
}

inline void AbandonModels(const std::string& date, const std::filesystem::path& folder = DownloadedModels()) {
  std::error_code error;
  std::filesystem::remove_all(folder / (date + ".partial"), error);
}

// Homebrew's prefix when this program runs from its fcitx5-projectkey keg, which updates with
// `brew upgrade`; empty when Project Key was installed otherwise, which offers kInstallCommand.
inline std::filesystem::path HomebrewPrefix() {
  std::error_code error;
  std::string self = std::filesystem::read_symlink("/proc/self/exe", error).string();
  size_t cellar = self.find("/Cellar/fcitx5-projectkey/");
  if (error || cellar == std::string::npos) return {};
  std::filesystem::path prefix = self.substr(0, cellar);
  return std::filesystem::exists(prefix / "bin/brew", error) ? prefix : std::filesystem::path();
}

inline std::string ShellQuoted(const std::string& text) {
  std::string quoted = "'";
  for (char c : text) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return quoted + "'";
}

// The update as a shell command: Homebrew builds the newest release from source (a few minutes)
// and projectkey-link links its files where Fcitx5 and GNOME read them. What they print goes to
// ~/.cache/projectkey-update.log, for when it fails.
inline std::string UpdateCommand(const std::filesystem::path& prefix) {
  const char* cache = std::getenv("XDG_CACHE_HOME");
  const char* home = std::getenv("HOME");
  std::filesystem::path log = cache && *cache ? std::filesystem::path(cache) : std::filesystem::path(home ? home : "/tmp") / ".cache";
  return "mkdir -p " + ShellQuoted(log.string()) + " && { " + ShellQuoted((prefix / "bin/brew").string()) +
         " upgrade fcitx5-projectkey && " + ShellQuoted((prefix / "bin/projectkey-link").string()) + "; } > " +
         ShellQuoted((log / "projectkey-update.log").string()) + " 2>&1";
}

// The settings window of the version just installed, to open once the update is done.
inline std::string UpdatedSettings(const std::filesystem::path& prefix) {
  return (prefix / "opt/fcitx5-projectkey/bin/projectkey-settings").string();
}

// The welcome window (--welcome, which projectkey-link suggests after installing): adds Project
// Key to Fcitx5's input methods, waits for the user to switch to it, and offers a box to try
// it in, as on macOS (WelcomeForm.swift) and Windows (WelcomeWindow.xaml).
constexpr char kInputMethod[] = "projectkey";  // Fcitx5's name for it (projectkey.conf)

// 0 add it, 1 switch to it, 2 try it, 3 done.
inline int WelcomeStep(bool added, bool inUse, bool tried) {
  return !added ? 0 : !tried && !inUse ? 1 : !tried ? 2 : 3;
}

// 恢復原廠設定's question, as on macOS (SettingsForm.swift) and Windows (MainWindow.xaml.cs). 恢復設定
// asks the addon for its defaults (ResetSettings on /projectkey); 一併刪除資料 also removes the user's
// files and has the addon forget the choices it holds (ClearChoices). The downloaded models stay.
constexpr char kRestoreTitle[] = "恢復原廠設定？";
constexpr char kRestoreBody[] = "設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞與選字紀錄，無法復原；下載的選字模型保留。";

// 一併刪除資料's files: phrases.txt, exclude-phrases.txt and personal.txt. False when one could not be removed.
inline bool RemoveUserData() {
  std::filesystem::path data = UserData();
  if (data.empty()) return true;
  bool removed = true;
  for (const char* name : {"phrases.txt", "exclude-phrases.txt", "personal.txt"}) {
    std::error_code error;
    std::filesystem::remove(data / name, error);  // false, without an error, when it is not there
    if (error) removed = false;
  }
  return removed;
}

// A choice of 按鍵's 輸入方式, and the 鍵盤排列 or 方案 under it that make up the config's one value
// (#12). A method with one value, as 與繁體相同, shows no row under it.
struct InputMethod {
  const char* name;
  const char* layoutsTitle;
  std::vector<const char*> values;  // the config's names of its layouts
  std::vector<const char*> shown = {};  // what the list says, when not the names
};

// The method and its layout the config's value names; the first ones when it names none.
inline std::pair<size_t, size_t> FindLayout(const std::vector<InputMethod>& methods, const std::string& value) {
  for (size_t method = 0; method < methods.size(); method++) {
    for (size_t layout = 0; layout < methods[method].values.size(); layout++) {
      if (value == methods[method].values[layout]) return {method, layout};
    }
  }
  return {0, 0};
}

struct Row {
  // kHeading begins another group on the page, under its title; an empty title for none.
  // kInputMethod is two rows: the 輸入方式 and, under it, the method's layouts.
  enum Kind {
    kToggle, kChoice, kKey, kShortcut, kClearChoices, kEditPhrases, kShowFolder, kRestore, kSpeechModel, kHeading, kInputMethod,
    kThemeColor,  // a swatch for each of values, then the color CustomThemeColor keeps (ThemeSwatches)
  } kind;
  const char* key;  // empty for kClearChoices, kShowFolder, kRestore and kHeading; the file's name for kEditPhrases
  const char* title;
  const char* detail = nullptr;              // a line under the row
  std::vector<const char*> values = {};      // kChoice: the config's names for its options
  std::vector<const char*> shown = {};       // kChoice: what the list says, when not the names
  const char* enabledWith = nullptr;         // the kToggle row's key that enables this row while on; null for always
  const std::vector<InputMethod>* methods = nullptr;  // kInputMethod's
};

// A kKey or kShortcut row's key as it shows, from the config's form (Fcitx5's: modifiers and a
// keysym name, which X and GDK share, joined by +), with the sides of lone modifiers spelled out.
inline std::string KeyLabel(const std::string& key) {
  static const std::pair<const char*, const char*> kNames[] = {
      {"Alt", "Alt"}, {"Control", "Ctrl"}, {"Super", "Super"}, {"Shift", "Shift"}, {"Meta", "Meta"}, {"Hyper", "Hyper"}};
  if (key.empty()) return "未設定";
  std::string label;
  for (size_t start = 0; start < key.size();) {
    size_t end = key.find('+', start + 1);  // a key named + alone is not a separator
    if (end == std::string::npos) end = key.size();
    std::string part = key.substr(start, end - start), shown = part;
    for (const auto& [prefix, name] : kNames) {
      if (part == prefix) shown = name;
      if (part == std::string(prefix) + "_L") shown = std::string("左 ") + name;
      if (part == std::string(prefix) + "_R") shown = std::string("右 ") + name;
    }
    // ASCII's symbols by their keysym names, in the order of kSymbolNames.
    static const char kSymbols[] = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
    static const char* const kSymbolNames[] = {
        "exclam",      "quotedbl",  "numbersign",   "dollar",     "percent",     "ampersand", "apostrophe", "parenleft",
        "parenright",  "asterisk",  "plus",         "comma",      "minus",       "period",    "slash",      "colon",
        "semicolon",   "less",      "equal",        "greater",    "question",    "at",        "bracketleft", "backslash",
        "bracketright", "asciicircum", "underscore", "grave",     "braceleft",   "bar",       "braceright", "asciitilde"};
    for (size_t i = 0; i < std::size(kSymbolNames); ++i) {
      if (part == kSymbolNames[i]) shown = std::string(1, kSymbols[i]);
    }
    label += (label.empty() ? "" : "+") + shown;
    start = end + 1;
  }
  return label;
}

// What a key pressed, or a modifier released, while a row records becomes, in the config's form;
// empty while the row waits for another. A key that would no longer type is taken only with Ctrl,
// Alt or Super. A kKey row is held: a modifier released with no key after it, so that it can start
// a combination too, a key that types nothing, or a combination. A kShortcut row is a key that types
// nothing, a combination, or a symbol typed with Shift (~).
inline std::string RecordedKey(bool shortcut, const std::string& name, bool modifier, bool released, bool types, bool control,
                               bool alt, bool super, bool shift) {
  if (modifier) return released && !shortcut ? name : "";
  bool letter = name.size() == 1 && std::isalpha(static_cast<unsigned char>(name[0]));
  if (released || (types && !control && !alt && !super && !(shortcut && shift && !letter))) return "";
  // A symbol's keysym has Shift in it already (colon, not Shift+semicolon), as Fcitx5 matches it.
  return std::string(control ? "Control+" : "") + (alt ? "Alt+" : "") + (super ? "Super+" : "") +
         (shift && (letter || !types) ? "Shift+" : "") + name;
}

// What a recording row shows: the modifiers held so far, as KeyLabel names them, while it waits for the rest.
inline std::string RecordingLabel(bool control, bool alt, bool super, bool shift) {
  std::string held = std::string(control ? "Ctrl+" : "") + (alt ? "Alt+" : "") + (super ? "Super+" : "") + (shift ? "Shift+" : "");
  return held.empty() ? "請按壓組合鍵" : held + "…";
}

// On 關於, under 更新, rather than in a group of its own (Setting::kCheckForUpdates).
// The order of kThemeColor's swatches, by Metrics::Colors::ThemeColor (its values' order), as macOS and
// Windows show them: the system's accent first, the user's own last.
inline const std::vector<int> kThemeSwatches = {Metrics::Colors::kSystemTheme, 0, 1, 2, 3, 4, 5, 6, Metrics::Colors::kCustomTheme};

// A kThemeColor row's swatches: 主題色's, and for 切換提示色 (Metrics::Colors::BadgeColor) the theme's and 白 first, as on Windows.
inline std::vector<int> ThemeSwatches(const Row& row) {
  std::vector<int> swatches = kThemeSwatches;
  if (row.values.size() > Metrics::Colors::kMonochrome) swatches.insert(swatches.begin(), {Metrics::Colors::kFollowTheme, Metrics::Colors::kMonochrome});
  return swatches;
}

// The key keeping a kThemeColor row's 自訂 color: CustomThemeColor, CustomBadgeColor.
inline std::string CustomColorKey(const Row& row) {
  return std::string("Custom") + row.key;
}

// CustomThemeColor's config value (Fcitx5's #rrggbbaa) as 0xRRGGBB; the default, teal, when it is not one.
inline uint32_t CustomThemeColor(const std::string& value) {
  if (value.size() < 7 || value[0] != '#') return Metrics::Colors::kAccent;
  char* end = nullptr;
  unsigned long rgb = std::strtoul(value.substr(1, 6).c_str(), &end, 16);
  return *end ? Metrics::Colors::kAccent : static_cast<uint32_t>(rgb);
}

// What the kThemeColor row says under its swatches: the choice's name, or 自訂 and its #RRGGBB.
inline std::string ThemeColorName(const char* name, int choice, uint32_t custom) {
  if (choice != Metrics::Colors::kCustomTheme) return name;
  char hex[8];
  std::snprintf(hex, sizeof hex, "#%06X", custom & 0xffffff);
  return std::string(name) + " " + hex;
}

inline const Row kCheckForUpdatesRow{Row::kToggle, "CheckForUpdates", "自動檢查更新"};

// A page of the settings window, listed in its sidebar under its icon (a theme's icon name).
struct Group {
  const char* title;
  const char* icon;
  std::vector<Row> rows;
  bool startsRun = false;  // set apart from the pages above it, as the runs are on macOS
};

inline const std::vector<Group>& Groups() {
  static const std::vector<const char*> proofModes = {"永遠", "有可疑字時", "關閉"};
  static const std::vector<InputMethod> methods = {
      {"注音", "鍵盤排列", {"大千", "倚天", "許氏", "倚天 26 鍵", "IBM"}},
      {"拼音（Beta）", "方案", {"漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"}},
      {"雙拼", "方案", {"微軟雙拼", "搜狗雙拼", "小鶴雙拼", "自然碼雙拼", "紫光雙拼", "智能 ABC 雙拼", "拼音加加雙拼", "國標雙拼"},
       {"微軟", "搜狗", "小鶴", "自然碼", "紫光", "智能 ABC", "拼音加加", "國標"}},
  };
  static const std::vector<InputMethod> simplifiedMethods = [] {
    std::vector<InputMethod> choices = {{"與繁體相同", "", {"與繁體相同"}}};
    choices.insert(choices.end(), methods.begin(), methods.end());
    return choices;
  }();
  static const std::vector<Group> groups = {
      {"輸入方式", "input-keyboard-symbolic",
       {
           {Row::kHeading, "", "繁體中文"},
           {Row::kInputMethod, "KeyboardLayout", "輸入方式", nullptr, {}, {}, nullptr, &methods},
           {Row::kHeading, "", "簡體中文"},
           {Row::kToggle, "Simplified", "啟用繁簡輸出切換", "開啟後預設輸出簡體，可用選單或快捷鍵切回繁體"},
           {Row::kInputMethod, "SimplifiedKeyboardLayout", "輸入方式", nullptr, {}, {}, "Simplified", &simplifiedMethods},
           {Row::kToggle, "SimplifiedToggle", "快捷鍵切換繁簡", nullptr, {}, {}, "Simplified"},
           {Row::kShortcut, "SimplifiedKey", "繁簡切換鍵", nullptr, {}, {}, "Simplified"},
       }},
      {"中英與全形", "preferences-desktop-locale-symbolic",
       {
           {Row::kHeading, "", "英文模式"},
           {Row::kToggle, "EnglishMode", "啟用", "關閉時只打中文（Beta）"},
           {Row::kToggle, "CapsLockToggle", "Caps Lock 切換中英", "在英文和上次的中文或日文間切換，開啟時大寫用 Shift", {}, {}, "EnglishMode"},
           {Row::kToggle, "ShiftToggle", "單按 Shift 切換中英", "打字後按一下回到上一個模式，連按輪流切換", {}, {}, "EnglishMode"},
           {Row::kHeading, "", ""},
           {Row::kToggle, "FullWidthToggle", "Shift+Space 切換全形", "全形時英數與符號打成全形"},
           {Row::kToggle, "ModePerApp", "各 App 分開記住中英與全形", "切回 App 時恢復它上次的狀態"},
           {Row::kChoice, "Japanese", "日文輸入（Beta）", "多一個「あ」模式：打羅馬字或注音成假名與漢字，打錯中、日模式時按 Tab 轉換。沒開單按 Shift 時，Caps Lock 依序切換中、英、日", {"關閉", "羅馬字", "注音"}, {"關閉", "羅馬字（shi：し）", "注音（ㄒㄧ：し）"}},
           {Row::kHeading, "", "Tab 轉換"},
           {Row::kToggle, "EnglishToZhuyin", "英文轉注音", "英文模式打的 ji3 按 Tab 成「我」，開日文時 kitte 成「切手」", {}, {}, "EnglishMode"},
           {Row::kToggle, "ZhuyinToEnglish", "注音轉英文", "中文或日文（羅馬字）模式打的 hello 按 Tab 成英文"},
       }},
      {"打字", "document-edit-symbolic",
       {
           {Row::kToggle, "OmitTones", "省略聲調", "ㄕㄉㄜ 直接成「是的」"},
           {Row::kToggle, "Abbreviated", "簡拼", "ㄨㄇ 成「我們」"},
           {Row::kToggle, "FuzzySounds", "近似音", "ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出"},
           {Row::kToggle, "EmojiList", "表情符號表"},
           {Row::kShortcut, "EmojiKey", "表情符號表鍵", nullptr, {}, {}, "EmojiList"},
       }},
#ifdef PROJECTKEY_ADVANCED_MODEL
      {"語音輸入", "audio-input-microphone-symbolic",
       {
           {Row::kToggle, "Dictation", "語音輸入（Beta）", "按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音"},
           {Row::kKey, "DictationKey", "語音輸入鍵", "開啟語音輸入時只用來錄音，App 收不到"},
           {Row::kChoice, "SpeechModel", "語音模型", "語音輸入使用的模型；可兩個都下載，切換後立即改用", {"台灣黑熊", "Qwen3-ASR"}},
           // AddOnRow: its version, or a download
           {Row::kSpeechModel, "blackbear", kSpeechModels[0].title, "OpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB"},
           {Row::kSpeechModel, "speech", kSpeechModels[1].title, "約 1 GB"},
       }},
#endif
      {"候選視窗", "view-grid-symbolic",
       {
           {Row::kChoice, "CandidatePosition", "位置", "開啟候選時選游標後或游標前的詞", {"游標後", "游標前"}, {"游標後（Windows）", "游標前（macOS）"}},
           {Row::kChoice, "Vertical", "候選字排列", "直式一行一個候選字，↑↓ 選字，←→ 換頁", {"橫式", "直式"}},
           {Row::kChoice, "GridColumns", "每列欄數", nullptr, {"6", "7", "8", "9"}},
           {Row::kChoice, "RowWidth", "候選列寬度", "自動隨候選字長短排列；固定時每格等寬", {"自動", "固定"}},
           {Row::kChoice, "Appearance", "外觀", "模糊需要 KDE、GNOME、niri，或開了輸入法模糊的 Hyprland。", {"自動", "淺色", "深色", "模糊"}},
           {Row::kThemeColor, "ThemeColor", "主題色", nullptr, {"青綠", "藍", "紫", "粉", "橘", "綠", "石墨", "跟隨系統", "自訂"}},
           {Row::kThemeColor, "BadgeColor", "切換提示色", "切換中英或全形時的浮動提示顏色",
            {"青綠", "藍", "紫", "粉", "橘", "綠", "石墨", "跟隨系統", "自訂", "跟隨主題色", "白"}},
           {Row::kHeading, "", "整句預覽"},
           {Row::kChoice, "ProofPreview", "輸入時", "候選視窗上方列出整句，標出可疑字", proofModes},
           {Row::kChoice, "ChoosingProof", "選字時", nullptr, proofModes},
           {Row::kToggle, "InputWindow", "獨立輸入視窗", "整句只顯示在候選視窗，App 內先放一個空白"},
       },
       true},
      {"選字", "view-list-ordered-symbolic",
       {
           {Row::kToggle, "NextDoubtful", "選完跳到下一個可疑處", "選字後移到下一個可能選錯的字"},
           {Row::kToggle, "AssociatedPhrases", "聯想詞", "送出後列出常接的詞，Shift 加數字選取"},
           {Row::kToggle, "KeypadPicks", "數字鍵盤選字", "打字時用數字鍵盤選候選列的字"},
           {Row::kToggle, "WheelScroll", "滾輪捲動候選列", "在候選視窗上捲動時逐列移動"},
           {Row::kChoice, "SpaceAction", "空白鍵", "組字時按空白鍵的動作；注音還沒打完時一律當作一聲，選「無動作」時按 ↓ 選字",
            {"選字", "輸入空白", "送出整句", "無動作"}},
           {Row::kChoice, "ReturnAction", "Enter 鍵", "組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字", {"原樣送出", "送出整句"}},
       }},
      {"詞庫", "accessories-dictionary-symbolic",
       {
           {Row::kToggle, "RememberChoices", "記住選過的字", "選過的字之後排在前面"},
           {Row::kClearChoices, "", "選字紀錄"},
           {Row::kHeading, "", ""},
           {Row::kEditPhrases, "phrases.txt", "自訂詞", "每行一個詞和注音或拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ"},
           {Row::kEditPhrases, "exclude-phrases.txt", "排除詞", "選字時按 Delete 也會加入"},
           {Row::kShowFolder, "", "資料夾", "自訂詞、排除詞與選字紀錄存放處"},
       }},
      // Shown under 關於, the page the window adds last; the icon is that page's.
      {"重設", "help-about-symbolic", {{Row::kRestore, "", "恢復原廠設定"}}, true},
  };
  return groups;
}

}  // namespace ProjectKey::SettingsRows
