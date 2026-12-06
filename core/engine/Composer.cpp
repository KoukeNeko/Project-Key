#include "Composer.h"

#include <algorithm>
#include <chrono>
#include <unordered_map>
#include <unordered_set>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>

#include "InputMacro.h"
#include "Utf8.h"

namespace ProjectKey {

using Formosa::Gramambular2::LanguageModel;
using Formosa::Gramambular2::ReadingGrid;
using Formosa::Mandarin::BopomofoKeyboardLayout;
using Formosa::Mandarin::BopomofoSyllable;

namespace {
// Scores are log10 probabilities. When the walked phrase leads the next phrase
// with the same reading by less than this, the engine is guessing and the
// proof line marks the segment.
constexpr double kDoubtfulScoreGap = 0.5;
// Lower-ranked words a node can contribute when context picks the path.
constexpr size_t kWordsPerNode = 10;
// Unigram fallback for the composition's end: about 19% of the words in the
// bigram training text end a run of Han characters.
constexpr double kEndScore = -0.72;
// Words outside the context model, and the missing word before the first.
constexpr uint32_t kNoWord = UINT32_MAX;
// The longest word before the composition that the context model is asked about, how many
// Han characters before it the sentence model sees, and how far back recurrence scans.
constexpr size_t kWordBeforeLength = 4;
constexpr size_t kSentenceBeforeLength = 16;
constexpr size_t kRecurrenceBeforeLength = 64;
constexpr double kReadingFloorScore = -6.5;       // McBopomofo's rare-reading floor is -6.8
constexpr double kReadingDeadzone = -1.5;         // protect co-primary Taiwan readings (e.g. 和 ㄏㄜˊ/ㄏㄢˋ)
constexpr double kReadingMassWeight = 0.5;
constexpr size_t kMaxSandhiCandidates = 3;

uint64_t HanPairKey(uint32_t first, uint32_t second) {
  return (static_cast<uint64_t>(first) << 32) | static_cast<uint64_t>(second);
}

bool IsSandhiExemptReading(std::string_view reading, std::string_view word) {
  return (word == "一" && (reading == "ㄧˊ" || reading == "ㄧˋ")) || (word == "不" && reading == "ㄅㄨˊ");
}

std::string_view StripToneMarker(std::string_view syllable) {
  for (std::string_view tone : {"ˊ", "ˇ", "ˋ", "˙"}) {
    if (syllable.ends_with(tone)) return syllable.substr(0, syllable.size() - tone.size());
  }
  return syllable;
}

std::unordered_set<uint64_t> ExtractRecurrenceBigrams(const std::string& text) {
  std::unordered_set<uint64_t> pairs;
  size_t at = text.size();
  size_t hanSeen = 0;
  uint32_t rightHan = 0;
  while (at > 0 && hanSeen < kRecurrenceBeforeLength) {
    size_t start = at - 1;
    while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) start--;
    size_t probe = start;
    uint32_t cp = NextCodePoint(text, probe);
    if (probe != at || !CharModel::IsHan(cp)) {
      rightHan = 0;  // punctuation or non-Han breaks adjacency
    } else {
      if (rightHan != 0) pairs.insert(HanPairKey(cp, rightHan));
      rightHan = cp;
      hanSeen++;
    }
    at = start;
  }
  return pairs;
}
// During sentence-model reranking, discount word-bigram lift on a 1+1 single-character split
// that a 2-character dictionary word spans, plus a small split penalty: Wikipedia 1+1 bigrams
// (對 其, 之 稱, 意 為) otherwise double-count context on top of the sentence model and split
// real words (對齊, 支撐, 意味). Applied only at rerank so true 1+1 paths still reach top-K.
constexpr double kCoveredSingleBigramDiscount = 0.75;
constexpr double kCoveredSingleSplitPenalty = 0.3;
// Character model log10 probabilities kept between walks.
constexpr size_t kCharCacheSize = 1 << 16;
// P(c | a b) for every character when there is no character model, before what the user typed.
constexpr double kNoCharModel = 1e-4;

double Now() {
  return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// The user model's key: the word before (empty at the start) and the reading.
std::string UserKey(const std::string& previousReading, const std::string& previousValue, const std::string& reading) {
  return (previousReading.empty() ? "" : "(" + previousReading + "," + previousValue + ")") + "|" + reading;
}
constexpr char kSeparator = '-';  // ReadingGrid's default

// Sounds some speakers do not tell apart: 翹舌 (ㄓㄗ, ㄔㄘ, ㄕㄙ) and 前後鼻音 (ㄣㄥ, ㄢㄤ).
// A word that needs one swapped is offered, below the words of the sound as typed.
constexpr double kFuzzyPenalty = 1.5;  // log10: the sound as typed is about 30 times likelier
constexpr size_t kMaxFuzzyReadings = 16;
constexpr std::pair<std::string_view, std::string_view> kFuzzyInitials[] = {{"ㄓ", "ㄗ"}, {"ㄔ", "ㄘ"}, {"ㄕ", "ㄙ"}};
constexpr std::pair<std::string_view, std::string_view> kFuzzyFinals[] = {{"ㄣ", "ㄥ"}, {"ㄢ", "ㄤ"}};

// A syllable, with each swap made or not, tone (or kAnyTone) kept.
std::vector<std::string> FuzzySyllables(const std::string& syllable) {
  size_t cut = syllable.size();
  for (const std::string_view tone : {"ˊ", "ˇ", "ˋ", "˙", "*"}) {
    if (syllable.ends_with(tone)) cut -= tone.size();
  }
  std::string tail = syllable.substr(cut);
  std::vector<std::string> alternatives{syllable.substr(0, cut)};
  for (const auto& [a, b] : kFuzzyInitials) {
    for (size_t i = 0, n = alternatives.size(); i < n; i++) {
      std::string_view from = alternatives[i].starts_with(a) ? a : alternatives[i].starts_with(b) ? b : "";
      if (!from.empty()) alternatives.push_back(std::string(from == a ? b : a) + alternatives[i].substr(from.size()));
    }
  }
  for (const auto& [a, b] : kFuzzyFinals) {
    for (size_t i = 0, n = alternatives.size(); i < n; i++) {
      std::string_view from = alternatives[i].ends_with(a) ? a : alternatives[i].ends_with(b) ? b : "";
      if (!from.empty()) alternatives.push_back(alternatives[i].substr(0, alternatives[i].size() - from.size()) + std::string(from == a ? b : a));
    }
  }
  for (std::string& alternative : alternatives) alternative += tail;
  return alternatives;
}

// The grid reading with some of its syllables swapped for their near sounds, not itself. None
// when there are more than kMaxFuzzyReadings of them: a long run of such syllables is no word.
std::vector<std::string> FuzzyReadings(const std::string& reading) {
  std::vector<std::vector<std::string>> syllables;
  size_t count = 1;
  for (size_t start = 0;;) {
    size_t end = reading.find(kSeparator, start);
    syllables.push_back(FuzzySyllables(reading.substr(start, end - start)));
    count *= syllables.back().size();
    if (end == std::string::npos) break;
    start = end + 1;
  }
  if (count == 1 || count > kMaxFuzzyReadings) return {};
  std::vector<std::string> readings{""};
  for (size_t i = 0; i < syllables.size(); i++) {
    std::vector<std::string> next;
    for (const std::string& prefix : readings) {
      for (const std::string& syllable : syllables[i]) next.push_back(i ? prefix + kSeparator + syllable : syllable);
    }
    readings = std::move(next);
  }
  readings.erase(readings.begin());  // the first is the reading as typed
  return readings;
}

// The readings a grid reading with Reading::kOr in it stands for, each syllable's alternatives with
// its tone (ㄐㄧㄥ/ㄑㄧㄥ* for ㄐㄧㄥ* and ㄑㄧㄥ*); only the first kMaxAlternatives of them.
constexpr size_t kMaxAlternatives = 64;
std::vector<std::string> Alternatives(const std::string& reading) {
  std::vector<std::string> readings{""};
  for (size_t start = 0;;) {
    size_t end = reading.find(kSeparator, start);
    std::string syllable = reading.substr(start, end - start);
    // The tone (or kAnyTone) follows the last alternative and is all of theirs.
    size_t tail = syllable.size();
    if (tail > 0 && syllable[tail - 1] == Composer::kAnyTone) {
      tail--;
    } else if (tail >= 2 && static_cast<unsigned char>(syllable[tail - 2]) == 0xcb) {
      tail -= 2;  // ˊ ˇ ˋ ˙ (U+02C7 to U+02D9) are two bytes, 0xcb first
    }
    std::string tone = syllable.substr(tail);
    std::vector<std::string> next;
    for (size_t from = 0; from <= tail;) {
      size_t to = std::min(syllable.find(Reading::kOr, from), tail);
      for (const std::string& prefix : readings) {
        if (next.size() < kMaxAlternatives) next.push_back(prefix + (start ? std::string(1, kSeparator) : "") + syllable.substr(from, to - from) + tone);
      }
      from = to + 1;
    }
    readings = std::move(next);
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return readings;
}

// The dictionary, reading a syllable that ends in Composer::kAnyTone as any of its tones,
// and, when abbreviated, a lone symbol that ends in it as any syllable it begins. A romanization
// spells a lone vowel or medial as a whole syllable (wu, e), which stands for no other.
class TonelessModel : public LanguageModel {
 public:
  TonelessModel(std::shared_ptr<Lexicon> lm, bool abbreviated, bool fuzzy, bool romanized)
      : lm_(std::move(lm)), abbreviated_(abbreviated), fuzzy_(fuzzy), romanized_(romanized) {}

  std::vector<Unigram> getUnigrams(const std::string& reading) override {
    if (reading.find(Reading::kOr) != std::string::npos) return either(reading);
    if (!fuzzy_ || reading.empty() || reading[0] == '_') return lookup(reading);
    auto cached = fuzzyCache_.find(reading);
    if (cached != fuzzyCache_.end()) return cached->second;
    std::vector<Unigram> unigrams = lookup(reading);
    std::unordered_set<std::string> values;
    for (const Unigram& unigram : unigrams) values.insert(unigram.value());
    for (const std::string& variant : FuzzyReadings(reading)) {
      for (const Unigram& unigram : lookup(variant)) {
        if (values.insert(unigram.value()).second) unigrams.emplace_back(unigram.value(), unigram.score() - kFuzzyPenalty, unigram.rawValue());
      }
    }
    std::stable_sort(unigrams.begin(), unigrams.end(), [](const Unigram& a, const Unigram& b) { return a.score() > b.score(); });
    if (fuzzyCache_.size() >= kCacheSize) fuzzyCache_.clear();
    if (std::any_of(unigrams.begin(), unigrams.end(), IsMacro)) macroReadings_.push_back(reading);
    return fuzzyCache_.emplace(reading, std::move(unigrams)).first->second;
  }

  void setUserChoices(std::shared_ptr<UserChoices> choices) {
    userChoices_ = std::move(choices);
    fuzzyCache_.clear();
  }

  std::vector<Unigram> lookup(const std::string& reading) {
    // Punctuation readings such as _punctuation_* are not syllables.
    if (reading.find(Composer::kAnyTone) == std::string::npos || reading[0] == '_') {
      std::vector<Unigram> unigrams = lm_->getUnigrams(reading);
      if (userChoices_ && !reading.empty() && reading[0] != '_') {
        constexpr double kLearnedNewWordScore = -1.0;
        std::vector<std::string> learnedWords = userChoices_->newWordsFor(reading);
        for (auto it = learnedWords.rbegin(); it != learnedWords.rend(); ++it) {
          bool exists = std::any_of(unigrams.begin(), unigrams.end(), [&](const Unigram& u) { return u.value() == *it; });
          if (!exists) unigrams.emplace(unigrams.begin(), *it, kLearnedNewWordScore);
        }
      }
      return unigrams;
    }
    auto cached = cache_.find(reading);
    if (cached != cache_.end()) return cached->second;
    std::vector<Unigram> unigrams;
    std::unordered_set<std::string> values;
    for (const auto& [key, unigram] : matches(reading)) {
      if (values.insert(unigram.value()).second) unigrams.push_back(unigram);  // the best, as matches() comes best first
    }
    if (cache_.size() >= kCacheSize) cache_.clear();
    return cache_.emplace(reading, std::move(unigrams)).first->second;
  }

  // The words of every reading a reading with Reading::kOr in it stands for, best first.
  std::vector<Unigram> either(const std::string& reading) {
    auto cached = cache_.find(reading);
    if (cached != cache_.end()) return cached->second;
    std::vector<Unigram> unigrams;
    for (const std::string& alternative : Alternatives(reading)) {
      for (Unigram& unigram : getUnigrams(alternative)) unigrams.push_back(std::move(unigram));
    }
    std::stable_sort(unigrams.begin(), unigrams.end(), [](const Unigram& a, const Unigram& b) { return a.score() > b.score(); });
    std::unordered_set<std::string> values;
    std::erase_if(unigrams, [&](const Unigram& unigram) { return !values.insert(unigram.value()).second; });
    if (cache_.size() >= kCacheSize) cache_.clear();
    return cache_.emplace(reading, std::move(unigrams)).first->second;
  }

  // Every dictionary word that a reading with kAnyTone in it matches, with the word's own
  // reading, best first.
  const std::vector<std::pair<std::string, Unigram>>& matches(const std::string& reading) {
    auto cached = matchCache_.find(reading);
    if (cached != matchCache_.end()) return cached->second;
    if (reading.find(Reading::kOr) != std::string::npos) {
      std::vector<std::pair<std::string, Unigram>> found;
      for (const std::string& alternative : Alternatives(reading)) {
        const auto& own = matches(alternative);
        found.insert(found.end(), own.begin(), own.end());
      }
      std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.second.score() > b.second.score(); });
      if (matchCache_.size() >= kCacheSize) matchCache_.clear();
      return matchCache_.emplace(reading, std::move(found)).first->second;
    }
    std::vector<Typed> typed;
    for (size_t start = 0;;) {
      size_t end = reading.find(kSeparator, start);
      typed.push_back(Typed::Of(reading.substr(start, end - start), abbreviated_, romanized_));
      if (end == std::string::npos) break;
      start = end + 1;
    }
    std::vector<std::pair<std::string, Unigram>> found;
    std::string_view previous;
    // Every match starts with what was typed before the first kAnyTone; a reading's rows are adjacent.
    for (std::string_view row : lm_->rowsStartingWith(reading.substr(0, reading.find(Composer::kAnyTone)))) {
      std::string_view key = row.substr(0, row.find(' '));
      if (key == previous) continue;
      previous = key;
      if (!Matches(typed, key)) continue;
      std::string toned(key);
      for (Unigram& unigram : lm_->getUnigrams(toned)) {
        // The dictionary also lists each lone symbol as itself (ㄉ for ㄉ), which is no syllable;
        // the candidates offer the Zhuyin anyway.
        if (unigram.value() != toned) found.emplace_back(toned, std::move(unigram));
      }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.second.score() > b.second.score(); });
    if (matchCache_.size() >= kCacheSize) matchCache_.clear();
    if (std::any_of(found.begin(), found.end(), [](const auto& match) { return IsMacro(match.second); })) macroReadings_.push_back(reading);
    return matchCache_.emplace(reading, std::move(found)).first->second;
  }

  bool hasUnigrams(const std::string& reading) override {
    if (!fuzzy_ && reading.find(Composer::kAnyTone) == std::string::npos && reading.find(Reading::kOr) == std::string::npos) {
      if (lm_->hasUnigrams(reading)) return true;
      return userChoices_ && !reading.empty() && reading[0] != '_' && !userChoices_->newWordsFor(reading).empty();
    }
    return !getUnigrams(reading).empty();
  }

  // Drops the cached words of the readings with a macro (InputMacro.h) among them, so a new
  // composition gets the date and time anew rather than those of the first lookup.
  void forgetMacros() {
    for (const std::string& reading : macroReadings_) {
      fuzzyCache_.erase(reading);
      cache_.erase(reading);
      matchCache_.erase(reading);
    }
    macroReadings_.clear();
  }

 private:
  static constexpr size_t kCacheSize = 4096;

  static bool IsMacro(const Unigram& unigram) { return unigram.rawValue().starts_with(kMacroPrefix); }

  // A grid reading's syllable: exact, without a tone, or a lone symbol without a tone.
  struct Typed {
    std::string symbols;
    bool anyTone = false, anySyllable = false;

    static Typed Of(const std::string& syllable, bool abbreviated, bool romanized) {
      if (syllable.empty() || syllable.back() != Composer::kAnyTone) return {syllable};
      std::string symbols = syllable.substr(0, syllable.size() - 1);
      BopomofoSyllable parsed = BopomofoSyllable::FromComposedString(symbols);
      int parts = !!parsed.consonantComponent() + !!parsed.middleVowelComponent() + !!parsed.vowelComponent();
      bool initial = parts == 1 && (!romanized || parsed.consonantComponent());
      return {symbols, true, abbreviated && initial};
    }

    bool matches(std::string_view syllable) const {
      if (!anyTone) return syllable == symbols;
      if (syllable.substr(0, symbols.size()) != symbols) return false;
      std::string_view rest = syllable.substr(symbols.size());
      return anySyllable || rest.empty() || rest == "ˊ" || rest == "ˇ" || rest == "ˋ" || rest == "˙";
    }
  };

  // Whether the dictionary reading `key` has the typed syllables, one for one.
  static bool Matches(const std::vector<Typed>& typed, std::string_view key) {
    size_t start = 0;
    for (size_t i = 0; i < typed.size(); i++) {
      size_t end = key.find(kSeparator, start);
      bool last = i + 1 == typed.size();
      if ((end == std::string_view::npos) != last) return false;
      if (!typed[i].matches(key.substr(start, last ? std::string_view::npos : end - start))) return false;
      start = end + 1;
    }
    return true;
  }

  std::shared_ptr<Lexicon> lm_;
  std::shared_ptr<UserChoices> userChoices_;
  bool abbreviated_, fuzzy_, romanized_;
  std::unordered_map<std::string, std::vector<Unigram>> fuzzyCache_;
  std::unordered_map<std::string, std::vector<Unigram>> cache_;
  std::unordered_map<std::string, std::vector<std::pair<std::string, Unigram>>> matchCache_;
  std::vector<std::string> macroReadings_;
};

// A grid reading with each syllable in any tone: ㄨㄟˇ-ㄗㄠˋ as ㄨㄟ*-ㄗㄠ*.
std::string AnyTone(const std::string& reading) {
  std::string result;
  for (size_t start = 0;;) {
    size_t end = reading.find(kSeparator, start);
    std::string syllable = reading.substr(start, end - start);
    if (syllable.empty() || syllable.back() != Composer::kAnyTone) {
      for (const std::string tone : {"ˊ", "ˇ", "ˋ", "˙"}) {
        if (syllable.ends_with(tone)) syllable.erase(syllable.size() - tone.size());
      }
      syllable += Composer::kAnyTone;
    }
    if (start > 0) result += kSeparator;
    result += syllable;
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return result;
}


}  // namespace

Lexicon::Lexicon() {
  setMacroConverter([](const std::string& value) { return ConvertMacro(value); });
}

void Lexicon::loadLanguageModel(const char* path) {
  if (!path) return;
  // McBopomofo's lookups and rowsStartingWith read one mapping of the file, not one each.
  McBopomofo::MemoryMappedFile file;
  bool opened = file.open(path);
  auto database = [&] {
    return opened ? std::make_unique<McBopomofo::ParselessPhraseDB>(file.data(), file.length(), /*validate_pragma=*/true)
                  : nullptr;
  };
  McBopomofoLM::loadLanguageModel(database());  // none closes the one before
  rows_ = database();
  file_ = std::move(file);  // the old mapping goes once nothing reads it
  readingPriorsBuilt_ = false;
  readingPenalties_.clear();
}

void Lexicon::ensureReadingPriors() const {
  if (readingPriorsBuilt_) return;
  readingPriorsBuilt_ = true;
  readingPenalties_.clear();
  if (!file_.data() || file_.length() == 0) return;

  std::unordered_map<uint32_t, std::unordered_map<std::string, double>> singleScores;
  std::unordered_map<uint32_t, std::unordered_map<std::string, double>> multiMass;

  std::string_view content(file_.data(), file_.length());
  size_t pos = 0;
  while (pos < content.size()) {
    size_t eol = content.find('\n', pos);
    std::string_view line = content.substr(pos, eol == std::string_view::npos ? std::string_view::npos : eol - pos);
    pos = eol == std::string_view::npos ? content.size() : eol + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty() || line[0] == '#' || line[0] == '_') continue;
    size_t sp1 = line.find(' ');
    if (sp1 == std::string_view::npos) continue;
    size_t sp2 = line.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos) continue;
    std::string_view reading = line.substr(0, sp1);
    std::string_view word = line.substr(sp1 + 1, sp2 - sp1 - 1);
    std::string_view scoreStr = line.substr(sp2 + 1);
    if (reading.empty() || word.empty() || scoreStr.empty()) continue;
    double score = std::strtod(std::string(scoreStr).c_str(), nullptr);
    if (!std::isfinite(score)) continue;

    if (reading.find(kSeparator) == std::string_view::npos) {
      size_t idx = 0;
      uint32_t cp = NextCodePoint(std::string(word), idx);
      if (idx == word.size() && CharModel::IsHan(cp)) {
        auto& byReading = singleScores[cp];
        std::string rKey(reading);
        auto it = byReading.find(rKey);
        if (it == byReading.end() || score > it->second) byReading[rKey] = score;
      }
    } else {
      std::vector<uint32_t> cps = CharModel::CodePoints(std::string(word));
      std::vector<std::string_view> syls;
      for (size_t s = 0;;) {
        size_t d = reading.find(kSeparator, s);
        syls.push_back(reading.substr(s, d == std::string_view::npos ? std::string_view::npos : d - s));
        if (d == std::string_view::npos) break;
        s = d + 1;
      }
      if (syls.size() == cps.size() && syls.size() >= 2) {
        double mass = std::pow(10.0, score);
        for (size_t i = 0; i < cps.size(); i++) {
          if (CharModel::IsHan(cps[i])) multiMass[cps[i]][std::string(syls[i])] += mass;
        }
      }
    }
  }

  // Raw penalty per (reading, char) plus per-syllable maximum for zero-normalization.
  std::unordered_map<std::string, std::vector<std::pair<std::string, double>>> bySyllable;
  for (const auto& [cp, readings] : singleScores) {
    if (readings.size() <= 1) continue;
    double bestSingle = -std::numeric_limits<double>::infinity();
    for (const auto& [r, s] : readings) bestSingle = std::max(bestSingle, s);

    double bestMass = 0.0;
    std::string bestMassReading;
    auto massIt = multiMass.find(cp);
    if (massIt != multiMass.end()) {
      for (const auto& [r, m] : massIt->second) {
        if (m > bestMass) {
          bestMass = m;
          bestMassReading = r;
        }
      }
    }

    // Encode single Han code point back to UTF-8 for key matching.
    std::string utf8;
    if (cp < 0x10000) {
      utf8 = {static_cast<char>(0xE0 | (cp >> 12)), static_cast<char>(0x80 | ((cp >> 6) & 0x3F)),
              static_cast<char>(0x80 | (cp & 0x3F))};
    } else {
      utf8 = {static_cast<char>(0xF0 | (cp >> 18)), static_cast<char>(0x80 | ((cp >> 12) & 0x3F)),
              static_cast<char>(0x80 | ((cp >> 6) & 0x3F)), static_cast<char>(0x80 | (cp & 0x3F))};
    }

    for (const auto& [r, s] : readings) {
      double penalty = 0.0;
      if (!IsSandhiExemptReading(r, utf8)) {
        double raw = s - bestSingle;
        if (raw <= kReadingDeadzone || s <= kReadingFloorScore) {
          penalty = raw;
          if (bestMass > 0.0 && massIt != multiMass.end()) {
            auto myMassIt = massIt->second.find(r);
            double myMass = myMassIt != massIt->second.end() ? myMassIt->second : 0.0;
            double massRatio = myMass > 0.0 ? std::log10(myMass / bestMass) : -Composer::kReadingCap;
            if (s <= kReadingFloorScore) penalty = std::min(penalty, kReadingMassWeight * massRatio);
          }
        }
      }
      bySyllable[r].emplace_back(utf8, std::min(0.0, penalty));
    }
  }

  // Per-syllable zero normalization: shift all entries of syllable r so the best entry reaches 0.
  for (const auto& [syllable, entries] : bySyllable) {
    double maxPen = -std::numeric_limits<double>::infinity();
    for (const auto& [word, pen] : entries) maxPen = std::max(maxPen, pen);
    double shift = maxPen < 0.0 ? -maxPen : 0.0;
    for (const auto& [word, pen] : entries) {
      double norm = std::min(0.0, pen + shift);
      if (norm < -1e-4) readingPenalties_.emplace(syllable + '\t' + word, norm);
    }
  }
}

double Lexicon::readingPenalty(const std::string& reading, const std::string& value) const {
  if (reading.empty() || value.empty() || reading[0] == '_' || reading.find(kSeparator) != std::string::npos) return 0.0;
  ensureReadingPriors();
  auto it = readingPenalties_.find(reading + '\t' + value);
  return it != readingPenalties_.end() ? it->second : 0.0;
}

namespace {
// Read, not mapped as McBopomofo maps it: on Windows a mapped file cannot be saved over, so the
// user could not edit it while Project Key runs.
// A byte order mark, which some editors start a UTF-8 file with, would join the first word.
std::string ReadUserFile(const std::string& path) {
  std::ifstream file(Path(path), std::ios::binary);
  std::string text(std::istreambuf_iterator<char>(file), {});
  if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
  return text;
}

// The first line of a user file whose reading McBopomofo cannot use, which it would skip without
// a word: a lookalike such as 一 for ㄧ, or more syllables than a word can span. Empty for none.
std::string FirstBadLine(const std::string& text, const std::string& name) {
  std::istringstream lines(text);
  std::string line;
  for (int number = 1; std::getline(lines, line); number++) {
    std::istringstream columns(line);
    std::string word, reading;
    if (!(columns >> word >> reading) || word[0] == '#' || reading[0] == '_') continue;  // _punctuation_# and the like
    std::istringstream syllables(reading);
    size_t count = 0;
    bool valid = true;
    for (std::string syllable; valid && std::getline(syllables, syllable, '-'); count++) {
      valid = !syllable.empty() && Formosa::Mandarin::BopomofoSyllable::FromComposedString(syllable).composedString() == syllable;
    }
    if (count > Formosa::Gramambular2::ReadingGrid::kMaximumSpanLength) {
      return name + "第 " + std::to_string(number) + " 行超過 " +
             std::to_string(Formosa::Gramambular2::ReadingGrid::kMaximumSpanLength) + " 個字，不會出現";
    }
    if (!valid) return name + "第 " + std::to_string(number) + " 行的注音「" + reading + "」無法辨識，不會出現";
  }
  return "";
}
}  // namespace

void Lexicon::loadUserPhrases(const std::string& path, const std::string& excludedPath) {
  userPhrasesText_ = ReadUserFile(path);
  McBopomofoLM::loadUserPhrases(userPhrasesText_.data(), userPhrasesText_.size());  // which keeps pointing into the text
  excludedPhrasesText_ = ReadUserFile(excludedPath);
  McBopomofoLM::loadExcludedPhrases(excludedPhrasesText_.data(), excludedPhrasesText_.size());
  userPhrasesProblem_ = FirstBadLine(userPhrasesText_, "自訂詞");
  if (userPhrasesProblem_.empty()) userPhrasesProblem_ = FirstBadLine(excludedPhrasesText_, "排除詞");
  userReadings_.clear();
  std::istringstream lines(userPhrasesText_);
  std::string line;
  while (std::getline(lines, line)) {
    std::istringstream columns(line);
    std::string word, reading;
    if (!(columns >> word >> reading) || word[0] == '#') continue;
    userReadings_.push_back(reading);
  }
  std::sort(userReadings_.begin(), userReadings_.end());
  userReadings_.erase(std::unique(userReadings_.begin(), userReadings_.end()), userReadings_.end());
}

namespace {
// Below any word of the dictionary, so an emoji is offered but never the default.
constexpr double kEmojiScore = -10;
constexpr char kEmojiGroups[] = "_emoji_groups", kEmojiList[] = "_emoji_list_";
// Text no reading spells, such as German's ü, is its own word.
constexpr char kLiteral[] = "_literal_";

std::vector<std::string> Split(const std::string& text, char separator) {
  std::vector<std::string> parts;
  std::istringstream stream(text);
  std::string part;
  while (std::getline(stream, part, separator)) parts.push_back(part);
  return parts;
}
}  // namespace

void Lexicon::loadEmoji(const std::string& path) {
  emojiGroups_.clear();
  emojiByReading_.clear();
  std::istringstream lines(ReadUserFile(path));
  std::string line;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();  // a file checked out or saved on Windows
    std::vector<std::string> fields = Split(line, '\t');
    if (fields.size() != 3) continue;
    if (fields[0] == "G") emojiGroups_.emplace_back(fields[1], Split(fields[2], ' '));
    if (fields[0] == "K") emojiByReading_[fields[1]] = Split(fields[2], ' ');
  }
}

std::vector<Formosa::Gramambular2::LanguageModel::Unigram> Lexicon::getUnigrams(const std::string& key) {
  using Unigram = Formosa::Gramambular2::LanguageModel::Unigram;
  std::vector<Unigram> unigrams;
  // The table's lists, in their order: a score that falls by a little each.
  auto list = [&unigrams](const std::vector<std::string>& values) {
    for (size_t i = 0; i < values.size(); i++) unigrams.emplace_back(values[i], -1e-4 * static_cast<double>(i));
    return unigrams;
  };
  if (key == kEmojiGroups) {
    // What ~ types without the list (～) goes first, as the list takes its key.
    std::vector<std::string> names;
    for (const Unigram& symbol : McBopomofoLM::getUnigrams("_punctuation_~")) names.push_back(symbol.value());
    for (const auto& group : emojiGroups_) names.push_back(group.first);
    return list(names);
  }
  if (key.rfind(kEmojiList, 0) == 0) {
    size_t group = std::strtoul(key.c_str() + sizeof(kEmojiList) - 1, nullptr, 10);
    return group < emojiGroups_.size() ? list(emojiGroups_[group].second) : unigrams;
  }
  if (key.rfind(kLiteral, 0) == 0) return {Unigram(key.substr(sizeof(kLiteral) - 1), 0)};
  unigrams = McBopomofoLM::getUnigrams(key);
  auto offered = emojiByReading_.find(key);
  if (offered == emojiByReading_.end()) return unigrams;
  for (const std::string& emoji : offered->second) {
    bool known = std::any_of(unigrams.begin(), unigrams.end(), [&emoji](const Unigram& unigram) { return unigram.value() == emoji; });
    if (!known) unigrams.emplace_back(emoji, kEmojiScore);
  }
  return unigrams;
}

bool Lexicon::isUserPhrase(const std::string& reading, const std::string& value) {
  auto own = userPhrases_.getUnigrams(reading);
  return std::any_of(own.begin(), own.end(), [&](const auto& unigram) { return unigram.value() == value; });
}

bool Lexicon::hasUnigrams(const std::string& key) {
  if (key == kEmojiGroups) return !emojiGroups_.empty();
  if (key.rfind(kEmojiList, 0) == 0) return std::strtoul(key.c_str() + sizeof(kEmojiList) - 1, nullptr, 10) < emojiGroups_.size();
  if (key.rfind(kLiteral, 0) == 0) return key.size() >= sizeof(kLiteral);
  return McBopomofoLM::hasUnigrams(key) || emojiByReading_.count(key);
}

std::vector<std::string_view> Lexicon::rowsStartingWith(const std::string& prefix) const {
  std::vector<std::string_view> rows = rows_ ? rows_->findRows(prefix) : std::vector<std::string_view>{};
  for (auto it = std::lower_bound(userReadings_.begin(), userReadings_.end(), prefix);
       it != userReadings_.end() && it->compare(0, prefix.size(), prefix) == 0; ++it) {
    rows.push_back(*it);
  }
  return rows;
}

Composer::Composer(std::shared_ptr<Lexicon> lm, std::shared_ptr<const Bigram> bigram,
                   std::shared_ptr<McBopomofo::UserOverrideModel> userModel, double contextWeight,
                   double trigramWeight, std::shared_ptr<const CharModel> chars,
                   double charWeight, std::shared_ptr<const PersonalModel> personal, bool abbreviated, bool omitTones, bool fuzzy,
                   const BopomofoKeyboardLayout* layout, Romanization romanization)
    : lm_(lm),
      dictionary_(std::make_shared<TonelessModel>(lm, abbreviated, fuzzy, romanization != Romanization::kNone)),
      bigram_(bigram && bigram->isLoaded() ? std::move(bigram) : nullptr),
      contextWeight_(contextWeight),
      trigramWeight_(trigramWeight),
      chars_(bigram_ && chars && chars->isLoaded() ? std::move(chars) : nullptr),
      charWeight_(charWeight),
      personal_(std::move(personal)),
      userModel_(std::move(userModel)),
      abbreviated_(abbreviated),
      omitTones_(omitTones),
      fuzzy_(fuzzy),
      grid_(dictionary_),
      reading_(layout, romanization) {}

Composer::KeyResult Composer::typeReadingKey(char key) {
  if (!reading_.isValidKey(key)) return KeyResult::kInvalid;
  if (reading_.romanized() && key == '1') return completeWithFirstTone();
  if (reading_.romanized() && key == '\'' && !reading_.continues(key)) {
    // Ends the syllable without a tone, as a key that cannot go on spelling would (xi'an for 西安, not xian).
    bool shown = readingShown_;
    if (!shown) showReading(/*ending=*/true);
    if (!readingShown_) return KeyResult::kInvalid;
    endReading();
    if (!shown) walk();
    return KeyResult::kHandled;
  }
  bool shown = readingShown_;
  // A romanization's letter that cannot go on spelling always begins the next syllable (nihao for 你好).
  if ((readingShown_ || !abbreviated_ || reading_.romanized()) && !reading_.isEmpty() && startsSyllable(key)) {
    if (!readingShown_) showReading(/*ending=*/true);  // without abbreviated, the syllable goes in as its word now
    if (!readingShown_ && reading_.romanized()) return KeyResult::kInvalid;  // letters that make no word yet stay
    shown = shown || readingShown_;
    endReading();
  }
  Reading untoned = reading_;
  hideReading();
  reading_.combineKey(key);
  // A tone spelled in the letters (國語羅馬字's bar for ㄅㄚˊ) keeps the syllable open: barn goes on.
  if (reading_.hasToneMarker() && !reading_.hasToneMarkerOnly() && !reading_.spelled()) return insertPendingSyllable(untoned);
  showReading();
  if (shown || readingShown_) walk();
  return KeyResult::kHandled;
}

Composer::KeyResult Composer::completeWithFirstTone() {
  if (reading_.isEmpty()) return KeyResult::kInvalid;
  Reading untoned = reading_;
  hideReading();
  return insertPendingSyllable(untoned);
}

// `untoned` is the reading before its tone: when the dictionary lacks that tone, a whole
// syllable or a lone symbol goes back as it was, still shown as its word; anything else is
// dropped, except without abbreviated, where the symbols stay to be fixed.
Composer::KeyResult Composer::insertPendingSyllable(const Reading& untoned) {
  std::string syllable = reading_.symbols();
  if (joinPrevious(reading_.syllable())) {
    reading_.clear();
    walk();
    return KeyResult::kHandled;
  }
  reading_.clear();
  std::string letters = lettersOf(untoned);  // and the digit of a tone typed after them
  for (int digit = 2; !letters.empty() && !untoned.spelled() && digit <= 5; digit++) {
    if (syllable.ends_with(Reading::ToneMark(digit))) letters += static_cast<char>('0' + digit);
  }
  bool inserted = insertReading(syllable, letters);
  if (!inserted && syllable.ends_with("ˊ")) {
    // Tone-3 sandhi typed as tone-2 when that tone-2 syllable has no dictionary entry (e.g. ㄨㄛˊ -> ㄨㄛˇ).
    std::string tone3 = std::string(StripToneMarker(syllable)) + "ˇ";
    inserted = insertReading(tone3, letters);
  }
  if (!inserted && syllable.ends_with("˙") && grid_.cursor() > 0) {
    // Colloquial neutral tone after a preceding syllable: fall back to base syllable in any tone.
    std::string anyBase = std::string(StripToneMarker(syllable)) + kAnyTone;
    inserted = insertReading(anyBase, letters);
  }
  if (!inserted) {
    reading_ = untoned;
    showReading();
    if (!readingShown_ && abbreviated_) reading_.clear();
  }
  walk();
  return inserted ? KeyResult::kHandled : KeyResult::kInvalid;
}

// Symbols typed out of order, without abbreviated (ㄧㄚㄐ for ㄐㄧㄚ, ㄛㄨㄗˋ for ㄗㄨㄛˋ): a whole syllable
// ends the open one before a symbol that goes before its own, so each of these began a syllable. When
// the tone comes, the toneless syllables just before it (at most two, as a syllable has three places)
// join the toned one, if their symbols fill different places, together make a syllable with words, and
// as typed make no word (ㄩㄌㄜˋ stays 娛樂). Not on each key, which would undo toneless typing (ㄖㄣㄨㄟ).
bool Composer::joinPrevious(const BopomofoSyllable& toned) {
  if (abbreviated_ || reading_.romanized()) return false;  // a romanization's letters are in order
  auto hasWord = [this](const std::string& reading) {
    for (const auto& unigram : dictionary_->getUnigrams(reading)) {
      if (unigram.value() != reading) return true;  // the dictionary's lone symbols list themselves
    }
    return false;
  };
  const std::vector<std::string>& readings = grid_.readings();
  size_t cursor = grid_.cursor();
  for (size_t count = std::min<size_t>(2, cursor); count > 0; count--) {
    BopomofoSyllable joined = toned;
    std::string typed = toned.composedString();
    bool fits = true;
    for (size_t i = cursor; fits && i > cursor - count; i--) {
      const std::string& previous = readings[i - 1];
      fits = previous.size() > 1 && previous.back() == kAnyTone && previous[0] != '_' && previous.find(kSeparator) == std::string::npos;
      if (!fits) break;
      BopomofoSyllable symbols = BopomofoSyllable::FromComposedString(previous.substr(0, previous.size() - 1));
      fits = !(symbols.hasConsonant() && joined.hasConsonant()) && !(symbols.hasMiddleVowel() && joined.hasMiddleVowel()) &&
             !(symbols.hasVowel() && joined.hasVowel());
      joined = symbols + joined;
      typed = previous + kSeparator + typed;
    }
    if (!fits || hasWord(typed) || !hasWord(joined.composedString())) continue;
    for (size_t i = 0; i < count; i++) deleteReadingBeforeCursor();
    return insertReading(joined.composedString());
  }
  return false;
}

// With a whole syllable open and no tone typed, whether `key` begins the next syllable:
// it goes before the symbol the syllable ends in (the order is consonant, medial, vowel), or
// in its place if tones are omitted, or it makes a syllable the dictionary lacks.
bool Composer::startsSyllable(char key) const {
  // A romanization's letters end where a key cannot go on spelling (nih is no spelling: ni, then h).
  if (reading_.romanized()) return !Reading::ToneOf(key) && !reading_.continues(key);
  // Without abbreviated, only once the open syllable is a whole one (ㄖㄣ, not ㄅ): until then
  // each key edits it (ㄅ then ㄆ is ㄆ).
  if (!abbreviated_ && !dictionary_->hasUnigrams(reading_.syllable().composedString() + kAnyTone)) return false;
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  BopomofoSyllable open = reading_.syllable();
  // The open syllable with the key, as the reading would take it: in 許氏 and 倚天 26 鍵 a key's
  // symbol depends on the others (j is ㄓ alone, ㄐ before ㄧ, ˋ after a whole syllable).
  BopomofoSyllable joined = layout->syllableFromKeySequence(layout->keySequenceFromSyllable(open) + key);
  if (joined.hasToneMarker()) return false;
  BopomofoSyllable typed = layout->syllableFromKeySequence(std::string(1, key));
  auto lastPlace = [](const BopomofoSyllable& s) { return s.hasVowel() ? 3 : s.hasMiddleVowel() ? 2 : s.hasConsonant() ? 1 : 0; };
  // In the place the syllable ends in, as an ordinary Zhuyin input method: it replaces what is there.
  if (!abbreviated_ && !omitTones_ && lastPlace(typed) == lastPlace(open)) return false;
  if (lastPlace(typed) <= lastPlace(open)) return true;
  return !dictionary_->hasUnigrams(joined.composedString() + kAnyTone);
}

// Puts the open syllable in the grid, toneless, when the dictionary has it, so its word shows.
// Without abbreviated only when `ending` it: until then it shows as its symbols, as the word
// and its candidates would change with each key. A romanization's goes in anyway: its letters show
// in the composition regardless, and it is mostly typed without tones.
void Composer::showReading(bool ending) {
  bool early = abbreviated_ || ending || reading_.romanized();
  if ((reading_.hasToneMarker() && !reading_.spelled()) || !early) return;
  std::string reading;
  if (!reading_.syllable().isEmpty()) reading = reading_.symbols() + (reading_.spelled() ? "" : std::string(1, kAnyTone));
  // Letters that spell no syllable yet (tia), or an initial alone that abbreviated does not stand for,
  // stand for the syllables they begin, as Rime completes them: the word and the candidates stay
  // rather than going back to letters until the next key.
  if (reading_.romanized() && !reading_.isWhole() && !(abbreviated_ && !reading.empty() && dictionary_->hasUnigrams(reading))) {
    std::string completions = Reading::Completions(reading_.romanization(), reading_.composedString());
    reading = completions.empty() ? "" : completions + kAnyTone;
  }
  readingShown_ = !reading.empty() && dictionary_->hasUnigrams(reading) && insertReading(reading, lettersOf(reading_));
}

bool Composer::insertReading(const std::string& reading, const std::string& letters) {
  size_t at = grid_.cursor();
  if (!grid_.insertReading(reading)) return false;
  typed_.insert(typed_.begin() + static_cast<std::ptrdiff_t>(at), letters);
  return true;
}

void Composer::deleteReadingBeforeCursor() {
  size_t at = grid_.cursor();
  if (grid_.deleteReadingBeforeCursor()) typed_.erase(typed_.begin() + static_cast<std::ptrdiff_t>(at - 1));
}

bool Composer::deleteReadingAfterCursor() {
  size_t at = grid_.cursor();
  if (!grid_.deleteReadingAfterCursor()) return false;
  typed_.erase(typed_.begin() + static_cast<std::ptrdiff_t>(at));
  return true;
}

std::string Composer::lettersOf(const Reading& reading) const {
  return reading.romanized() && reading.romanization() < Romanization::kMicrosoft ? reading.composedString() : "";
}

// Takes the open syllable out of the grid, to change it.
void Composer::hideReading() {
  if (readingShown_) deleteReadingBeforeCursor();
  readingShown_ = false;
}

// Closes the open syllable; a shown one stays in the grid without a tone.
void Composer::endReading() {
  readingShown_ = false;
  reading_.clear();
}

void Composer::showSymbols() {
  if (!readingShown_) return;
  hideReading();  // the symbols stay open, so pendingReading() has them
  walk();
}

void Composer::setCursor(size_t cursor) {
  endReading();
  grid_.setCursor(std::min(cursor, grid_.length()));
}

void Composer::clearPendingReading() {
  bool shown = readingShown_;
  hideReading();
  reading_.clear();
  if (shown) walk();
}

void Composer::endOpenSyllable() {
  if (readingShown_ || reading_.isEmpty()) return;
  showReading(/*ending=*/true);
  if (!readingShown_) return;  // symbols that make no syllable stay as they are
  endReading();
  walk();
}

bool Composer::insertPunctuation(char key) {
  // The layout's own first, as McBopomofo: its Zhuyin keys leave other keys for punctuation.
  for (const std::string& prefix : {"_punctuation_" + reading_.keyboardLayout()->name() + "_", std::string("_punctuation_")}) {
    if (insertSymbols(prefix + std::string(1, key))) return true;
  }
  return false;
}

bool Composer::insertLiteral(const std::string& text) { return insertSymbols(kLiteral + text); }

bool Composer::insertSymbols(const std::string& reading) {
  if (!lm_->hasUnigrams(reading)) return false;
  if (!readingShown_) showReading(/*ending=*/true);  // the open syllable goes in as its word
  endReading();
  insertReading(reading);
  walk();
  return true;
}

bool Composer::isSyllableKeys(const std::string& keys) const {
  if (keys.empty()) return false;
  std::string typed = keys.back() == ' ' ? keys.substr(0, keys.size() - 1) : keys;
  if (typed.empty() || typed.find(' ') != std::string::npos) return false;
  if (reading_.romanized()) {
    // Letters that split into whole syllables as typing splits them (women is ㄨㄛ ㄇㄣ), then a
    // tone digit, a space or neither for the last.
    char last = typed.back();
    bool toned = last == '1' || Reading::ToneOf(last);
    if (toned && keys.back() == ' ') return false;
    Reading probe(nullptr, reading_.romanization());
    std::vector<std::string> readings;
    for (char key : toned ? typed.substr(0, typed.size() - 1) : typed) {
      if (!probe.isEmpty() && !probe.continues(key)) {
        if (!probe.isWhole()) return false;
        readings.push_back(probe.symbols() + (probe.spelled() ? "" : std::string(1, kAnyTone)));
        probe.clear();
      }
      if (!probe.isValidKey(key) || Reading::ToneOf(key) || key == '1') return false;
      probe.combineKey(key);
    }
    if (!probe.isWhole() || (toned && probe.spelled())) return false;
    std::string tone = toned ? Reading::ToneMark(Reading::ToneOf(last)) : probe.spelled() || keys.back() == ' ' ? "" : std::string(1, kAnyTone);
    readings.push_back(probe.symbols() + tone);
    return std::all_of(readings.begin(), readings.end(), [&](const std::string& reading) { return dictionary_->hasUnigrams(reading); });
  }
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  BopomofoSyllable syllable = layout->syllableFromKeySequence(typed);
  bool hasTone = syllable.hasToneMarker(), space = keys.back() == ' ';
  if (hasTone && space) return false;  // a tone key ends it, a space for the first tone, or neither for any tone
  if (!hasTone && !space && typed.size() == 1) return false;  // a lone symbol only stands for a syllable
  std::string reading = syllable.composedString() + (hasTone || space ? "" : std::string(1, kAnyTone));
  return layout->keySequenceFromSyllable(syllable) == typed && dictionary_->hasUnigrams(reading);
}

bool Composer::isToneKey(char key) const {
  if (reading_.romanized()) return key >= '1' && key <= '5';
  std::vector<BopomofoSyllable::Component> components = reading_.keyboardLayout()->keyToComponents(key);
  return components.size() == 1 && BopomofoSyllable(components[0]).hasToneMarker();
}

bool Composer::backspace() {
  if (!reading_.isEmpty()) {
    bool shown = readingShown_;
    hideReading();
    reading_.backspace();
    showReading();
    if (shown || readingShown_) walk();
    return true;
  }
  if (grid_.length() == 0) return false;
  // A romanization's syllable, shown as its letters, loses its last one: hao3 becomes hao, then ha.
  // A word picked from the candidates, shown as itself, goes whole.
  std::string letters;
  size_t before = grid_.cursor() - 1;
  if (reading_.romanized() && before < grid_.readings().size()) {
    auto segment = std::find_if(segments_.begin(), segments_.end(),
                                [&](const Segment& s) { return before >= s.start && before < s.start + s.length; });
    if (segment != segments_.end() && !segment->chosen && segment->reading[0] != '_') {
      letters = typed_[before].empty() ? Reading::Spell(reading_.romanization(), grid_.readings()[before]) : typed_[before];
    }
  }
  deleteReadingBeforeCursor();
  if (!letters.empty()) {
    letters.pop_back();
    for (char key : letters) typeReadingKey(key);  // spelled again, open
  }
  walk();
  return true;
}

bool Composer::deleteForward() {
  if (!deleteReadingAfterCursor()) return false;
  walk();
  return true;
}

void Composer::setTextBefore(const std::string& text) {
  // Back over the trailing Han characters, a UTF-8 sequence at a time.
  size_t start = text.size();
  for (size_t count = 0; start > 0 && count < kSentenceBeforeLength; count++) {
    size_t at = start - 1;
    while (at > 0 && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) at--;
    size_t end = at;
    uint32_t c = NextCodePoint(text, end);
    if (end != start || !CharModel::IsHan(c)) break;  // a malformed sequence ends the run too
    start = at;
  }
  hanBefore_ = text.substr(start);
  recurBigrams_ = ExtractRecurrenceBigrams(text);
  walk();
}

void Composer::setSentenceModel(std::shared_ptr<const SentenceModel> sentences) {
  sentences_ = sentences && sentences->isLoaded() ? std::move(sentences) : nullptr;
  sentenceCache_.clear();
  walk();
}

void Composer::setUserChoices(std::shared_ptr<UserChoices> userChoices) {
  userChoices_ = std::move(userChoices);
  static_cast<TonelessModel&>(*dictionary_).setUserChoices(userChoices_);
  walk();
}

void Composer::clear() {
  hanBefore_.clear();
  recurBigrams_.clear();
  recentSinglePicks_.clear();
  endReading();
  grid_.clear();
  typed_.clear();
  segments_.clear();
  segmentWords_.clear();
  sentenceAlternatives_.clear();
  static_cast<TonelessModel&>(*dictionary_).forgetMacros();
  // A composition reads pages all over the models; the next one reads its own.
  if (bigram_) bigram_->releasePages();
  if (chars_) chars_->releasePages();
  if (sentences_) sentences_->releasePages();
}

std::string Composer::text() const {
  std::string result;
  for (const Segment& segment : segments_) result += segment.text;
  return result;
}

double Composer::wordScore(uint32_t first, uint32_t second, uint32_t word, double unigramScore) const {
  std::optional<double> pair =
      second != kNoWord && word != kNoWord ? bigram_->log10Probability(second, word) : std::nullopt;
  if (!pair) return unigramScore + std::log10(1 - contextWeight_);
  double context = std::pow(10, *pair);
  // A triple implies its pair, so only pairs the model knows need the lookup.
  if (std::optional<double> triple = first != kNoWord ? bigram_->log10Probability(first, second, word) : std::nullopt) {
    context = trigramWeight_ * std::pow(10, *triple) + (1 - trigramWeight_) * context;
  }
  return std::log10(contextWeight_ * context + (1 - contextWeight_) * std::pow(10, unigramScore));
}

// Viterbi over (node, word) choices, keeping one path per choice and the choice
// before it so each word sees the two words before it. Without a context model
// only each node's top word can win (other words only when the user picked
// them), which is exactly gramambular2's own walk.
void Composer::walk() {
  struct State {
    int previous;  // choice before this one, -1 at the start
    double best;
    int back;  // index into the previous choice's states
  };
  struct Choice {
    size_t start, length;
    ReadingGrid::NodePtr node;
    std::string value;
    uint32_t id;
    double unigramScore;
    double readingBonus;  // additive log10 reading-prior term kept outside Bigram's reading-blind mixture
    std::vector<State> states;
    std::vector<uint32_t> chars;  // code points, with a character model
  };
  // Backspaced away, the composition ends as clear() ends it.
  if (grid_.length() == 0) static_cast<TonelessModel&>(*dictionary_).forgetMacros();
  const std::vector<ReadingGrid::Span>& spans = grid_.spans();
  const size_t n = spans.size();
  const uint32_t boundary = bigram_ ? bigram_->id(Bigram::kBoundary).value_or(kNoWord) : kNoWord;
  auto idOf = [&](const std::string& value) { return bigram_ ? bigram_->id(value).value_or(kNoWord) : kNoWord; };
  // The word before the first: the start of a phrase, or the longest known word (up to
  // kWordBeforeLength characters) ending the Han text before.
  size_t wordBeforeStart = hanBefore_.size();
  for (size_t count = 0; wordBeforeStart > 0 && count < kWordBeforeLength; count++) {
    size_t at = wordBeforeStart - 1;
    while (at > 0 && (static_cast<unsigned char>(hanBefore_[at]) & 0xC0) == 0x80) at--;
    wordBeforeStart = at;
  }
  const std::string wordBefore = hanBefore_.substr(wordBeforeStart);
  uint32_t opening = wordBefore.empty() ? boundary : kNoWord;
  for (size_t at = 0; at < wordBefore.size() && opening == kNoWord;) {
    opening = idOf(wordBefore.substr(at));
    do at++; while (at < wordBefore.size() && (wordBefore[at] & 0xC0) == 0x80);
  }
  auto score = [&](uint32_t first, uint32_t second, uint32_t word, double unigramScore) {
    return bigram_ ? wordScore(first, second, word, unigramScore) : unigramScore;
  };
  // The character model's weighted log10 P(chars) after the words `beforeLast` (null at the
  // start) and `last`; the Han text before the composition stands for missing words.
  const std::vector<uint32_t> openingChars = scoresChars() ? CharModel::CodePoints(wordBefore) : std::vector<uint32_t>{};
  if (personal_ && personal_->version() != personalVersion_) {
    charCache_.clear();
    personalVersion_ = personal_->version();
  }
  static const std::vector<uint32_t> kEndChars{CharModel::kBoundary};
  auto charScore = [&](const std::vector<uint32_t>* beforeLast, const std::vector<uint32_t>& last, const std::vector<uint32_t>& chars) {
    if (!scoresChars()) return 0.0;
    uint32_t first = CharModel::kBoundary, second = CharModel::kBoundary;
    for (const std::vector<uint32_t>* part : {beforeLast, &last}) {
      if (!part) continue;
      for (uint32_t c : *part) {
        first = second;
        second = c;
      }
    }
    double total = 0;
    for (uint32_t next : chars) {
      // Each key walks the whole composition again, through the same characters in the same places.
      uint64_t key = (static_cast<uint64_t>(first) << CharModel::kBits | second) << CharModel::kBits | next;
      auto cached = charCache_.find(key);
      if (cached == charCache_.end()) {
        if (charCache_.size() >= kCharCacheSize) charCache_.clear();
        // Without the shipped model, every character starts out equally likely and only what
        // the user typed tells them apart.
        double p = chars_ ? chars_->probability(first, second, next) : kNoCharModel;
        if (personal_) p = personal_->blend(p, first, second, next);
        cached = charCache_.emplace(key, std::log10(p)).first;
      }
      total += cached->second;
      first = second;
      second = next;
    }
    return charWeight_ * total;
  };
  // A word the user picked walks with the grid's overriding score, so a longer word that keeps it
  // (鋼梁 after 鋼 was picked, then ㄌㄧㄤˊ typed) gets the same lift; without it 鋼 量 always wins.
  struct Pick {
    size_t start, length;
    std::vector<uint32_t> chars;
    double lift;
  };
  std::vector<Pick> picks;
  for (size_t start = 0; start < n; start++) {
    for (size_t length = 1; length <= spans[start].maxLength(); length++) {
      const ReadingGrid::NodePtr& node = spans[start].nodeOf(length);
      if (node && node->isOverridden()) {
        picks.push_back({start, length, CharModel::CodePoints(node->value()), node->score() - node->currentUnigram().score()});
      }
    }
  }
  Lexicon& lexicon = static_cast<Lexicon&>(*lm_);
  const std::vector<std::string>& gridReadings = grid_.readings();
  const bool trackChars = scoresChars() || !recurBigrams_.empty();
  auto recurBonus = [&](const std::vector<uint32_t>* previousChars, const std::vector<uint32_t>& currentChars) {
    if (recurBigrams_.empty() || currentChars.empty()) return 0.0;
    double bonus = 0.0;
    if (previousChars && !previousChars->empty()) {
      if (recurBigrams_.count(HanPairKey(previousChars->back(), currentChars.front()))) bonus += kRecurBonus;
    }
    for (size_t i = 1; i < currentChars.size(); i++) {
      if (recurBigrams_.count(HanPairKey(currentChars[i - 1], currentChars[i]))) bonus += kRecurBonus;
    }
    return bonus;
  };
  std::vector<Choice> choices;
  std::vector<std::vector<int>> endingAt(n + 1);
  for (size_t start = 0; start < n; start++) {
    for (size_t length = 1; length <= spans[start].maxLength(); length++) {
      const ReadingGrid::NodePtr& node = spans[start].nodeOf(length);
      if (!node) continue;
      const std::string& reading = node->reading();
      // Punctuation ends a phrase, as in the text the models learned from, and scores as the
      // composition's end does; the words after it start a phrase, as after punctuation
      // before the composition (setTextBefore).
      bool punctuation = reading[0] == '_';
      auto add = [&](std::string value, double unigramScore, bool applyReadingPrior) {
        endingAt[start + length].push_back(static_cast<int>(choices.size()));
        uint32_t id = punctuation ? boundary : idOf(value);
        std::vector<uint32_t> chars = !trackChars   ? std::vector<uint32_t>{}
                                      : punctuation ? kEndChars
                                                    : CharModel::CodePoints(value);
        double readingBonus = 0.0;
        if (punctuation) {
          unigramScore = kEndScore;
        } else if (applyReadingPrior && length == 1 && !node->isOverridden() && !lexicon.isUserPhrase(reading, value)) {
          double penalty = std::max(lexicon.readingPenalty(reading, value), -kReadingCap);
          readingBonus = kReadingWeight * penalty;
        }
        if (!picks.empty() && !node->isOverridden()) {
          std::vector<uint32_t> word = CharModel::CodePoints(value);
          for (const Pick& pick : picks) {
            bool inside = start <= pick.start && pick.start + pick.length <= start + length;
            if (inside && word.size() == length && pick.chars.size() == pick.length &&
                std::equal(pick.chars.begin(), pick.chars.end(), word.begin() + (pick.start - start))) {
              unigramScore += pick.lift;
            }
          }
        }
        choices.push_back({start, length, node, std::move(value), id, unigramScore, readingBonus, {}, std::move(chars)});
      };
      if (node->isOverridden() || (!bigram_ && !userModel_ && !personal_ && !userChoices_ && recurBigrams_.empty())) {
        add(node->value(), node->score(), /*applyReadingPrior=*/false);
      } else {
        const auto& unigrams = node->unigrams();
        std::unordered_set<std::string> addedValues;
        for (size_t k = 0; k < std::min(kWordsPerNode, unigrams.size()); k++) {
          addedValues.insert(unigrams[k].value());
          add(unigrams[k].value(), unigrams[k].score(), /*applyReadingPrior=*/true);
        }
        // Tone-3 sandhi (tone-2 before tone-3/neutral) and 不 sandhi (ㄅㄨˊ before tone-4).
        if (bigram_ && length == 1 && !punctuation && start + 1 < n) {
          const std::string& nextReading = gridReadings[start + 1];
          std::string sandhiReading;
          if (reading == "ㄅㄨˊ" && nextReading.ends_with("ˋ")) {
            sandhiReading = "ㄅㄨˋ";
          } else if (reading.ends_with("ˊ") && (nextReading.ends_with("ˇ") || nextReading.ends_with("˙"))) {
            sandhiReading = std::string(StripToneMarker(reading)) + "ˇ";
          }
          if (!sandhiReading.empty()) {
            const auto sandhiUnigrams = lm_->getUnigrams(sandhiReading);
            size_t added = 0;
            for (const auto& su : sandhiUnigrams) {
              if (added >= kMaxSandhiCandidates) break;
              if (addedValues.insert(su.value()).second) {
                add(su.value(), su.score() - kSandhiPenalty, /*applyReadingPrior=*/false);
                added++;
              }
            }
          }
        }
      }
    }
  }
  // A word the user picked after the same word is certain: probability 1.
  const double now = Now();
  const int64_t today = userChoices_ ? UserChoices::Today() : 0;
  auto learned = [&](int previous, const Choice& choice) {
    if (!userModel_ || choice.node->isOverridden()) return false;
    const std::string empty;
    const Choice* before = previous >= 0 ? &choices[previous] : nullptr;
    std::string key = UserKey(before ? before->node->reading() : empty, before ? before->value : empty, choice.node->reading());
    return userModel_->suggest(key, now).candidate == choice.value;
  };
  auto persistentBoost = [&](int previous, const Choice& choice) {
    if (!userChoices_ || choice.node->isOverridden() || choice.node->reading()[0] == '_') return 0.0;
    std::string ctxHan = previous >= 0 ? choices[previous].value : hanBefore_;
    if (previous >= 0 && CharModel::CodePoints(ctxHan).size() < 2) {
      int prevPrev = -1;
      if (!choices[previous].states.empty()) prevPrev = choices[previous].states[0].previous;
      ctxHan = (prevPrev >= 0 ? choices[prevPrev].value : hanBefore_) + ctxHan;
    }
    size_t endPos = choice.start + choice.length;
    std::string nextSyl = endPos < gridReadings.size() ? gridReadings[endPos] : "";
    return userChoices_->boost(ctxHan, nextSyl, choice.node->reading(), choice.value, today);
  };
  // Choices are in start order, so every predecessor is final before it is used.
  for (Choice& choice : choices) {
    if (choice.start == 0) {
      double first = learned(-1, choice) ? 0
                                         : score(kNoWord, opening, choice.id, choice.unigramScore) +
                                               choice.readingBonus +
                                               persistentBoost(-1, choice) +
                                               charScore(nullptr, openingChars, choice.chars) +
                                               recurBonus(nullptr, choice.chars);
      choice.states.push_back({-1, first, -1});
      continue;
    }
    for (int previous : endingAt[choice.start]) {
      const Choice& before = choices[previous];
      State state{previous, -INFINITY, -1};
      bool certain = learned(previous, choice);
      double pBoost = certain ? 0.0 : persistentBoost(previous, choice);
      for (size_t k = 0; k < before.states.size(); k++) {
        int beforeLast = before.states[k].previous;
        uint32_t first = beforeLast >= 0 ? choices[beforeLast].id : opening;
        double total = before.states[k].best;
        if (!certain) {
          total += score(first, before.id, choice.id, choice.unigramScore) +
                   choice.readingBonus + pBoost +
                   charScore(beforeLast >= 0 ? &choices[beforeLast].chars : &openingChars, before.chars, choice.chars) +
                   recurBonus(&before.chars, choice.chars);
        }
        if (total > state.best) {
          state.best = total;
          state.back = static_cast<int>(k);
        }
      }
      choice.states.push_back(state);
    }
  }
  int last = -1, lastState = -1;
  double lastScore = -INFINITY;
  for (int end : endingAt[n]) {
    for (size_t k = 0; k < choices[end].states.size(); k++) {
      const State& state = choices[end].states[k];
      uint32_t first = state.previous >= 0 ? choices[state.previous].id : opening;
      double total = state.best + score(first, choices[end].id, boundary, kEndScore) +
                     charScore(state.previous >= 0 ? &choices[state.previous].chars : &openingChars, choices[end].chars, kEndChars);
      if (total > lastScore) {
        lastScore = total;
        last = end;
        lastState = static_cast<int>(k);
      }
    }
  }
  std::vector<int> path;
  for (int at = last, k = lastState; at >= 0;) {
    path.insert(path.begin(), at);
    const State& state = choices[at].states[k];
    at = state.previous;
    k = state.back;
  }

  // With a sentence model, the best whole path through each choice is a candidate sentence, and
  // the best kSentencePaths distinct sentences are reranked by how each reads as a whole (with
  // the Han text before the composition as left context): the walk sees only two words back, so
  // a rare pair can win (網液態 for 網頁太), and Wikipedia 1+1 bigrams can split a real word
  // (對其 for 對齊). A sentence with a character outside the model's vocabulary keeps its walk
  // score only when it is the walk's own.
  std::vector<uint32_t> prefixTokens;
  if (sentences_ && n > 0 && !hanBefore_.empty()) {
    std::vector<uint32_t> beforePoints = CharModel::CodePoints(hanBefore_);
    for (size_t i = beforePoints.size(); i > 0; i--) {
      std::optional<std::vector<uint32_t>> token = sentences_->encode({beforePoints[i - 1]});
      if (!token) break;
      prefixTokens.push_back((*token)[0]);
    }
    std::reverse(prefixTokens.begin(), prefixTokens.end());
  }
  std::vector<bool> sentenceDoubtful(n, false);
  sentenceAlternatives_.clear();
  if (sentences_ && n > 0 && (n > 1 || !prefixTokens.empty())) {  // one syllable alone has no sentence to read
    std::vector<int> slot(choices.size());  // a choice's index in endingAt[its end]: its state in each successor
    for (size_t e = 0; e <= n; e++) {
      for (size_t j = 0; j < endingAt[e].size(); j++) slot[endingAt[e][j]] = static_cast<int>(j);
    }
    std::vector<std::vector<int>> startingAt(n + 1);
    for (size_t c = 0; c < choices.size(); c++) startingAt[choices[c].start].push_back(static_cast<int>(c));
    // Backward: the best rest of the path after each state, and the choice it goes on with.
    std::vector<std::vector<double>> rest(choices.size());
    std::vector<std::vector<int>> following(choices.size());
    for (int c = static_cast<int>(choices.size()) - 1; c >= 0; c--) {
      const Choice& choice = choices[c];
      rest[c].assign(choice.states.size(), -INFINITY);
      following[c].assign(choice.states.size(), -1);
      size_t end = choice.start + choice.length;
      for (size_t k = 0; k < choice.states.size(); k++) {
        int p = choice.states[k].previous;
        uint32_t first = p >= 0 ? choices[p].id : opening;
        const std::vector<uint32_t>* beforeLast = p >= 0 ? &choices[p].chars : &openingChars;
        if (end == n) {
          rest[c][k] = score(first, choice.id, boundary, kEndScore) + charScore(beforeLast, choice.chars, kEndChars);
          continue;
        }
        for (int next : startingAt[end]) {
          double step = learned(c, choices[next]) ? 0
                        : score(first, choice.id, choices[next].id, choices[next].unigramScore) +
                              choices[next].readingBonus +
                              persistentBoost(c, choices[next]) +
                              charScore(beforeLast, choice.chars, choices[next].chars) +
                              recurBonus(&choice.chars, choices[next].chars);
          if (step + rest[next][slot[c]] > rest[c][k]) {
            rest[c][k] = step + rest[next][slot[c]];
            following[c][k] = next;
          }
        }
      }
    }
    std::vector<std::pair<double, std::vector<int>>> paths;
    for (size_t c = 0; c < choices.size(); c++) {
      size_t k = 0;
      for (size_t j = 1; j < choices[c].states.size(); j++) {
        if (choices[c].states[j].best + rest[c][j] > choices[c].states[k].best + rest[c][k]) k = j;
      }
      double total = choices[c].states[k].best + rest[c][k];
      if (!std::isfinite(total)) continue;
      std::vector<int> through;
      for (int at = static_cast<int>(c), state = static_cast<int>(k); at >= 0;) {
        through.insert(through.begin(), at);
        const State& s = choices[at].states[state];
        at = s.previous;
        state = s.back;
      }
      for (int at = static_cast<int>(c), state = static_cast<int>(k); following[at][state] >= 0;) {
        int next = following[at][state];
        state = slot[at];
        at = next;
        through.push_back(at);
      }
      paths.emplace_back(total, std::move(through));
    }
    std::sort(paths.begin(), paths.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const double backoff = std::log10(1 - contextWeight_);
    auto adjustedWalk = [&](double walkScore, const std::vector<int>& candidate) {
      double adjusted = walkScore;
      for (size_t i = 1; i < candidate.size(); i++) {
        const Choice& previous = choices[candidate[i - 1]];
        const Choice& current = choices[candidate[i]];
        if (previous.length != 1 || current.length != 1 || current.node->isOverridden() ||
            previous.node->reading()[0] == '_' || current.node->reading()[0] == '_' ||
            learned(candidate[i - 1], current)) {
          continue;
        }
        const ReadingGrid::NodePtr& pairNode = spans[previous.start].nodeOf(2);
        if (!pairNode || pairNode->reading()[0] == '_') continue;
        if (bigram_) {
          uint32_t first = i >= 2 ? choices[candidate[i - 2]].id : opening;
          double lift = wordScore(first, previous.id, current.id, current.unigramScore) - (current.unigramScore + backoff);
          if (lift > 0) adjusted -= kCoveredSingleBigramDiscount * lift;
        }
        adjusted -= kCoveredSingleSplitPenalty;
      }
      return adjusted;
    };
    auto textOf = [&](const std::vector<int>& candidate) {
      std::string text;
      for (int at : candidate) text += choices[at].value;
      return text;
    };
    // Learn Guard: protect explicit overrides and user-learned choices from being reverted by reranking.
    struct ProtectedSpan {
      size_t start, length;
      std::string value;
    };
    std::vector<ProtectedSpan> protectedSpans;
    for (size_t i = 0; i < path.size(); i++) {
      const Choice& ch = choices[path[i]];
      int prev = i > 0 ? path[i - 1] : -1;
      if (ch.node->isOverridden() || learned(prev, ch) || persistentBoost(prev, ch) >= 0.6) {
        protectedSpans.push_back({ch.start, ch.length, ch.value});
      }
    }
    auto honorsProtected = [&](const std::vector<int>& candidate) {
      for (const ProtectedSpan& guard : protectedSpans) {
        bool kept = false;
        for (int idx : candidate) {
          const Choice& ch = choices[idx];
          if (ch.start == guard.start && ch.length == guard.length && ch.value == guard.value) {
            kept = true;
            break;
          }
        }
        if (!kept) return false;
      }
      return true;
    };
    // Keep one path per distinct sentence text (ranked by raw walk score so true 1+1 paths still
    // reach top-K, while picking the highest adjusted segmentation among ties of the same text).
    struct CandidatePath {
      double adjusted;
      std::vector<int> indices;
      std::string text;
    };
    std::vector<CandidatePath> uniquePaths;
    std::unordered_map<std::string, size_t> seenText;
    for (auto& [walkTotal, candidate] : paths) {
      if (!protectedSpans.empty() && !honorsProtected(candidate)) continue;
      std::string text = textOf(candidate);
      double adjusted = adjustedWalk(walkTotal, candidate);
      auto [it, inserted] = seenText.emplace(text, uniquePaths.size());
      if (inserted) {
        uniquePaths.push_back({adjusted, std::move(candidate), std::move(text)});
      } else if (adjusted > uniquePaths[it->second].adjusted) {
        uniquePaths[it->second].adjusted = adjusted;
        uniquePaths[it->second].indices = std::move(candidate);
      }
    }
    if (uniquePaths.size() > kSentencePaths) uniquePaths.resize(kSentencePaths);

    // Confidence gate (tau): skip SentenceModel when walk's #1 already dominates #2 in adjusted score.
    const std::string walkText = textOf(path);
    bool skipSentenceModel = false;
    if (bigram_ && uniquePaths.size() >= 2) {
      size_t bestAdj = 0, secondAdj = 1;
      if (uniquePaths[1].adjusted > uniquePaths[0].adjusted) std::swap(bestAdj, secondAdj);
      for (size_t i = 2; i < uniquePaths.size(); i++) {
        if (uniquePaths[i].adjusted > uniquePaths[bestAdj].adjusted) {
          secondAdj = bestAdj;
          bestAdj = i;
        } else if (uniquePaths[i].adjusted > uniquePaths[secondAdj].adjusted) {
          secondAdj = i;
        }
      }
      if (uniquePaths[bestAdj].text == walkText &&
          uniquePaths[bestAdj].adjusted - uniquePaths[secondAdj].adjusted >= kSentenceSkipGap) {
        skipSentenceModel = true;
      }
    }

    if (!skipSentenceModel) {
      std::vector<std::vector<uint32_t>> encoded;
      std::vector<size_t> scored;  // index into uniquePaths
      size_t longest = 0;
      for (size_t i = 0; i < uniquePaths.size(); i++) {
        std::vector<uint32_t> codePoints = CharModel::CodePoints(uniquePaths[i].text);
        std::optional<std::vector<uint32_t>> tokens = sentences_->encode(codePoints);
        if (!tokens) {
          if (uniquePaths[i].text == walkText) break;  // the walk's own: no sentence to compare it with
          continue;
        }
        longest = std::max(longest, tokens->size());
        encoded.push_back(std::move(*tokens));
        scored.push_back(i);
      }
      size_t walkScoredPos = scored.size();
      for (size_t j = 0; j < scored.size(); j++) {
        if (uniquePaths[scored[j]].text == walkText) {
          walkScoredPos = j;
          break;
        }
      }
      if (walkScoredPos < scored.size() && scored.size() > 1) {
        if (!prefixTokens.empty()) {
          size_t room = static_cast<size_t>(std::max(0, sentences_->context() - 1 - static_cast<int>(longest)));
          size_t start = prefixTokens.size() > room ? prefixTokens.size() - room : 0;
          if (start < prefixTokens.size()) {
            for (std::vector<uint32_t>& tokens : encoded) {
              tokens.insert(tokens.begin(), prefixTokens.begin() + static_cast<ptrdiff_t>(start), prefixTokens.end());
            }
          }
        }
        std::vector<double> lm = sentences_->log10Probabilities(encoded, sentenceCache_);
        const double weight = profile_ == Profile::kChat ? kChatSentenceWeight : kSentenceWeight;
        std::vector<double> fused(scored.size());
        for (size_t j = 0; j < scored.size(); j++) {
          fused[j] = uniquePaths[scored[j]].adjusted + weight * lm[j];
        }
        size_t best = 0;
        for (size_t j = 1; j < scored.size(); j++) {
          if (fused[j] > fused[best]) best = j;
        }
        // Swap margin (delta): avoid noisy swaps on razor-thin margins.
        size_t chosenPos = best;
        if (bigram_ && best != walkScoredPos && (fused[best] - fused[walkScoredPos]) < kSentenceSwapMargin) {
          chosenPos = walkScoredPos;
        }
        path = uniquePaths[scored[chosenPos]].indices;

        // Sentence-level posterior doubtful detection: flag syllables where #1 and #2 paths diverge.
        size_t runnerUp = chosenPos == 0 ? 1 : 0;
        for (size_t j = 0; j < scored.size(); j++) {
          if (j != chosenPos && fused[j] > fused[runnerUp]) runnerUp = j;
        }
        if (fused[chosenPos] - fused[runnerUp] < kSentenceDoubtfulGap) {
          const std::vector<int>& altPath = uniquePaths[scored[runnerUp]].indices;
          auto perSyllableChars = [&](const std::vector<int>& candidate) {
            std::vector<uint32_t> syms(n, 0);
            for (int idx : candidate) {
              const Choice& ch = choices[idx];
              std::vector<uint32_t> cps = CharModel::CodePoints(ch.value);
              if (cps.size() == ch.length) {
                for (size_t k = 0; k < ch.length; k++) syms[ch.start + k] = cps[k];
              } else {
                for (size_t k = 0; k < ch.length; k++) syms[ch.start + k] = 1;
              }
            }
            return syms;
          };
          std::vector<uint32_t> bestSyms = perSyllableChars(path);
          std::vector<uint32_t> altSyms = perSyllableChars(altPath);
          for (size_t pos = 0; pos < n; pos++) {
            if (bestSyms[pos] != altSyms[pos]) sentenceDoubtful[pos] = true;
          }
          for (int idx : altPath) {
            const Choice& alt = choices[idx];
            bool overlapsDiff = false;
            for (size_t pos = alt.start; pos < alt.start + alt.length; pos++) {
              if (sentenceDoubtful[pos]) {
                overlapsDiff = true;
                break;
              }
            }
            if (overlapsDiff && alt.node->reading()[0] != '_') {
              sentenceAlternatives_.push_back({alt.start, alt.length, alt.value, alt.node->reading()});
            }
          }
        }
      }
    }
  }

  // A word is doubtful when another word of the same node scores within the gap
  // in the same context.
  segments_.clear();
  segmentWords_.clear();
  auto idAt = [&](long i) {
    return i == -1 ? opening : i < 0 ? kNoWord : i >= static_cast<long>(path.size()) ? boundary : choices[path[i]].id;
  };
  for (size_t i = 0; i < path.size(); i++) {
    const Choice& choice = choices[path[i]];
    long at = static_cast<long>(i);
    uint32_t first = i > 0 ? idAt(at - 2) : kNoWord, previous = idAt(at - 1);
    bool hasNext = i + 1 < path.size();
    const Choice* next = hasNext ? &choices[path[i + 1]] : nullptr;
    const std::vector<uint32_t>& lastChars = i >= 1 ? choices[path[i - 1]].chars : openingChars;
    const std::vector<uint32_t>* beforeLastChars = i >= 2 ? &choices[path[i - 2]].chars : i == 1 ? &openingChars : nullptr;
    const std::vector<uint32_t>& afterNextChars = i + 2 < path.size() ? choices[path[i + 2]].chars : kEndChars;
    auto local = [&](uint32_t word, double unigramScore, double readingBonus, const std::vector<uint32_t>& chars) {
      double total = score(first, previous, word, unigramScore) + readingBonus + charScore(beforeLastChars, lastChars, chars);
      total += score(previous, word, idAt(at + 1), next ? next->unigramScore : kEndScore) +
               charScore(&lastChars, chars, next ? next->chars : kEndChars);
      if (next) {
        total += score(word, next->id, idAt(at + 2), i + 2 < path.size() ? choices[path[i + 2]].unigramScore : kEndScore) +
                 charScore(&chars, next->chars, afterNextChars);
      }
      return total;
    };
    // The node's top words, best in this context first: the candidates' order (choices()). The
    // engine's chosen word leads (even when the sentence model picked it over a locally higher
    // word) unless the user overrode the node; the user's own words lead anyway.
    double chosen = local(choice.id, choice.unigramScore, choice.readingBonus, choice.chars);
    std::vector<std::pair<double, std::string>> words{{chosen, choice.value}};
    const auto& unigrams = choice.node->unigrams();
    for (size_t k = 0; k < std::min(kWordsPerNode, unigrams.size()); k++) {
      const std::string& value = unigrams[k].value();
      if (value == choice.value) continue;
      std::vector<uint32_t> chars = scoresChars() ? CharModel::CodePoints(value) : std::vector<uint32_t>{};
      double altReadingBonus = (choice.length == 1 && choice.node->reading()[0] != '_' &&
                                !lexicon.isUserPhrase(choice.node->reading(), value))
                                   ? kReadingWeight * std::max(lexicon.readingPenalty(choice.node->reading(), value), -kReadingCap)
                                   : 0.0;
      words.emplace_back(local(idOf(value), unigrams[k].score(), altReadingBonus, chars), value);
    }
    // Doubtful when another word scores within the gap in the same context, OR when sentence-level
    // posterior #1 vs #2 diverged at any syllable of this segment (catching cross-word ambiguity).
    bool hasSentenceDoubt = false;
    for (size_t pos = choice.start; pos < choice.start + choice.length; pos++) {
      if (sentenceDoubtful[pos]) {
        hasSentenceDoubt = true;
        break;
      }
    }
    bool doubtful = !choice.node->isOverridden() && !learned(i > 0 ? path[i - 1] : -1, choice) &&
                    (hasSentenceDoubt ||
                     std::any_of(words.begin(), words.end(), [&](const auto& word) {
                       return word.second != choice.value && chosen - word.first < kDoubtfulScoreGap;
                     }));
    for (auto& [score, value] : words) {
      if (lexicon.isUserPhrase(choice.node->reading(), value)) score = std::numeric_limits<double>::infinity();
    }
    if (!choice.node->isOverridden() && !std::isinf(words[0].first)) {
      words[0].first = std::numeric_limits<double>::max();
    }
    std::stable_sort(words.begin(), words.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    segments_.push_back({choice.value, choice.node->reading(), choice.start, choice.length, doubtful, choice.node->isOverridden()});
    // Punctuation's and the symbol lists' words keep their table's order.
    std::vector<std::string>& order = segmentWords_.emplace_back();
    if (choice.node->reading()[0] != '_') {
      for (auto& [score, value] : words) order.push_back(std::move(value));
    }
  }
}

std::optional<Segment> Composer::segmentFrom(size_t start) const {
  for (const Segment& segment : segments_) {
    if (start < segment.start || start >= segment.start + segment.length) continue;
    if (start == segment.start) return segment;
    std::string reading = segment.reading;
    for (size_t skip = start - segment.start; skip > 0; skip--) {
      reading.erase(0, reading.find(grid_.readingSeparator()) + grid_.readingSeparator().size());
    }
    return Segment{"", reading, start, segment.start + segment.length - start, false};
  }
  return std::nullopt;
}

std::vector<std::pair<size_t, ReadingGrid::Candidate>> Composer::choices(const Segment& segment, bool fromEnd) {
  std::vector<std::pair<size_t, ReadingGrid::Candidate>> found;
  const std::vector<std::string>& readings = grid_.readings();
  // The words for readings [from, to): the grid's for what was typed, then the dictionary's for
  // the same syllables in other tones (偽造 for ㄨㄟˇ-ㄗㄠˋ), which the walk never takes on its own.
  auto add = [&](size_t from, size_t to, const ReadingGrid::Candidate* skip = nullptr) {
    std::string typed = readings[from];
    for (size_t i = from + 1; i < to; i++) typed += grid_.readingSeparator() + readings[i];
    std::vector<ReadingGrid::Candidate> own;
    for (const ReadingGrid::Candidate& candidate : grid_.candidatesAt(from)) {
      if (candidate.reading != typed) continue;
      if (skip && candidate.reading == skip->reading && candidate.value == skip->value) continue;
      own.push_back(candidate);
    }
    // A segment's own words come as the walk ranked them in context, the rest after them as before.
    std::vector<ptrdiff_t> ranks(own.size(), 0);
    for (size_t i = 0; i < segments_.size(); i++) {
      if (segments_[i].start != from || segments_[i].start + segments_[i].length != to) continue;
      const std::vector<std::string>& order = segmentWords_[i];
      for (size_t k = 0; k < own.size(); k++) ranks[k] = std::find(order.begin(), order.end(), own[k].value) - order.begin();
    }
    std::vector<size_t> byRank(own.size());
    for (size_t k = 0; k < own.size(); k++) byRank[k] = k;
    std::stable_sort(byRank.begin(), byRank.end(), [&](size_t a, size_t b) { return ranks[a] < ranks[b]; });
    // A syllable typed without a tone that also splits in two offers the split's words next to its
    // own best (餘額 beside 月 for yue), as ' would have typed them.
    auto addSplits = [&] {
      if (to != from + 1) return;
      for (const std::string& reading : splitsOf(typed)) {
        for (const auto& [toned, unigram] : static_cast<TonelessModel&>(*dictionary_).matches(reading)) {
          found.emplace_back(from, ReadingGrid::Candidate(toned, unigram.value(), unigram.rawValue()));
        }
      }
    };
    if (byRank.empty()) addSplits();
    for (size_t k = 0; k < byRank.size(); k++) {
      found.emplace_back(from, own[byRank[k]]);
      if (k == 0) addSplits();
    }
    std::string anyTone = AnyTone(typed);
    if (typed.find('_') != std::string::npos || anyTone == typed) return;  // punctuation, or already in any tone
    for (const auto& [reading, unigram] : static_cast<TonelessModel&>(*dictionary_).matches(anyTone)) {
      if (reading != typed) found.emplace_back(from, ReadingGrid::Candidate(reading, unigram.value(), unigram.rawValue()));
    }
  };
  size_t end = segment.start + segment.length;
  // Promote competing sentence-level runner-up span right after the chosen segment (position #2)
  // when its length differs or it aligns with the segment, so cross-word ambiguities (e.g. 垃圾 vs 拉機)
  // are one keystroke away.
  auto injectSentenceAlternatives = [&] {
    if (sentenceAlternatives_.empty() || found.empty()) return;
    std::vector<std::pair<size_t, ReadingGrid::Candidate>> promoted;
    std::vector<bool> taken(found.size(), false);
    for (const SentenceAlternative& alt : sentenceAlternatives_) {
      bool matchesAnchor = fromEnd ? (alt.start + alt.length == end) : (alt.start == segment.start);
      if (!matchesAnchor || alt.text == segment.text) continue;
      size_t matchIdx = found.size();
      for (size_t i = 0; i < found.size(); i++) {
        if (found[i].first == alt.start && found[i].second.value == alt.text) {
          matchIdx = i;
          break;
        }
      }
      if (matchIdx == 0) continue;  // already #1
      if (matchIdx < found.size()) {
        if (!taken[matchIdx]) {
          taken[matchIdx] = true;
          promoted.emplace_back(found[matchIdx].first, found[matchIdx].second);
        }
      } else {
        promoted.emplace_back(alt.start, ReadingGrid::Candidate(alt.reading, alt.text, alt.text));
      }
    }
    if (promoted.empty()) return;
    std::vector<std::pair<size_t, ReadingGrid::Candidate>> reordered;
    reordered.reserve(found.size() + promoted.size());
    reordered.emplace_back(found[0].first, found[0].second);
    for (const auto& item : promoted) reordered.emplace_back(item.first, item.second);
    for (size_t i = 1; i < found.size(); i++) {
      if (!taken[i]) reordered.emplace_back(found[i].first, found[i].second);
    }
    found.swap(reordered);
  };
  if (!fromEnd) {
    for (size_t to = end; to > segment.start; to--) add(segment.start, to);
    injectSentenceAlternatives();
    return found;
  }
  // Before the cursor: when the engine chose this segment itself (not a user override), lead with
  // its chosen word so the default highlight is #1; then the longer words that end where the
  // segment ends, longest first; then the segment's remaining words and the shorter ones, as ㄗˋ
  // of ㄉㄚˇ-ㄗˋ.
  size_t longest = end > ReadingGrid::kMaximumSpanLength ? end - ReadingGrid::kMaximumSpanLength : 0;
  const std::vector<ReadingGrid::Span>& spans = grid_.spans();
  const auto node = segment.start < spans.size() ? spans[segment.start].nodeOf(segment.length) : nullptr;
  bool leadChosen = longest < segment.start && !segment.text.empty() && !segment.reading.empty() &&
                    segment.reading[0] != '_' && !(node && node->isOverridden());
  std::optional<ReadingGrid::Candidate> chosen;
  if (leadChosen) {
    std::string typed = readings[segment.start];
    for (size_t i = segment.start + 1; i < end; i++) typed += grid_.readingSeparator() + readings[i];
    for (const ReadingGrid::Candidate& candidate : grid_.candidatesAt(segment.start)) {
      if (candidate.reading == typed && candidate.value == segment.text) {
        chosen.emplace(candidate);
        found.emplace_back(segment.start, candidate);
        break;
      }
    }
  }
  for (size_t from = longest; from < segment.start; from++) add(from, end);
  for (size_t from = segment.start; from < end; from++) {
    add(from, end, from == segment.start && chosen ? &*chosen : nullptr);
  }
  injectSentenceAlternatives();
  return found;
}

// Puts `reading` in the grid in place of readings [start, start + length), as a word read in
// other tones than were typed is chosen.
void Composer::replaceReadings(size_t start, size_t length, const std::string& reading) {
  size_t cursor = grid_.cursor();
  grid_.setCursor(start + length);
  for (size_t i = 0; i < length; i++) deleteReadingBeforeCursor();
  size_t before = grid_.length();
  const std::string& separator = grid_.readingSeparator();
  for (size_t from = 0;;) {
    size_t to = reading.find(separator, from);
    insertReading(reading.substr(from, to - from));
    if (to == std::string::npos) break;
    from = to + separator.size();
  }
  // A cursor after them moves with the readings after them, which a split syllable has one more of.
  if (cursor >= start + length) cursor = cursor - length + (grid_.length() - before);
  grid_.setCursor(std::min(cursor, grid_.length()));  // a syllable with no words of its own does not go in
}

std::vector<std::string> Composer::splitsOf(const std::string& reading) const {
  std::vector<std::string> readings;
  if (!reading_.romanized() || reading.size() < 2 || reading.back() != kAnyTone || reading.find(kSeparator) != std::string::npos ||
      reading.find(Reading::kOr) != std::string::npos || reading[0] == '_') {
    return readings;
  }
  for (const auto& [first, second] : Reading::Splits(reading_.romanization(), reading.substr(0, reading.size() - 1))) {
    readings.push_back(first + kAnyTone + kSeparator + second + kAnyTone);
  }
  return readings;
}

std::vector<std::string> Composer::candidates(const Segment& segment, bool fromEnd) {
  std::vector<std::string> values;
  for (const auto& [at, candidate] : choices(segment, fromEnd)) {
    if (std::find(values.begin(), values.end(), candidate.value) == values.end()) values.push_back(candidate.value);
  }
  return values;
}

std::optional<std::pair<std::string, std::string>> Composer::wordIn(size_t from, size_t to) const {
  const std::vector<std::string>& readings = grid_.readings();
  if (from >= to || to > readings.size()) return std::nullopt;
  std::string word, reading;
  for (size_t i = from; i < to; i++) {
    // Without a tone, or as a spelling of several syllables, it stands for several; punctuation
    // (_punctuation_…) is no part of a word.
    if (readings[i].find(kAnyTone) != std::string::npos || readings[i].find(Reading::kOr) != std::string::npos ||
        readings[i][0] == '_') {
      return std::nullopt;
    }
    reading += (i > from ? grid_.readingSeparator() : "") + readings[i];
  }
  for (const Segment& segment : segments_) {
    if (segment.start + segment.length <= from || segment.start >= to) continue;
    if (fuzzy_) {  // a word of a near sound is listed under what was typed, which is not its reading
      std::string own;
      for (size_t i = segment.start; i < segment.start + segment.length; i++) {
        own += (i > segment.start ? grid_.readingSeparator() : "") + readings[i];
      }
      std::vector<Formosa::Gramambular2::LanguageModel::Unigram> words = lm_->getUnigrams(own);
      if (std::none_of(words.begin(), words.end(), [&](const auto& unigram) { return unigram.value() == segment.text; })) return std::nullopt;
    }
    std::vector<size_t> starts;  // where each character begins
    for (size_t at = 0; at < segment.text.size();) {
      starts.push_back(at);
      NextCodePoint(segment.text, at);
    }
    starts.push_back(segment.text.size());
    if (starts.size() - 1 != segment.length) return std::nullopt;
    size_t first = std::max(from, segment.start) - segment.start, last = std::min(to, segment.start + segment.length) - segment.start;
    word += segment.text.substr(starts[first], starts[last] - starts[first]);
  }
  return std::make_pair(word, reading);
}

std::string Composer::readingOf(const Segment& segment, const std::string& value, bool fromEnd) {
  for (const auto& [start, candidate] : choices(segment, fromEnd)) {
    if (candidate.value != value) continue;
    if (fuzzy_) {  // a word of a near sound is listed under what was typed, which is not its reading
      std::vector<Formosa::Gramambular2::LanguageModel::Unigram> own = lm_->getUnigrams(candidate.reading);
      if (std::none_of(own.begin(), own.end(), [&](const auto& unigram) { return unigram.value() == value; })) return "";
    }
    return candidate.reading;
  }
  return "";
}

void Composer::reloadWords() {
  std::vector<std::string> readings = grid_.readings();
  size_t cursor = grid_.cursor();
  // A new dictionary, as the old one keeps the words it looked up.
  auto toneless = std::make_shared<TonelessModel>(std::static_pointer_cast<Lexicon>(lm_), abbreviated_, fuzzy_, reading_.romanized());
  toneless->setUserChoices(userChoices_);
  dictionary_ = std::move(toneless);
  grid_ = Formosa::Gramambular2::ReadingGrid(dictionary_);
  std::vector<std::string> typed = std::move(typed_);
  typed_.clear();
  // A syllable whose every word was just excluded does not go back in, so the cursor counts those that do.
  size_t kept = 0;
  for (size_t i = 0; i < readings.size(); i++) {
    if (insertReading(readings[i], typed[i]) && i < cursor) kept++;
  }
  grid_.setCursor(kept);
  walk();
}

bool Composer::forgetLearnedWord(const Segment& segment, const std::string& value, bool fromEnd) {
  if (!userChoices_) return false;
  std::string reading = readingOf(segment, value, fromEnd);
  if (reading.empty()) reading = segment.reading;
  if (!userChoices_->forget(reading, value)) return false;
  walk();
  return true;
}

bool Composer::choose(const Segment& segment, const std::string& value, bool fromEnd) {
  // Found before walk() rebuilds segments_, which `segment` may belong to.
  std::string displaced = segment.text;
  for (const auto& [start, candidate] : choices(segment, fromEnd)) {
    if (candidate.value != value) continue;
    size_t length = std::count(candidate.reading.begin(), candidate.reading.end(), kSeparator) + 1;
    // A word of a syllable split in two (餘額 for yue) takes that one syllable's place.
    std::vector<std::string> splits = splitsOf(grid_.readings()[start]);
    size_t typedLength = std::find(splits.begin(), splits.end(), AnyTone(candidate.reading)) != splits.end() ? 1 : length;
    std::string typed = grid_.readings()[start];
    for (size_t i = start + 1; i < start + typedLength; i++) typed += grid_.readingSeparator() + grid_.readings()[i];
    if (typed != candidate.reading) replaceReadings(start, typedLength, candidate.reading);
    if (grid_.overrideCandidate(start, candidate)) {
      endReading();  // a word chosen ends the syllable being typed
      walk();
      std::string previousReading, previousValue, hanContext = hanBefore_;
      for (const Segment& before : segments_) {
        if (before.start + before.length <= start) hanContext += before.text;
        if (before.start + before.length == start) {
          previousReading = before.reading;
          previousValue = before.text;
        }
      }
      if (userModel_) {
        userModel_->observe(UserKey(previousReading, previousValue, candidate.reading), value, Now());
      }
      if (userChoices_) {
        const auto& gridR = grid_.readings();
        std::string nextSyl = (start + length < gridR.size()) ? gridR[start + length] : "";
        userChoices_->observe(hanContext, nextSyl, candidate.reading, value, displaced);
        // Track consecutive single-char user picks (2-4 chars) for automatic new-word learning.
        if (length == 1 && CharModel::CodePoints(value).size() == 1) {
          if (!recentSinglePicks_.empty() && recentSinglePicks_.back().pos + 1 != start) {
            recentSinglePicks_.clear();
          }
          recentSinglePicks_.push_back({start, candidate.reading, value});
          if (recentSinglePicks_.size() > 4) recentSinglePicks_.erase(recentSinglePicks_.begin());
          if (recentSinglePicks_.size() >= 2) {
            std::string joinedReading, joinedWord;
            for (size_t i = 0; i < recentSinglePicks_.size(); i++) {
              if (i > 0) joinedReading += kSeparator;
              joinedReading += recentSinglePicks_[i].reading;
              joinedWord += recentSinglePicks_[i].word;
            }
            bool strongDict = false;
            for (const auto& u : lm_->getUnigrams(joinedReading)) {
              if (u.score() > -4.5) {
                strongDict = true;
                break;
              }
            }
            userChoices_->learnNewWord(joinedReading, joinedWord, strongDict);
          }
        } else {
          recentSinglePicks_.clear();
        }
      }
      return true;
    }
  }
  return false;
}

}  // namespace ProjectKey
