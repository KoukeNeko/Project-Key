#include "Controller.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_set>

#include "Models.h"
#include "PanelMetrics.h"
#include "Utf8.h"

namespace ProjectKey {

namespace {

// Shift's punctuation in JIS かな, as the key romaji types it with: Shift+, is 、 as , is.
char KanaPunctuationKey(char key) {
  switch (key) {
    case '<': return ',';
    case '>': return '.';
    case '?': return '/';
    case '}': return '[';
    case '|': return ']';
    default: return key;
  }
}

std::u16string ToUtf16(const std::string& s) {
  std::u16string out;
  for (size_t i = 0; i < s.size();) {
    char32_t cp = NextCodePoint(s, i);
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out += static_cast<char16_t>(0xd800 + (cp >> 10));
      out += static_cast<char16_t>(0xdc00 + (cp & 0x3ff));
    } else {
      out += static_cast<char16_t>(cp);
    }
  }
  return out;
}

std::string ToUtf8(const std::u16string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    char32_t cp = s[i];
    if (cp >= 0xd800 && cp < 0xdc00 && i + 1 < s.size() && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000) {
      cp = 0x10000 + ((cp - 0xd800) << 10) + (s[++i] - 0xdc00);
    }
    if (cp < 0x80) {
      out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      out += static_cast<char>(0xc0 | cp >> 6);
      out += static_cast<char>(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
      out += static_cast<char>(0xe0 | cp >> 12);
      out += static_cast<char>(0x80 | (cp >> 6 & 0x3f));
      out += static_cast<char>(0x80 | (cp & 0x3f));
    } else {
      out += static_cast<char>(0xf0 | cp >> 18);
      out += static_cast<char>(0x80 | (cp >> 12 & 0x3f));
      out += static_cast<char>(0x80 | (cp >> 6 & 0x3f));
      out += static_cast<char>(0x80 | (cp & 0x3f));
    }
  }
  return out;
}

std::string Lowercase(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

// The single ASCII character a key types, or 0.
char SingleCharacter(const KeyEvent& event) {
  return event.characters.size() == 1 && static_cast<unsigned char>(event.characters[0]) < 128 ? event.characters[0] : 0;
}

// Whether text outside ASCII is a character, unlike a function key's, which macOS names in Unicode's private use area.
bool IsTypedCharacter(const std::string& text) {
  size_t i = 0;
  char32_t cp = text.empty() ? 0 : NextCodePoint(text, i);
  return cp >= 0xa0 && (cp < 0xe000 || cp > 0xf8ff);
}

// Whether `keys` hold a tone key, which plain words do not: Space for the first tone does not count.
bool HasToneKey(const Composer& composer, const std::string& keys) {
  return std::any_of(keys.begin(), keys.end(), [&](char key) { return composer.isToneKey(key); });
}

// The keys at the end of `run` that are whole Zhuyin syllables, and how many spaces follow them; empty when none are.
std::string ZhuyinAtEnd(const Composer& composer, const std::string& run, size_t* trailingSpaces) {
  size_t spaces = 0;
  while (spaces < run.size() && run[run.size() - 1 - spaces] == ' ') spaces++;
  if (trailingSpaces) *trailingSpaces = spaces;
  // Syllables end at a tone key, or at a space for the first tone (the last may have none); walk back
  // from the end while they are whole.
  std::string body = run.substr(0, run.size() - spaces);
  size_t start = body.size();
  while (start > 0) {
    size_t begin = start - 1;
    while (begin > 0 && body[begin - 1] != ' ' && !composer.isToneKey(body[begin - 1])) begin--;
    if (!composer.isSyllableKeys(body.substr(begin, start - begin))) break;
    start = begin;
  }
  return body.substr(start);
}

void TypeKeys(Composer& composer, const std::string& keys) {
  for (char key : keys) {
    if (key == ' ') {
      composer.completeWithFirstTone();
    } else {
      composer.typeReadingKey(key);
    }
  }
}

// Each kana a reading of its own, which the lexicon's words then take the place of.
// `letters`, what was typed for them, go with the first, for F9 and F10.
void InsertKana(Composer& composer, const std::string& kana, std::string letters = "") {
  for (size_t at = 0; at < kana.size();) {
    size_t start = at;
    NextCodePoint(kana, at);
    // What is no reading of the lexicon's (a ゛ with no kana before it, a letter that spells none) goes in as itself.
    std::string one = kana.substr(start, at - start);
    if (composer.insertSymbols(one, letters)) {
      letters.clear();
    } else {
      composer.insertLiteral(one);
    }
  }
}

// Whether the `length` bytes that end `before` begin a word: not the end of Osaka, whose O's Shift cut the English run.
bool WordStarts(const std::string& before, size_t length) {
  return before.size() <= length || !std::isalnum(static_cast<unsigned char>(before[before.size() - length - 1]));
}

// Whether each word of the keys is a Zhuyin syllable: "wu " (ㄊㄧ, first tone) or "su" (ㄋㄧ, no tone) is one
// as well as a spelling the checker allows.
bool Syllables(const Composer& composer, const std::string& keys) {
  for (size_t start = 0; start <= keys.size();) {
    size_t end = keys.find(' ', start);
    if (end == std::string::npos) end = keys.size();
    std::string word = keys.substr(start, end - start);
    if (!word.empty() && !composer.isSyllableKeys(word + " ") && !composer.isSyllableKeys(word)) return false;
    start = end + 1;
  }
  return true;
}

// The layout Setting::kKeyboardLayout names; 大千 for a value it does not know.
const Formosa::Mandarin::BopomofoKeyboardLayout* KeyboardLayout(int value) {
  using Formosa::Mandarin::BopomofoKeyboardLayout;
  switch (value) {
    case 1: return BopomofoKeyboardLayout::ETenLayout();
    case 2: return BopomofoKeyboardLayout::HsuLayout();
    case 3: return BopomofoKeyboardLayout::ETen26Layout();
    case 4: return BopomofoKeyboardLayout::IBMLayout();
    default: return BopomofoKeyboardLayout::StandardLayout();
  }
}

// The full-width form of a printable ASCII character: U+FF01 to U+FF5E, and U+3000 for the space.
std::string FullWidth(char c) {
  if (c == ' ') return "\xe3\x80\x80";
  char32_t cp = 0xff01 + (c - '!');
  return {static_cast<char>(0xe0 | cp >> 12), static_cast<char>(0x80 | (cp >> 6 & 0x3f)), static_cast<char>(0x80 | (cp & 0x3f))};
}

}  // namespace

uint32_t Utf16Length(const std::string& utf8) {
  return static_cast<uint32_t>(ToUtf16(utf8).size());
}

size_t Utf8Bytes(const std::string& utf8, uint32_t units) {
  size_t i = 0;
  for (uint32_t n = 0; i < utf8.size() && n < units;) {
    char32_t cp = NextCodePoint(utf8, i);
    n += cp >= 0x10000 ? 2 : 1;
  }
  return i;
}

int Settings::DefaultValue(Setting setting) {
  switch (setting) {
    case Setting::kProofPreview:
    case Setting::kChoosingProof:
      return 1;  // 有可疑字時
    case Setting::kAppearance:
#ifdef _WIN32
      return 5;  // 自動, numbered after Windows' materials
#else
      return 3;  // 自動, as macOS registers it
#endif
    case Setting::kCapsLockToggle:
    case Setting::kAbbreviated:
    case Setting::kOmitTones:
    case Setting::kFuzzySounds:
    case Setting::kCandidatePosition:
    case Setting::kGridColumns:
    case Setting::kRowWidth:
    case Setting::kKeyboardLayout:
    case Setting::kAssociatedPhrases:
    case Setting::kDictation:
    case Setting::kSimplified:
    case Setting::kSimplifiedToggle:
    case Setting::kTraditional:
    case Setting::kProofPreviewLastOn:
    case Setting::kChoosingProofLastOn:
    case Setting::kModePerApp:
    case Setting::kInputWindow:
    case Setting::kVertical:
    case Setting::kJapanese:
      return 0;
    case Setting::kSimplifiedKeyboardLayout:
      return -1;  // the same as 繁體中文's
    case Setting::kThemeColor:
      return 0;  // 青綠
    case Setting::kCustomThemeColor:
    case Setting::kCustomBadgeColor:
      return 0x14806f;
    case Setting::kBadgeColor:
      return Metrics::Colors::kFollowTheme;
    default:
      return 1;  // every switch is on by default
  }
}

const char* Settings::Name(Setting setting) {
  switch (setting) {
    case Setting::kProofPreview: return "ProofPreview";
    case Setting::kChoosingProof: return "ChoosingProof";
    case Setting::kProofPreviewLastOn: return "ProofPreviewLastOn";
    case Setting::kChoosingProofLastOn: return "ChoosingProofLastOn";
    case Setting::kAbbreviated: return "Abbreviated";
    case Setting::kOmitTones: return "OmitTones";
    case Setting::kFuzzySounds: return "FuzzySounds";
    case Setting::kRememberChoices: return "RememberChoices";
    case Setting::kShiftToggle: return "ShiftToggle";
    case Setting::kFullWidthToggle: return "FullWidthToggle";
    case Setting::kCapsLockToggle: return "CapsLockToggle";
    case Setting::kEnglishToZhuyin: return "EnglishToZhuyin";
    case Setting::kZhuyinToEnglish: return "ZhuyinToEnglish";
    case Setting::kAppearance: return "Appearance";
    case Setting::kCandidatePosition: return "CandidatePosition";
    case Setting::kNextDoubtful: return "NextDoubtful";
    case Setting::kKeypadPicks: return "KeypadPicks";
    case Setting::kGridColumns: return "GridColumns";
    case Setting::kRowWidth: return "RowWidth";
    case Setting::kKeyboardLayout: return "KeyboardLayout";
    case Setting::kAssociatedPhrases: return "AssociatedPhrases";
    case Setting::kDictation: return "Dictation";
    case Setting::kSimplified: return "Simplified";
    case Setting::kSimplifiedToggle: return "SimplifiedToggle";
    case Setting::kCheckForUpdates: return "CheckForUpdates";
    case Setting::kTraditional: return "Traditional";
    case Setting::kSimplifiedKeyboardLayout: return "SimplifiedKeyboardLayout";
    case Setting::kThemeColor: return "ThemeColor";
    case Setting::kCustomThemeColor: return "CustomThemeColor";
    case Setting::kEnglishMode: return "EnglishMode";
    case Setting::kModePerApp: return "ModePerApp";
    case Setting::kInputWindow: return "InputWindow";
    case Setting::kBadgeColor: return "BadgeColor";
    case Setting::kCustomBadgeColor: return "CustomBadgeColor";
    case Setting::kVertical: return "Vertical";
    case Setting::kJapanese: return "Japanese";
    case Setting::kTraditionalChinese: return "TraditionalChinese";
  }
  return "";
}

Controller::Controller(Environment& environment, Client& client, bool personal)
    : env_(environment), personal_(personal), output_(environment, client), client_(output_) {
  makeComposer();
}

// Settings take effect on the next composition.
// The whole file (at most PersonalModel::kMaxTriples lines) is written, so not after every commit.
// A server killed within kPersonalSaveSeconds of the last commit loses what it learned since.
static void SavePersonal(Environment& env, bool force) {
  constexpr std::chrono::seconds kPersonalSaveSeconds{5};
  if (!env.personalDirty || env.personalPath.empty()) return;
  auto now = std::chrono::steady_clock::now();
  if (!force && now - env.personalSaved < kPersonalSaveSeconds) return;
  env.personalSaved = now;
  if (env.personal->save(env.personalPath)) env.personalDirty = false;  // else it tries again later
}

static void SaveUserChoices(Environment& env) {
  if (!env.userChoicesDirty || !env.userChoices || env.userChoicesPath.empty()) return;
  if (env.userChoices->save(env.userChoicesPath)) env.userChoicesDirty = false;
}

void Controller::setPersonalEnabled(bool enabled) {
  if (personal_ == enabled) return;
  personal_ = enabled;
  // Rebuild composer immediately on next empty state or pause persistent choices right away.
  if (composer_) {
    bool active = personal_ && env_.settings->flag(Setting::kRememberChoices);
    composer_->setUserChoices(active ? env_.userChoices : nullptr);
    if (composer_->isEmpty()) {
      composer_.reset();
      makeComposer();
    }
  }
}

void Controller::setProfile(Composer::Profile profile) {
  profile_ = profile;
  if (composer_) composer_->setProfile(profile_);
}

void Controller::makeComposer() {
  if (!composer_) replacing_ = 0;
  bool abbreviated = env_.settings->flag(Setting::kAbbreviated);
  bool omitTones = env_.settings->flag(Setting::kOmitTones);
  bool fuzzy = env_.settings->flag(Setting::kFuzzySounds);
  bool rememberChoices = env_.settings->flag(Setting::kRememberChoices);
  int keyboardLayout = KeyboardLayoutInUse(*env_.settings);
  if (!ChineseOn(*env_.settings)) loadJapanese(/*pairs=*/true);  // 日 alone: what is typed from the start
  int japanese = JapaneseModeActive(env_) ? env_.settings->get(Setting::kJapanese) : 0;
  if (!env_.settings->flag(Setting::kFullWidthToggle)) env_.fullWidth = false;  // turned off while it was on
  ReloadUserPhrases(env_);
  // The composer keeps the words it looked up, so new user phrases need a new one.
  if (composer_ && abbreviated == abbreviated_ && omitTones == omitTones_ && fuzzy == fuzzy_ && rememberChoices == rememberChoices_ && keyboardLayout == keyboardLayout_ && env_.models == models_ &&
      env_.userPhrasesVersion == userPhrasesVersion_ && personal_ == composerPersonal_ && japanese == japanese_) {
    return;
  }
  japanese_ = japanese;
  romaji_.clear();
  mandarin_.reset();
  userPhrasesVersion_ = env_.userPhrasesVersion;
  abbreviated_ = abbreviated;
  omitTones_ = omitTones;
  fuzzy_ = fuzzy;
  rememberChoices_ = rememberChoices;
  keyboardLayout_ = keyboardLayout;
  models_ = env_.models;
  composerPersonal_ = personal_;
  if (japanese_) {  // its lexicon's words by themselves: the other models are Mandarin's, but for the user
    // model, whose kana readings never meet Zhuyin's.
    // On the layout's keys, which trackZhuyin keeps for Tab to make 中 of.
    composer_ = std::make_unique<Composer>(env_.japanese, env_.japaneseBigram, rememberChoices && personal_ ? env_.userModel : nullptr, Composer::kContextWeight, Composer::kTrigramWeight,
                                           nullptr, Composer::kCharWeight, nullptr, true, false, false, KeyboardLayout(keyboardLayout));
    loadKana(japanese_);
    return;
  }
  composer_ = makeMandarin();
}

std::unique_ptr<Composer> Controller::makeMandarin() const {
  // An app that is not trusted with what was typed elsewhere neither reads nor teaches the choices either.
  bool learns = rememberChoices_ && personal_;
  auto composer = std::make_unique<Composer>(env_.lm, env_.bigram, learns ? env_.userModel : nullptr, Composer::kContextWeight,
                                             Composer::kTrigramWeight, env_.chars, Composer::kCharWeight, learns ? env_.personal : nullptr,
                                             abbreviated_, omitTones_, fuzzy_, KeyboardLayout(keyboardLayout_), RomanizationOf(keyboardLayout_));
  composer->setProfile(profile_);
  composer->setDeferredRerank(deferRerank_);
  if (learns && env_.userChoices) composer->setUserChoices(env_.userChoices);
  if (env_.sentences) composer->setSentenceModel(env_.sentences);
  return composer;
}

void ClearChoices(Environment& env) {
  if (env.userModel) *env.userModel = *NewUserModel();
  if (env.userChoices) {
    env.userChoices->clear();
    env.userChoicesDirty = true;
    SaveUserChoices(env);
  }
  if (!env.personal) return;
  env.personal->clear();
  env.personalDirty = true;
  SavePersonal(env, /*force=*/true);
}

bool UseNewestModels(Environment& env, const std::string& bundled, const std::string& downloaded) {
  std::filesystem::path dir = ModelsDirectory(Path(bundled), Path(downloaded));
  auto lm = std::make_shared<Lexicon>();
  lm->loadLanguageModel(Utf8(dir / "data.txt").c_str());
  // A damaged download at start, with nothing loaded yet: the bundled models serve. Later, the
  // models in use stay, as below.
  if (!lm->isDataModelLoaded() && !env.lm && dir != Path(bundled)) {
    dir = Path(bundled);
    lm = std::make_shared<Lexicon>();
    lm->loadLanguageModel(Utf8(dir / "data.txt").c_str());
  }
  if (!lm->isDataModelLoaded()) return false;
  lm->loadEmoji(Utf8(Path(bundled) / "emoji.txt"));  // not a model: the bundled one always serves
  if (!env.simplified) env.simplified = LoadSimplified(Utf8(Path(bundled) / "TSCharacters.txt"));  // likewise
  if (!env.mixedWords) {
    env.mixedWords = std::make_shared<MixedWords>();
    env.mixedWords->load(Utf8(Path(bundled) / "mixed-words.txt"));
  }
  lm->loadAssociatedPhrasesV2(Utf8(Path(bundled) / "associated-phrases-v2.txt").c_str());  // likewise
  env.japanesePath = Utf8(Path(bundled) / "japanese.txt");  // likewise, and read when 日 is first switched to
  auto bigram = std::make_shared<Bigram>();
  auto chars = std::make_shared<CharModel>();
  env.lm = lm;
  env.bigram = bigram->load(Utf8(dir / "bigram.bin")) ? bigram : nullptr;
  env.chars = chars->load(Utf8(dir / "chars.bin")) ? chars : nullptr;
  // Optional, and not in model releases yet: the bundled one serves when the newest release lacks it.
  auto sentences = std::make_shared<SentenceModel>();
  env.sentences = sentences->load(Utf8(dir / "sentence.bin")) || sentences->load(Utf8(Path(bundled) / "sentence.bin"))
                      ? sentences
                      : nullptr;
  ++env.models;
  env.userPhrasesStamp.reset();  // the new lexicon has none yet
  env.excludedPhrasesStamp.reset();
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(Path(downloaded), error)) {
    // Best effort: Windows keeps a release open while a composer still maps it; the next start removes it.
    if (entry.path() != dir && entry.path().extension() != ".partial") std::filesystem::remove_all(entry.path(), error);
  }
  // Clean up the retired advanced model folder (advanced.gguf, ~1.3 GB) beside downloaded models.
  if (!downloaded.empty()) {
    std::filesystem::path retired = Path(downloaded).parent_path() / "advanced";
    if (!retired.empty()) std::filesystem::remove_all(retired, error);
  }
  return true;
}

std::string ExcludedPhrasesPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "exclude-phrases.txt");
}

std::string JapanesePhrasesPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "japanese-phrases.txt");
}

std::string JapaneseExcludedPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "japanese-exclude-phrases.txt");
}

void ReloadUserPhrases(Environment& env) {
  if (env.userPhrasesPath.empty()) return;
  using Stamp = decltype(env.userPhrasesStamp);
  auto stampOf = [](const std::string& utf8Path) -> Stamp {
    std::error_code error;
    auto written = std::filesystem::last_write_time(Path(utf8Path), error);
    if (error) return std::nullopt;
    auto size = std::filesystem::file_size(Path(utf8Path), error);
    if (error) return std::nullopt;
    return std::pair(written, size);
  };
  auto reload = [&](Lexicon& lexicon, const std::string& path, const std::string& excludedPath, Stamp& known, Stamp& excludedKnown) {
    Stamp stamp = stampOf(path), excludedStamp = stampOf(excludedPath);
    if (stamp == known && excludedStamp == excludedKnown) return;
    known = stamp;
    excludedKnown = excludedStamp;
    lexicon.loadUserPhrases(path, excludedPath);
    env.userPhrasesVersion++;
  };
  reload(*env.lm, env.userPhrasesPath, ExcludedPhrasesPath(env), env.userPhrasesStamp, env.excludedPhrasesStamp);
  if (env.japanese) {
    reload(*env.japanese, JapanesePhrasesPath(env), JapaneseExcludedPath(env), env.japanesePhrasesStamp, env.japaneseExcludedStamp);
  }
}

std::vector<std::string> DictationWords(const Environment& env) {
  std::vector<std::string> words;
  std::unordered_set<std::string> seen;
  if (!env.userPhrasesPath.empty()) {
    std::ifstream file(Path(env.userPhrasesPath));
    for (std::string line; std::getline(file, line);) {
      std::string word = line.substr(0, line.find_first_of(" \t\r"));
      if (!word.empty() && word[0] != '#' && seen.insert(word).second) words.push_back(word);
    }
    std::reverse(words.begin(), words.end());  // the file's newest words are at its end
  }
  // Flywheel: feed recently auto-learned user words into dictation vocabulary biasing as well.
  if (env.userChoices) {
    for (const std::string& learned : env.userChoices->recentNewWords()) {
      if (seen.insert(learned).second) words.push_back(learned);
    }
  }
  return words;
}

std::string CleanDictation(const std::string& text) {
  // Fillers are dropped when they make a clause of their own (「嗯，」) or open one (「呃我想」).
  auto isFiller = [](char32_t c) { return c == U'嗯' || c == U'呃' || c == U'欸'; };
  auto isBreak = [](char32_t c) {
    return c == U'，' || c == U'。' || c == U'、' || c == U'！' || c == U'？' || c == U'；' || c == U'：' || c == ',' ||
           c == '.' || c == '!' || c == '?' || c == ' ';
  };
  std::string out;
  bool clauseStart = true;
  for (size_t i = 0; i < text.size();) {
    size_t start = i;
    char32_t c = NextCodePoint(text, i);
    if (clauseStart && isFiller(c)) {
      // The filler's run, and the break after it when it is a clause of its own.
      size_t end = i;
      while (end < text.size()) {
        size_t next = end;
        char32_t following = NextCodePoint(text, next);
        if (!isFiller(following) && !isBreak(following)) break;
        end = next;
      }
      i = end;
      continue;
    }
    // A break right after a dropped clause, or at the start, goes with it.
    if (isBreak(c) && out.empty()) continue;
    clauseStart = isBreak(c);
    out.append(text, start, i - start);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  // Nothing but a filler was said on purpose, as an answer.
  return out.empty() && !text.empty() ? text : out;
}

std::vector<float> TrimSilence(const std::vector<float>& samples, int sampleRate) {
  const size_t frame = static_cast<size_t>(sampleRate) / 50;  // 20 ms
  const size_t before = static_cast<size_t>(sampleRate) / 5, after = static_cast<size_t>(sampleRate) * 3 / 10;  // kept around speech
  size_t first = samples.size(), last = 0;
  for (size_t start = 0; frame && start < samples.size(); start += frame) {
    size_t end = std::min(start + frame, samples.size());
    double energy = 0;
    for (size_t i = start; i < end; i++) energy += samples[i] * samples[i];
    if (std::sqrt(energy / static_cast<double>(end - start)) <= kSilentLevel) continue;
    first = std::min(first, start);
    last = end;
  }
  if (first >= last) return {};
  first = first > before ? first - before : 0;
  last = std::min(last + after, samples.size());
  return {samples.begin() + static_cast<std::ptrdiff_t>(first), samples.begin() + static_cast<std::ptrdiff_t>(last)};
}

std::shared_ptr<const std::unordered_map<char32_t, char32_t>> LoadSimplified(const std::string& path) {
  std::ifstream file(Path(path));
  if (!file) return nullptr;
  auto table = std::make_shared<std::unordered_map<char32_t, char32_t>>();
  for (std::string line; std::getline(file, line);) {
    if (line.empty() || line[0] == '#') continue;
    size_t i = 0;
    char32_t traditional = NextCodePoint(line, i);
    if (i >= line.size() || line[i] != '\t') continue;
    i++;
    char32_t simplified = NextCodePoint(line, i);
    if (traditional != simplified && (traditional > 0xffff) == (simplified > 0xffff)) table->emplace(traditional, simplified);
  }
  return table;
}

std::string ToSimplified(const std::unordered_map<char32_t, char32_t>& table, const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    size_t start = i;
    auto found = table.find(NextCodePoint(text, i));
    if (found == table.end()) {
      out.append(text, start, i - start);
      continue;
    }
    char32_t c = found->second;
    out += ToUtf8(c > 0xffff ? std::u16string{static_cast<char16_t>(0xd800 + ((c - 0x10000) >> 10)),
                                              static_cast<char16_t>(0xdc00 + ((c - 0x10000) & 0x3ff))}
                             : std::u16string(1, static_cast<char16_t>(c)));
  }
  return out;
}

bool SimplifiedClient::on() const {
  return env_.simplified && env_.settings && WritesSimplified(*env_.settings);
}

std::string SimplifiedClient::convert(const std::string& text) const {
  return on() ? ToSimplified(*env_.simplified, text) : text;
}

void SimplifiedClient::setComposition(const Composition& composition) {
  Composition converted = composition;
  converted.text = convert(composition.text);
  app_.setComposition(converted);
}

// shortcut: two Traditional candidates can show as the same Simplified one (髮, 發 as 发); they stay apart.
PanelContent SimplifiedClient::convert(const PanelContent& content) const {
  if (!on()) return content;
  PanelContent converted = content;
  for (std::string& segment : converted.segments) segment = convert(segment);
  for (auto& row : converted.rows) {
    for (std::string& cell : row) cell = convert(cell);
  }
  converted.replacedText = convert(content.replacedText);
  return converted;
}

void Controller::learn(const std::string& committed) {
  if (!rememberChoices_ || !personal_ || !env_.personal || japanese_) return;  // the personal model is Mandarin's
  env_.personal->learn(committed);
  env_.personalDirty = true;
  SavePersonal(env_, /*force=*/false);
}

void Controller::rememberCommitted(const std::string& text) {
  constexpr size_t kMaxRecentBytes = 96;
  recentText_ += text;
  if (recentText_.size() <= kMaxRecentBytes) return;
  size_t cut = recentText_.size() - kMaxRecentBytes;
  while (cut < recentText_.size() && (static_cast<unsigned char>(recentText_[cut]) & 0xC0) == 0x80) cut++;
  recentText_.erase(0, cut);
}

void Controller::clearTransientState() {
  shiftAlone_ = false;
  zhuyinKeys_.clear();
  zhuyinEdited_ = false;
  capital_ = 0;
  replacing_ = 0;
  selectAnchor_.reset();
  kanaForm_.clear();
  symbolReading_.clear();
  excludeConfirm_ = false;
  notice_.clear();
  undoLine_.clear();
  undoPath_.clear();
}

void Controller::deactivate() {
  forgetEnglishRun();
  breakDictation();
  commit();  // learns the text, so it is saved after
  clearTransientState();
  recentText_.clear();
  SavePersonal(env_, /*force=*/true);
  SaveUserChoices(env_);
}

void Controller::reset() {
  forgetEnglishRun();
  breakDictation();
  composer_->clear();
  choosing_ = false;
  clearTransientState();
  recentText_.clear();
  hidePanel();
  flushDictation();
}

// MARK: Proof preview setting

// While choosing, the candidate window's own setting applies; otherwise the bubble's.
Setting Controller::proofKey() const {
  return choosing_ ? Setting::kChoosingProof : Setting::kProofPreview;
}

Controller::ProofMode Controller::proofMode() const {
  return static_cast<ProofMode>(env_.settings->get(proofKey()));
}

void Controller::toggleProof() {
  Setting lastOnKey = choosing_ ? Setting::kChoosingProofLastOn : Setting::kProofPreviewLastOn;
  ProofMode mode = proofMode();
  if (mode != kProofOff) env_.settings->set(lastOnKey, mode);
  // Never toggled before: back on means 永遠, since 有可疑字時 may still show nothing.
  std::optional<int> lastOn = env_.settings->stored(lastOnKey);
  int on = lastOn ? *lastOn : kProofAlways;
  env_.settings->set(proofKey(), mode == kProofOff ? on : kProofOff);
}

bool Controller::proofVisible() const {
  if (composer_->isEmpty()) return false;
  if (env_.settings->flag(Setting::kInputWindow)) return true;  // the composition is a placeholder
  if (romanized() && !choosing_) return true;  // the composition shows letters, so the sentence shows here
  switch (proofMode()) {
    case kProofAlways:
      return true;
    case kProofWhenDoubtful:
      for (const Segment& segment : composer_->segments()) {
        if (segment.doubtful) return true;
      }
      return false;
    case kProofOff:
      return false;
  }
  return false;
}

// MARK: Keys

void Controller::syncEnglishMode() {
  if (env_.englishMode && !env_.settings->flag(Setting::kEnglishMode)) {
    env_.englishMode = false;
    forgetEnglishRun();
  }
}

void Controller::showMode() {
  if (!env_.settings->flag(Setting::kModePerApp)) {
    env_.modeApp.clear();  // turned off: the mode the last app left is everyone's
  } else if (!app_.empty() && app_ != env_.modeApp) {  // an app that does not say which it is keeps the mode
    // Just turned on, the mode as it is belongs to this app.
    if (!env_.modeApp.empty()) {
      env_.appModes[env_.modeApp] = {env_.englishMode, env_.fullWidth};
      std::tie(env_.englishMode, env_.fullWidth) = env_.appModes[app_];
    }
    env_.modeApp = app_;
  }
  syncEnglishMode();
  env_.shiftWalk.reset();  // a new field: the next tap goes back to the mode last typed in
  if (!ChineseOn(*env_.settings)) loadJapanese(/*pairs=*/true);  // 日 alone: what is typed from the start
  client_.showIndicator(ModeLabel(env_));
}

bool Controller::loadJapanese(bool pairs) {
  if (!env_.japanese && !env_.japanesePath.empty()) {
    auto japanese = std::make_shared<Lexicon>();
    japanese->loadLanguageModel(env_.japanesePath.c_str());
    japanese->setJapanese(Utf8(Path(env_.japanesePath).parent_path() / "japanese-readings.tsv"));
    if (japanese->isDataModelLoaded()) env_.japanese = japanese;
    if (!env_.japanese) env_.japanesePath.clear();  // tried once, not at every key the Tab offers look at
  }
  if (pairs && env_.japanese && !env_.japaneseBigram) {
    auto bigram = std::make_shared<Bigram>();
    if (bigram->load(Utf8(Path(env_.japanesePath).parent_path() / "japanese-bigram.bin"))) env_.japaneseBigram = bigram;
  }
  return env_.japanese != nullptr;
}

bool Controller::setJapaneseMode(bool japanese) {
  commit();
  if (japanese && !loadJapanese(/*pairs=*/true)) return false;
  env_.japaneseMode = japanese;
  makeComposer();
  return true;
}

void Controller::setMode(InputMode mode) {
  if (mode == InputMode::kJapanese && env_.settings->flag(Setting::kJapanese)) {
    env_.japaneseMode = loadJapanese(/*pairs=*/true);
  } else {
    env_.japaneseMode = false;
  }
  switchMode(mode == InputMode::kEnglish);
}

void Controller::switchMode(bool english) {
  env_.englishMode = english && env_.settings->flag(Setting::kEnglishMode);
  capital_ = 0;
  if (env_.englishMode) recentText_.clear();
  client_.showIndicator(ModeLabel(env_));
}

bool Controller::typeFullWidth(char c) {
  if (!env_.fullWidth || c < ' ' || c > '~') return false;
  recentText_.clear();
  client_.insertText(FullWidth(c));
  return true;
}

void Controller::handleCapsLock() {
  shiftAlone_ = false;
  breakDictation();
  if (!SwitchesMode(*env_.settings, Setting::kCapsLockToggle)) return;
  commit();
  forgetEnglishRun();
  env_.shiftWalk.reset();
  InputMode now = CurrentMode(env_);
  if (env_.settings->flag(Setting::kJapanese) && ChineseOn(*env_.settings) && !SwitchesMode(*env_.settings, Setting::kShiftToggle)) {
    // Without the Shift switch it is the only way to 日: 中, 英, 日 in turn.
    setMode(now == InputMode::kChinese ? InputMode::kEnglish : now == InputMode::kEnglish ? InputMode::kJapanese : InputMode::kChinese);
  } else {
    // Between 英 and the other mode, 中 or 日 as last typed in, like the system's Caps Lock switch to and from ABC.
    setMode(now != InputMode::kEnglish ? InputMode::kEnglish : env_.typedIn != InputMode::kEnglish ? env_.typedIn : env_.typedBefore);
  }
}

void Controller::handleShift(bool down) {
  if (down) breakDictation();
  // A Shift press and release with no key in between switches 中/英.
  if (!SwitchesMode(*env_.settings, Setting::kShiftToggle)) {
    shiftAlone_ = false;
  } else if (down) {
    shiftAlone_ = true;
  } else if (shiftAlone_) {
    shiftAlone_ = false;
    toggleMode();
  }
}

void Controller::handleOtherModifier() {
  shiftAlone_ = false;
  breakDictation();
}

void Controller::dictationKey(bool down, std::chrono::steady_clock::time_point now) {
  DictationState& dictation = env_.dictation;
  shiftAlone_ = false;
  if (down) {
    switch (dictation.phase) {
      case DictationState::kIdle:
        startDictation(now - dictation.tapped <= kDictationDoubleTap ? DictationState::kHandsFree : DictationState::kHolding, now);
        break;
      case DictationState::kHandsFree:
        now - dictation.since < kDictationUndo ? cancelDictation() : transcribeDictation();
        break;
      case DictationState::kHolding:       // the key repeating
      case DictationState::kTranscribing:  // one at a time
        break;
    }
    return;
  }
  // Released: hands-free's own key, or a hold that a key broke or the limit ended, does nothing.
  if (dictation.phase != DictationState::kHolding) return;
  if (now - dictation.since >= kDictationHold) return transcribeDictation();
  cancelDictation();
  dictation.tapped = now;
}

void Controller::dictationUnavailable(bool loading) {
  shiftAlone_ = false;
  client_.showIndicator(loading ? "語音模型載入中" : "未下載語音模型");
}

void Controller::startDictation(DictationState::Phase phase, std::chrono::steady_clock::time_point now) {
  env_.dictation = {phase, now};
  if (!client_.dictate(DictationStep::kRecord)) {
    env_.dictation = {};
    client_.showIndicator("無法使用麥克風");
    return;
  }
  showDictation(now);
}

void Controller::transcribeDictation() {
  env_.dictation.phase = DictationState::kTranscribing;
  client_.dictate(DictationStep::kTranscribe);
  showDictation({});
}

void Controller::cancelDictation() {
  env_.dictation = {};
  client_.dictate(DictationStep::kCancel);
  client_.showDictation({});
}

void Controller::breakDictation() {
  if (env_.dictation.phase == DictationState::kHolding) cancelDictation();
}

bool Controller::escapeDictation(std::chrono::steady_clock::time_point now) {
  DictationState& dictation = env_.dictation;
  switch (dictation.phase) {
    case DictationState::kHandsFree:
      if (now - dictation.since >= kDictationConfirm && !dictation.confirming) {
        dictation.confirming = true;
        showDictation(now);
        return true;
      }
      cancelDictation();
      return true;
    case DictationState::kTranscribing:
      cancelDictation();
      return true;
    case DictationState::kIdle:
    case DictationState::kHolding:  // Alt+Escape: the app's, and it breaks the hold
      return false;
  }
  return false;
}

void Controller::dictationTick(float level, std::chrono::steady_clock::time_point now) {
  DictationState& dictation = env_.dictation;
  if (dictation.phase != DictationState::kHolding && dictation.phase != DictationState::kHandsFree) return;
  if (now - dictation.since >= kDictationLimit) return transcribeDictation();
  dictation.heard |= level > kSilentLevel;
  // -50 dBFS (quiet) to -10 dBFS (loud) on the bars, rising at once and falling slowly.
  float loudness = std::clamp((20 * std::log10(std::max(level, 1e-6f)) + 50) / 40, 0.f, 1.f);
  dictation.level = loudness > dictation.level ? loudness : dictation.level * 0.85f + loudness * 0.15f;
  showDictation(now);
}

void Controller::showDictation(std::chrono::steady_clock::time_point now) {
  const DictationState& dictation = env_.dictation;
  DictationView view;
  if (dictation.phase == DictationState::kTranscribing) {
    view.state = DictationView::kTranscribing;
    view.label = "辨識中";
    client_.showDictation(view);
    return;
  }
  view.state = DictationView::kRecording;
  // The middle bar tallest, so the voice shows as a swell.
  static_assert(Metrics::kVoiceBars == 5);
  for (float weight : {0.45f, 0.75f, 1.f, 0.75f, 0.45f}) view.bars.push_back(dictation.level * weight);
  long long left = std::chrono::ceil<std::chrono::seconds>(kDictationLimit - (now - dictation.since)).count();
  if (dictation.confirming) {
    view.label = "再按一次 Esc 取消";
  } else if (left <= kDictationCountdown.count()) {
    view.label = (left < 10 ? "0:0" : "0:") + std::to_string(std::max(0LL, left));
  } else if (!dictation.heard && now - dictation.since >= kDictationSilent) {
    view.label = "未偵測到聲音";
  }
  client_.showDictation(view);
}

void Controller::insertDictation(const std::string& text) {
  if (env_.dictation.phase != DictationState::kTranscribing) return;  // cancelled (Esc) while it was transcribing
  env_.dictation = {};
  client_.showDictation({});
  std::string cleaned = CleanDictation(text);
  if (cleaned.empty()) {
    client_.showIndicator("未辨識到語音");
    return;
  }
  dictated_ += cleaned;
  flushDictation();
}

void Controller::flushDictation() {
  if (dictated_.empty() || !composer_->isEmpty() || choosing_) return;
  std::string text = std::exchange(dictated_, {});
  client_.insertText(text);
  rememberCommitted(text);
  learn(text);
}

void Controller::toggleFullWidth() {
  commit();
  forgetEnglishRun();
  syncEnglishMode();
  env_.fullWidth = !env_.fullWidth;
  client_.showIndicator(ModeLabel(env_));
}

void Controller::toggleSimplified() {
  if (!SwitchesScript(*env_.settings)) return;
  int own = env_.settings->get(Setting::kSimplifiedKeyboardLayout);
  bool layoutChanges = own >= 0 && own != env_.settings->get(Setting::kKeyboardLayout);
  if (layoutChanges) {
    // Keys typed in one layout mean other syllables in the next: what they made goes to the app as it is.
    commit();
    forgetEnglishRun();
  }
  syncEnglishMode();
  env_.settings->set(Setting::kTraditional, WritesSimplified(*env_.settings));
  client_.showIndicator(ModeLabel(env_));
  if (!composer_->isEmpty()) refresh();  // the composition shows in the other script
}

void Controller::toggleMode() {
  if (!env_.settings->flag(Setting::kEnglishMode)) {
    syncEnglishMode();
    return;
  }
  commit();
  forgetEnglishRun();
  std::vector<InputMode> modes = {InputMode::kEnglish};
  if (ChineseOn(*env_.settings)) modes.insert(modes.begin(), InputMode::kChinese);
  if (env_.settings->flag(Setting::kJapanese)) modes.push_back(InputMode::kJapanese);
  auto at = [](const std::vector<InputMode>& list, InputMode mode) { return std::ranges::find(list, mode) - list.begin(); };
  InputMode now = CurrentMode(env_);
  if (!env_.shiftWalk) {
    // The first tap goes back to the mode typed in before; with none, on in 中, 英, 日's order.
    InputMode back = env_.typedIn != now ? env_.typedIn : env_.typedBefore;
    env_.shiftWalk = {now, back != now && std::ranges::count(modes, back) ? back : modes[(at(modes, now) + 1) % modes.size()]};
  }
  // Taps with no key between: where they started, that first stop, then the mode left.
  auto [start, first] = *env_.shiftWalk;
  std::vector<InputMode> walk = {start, first};
  for (InputMode mode : modes) {
    if (mode != start && mode != first) walk.push_back(mode);
  }
  setMode(walk[(at(walk, now) + 1) % walk.size()]);
}

bool Controller::handleKey(const KeyEvent& event) {
  // A key ends a run of Shift taps, and the mode it is typed in is the one the next tap leaves.
  env_.shiftWalk.reset();
  if (InputMode now = CurrentMode(env_); now != env_.typedIn) env_.typedBefore = std::exchange(env_.typedIn, now);
  // Escape takes back a composition or a row first, then dictation.
  if (event.key == Key::kEscape && !event.control && !event.alt && !event.win && composer_->isEmpty() && associated_.empty() &&
      escapeDictation(std::chrono::steady_clock::now())) {
    return true;
  }
  bool handled = handleKeyEvent(event);
  flushDictation();
  return handled;
}

void Controller::setDeferredRerank(bool deferred) {
  deferRerank_ = deferred;
  composer_->setDeferredRerank(deferred);
}

void Controller::refine() {
  // Not under an open candidate list, whose words are those of the text as it stands.
  if (!choosing_ && composer_->refine()) refresh();
}

bool Controller::handleKeyEvent(const KeyEvent& original) {
  if (!env_.lm) return false;  // no dictionary loaded, even the bundled one: the keys go to the app
  refine();  // what the front end has not asked for yet: the key acts on the text as the sentence model has it
  KeyEvent event = original;
  shiftAlone_ = false;
  breakDictation();
  typed_ = false;
  if (!choosing_) notice_.clear();
  if (composer_->isEmpty()) {
    // Before the composer is made, which is 中's again if 日 is left here.
    syncEnglishMode();
    // With both switches turned off, there is no way back to 中.
    if (CurrentMode(env_) != InputMode::kChinese && !SwitchesMode(*env_.settings, Setting::kShiftToggle) &&
        !SwitchesMode(*env_.settings, Setting::kCapsLockToggle)) {
      env_.englishMode = env_.japaneseMode = false;
    }
    uint64_t loaded = env_.userPhrasesVersion;
    makeComposer();
    // The files were just edited: a line they hold to no effect is said once, in the proof row.
    if (env_.userPhrasesVersion != loaded) notice_ = env_.lm->userPhrasesProblem();
  }
  // A dead key types nothing itself; only the system's layout can join it to the next key, in the app.
  if (event.dead) {
    forgetEnglishRun();
    commit();
    return false;
  }
  // 全拼 types ü as v, which a keyboard with an ü key types with it too, within a syllable (lü: 綠).
  if (romanized() && RomanizationOf(keyboardLayout_) < Romanization::kMicrosoft && event.characters == "ü" &&
      composer_->hasPendingReading() && composer_->isReadingKey('v')) {
    event.characters = "v";
  }
  // With Caps Lock the switch, the lock it leaves on does not capitalize; and in 中 a lock left on
  // never does, so Caps Lock alone never turns 中 into English. The key acts as its lowercase
  // letter (Shift still capitalizes).
  std::string lowered = Lowercase(event.characters);
  bool capsLetter = event.capsLock && !event.shift && lowered != event.characters &&
                    (!env_.englishMode || SwitchesMode(*env_.settings, Setting::kCapsLockToggle));
  if (capsLetter) {
    event.capsLock = false;
    event.characters = lowered;
  }
  if (!associated_.empty() && handleAssociated(event)) return true;
  // The Shift a layout takes for a digit or a mark, as AZERTY's tones and German's ', is part of the character.
  if (char c = SingleCharacter(event); event.key == Key::kCharacter && c >= 0x20 && !std::isalpha(c) && !event.control &&
                                       !event.alt && !event.win) {
    event.shift = false;
  }

  if (event.control || event.alt || event.win) {
    forgetEnglishRun();
    bool proofToggle = event.control && event.shift && event.isP;
    if (proofToggle && !composer_->isEmpty()) {
      toggleProof();
      refresh();
      return true;
    }
    commit();  // let the shortcut act on committed text
    recentText_.clear();
    return false;
  }
  if (event.key == Key::kSpace && event.shift && env_.settings->flag(Setting::kFullWidthToggle)) {
    toggleFullWidth();
    return true;
  }
  bool plainTab = event.key == Key::kTab && !event.shift;
  if (env_.englishMode) {
    recentText_.clear();
    if (typeFullWidth(SingleCharacter(event))) return true;
    if (plainTab && convertEnglishRun()) return true;
    trackEnglish(event);
    // Passed through, the app would capitalize it; insert the lowercase letter instead.
    if (capsLetter) client_.insertText(event.characters);
    showEnglishHint();
    return capsLetter;
  }
  if (plainTab && convertComposition()) return true;
  trackZhuyin(event);
  if (handleKanaForm(event)) return true;
  bool handled = choosing_ ? handleChoosing(event) : handleComposing(event);
  if (!handled) recentText_.clear();
  return handled;
}

// MARK: English typed as Zhuyin

void Controller::forgetEnglishRun() {
  englishRun_.clear();
  englishHintReplaceable_ = false;
  if (panel_ && !panel_->keyHint.empty()) hidePanel();
}

void Controller::trackEnglish(const KeyEvent& event) {
  char c = SingleCharacter(event);
  if (event.key == Key::kBackspace) {
    if (!englishRun_.empty()) englishRun_.pop_back();
  } else if (!event.shift && !event.numpad &&
             (c == ' ' || (c >= 'a' && c <= 'z') || (c && (composer_->isReadingKey(c) || composer_->isToneKey(c))))) {
    // Any letter: with nothing open, a romanization's i or tone digit is no reading key, yet is in ni3.
    englishRun_ += c;
  } else {
    englishRun_.clear();
  }
}

// What Tab turns the end of the English run into: Zhuyin with a tone key into 中 (plain words like "so "
// can happen to spell a first-tone syllable), else with 日 typed in romaji, its last word into 日 when it
// is romaji of 日's words and no English one.
std::optional<Controller::RunOffer> Controller::englishRunOffer() {
  if (!env_.settings->flag(Setting::kEnglishToZhuyin)) return std::nullopt;
  size_t spaces = 0;
  std::string keys = ZhuyinAtEnd(*composer_, englishRun_, &spaces);
  if (HasToneKey(*composer_, keys)) {
    TypeKeys(*composer_, keys);
    std::string text = composer_->text();
    composer_->clear();
    return RunOffer{InputMode::kChinese, keys, spaces, text};
  }
  if (!offersJapanese()) return std::nullopt;
  std::string body = englishRun_.substr(0, englishRun_.size() - spaces);
  std::string word = body.substr(body.rfind(' ') + 1);
  std::optional<std::string> kana = romajiKana(word);
  if (!kana || !japaneseWords(*kana) || englishOf(word)) return std::nullopt;
  return RunOffer{InputMode::kJapanese, word, spaces, japaneseText(*kana)};
}

// While English mode passes through Zhuyin or romaji, shows what Tab would turn it into.
void Controller::showEnglishHint() {
  englishHintReplaceable_ = false;
  // Avoid synchronous client IPC on ordinary English keys and Backspace when there is nothing to offer.
  std::optional<RunOffer> offer = englishRunOffer();
  if (!offer) {
    if (panel_ && !panel_->keyHint.empty()) hidePanel();
    return;
  }
  // Tab replaces the keys only where the app shows them before the caret (convertEnglishRun); the
  // key just passed through may not have reached the app yet.
  std::string typed = offer->keys + std::string(offer->spaces, ' ');
  std::string before = client_.textBeforeCaret();
  size_t shown = before.ends_with(typed)                                                           ? typed.size()
                 : typed.size() > 1 && before.ends_with(typed.substr(0, typed.size() - 1)) ? typed.size() - 1
                                                                                             : 0;
  bool replaceable = shown && (offer->mode != InputMode::kJapanese || WordStarts(before, shown));
  if (!replaceable) {
    if (panel_ && !panel_->keyHint.empty()) hidePanel();
    return;
  }
  englishHintReplaceable_ = true;
  englishHintJapanese_ = offer->mode == InputMode::kJapanese;
  PanelContent content;
  content.columns = columns();
  content.segments = {offer->text};
  content.doubtful = {false};
  content.caret = Utf16Length(content.segments[0]);
  content.showsProof = true;
  content.keyHint = env_.tabKeycap;
  content.replacedText = typed;  // the English that goes
  showPanel(content);
}

// MARK: Zhuyin that is English

void Controller::trackZhuyin(const KeyEvent& event) {
  char c = SingleCharacter(event);
  bool typing = !choosing_ && !event.shift && !event.numpad &&
                (event.key == Key::kSpace ? composer_->hasPendingReading() : c && composer_->isReadingKey(c));
  // Shift+letter commits and the app types the capital, which may begin the word the keys go on to spell.
  if (!choosing_ && event.shift && c >= 'A' && c <= 'Z' && !env_.fullWidth) {
    capital_ = c;
    zhuyinKeys_.clear();
    zhuyinEdited_ = false;
    return;
  }
  if (composer_->isEmpty()) {
    if (!typing || !zhuyinKeys_.empty()) capital_ = 0;
    zhuyinKeys_.clear();
    zhuyinEdited_ = false;
  }
  // Opening the candidates and moving among them changes nothing; any other key
  // (Backspace, arrows in the text, picking) edits the composition apart from the keys.
  bool browsing = false;
  switch (event.key) {
    case Key::kDown:
    case Key::kTab:
    case Key::kSpace:  // opens the candidates as Down does; with a reading pending it types
      browsing = choosing_ || composer_->pendingReading().empty();
      break;
    case Key::kUp:
    case Key::kLeft:
    case Key::kRight:
    case Key::kPageUp:
    case Key::kPageDown:
    case Key::kEscape:
      browsing = choosing_;
      break;
    case Key::kBackspace:  // while choosing it only closes the candidates, as Escape does
      browsing = choosing_;
      // A romanization's letters still being spelled come off as they went on.
      if (!choosing_ && romanized() && composer_->hasPendingReading() && !zhuyinKeys_.empty()) {
        zhuyinKeys_.pop_back();
        browsing = true;
      }
      break;
    case Key::kReturn:  // commits, or picks, which counts as an edit itself
      browsing = !selectAnchor_;
      break;
    default:
      break;
  }
  if (typing) {
    zhuyinKeys_ += c;
  } else if (!browsing) {
    zhuyinEdited_ = true;
  }
}

// The keys behind the composition as English when they spell words that are
// not themselves Zhuyin syllables; empty otherwise.
std::optional<std::string> Controller::englishTyped() const {
  if (zhuyinEdited_ || japanese_ || !env_.settings->flag(Setting::kZhuyinToEnglish)) return std::nullopt;
  std::string keys = capital_ ? static_cast<char>(capital_ - 'A' + 'a') + zhuyinKeys_ : zhuyinKeys_;
  return Syllables(*composer_, keys) ? std::nullopt : englishOf(zhuyinKeys_);
}

// The keys, after the capital the app typed before them, as English when they spell it; empty otherwise.
std::optional<std::string> Controller::englishOf(const std::string& typed) const {
  std::string keys = capital_ ? static_cast<char>(capital_ - 'A' + 'a') + typed : typed;
  for (char c : keys) {
    if (c != ' ' && (c < 'a' || c > 'z')) return std::nullopt;
  }
  size_t first = keys.find_first_not_of(' '), last = keys.find_last_not_of(' ');
  if (first == std::string::npos || last - first + 1 < 2) return std::nullopt;
  std::optional<std::string> english;
  if (env_.mixedWords) english = env_.mixedWords->officialCase(keys);
  // Allow official brand/tech tokens (e.g. chatgpt -> ChatGPT, macos -> macOS) even if spellchecker misses them.
  if (!english && env_.isEnglish && env_.isEnglish(keys)) english = keys;
  // The capital is in the app already and stays as typed.
  if (english && capital_) (*english)[0] = capital_;
  return english;
}

// What Tab turns the composition into, and the mode it goes on in: English (英); in 中, romaji of 日's
// words that are not Zhuyin syllables (日); in 日, Zhuyin syllables with a tone key, kept by handleComposing (中).
std::optional<std::pair<InputMode, std::string>> Controller::compositionOffer() {
  if (choosing_ || composer_->isEmpty() || zhuyinEdited_) return std::nullopt;
  if (!japanese_) {
    if (std::optional<std::string> english = englishTyped()) return std::pair{InputMode::kEnglish, *english};
    if (capital_ || !offersJapanese() || Syllables(*composer_, zhuyinKeys_)) return std::nullopt;
    std::optional<std::string> kana = romajiKana(zhuyinKeys_);
    if (!kana || !japaneseWords(*kana)) return std::nullopt;
    return std::pair{InputMode::kJapanese, japaneseText(*kana)};
  }
  // In romaji only: typed as Zhuyin, こん is dip too.
  if (japanese_ == 1 && env_.settings->flag(Setting::kZhuyinToEnglish)) {
    // Romaji of 日's words stays: たけ is take too.
    std::optional<std::string> kana = romajiKana(zhuyinKeys_);
    if (!kana || !japaneseWords(*kana)) {
      if (std::optional<std::string> english = englishOf(zhuyinKeys_)) return std::pair{InputMode::kEnglish, *english};
    }
  }
  if (!keepsTones()) return std::nullopt;
  Composer& chinese = mandarin();
  if (!HasToneKey(chinese, zhuyinKeys_) || ZhuyinAtEnd(chinese, zhuyinKeys_, nullptr) != zhuyinKeys_) return std::nullopt;
  TypeKeys(chinese, zhuyinKeys_);
  std::string text = chinese.text();
  chinese.clear();
  return std::pair{InputMode::kChinese, text};
}

// Tab: the composition as compositionOffer has it, and on in that mode, English sent to the app and 英
// when 英文模式 is on; the others' keys typed again, for Tab to take on again.
bool Controller::convertComposition() {
  std::optional<std::pair<InputMode, std::string>> offer = compositionOffer();
  if (!offer) return false;
  std::string keys = std::exchange(zhuyinKeys_, "");
  composer_->clear();
  hidePanel();
  if (offer->first == InputMode::kEnglish) {
    client_.insertText(offer->second.substr(capital_ ? 1 : 0));  // takes the composition's place
    if (env_.settings->flag(Setting::kEnglishMode)) {
      setMode(InputMode::kEnglish);
    } else {
      capital_ = 0;
      recentText_.clear();
    }
    return true;
  }
  std::string kana = offer->first == InputMode::kJapanese ? romajiKana(keys).value_or("") : "";
  romaji_.clear();
  setMode(offer->first);
  makeComposer();
  if (offer->first == InputMode::kJapanese) {
    InsertKana(*composer_, kana);
  } else {
    TypeKeys(*composer_, keys);
  }
  zhuyinKeys_ = keys;
  refresh();
  return true;
}

// Replaces the end of the English run that englishRunOffer takes with a composition of it, in 中 or 日.
// False when there is none.
bool Controller::convertEnglishRun() {
  std::optional<RunOffer> offer = englishRunOffer();
  englishRun_.clear();
  englishHintReplaceable_ = false;
  // Only what the preview shows: after plain words like "so ", Tab is a Tab.
  if (!offer) return false;
  std::string typed = offer->keys + std::string(offer->spaces, ' ');
  // The keys must still be right before the caret: the app may have moved it.
  std::string before = client_.textBeforeCaret();
  if (!before.ends_with(typed) || (offer->mode == InputMode::kJapanese && !WordStarts(before, typed.size()))) return false;
  // The composition takes the English's place.
  replacing_ = static_cast<uint32_t>(typed.size());
  if (offer->mode == InputMode::kJapanese) {
    std::string kana = romajiKana(offer->keys).value_or("");
    setMode(InputMode::kJapanese);
    makeComposer();
    InsertKana(*composer_, kana);
    zhuyinKeys_ = offer->keys;  // Tab takes them on again
    zhuyinEdited_ = false;
    refresh();
    return true;
  }
  TypeKeys(*composer_, offer->keys);
  // The keys of an earlier composition, ended by a commit that kept them, are not behind this one.
  zhuyinKeys_.clear();
  zhuyinEdited_ = true;
  env_.englishMode = false;
  refresh();
  client_.showIndicator(ModeLabel(env_));
  return true;
}

bool Controller::willHandleTab(bool shift) const {
  if (!env_.lm || !associated_.empty()) return false;
  const bool inEnglish = EnglishModeActive(env_) &&
                         (!composer_->isEmpty() || SwitchesMode(*env_.settings, Setting::kShiftToggle) ||
                          SwitchesMode(*env_.settings, Setting::kCapsLockToggle));
  if (inEnglish) {
    return !shift && englishHintReplaceable_ && env_.settings->flag(Setting::kEnglishToZhuyin) &&
           (englishHintJapanese_ || HasToneKey(*composer_, ZhuyinAtEnd(*composer_, englishRun_, nullptr)));
  }
  return choosing_ || !composer_->isEmpty();
}

bool Controller::handleComposing(const KeyEvent& event) {
  bool empty = composer_->isEmpty();
  bool extending = event.shift && (event.key == Key::kLeft || event.key == Key::kRight);
  if (!extending && event.key != Key::kReturn) selectAnchor_.reset();
  // Any key that is not typing ends the open romaji first, so it acts on kana.
  if (event.key != Key::kCharacter && event.key != Key::kBackspace && event.key != Key::kEscape) endRomaji();
  switch (event.key) {
    case Key::kSpace:
      // A romanization's Space commits the sentence as Tab does; its first tone is 1, and Down opens the candidates.
      if (romanized() && !empty) {
        composer_->endOpenSyllable();
        commitWithAssociated(composer_->text() + composer_->pendingReading());
        return true;
      }
      if (composer_->hasPendingReading()) {
        if (composer_->completeWithFirstTone() == Composer::KeyResult::kInvalid) client_.beep();
        typed_ = true;
        refresh();
        return true;
      }
      if (empty) return typeFullWidth(' ');
      startChoosingAt(defaultSegment());
      return true;
    case Key::kDown:
      if (empty) return false;
      if (composer_->pendingReading().empty()) startChoosingAt(openSegment().value_or(defaultSegment()));
      return true;
    case Key::kTab: {
      // The sentence as the proof row has it: guesses for syllables still shown as Zhuyin. Shift+Tab
      // when Tab offers English instead.
      if (empty) return false;
      composer_->endOpenSyllable();  // 為 for ㄨㄟ typed last without a tone, where 簡拼 is off
      commitWithAssociated(composer_->text() + composer_->pendingReading());
      return true;
    }
    case Key::kReturn:
      if (empty) return false;
      if (selectAnchor_) return addSelectedWord();
      // A romanization's Return sends the letters as they were typed, as English; once a candidate was
      // picked or the composition edited otherwise, it sends what the composition shows.
      if (romanized() && !zhuyinEdited_ && !zhuyinKeys_.empty()) {
        std::string letters = zhuyinKeys_;
        client_.insertText(letters);  // takes the composition's place
        rememberCommitted(letters);
        composer_->clear();
        zhuyinKeys_.clear();
        hidePanel();
        return true;
      }
      if (romanized()) {  // as shown: the words picked, the other syllables' letters, run together
        Composition shown;
        spell(shown);
        std::string text;
        std::copy_if(shown.text.begin(), shown.text.end(), std::back_inserter(text), [](char c) { return c != ' '; });
        commitWithAssociated(text);
        return true;
      }
      // The text as shown, except that a syllable still open without a tone goes as its
      // Zhuyin, which is a candidate of its own; Zhuyin that is no word yet goes as it is.
      composer_->showSymbols();
      refresh();
      commitWithAssociated(shown_);
      return true;
    case Key::kBackspace:
      if (empty) return false;
      if (!romaji_.empty()) romaji_.pop_back();  // the letter is the reading it takes out
      composer_->backspace();
      typed_ = !cursorMoved_;
      refresh();
      return true;
    case Key::kEscape:
      if (empty) return false;
      composer_->hasPendingReading() ? composer_->clearPendingReading() : composer_->clear();
      romaji_.clear();
      refresh();
      return true;
    case Key::kRight:
      // At the end, where the cursor has nowhere to go, Right opens the candidates and moves on to the
      // next one, as the highlighted guess in the row shown while typing is the one it moves on from.
      if (!empty && !extending && composer_->pendingReading().empty() && composer_->cursor() == composer_->readingCount()) {
        startChoosingAt(openSegment().value_or(defaultSegment()), /*render=*/false);
        if (choosing_) {
          selection_ = std::min(static_cast<int>(candidates_.size()) - 1, selection_ + 1);
          refresh();
        }
        return true;
      }
      [[fallthrough]];
    case Key::kLeft:
    case Key::kHome:
    case Key::kEnd:
      if (empty) return false;
      // The cursor moves between whole syllables, so finish typing one first.
      if (composer_->pendingReading().empty()) {
        size_t cursor = composer_->cursor();
        if (extending && !selectAnchor_) selectAnchor_ = cursor;
        switch (event.key) {
          case Key::kLeft: cursor = cursor > 0 ? cursor - 1 : 0; break;
          case Key::kRight: cursor++; break;
          case Key::kHome: cursor = 0; break;
          default: cursor = composer_->readingCount(); break;
        }
        composer_->setCursor(cursor);
        cursorMoved_ = true;
        refresh();
      }
      return true;
    case Key::kForwardDelete:
      if (empty) return false;
      if (composer_->pendingReading().empty() && composer_->deleteForward()) refresh();
      return true;
    case Key::kUp:
    case Key::kPageUp:
    case Key::kPageDown:
      return !empty;  // keep the app's caret still while composing
    default:
      break;
  }

  char key = SingleCharacter(event);
  if (key < 0x20 || key > 0x7e) {
    if (empty || !IsTypedCharacter(event.characters)) return !empty;
    // A character outside ASCII, as German's ü, goes into the composition as itself, for Backspace to take back.
    cursorMoved_ = false;
    typed_ = true;
    composer_->insertLiteral(event.characters);
    refresh();
    return true;
  }
  cursorMoved_ = false;
  typed_ = true;
  // The keypad's digits pick from the row shown while typing, as they say; typing goes on.
  if (event.numpad && key >= '1' && key < '1' + columns() && rowSegment_ && env_.settings->flag(Setting::kKeypadPicks)) {
    pickFromTypingRow(key - '1');
    return true;
  }
  // Any other key on the numeric keypad types itself rather than Zhuyin or punctuation.
  if (!event.numpad) {
    // 日 keeps a tone digit that ends Zhuyin syllables of the keys, for Tab to make them 中 (compositionOffer);
    // IBM's tone keys are letters and marks, which romaji has its own uses for.
    if (keepsTones() && !event.shift && !zhuyinEdited_ && key >= '0' && key <= '9' && mandarin().isToneKey(key) &&
        ZhuyinAtEnd(mandarin(), zhuyinKeys_, nullptr) == zhuyinKeys_) {
      endRomaji();
      composer_->insertLiteral(env_.fullWidth ? FullWidth(key) : std::string(1, key));
      refresh();
      return true;
    }
    if (std::string unit = japanese_ ? kanaUnit(event, key) : ""; !unit.empty()) {
      typeKana(unit);
      refresh();
      return true;
    }
    endRomaji();
    if (!japanese_ && !event.shift && composer_->isReadingKey(key)) {
      if (empty) {
        std::string before = client_.textBeforeCaret();
        if (before.empty() && !client_.knowsTextBeforeCaret()) before = recentText_;
        composer_->setTextBefore(before);
      }
      if (composer_->typeReadingKey(key) == Composer::KeyResult::kInvalid) client_.beep();
      refresh();
      return true;
    }
    if (!composer_->hasPendingReading() && ((key == '`' && openSymbolList("_punctuation_list")) || (key == '~' && openSymbolList("_emoji_groups")))) {
      return true;
    }
    // Apple's Zhuyin keyboard prints 、 on the \ key; McBopomofo's table has it on ', where ' is no Zhuyin.
    if (key == '\\' && !event.shift && !composer_->isReadingKey('\'')) key = '\'';
    if (japanese_ == 3) key = KanaPunctuationKey(key);
    if (composer_->insertPunctuation(key)) {
      refresh();
      return true;
    }
  }
  // Otherwise the key types itself.
  if (empty) return typeFullWidth(key);
  // Commit, then type the character after it.
  commit();
  recentText_.clear();
  if (typeFullWidth(key)) return true;
  if (env_.appTypesUnhandledKeys) return false;
  client_.insertText(event.characters);
  return true;
}

int Controller::rowOf(int index) const {
  return static_cast<int>(std::upper_bound(rowStarts_.begin(), rowStarts_.end(), index) - rowStarts_.begin()) - 1;
}

int Controller::rowEnd(int row) const {
  return row + 1 < static_cast<int>(rowStarts_.size()) ? rowStarts_[row + 1] : static_cast<int>(candidates_.size());
}

// The candidate of `row` under `column`, or the row's last one when it ends earlier.
int Controller::indexInRow(int row, int column) const {
  int index = rowStarts_[row];
  while (index + 1 < rowEnd(row) && columns_[index + 1] <= column) index++;
  return index;
}

namespace {

std::string ReadWholeFile(const std::string& path) {
  std::ifstream in(Path(path), std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Whether the file's text has `line` (which ends in a newline) as one of its lines, the last one
// even without its newline, as a file saved by hand may end.
bool HasLine(const std::string& text, const std::string& line) {
  std::string lines = "\n" + text + (text.ends_with('\n') ? "" : "\n");
  return lines.find('\n' + line) != std::string::npos;
}

// Adds `line` at the end of the file, which is made, with its folder, when missing. A last line
// without its newline gets one first, or the two would run together.
bool AppendLine(const std::string& path, const std::string& line) {
  std::error_code error;
  std::filesystem::create_directories(Path(path).parent_path(), error);
  std::string text = ReadWholeFile(path);
  std::ofstream out(Path(path), std::ios::binary | std::ios::app);
  if (!text.empty() && !text.ends_with('\n')) out << '\n';
  out << line;
  return out.flush().good();
}

// After a write of ours the files are read again even if their times did not move, as a clock
// that ticks coarsely (Windows') leaves them the same for a write that follows at once.
void ReloadAfterEdit(Environment& env) {
  env.userPhrasesStamp.reset();
  env.excludedPhrasesStamp.reset();
  env.japanesePhrasesStamp.reset();
  env.japaneseExcludedStamp.reset();
  ReloadUserPhrases(env);
}
}  // namespace

bool Controller::addSelectedWord() {
  size_t from = std::min(*selectAnchor_, composer_->cursor()), to = std::max(*selectAnchor_, composer_->cursor());
  selectAnchor_.reset();
  std::optional<std::pair<std::string, std::string>> word = composer_->wordIn(from, to);
  std::string text = word ? ReadWholeFile(phrasesPath()) : "";
  std::string line = word ? word->first + ' ' + word->second + '\n' : "";
  bool already = HasLine(text, line);
  // At least two syllables: one is a word of the dictionary already.
  if (!word || to - from < 2 || env_.userPhrasesPath.empty() || already || !AppendLine(phrasesPath(), line)) {
    client_.beep();
    refresh();
    return true;
  }
  ReloadAfterEdit(env_);
  composer_->reloadWords();
  notice_ = "已加入自訂詞「" + word->first + "」";
  refresh();
  return true;
}

bool Controller::handleChoosing(const KeyEvent& event) {
  // Delete, or Shift+Backspace where there is no Delete key (a laptop's takes fn).
  bool excludes = event.key == Key::kForwardDelete || (event.key == Key::kBackspace && event.shift);
  bool confirming = excludeConfirm_ && excludes;
  if (!confirming) excludeConfirm_ = false;  // any other key takes the question back
  std::string undoable = event.key == Key::kBackspace && !event.shift ? undoLine_ : "";
  std::string undoPath = undoPath_;
  notice_.clear();
  undoLine_.clear();
  if (!undoable.empty()) {
    undoLastLine(undoPath, undoable);
    return true;
  }
  int count = static_cast<int>(candidates_.size());
  int row = rowOf(selection_), rows = static_cast<int>(rowStarts_.size());
  int column = columns_[selection_];
  Key key = event.key;
  if (env_.settings->flag(Setting::kVertical)) {  // a column: ↑↓ go along it, ←→ turn its pages
    if (key == Key::kDown) key = Key::kRight;
    else if (key == Key::kUp && selection_ > 0) key = Key::kLeft;  // from the first, Up returns to the sentence
    else if (key == Key::kLeft) key = Key::kPageUp;
    else if (key == Key::kRight) key = Key::kPageDown;
  }
  switch (key) {
    case Key::kLeft:
      selection_ = std::max(0, selection_ - 1);
      break;
    case Key::kRight:
      selection_ = std::min(count - 1, selection_ + 1);
      break;
    case Key::kDown:
      // Down opens the grid and moves down in the same column.
      if (row + 1 < rows) {
        expanded_ = true;
        selection_ = indexInRow(row + 1, column);
      }
      break;
    case Key::kUp:
      if (expanded_ && row > 0) {
        selection_ = indexInRow(row - 1, column);
      } else if (expanded_) {
        expanded_ = false;  // Up from the grid's first row folds it back
      } else if (row > 0) {
        selection_ = rowStarts_[row - 1];
      } else {
        dropSymbolList();
        choosing_ = false;  // past the first row, Up returns to the sentence
      }
      break;
    case Key::kSpace:
      if (romanized()) {  // picks, as Return does: a romanization's Space commits
        pick(selection_);
        return true;
      }
      [[fallthrough]];
    case Key::kPageDown:
      if (expanded_) {
        selection_ = indexInRow(std::min(rows - 1, row + kExpandedRows), column);
      } else {
        selection_ = rowStarts_[(row + 1) % rows];
      }
      break;
    case Key::kPageUp:
      if (expanded_) {
        selection_ = indexInRow(std::max(0, row - kExpandedRows), column);
      } else {
        selection_ = rowStarts_[std::max(row - 1, 0)];  // wrapping back lands on the rarest row
      }
      break;
    case Key::kReturn:
      pick(selection_);
      return true;
    case Key::kTab: {
      if (!symbolReading_.empty()) return true;  // a list has no doubtful words to go on to
      std::optional<size_t> next = doubtfulAfter(activeStart_, event.shift);
      if (next) startChoosingAt(*next);
      return true;
    }
    case Key::kEscape:
      if (expanded_ && symbolReading_.empty()) {
        expanded_ = false;
      } else if (symbolReading_.rfind("_emoji_list_", 0) == 0) {  // back to the groups, on the one it was
        int group = std::atoi(symbolReading_.c_str() + std::strlen("_emoji_list_"));
        composer_->backspace();
        if (openSymbolList("_emoji_groups") && choosing_ && group < static_cast<int>(env_.lm->emojiGroupCount())) {
          selection_ = static_cast<int>(candidates_.size() - env_.lm->emojiGroupCount()) + group;  // after ～
          refresh();
        }
        return true;
      } else {
        choosing_ = false;
        if (!symbolReading_.empty()) composer_->backspace();
      }
      break;
    case Key::kBackspace:
      if (event.alt) {
        forgetSelectedLearned();
        return true;
      }
      if (event.shift) {
        excludeSelected();
        return true;
      }
      choosing_ = false;
      if (!symbolReading_.empty()) composer_->backspace();
      break;
    case Key::kForwardDelete:
      excludeSelected();
      return true;
    default: {
      char c = SingleCharacter(event);
      if (c == '+' && symbolReading_.empty()) {
        promoteSelected();
        return true;
      }
      if (c >= '1' && c < '1' + columns()) {
        int index = rowStarts_[row] + (c - '1');  // the selection's row carries the labels
        if (index < rowEnd(row)) pick(index);
        return true;
      }
      if (!symbolReading_.empty()) {  // the list of the key, or none: it is taken out and the key goes on
        bool symbols = symbolReading_.rfind("_punctuation_list", 0) == 0;
        composer_->backspace();
        symbolReading_.clear();
        if (!event.numpad && symbols && c && openSymbolList("_punctuation_list_" + std::string(1, c))) return true;
      }
      // Any other typing leaves the choice as it is and keeps composing.
      choosing_ = false;
      return handleComposing(event);
    }
  }
  refresh();
  return true;
}

// MARK: Choosing

// Before the cursor (macOS): the word ending at or holding the syllable before the cursor, the
// first word at the start. After it (Windows): the segment (or the rest of the phrase) right
// after the cursor, or, with the cursor at the end, the first doubtful segment so Space goes
// straight to the likely mistake; moved to the end by the user, the last character.
size_t Controller::defaultSegment() const {
  size_t cursor = composer_->cursor();
  if (env_.settings->get(Setting::kCandidatePosition) == 1) {
    for (const Segment& segment : composer_->segments()) {
      if (cursor <= segment.start + segment.length) return segment.start;
    }
    return composer_->segments().back().start;
  }
  if (cursor < composer_->readingCount()) {
    for (const Segment& segment : composer_->segments()) {
      if (cursor < segment.start + segment.length) return std::max(cursor, segment.start);
    }
  }
  if (cursorMoved_) return composer_->readingCount() - 1;
  for (const Segment& segment : composer_->segments()) {
    if (segment.doubtful) return segment.start;
  }
  return composer_->segments().back().start;
}

std::optional<size_t> Controller::openSegment() const {
  if (composer_->shownReading().empty()) return std::nullopt;
  return segmentBeforeCursor();
}

std::optional<size_t> Controller::segmentBeforeCursor() const {
  if (composer_->cursor() == 0) return std::nullopt;
  size_t before = composer_->cursor() - 1;
  for (const Segment& segment : composer_->segments()) {
    if (before >= segment.start && before < segment.start + segment.length) return segment.start;
  }
  return std::nullopt;
}

int Controller::columns() const {
  return kGridColumns + std::clamp(env_.settings->get(Setting::kGridColumns), 0, kMaxGridColumns - kGridColumns);
}

int Controller::span(const std::string& candidate, int limit) const {
  if (env_.settings->flag(Setting::kVertical)) return 1;  // a line each: a page holds columns() of them, whatever their width
  return std::clamp(env_.columnsSpannedBy ? env_.columnsSpannedBy(candidate) : 1, 1, limit);
}

size_t Controller::firstRowSize(const std::vector<std::string>& words) const {
  size_t count = 0;
  int limit = columns();
  for (int used = 0; count < words.size(); count++) {
    used += span(words[count], limit);
    if (used > limit) break;
  }
  return count;
}

// The next doubtful segment in reading order, wrapping around, excluding `start`.
std::optional<size_t> Controller::doubtfulAfter(size_t start, bool backwards) const {
  std::vector<size_t> doubtful;
  for (const Segment& segment : composer_->segments()) {
    if (segment.doubtful && segment.start != start) doubtful.push_back(segment.start);
  }
  if (doubtful.empty()) return std::nullopt;
  if (backwards) {
    for (auto it = doubtful.rbegin(); it != doubtful.rend(); ++it) {
      if (*it < start) return *it;
    }
    return doubtful.back();
  }
  for (size_t candidate : doubtful) {
    if (candidate > start) return candidate;
  }
  return doubtful.front();
}

bool Controller::choosesFromEnd() const {
  return env_.settings->get(Setting::kCandidatePosition) == 1;
}

std::vector<std::string> Controller::choicesFor(const Segment& segment, int* readingIndex) const {
  std::vector<std::string> candidates = composer_->candidates(segment, choosesFromEnd());
  if (env_.candidatesAlwaysOpen) {
    // The first candidate is what Space takes, so it is the text as shown: the longest candidate
    // the text ends with (你好, not 好; 現 of 要現, not the phrase 藥線).
    std::string text;
    for (const Segment& before : composer_->segments()) {
      if (before.start + before.length <= segment.start) text += before.text;
    }
    std::vector<uint32_t> shown = CharModel::CodePoints(text + segment.text);
    auto showing = std::find_if(candidates.begin(), candidates.end(), [&](const std::string& candidate) {
      std::vector<uint32_t> word = CharModel::CodePoints(candidate);
      return word.size() <= shown.size() && std::equal(word.begin(), word.end(), shown.end() - word.size());
    });
    if (showing != candidates.end()) std::rotate(candidates.begin(), showing, showing + 1);
  }
  // The syllables' Zhuyin itself, as the system keyboards offer it: last in the first row when
  // every column holds one candidate each (iOS) and it fits that column, otherwise right after
  // the first row, which keeps the candidates' digits and leaves no column empty.
  *readingIndex = -1;
  // Punctuation readings start with _; one spelling of several syllables has no one Zhuyin.
  if (candidates.empty() || segment.reading.rfind("_", 0) == 0 || segment.reading.find(Reading::kOr) != std::string::npos) {
    return candidates;
  }
  std::string zhuyin;
  for (char c : segment.reading) {
    if (c != '-' && c != Composer::kAnyTone) zhuyin += c;  // the grid's separator
  }
  if (std::find(candidates.begin(), candidates.end(), zhuyin) == candidates.end()) {
    int firstRow = static_cast<int>(firstRowSize(candidates));
    int limit = columns();
    *readingIndex = firstRow < limit || span(zhuyin, limit) > 1 ? firstRow : limit - 1;
    candidates.insert(candidates.begin() + *readingIndex, zhuyin);
  }
  return candidates;
}

void Controller::pack(const std::vector<std::string>& words, std::vector<int>* rowStarts, std::vector<int>* columns) const {
  rowStarts->clear();
  columns->clear();
  int limit = this->columns(), column = limit;  // the parameter columns shadows the method
  for (int i = 0; i < static_cast<int>(words.size()); i++) {
    int width = span(words[i], limit);
    if (column + width > limit) {
      rowStarts->push_back(i);
      column = 0;
    }
    columns->push_back(column);
    column += width;
  }
}

std::optional<Segment> Controller::activeSegment() const {
  std::optional<Segment> segment = composer_->segmentFrom(activeStart_);
  if (!segment || activeEnd_ >= segment->start + segment->length) return segment;
  size_t length = activeEnd_ - segment->start;
  size_t cut = 0;
  for (size_t i = 0; i < length; i++) cut = segment->reading.find('-', cut) + 1;  // the grid's separator
  // Its characters too when the phrase has one per syllable.
  std::u16string text = ToUtf16(segment->text);
  return Segment{text.size() == segment->length ? ToUtf8(text.substr(0, length)) : "", segment->reading.substr(0, cut - 1),
                 segment->start, length, false};
}

void Controller::startChoosingAt(size_t start, bool render) {
  symbolReading_.clear();
  excludeConfirm_ = false;
  notice_.clear();
  undoLine_.clear();
  activeStart_ = start;
  activeEnd_ = SIZE_MAX;
  std::optional<Segment> whole = composer_->segmentFrom(start);
  size_t cursor = composer_->cursor();
  // Choosing the word before the cursor, with the cursor inside a phrase, is choosing the
  // phrase's part before it: 打 of 打|字.
  if (choosesFromEnd() && whole && start < cursor && cursor < whole->start + whole->length) activeEnd_ = cursor;
  std::optional<Segment> segment = activeSegment();
  if (!segment) return;
  std::vector<std::string> candidates = choicesFor(*segment, &readingIndex_);
  if (candidates.empty()) return;
  if (!env_.candidatesAlwaysOpen && pinnedRow_ && pinnedRow_->start == segment->start &&
      pinnedRow_->length == segment->length && pinnedRow_->columns == columns() &&
      pinnedRow_->reading == segment->reading) {
    std::string readingWord = readingIndex_ >= 0 ? candidates[readingIndex_] : "";
    std::vector<std::string> ordered;
    ordered.reserve(candidates.size());
    for (const std::string& word : pinnedRow_->words) {
      if (std::find(candidates.begin(), candidates.end(), word) != candidates.end()) ordered.push_back(word);
    }
    for (const std::string& word : candidates) {
      if (std::find(ordered.begin(), ordered.end(), word) == ordered.end()) ordered.push_back(word);
    }
    candidates = std::move(ordered);
    if (!readingWord.empty()) {
      auto at = std::find(candidates.begin(), candidates.end(), readingWord);
      readingIndex_ = at != candidates.end() ? static_cast<int>(at - candidates.begin()) : -1;
    }
  }
  choosing_ = true;
  expanded_ = false;
  firstRow_ = 0;
  candidates_ = std::move(candidates);
  pack(candidates_, &rowStarts_, &columns_);
  auto current = std::find(candidates_.begin(), candidates_.end(), segment->text);
  // Always open, choosing starts at the first candidate, which is the text as shown (choicesFor).
  selection_ = current == candidates_.end() || env_.candidatesAlwaysOpen ? 0 : static_cast<int>(current - candidates_.begin());
  if (render) refresh();
}

void Controller::choose(int index) {
  if (choosing_ && index >= 0 && index < static_cast<int>(candidates_.size())) pick(index);
}

void Controller::chooseAndCommit(int index) {
  if (!choosing_ || index < 0 || index >= static_cast<int>(candidates_.size())) return;
  pick(index, /*moveOn=*/false);
  if (composer_->isEmpty()) return;  // the Zhuyin itself, which already sent the composition
  composer_->endOpenSyllable();
  commitWithAssociated(composer_->text() + composer_->pendingReading());
}

bool Controller::openSymbolList(const std::string& reading) {
  if (!composer_->insertSymbols(reading)) return false;
  startChoosingAt(composer_->cursor() - 1);
  if (!choosing_) {  // no candidates to choose from
    composer_->backspace();
    refresh();
    return true;
  }
  symbolReading_ = reading;
  expanded_ = true;  // the whole list, not a row of it
  refresh();
  return true;
}

void Controller::forgetSelectedLearned() {
  if (!symbolReading_.empty() || !personal_ || !env_.userChoices) {
    client_.beep();
    return;
  }
  std::optional<Segment> segment = activeSegment();
  if (!segment || selection_ == readingIndex_) {
    client_.beep();
    return;
  }
  std::string word = candidates_[selection_];
  if (!composer_->forgetLearnedWord(*segment, word, choosesFromEnd())) {
    client_.beep();
    return;
  }
  env_.userChoicesDirty = true;
  SaveUserChoices(env_);
  notice_ = "已忘記學習紀錄「" + word + "」";
  refresh();
}

void Controller::excludeSelected() {
  if (!symbolReading_.empty()) {  // symbols and emoji are no dictionary words to exclude
    client_.beep();
    return;
  }
  std::optional<Segment> segment = activeSegment();
  if (!segment || selection_ == readingIndex_ || env_.userPhrasesPath.empty()) {
    client_.beep();  // the Zhuyin itself is no word
    return;
  }
  std::string word = candidates_[selection_];
  std::string reading = composer_->readingOf(*segment, word, choosesFromEnd());
  if (reading.empty() || reading.find('_') != std::string::npos) {  // punctuation (_punctuation_…) is no word either
    client_.beep();
    return;
  }
  if (!excludeConfirm_) {  // the first press asks, in the proof row
    excludeConfirm_ = true;
    refresh();
    return;
  }
  excludeConfirm_ = false;
  std::string path = excludedPath();
  if (!AppendLine(path, word + ' ' + reading + '\n')) {
    client_.beep();
    return;
  }
  ReloadAfterEdit(env_);
  composer_->reloadWords();
  // The selection stays where it was, now on the next candidate, and the grid as open as it was.
  int place = selection_;
  bool wasExpanded = expanded_;
  choosing_ = false;
  pinnedRow_.reset();
  startChoosingAt(activeStart_);
  if (choosing_) {
    selection_ = std::min(place, static_cast<int>(candidates_.size()) - 1);
    expanded_ = wasExpanded;
  }
  notice_ = "已排除「" + word + "」，按 " + env_.backspaceKeycap + " 還原";  // in the panel, which the badge under the caret would be pushed aside by
  undoLine_ = word + ' ' + reading + '\n';
  undoPath_ = path;
  refresh();
}

void Controller::promoteSelected() {
  std::optional<Segment> segment = activeSegment();
  if (!segment || selection_ == readingIndex_ || env_.userPhrasesPath.empty()) {
    client_.beep();  // the Zhuyin itself is no word
    return;
  }
  std::string word = candidates_[selection_];
  std::string reading = composer_->readingOf(*segment, word, choosesFromEnd());
  if (reading.empty() && fuzzy_) {  // the only word that has none: one of a near sound, which the typed Zhuyin does not read as
    notice_ = "「" + word + "」是近似音，不能加入自訂詞";
    refresh();
    return;
  }
  // A reading typed without a tone stands for several; the file's lines have the whole one. Punctuation
  // (_punctuation_…) is no word.
  if (reading.empty() || reading.find(Composer::kAnyTone) != std::string::npos || reading.find(Reading::kOr) != std::string::npos ||
      reading.find('_') != std::string::npos) {
    client_.beep();
    return;
  }
  std::string line = word + ' ' + reading + '\n';
  std::string text = ReadWholeFile(phrasesPath());
  bool already = HasLine(text, line);
  if (already || !AppendLine(phrasesPath(), line)) {
    client_.beep();
    return;
  }
  ReloadAfterEdit(env_);
  composer_->reloadWords();
  bool wasExpanded = expanded_;
  choosing_ = false;
  pinnedRow_.reset();
  startChoosingAt(activeStart_);
  if (choosing_) {  // the selection follows the word, which now comes first
    auto first = std::find(candidates_.begin(), candidates_.end(), word);
    if (first != candidates_.end()) selection_ = static_cast<int>(first - candidates_.begin());
    expanded_ = wasExpanded;
  }
  notice_ = "已加入自訂詞「" + word + "」，按 " + env_.backspaceKeycap + " 還原";
  undoLine_ = line;
  undoPath_ = phrasesPath();
  refresh();
}

void Controller::undoLastLine(const std::string& path, const std::string& line) {
  std::filesystem::path file = Path(path);
  std::string text = ReadWholeFile(path);
  // Only the line that was added, still the last: the file may have been edited since.
  if (text.size() < line.size() || text.compare(text.size() - line.size(), line.size(), line) != 0) {
    client_.beep();
    return;
  }
  // Cut off in place: rewriting the file would leave it empty if the write stopped half way.
  std::error_code error;
  std::filesystem::resize_file(file, text.size() - line.size(), error);
  if (error) {
    client_.beep();
    return;
  }
  ReloadAfterEdit(env_);
  composer_->reloadWords();
  std::string word = line.substr(0, line.find(' '));
  choosing_ = false;
  pinnedRow_.reset();
  startChoosingAt(activeStart_);
  if (choosing_) {
    auto back = std::find(candidates_.begin(), candidates_.end(), word);
    if (back != candidates_.end()) selection_ = static_cast<int>(back - candidates_.begin());
  }
  notice_ = "已還原「" + word + "」";
  refresh();
}

void Controller::pickFromTypingRow(int index) {
  startChoosingAt(*rowSegment_, /*render=*/false);
  if (choosing_ && index >= 0 && index < rowEnd(0)) {
    pick(index, /*moveOn=*/false);
  } else {
    client_.beep();
    choosing_ = false;
    refresh();
  }
}

void Controller::clickCandidate(int row, int index) {
  if (!associated_.empty()) {
    if (row == 0 && index >= 0 && index < static_cast<int>(associated_.size())) pickAssociated(index);
    return;
  }
  // From the window, or on Windows from any app through the server's pipe: anything may come.
  if (row < 0 || index < 0) return;
  // The row shown while typing is not candidates_, which holds the last word chosen, if any:
  // pickFromTypingRow checks the index against the row it opens.
  if (!choosing_) {
    if (row == 0 && rowSegment_) pickFromTypingRow(index);
    return;
  }
  if (index >= static_cast<int>(candidates_.size()) || row >= static_cast<int>(candidates_.size())) return;
  if (!expanded_ && row != 0) return;
  int shown = expanded_ ? firstRow_ + row : rowOf(selection_);
  if (shown >= static_cast<int>(rowStarts_.size())) return;
  int at = rowStarts_[shown] + index;
  if (at < rowEnd(shown)) pick(at);
}

void Controller::toggleGrid() {
  if (!choosing_ && rowSegment_) startChoosingAt(*rowSegment_);
  if (!choosing_) return;
  expanded_ = !expanded_;
  refresh();
}

void Controller::pick(int index, bool moveOn) {
  if (symbolReading_ == "_emoji_groups") {
    // The symbols before the groups (～) are picked as any; a group's emoji take the place of the groups.
    int symbols = static_cast<int>(candidates_.size() - env_.lm->emojiGroupCount());
    if (index >= symbols) {
      composer_->backspace();
      openSymbolList("_emoji_list_" + std::to_string(index - symbols));
      return;
    }
  }
  excludeConfirm_ = false;
  notice_.clear();
  undoLine_.clear();
  zhuyinEdited_ = true;  // also when picked by a click, which passes no key
  std::optional<Segment> segment = activeSegment();
  if (segment && index == readingIndex_) {
    // The grid holds only words, so the Zhuyin goes in with the rest of the composition, ending it.
    std::string before, after;
    for (const Segment& other : composer_->segments()) {
      if (other.start + other.length <= segment->start) {
        before += other.text;
      } else if (other.start >= segment->start + segment->length) {
        after += other.text;
      } else {
        // A phrase the chosen part is inside keeps its characters before and after that part.
        // shortcut: a phrase without one character per syllable drops them; such phrases are rare.
        std::u16string text = ToUtf16(other.text);
        if (text.size() != other.length) continue;
        size_t end = segment->start + segment->length;
        if (other.start < segment->start) before += ToUtf8(text.substr(0, segment->start - other.start));
        if (other.start + other.length > end) after += ToUtf8(text.substr(end - other.start));
      }
    }
    std::string text = before + candidates_[index] + after;
    client_.insertText(text);
    rememberCommitted(text);
    learn(text);
    composer_->clear();
    choosing_ = false;
    hidePanel();
    return;
  }
  if (segment) {
    uint64_t beforeVer = env_.userChoices ? env_.userChoices->version() : 0;
    composer_->choose(*segment, candidates_[index], choosesFromEnd());
    if (env_.userChoices && env_.userChoices->version() != beforeVer) {
      env_.userChoicesDirty = true;
      SaveUserChoices(env_);
    }
  }
  std::optional<size_t> next;
  if (moveOn && env_.settings->flag(Setting::kNextDoubtful)) next = doubtfulAfter(activeStart_, false);
  if (next) {
    startChoosingAt(*next);
  } else {
    choosing_ = false;
    refresh();
  }
}

// MARK: Output

void Controller::showPanel(PanelContent content) {
  content.gridAligned = content.expanded || env_.settings->flag(Setting::kRowWidth);
  content.vertical = env_.settings->flag(Setting::kVertical);
  panel_ = content;
  client_.showPanel(content);
}

void Controller::hidePanel() {
  associated_.clear();
  rowSegment_.reset();
  pinnedRow_.reset();
  client_.hideHint();
  if (!panel_) return;
  panel_.reset();
  client_.hidePanel();
}

void Controller::dropSymbolList() {
  if (!choosing_ || symbolReading_.empty()) return;
  composer_->backspace();
  symbolReading_.clear();
}

namespace {

bool IsHiragana(std::string_view text) {
  std::string value(text);
  bool hiragana = !value.empty();
  for (size_t at = 0; at < value.size();) {
    char32_t c = NextCodePoint(value, at);
    hiragana = hiragana && ((c >= U'ぁ' && c <= U'ゖ') || c == U'ー');
  }
  return hiragana;
}

std::string Join(const std::vector<std::string>& units, size_t count) {
  std::string joined;
  for (size_t i = 0; i < count; i++) joined += units[i];
  return joined;
}

// The Zhuyin that writes a romaji spelling's sounds (shi: ㄒㄧ, tsu: ㄘㄨ, kya: ㄎㄧㄚ, -: ㄦ, the key ー is on),
// with ㄒㄧㄚ beside ㄒㄚ for sha and ㄩ beside ㄧㄨ; none for a spelling with other letters.
std::vector<std::string> ZhuyinSpellings(const std::string& romaji) {
  static const std::pair<std::string, const char*> kSounds[] = {
      {"sh", "ㄒ"}, {"ch", "ㄑ"}, {"ts", "ㄘ"}, {"k", "ㄎ"}, {"g", "ㄍ"}, {"s", "ㄙ"}, {"z", "ㄗ"}, {"t", "ㄊ"}, {"d", "ㄉ"},
      {"n", "ㄋ"},  {"h", "ㄏ"},  {"b", "ㄅ"},  {"p", "ㄆ"}, {"m", "ㄇ"}, {"r", "ㄌ"}, {"f", "ㄈ"}, {"j", "ㄐ"}, {"w", "ㄨ"},
      {"y", "ㄧ"},  {"a", "ㄚ"},  {"i", "ㄧ"},  {"u", "ㄨ"}, {"e", "ㄝ"}, {"o", "ㄛ"}, {"-", "ㄦ"}};
  std::string zhuyin;
  for (size_t at = 0; at < romaji.size();) {
    auto sound = std::find_if(std::begin(kSounds), std::end(kSounds), [&](const auto& s) { return romaji.compare(at, s.first.size(), s.first) == 0; });
    if (sound == std::end(kSounds)) return {};
    zhuyin += sound->second;
    at += sound->first.size();
  }
  std::vector<std::string> spellings{zhuyin};
  constexpr size_t kSymbol = 3;  // bytes
  bool palatal = zhuyin.starts_with("ㄒ") || zhuyin.starts_with("ㄑ") || zhuyin.starts_with("ㄐ");
  if (palatal && zhuyin.size() > kSymbol && zhuyin.compare(kSymbol, kSymbol, "ㄧ") != 0 && zhuyin.compare(kSymbol, kSymbol, "ㄝ") != 0) {
    spellings.push_back(zhuyin.substr(0, kSymbol) + "ㄧ" + zhuyin.substr(kSymbol));
  }
  for (size_t i = 0, count = spellings.size(); i < count; i++) {
    if (size_t at = spellings[i].find("ㄧㄨ"); at != std::string::npos) spellings.push_back(std::string(spellings[i]).replace(at, 2 * kSymbol, "ㄩ"));
  }
  return spellings;
}

}  // namespace

namespace {
// JIS かな on a US keyboard, as Mozc's ibus key_translator has it: what each character types. Shift's
// letters are their kana but for ぃ and っ (kanaUnit); Shift's 、。・「」 are punctuation (KanaPunctuationKey).
constexpr std::pair<char, std::string_view> kKanaKeys[] = {
    {'`', "ろ"}, {'1', "ぬ"}, {'2', "ふ"}, {'3', "あ"}, {'4', "う"}, {'5', "え"}, {'6', "お"}, {'7', "や"}, {'8', "ゆ"},
    {'9', "よ"}, {'0', "わ"}, {'-', "ほ"}, {'=', "へ"}, {'q', "た"}, {'w', "て"}, {'e', "い"}, {'r', "す"}, {'t', "か"},
    {'y', "ん"}, {'u', "な"}, {'i', "に"}, {'o', "ら"}, {'p', "せ"}, {'[', "゛"}, {']', "゜"}, {'\\', "む"}, {'a', "ち"},
    {'s', "と"}, {'d', "し"}, {'f', "は"}, {'g', "き"}, {'h', "く"}, {'j', "ま"}, {'k', "の"}, {'l', "り"}, {';', "れ"},
    {'\'', "け"}, {'z', "つ"}, {'x', "さ"}, {'c', "そ"}, {'v', "ひ"}, {'b', "こ"}, {'n', "み"}, {'m', "も"}, {',', "ね"},
    {'.', "る"}, {'/', "め"}, {'~', "ろ"}, {'!', "ぬ"}, {'@', "ふ"}, {'#', "ぁ"}, {'$', "ぅ"}, {'%', "ぇ"}, {'^', "ぉ"},
    {'&', "ゃ"}, {'*', "ゅ"}, {'(', "ょ"}, {')', "を"}, {'_', "ー"}, {'+', "へ"}, {'{', "゛"}, {':', "れ"}, {'"', "け"},
};
// The marks after a kana, as Mozc's kana.tsv joins them.
constexpr std::string_view kVoicedKana[][2] = {
    {"う゛", "ゔ"}, {"か゛", "が"}, {"き゛", "ぎ"}, {"く゛", "ぐ"}, {"け゛", "げ"}, {"こ゛", "ご"}, {"さ゛", "ざ"}, {"し゛", "じ"},
    {"す゛", "ず"}, {"せ゛", "ぜ"}, {"そ゛", "ぞ"}, {"た゛", "だ"}, {"ち゛", "ぢ"}, {"つ゛", "づ"}, {"て゛", "で"}, {"と゛", "ど"},
    {"は゛", "ば"}, {"ひ゛", "び"}, {"ふ゛", "ぶ"}, {"へ゛", "べ"}, {"ほ゛", "ぼ"}, {"は゜", "ぱ"}, {"ひ゜", "ぴ"}, {"ふ゜", "ぷ"},
    {"へ゜", "ぺ"}, {"ほ゜", "ぽ"},
};

}  // namespace

void Controller::loadKana(int japanese) {
  if (japanese == kanaTable_) return;
  kanaTable_ = japanese;
  kana_.clear();
  if (japanese == 3) {  // each key's kana is its own spelling, and a kana and its mark spell another
    for (const auto& [key, kana] : kKanaKeys) kana_.emplace(kana, kana);
    for (const std::string_view kana : {"ぃ", "っ"}) kana_.emplace(kana, kana);
    for (const auto& voiced : kVoicedKana) kana_.emplace(voiced[0], voiced[1]);
    return;
  }
  constexpr size_t kPrefix = sizeof("_kana_") - 1;
  // McBopomofo's table: a spelling's hiragana, then its katakana and, for a few, a word.
  for (std::string_view row : env_.lm->rowsStartingWith("_kana_")) {
    size_t space = row.find(' '), end = row.find(' ', space + 1);
    if (space == std::string_view::npos || end == std::string_view::npos) continue;
    std::string spelling(row.substr(kPrefix, space - kPrefix));
    std::string_view value = row.substr(space + 1, end - space - 1);
    if (!IsHiragana(value)) continue;
    if (japanese == 1) {
      kana_.emplace(spelling, value);
    } else {
      for (const std::string& zhuyin : ZhuyinSpellings(spelling)) kana_.emplace(zhuyin, value);
    }
  }
  if (japanese != 1) kana_.emplace("ㄣ", "ん");
}

std::string Controller::kanaUnit(const KeyEvent& event, char key) const {
  if (japanese_ == 3) {
    bool letter = std::isalpha(static_cast<unsigned char>(key));
    char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(key)));
    if (letter && (event.shift || (key != lower && !event.capsLock))) {
      if (lower == 'e') return "ぃ";
      if (lower == 'z') return "っ";
    }
    auto found = std::find_if(std::begin(kKanaKeys), std::end(kKanaKeys), [&](const auto& k) { return k.first == (letter ? lower : key); });
    return found == std::end(kKanaKeys) ? "" : std::string(found->second);
  }
  if (event.shift) return "";
  if (japanese_ == 1) {
    bool letter = (key >= 'a' && key <= 'z') || key == '-' || (key == '\'' && romaji_ == std::vector<std::string>{"n"});
    return letter ? std::string(1, key) : "";
  }
  std::vector<Formosa::Mandarin::BPMF::Component> components = KeyboardLayout(keyboardLayout_)->keyToComponents(key);
  return components.empty() ? "" : Formosa::Mandarin::BPMF(components[0]).composedString();
}

std::string Controller::kanaOf(const std::string& spelling) const {
  auto found = kana_.find(spelling);
  return found == kana_.end() ? "" : found->second;
}

void Controller::putKana(size_t units, const std::string& kana) {
  for (size_t i = 0; i < romaji_.size(); i++) composer_->backspace();
  // The letters go with the first kana they spell (kya: き), for F9 and F10; Zhuyin's and かな's are no letters.
  InsertKana(*composer_, kana, japanese_ == 1 ? Join(romaji_, units) : "");
  romaji_.erase(romaji_.begin(), romaji_.begin() + units);
  for (const std::string& unit : romaji_) composer_->insertLiteral(unit);
}

bool Controller::spellKana(std::vector<std::string>& open, std::string& kana, const std::string& unit) const {
  open.push_back(unit);
  while (!open.empty()) {
    std::string spelling = Join(open, open.size());
    auto next = kana_.upper_bound(spelling);
    if (next != kana_.end() && next->first.starts_with(spelling)) return true;  // a spelling goes on from here
    if (std::string whole = kanaOf(spelling); !whole.empty()) {
      kana += whole;
      open.clear();
      return true;
    }
    std::string head = kanaOf(Join(open, open.size() - 1));
    if (!head.empty()) {  // ka then k, or n then k
      kana += head;
      open.erase(open.begin(), open.end() - 1);
    } else if (open.size() >= 2 && open[0] == open[1]) {  // kk, with the second still open
      kana += "っ";
      open.erase(open.begin());
    } else {  // spells no kana: the unit is not taken
      open.pop_back();
      return false;
    }
  }
  return true;
}

void Controller::typeKana(const std::string& unit) {
  if (composer_->isEmpty()) romaji_.clear();
  std::vector<std::string> open = romaji_;
  std::string kana;
  std::string typed = Join(romaji_, romaji_.size()) + unit, kept;
  // A unit that spells no kana with what follows stays a letter (ws: w, then s), as in other IMEs.
  while (!spellKana(open, kana, unit)) {
    std::string first = open.empty() ? unit : open.front();
    kana += first;
    kept += first;
    if (open.empty()) break;
    open.erase(open.begin());
  }
  for (size_t i = 0; i < romaji_.size(); i++) composer_->backspace();
  // shortcut: the kept letters come off the front of the letters, right unless kana come before them in one key.
  std::string letters = japanese_ == 1 ? typed.substr(kept.size(), typed.size() - kept.size() - Join(open, open.size()).size()) : "";
  InsertKana(*composer_, kana, letters);
  for (const std::string& rest : open) composer_->insertLiteral(rest);
  romaji_ = std::move(open);
}

// Half-width katakana: each of these, then the voiced and semi-voiced as their base and a mark.
constexpr std::u32string_view kFullKana = U"ァアィイゥウェエォオカキクケコサシスセソタチッツテトナニヌネノハヒフヘホマミムメモャヤュユョヨラリルレロワヲンー。「」、・";
constexpr std::u32string_view kHalfKana = U"ｧｱｨｲｩｳｪｴｫｵｶｷｸｹｺｻｼｽｾｿﾀﾁｯﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓｬﾔｭﾕｮﾖﾗﾘﾙﾚﾛﾜｦﾝｰ｡｢｣､･";
constexpr std::u32string_view kVoiced = U"ガギグゲゴザジズゼゾダヂヅデドバビブベボヴ", kVoicedBase = U"カキクケコサシスセソタチツテトハヒフヘホウ";
constexpr std::u32string_view kSemiVoiced = U"パピプペポ", kSemiVoicedBase = U"ハヒフヘホ";

std::string Controller::convertKana(Key key) const {
  std::u32string text;
  for (const Segment& segment : composer_->segments()) {
    std::string part;
    if (key == Key::kF9 || key == Key::kF10) {
      for (size_t i = segment.start; i < segment.start + segment.length; i++) part += composer_->typedLetters(i);
    } else if (segment.reading[0] != '_') {  // the kana, not punctuation or letters
      std::copy_if(segment.reading.begin(), segment.reading.end(), std::back_inserter(part), [](char c) { return c != '-'; });
    }
    if (part.empty()) part = segment.text;
    for (size_t at = 0; at < part.size();) {
      char32_t c = NextCodePoint(part, at);
      bool hiragana = c >= U'ぁ' && c <= U'ゖ', katakana = c >= U'ァ' && c <= U'ヶ';
      if (key == Key::kF6 && katakana) c -= 0x60;
      if ((key == Key::kF7 || key == Key::kF8) && hiragana) c += 0x60;
      if (key == Key::kF8) {
        if (size_t i = kVoiced.find(c); i != std::u32string_view::npos) {
          c = kVoicedBase[i];
          text += kHalfKana[kFullKana.find(c)];
          c = U'ﾞ';
        } else if (size_t j = kSemiVoiced.find(c); j != std::u32string_view::npos) {
          text += kHalfKana[kFullKana.find(kSemiVoicedBase[j])];
          c = U'ﾟ';
        } else if (size_t k = kFullKana.find(c); k != std::u32string_view::npos) {
          c = kHalfKana[k];
        }
      }
      if (key == Key::kF9 && c > U' ' && c < 0x7f) c += 0xfee0;
      text += c;
    }
  }
  std::string utf8;
  for (char32_t c : text) {
    if (c < 0x80) {
      utf8 += static_cast<char>(c);
    } else if (c < 0x800) {
      utf8 += {static_cast<char>(0xc0 | c >> 6), static_cast<char>(0x80 | (c & 0x3f))};
    } else if (c < 0x10000) {
      utf8 += {static_cast<char>(0xe0 | c >> 12), static_cast<char>(0x80 | (c >> 6 & 0x3f)), static_cast<char>(0x80 | (c & 0x3f))};
    } else {
      utf8 += {static_cast<char>(0xf0 | c >> 18), static_cast<char>(0x80 | (c >> 12 & 0x3f)), static_cast<char>(0x80 | (c >> 6 & 0x3f)),
               static_cast<char>(0x80 | (c & 0x3f))};
    }
  }
  return utf8;
}

bool Controller::handleKanaForm(const KeyEvent& event) {
  bool converting = event.key >= Key::kF6 && event.key <= Key::kF10 && (japanese_ == 1 || event.key < Key::kF9);
  if (converting && japanese_ && !composer_->isEmpty()) {
    endRomaji();
    choosing_ = false;
    kanaForm_ = convertKana(event.key);
    hidePanel();
    client_.setComposition(Composition{kanaForm_, Utf16Length(kanaForm_)});
    return true;
  }
  if (kanaForm_.empty()) return false;
  std::string text = std::exchange(kanaForm_, "");
  if (event.key == Key::kReturn) {
    client_.insertText(text);
    rememberCommitted(text);
    composer_->clear();
    return true;
  }
  if (event.key != Key::kEscape) return false;  // the words again, for the key to act on
  refresh();
  return true;
}

void Controller::endRomaji() {
  if (composer_->isEmpty()) romaji_.clear();
  if (romaji_.empty()) return;
  if (std::string kana = kanaOf(Join(romaji_, romaji_.size())); !kana.empty()) putKana(romaji_.size(), kana);
  romaji_.clear();
}

std::optional<std::string> Controller::romajiKana(const std::string& keys) {
  if (keys.size() < 2) return std::nullopt;
  loadKana(1);
  std::vector<std::string> open;
  std::string kana;
  for (char key : keys) {
    bool letter = (key >= 'a' && key <= 'z') || key == '-' || (key == '\'' && open == std::vector<std::string>{"n"});
    if (!letter || !spellKana(open, kana, std::string(1, key))) return std::nullopt;
  }
  if (open.empty()) return kana;
  std::string end = kanaOf(Join(open, open.size()));  // n: ん
  return end.empty() ? std::nullopt : std::optional(kana + end);
}

bool Controller::japaneseWords(const std::string& kana) {
  if (!loadJapanese(/*pairs=*/false)) return false;
  std::vector<std::string> units;
  for (size_t at = 0; at < kana.size();) {
    size_t start = at;
    NextCodePoint(kana, at);
    units.push_back(kana.substr(start, at - start));
  }
  // Every kana is a word by itself in the lexicon, so a lone one counts only as a particle after a longer word.
  static const std::unordered_set<std::string> kParticles = {"は", "が", "を", "に", "で", "と", "も", "の", "へ", "や", "か", "ね", "よ"};
  size_t n = units.size();
  std::vector<char> reached(n + 1), afterWord(n + 1);
  reached[0] = 1;
  for (size_t i = 0; i < n; i++) {
    if (!reached[i]) continue;
    if (afterWord[i] && kParticles.contains(units[i])) reached[i + 1] = 1;
    std::string reading = units[i];
    for (size_t j = i + 1; j < n && j - i < 8; j++) {  // ReadingGrid's longest span
      reading += '-' + units[j];
      if (env_.japanese->hasUnigrams(reading)) reached[j + 1] = afterWord[j + 1] = 1;
    }
  }
  return n >= 2 && reached[n];
}

std::string Controller::japaneseText(const std::string& kana) {
  // shortcut: before 日 is first switched to, without its word pairs (42 MB, read then), so the preview may rank
  // words otherwise than the composition Tab makes; read them here if that shows.
  Composer composer(env_.japanese, env_.japaneseBigram);
  InsertKana(composer, kana);
  return composer.text();
}

Composer& Controller::mandarin() {
  if (!mandarin_) mandarin_ = makeMandarin();
  return *mandarin_;
}

bool Controller::offersJapanese() const {
  return env_.settings->get(Setting::kJapanese) == 1 && env_.settings->flag(Setting::kEnglishMode) &&
         RomanizationOf(keyboardLayout_) == Romanization::kNone;
}

void Controller::commit() {
  endRomaji();
  if (!choosing_) composer_->refine();
  bool listOpen = choosing_ && !symbolReading_.empty();
  dropSymbolList();  // leaving the app with a list open sends nothing of it
  if (!composer_->isEmpty()) {
    // A pending reading alone commits nothing but still ends the composition.
    std::string text = kanaForm_.empty() ? composer_->text() : std::exchange(kanaForm_, "");
    client_.insertText(text);
    rememberCommitted(text);
    learn(text);
    composer_->clear();
  } else if (listOpen) {
    client_.setComposition(Composition{});  // the list was all there was: nothing replaces it
  }
  choosing_ = false;
  hidePanel();
  flushDictation();
}

void Controller::commitWithAssociated(const std::string& text) {
  std::vector<std::string> phrases;
  const std::vector<Segment>& segments = composer_->segments();
  // The last word, unless the text ends otherwise (in a syllable sent as its Zhuyin), or it is punctuation.
  if (env_.settings->flag(Setting::kAssociatedPhrases) && !japanese_ && !segments.empty() && !segments.back().text.empty() &&
      segments.back().reading[0] != '_' && text.ends_with(segments.back().text)) {
    const Segment& last = segments.back();
    // A syllable typed without a tone, or spelled as several, has no reading to look up, so then the
    // phrases are those that start with the word's first character, in any reading.
    size_t first = 0;
    NextCodePoint(last.text, first);
    std::vector<McBopomofo::AssociatedPhrasesV2::Phrase> found =
        last.reading.find(Composer::kAnyTone) == std::string::npos && last.reading.find(Reading::kOr) == std::string::npos
            ? env_.lm->findAssociatedPhrasesV2(last.text, McBopomofo::AssociatedPhrasesV2::SplitReadings(last.reading))
            : env_.lm->findAssociatedPhrasesV2(last.text.substr(0, first), {});
    std::unordered_set<std::string> seen;
    for (const auto& phrase : found) {
      if (phrase.value.size() > last.text.size() && phrase.value.starts_with(last.text)) {
        std::string suffix = phrase.value.substr(last.text.size());
        if (seen.insert(suffix).second) phrases.push_back(std::move(suffix));
      }
    }
    // The table ranks the whole phrases by how common each is; the character model, with what
    // the user typed, ranks what follows by how likely it is to follow this text. Dividing by
    // len^0.35 keeps longer phrases from losing automatically to single-character suffixes.
    if (env_.chars) {
      std::vector<uint32_t> before = CharModel::CodePoints(text);
      std::vector<std::pair<double, std::string>> scored;
      for (std::string& phrase : phrases) {
        uint32_t first = before.size() > 1 ? before[before.size() - 2] : CharModel::kBoundary;
        uint32_t second = before.empty() ? CharModel::kBoundary : before.back();
        std::vector<uint32_t> codePoints = CharModel::CodePoints(phrase);
        double log10P = 0;
        for (uint32_t next : codePoints) {
          double p = env_.chars->probability(first, second, next);
          if (env_.personal) p = env_.personal->blend(p, first, second, next);
          log10P += std::log10(p);
          first = second;
          second = next;
        }
        double score = codePoints.empty() ? log10P : log10P / std::pow(static_cast<double>(codePoints.size()), 0.35);
        scored.emplace_back(score, std::move(phrase));
      }
      std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
      for (size_t i = 0; i < scored.size(); i++) phrases[i] = std::move(scored[i].second);
    }
    phrases.resize(firstRowSize(phrases));
  }
  client_.insertText(text);
  rememberCommitted(text);
  learn(text);
  composer_->clear();
  commit();
  if (phrases.empty()) return;
  PanelContent content;
  content.columns = columns();
  content.rows = {phrases};
  content.selectedRow = -1;  // no digit labels: the digits alone still type Zhuyin
  content.selection = -1;
  showPanel(content);
  associated_ = std::move(phrases);
}

bool Controller::handleAssociated(const KeyEvent& event) {
  // Shift with a digit picks, as in McBopomofo: the digits alone are Zhuyin (大千's 1 is ㄅ). The digit
  // is the key's, whatever the layout types with Shift there (German's Shift+2 is ").
  char c = SingleCharacter(event);
  size_t index = std::string::npos;
  if (event.numpad && c >= '1' && c <= '9' && env_.settings->flag(Setting::kKeypadPicks)) {
    index = c - '1';
  } else if (event.shift && !event.control && !event.alt && !event.win && event.digitKey) {
    index = event.digitKey - '1';
  }
  if (index < associated_.size()) {
    pickAssociated(static_cast<int>(index));
    return true;
  }
  hidePanel();
  return event.key == Key::kEscape;
}

void Controller::pickAssociated(int index) {
  std::string phrase = associated_[index];
  hidePanel();
  client_.insertText(phrase);
  rememberCommitted(phrase);
  learn(phrase);
}

void Controller::spell(Composition& composition) const {
  Romanization romanization = RomanizationOf(keyboardLayout_);
  size_t count = composer_->readingCount(), cursor = composer_->cursor();
  std::u16string text;
  std::vector<uint32_t> starts(count), ends(count);  // each syllable's place in the text
  std::vector<bool> spelled(count);
  std::string open = composer_->shownReading();
  for (const Segment& segment : composer_->segments()) {
    std::vector<std::string> letters;
    if (!segment.chosen && segment.reading[0] != '_') {
      // As typed (r, not the ri it went in as), or as spelled when not typed so.
      std::istringstream syllables(segment.reading);
      size_t at = segment.start;
      for (std::string syllable; std::getline(syllables, syllable, '-'); at++) {
        std::string typed = composer_->typedLetters(at);
        letters.push_back(typed.empty() ? Reading::Spell(romanization, syllable) : typed);
      }
    }
    if (letters.size() == segment.length && !open.empty() && cursor > segment.start && cursor <= segment.start + segment.length) {
      letters[cursor - 1 - segment.start] = open;  // as typed, the syllable still being spelled
    }
    bool asLetters = letters.size() == segment.length &&
                     std::none_of(letters.begin(), letters.end(), [](const std::string& l) { return l.empty(); });
    if (asLetters) {
      for (size_t i = 0; i < segment.length; i++) {
        size_t at = segment.start + i;
        if (at > 0 && spelled[at - 1]) text += u' ';
        starts[at] = static_cast<uint32_t>(text.size());
        text += ToUtf16(letters[i]);
        ends[at] = static_cast<uint32_t>(text.size());
        spelled[at] = true;
      }
    } else {
      // Inside a word: one character per syllable, except for odd words, which go as one.
      uint32_t start = static_cast<uint32_t>(text.size());
      std::u16string word = ToUtf16(segment.text);
      bool perSyllable = word.size() == segment.length;
      text += word;
      for (size_t i = 0; i < segment.length; i++) {
        starts[segment.start + i] = perSyllable ? start + static_cast<uint32_t>(i) : start;
        ends[segment.start + i] = perSyllable ? start + static_cast<uint32_t>(i) + 1 : static_cast<uint32_t>(text.size());
      }
    }
  }
  uint32_t caret = cursor > 0 ? ends[cursor - 1] : 0;
  if (std::u16string pending = ToUtf16(composer_->pendingReading()); !pending.empty()) {
    // Spaced from the letters either side, as a syllable of its own.
    bool before = cursor > 0 && spelled[cursor - 1], after = !before && cursor < count && spelled[cursor];
    std::u16string inserted = (before ? u" " : u"") + pending + (after ? u" " : u"");
    text.insert(caret, inserted);
    caret += static_cast<uint32_t>(inserted.size()) - (after ? 1 : 0);
  }
  composition.text = ToUtf8(text);
  composition.caret = caret;
  if (composition.activeLength == 0) return;
  // The syllables being chosen from, or those selected.
  size_t from = activeStart_, to = SIZE_MAX;
  if (choosing_) {
    for (const Segment& segment : composer_->segments()) {
      if (activeStart_ >= segment.start && activeStart_ < segment.start + segment.length) to = segment.start + segment.length;
    }
    to = std::min(to, activeEnd_);
  } else if (selectAnchor_) {
    from = std::min(*selectAnchor_, cursor);
    to = std::max(*selectAnchor_, cursor);
  }
  if (from < to && to <= count) {
    composition.activeStart = starts[from];
    composition.activeLength = ends[to - 1] - starts[from];
  }
}

void Controller::refresh() {
  rowSegment_.reset();
  if (composer_->isEmpty()) {
    choosing_ = false;
    client_.setComposition(Composition{});
    hidePanel();
    return;
  }

  PanelContent content;
  content.columns = columns();
  std::u16string marked;
  bool hasActive = false;
  uint32_t activeStart = 0, activeLength = 0;
  size_t cursor = composer_->cursor();
  uint32_t caret = 0;
  // The syllable still open without a tone shows as its Zhuyin, so what is being typed
  // stays visible (and Enter sends it so); its word shows once the syllable closes, and
  // in the candidates. Not while choosing, where the text is what is chosen, unless the
  // candidates are always open.
  std::u16string open = choosing_ && !env_.candidatesAlwaysOpen ? u"" : ToUtf16(composer_->shownReading());
  uint32_t openGrowth = 0;
  // That word is a guess, so the proof row shows it marked in the sentence. With no syllable
  // open, the word just typed takes its place, so the panel stays up from one syllable to the
  // next instead of fading out at each tone.
  std::optional<size_t> typing = choosing_ ? std::nullopt : openSegment();
  if (!typing && !choosing_ && typed_) typing = segmentBeforeCursor();
  for (const Segment& segment : composer_->segments()) {
    std::u16string text = ToUtf16(segment.text);
    uint32_t length = static_cast<uint32_t>(text.size());
    size_t at = cursor - 1 - segment.start;  // the open syllable's place in this segment
    bool spliced = !open.empty() && cursor > segment.start && at < segment.length && length == segment.length;
    if (cursor >= segment.start + segment.length) {
      caret += length;
    } else if (cursor > segment.start) {
      // Inside a phrase: one character per syllable, except for odd phrases.
      caret += length == segment.length ? static_cast<uint32_t>(cursor - segment.start) : length;
    }
    if (choosing_ && activeStart_ >= segment.start && activeStart_ < segment.start + segment.length) {
      content.activeSegment = static_cast<int>(content.segments.size());
      hasActive = true;
      activeStart = static_cast<uint32_t>(marked.size());
      activeLength = length;
      // Only the part before the cursor, when that is what is chosen (one character per syllable).
      if (activeEnd_ < segment.start + segment.length && length == segment.length) {
        activeLength = static_cast<uint32_t>(activeEnd_ - segment.start);
      }
    }
    if (typing && segment.start == *typing) content.activeSegment = static_cast<int>(content.segments.size());
    content.segments.push_back(segment.text);
    content.doubtful.push_back(segment.doubtful);
    if (spliced) {
      text.replace(at, 1, open);
      openGrowth = static_cast<uint32_t>(open.size()) - 1;
      caret += openGrowth;  // the open syllable is always before the cursor
      if (hasActive && activeStart == marked.size()) activeLength += openGrowth;  // chosen, it is chosen as its Zhuyin
    }
    marked += text;
  }
  std::u16string reading = ToUtf16(composer_->pendingReading());
  marked.insert(caret, reading);
  caret += static_cast<uint32_t>(reading.size());
  if (hasActive && activeStart >= caret - reading.size()) activeStart += static_cast<uint32_t>(reading.size());
  std::string markedText = ToUtf8(marked);
  shown_ = markedText;
  if (selectAnchor_ && !choosing_) {  // the selected syllables, as a chosen word is marked
    size_t from = std::min(*selectAnchor_, composer_->cursor()), to = std::max(*selectAnchor_, composer_->cursor());
    uint32_t start = 0, end = 0;
    bool whole = true;  // every character one to a syllable, so a syllable is a character
    for (const Segment& segment : composer_->segments()) {
      uint32_t units = Utf16Length(segment.text);
      if (units != segment.length) whole = false;
      for (size_t i = 0; i < segment.length && units == segment.length; i++) {
        if (segment.start + i < from) start++;
        if (segment.start + i < to) end++;
      }
    }
    if (whole && from < to) {
      hasActive = true;
      activeStart = start;
      activeLength = end - start;
    }
  }
  Composition composition{markedText, caret, activeStart, hasActive ? activeLength : 0, replacing_};
  if (romanized()) spell(composition);
  if (env_.settings->flag(Setting::kInputWindow)) {
    // As Rime's windows without inline preedit: a full-width space holds the place, so the app
    // has a caret to put the panel at, and the text shows only in the proof row.
    client_.setComposition(Composition{"\u3000", 0, 0, 0, composition.replaceBefore});
  } else {
    client_.setComposition(composition);
  }
  replacing_ = 0;

  // The words there in a row without digits (selectedRow -1): those keys still type
  // Zhuyin. selection marks the guess, which the renderers draw brighter than the rest.
  std::vector<std::string> guesses;
  int guessAt = -1;
  std::string guessPage;
  if (typing) {
    std::optional<Segment> segment = composer_->segmentFrom(*typing);
    if (segment && segment->reading[0] != '_') {  // punctuation keeps the proof row alone
      bool keepPinned = !env_.candidatesAlwaysOpen && pinnedRow_ && pinnedRow_->start == segment->start &&
                        pinnedRow_->length == segment->length && pinnedRow_->columns == columns() &&
                        pinnedRow_->reading == segment->reading &&
                        std::find(pinnedRow_->words.begin(), pinnedRow_->words.end(), segment->text) != pinnedRow_->words.end();
      if (keepPinned) {
        guesses = pinnedRow_->words;
        guessPage = pinnedRow_->page;
      } else {
        pinnedRow_.reset();
        // The grid's first row, as choosing shows it, so a digit means the same word in both.
        int readingIndex;
        std::vector<std::string> all = choicesFor(*segment, &readingIndex);
        guesses.assign(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(firstRowSize(all)));
        std::vector<int> rowStarts, columns;
        pack(all, &rowStarts, &columns);
        // Folded as when choosing: with more rows, the page label, drawn with a down chevron.
        if (rowStarts.size() > 1) guessPage = "1/" + std::to_string(rowStarts.size());
      }
      auto at = std::find(guesses.begin(), guesses.end(), segment->text);
      if (at != guesses.end()) guessAt = static_cast<int>(at - guesses.begin());
      if (!env_.candidatesAlwaysOpen && !keepPinned && !guesses.empty()) {
        pinnedRow_ = PinnedRow{segment->start, segment->length, columns(), segment->reading, guesses, guessPage};
      }
    } else {
      pinnedRow_.reset();
    }
  } else if (!choosing_) {
    pinnedRow_.reset();
  }
  rowSegment_ = guesses.empty() ? std::nullopt : typing;
  auto showRow = [&](PanelContent& panel) {
    if (guesses.empty()) return;
    panel.rows = {guesses};
    panel.columns = columns();
    panel.selectedRow = -1;
    panel.selection = guessAt;
    panel.pageLabel = guessPage;
  };

  std::optional<PanelContent> hint;  // what Tab would turn the keys into; ja is English and ㄨㄇ alike
  if (std::optional<std::pair<InputMode, std::string>> offer = compositionOffer()) {
    hint.emplace();
    hint->segments = {offer->second};
    hint->doubtful = {false};
    hint->caret = Utf16Length(offer->second);
    hint->showsProof = true;
    hint->keyHint = env_.tabKeycap;
    hint->replacedText = composition.text;
  }
  // Beside the panel, which goes on as without it; otherwise in the panel's proof row.
  bool hintApart = hint && typing && env_.hintWindow;
  if (!hintApart) client_.hideHint();
  if (hint && !hintApart) {
    showRow(*hint);
    showPanel(*hint);
    return;
  }
  // While typing, the row of guesses stands alone, as the grid does once chosen from; the
  // proof row joins it as the setting says (by default when something is doubtful).
  bool showsProof = proofVisible();
  if (!choosing_ && !showsProof && guesses.empty() && notice_.empty()) {
    hidePanel();
    return;
  }
  content.pendingReading = ToUtf8(reading);
  content.caret = caret - static_cast<uint32_t>(reading.size()) - openGrowth;
  content.showsProof = showsProof;
  // 獨立輸入視窗 hides the composition, so its letters go over the proof row, as Rime's preedit line does.
  if (showsProof && romanized() && env_.settings->flag(Setting::kInputWindow)) {
    std::u16string letters = ToUtf16(composition.text);
    if (composition.caret < letters.size()) letters.insert(composition.caret, u"‸");
    content.spelling = ToUtf8(letters);
  }
  if (showsProof && !choosing_) content.keyHint = hintApart ? env_.shiftTabKeycap : env_.tabKeycap;  // Tab sends it
  if (choosing_) {
    int row = rowOf(selection_), rows = static_cast<int>(rowStarts_.size());
    // Collapsed: the selection's row. Expanded: up to kExpandedRows rows, scrolled to the selection.
    int first = row, shown = 1;
    if (env_.settings->flag(Setting::kVertical)) expanded_ = false;  // a column has no grid to unfold
    if (expanded_) {
      firstRow_ = std::max(std::min(firstRow_, row), row - kExpandedRows + 1);
      first = firstRow_;
      shown = std::min(kExpandedRows, rows - first);
    }
    for (int r = first; r < first + shown; r++) {
      std::vector<std::string> cells;
      for (int i = rowStarts_[r]; i < rowEnd(r); i++) cells.push_back(candidates_[i]);
      content.rows.push_back(std::move(cells));
    }
    content.selectedRow = row - first;
    content.selection = selection_ - rowStarts_[row];
    if (rows > 1) content.pageLabel = std::to_string(row + 1) + "/" + std::to_string(rows);
    content.expanded = expanded_;
    if (excludeConfirm_ || !notice_.empty()) {  // in the proof row, as the Tab hint is
      std::string text = excludeConfirm_ ? "按 " + env_.deleteKeycap + " 排除「" + candidates_[selection_] + "」，之後不再出現" : notice_;
      content.segments = {text};
      content.doubtful = {false};
      content.activeSegment = -1;
      content.caret = Utf16Length(text);
      content.showsProof = true;
      content.excluding = excludeConfirm_;
    } else if (!symbolReading_.empty()) {  // what the list is, in the proof row, not the word the composition holds meanwhile
      std::string title = symbolReading_ == "_emoji_groups" ? "Emoji"
                          : symbolReading_.rfind("_emoji_list_", 0) == 0
                              ? env_.lm->emojiGroupName(std::atoi(symbolReading_.c_str() + std::strlen("_emoji_list_")))
                              : "符號";
      content.segments = {title};
      content.doubtful = {false};
      content.activeSegment = -1;
      content.caret = Utf16Length(title);
      content.showsProof = true;
    }
  } else {
    showRow(content);
    if (!notice_.empty()) {  // what was just done with the composition, in the proof row
      content.segments = {notice_};
      content.doubtful = {false};
      content.activeSegment = -1;
      content.caret = Utf16Length(notice_);
      content.showsProof = true;
    }
  }
  showPanel(content);
  if (hintApart) client_.showHint(*hint);  // placed by the panel just shown
}

}  // namespace ProjectKey
