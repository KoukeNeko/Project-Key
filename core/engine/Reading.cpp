#include "Reading.h"

#include <algorithm>
#include <array>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace ProjectKey {

using Formosa::Mandarin::BopomofoKeyboardLayout;
using Formosa::Mandarin::BopomofoSyllable;

namespace {

constexpr const char* kTable =
#include "RomanizationTable.inc"
    ;

struct Spellings {
  std::unordered_map<std::string, std::vector<std::string>> whole;  // letters -> the syllables they spell
  std::vector<std::pair<std::string, std::string>> initials;       // letters and the initial they spell, in the table's order
  std::unordered_set<std::string> prefixes;                         // of every spelling, whole or initial
  std::unordered_map<std::string, std::vector<std::string>> spelledBy;  // a syllable -> its spellings, toneless
  std::unordered_map<std::string, std::string> toned;     // 國語羅馬字: a syllable and tone mark -> its first spelling
  std::unordered_map<std::string, std::string> initialSpelled;  // an initial -> its first spelling
};

const std::array<Spellings, kRomanizations>& Tables() {
  static const std::array<Spellings, kRomanizations> tables = [] {
    std::array<Spellings, kRomanizations> made;
    std::istringstream rows(kTable);
    std::string row;
    while (std::getline(rows, row)) {
      std::istringstream fields(row);
      std::string syllable;
      if (!(fields >> syllable)) continue;
      bool initial = syllable[0] == '*';
      if (initial) syllable.erase(0, 1);
      for (size_t system = 0; system < kRomanizations; system++) {
        std::string column;
        fields >> column;
        if (column == "-") continue;
        Spellings& spellings = made[system];
        // 國語羅馬字's tones 1 to 4 split by |; tone 1 stands for any, as the others' spellings do.
        std::istringstream tones(column);
        std::string group;
        for (int tone = 1; std::getline(tones, group, '|'); tone++) {
          std::istringstream alternatives(group);
          std::string letters;
          while (std::getline(alternatives, letters, ',')) {
            for (size_t length = 1; length <= letters.size(); length++) spellings.prefixes.insert(letters.substr(0, length));
            if (!initial) {
              spellings.whole[letters].push_back(syllable + Reading::ToneMark(tone));
              if (tone == 1) spellings.spelledBy[syllable].push_back(letters);
              spellings.toned.emplace(syllable + Reading::ToneMark(tone), letters);
            } else {
              spellings.initialSpelled.emplace(syllable, letters);
              spellings.initials.emplace_back(letters, syllable);
            }
          }
        }
      }
    }
    return made;
  }();
  return tables;
}

const Spellings& SpellingsOf(Romanization romanization) { return Tables()[static_cast<size_t>(romanization) - 1]; }

// Takes the tone mark off the end of composed symbols and returns it.
std::string TakeTone(std::string& symbols) {
  for (const std::string mark : {"ˊ", "ˇ", "ˋ", "˙"}) {
    if (symbols.ends_with(mark)) {
      symbols.erase(symbols.size() - mark.size());
      return mark;
    }
  }
  return "";
}

}  // namespace

const char* Reading::ToneMark(int tone) {
  static const char* const kMarks[] = {"", "", "ˊ", "ˇ", "ˋ", "˙"};
  return tone >= 2 && tone <= 5 ? kMarks[tone] : "";
}

Reading::Reading(const BopomofoKeyboardLayout* layout, Romanization romanization)
    // A romanization takes McBopomofo's Hanyu Pinyin layout for its name, which its punctuation goes by.
    : BopomofoReadingBuffer(romanization == Romanization::kNone ? layout : BopomofoKeyboardLayout::HanyuPinyinLayout()),
      romanization_(romanization) {}

std::vector<BopomofoSyllable> Reading::Parse(Romanization romanization, const std::string& letters, bool* whole) {
  const Spellings& spellings = SpellingsOf(romanization);
  std::vector<BopomofoSyllable> found;
  auto syllables = spellings.whole.find(letters);
  if (syllables != spellings.whole.end()) {
    for (const std::string& symbols : syllables->second) found.push_back(BopomofoSyllable::FromComposedString(symbols));
  } else if (!letters.empty()) {
    // 簡拼 types each syllable's first letters, so they stand for every initial they begin: 漢語拼音's s for
    // ㄙ and ㄕ (sh), 威妥瑪's p for ㄅ and ㄆ (p'), ch for the four initials spelled ch and ch'. Those spelled
    // just so come first.
    std::vector<std::string> initials;
    for (bool exact : {true, false}) {
      for (const auto& [spelling, initial] : spellings.initials) {
        if ((exact ? spelling == letters : spelling.starts_with(letters)) &&
            std::find(initials.begin(), initials.end(), initial) == initials.end()) {
          initials.push_back(initial);
        }
      }
    }
    for (const std::string& initial : initials) found.push_back(BopomofoSyllable::FromComposedString(initial));
  }
  if (whole) *whole = syllables != spellings.whole.end();
  return found;
}

std::string Reading::Completions(Romanization romanization, const std::string& letters) {
  if (romanization == Romanization::kNone || letters.empty()) return "";
  std::vector<std::string> found;
  for (const auto& [symbols, spellings] : SpellingsOf(romanization).spelledBy) {
    if (std::any_of(spellings.begin(), spellings.end(), [&](const std::string& spelling) { return spelling.starts_with(letters); })) {
      found.push_back(symbols);
    }
  }
  std::sort(found.begin(), found.end());  // the table's map has no order of its own
  std::string joined;
  for (const std::string& symbols : found) joined += (joined.empty() ? "" : std::string(1, kOr)) + symbols;
  return joined;
}

std::vector<std::pair<std::string, std::string>> Reading::Splits(Romanization romanization, const std::string& symbols) {
  std::vector<std::pair<std::string, std::string>> found;
  if (romanization == Romanization::kNone || romanization == Romanization::kGwoyeu || romanization >= Romanization::kMicrosoft) {
    return found;
  }
  const Spellings& spellings = SpellingsOf(romanization);
  auto spelled = spellings.spelledBy.find(symbols);
  if (spelled == spellings.spelledBy.end()) return found;
  for (const std::string& letters : spelled->second) {
    for (size_t cut = 1; cut < letters.size(); cut++) {
      auto first = spellings.whole.find(letters.substr(0, cut)), second = spellings.whole.find(letters.substr(cut));
      if (first == spellings.whole.end() || second == spellings.whole.end()) continue;
      for (const std::string& a : first->second) {
        for (const std::string& b : second->second) {
          if (std::find(found.begin(), found.end(), std::make_pair(a, b)) == found.end()) found.emplace_back(a, b);
        }
      }
    }
  }
  return found;
}

std::vector<std::pair<std::string, std::string>> Reading::InitialSplits(Romanization romanization, const std::string& symbols) {
  std::vector<std::pair<std::string, std::string>> found;
  if (romanization == Romanization::kNone || romanization == Romanization::kGwoyeu || romanization >= Romanization::kMicrosoft) {
    return found;
  }
  const Spellings& spellings = SpellingsOf(romanization);
  auto spelled = spellings.spelledBy.find(symbols);
  if (spelled == spellings.spelledBy.end()) return found;
  for (const std::string& letters : spelled->second) {
    for (size_t cut = 1; cut < letters.size(); cut++) {
      auto first = spellings.whole.find(letters.substr(0, cut));
      if (first == spellings.whole.end()) continue;
      bool whole = false;
      std::vector<BopomofoSyllable> initials = Parse(romanization, letters.substr(cut), &whole);
      if (whole || initials.empty()) continue;
      std::string second;
      for (const BopomofoSyllable& initial : initials) second += (second.empty() ? "" : std::string(1, kOr)) + initial.composedString();
      for (const std::string& a : first->second) {
        if (std::find(found.begin(), found.end(), std::make_pair(a, second)) == found.end()) found.emplace_back(a, second);
      }
    }
  }
  return found;
}

std::string Reading::Spell(Romanization romanization, const std::string& syllable) {
  if (romanization == Romanization::kNone) return "";
  if (romanization >= Romanization::kMicrosoft) romanization = Romanization::kHanyu;
  const Spellings& spellings = SpellingsOf(romanization);
  std::string symbols = syllable;
  bool anyTone = !symbols.empty() && symbols.back() == '*';
  if (anyTone) symbols.pop_back();
  std::string tone = TakeTone(symbols);
  std::vector<std::string> alternatives;
  std::istringstream parts(symbols);
  for (std::string part; std::getline(parts, part, kOr);) alternatives.push_back(part);
  if (alternatives.empty()) return "";
  if (romanization == Romanization::kGwoyeu && !anyTone) {  // its spelling carries the tone
    auto spelled = spellings.toned.find(alternatives[0] + tone);
    return spelled == spellings.toned.end() ? "" : spelled->second;
  }
  std::string letters;
  if (auto spelled = spellings.spelledBy.find(alternatives[0]); spelled != spellings.spelledBy.end()) {
    // 郵政式's king stands for ㄐㄧㄥ and ㄑㄧㄥ: the spelling they share. shortcut: of several that
    // fit (ching, king), the first, not necessarily the one typed; keep the typed letters if that matters.
    letters = spelled->second[0];
    for (const std::string& candidate : spelled->second) {
      bool shared = std::all_of(alternatives.begin() + 1, alternatives.end(), [&](const std::string& other) {
        auto others = spellings.spelledBy.find(other);
        return others != spellings.spelledBy.end() &&
               std::find(others->second.begin(), others->second.end(), candidate) != others->second.end();
      });
      if (shared) {
        letters = candidate;
        break;
      }
    }
  } else if (auto initial = spellings.initialSpelled.find(alternatives[0]); initial != spellings.initialSpelled.end()) {
    letters = initial->second;  // 簡拼's lone initial
  } else {
    return "";
  }
  for (int digit = 2; digit <= 5; digit++) {
    if (!anyTone && tone == ToneMark(digit)) letters += static_cast<char>('0' + digit);
  }
  return letters;
}

void Reading::parse() {
  std::vector<BopomofoSyllable> found = Parse(romanization_, letters_);
  syllable_ = found.empty() ? BopomofoSyllable() : found[0];
  spelled_ = syllable_.hasToneMarker();
  others_.clear();
  for (size_t i = 1; i < found.size(); i++) {
    std::string symbols = found[i].composedString();
    TakeTone(symbols);
    others_.push_back(symbols);
  }
}

std::string Reading::symbols() const {
  std::string first = syllable_.composedString();
  std::string tone = TakeTone(first);
  for (const std::string& other : others_) first += kOr + other;
  return first + tone;
}

bool Reading::continues(char key) const {
  return romanized() && SpellingsOf(romanization_).prefixes.count(letters_ + key);
}

bool Reading::isWhole() const {
  bool whole = false;
  return romanized() && !Parse(romanization_, letters_, &whole).empty() && whole;
}

bool Reading::isValidKey(char key) const {
  if (!romanized()) return BopomofoReadingBuffer::isValidKey(key);
  if (key == '1' || ToneOf(key)) return !syllable_.isEmpty() && !syllable_.hasToneMarker();
  if (key == '\'' && !continues(key)) return !letters_.empty();  // ends the syllable: xi'an for 西安
  // A key that cannot go on spelling begins the next syllable when the composer ends this one.
  return continues(key) || SpellingsOf(romanization_).prefixes.count(std::string(1, key));
}

bool Reading::combineKey(char key) {
  if (!romanized()) return BopomofoReadingBuffer::combineKey(key);
  if (!isValidKey(key) || key == '1') return false;  // the first tone is the composer's, as Space
  if (int tone = ToneOf(key)) {
    syllable_ = BopomofoSyllable::FromComposedString(syllable_.composedString() + ToneMark(tone));
    return true;
  }
  if (!continues(key)) letters_.clear();
  letters_ += key;
  parse();
  return true;
}

void Reading::backspace() {
  if (!romanized()) return BopomofoReadingBuffer::backspace();
  if (!letters_.empty()) letters_.pop_back();
  parse();
}

void Reading::clear() {
  BopomofoReadingBuffer::clear();
  letters_.clear();
  others_.clear();
  spelled_ = false;
}

bool Reading::isEmpty() const { return romanized() ? letters_.empty() : BopomofoReadingBuffer::isEmpty(); }

std::string Reading::composedString() const {
  return romanized() ? letters_ : BopomofoReadingBuffer::composedString();
}

}  // namespace ProjectKey
