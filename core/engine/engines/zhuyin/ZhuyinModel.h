// The words ZhuyinComposer's grid reads, over the lexicon's: toneless and abbreviated syllables, fuzzy sounds,
// words learned from picks, and the English and numbers mixed input puts in slots of the grid.
#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "engines/IComposer.h"
#include "model/InputMacro.h"
#include "model/Lexicon.h"
#include "model/UserChoices.h"
#include "Mandarin/Mandarin.h"
#include "gramambular2/language_model.h"

namespace ProjectKey {

// How the grid's readings are written: syllables joined by kSeparator, and what is none under a prefix.
inline constexpr char kSeparator = '-';
inline constexpr char kLiteral[] = "_literal_";
inline constexpr char kMixedPrefix[] = "_mixed_";
inline constexpr char kSoftSpace = '\x1f';

inline bool IsNumberKey(char c) { return (c >= '0' && c <= '9') || c == '.'; }

inline int ComponentCount(const Formosa::Mandarin::BopomofoSyllable& syllable) {
  return !!syllable.consonantComponent() + !!syllable.middleVowelComponent() + !!syllable.vowelComponent() +
         !!syllable.toneMarkerComponent();
}

inline std::string LowercaseAscii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

inline std::string ReplaceSoftSpaces(std::string s) {
  for (char& c : s) {
    if (c == kSoftSpace) c = ' ';
  }
  return s;
}

inline constexpr double kFuzzyPenalty = 1.5;
inline constexpr size_t kMaxFuzzyReadings = 16;
inline constexpr std::pair<std::string_view, std::string_view> kFuzzyInitials[] = {{"ㄓ", "ㄗ"}, {"ㄔ", "ㄘ"}, {"ㄕ", "ㄙ"}};
inline constexpr std::pair<std::string_view, std::string_view> kFuzzyFinals[] = {{"ㄣ", "ㄥ"}, {"ㄢ", "ㄤ"}};

inline bool IsMixedReading(std::string_view reading) {
  return reading.starts_with(kMixedPrefix) && reading.find(kSeparator) == std::string_view::npos;
}

inline bool HasMixedFragment(std::string_view reading) {
  return reading.find(kMixedPrefix) != std::string_view::npos;
}

inline std::vector<std::string> FuzzySyllables(const std::string& syllable) {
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
      if (!from.empty()) {
        alternatives.push_back(alternatives[i].substr(0, alternatives[i].size() - from.size()) + std::string(from == a ? b : a));
      }
    }
  }
  for (std::string& alternative : alternatives) alternative += tail;
  return alternatives;
}

inline std::vector<std::string> FuzzyReadings(const std::string& reading) {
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
  readings.erase(readings.begin());
  return readings;
}

// Pure Zhuyin language-model wrapper supporting toneless (*), abbreviated lone symbols,
// fuzzy sounds (翹舌 / 前後鼻音), and learned new words from UserChoices.
class ZhuyinModel : public Formosa::Gramambular2::LanguageModel {
 public:
  ZhuyinModel(std::shared_ptr<Lexicon> lm, bool abbreviated, bool fuzzy)
      : lm_(std::move(lm)), abbreviated_(abbreviated), fuzzy_(fuzzy) {}

  std::vector<Unigram> getUnigrams(const std::string& reading) override {
    if (HasMixedFragment(reading)) return lookup(reading);
    if (!fuzzy_ || reading.empty() || reading[0] == '_') return lookup(reading);
    auto cached = fuzzyCache_.find(reading);
    if (cached != fuzzyCache_.end()) return cached->second;
    std::vector<Unigram> unigrams = lookup(reading);
    std::unordered_set<std::string> values;
    for (const Unigram& unigram : unigrams) values.insert(unigram.value());
    for (const std::string& variant : FuzzyReadings(reading)) {
      for (const Unigram& unigram : lookup(variant)) {
        if (values.insert(unigram.value()).second) {
          unigrams.emplace_back(unigram.value(), unigram.score() - kFuzzyPenalty, unigram.rawValue());
        }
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
    clearMatches();
    hasWords_.clear();
  }

  std::vector<Unigram> lookup(const std::string& reading) {
    if (HasMixedFragment(reading)) {
      if (!IsMixedReading(reading)) return {};
      auto it = mixedDisplays_.find(reading);
      return it != mixedDisplays_.end() ? std::vector<Unigram>{Unigram(it->second, 0.0)} : std::vector<Unigram>{};
    }
    if (reading.find(IComposer::kAnyTone) == std::string::npos || reading[0] == '_') {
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
    return matches(reading).words;
  }

  // The grid needs the distinct words. Learning needs the first matching
  // reading for each word. Keep those together in the same score order.
  struct MatchesByWord {
    std::vector<Unigram> words;
    std::vector<std::string> readings;
  };

  std::vector<FlatLexicon::ReadingConstraint> parsePattern(const std::string& reading) const {
    std::vector<FlatLexicon::ReadingConstraint> pattern;
    for (size_t start = 0;;) {
      size_t end = reading.find(kSeparator, start);
      Typed t = Typed::Of(reading.substr(start, end - start), abbreviated_);
      pattern.push_back({std::move(t.symbols), t.anyTone, t.anySyllable});
      if (end == std::string::npos) break;
      start = end + 1;
    }
    return pattern;
  }

  const MatchesByWord& matches(const std::string& reading) {
    auto cached = matchCache_.find(reading);
    if (cached != matchCache_.end()) return cached->second;
    const auto pattern = parsePattern(reading);
    bool hasWildcard = false;
    for (const auto& c : pattern) {
      if (c.anySyllable) {
        hasWildcard = true;
        break;
      }
    }
    std::vector<std::pair<std::string, Unigram>> found;
    // For abbreviated wildcard lookups (e.g. "ㄒ*", "ㄒ*-ㄧ*", "ㄒ*-ㄧㄢ*"), pre-select the top 160
    // highest-scoring distinct readings from FlatLexicon, then expand every word through getUnigrams()
    // so simplified/Big5/macro/emoji/user-phrase filtering stays identical across all paths.
    constexpr size_t kWildcardTopReadings = 160;
    auto collect = [&](const std::vector<std::string>& readings) {
      for (const auto& toned : readings) {
        for (Unigram& unigram : lm_->getUnigrams(toned)) {
          if (unigram.value() != toned) found.emplace_back(toned, std::move(unigram));
        }
      }
    };
    if (hasWildcard) {
      collect(lm_->matchingTopReadings(pattern, kWildcardTopReadings));
      // If user exclusions removed every word in the top-K readings, fall back to the full matching set.
      if (found.empty()) collect(lm_->matchingReadings(pattern));
    } else {
      collect(lm_->matchingReadings(pattern));
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.second.score() > b.second.score(); });
    // A partial syllable may match thousands of entries. Keep the current
    // result intact even when it alone exceeds the reuse budget.
    if (matchCache_.size() >= kCacheSize || cachedWords_ + found.size() > kCacheSize) clearMatches();
    auto& result = matchCache_[reading];
    result.words.reserve(found.size());
    result.readings.reserve(found.size());
    std::unordered_set<std::string> values;
    bool macro = false;
    for (auto& [key, unigram] : found) {
      macro |= IsMacro(unigram);
      if (!values.insert(unigram.value()).second) continue;
      result.words.push_back(std::move(unigram));
      result.readings.push_back(std::move(key));
    }
    if (macro) macroReadings_.push_back(reading);
    cachedWords_ += result.words.capacity();
    return result;
  }

  bool hasUnigrams(const std::string& reading) override {
    if (HasMixedFragment(reading)) return IsMixedReading(reading) && mixedDisplays_.count(reading) > 0;
    if (!fuzzy_ && reading.find(IComposer::kAnyTone) == std::string::npos) {
      if (lm_->hasUnigrams(reading)) return true;
      return userChoices_ && !reading.empty() && reading[0] != '_' && !userChoices_->newWordsFor(reading).empty();
    }
    // A reading with a toneless syllable, as lookup has it. Whether it has words is kept apart from the words: an
    // open syllable (ㄓ*) matches thousands, which empty matches' budget, so every key would look them all up again.
    if (!fuzzy_ && reading[0] != '_') {
      auto known = hasWords_.find(reading);
      if (known != hasWords_.end()) return known->second;
      bool any = false;
      const auto first = lm_->matchingReadings(parsePattern(reading), /*limit=*/1);
      if (!first.empty()) {
        for (const Unigram& u : lm_->getUnigrams(first[0])) {
          if (u.value() != first[0]) {
            any = true;
            break;
          }
        }
        if (!any) any = !matches(reading).words.empty();
      }
      if (hasWords_.size() >= kCacheSize) hasWords_.clear();
      return hasWords_.emplace(reading, any).first->second;
    }
    return !getUnigrams(reading).empty();
  }

  void setMixedDisplay(const std::string& key, const std::string& display) { mixedDisplays_[key] = display; }
  void eraseMixedDisplay(const std::string& key) { mixedDisplays_.erase(key); }
  void clearMixedDisplays() { decltype(mixedDisplays_)().swap(mixedDisplays_); }
  void copyMixedDisplaysFrom(const ZhuyinModel& other) { mixedDisplays_ = other.mixedDisplays_; }

  void clearLookups() {
    decltype(fuzzyCache_)().swap(fuzzyCache_);
    clearMatches();
    decltype(hasWords_)().swap(hasWords_);
    decltype(macroReadings_)().swap(macroReadings_);
  }

  void forgetMacros() {
    for (const std::string& reading : macroReadings_) {
      fuzzyCache_.erase(reading);
      if (auto it = matchCache_.find(reading); it != matchCache_.end()) {
        cachedWords_ -= it->second.words.capacity();
        matchCache_.erase(it);
      }
    }
    macroReadings_.clear();
  }

 private:
  static constexpr size_t kCacheSize = 4096;
  static bool IsMacro(const Unigram& unigram) { return ProjectKey::IsMacro(unigram.rawValue()); }

  struct Typed {
    std::string symbols;
    bool anyTone = false, anySyllable = false;

    static Typed Of(const std::string& syllable, bool abbreviated) {
      if (syllable.empty() || syllable.back() != IComposer::kAnyTone) return {syllable};
      std::string symbols = syllable.substr(0, syllable.size() - 1);
      Formosa::Mandarin::BopomofoSyllable parsed = Formosa::Mandarin::BopomofoSyllable::FromComposedString(symbols);
      int parts = !!parsed.consonantComponent() + !!parsed.middleVowelComponent() + !!parsed.vowelComponent();
      return {symbols, true, abbreviated && parts == 1};
    }
  };

  std::shared_ptr<Lexicon> lm_;
  std::shared_ptr<UserChoices> userChoices_;
  bool abbreviated_, fuzzy_;
  std::unordered_map<std::string, std::vector<Unigram>> fuzzyCache_;
  std::unordered_map<std::string, MatchesByWord> matchCache_;
  size_t cachedWords_ = 0;
  std::unordered_map<std::string, bool> hasWords_;
  void clearMatches() {
    decltype(matchCache_)().swap(matchCache_);
    cachedWords_ = 0;
  }
  std::vector<std::string> macroReadings_;
  std::unordered_map<std::string, std::string> mixedDisplays_;
};

}  // namespace ProjectKey
