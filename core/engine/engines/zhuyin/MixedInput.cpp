// ZhuyinComposer: English, domains and numbers typed among Zhuyin without switching modes. The keys since the
// last slot that cannot change (a KeyRun) are read again at each key, as a lattice of what they can be.
#include "engines/zhuyin/ZhuyinComposer.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <unordered_set>

#include "engines/zhuyin/Domains.h"
#include "engines/zhuyin/ZhuyinModel.h"

namespace ProjectKey {

using Formosa::Gramambular2::ReadingGrid;
using Formosa::Mandarin::BopomofoKeyboardLayout;
using Formosa::Mandarin::BopomofoReadingBuffer;
using Formosa::Mandarin::BopomofoSyllable;

namespace {

constexpr double kNegInf = -std::numeric_limits<double>::infinity();
constexpr size_t kMaxEnglishCache = 512;

// The capital typed before the keys, as the dictionaries spell words; empty for none.
std::string LeadingLowercase(char cap) {
  return cap ? std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(cap)))) : std::string();
}

// Whether `local` is a valid email local-part (RFC 5321/5322 dot-atom subset used in everyday addresses).
bool IsValidEmailLocal(std::string_view local) {
  if (local.empty() || local.size() > 64 || local.front() == '.' || local.back() == '.' ||
      local.find("..") != std::string_view::npos) {
    return false;
  }
  bool hasAlnum = false;
  for (char c : local) {
    bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    hasAlnum = hasAlnum || alnum;
    if (!alnum && c != '.' && c != '_' && c != '+' && c != '-') return false;
  }
  return hasAlnum;
}

// Whether `domain` is a valid partial or complete domain while typing after '@'.
bool IsValidDomainPrefix(std::string_view domain) {
  if (domain.size() > kMaxDomainLength) return false;
  if (domain.empty()) return true;
  if (domain.front() == '.' || domain.front() == '-' || domain.find("..") != std::string_view::npos) return false;
  size_t labelLen = 0;
  for (char c : domain) {
    if (c == '.') {
      if (labelLen == 0 || labelLen > kMaxDomainLabel) return false;
      labelLen = 0;
      continue;
    }
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) return false;
    if (++labelLen > kMaxDomainLabel) return false;
  }
  return true;
}

}  // namespace

void ZhuyinComposer::setMixedConfig(ZhuyinMixedConfig config) {
  mixedConfig_ = std::move(config);
  englishCache_.clear();
}

void ZhuyinComposer::setLeadingCapital(char capital) {
  if (isEmpty()) leadingCapital_ = capital;
}

bool ZhuyinComposer::trailingPureEnglish() const {
  if (!reading_.isEmpty() || !pendingKeys_.empty() || meta_.empty()) return false;
  const auto& last = meta_.back();
  return (last.isMixed && last.mixed.pureEnglish) || last.rawKeys == std::string(1, kSoftSpace) || isNumberSlot(meta_.size());
}

bool ZhuyinComposer::insertSpaceSlot() {
  return insertReading(std::string(kLiteral) + " ", "", SlotMeta{std::string(1, kSoftSpace), true, false, false, false, {}});
}

bool ZhuyinComposer::insertEnglishSpace() {
  if (!mixedActive() || grid_.cursor() != meta_.size() || !trailingPureEnglish()) return false;
  // Consume repeated Space without inserting another separator or opening candidates.
  if (meta_.back().rawKeys == std::string(1, kSoftSpace)) return true;
  // Keep the separator editable while allowing the next word to join an English phrase.
  if (!insertSpaceSlot()) return false;
  runnerUps_.clear();
  walk();
  return true;
}

bool ZhuyinComposer::mixedActive() const {
  return mixedConfig_.mixedWords != nullptr || (mixedConfig_.englishEnabled && mixedConfig_.isEnglish != nullptr);
}

bool ZhuyinComposer::cachedIsEnglish(const std::string& text) const {
  if (!mixedConfig_.isEnglish || text.empty()) return false;
  auto it = englishCache_.find(text);
  if (it != englishCache_.end()) return it->second;
  bool ok = mixedConfig_.isEnglish(text);
  if (englishCache_.size() >= kMaxEnglishCache) englishCache_.clear();
  return englishCache_.emplace(text, ok).first->second;
}

bool ZhuyinComposer::isZhuyinOnly(const std::string& keys) const {
  for (size_t start = 0; start <= keys.size();) {
    size_t end = keys.find(' ', start);
    if (end == std::string::npos) end = keys.size();
    std::string word = keys.substr(start, end - start);
    if (!word.empty() && !isSyllableKeys(word + " ") && !isSyllableKeys(word)) return false;
    start = end + 1;
  }
  return true;
}

// Whether keys split into Zhuyin syllables, one-key ones (ㄧ, ㄕ) included, through `through` keys or
// with the last one running past it.
bool ZhuyinComposer::spellsSyllables(const std::string& keys, size_t through) const {
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  auto isSyllable = [&](const std::string& piece) {
    if (isSyllableKeys(piece)) return true;
    if (piece.size() != 1) return false;
    BopomofoSyllable lone = layout->syllableFromKeySequence(piece);
    return !lone.isEmpty() && layout->keySequenceFromSyllable(lone) == piece &&
           dictionary_->hasUnigrams(lone.composedString() + kAnyTone);
  };
  size_t limit = std::min(keys.size(), through + 3);
  std::vector<bool> reaches(limit + 1);
  reaches[0] = true;
  for (size_t end = 1; end <= limit; end++) {
    for (size_t start = end >= 4 ? end - 4 : 0; start < end && !reaches[end]; start++) {
      reaches[end] = reaches[start] && isSyllable(keys.substr(start, end - start));
    }
    if (end >= through && reaches[end]) return true;
  }
  return false;
}

std::string ZhuyinComposer::decodeSyllableReading(const std::string& keys) const {
  if (keys.empty()) return "";
  std::string body = keys.back() == ' ' ? keys.substr(0, keys.size() - 1) : keys;
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  BopomofoSyllable syl = layout->syllableFromKeySequence(body);
  if (syl.isEmpty() || layout->keySequenceFromSyllable(syl) != body) return "";
  std::string reading = syl.composedString();
  return dictionary_->hasUnigrams(reading) ? reading : "";
}

std::string ZhuyinComposer::decodeSyllableWord(const std::string& keys) const {
  std::string reading = decodeSyllableReading(keys);
  if (reading.empty()) return "";
  auto unigrams = dictionary_->getUnigrams(reading);
  return unigrams.empty() ? "" : unigrams.front().value();
}

// The syllable that symbols typed out of order make with the tone after them, as joinPrevious joins them
// without English: ㄠㄧㄅ then ˇ is ㄅㄧㄠˇ. Empty for symbols in order, which make the usual syllable,
// two in one place, or a key with more than one symbol.
std::string ZhuyinComposer::reorderedReading(std::string_view symbols, char tone) const {
  if (abbreviated_ || omitTones_ || symbols.size() < 2 || symbols.size() > 3 || (tone != ' ' && !isToneKey(tone))) return "";
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  BopomofoSyllable joined;
  for (char key : symbols) {
    std::vector<BopomofoSyllable::Component> components = layout->keyToComponents(key);
    if (components.size() != 1) return "";
    BopomofoSyllable symbol(components[0]);
    if (symbol.hasToneMarker() || (symbol.hasConsonant() && joined.hasConsonant()) ||
        (symbol.hasMiddleVowel() && joined.hasMiddleVowel()) || (symbol.hasVowel() && joined.hasVowel())) {
      return "";
    }
    joined += symbol;
  }
  if (layout->keySequenceFromSyllable(joined) == symbols) return "";
  if (tone != ' ') joined += BopomofoSyllable(layout->keyToComponents(tone)[0]);
  std::string reading = joined.composedString();
  return dictionary_->hasUnigrams(reading) ? reading : "";
}

// Whether the keys end in symbols out of order and the tone that makes them one syllable.
bool ZhuyinComposer::endsReordered(const std::string& keys) const {
  for (size_t count = 2; count <= 3 && count < keys.size(); count++) {
    if (!reorderedReading(std::string_view(keys).substr(keys.size() - 1 - count, count), keys.back()).empty()) return true;
  }
  return false;
}

// The keys of the slots before the cursor that reparseActiveRun decodes again.
std::string ZhuyinComposer::activeRunKeys() const {
  size_t start = grid_.cursor();
  while (start > 0 && !meta_[start - 1].locked && !meta_[start - 1].rawKeys.empty()) start--;
  std::string keys;
  for (size_t s = start; s < grid_.cursor(); s++) keys += meta_[s].rawKeys;
  return keys;
}

std::optional<std::string> ZhuyinComposer::englishOf(const std::string& typed, char cap) const {
  return MixedWords::ResolveEnglish(
      typed, cap, mixedConfig_.mixedWords.get(),
      [this](const std::string& text) { return mixedConfig_.isEnglish && cachedIsEnglish(text); });
}

std::vector<std::string> ZhuyinComposer::zhuyinFallbackCandidates(const std::string& rawKeys,
                                                                   bool includeMultiSegment) const {
  if (rawKeys.empty()) return {};
  uint64_t learned = userChoices_ ? userChoices_->version() : 0;
  if (fallbackWords_ && fallbackWords_->keys == rawKeys && fallbackWords_->includeMultiSegment == includeMultiSegment &&
      fallbackWords_->learned == learned) {
    return fallbackWords_->words;
  }
  if (!fallback_) {
    fallback_ = std::make_unique<ZhuyinComposer>(lm_, bigram_, userModel_, LatticeDecoder::kContextWeight,
                                                 LatticeDecoder::kTrigramWeight, chars_, LatticeDecoder::kCharWeight,
                                                 nullptr, abbreviated_, omitTones_, fuzzy_, reading_.keyboardLayout());
    fallback_->setScratch(true);
  }
  ZhuyinComposer& temp = *fallback_;
  temp.clear();
  std::vector<std::string> out;
  if (temp.typeKeys(rawKeys)) {
    temp.endOpenSyllable();
    if (!temp.hasPendingReading() && !temp.segments_.empty() && (includeMultiSegment || temp.segments_.size() == 1)) {
      std::unordered_set<std::string> seen;
      auto push = [&](const std::string& s) {
        if (!s.empty() && seen.insert(s).second) out.push_back(s);
      };
      push(temp.text());
      for (const std::string& w : temp.candidates(temp.segments_.back(), false)) push(w);
    }
  }
  fallbackWords_ = FallbackWords{rawKeys, includeMultiSegment, learned, out};
  return out;
}

void ZhuyinComposer::applyMixedAlternatives(MixedSlot& slot, char cap) const {
  std::vector<std::string> deduped;
  std::unordered_set<std::string> seen;
  auto add = [&](const std::string& s) {
    if (!s.empty() && seen.insert(s).second) deduped.push_back(s);
  };
  for (const std::string& alt : slot.alternatives) add(alt);
  if (!slot.mergePrevWord.empty()) add(slot.mergePrevWord);
  if (!slot.splitSecondWord.empty()) add(slot.splitFirstWord + slot.splitSecondWord);
  if (slot.pureEnglish) {
    std::string typed = ReplaceSoftSpaces(slot.rawKeys);
    add(cap ? std::string(1, cap) + typed : typed);
  }
  slot.alternatives = std::move(deduped);
  if (!cap && slot.pureEnglish && userChoices_ && !slot.alternatives.empty()) {
    std::string key = "latin:" + LowercaseAscii(ReplaceSoftSpaces(slot.rawKeys));
    double best = 0.0;
    for (auto it = slot.alternatives.begin(); it != slot.alternatives.end(); ++it) {
      double boost = userChoices_->boost("", "", key, *it);
      if (boost > best) {
        best = boost;
        std::rotate(slot.alternatives.begin(), it, it + 1);
      }
    }
  }
  if (!slot.alternatives.empty()) {
    slot.candidateDisplay = slot.alternatives.front();
    slot.display = (cap && slot.candidateDisplay.size() > 1) ? slot.candidateDisplay.substr(1) : slot.candidateDisplay;
  }
}

void ZhuyinComposer::recordMixedChoice(const MixedSlot& slot, const std::string& chosen) const {
  if (!userChoices_ || !slot.pureEnglish || slot.hasLeadingCapital || slot.alternatives.empty()) return;
  std::string keys = ReplaceSoftSpaces(slot.rawKeys);
  std::string key = "latin:" + LowercaseAscii(keys);
  userChoices_->observe("", "", key, chosen, slot.alternatives.front());
}

enum class ZhuyinComposer::EdgeKind {
  kZhuyin,
  kZhuyinPhrase,
  kOpenZhuyin,
  kPunctuation,
  kNumber,
  kMixed,
  kEnglish,
  kEnglishSpace,
  kSkip,
};

struct ZhuyinComposer::Edge {
  size_t from = 0;
  size_t to = 0;
  EdgeKind kind = EdgeKind::kZhuyin;
  double score = 0.0;
  std::vector<std::string> readings;
  std::vector<std::string> subKeys;
  std::vector<bool> subToned;
  std::vector<bool> subOverwritten;
  bool toned = false;
  bool overwritten = false;
  bool hasTrailingSpace = false;
  bool spacePhrase = false;
  bool offerOnly = false;  // a runner-up only, never in the best path
  MixedSlot mixed;
};

// The keys reparseActiveRun reads again, and the lattice of what they can be.
struct ZhuyinComposer::KeyRun {
  std::string rawKeys;
  std::vector<bool> isDigit;  // of each key, whether it is shown as a number's
  std::vector<bool> isKept;   // and is one the user edited the number to, which may be a lone digit
  size_t runStart = 0;        // the run's first slot
  size_t N = 0;               // how many keys
  bool hasCap = false;
  bool ending = false;
  std::vector<Edge> edges;
  std::vector<Edge> singleZhuyin;
  std::vector<bool> hasSingleZhuyin;
  std::vector<int> reorderedAt;
  std::vector<size_t> reorderedFirst;  // the first key of the longest one that ends at a key
  std::vector<bool> canStartRun;       // where an English or MixedWord run can start
};

void ZhuyinComposer::addZhuyinEdges(KeyRun& run) const {
  auto& [rawKeys, isDigit, isKept, runStart, N, hasCap, ending, edges, singleZhuyin, hasSingleZhuyin, reorderedAt, reorderedFirst, canStartRun] = run;
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  auto bufStartsSyllable = [&](const BopomofoReadingBuffer& buf, char key) {
    BopomofoSyllable open = buf.syllable();
    if (!abbreviated_ && !dictionary_->hasUnigrams(open.composedString() + kAnyTone)) return false;
    BopomofoSyllable joined = layout->syllableFromKeySequence(layout->keySequenceFromSyllable(open) + key);
    if (joined.hasToneMarker()) return false;
    if (layout->keySequenceFromSyllable(joined) == layout->keySequenceFromSyllable(open) + key &&
        dictionary_->hasUnigrams(joined.composedString() + kAnyTone)) {
      return false;  // as startsSyllable
    }
    BopomofoSyllable typed = layout->syllableFromKeySequence(std::string(1, key));
    auto lastPlace = [](const BopomofoSyllable& s) {
      return s.hasVowel() ? 3 : s.hasMiddleVowel() ? 2 : s.hasConsonant() ? 1 : 0;
    };
    if (!abbreviated_ && !omitTones_ && lastPlace(typed) == lastPlace(open)) return false;
    if (lastPlace(typed) <= lastPlace(open)) return true;
    return !dictionary_->hasUnigrams(joined.composedString() + kAnyTone);
  };

  for (size_t i = 0; i < N; i++) {
    if (rawKeys[i] == kSoftSpace) {
      Edge e;
      e.from = i;
      e.to = i + 1;
      e.kind = EdgeKind::kEnglishSpace;
      e.score = -0.5;
      edges.push_back(std::move(e));
      continue;
    }
    if (isMixedPunctuation(rawKeys[i]) || (rawKeys[i] >= 'A' && rawKeys[i] <= 'Z')) {
      std::string reading;
      if (rawKeys[i] >= 'A' && rawKeys[i] <= 'Z') {
        reading = std::string(kLiteral) + rawKeys[i];
      } else {
        auto it = mixedPunctReadings_.find(rawKeys[i]);
        reading = it != mixedPunctReadings_.end() ? it->second : punctuationReading(rawKeys[i], false);
      }
      if (!reading.empty() && lm_->hasUnigrams(reading)) {
        Edge e;
        e.from = i;
        e.to = i + 1;
        e.kind = EdgeKind::kPunctuation;
        e.score = 0.0;
        e.toned = true;
        e.readings = {reading};
        e.subKeys = {rawKeys.substr(i, 1)};
        e.subToned = {true};
        e.subOverwritten = {false};
        edges.push_back(std::move(e));
        continue;
      }
    }
    BopomofoReadingBuffer buf(layout);
    size_t pos = i;
    bool toned = false;
    bool over = false;
    while (pos < N) {
      char c = rawKeys[pos];
      if (c == kSoftSpace) break;
      if (c == ' ') {
        if (buf.isEmpty()) break;
        pos++;
        toned = true;
        break;
      }
      if (!buf.isValidKey(c)) break;
      if (!buf.isEmpty() && bufStartsSyllable(buf, c)) break;
      BopomofoReadingBuffer prev = buf;
      bool tf = prev.isEmpty() && isToneKey(c);
      buf.combineKey(c);
      pos++;
      if (buf.hasToneMarker() && !buf.hasToneMarkerOnly()) {
        toned = true;
        over = over || tf;
        break;
      }
      if (ComponentCount(buf.syllable()) <= ComponentCount(prev.syllable()) || tf || buf.hasToneMarkerOnly()) {
        over = true;
      }
    }
    if (pos == i || buf.isEmpty() || buf.hasToneMarkerOnly()) {
      Edge skip;
      skip.from = i;
      skip.to = i + 1;
      skip.kind = EdgeKind::kSkip;
      skip.score = -25.0;
      edges.push_back(std::move(skip));
      continue;
    }
    std::string syl = buf.composedString();
    std::string reading;
    bool valid = false;
    bool resolvedToned = toned;
    if (toned) {
      reading = syl;
      valid = dictionary_->hasUnigrams(reading);
      if (!valid && syl.ends_with("ˊ")) {
        std::string tone3 = std::string(Reading::StripTone(syl)) + "ˇ";
        if (dictionary_->hasUnigrams(tone3)) {
          reading = std::move(tone3);
          valid = true;
          // 106 is a number rather than 板 for want of a ㄅㄢˊ.
          over = over || std::all_of(rawKeys.begin() + static_cast<std::ptrdiff_t>(i), rawKeys.begin() + static_cast<std::ptrdiff_t>(pos), IsNumberKey);
        }
      }
      if (!valid && syl.ends_with("˙") && (runStart > 0 || i > 0)) {
        std::string anyBase = std::string(Reading::StripTone(syl)) + kAnyTone;
        if (dictionary_->hasUnigrams(anyBase)) {
          reading = std::move(anyBase);
          resolvedToned = false;
          valid = true;
        }
      }
      if (!valid) {
        Edge skip;
        skip.from = i;
        skip.to = i + 1;
        skip.kind = EdgeKind::kSkip;
        skip.score = -25.0;
        edges.push_back(std::move(skip));
        continue;
      }
      Edge e;
      e.from = i;
      e.to = pos;
      e.kind = EdgeKind::kZhuyin;
      // 2045 then 2k7 is 2045的, not 20452 and a ㄜ˙ the dictionary lacks.
      bool lacksTone = !resolvedToned && i > 0 && IsNumberKey(rawKeys[i - 1]);
      e.score = over ? -6.0 : lacksTone ? (isToneKey(rawKeys[i - 1]) ? -0.5 : -12.0) : 0.04 * static_cast<double>(pos - i);
      e.toned = resolvedToned;
      e.overwritten = over;
      e.hasTrailingSpace = (rawKeys[pos - 1] == ' ');
      e.readings = {reading};
      e.subKeys = {rawKeys.substr(i, pos - i)};
      e.subToned = {resolvedToned};
      e.subOverwritten = {over};
      singleZhuyin[i] = e;
      hasSingleZhuyin[i] = true;
      edges.push_back(std::move(e));
    } else {
      reading = syl + kAnyTone;
      bool hasUni = dictionary_->hasUnigrams(reading);
      if (pos < N && !hasUni) {
        Edge skip;
        skip.from = i;
        skip.to = i + 1;
        skip.kind = EdgeKind::kSkip;
        skip.score = -25.0;
        edges.push_back(std::move(skip));
        continue;
      }
      bool isOpenEnd = (pos == N);
      Edge e;
      e.from = i;
      e.to = pos;
      e.kind = isOpenEnd ? EdgeKind::kOpenZhuyin : EdgeKind::kZhuyin;
      if (!over && (pos - i == 1 || hasUni)) {
        e.score = isOpenEnd ? -0.05 : (!abbreviated_ && !omitTones_) ? -12.0 : -2.5;
      } else {
        e.score = (over && hasUni) ? -12.0 : -20.0;
      }
      e.toned = false;
      e.overwritten = over;
      e.readings = {reading};
      e.subKeys = {rawKeys.substr(i, pos - i)};
      e.subToned = {false};
      e.subOverwritten = {over};
      if (pos - i == 1 || hasUni) {
        singleZhuyin[i] = e;
        hasSingleZhuyin[i] = true;
      }
      edges.push_back(std::move(e));
    }
  }

  // Where a key replaces the one in its place (neither 簡拼 nor 省略聲調), a syllable one key corrected (ㄏㄠ,
  // then ㄡ and the tone), as the reading buffer takes it, even through symbols that make no syllable (ㄐㄧㄞ
  // before ㄤ): the edge above marks it overwritten, as it does English's letters (hello).
  for (size_t i = 0; i < N && !abbreviated_ && !omitTones_; i++) {
    BopomofoReadingBuffer buf(layout);
    size_t pos = i;
    int replaced = 0;
    bool toned = false, repeated = false;
    for (; pos < N && !toned; pos++) {
      char c = rawKeys[pos];
      if (c == ' ' && !buf.isEmpty()) {
        toned = true;
        continue;
      }
      if (!buf.isValidKey(c) || (buf.isEmpty() && isToneKey(c))) break;
      BopomofoSyllable before = buf.syllable();
      buf.combineKey(c);
      toned = buf.hasToneMarker();
      repeated = repeated || (!toned && buf.syllable() == before);  // more keys than a fix
      if (!toned && ComponentCount(buf.syllable()) <= ComponentCount(before)) replaced++;
    }
    std::string reading = buf.composedString();
    if (!toned || replaced != 1 || repeated || !dictionary_->hasUnigrams(reading)) continue;
    Edge e;
    e.from = i;
    e.to = pos;
    e.kind = EdgeKind::kZhuyin;
    // Two digits are rather a number than the key they correct (1984, 10句).
    e.score = mixedConfig_.englishEnabled && IsNumberKey(rawKeys[i]) && IsNumberKey(rawKeys[i + 1]) ? -4.0 : -0.5;
    e.toned = e.overwritten = true;
    e.hasTrailingSpace = rawKeys[pos - 1] == ' ';
    e.readings = {reading};
    e.subKeys = {rawKeys.substr(i, pos - i)};
    e.subToned = {true};
    e.subOverwritten = {true};
    edges.push_back(std::move(e));
  }
}

void ZhuyinComposer::addPhraseEdges(KeyRun& run) const {
  auto& [rawKeys, isDigit, isKept, runStart, N, hasCap, ending, edges, singleZhuyin, hasSingleZhuyin, reorderedAt, reorderedFirst, canStartRun] = run;
  // Multi-syllable Zhuyin phrase edges (preserve dictionary phrases & abbreviated phrases like 我們/目前).
  for (size_t i = 0; i < N; i++) {
    if (!hasSingleZhuyin[i]) continue;
    std::string cleanJoined;
    std::vector<std::string> readings;
    std::vector<std::string> subKeys;
    std::vector<bool> subToned;
    std::vector<bool> subOver;
    bool allCleanToned = true;
    bool anyOver = false;
    bool anyUntoned = false;
    size_t cur = i;
    for (int len = 1; len <= 4 && cur < N && hasSingleZhuyin[cur]; len++) {
      const Edge& se = singleZhuyin[cur];
      readings.push_back(se.readings[0]);
      subKeys.push_back(se.subKeys[0]);
      subToned.push_back(se.toned);
      subOver.push_back(se.overwritten);
      if (!se.toned || se.overwritten) allCleanToned = false;
      if (se.overwritten) anyOver = true;
      if (!se.toned) anyUntoned = true;
      cleanJoined += (len > 1 ? std::string(1, kSeparator) : "") + se.readings[0];
      cur = se.to;
      if (len >= 2) {
        if (allCleanToned && dictionary_->hasUnigrams(cleanJoined)) {
          Edge pe;
          pe.from = i;
          pe.to = cur;
          pe.kind = EdgeKind::kZhuyinPhrase;
          pe.score = 0.5 * static_cast<double>(len - 1) + 0.04 * static_cast<double>(cur - i);
          pe.toned = true;
          pe.hasTrailingSpace = se.hasTrailingSpace;
          pe.readings = readings;
          pe.subKeys = subKeys;
          pe.subToned = subToned;
          pe.subOverwritten = subOver;
          edges.push_back(std::move(pe));
        } else if ((abbreviated_ || omitTones_) && !anyOver && anyUntoned && len <= 3) {
          auto u = dictionary_->getUnigrams(cleanJoined);
          if (!u.empty()) {
            Edge pe;
            pe.from = i;
            pe.to = cur;
            pe.kind = EdgeKind::kZhuyinPhrase;
            pe.score = u.front().score() >= -4.1 ? -0.05 : -1.8;
            pe.toned = false;
            pe.hasTrailingSpace = se.hasTrailingSpace;
            pe.readings = readings;
            pe.subKeys = subKeys;
            pe.subToned = subToned;
            pe.subOverwritten = subOver;
            edges.push_back(std::move(pe));
          }
        }
      }
    }
  }
}

void ZhuyinComposer::addReorderedEdges(KeyRun& run) const {
  auto& [rawKeys, isDigit, isKept, runStart, N, hasCap, ending, edges, singleZhuyin, hasSingleZhuyin, reorderedAt, reorderedFirst, canStartRun] = run;
  // Symbols typed out of order before a tone (ㄠㄧㄅ then ˇ), one syllable as without English.
  for (size_t to = 3; to <= N; to++) {
    for (size_t count = 2; count <= 3 && count < to; count++) {
      size_t from = to - 1 - count;
      if (isKept[from] && isKept[from + 1]) continue;  // 10 the user edited, then u4, is no 變
      std::string reading = reorderedReading(std::string_view(rawKeys).substr(from, count), rawKeys[to - 1]);
      if (reading.empty()) continue;
      Edge e;
      e.from = from;
      e.to = to;
      e.kind = EdgeKind::kZhuyin;
      // Below a mixed word's, as p and 圖 (P圖) are also ㄣㄊㄨˊ out of order; above English cut short.
      e.score = -0.35 + 0.04 * static_cast<double>(to - from);
      e.toned = true;
      e.hasTrailingSpace = rawKeys[to - 1] == ' ';
      e.readings = {reading};
      e.subKeys = {rawKeys.substr(from, to - from)};
      e.subToned = {true};
      e.subOverwritten = {false};
      reorderedAt[from] = static_cast<int>(edges.size());
      reorderedFirst[to] = std::min(reorderedFirst[to], from);
      edges.push_back(std::move(e));
    }
  }
}

void ZhuyinComposer::addNumberEdges(KeyRun& run) const {
  auto& [rawKeys, isDigit, isKept, runStart, N, hasCap, ending, edges, singleZhuyin, hasSingleZhuyin, reorderedAt, reorderedFirst, canStartRun] = run;
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  // Numbers: two digits or more, with points between them (2026, 3.14, 192.168.1.1). Their keys are Zhuyin's too, so
  // words they spell with their tones stay Zhuyin (284 is 大), and with 簡拼 or 省略聲調 any syllables they spell.
  if (mixedConfig_.englishEnabled) {
    std::vector<bool> endsNumber(N + 1, false);
    // Digits alone are one number: 5678, not 值78, which 5678元 may be.
    bool onlyDigits = runStart == 0 && !abbreviated_ && !omitTones_ && std::all_of(rawKeys.begin(), rawKeys.end(), IsNumberKey);
    for (size_t i = 0; i < N; i++) {
      if (!canStartRun[i] || !IsNumberKey(rawKeys[i]) || rawKeys[i] == '.' || (i == 0 && hasCap) || (i > 0 && isKept[i - 1])) continue;
      if (i > 0 && onlyDigits) continue;
      // 20400 is no 但 with 00 after it, nor 薪水56000 值 with 000; 請打02 has a number after 打.
      size_t first = i;
      bool insideNumber = false;
      while (first > 0 && IsNumberKey(rawKeys[first - 1])) insideNumber = canStartRun[--first] || insideNumber;
      if (rawKeys[i] == '0' && i + 1 < N && rawKeys[i + 1] != '.' &&
          ((first < i && canStartRun[first]) || (insideNumber && rawKeys[i + 1] == '0'))) continue;
      size_t digits = 0;
      for (size_t j = i + 1; j <= N && IsNumberKey(rawKeys[j - 1]); j++) {
        bool point = rawKeys[j - 1] == '.';
        if (point && rawKeys[j - 2] == '.') break;
        if (!point) digits++;
        // A point no reading takes (IBM's is a tone, 倚天 has no ㄔ˙) waits for the digit after it.
        bool lastPoint = point && j == N;
        bool lone = isKept[j - 1] || (isDigit[j - 1] && !reading_.isValidKey(rawKeys[j - 1]));  // startsNumber's
        if (!lastPoint && ((point && !isDigit[j - 1]) || (digits < 2 && !lone))) continue;
        // The number takes every digit there is but those of a syllable with other keys after it (12 then 2u03: 12點).
        const Edge* next = j < N && hasSingleZhuyin[j] && singleZhuyin[j].toned && !singleZhuyin[j].overwritten ? &singleZhuyin[j] : nullptr;
        bool openPoint = j < N && rawKeys[j] == '.' && (j + 1 == N || !std::isdigit(static_cast<unsigned char>(rawKeys[j + 1])));  // ㄡ until a digit follows
        // 倚天's 5場 and 56場 are typed 5.03 and 56.03: before 場, digits that are no Zhuyin keys are the count.
        bool event = next && next->readings[0] == "ㄔㄤˇ" && (next->to == N || !IsNumberKey(rawKeys[next->to])) &&
                     std::none_of(rawKeys.begin() + static_cast<std::ptrdiff_t>(i), rawKeys.begin() + static_cast<std::ptrdiff_t>(j),
                                  [&](char key) { return reading_.isValidKey(key); });
        if (j < N && IsNumberKey(rawKeys[j]) && !openPoint && !event &&
            (!next || rawKeys.find_first_not_of("0123456789.", j) >= next->to)) continue;
        // The last key may only have begun a syllable (102, then l3: 半島).
        bool zhuyin = (abbreviated_ || omitTones_) && !isKept[i] &&
                      (spellsSyllables(rawKeys.substr(i), j - i) ||
                       (j == N && j - i > 2 && layout->syllableFromKeySequence(rawKeys.substr(j - 1)).hasConsonant() &&
                        spellsSyllables(rawKeys.substr(i, j - i - 1), j - i - 1)));
        // 萬 and 億 leave the number its last digit: 125萬, not 12賺; 112億, not 11地.
        bool unit = next && (next->readings[0] == "ㄨㄢˋ" || next->readings[0] == "ㄧˋ");
        // An hour is followed by 點, whatever words the rest makes: 12點前, not 122眼前.
        bool hour = next && j - i == 2 && next->readings[0] == "ㄉㄧㄢˇ";
        Edge number;
        number.from = i;
        number.to = j;
        number.kind = EdgeKind::kNumber;
        // Below several syllables with their tones, out of order too (924014 is 代辦), above any without.
        number.score = zhuyin ? -13.0 : hour ? -0.7 : unit ? -1.9 : lastPoint ? -2.1 : -2.0;
        number.mixed.rawKeys = rawKeys.substr(i, j - i);
        number.mixed.pureEnglish = true;
        applyMixedAlternatives(number.mixed, 0);
        if (j < N && rawKeys[j] != ' ' && !zhuyin) canStartRun[j] = true;
        endsNumber[j] = true;
        edges.push_back(std::move(number));
      }
    }
    for (Edge& e : edges) {
      if (e.subKeys.empty()) continue;
      const std::string& keys = e.subKeys[0];
      bool coversKept = false;  // a syllable all of digits the user made the number
      auto from = isKept.begin() + static_cast<std::ptrdiff_t>(e.from);
      for (const std::string& syllable : e.subKeys) {
        auto to = from + static_cast<std::ptrdiff_t>(syllable.size());
        coversKept = coversKept || std::find(from, to, false) == to;
        from = to;
      }
      bool doubled = e.toned && keys[0] == keys[1];  // 22k7 is 的, its first key typed twice
      if (coversKept || (e.overwritten && isDigit[e.from] && !doubled)) {
        e.score = -25.0;  // digits shown as a number are not replaced by the keys after them (100 then kg)
      } else if (e.kind == EdgeKind::kZhuyinPhrase && e.readings.size() == 2 && e.readings[1] == "ㄉㄜ˙" && endsNumber[e.from]) {
        e.score -= 0.5;  // 的 follows anything, so 演的 is no sign of a number before it: 125點的, not 1252演的
      } else if (ending && e.kind == EdgeKind::kOpenZhuyin && std::all_of(keys.begin(), keys.end(), IsNumberKey)) {
        e.score = std::min(e.score, -12.0);  // the composition ends without its tone: 20 is no ㄉㄢ
      }
    }
  }
}

// Digits immediately following an English word (user123, iphone16, pass3, gpt4) or an English word
// plus dot (test.123 before @ in test.123@gmail.com). Valid toned Zhuyin (line284 -> LINE大) still outscores -2.0.
void ZhuyinComposer::addTrailingNumberEdges(KeyRun& run, const std::vector<bool>& englishEnds) const {
  if (!mixedConfig_.englishEnabled) return;
  const std::string& rawKeys = run.rawKeys;
  const size_t N = run.N;
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  for (size_t k = 1; k < N; k++) {
    if (!englishEnds[k]) continue;
    size_t i = k;
    if (rawKeys[k] == '.' && k + 1 < N && IsNumberKey(rawKeys[k + 1]) && rawKeys[k + 1] != '.') {
      i = k + 1;
    } else if (run.canStartRun[k] || !IsNumberKey(rawKeys[k]) || rawKeys[k] == '.') {
      continue;
    }
    size_t digits = 0;
    for (size_t j = i + 1; j <= N && IsNumberKey(rawKeys[j - 1]); j++) {
      bool point = rawKeys[j - 1] == '.';
      if (point && rawKeys[j - 2] == '.') break;
      if (!point) digits++;
      bool lastPoint = point && j == N;
      bool loneToneDigit = digits == 1 && !point && isToneKey(rawKeys[i]);
      if (!lastPoint && (point || (digits < 2 && !loneToneDigit))) continue;
      if (j < N && IsNumberKey(rawKeys[j])) {
        const Edge* next = run.hasSingleZhuyin[j] && run.singleZhuyin[j].toned && !run.singleZhuyin[j].overwritten
                               ? &run.singleZhuyin[j]
                               : nullptr;
        bool openPoint = rawKeys[j] == '.' && (j + 1 == N || !std::isdigit(static_cast<unsigned char>(rawKeys[j + 1])));
        if (!openPoint && (!next || rawKeys.find_first_not_of("0123456789.", j) >= next->to)) continue;
      }
      bool zhuyin = (abbreviated_ || omitTones_) &&
                    (spellsSyllables(rawKeys.substr(i), j - i) ||
                     (j == N && j - i > 2 && layout->syllableFromKeySequence(rawKeys.substr(j - 1)).hasConsonant() &&
                      spellsSyllables(rawKeys.substr(i, j - i - 1), j - i - 1)));
      Edge number;
      number.from = i;
      number.to = j;
      number.kind = EdgeKind::kNumber;
      number.score = zhuyin ? -13.0 : lastPoint ? -2.1 : -2.0;
      number.mixed.rawKeys = rawKeys.substr(i, j - i);
      number.mixed.pureEnglish = true;
      applyMixedAlternatives(number.mixed, 0);
      run.edges.push_back(std::move(number));
    }
  }
}

void ZhuyinComposer::addMixedWordEdges(KeyRun& run) const {
  auto& [rawKeys, isDigit, isKept, runStart, N, hasCap, ending, edges, singleZhuyin, hasSingleZhuyin, reorderedAt, reorderedFirst, canStartRun] = run;
  // MixedWord edges: prefix + 1..4 clean toned Zhuyin syllables (e.g. cp+ㄓˊ -> CP值, 3c+ㄔㄢˇ-ㄆㄧㄣˇ -> 3C產品).
  if (mixedConfig_.mixedWords) {
    for (size_t i = 0; i < N; i++) {
      if (!canStartRun[i] || rawKeys[i] == kSoftSpace) continue;
      char cap = (i == 0 && hasCap) ? leadingCapital_ : 0;
      size_t firstSplit = cap ? i : i + 1;
      for (size_t split = firstSplit; split < N && split - i <= 12; split++) {
        if (split > i && !std::isalnum(static_cast<unsigned char>(rawKeys[split - 1]))) break;
        std::string rawPrefix = rawKeys.substr(i, split - i);
        std::string prefix = cap ? static_cast<char>(std::tolower(static_cast<unsigned char>(cap))) + rawPrefix : rawPrefix;
        if (!mixedConfig_.mixedWords->hasPrefix(prefix)) continue;
        std::string reading;
        size_t cur = split;
        for (int len = 1; len <= 4 && cur < N; len++) {
          // A syllable in order, or out of order (USB then ㄧㄒㄢˋ is USB線) unless the letter before it
          // is one of its symbols too (c then ㄟㄨˋ is ㄏㄨㄟˋ, not C位).
          bool inOrder = hasSingleZhuyin[cur] && singleZhuyin[cur].toned && !singleZhuyin[cur].overwritten;
          if (!inOrder && (reorderedAt[cur] < 0 || reorderedFirst[edges[static_cast<size_t>(reorderedAt[cur])].to] < cur)) break;
          const Edge& se = inOrder ? singleZhuyin[cur] : edges[static_cast<size_t>(reorderedAt[cur])];
          std::string syl = se.readings[0];
          if (!syl.empty() && syl.back() == kAnyTone) break;
          reading += (len > 1 ? std::string(1, kSeparator) : "") + syl;
          cur = se.to;
          std::vector<std::string> matches = mixedConfig_.mixedWords->matches(prefix, reading);
          if (!matches.empty()) {
            bool prefixIsBrand = mixedConfig_.mixedWords->officialCase(prefix).has_value();
            bool prefixIsEngWord = prefixIsBrand || (rawPrefix.size() >= 3 && englishOf(rawPrefix, cap).has_value());
            Edge me;
            me.from = i;
            me.to = cur;
            me.kind = EdgeKind::kMixed;
            me.score = (cap != 0 ? 0.6 : -0.3) + (prefixIsBrand ? 0.25 : 0.0) +
                       (prefixIsEngWord ? 0.45 : 0.0) + (len >= 2 ? 0.9 : 0.0) +
                       0.04 * static_cast<double>(cur - i);
            me.mixed.rawKeys = rawKeys.substr(i, cur - i);
            me.mixed.pureEnglish = false;
            me.mixed.hasLeadingCapital = (cap != 0);
            for (std::string m : matches) {
              if (cap && !m.empty() && std::isalpha(static_cast<unsigned char>(m[0]))) m[0] = cap;
              me.mixed.alternatives.push_back(std::move(m));
            }
            applyMixedAlternatives(me.mixed, cap);
            canStartRun[cur] = true;
            edges.push_back(std::move(me));
          }
        }
      }
    }
  }
}

// #88: '-' is also ㄦ. Require English on both sides except at the live end of the run.
bool ZhuyinComposer::hyphenatedEnglish(const std::string& word, bool live) const {
  if (word.front() == '-' || word.find("--") != std::string::npos) return false;
  if (mixedConfig_.mixedWords) {
    std::string compact = word;
    std::erase(compact, '-');
    auto canonical = mixedConfig_.mixedWords->officialCase(compact);
    if (canonical && LowercaseAscii(*canonical) == word) return true;  // yt-dlp, Type-C
  }
  // A single initial (e-mail, x-ray) needs a complete word after it before it can outweigh ㄦ.
  bool initial = word[1] == '-' && word[0] >= 'a' && word[0] <= 'z';
  bool hasWord = false;
  bool acronym = false;
  for (size_t start = initial ? 2 : 0;;) {
    size_t end = word.find('-', start);
    std::string part = word.substr(start, end - start);
    if (!part.empty() && part.find_first_not_of("0123456789") == std::string::npos) {
      // Keep ㄦ's single tone key after ordinary words (hello-6), but allow GPT-4.
      if (part.size() == 1 && isToneKey(part[0]) && hasWord && !acronym) return false;
      if (end == std::string::npos) return hasWord;
      acronym = false;
      start = end + 1;
      continue;
    }
    auto resolved = englishOf(part, 0);
    if (!resolved) {
      return live && hasWord && end == std::string::npos &&
             part.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos;
    }
    hasWord = true;
    acronym = resolved->find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == std::string::npos;
    if (end == std::string::npos) return true;
    start = end + 1;
  }
}

// Whether [from, to) can be tiled purely by clean toned Zhuyin syllables (including reordered ones).
bool ZhuyinComposer::isCleanZhuyinSpan(const KeyRun& run, size_t from, size_t to) const {
  if (from >= to || to > run.N) return false;
  std::vector<bool> reach(to - from + 1, false);
  reach[0] = true;
  for (size_t p = from; p < to; ++p) {
    if (!reach[p - from]) continue;
    if (run.hasSingleZhuyin[p]) {
      const Edge& se = run.singleZhuyin[p];
      if (se.toned && !se.overwritten && se.to <= to) reach[se.to - from] = true;
    }
    if (run.reorderedAt[p] >= 0) {
      const Edge& re = run.edges[static_cast<size_t>(run.reorderedAt[p])];
      if (re.to <= to) reach[re.to - from] = true;
    }
  }
  return reach[to - from];
}

// Whether `token` is a single open Zhuyin syllable with at most one key correction (e.g. hmji before Space -> 磋,
// zso before 3 -> 餒, cl. before 4 -> 後). Must stay open Zhuyin rather than becoming an unknown-Latin fallback.
bool ZhuyinComposer::isSingleCorrectedOpen(std::string_view token) const {
  if (token.empty() || token.size() > 4) return false;
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  BopomofoReadingBuffer buf(layout);
  int replaced = 0;
  for (char c : token) {
    if (!buf.isValidKey(c) || isToneKey(c)) return false;
    BopomofoSyllable before = buf.syllable();
    buf.combineKey(c);
    if (buf.hasToneMarker()) return false;
    if (ComponentCount(buf.syllable()) <= ComponentCount(before)) {
      if (buf.syllable() == before || ++replaced > 1) return false;
    }
  }
  return !buf.isEmpty() && dictionary_->hasUnigrams(buf.composedString() + kAnyTone);
}

// Whether `token` can be tiled purely by non-overwritten, non-skipped Zhuyin syllables (including untoned ones
// like rupwu0 for 今天 when 1st-tone Space was omitted, or sucl for 你好).
bool ZhuyinComposer::spellsCleanZhuyin(std::string_view token) const {
  const BopomofoKeyboardLayout* layout = reading_.keyboardLayout();
  const size_t n = token.size();
  std::vector<bool> reach(n + 1, false);
  reach[0] = true;
  for (size_t i = 0; i < n; ++i) {
    if (!reach[i]) continue;
    BopomofoReadingBuffer buf(layout);
    for (size_t pos = i; pos < n && pos - i < 4; ++pos) {
      char c = token[pos];
      if (!buf.isValidKey(c)) break;
      if (buf.isEmpty() && isToneKey(c)) break;
      BopomofoSyllable before = buf.syllable();
      buf.combineKey(c);
      if (buf.hasToneMarker()) {
        if (dictionary_->hasUnigrams(buf.composedString())) reach[pos + 1] = true;
        break;
      }
      if (ComponentCount(buf.syllable()) <= ComponentCount(before)) break;
      if (pos + 1 - i >= 2 && dictionary_->hasUnigrams(buf.composedString() + kAnyTone)) {
        reach[pos + 1] = true;
      }
    }
  }
  return reach[n];
}

// Keeps unknown initials (#103) and clearly non-Zhuyin alphanumeric runs (snowlinouo, rtx5090, asdf1234)
// as literal English in toned mode, below all valid Zhuyin/correction/number scores (-4.0) and above
// broken/skipped Zhuyin (-12 to -25).
void ZhuyinComposer::addInitialsEdge(KeyRun& run, size_t i) const {
  const std::string& rawKeys = run.rawKeys;
  const size_t N = run.N;
  if (N - i < 4 || !(i == 0 || rawKeys[i - 1] == kSoftSpace || isToneKey(rawKeys[i - 1]))) return;
  size_t end = rawKeys.find(kSoftSpace, i);
  if (end == std::string::npos) end = N;
  std::string token = rawKeys.substr(i, end - i);
  if (token.size() >= 4 && consecutiveInitials(token) &&
      (token.size() > 32 || !englishOf(token, 0))) {
    Edge literal;
    literal.from = i;
    literal.to = end;
    literal.kind = EdgeKind::kEnglish;
    literal.score = 0.0;
    literal.mixed.rawKeys = token;
    literal.mixed.pureEnglish = true;
    literal.mixed.alternatives.push_back(token);
    applyMixedAlternatives(literal.mixed, 0);
    run.edges.push_back(std::move(literal));
  }
}

void ZhuyinComposer::addUnknownLatinEdges(KeyRun& run, size_t i) const {
  if (abbreviated_ || omitTones_ || !mixedConfig_.englishEnabled) return;
  // Never swallow a leading clean toned Zhuyin syllable (e.g. fm4 in 去K書): canStartRun already starts after it.
  if (run.hasSingleZhuyin[i] && run.singleZhuyin[i].toned && !run.singleZhuyin[i].overwritten) return;
  const std::string& rawKeys = run.rawKeys;
  const size_t N = run.N;
  if (N - i < 4) return;
  size_t end = i;
  while (end < N && end - i < 64 &&
         ((rawKeys[end] >= 'a' && rawKeys[end] <= 'z') || (rawKeys[end] >= '0' && rawKeys[end] <= '9'))) {
    ++end;
  }
  if (end - i < 4) return;
  char cap = (i == 0 && run.hasCap) ? leadingCapital_ : 0;
  for (size_t j = i + 4; j <= end; ++j) {
    bool atBoundary = j == end || (run.hasSingleZhuyin[j] && run.singleZhuyin[j].toned && !run.singleZhuyin[j].overwritten);
    if (!atBoundary) continue;
    std::string sub = rawKeys.substr(i, j - i);
    bool hasLetter = std::any_of(sub.begin(), sub.end(), [](char c) { return c >= 'a' && c <= 'z'; });
    if (!hasLetter) continue;
    if (!cap && consecutiveInitials(sub)) continue;  // handled by addInitialsEdge at score 0.0
    if (sub.size() <= 32 && englishOf(sub, cap)) continue;
    if (!cap && (isSingleCorrectedOpen(sub) || spellsCleanZhuyin(sub))) continue;
    Edge literal;
    literal.from = i;
    literal.to = j;
    literal.kind = EdgeKind::kEnglish;
    literal.score = -8.0;
    literal.mixed.rawKeys = sub;
    literal.mixed.pureEnglish = true;
    literal.mixed.hasLeadingCapital = (cap != 0);
    literal.mixed.fallback = true;
    literal.mixed.alternatives.push_back(cap ? std::string(1, cap) + sub : sub);
    applyMixedAlternatives(literal.mixed, cap);
    run.edges.push_back(std::move(literal));
  }
}

// Complete email (local@domain.tld with any IANA TLD) or live email prefix while typing (snowlinouo@gmail.).
void ZhuyinComposer::addEmailEdge(KeyRun& run, size_t i, size_t j, const std::string& slice, char cap) const {
  auto endsCleanZhuyinAt = [&](size_t pos) {
    return std::any_of(run.edges.begin(), run.edges.end(), [&](const Edge& e) {
      return (e.kind == EdgeKind::kZhuyin || e.kind == EdgeKind::kZhuyinPhrase) && e.toned && !e.overwritten &&
             e.to == pos;
    });
  };
  if (i > 0 && (run.rawKeys[i - 1] == '_' || run.rawKeys[i - 1] == '+') && !endsCleanZhuyinAt(i - 1)) return;
  std::string displayFull = cap ? std::string(1, cap) + slice : slice;
  size_t at = displayFull.find('@');
  if (at == std::string::npos || at == 0 || displayFull.find('@', at + 1) != std::string::npos) return;
  std::string_view local = std::string_view(displayFull).substr(0, at);
  std::string_view domain = std::string_view(displayFull).substr(at + 1);
  if (!IsValidEmailLocal(local)) return;
  size_t localEndInRun = i + at - (cap ? 1 : 0);
  bool complete = !domain.empty() && DomainOf(LowercaseAscii(std::string(domain))) != DomainEnding::kNone;
  if (!complete) {
    if (j != run.N || !IsValidDomainPrefix(domain)) return;
    if (cap == 0 && isCleanZhuyinSpan(run, i, localEndInRun) && domain.find('.') == std::string_view::npos) return;
    if (!domain.empty() && domain.find('.') == std::string_view::npos &&
        isCleanZhuyinSpan(run, localEndInRun + 1, j)) return;
  }
  Edge ee;
  ee.from = i;
  ee.to = j;
  ee.kind = EdgeKind::kEnglish;
  // Base sits above any <local> + ＠ + <domain> split while cancelling out against preceding Chinese.
  ee.score = (complete ? (cap ? 1.25 : 1.20) : (cap ? 0.95 : 0.90)) +
             0.03 * static_cast<double>(std::min<size_t>(j - i, 12));
  ee.mixed.rawKeys = slice;
  ee.mixed.pureEnglish = true;
  ee.mixed.hasLeadingCapital = (cap != 0);
  ee.mixed.alternatives.push_back(std::move(displayFull));
  applyMixedAlternatives(ee.mixed, cap);
  run.edges.push_back(std::move(ee));
}

// Underscore-joined identifier (john_doe, user_123, snake_case) while leaving Chinese 我—你 untouched.
void ZhuyinComposer::addIdentifierEdge(KeyRun& run, size_t i, size_t j, const std::string& slice, char cap) const {
  if (i > 0 && run.rawKeys[i - 1] == '_') {
    bool afterCleanZhuyin = std::any_of(run.edges.begin(), run.edges.end(), [&](const Edge& e) {
      return (e.kind == EdgeKind::kZhuyin || e.kind == EdgeKind::kZhuyinPhrase) && e.toned && !e.overwritten &&
             e.to == i - 1;
    });
    if (!afterCleanZhuyin) return;
  }
  std::string displayFull = cap ? std::string(1, cap) + slice : slice;
  if (displayFull.empty() || !std::isalnum(static_cast<unsigned char>(displayFull.front()))) return;
  if (j < run.N && !std::isalnum(static_cast<unsigned char>(displayFull.back()))) return;
  size_t firstUs = slice.find('_');
  size_t lastUs = slice.rfind('_');
  if (firstUs == std::string::npos) return;
  if (cap == 0 && firstUs > 0 && isCleanZhuyinSpan(run, i, i + firstUs)) return;
  if (i + lastUs + 1 < j && isCleanZhuyinSpan(run, i + lastUs + 1, j)) return;
  Edge ee;
  ee.from = i;
  ee.to = j;
  ee.kind = EdgeKind::kEnglish;
  // Base sits above any <word> + — + <word> split (e.g. john—doe, GitHub—GitLab).
  ee.score = (cap ? 0.95 : 0.90) + 0.03 * static_cast<double>(std::min<size_t>(j - i, 12));
  ee.mixed.rawKeys = slice;
  ee.mixed.pureEnglish = true;
  ee.mixed.hasLeadingCapital = (cap != 0);
  ee.mixed.alternatives.push_back(std::move(displayFull));
  applyMixedAlternatives(ee.mixed, cap);
  run.edges.push_back(std::move(ee));
}

// Alphanumeric token with an internal uppercase letter (MyPassWord, AbCd123, aBc, SnowLin).
void ZhuyinComposer::addMixedCaseEdge(KeyRun& run, size_t i, size_t j, const std::string& slice, char cap) const {
  std::string displayFull = cap ? std::string(1, cap) + slice : slice;
  size_t lastUpper = displayFull.find_last_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
  bool knownTail = false;
  if (lastUpper != std::string::npos && displayFull.size() - lastUpper >= 2 && displayFull.size() - lastUpper <= 32) {
    knownTail = englishOf(LowercaseAscii(displayFull.substr(lastUpper)), 0).has_value();
  }
  Edge ee;
  ee.from = i;
  ee.to = j;
  ee.kind = EdgeKind::kEnglish;
  // Base sits above any split across the uppercase letter; a known trailing camelCase word (MyPass)
  // keeps its final letter from being stolen by a following Zhuyin syllable (MyPass我 vs MyPas橠).
  ee.score = (cap ? 0.95 : 0.90) + (knownTail ? 0.05 : 0.0) +
             0.03 * static_cast<double>(std::min<size_t>(j - i, 12));
  ee.mixed.rawKeys = slice;
  ee.mixed.pureEnglish = true;
  ee.mixed.hasLeadingCapital = (cap != 0);
  ee.mixed.alternatives.push_back(std::move(displayFull));
  applyMixedAlternatives(ee.mixed, cap);
  run.edges.push_back(std::move(ee));
}

// An address (example.com) or hyphenated words (yt-dlp) from key i up to key j.
void ZhuyinComposer::addPunctuatedEdge(KeyRun& run, size_t i, size_t j, const std::string& typed, char cap) const {
  const std::string slice = run.rawKeys.substr(i, j - i), full = LeadingLowercase(cap) + typed;
  DomainEnding ending = DomainOf(full);
  // The whole composition a period and a top-level domain (.com), as when a domain already sent
  // goes on, is offered.
  if (ending == DomainEnding::kNone && run.runStart == 0 && i == 0 && j == run.N && full.front() == '.' &&
      (TopLevelDomainOf(std::string_view(full).substr(1)) != DomainEnding::kNone ||
       std::find(std::begin(kCompoundSuffixes), std::end(kCompoundSuffixes), full) != std::end(kCompoundSuffixes))) {
    ending = DomainEnding::kOther;
  }
  bool compound = typed.find_first_of(". ") == std::string::npos && hyphenatedEnglish(full, j == run.N);
  if (!compound && ending == DomainEnding::kNone) return;
  // Typed without tones, keys that are Zhuyin syllables all through are Chinese (g.hk is 手冊,
  // ut.ai50 一籌莫展) unless a label is an English word of four letters or more (jig is 我手); the domain then stays a
  // runner-up.
  bool zhuyin = !compound && (abbreviated_ || omitTones_) && !cap && spellsSyllables(run.rawKeys.substr(i), j - i);
  for (size_t start = 0; zhuyin;) {
    size_t end = full.find_first_of(".-", start);
    if (end == std::string::npos) break;  // the top-level domain
    if (end - start >= 4 && englishOf(full.substr(start, end - start), 0)) zhuyin = false;
    start = end + 1;
  }
  // As typed, not a brand's case (github.com).
  Edge de;
  de.from = i;
  de.to = j;
  de.kind = EdgeKind::kEnglish;
  de.score = zhuyin ? -13.0 : (cap ? 0.35 : 0.05) + 0.03 * static_cast<double>(std::min<size_t>(j - i, 12));
  // Keep a branded prefix (GPT) from outscoring the complete model name (GPT-4).
  if (compound && (full.back() == '-' || (full.back() >= '0' && full.back() <= '9')) && mixedConfig_.mixedWords &&
      mixedConfig_.mixedWords->officialCase(full.substr(0, full.find('-')))) {
    de.score += 0.30;
  }
  de.offerOnly = ending == DomainEnding::kOther;
  de.mixed.rawKeys = slice;
  de.mixed.pureEnglish = true;
  de.mixed.hasLeadingCapital = (cap != 0);
  applyMixedAlternatives(de.mixed, cap);
  run.edges.push_back(std::move(de));
}

// A word, a brand or a phrase of them from key i up to key j.
void ZhuyinComposer::addWordEdge(KeyRun& run, size_t i, size_t j, const std::string& typed, char cap) const {
  const auto& [rawKeys, isDigit, isKept, runStart, N, hasCap, ending, edges, singleZhuyin, hasSingleZhuyin, reorderedAt, reorderedFirst, canStartRun] = run;
  const std::string slice = rawKeys.substr(i, j - i), full = LeadingLowercase(cap) + typed;
  const bool hasSoft = slice.find(kSoftSpace) != std::string::npos;
  // Keys that spell Zhuyin stay Zhuyin, unless typing goes on with neither a tone nor Space after them:
  // with tones typed, no toneless syllable sits mid-sentence (AI then 課, Go then 寫).
  bool goesOnToneless = !abbreviated_ && !omitTones_ && !cap && j < N && rawKeys[j] != ' ' &&
                        rawKeys[j] != kSoftSpace && !isToneKey(rawKeys[j]);
  if (isZhuyinOnly(full) && !goesOnToneless) return;

  // If soft space separates words, require each word after soft space to have length >= 2.
  if (hasSoft) {
    bool shortWord = false;
    for (size_t ws = 0; ws <= typed.size();) {
      size_t we = typed.find(' ', ws);
      if (we == std::string::npos) we = typed.size();
      if (we - ws < 2) {
        shortWord = true;
        break;
      }
      ws = we + 1;
    }
    if (shortWord) return;
  }

  std::optional<std::string> eng = englishOf(typed, cap);
  bool isBrand = mixedConfig_.mixedWords && mixedConfig_.mixedWords->officialCase(full).has_value();
  // Soft-space joined words keep each one's case (hello GitHub), and a brand among them makes the phrase
  // one, so it is not split around the space (GitHub Copilot, not GitHubCopilot).
  if (hasSoft && !cap && !isBrand) {
    std::string assembled;
    bool allWords = true, anyBrand = false;
    for (size_t ws = 0; ws <= typed.size();) {
      size_t we = typed.find(' ', ws);
      if (we == std::string::npos) we = typed.size();
      std::string tok = typed.substr(ws, we - ws);
      std::optional<std::string> w = englishOf(tok, 0);
      if (!w) {
        allWords = false;
        break;
      }
      anyBrand = anyBrand || (mixedConfig_.mixedWords && mixedConfig_.mixedWords->officialCase(tok).has_value());
      if (!assembled.empty()) assembled += ' ';
      assembled += *w;
      ws = we + 1;
    }
    if (allWords && !assembled.empty()) {
      eng = std::move(assembled);
      isBrand = anyBrand;
    }
  }
  if (!eng) return;

  // Check if this is a real-space multi-word phrase whose first word is a space-closed Zhuyin syllable,
  // in order or not (mv then Space is ㄒㄩ).
  size_t firstSpace = slice.find(' ');
  bool leadingZhuyinSpace = !hasSoft && !cap && firstSpace != std::string::npos &&
                            (isSyllableKeys(slice.substr(0, firstSpace + 1)) ||
                             !reorderedReading(std::string_view(slice).substr(0, firstSpace), ' ').empty());

  bool cleanZhuyinChain2 = !leadingZhuyinSpace && !isBrand && !cap && j == N && j - i == 2 &&
                           hasSingleZhuyin[i] && !singleZhuyin[i].overwritten &&
                           singleZhuyin[i].to < j && hasSingleZhuyin[singleZhuyin[i].to] &&
                           !singleZhuyin[singleZhuyin[i].to].overwritten &&
                           singleZhuyin[singleZhuyin[i].to].to == j;

  Edge ee;
  ee.from = i;
  ee.to = j;
  ee.kind = EdgeKind::kEnglish;
  ee.spacePhrase = leadingZhuyinSpace;
  if (leadingZhuyinSpace) {
    ee.score = mixedConfig_.englishPhraseFirst ? 0.5 : -1.5;
    std::string firstKeys = slice.substr(0, firstSpace + 1);
    std::string firstWord = decodeSyllableWord(firstKeys);
    std::string restKeys = slice.substr(firstSpace + 1);
    std::optional<std::string> restEng = isZhuyinOnly(restKeys) ? std::nullopt : englishOf(restKeys, 0);
    if (!firstWord.empty() && restEng) {
      ee.mixed.splitFirstKeys = firstKeys;
      ee.mixed.splitFirstWord = firstWord;
      ee.mixed.splitSecondWord = *restEng;
    }
  } else if (cleanZhuyinChain2) {
    ee.score = -13.0;
  } else {
    double base = (full.size() >= 3) ? (cap ? 0.35 : 0.05) : -1.0;
    ee.score = base + (isBrand && (full.size() >= 3 || cap) ? 0.25 : 0.0) +
               0.03 * static_cast<double>(std::min<size_t>(j - i, 12));
  }
  ee.mixed.rawKeys = slice;
  ee.mixed.pureEnglish = true;
  ee.mixed.hasLeadingCapital = (cap != 0);
  ee.mixed.alternatives.push_back(*eng);
  applyMixedAlternatives(ee.mixed, cap);
  run.edges.push_back(std::move(ee));
}

// English edges (from state 0 -> state 1).
void ZhuyinComposer::addEnglishEdges(KeyRun& run) const {
  if (!mixedConfig_.englishEnabled) return;
  const std::string& rawKeys = run.rawKeys;
  const size_t N = run.N;
  for (size_t i = 0; i < N; i++) {
    if (!run.canStartRun[i] || rawKeys[i] == kSoftSpace) continue;
    char cap = (i == 0 && run.hasCap) ? leadingCapital_ : 0;
    if (!cap) addInitialsEdge(run, i);
    addUnknownLatinEdges(run, i);
    bool dotted = false, spaced = false, hasAt = false, hasUnderscore = false, hasPlus = false, hasUpper = false;
    for (size_t j = i + 1; j <= N && j - i <= kMaxDomainLength + 65; j++) {
      char lastCh = rawKeys[j - 1];
      bool isLower = lastCh >= 'a' && lastCh <= 'z';
      bool isUpper = lastCh >= 'A' && lastCh <= 'Z';
      bool isDig = lastCh >= '0' && lastCh <= '9';
      bool okCh = isLower || isUpper || isDig || lastCh == ' ' || lastCh == kSoftSpace ||
                  lastCh == '.' || lastCh == '-' || lastCh == '@' || lastCh == '_' || lastCh == '+';
      if (!okCh) break;
      dotted = dotted || lastCh == '.';
      spaced = spaced || lastCh == ' ' || lastCh == kSoftSpace;
      hasAt = hasAt || lastCh == '@';
      hasUnderscore = hasUnderscore || lastCh == '_';
      hasPlus = hasPlus || lastCh == '+';
      hasUpper = hasUpper || isUpper;
      if (spaced && (hasAt || hasUnderscore || hasPlus || hasUpper)) break;
      if (j - i > 32 && !hasAt) {
        if (spaced) break;
        if (hasUpper || hasUnderscore) {
          if (j - i > 64) break;
        } else if (!dotted) {
          // Only look ahead for the first dot or '@'. Never extend the English dictionary search.
          auto tail = std::string_view(rawKeys).substr(i + 32, std::min<size_t>(kMaxDomainLabel - 31, N - (i + 32)));
          if (j - i == 33 && tail.find('.') == std::string_view::npos && tail.find('@') == std::string_view::npos) break;
          continue;
        }
      }
      if (hasAt) {
        std::string slice = rawKeys.substr(i, j - i);
        addEmailEdge(run, i, j, slice, cap);
        continue;
      }
      if (hasPlus) continue;  // '+' joins email local-parts (hi+test@example.com), not standalone words
      if (hasUnderscore) {
        if (!dotted && rawKeys.substr(i, j - i).find('-') == std::string::npos) {
          addIdentifierEdge(run, i, j, rawKeys.substr(i, j - i), cap);
        }
        continue;
      }
      if (hasUpper) {
        if (!dotted && rawKeys.substr(i, j - i).find('-') == std::string::npos) {
          addMixedCaseEdge(run, i, j, rawKeys.substr(i, j - i), cap);
        }
        continue;
      }
      if (j - i > kMaxDomainLength) break;
      if (lastCh == ' ' || lastCh == kSoftSpace || lastCh == '.' || (lastCh == '-' && j != N)) continue;
      std::string typed = ReplaceSoftSpaces(rawKeys.substr(i, j - i));
      if (typed.find("  ") != std::string::npos) break;
      if (typed.size() + (cap ? 1 : 0) < 2) continue;
      if (typed.find_first_of(".-") != std::string::npos) addPunctuatedEdge(run, i, j, typed, cap);
      else addWordEdge(run, i, j, typed, cap);
    }
  }
}

std::vector<ZhuyinComposer::Edge> ZhuyinComposer::bestPath(const KeyRun& run) const {
  const size_t N = run.N;
  const std::vector<Edge>& edges = run.edges;
  // Index edges by start position.
  std::vector<std::vector<size_t>> byFrom(N);
  for (size_t idx = 0; idx < edges.size(); idx++) {
    if (!edges[idx].offerOnly) byFrom[edges[idx].from].push_back(idx);
  }

  // 2-state DP: state 0 = not ending in kEnglish, state 1 = ending in kEnglish.
  std::vector<std::array<double, 2>> dp(N + 1, {kNegInf, kNegInf});
  std::vector<std::array<int, 2>> prevEdge(N + 1, {-1, -1});
  std::vector<std::array<int, 2>> prevState(N + 1, {0, 0});
  dp[0][0] = 0.0;

  for (size_t p = 0; p < N; p++) {
    for (int st = 0; st < 2; st++) {
      if (dp[p][st] == kNegInf) continue;
      for (size_t eIdx : byFrom[p]) {
        const Edge& e = edges[eIdx];
        if (st == 1 && e.kind == EdgeKind::kEnglish) continue;
        int nextSt = (e.kind == EdgeKind::kEnglish) ? 1 : 0;
        double cand = dp[p][st] + e.score;
        if (cand > dp[e.to][nextSt]) {
          dp[e.to][nextSt] = cand;
          prevEdge[e.to][nextSt] = static_cast<int>(eIdx);
          prevState[e.to][nextSt] = st;
        }
      }
    }
  }

  int bestEndState = dp[N][1] > dp[N][0] ? 1 : 0;
  if (dp[N][bestEndState] == kNegInf) return {};

  std::vector<Edge> bestEdges;
  for (size_t p = N, st = static_cast<size_t>(bestEndState); p > 0;) {
    int eIdx = prevEdge[p][st];
    if (eIdx < 0) break;
    bestEdges.push_back(edges[static_cast<size_t>(eIdx)]);
    st = static_cast<size_t>(prevState[p][st]);
    p = bestEdges.back().from;
  }
  std::reverse(bestEdges.begin(), bestEdges.end());

  // Annotate mergePrevWord on trailing kEnglish when immediately preceded by a space-closed Zhuyin word.
  for (size_t idx = 1; idx < bestEdges.size(); idx++) {
    if (bestEdges[idx].kind == EdgeKind::kEnglish && bestEdges[idx - 1].kind == EdgeKind::kZhuyin &&
        bestEdges[idx - 1].hasTrailingSpace && bestEdges[idx - 1].subKeys.size() == 1) {
      std::string combined = bestEdges[idx - 1].subKeys[0] + ReplaceSoftSpaces(bestEdges[idx].mixed.rawKeys);
      if (auto merged = englishOf(combined, 0)) {
        bestEdges[idx].mixed.mergePrevWord = *merged;
        applyMixedAlternatives(bestEdges[idx].mixed, 0);
      }
    }
  }
  return bestEdges;
}

void ZhuyinComposer::insertPath(const KeyRun& run, const std::vector<Edge>& bestEdges) {
  const std::string& rawKeys = run.rawKeys;
  std::string carry;
  for (size_t idx = 0; idx < bestEdges.size(); idx++) {
    const Edge& e = bestEdges[idx];
    bool last = (idx + 1 == bestEdges.size());
    if (e.kind == EdgeKind::kEnglishSpace) {
      insertSpaceSlot();
      continue;
    }
    if (e.kind == EdgeKind::kSkip) {
      std::string slice = rawKeys.substr(e.from, e.to - e.from);
      if (last) {
        for (char c : slice) {
          if (reading_.isValidKey(c)) reading_.combineKey(c);
        }
        pendingKeys_ = carry + slice;
        pendingAlts_.assign(pendingKeys_.size(), {});
        pendingOverwritten_ = true;
        pendingSoftSpace_ = (pendingKeys_.find(kSoftSpace) != std::string::npos);
        carry.clear();
      } else {
        carry += slice;
      }
      continue;
    }
    if (e.kind == EdgeKind::kOpenZhuyin) {
      std::string slice = rawKeys.substr(e.from, e.to - e.from);
      for (char c : slice) reading_.combineKey(c);
      pendingKeys_ = carry + slice;
      pendingAlts_.assign(pendingKeys_.size(), {});
      pendingOverwritten_ = e.overwritten;
      pendingSoftSpace_ = (pendingKeys_.find(kSoftSpace) != std::string::npos);
      carry.clear();
      continue;
    }
    if (e.kind == EdgeKind::kZhuyin || e.kind == EdgeKind::kZhuyinPhrase || e.kind == EdgeKind::kPunctuation) {
      for (size_t k = 0; k < e.readings.size(); k++) {
        std::string rk = (k == 0 ? carry : std::string()) + e.subKeys[k];
        if (k == 0) carry.clear();
        insertReading(e.readings[k], "", SlotMeta{rk, e.subToned[k], e.subOverwritten[k], false, false, {}});
      }
      continue;
    }
    if (e.kind == EdgeKind::kNumber) {
      // Keep each digit editable even after the following syllable is deleted.
      for (size_t j = e.from; j < e.to; ++j) insertNumberKey(rawKeys[j], run.isKept[j]);
      carry.clear();
      continue;
    }
    MixedSlot m = e.mixed;
    m.rawKeys = carry + rawKeys.substr(e.from, e.to - e.from);
    carry.clear();
    std::string key = kMixedPrefix + std::to_string(nextMixedId_++);
    static_cast<ZhuyinModel&>(*dictionary_).setMixedDisplay(key, m.display);
    insertReading(key, "", SlotMeta{m.rawKeys, true, false, false, true, std::move(m)});
  }
}

void ZhuyinComposer::offerRunnerUps(const KeyRun& run, const std::vector<Edge>& bestEdges, bool hasMixedEdge) {
  const std::string& rawKeys = run.rawKeys;
  const size_t N = run.N;
  const size_t runStart = run.runStart;
  const std::vector<Edge>& edges = run.edges;
  std::unordered_map<size_t, size_t> slotAtKey;
  size_t slot = runStart;
  for (const Edge& e : bestEdges) {
    if (e.kind == EdgeKind::kZhuyin || e.kind == EdgeKind::kZhuyinPhrase || e.kind == EdgeKind::kPunctuation) {
      size_t keyPos = e.from;
      for (size_t k = 0; k < e.readings.size(); k++) {
        slotAtKey[keyPos] = slot + k;
        if (k < e.subKeys.size()) keyPos += e.subKeys[k].size();
      }
      slot += e.readings.size();
    } else {
      slotAtKey[e.from] = slot;
      if (e.kind == EdgeKind::kMixed || e.kind == EdgeKind::kEnglish || e.kind == EdgeKind::kEnglishSpace) slot += 1;
      if (e.kind == EdgeKind::kNumber) slot += e.to - e.from;  // one slot per digit
    }
  }
  bool openAtEnd = (bestEdges.back().kind == EdgeKind::kOpenZhuyin) && readingShown_;
  // A confirmed tone before the English label belongs to the Chinese prefix (ji3example.au).
  size_t domainStart = 0;
  for (const Edge& edge : bestEdges) {
    if (edge.kind != EdgeKind::kZhuyin && edge.kind != EdgeKind::kZhuyinPhrase) continue;
    if (edge.toned && isToneKey(rawKeys[edge.to - 1])) domainStart = edge.to;
  }
  auto offerBest = [&](bool offerOnly, bool onlyNumbers = false) {
    double bestRuScore = kNegInf;
    const Edge* bestRu = nullptr;
    for (const Edge& e : edges) {
      if ((e.kind != EdgeKind::kMixed && e.kind != EdgeKind::kEnglish && e.kind != EdgeKind::kNumber) || e.to != N) continue;
      if (onlyNumbers && e.kind != EdgeKind::kNumber) continue;
      if (e.offerOnly != offerOnly || !slotAtKey.count(e.from)) continue;
      // A standalone suffix can consist entirely of one unfinished reading (.io).
      if (offerOnly && slot <= slotAtKey[e.from] && !openAtEnd && (slot || pendingKeys_.empty())) continue;
      // Prefer a boundary after Chinese, but keep the full label if the digit
      // is part of the name (u3.au has no valid suffix starting after 3).
      auto priority = [domainStart](size_t from) { return std::pair{from < domainStart, from}; };
      if (!bestRu || (offerOnly ? priority(e.from) < priority(bestRu->from) : e.score > bestRuScore)) {
        bestRuScore = e.score;
        bestRu = &e;
      }
    }
    if (bestRu) {
      size_t startSlot = slotAtKey[bestRu->from];
      size_t count = slot > startSlot ? slot - startSlot : 0;
      // A pure Zhuyin path does not rebuild the grid. Its predicted syllable
      // count can differ from the actual one, especially with omitted tones.
      if (offerOnly && bestRu->from == 0) {
        size_t end = grid_.cursor() - (readingShown_ ? 1 : 0);
        if (end >= runStart) runnerUps_.push_back({runStart, end - runStart, readingShown_, bestRu->mixed, true});
      } else if (count > 0 || openAtEnd) {
        runnerUps_.push_back({startSlot, count, openAtEnd, bestRu->mixed, offerOnly});
      }
    }
  };
  bool endsZhuyin = bestEdges.back().kind == EdgeKind::kZhuyin || bestEdges.back().kind == EdgeKind::kZhuyinPhrase;
  if (!hasMixedEdge) offerBest(false);
  else if (endsZhuyin) offerBest(false, /*onlyNumbers=*/true);  // 2026年大, whose 大 may be 284
  offerBest(true);
}

void ZhuyinComposer::reparseActiveRun(bool forceWalk, bool ending) {
  bool wasShown = readingShown_;
  hideReading();
  size_t cursor = grid_.cursor();
  if (pendingKeys_.empty() && isNumberSlot(cursor) && meta_[cursor - 1].overwritten) {
    runnerUps_.clear();
    if (forceWalk || wasShown) walk();
    return;
  }
  size_t runStart = cursor;
  while (runStart > 0 && !meta_[runStart - 1].locked && !meta_[runStart - 1].rawKeys.empty()) runStart--;
  // A tone typed after an unknown initial run starts a new reading.
  for (size_t s = cursor; s > runStart; --s) {
    const auto& slot = meta_[s - 1];
    const auto& next = s == cursor ? pendingKeys_ : meta_[s].rawKeys;
    if (slot.isMixed && slot.mixed.pureEnglish && slot.rawKeys.size() >= 4 &&
        !next.empty() && isToneKey(next.front()) && consecutiveInitials(slot.rawKeys) &&
        !englishOf(slot.rawKeys, 0)) {
      runStart = s;
      break;
    }
  }
  bool hasCap = (runStart == 0 && leadingCapital_ != 0);

  bool allCleanToned = true;
  for (size_t s = runStart; s < cursor; s++) {
    if (meta_[s].isMixed || !meta_[s].toned || meta_[s].overwritten || isNumberSlot(s + 1) ||
        meta_[s].rawKeys.find(kSoftSpace) != std::string::npos ||
        (!meta_[s].rawKeys.empty() && !reading_.isValidKey(meta_[s].rawKeys.front()))) {
      allCleanToned = false;
      break;
    }
  }
  if (!ending && !hasCap && !pendingSoftSpace_ && !pendingOverwritten_ && pendingKeys_.size() == 1 && allCleanToned) {
    runnerUps_.clear();
    showReading();
    if (forceWalk || readingShown_ != wasShown) walk();
    return;
  }

  KeyRun run;
  std::string& rawKeys = run.rawKeys;
  bool hasMixedSlotInRun = false;
  for (size_t s = runStart; s < cursor; s++) {
    rawKeys += meta_[s].rawKeys;
    run.isDigit.resize(rawKeys.size(), isNumberSlot(s + 1));
    run.isKept.resize(rawKeys.size(), run.isDigit.back() && meta_[s].overwritten);
    if (meta_[s].isMixed || run.isDigit.back()) hasMixedSlotInRun = true;
  }
  rawKeys += pendingKeys_;
  const size_t N = rawKeys.size();
  run.isDigit.resize(N, false);
  run.isKept.resize(N, false);
  if (N == 0) {
    runnerUps_.clear();
    showReading();
    if (forceWalk || readingShown_ != wasShown) walk();
    return;
  }

  run.runStart = runStart;
  run.N = N;
  run.hasCap = hasCap;
  run.ending = ending;
  run.edges.reserve(N * 4);
  run.singleZhuyin.resize(N);
  run.hasSingleZhuyin.assign(N, false);
  run.reorderedAt.assign(N, -1);
  run.reorderedFirst.assign(N + 1, N);
  addZhuyinEdges(run);
  addPhraseEdges(run);
  addReorderedEdges(run);
  run.canStartRun.assign(N + 1, false);
  run.canStartRun[0] = true;
  for (const Edge& e : run.edges) {
    if ((e.kind == EdgeKind::kZhuyin || e.kind == EdgeKind::kZhuyinPhrase) && e.toned && !e.overwritten) {
      run.canStartRun[e.to] = true;
    } else if (e.kind == EdgeKind::kEnglishSpace || e.kind == EdgeKind::kPunctuation) {
      run.canStartRun[e.to] = true;
    }
  }
  addNumberEdges(run);
  addMixedWordEdges(run);
  addEnglishEdges(run);
  std::vector<bool> englishEnds(N + 1, false);
  for (const Edge& e : run.edges) {
    if (e.kind == EdgeKind::kEnglish && !e.offerOnly && e.to < N && !e.mixed.rawKeys.empty() &&
        e.mixed.rawKeys.back() != ' ' && e.mixed.rawKeys.back() != kSoftSpace) {
      englishEnds[e.to] = true;
    }
  }
  addTrailingNumberEdges(run, englishEnds);

  std::vector<Edge> bestEdges = bestPath(run);
  if (bestEdges.empty()) {
    runnerUps_.clear();
    showReading();
    if (forceWalk || readingShown_ != wasShown) walk();
    return;
  }

  bool hasMixedEdge = std::any_of(bestEdges.begin(), bestEdges.end(), [](const Edge& e) {
    return e.kind == EdgeKind::kNumber || e.kind == EdgeKind::kMixed || e.kind == EdgeKind::kEnglish;
  });
  bool gridChanged = hasMixedEdge || hasMixedSlotInRun;

  if (gridChanged) {
    grid_.setCursor(cursor);
    for (size_t s = runStart; s < cursor; s++) deleteReadingBeforeCursor();
    reading_.clear();
    pendingKeys_.clear();
    pendingAlts_.clear();
    pendingOverwritten_ = false;
    pendingSoftSpace_ = false;
    insertPath(run, bestEdges);
  }

  showReading();

  // Compute runner-up English/mixed offers when pure Zhuyin won up to N, and offer-only ones always.
  runnerUps_.clear();
  offerRunnerUps(run, bestEdges, hasMixedEdge);

  if (forceWalk || gridChanged || readingShown_ != wasShown) walk();
}

// Whether `local` is a valid email local-part (RFC 5321/5322 dot-atom subset used in everyday addresses).
bool IsValidEmailLocal(std::string_view local) {
  if (local.empty() || local.size() > 64 || local.front() == '.' || local.back() == '.' ||
      local.find("..") != std::string_view::npos) {
    return false;
  }
  bool hasAlnum = false;
  for (char c : local) {
    bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    hasAlnum = hasAlnum || alnum;
    if (!alnum && c != '.' && c != '_' && c != '+' && c != '-') return false;
  }
  return hasAlnum;
}

// Whether `domain` is a valid partial or complete domain while typing after '@'.
bool IsValidDomainPrefix(std::string_view domain) {
  if (domain.size() > kMaxDomainLength) return false;
  if (domain.empty()) return true;
  if (domain.front() == '.' || domain.front() == '-' || domain.find("..") != std::string_view::npos) return false;
  size_t labelLen = 0;
  for (char c : domain) {
    if (c == '.') {
      if (labelLen == 0 || labelLen > kMaxDomainLabel) return false;
      labelLen = 0;
      continue;
    }
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) return false;
    if (++labelLen > kMaxDomainLabel) return false;
  }
  return true;
}

}  // namespace ProjectKey
