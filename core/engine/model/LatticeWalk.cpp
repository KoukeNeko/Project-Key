#include "model/LatticeWalk.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "model/InputMacro.h"
#include "model/Lexicon.h"
#include "model/Reading.h"

namespace ProjectKey {

namespace {

constexpr size_t kWordBeforeLength = 4;
constexpr size_t kMaxSandhiCandidates = 3;
constexpr double kNoCharModel = 1e-4;
constexpr double kSoftSingleUserBoost = 1.0;
constexpr double kAnchoredSingleUserBoost = 2.5;  // toneless single char with exact 2-char Han context in UserChoices

// The reading a syllable that tone sandhi changed before `next` may be written with, or none.
std::string SandhiReading(const std::string& reading, const std::string& next) {
  if (reading == "ㄅㄨˊ" && next.ends_with("ˋ")) return "ㄅㄨˋ";
  if (reading.ends_with("ˊ") && (next.ends_with("ˇ") || next.ends_with("˙"))) {
    return std::string(Reading::StripTone(reading)) + "ˇ";
  }
  return {};
}

void ApplyReadingPrior(Lexicon& lexicon, const LatticeNode& node, const std::string& value, double& readingBonus,
                       double& sentencePenalty, bool& rare) {
  if ((node.unitCount == 1 || lexicon.isJapanese()) && !node.overridden &&
      !lexicon.isUserPhrase(node.reading, value)) {
    auto prior = lexicon.readingPrior(node.reading, value);
    readingBonus += LatticeDecoder::kReadingWeight * std::max(prior.penalty, -LatticeDecoder::kReadingCap);
    sentencePenalty = (!lexicon.isJapanese() && prior.lowMass) ? prior.penalty : 0.0;
    rare = prior.rare;
  }
}

}  // namespace

InlineChars DecodeCodePoints(std::string_view s) {
  InlineChars out;
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i++]);
    int extra = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xe ? 2 : (c >> 3) == 0x1e ? 3 : -1;
    if (extra < 0) {
      out.push_back(0xfffd);
      continue;
    }
    uint32_t cp = extra == 0 ? c : c & (0x3f >> extra);
    bool ok = true;
    for (int k = 0; k < extra; k++) {
      if (i >= s.size() || (static_cast<unsigned char>(s[i]) & 0xc0) != 0x80) {
        out.push_back(0xfffd);
        ok = false;
        break;
      }
      cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3f);
    }
    if (ok) out.push_back(cp);
  }
  return out;
}

LatticeDecoder::Walk::Walk(LatticeDecoder& decoder, const Lattice& lattice, const CancelToken* cancel)
    : decoder_(decoder),
      lattice_(lattice),
      cancel_(cancel),
      boundary_(decoder.shanjieLm_ ? ShanjieLm::kEos
                : decoder.bigram_  ? decoder.bigram_->id(Bigram::kBoundary).value_or(kNoWord)
                                   : kNoWord),
      oneMinusContext_(1.0 - decoder.contextWeight_),
      logBackoff_(std::log10(oneMinusContext_)),
      trackChars_(decoder.scoresChars() || !decoder.recurBigrams_.empty()),
      now_(LatticeDecoder::Now()),
      today_(decoder.userChoices_ ? UserChoices::Today() : 0),
      endingAt_(lattice.length + 1),
      singleEndingAt_(lattice.length + 1, nullptr) {
  surfaces_.reserve(lattice.length * 24);
  choices_.reserve(lattice.length * 24);
  std::vector<WordIds>& wordIds = decoder_.wordIds_;
  wordIds.resize(lattice.nodes.size());
  for (size_t i = 0; i < lattice.nodes.size(); ++i) {
    const auto& owner = lattice.nodes[i].unigramOwner;
    auto& row = wordIds[i];
    if (owner.expired() || owner.owner_before(row.owner) || row.owner.owner_before(owner)) {
      row.owner = owner;
      row.ids.clear();
    }
  }
  readContext();
}

// What comes before the lattice, and the caches that changed learning makes stale.
void LatticeDecoder::Walk::readContext() {
  const std::string& hanBefore = decoder_.hanBefore_;
  size_t wordBeforeStart = hanBefore.size();
  for (size_t count = 0; wordBeforeStart > 0 && count < kWordBeforeLength; count++) {
    size_t at = wordBeforeStart - 1;
    while (at > 0 && (static_cast<unsigned char>(hanBefore[at]) & 0xC0) == 0x80) at--;
    wordBeforeStart = at;
  }
  std::string wordBefore = hanBefore.substr(wordBeforeStart);
  opening_ = wordBefore.empty() ? boundary_ : kNoWord;
  for (size_t at = 0; at < wordBefore.size() && opening_ == kNoWord;) {
    opening_ = idOf(wordBefore.substr(at));
    do at++; while (at < wordBefore.size() && (wordBefore[at] & 0xC0) == 0x80);
  }
  if (decoder_.scoresChars()) openingChars_ = DecodeCodePoints(wordBefore);
  if (decoder_.personal_ && decoder_.personal_->version() != decoder_.personalVersion_) {
    std::fill(decoder_.charCache_.begin(), decoder_.charCache_.end(), CharCacheEntry{});
    decoder_.charCacheCount_ = 0;
    decoder_.memo_.clear();
    decoder_.personalVersion_ = decoder_.personal_->version();
  }
  if (decoder_.userChoices_) {
    if (decoder_.userChoices_->version() != decoder_.userChoicesVersion_ || today_ != decoder_.userChoicesDay_) {
      decoder_.memo_.clear();
      decoder_.userChoicesVersion_ = decoder_.userChoices_->version();
      decoder_.userChoicesDay_ = today_;
    }
  }
}

const InlineChars& LatticeDecoder::Walk::EndChars() {
  static const InlineChars end = [] {
    InlineChars c;
    c.push_back(CharModel::kBoundary);
    return c;
  }();
  return end;
}

uint32_t LatticeDecoder::Walk::wordId(const LatticeNode& node, size_t k) {
  if (!decoder_.hasNgram()) return kNoWord;
  auto& ids = decoder_.wordIds_[&node - lattice_.nodes.data()].ids;
  const auto& words = node.unigrams();
  if (k >= kProposalWordsPerNode) return idOf(words[k].value());
  while (ids.size() <= k) ids.push_back(idOf(words[ids.size()].value()));
  return ids[k];
}

LatticeDecoder::Walk::UnigramTerms LatticeDecoder::Walk::unigramTerms(double unigramScore) const {
  if (decoder_.shanjieLm_) return {unigramScore, unigramScore};
  if (!decoder_.bigram_) return {0.0, unigramScore};
  return {oneMinusContext_ * std::pow(10.0, unigramScore), unigramScore + logBackoff_};
}

LatticeDecoder::Walk::PairLookup LatticeDecoder::Walk::lookupPair(uint32_t second, uint32_t word, double unigramTerm,
                                                                  double noPairScore) const {
  if (decoder_.shanjieLm_) {
    const bool isEos = (word == ShanjieLm::kEos);
    const uint32_t prev = (second == ShanjieLm::kEos) ? ShanjieLm::kBos : second;
    const double p2 = decoder_.shanjieLm_->probBigram(prev, isEos ? ShanjieLm::kEos : word, unigramTerm, isEos);
    return {decoder_.shanjieLm_->hasTrigram(), p2, ShanjieLm::wordTerm(p2, unigramTerm, isEos)};
  }
  if (!decoder_.bigram_ || second == kNoWord || word == kNoWord) return {false, 0.0, noPairScore};
  std::optional<double> pair = decoder_.bigram_->log10Probability(second, word);
  if (!pair) return {false, 0.0, noPairScore};
  double pairProb = std::pow(10.0, *pair);
  return {true, pairProb, std::log10(decoder_.contextWeight_ * pairProb + unigramTerm)};
}

double LatticeDecoder::Walk::scoreWithPair(uint32_t first, uint32_t second, uint32_t word, const PairLookup& pair,
                                           double unigramTerm) const {
  if (decoder_.shanjieLm_) {
    if (!pair.hasPair || first == kNoWord) return pair.pairOnlyScore;
    const bool isEos = (word == ShanjieLm::kEos);
    const uint32_t u = (first == ShanjieLm::kEos) ? ShanjieLm::kBos : first;
    const uint32_t v = (second == ShanjieLm::kEos) ? ShanjieLm::kBos : second;
    const double p3 = decoder_.shanjieLm_->probTrigram(u, v, isEos ? ShanjieLm::kEos : word, pair.pairProb);
    return ShanjieLm::wordTerm(p3, unigramTerm, isEos);
  }
  if (!pair.hasPair || first == kNoWord) return pair.pairOnlyScore;
  std::optional<double> triple = decoder_.bigram_->log10Probability(first, second, word);
  if (!triple) return pair.pairOnlyScore;
  const double oneMinusTrigram = 1.0 - decoder_.trigramWeight_;
  double context = decoder_.trigramWeight_ * std::pow(10.0, *triple) + oneMinusTrigram * pair.pairProb;
  return std::log10(decoder_.contextWeight_ * context + unigramTerm);
}

double LatticeDecoder::Walk::charLogP(uint32_t first, uint32_t second, uint32_t next) const {
  ScratchBuffer<CharCacheEntry>& cache = decoder_.charCache_;
  if (cache.empty()) cache.resize(kCharCacheSlots);
  constexpr size_t kMask = kCharCacheSlots - 1;
  uint64_t key = (static_cast<uint64_t>(first) << CharModel::kBits | second) << CharModel::kBits | next;
  uint64_t h = key * 0x9E3779B97F4A7C15ULL;
  size_t bucket = static_cast<size_t>((h >> 32) ^ h) & kMask;
  size_t slot = bucket;
  bool emptySlot = false;
  for (size_t probe = 0; probe < 8; probe++) {
    size_t at = (bucket + probe) & kMask;
    uint64_t entryKey = cache[at].key;
    if (entryKey == key) return cache[at].value;
    if (entryKey == UINT64_MAX) {
      slot = at;
      emptySlot = true;
      break;
    }
  }
  if (decoder_.charCacheCount_ > (kCharCacheSlots * 3) / 4) {
    std::fill(cache.begin(), cache.end(), CharCacheEntry{});
    decoder_.charCacheCount_ = 0;
    slot = bucket;
    emptySlot = true;
  }
  double p = decoder_.chars_ ? decoder_.chars_->probability(first, second, next) : kNoCharModel;
  if (decoder_.personal_) p = decoder_.personal_->blend(p, first, second, next);
  double logP = std::log10(p);
  if (emptySlot) decoder_.charCacheCount_++;
  cache[slot] = {key, logP};
  return logP;
}

double LatticeDecoder::Walk::charTailLogP(uint32_t lastChar, const InlineChars& chars) const {
  if (!decoder_.scoresChars() || chars.size() <= 1) return 0.0;
  uint32_t first = lastChar, second = chars[0];
  double total = 0.0;
  for (size_t i = 1; i < chars.size(); i++) {
    total += charLogP(first, second, chars[i]);
    first = second;
    second = chars[i];
  }
  return total;
}

double LatticeDecoder::Walk::charScore(const InlineChars* beforeLast, const InlineChars& last,
                                       const InlineChars& chars) const {
  if (!decoder_.scoresChars()) return 0.0;
  uint32_t first = CharModel::kBoundary, second = CharModel::kBoundary;
  for (const InlineChars* part : {beforeLast, &last}) {
    if (!part) continue;
    for (uint32_t c : *part) {
      first = second;
      second = c;
    }
  }
  double total = 0.0;
  for (uint32_t next : chars) {
    total += charLogP(first, second, next);
    first = second;
    second = next;
  }
  return decoder_.charWeight_ * total;
}

double LatticeDecoder::Walk::recurBonus(const InlineChars* previousChars, const InlineChars& currentChars) const {
  const std::unordered_set<uint64_t>& recurring = decoder_.recurBigrams_;
  if (recurring.empty() || currentChars.empty()) return 0.0;
  double bonus = 0.0;
  if (previousChars && !previousChars->empty()) {
    if (recurring.count(PairKey(previousChars->back(), currentChars.front()))) bonus += kRecurBonus;
  }
  for (size_t i = 1; i < currentChars.size(); i++) {
    if (recurring.count(PairKey(currentChars[i - 1], currentChars[i]))) bonus += kRecurBonus;
  }
  return bonus;
}

double LatticeDecoder::Walk::transition(int previous, const Choice& choice) const {
  if (!lattice_.transition || previous < 0 || choice.node->overridden) return 0.0;
  return lattice_.transition(choices_[previous].label, choice.label);
}

double LatticeDecoder::Walk::fixedStep(int previous, const Choice& choice, bool fixedChar) const {
  const Choice& before = choices_[previous];
  return transition(previous, choice) + choice.readingBonus + softUserBoost(previous, choice) + persistentBoost(previous, choice) +
         recurBonus(&before.chars, choice.chars) +
         (fixedChar ? charScore(nullptr, before.chars, choice.chars) : 0.0);
}

bool LatticeDecoder::Walk::isTonelessSingle(const Choice& choice) const {
  return lattice_.softSingleToneless && choice.unitCount == 1 &&
         (lattice_.isRomanized || (!choice.node->reading.empty() && choice.node->reading.back() == kAnyTone));
}

bool LatticeDecoder::Walk::userSuggested(int previous, const Choice& choice) const {
  if (!decoder_.userModel_ || choice.node->overridden || choice.node->punctuation) return false;
  const std::string empty;
  const Choice* before = previous >= 0 ? &choices_[previous] : nullptr;
  std::string key = UserKey(before ? before->node->reading : empty, before ? spelling(*before) : empty, choice.node->reading);
  return decoder_.userModel_->suggest(key, now_).candidate == spelling(choice);
}

double LatticeDecoder::Walk::userBoost(int beforeLast, int previous, const Choice& choice, const std::string& value) const {
  if (!decoder_.userChoices_ || choice.node->overridden || choice.node->punctuation) return 0.0;
  std::string ctxHan = previous >= 0 ? spelling(previous) : decoder_.hanBefore_;
  if (previous >= 0 && CharModel::CodePoints(ctxHan).size() < 2) {
    ctxHan = (beforeLast >= 0 ? spelling(beforeLast) : decoder_.hanBefore_) + ctxHan;
  }
  size_t endPos = choice.start + choice.length;
  std::string nextSyl = endPos < lattice_.unitReadings.size() ? lattice_.unitReadings[endPos] : "";
  return decoder_.userChoices_->boost(ctxHan, nextSyl, choice.node->reading, value, today_);
}

double LatticeDecoder::Walk::persistentBoost(int previous, const Choice& choice) const {
  const bool hasBefore = previous >= 0 && !choices_[previous].states.empty();
  return userBoost(hasBefore ? choices_[previous].states[0].previous : -1, previous, choice, spelling(choice));
}

double LatticeDecoder::Walk::softUserBoost(int previous, const Choice& choice) const {
  if (!isTonelessSingle(choice)) return 0.0;
  double pBoost = persistentBoost(previous, choice);
  bool suggested = userSuggested(previous, choice);
  if (pBoost > 0.0 && (suggested || pBoost >= 0.6)) return kAnchoredSingleUserBoost;
  return suggested ? kSoftSingleUserBoost : 0.0;
}

void LatticeDecoder::Walk::addWord(const LatticeNode& node, const std::string& value, double unigramScore,
                                   bool applyReadingPrior, size_t index, bool isMacro) {
  Lexicon& lexicon = *decoder_.lexicon_;
  const size_t start = node.start, length = node.length;
  if (node.unitCount >= 2 && !node.punctuation && !node.overridden && !lexicon.isJapanese()) {
    std::vector<uint32_t> points = CharModel::CodePoints(value);
    if (std::none_of(points.begin(), points.end(), CharModel::IsHan) && !lexicon.isUserPhrase(node.reading, value)) return;
  }
  endingAt_[start + length].push_back(static_cast<int>(choices_.size()));
  uint32_t id = node.punctuation ? boundary_ : index == SIZE_MAX ? idOf(value) : wordId(node, index);
  InlineChars chars = !trackChars_ ? InlineChars{} : node.punctuation ? EndChars() : DecodeCodePoints(value);
  double readingBonus = node.extraPenalty;
  double sentencePenalty = 0.0;
  bool rare = false;
  if (node.punctuation) {
    unigramScore = kEndScore;
  } else if (applyReadingPrior) {
    ApplyReadingPrior(lexicon, node, value, readingBonus, sentencePenalty, rare);
  }
  if (lattice_.allowPickExtension && !picks_.empty() && !node.overridden) {
    InlineChars decodedWord;
    if (!trackChars_ || node.punctuation) decodedWord = DecodeCodePoints(value);
    const InlineChars& word = (trackChars_ && !node.punctuation) ? chars : decodedWord;
    for (const Pick& pick : picks_) {
      bool inside = start <= pick.start && pick.start + pick.length <= start + length;
      if (inside && word.size() == length && pick.chars.size() == pick.length &&
          std::equal(pick.chars.begin(), pick.chars.end(), word.begin() + (pick.start - start))) {
        unigramScore += pick.lift;
      }
    }
  }
  const UnigramTerms terms = unigramTerms(unigramScore);
  choices_.push_back({start, length, node.unitCount, &node, surfaceId(value), id, unigramScore, terms.term, terms.noPairScore,
                      readingBonus, sentencePenalty, {}, std::move(chars), rare, isMacro});
  if (lattice_.label) choices_.back().label = lattice_.label(node.reading, spelling(choices_.back()));
}

// Admit user-remembered homophones ranked past kWordsPerNode on toneless/romanized spans
// (where merging all tones pushes common homophones like 寄 to #28 under ㄐㄧ*) into the
// Viterbi lattice so personal learning reaches them without admitting toned-Zhuyin macros/emoji.
void LatticeDecoder::Walk::addRememberedWords(const LatticeNode& node, size_t unigramCount) {
  const std::string& reading = node.reading;
  const auto& unigrams = node.unigrams();
  const auto& userChoices = decoder_.userChoices_;
  const auto& userModel = decoder_.userModel_;
  const bool tonelessSpan = lattice_.isRomanized || (!reading.empty() && reading.back() == kAnyTone);
  if (!tonelessSpan || unigramCount >= unigrams.size() || node.punctuation) return;
  std::unordered_set<std::string> remembered;
  if (userChoices && !userChoices->empty()) {
    for (std::string& w : userChoices->preferredWordsFor(reading, today_)) remembered.insert(std::move(w));
  }
  if (userModel) {
    if (node.start == 0) {
      std::string cand = userModel->suggest(UserKey("", "", reading), now_).candidate;
      if (!cand.empty()) remembered.insert(std::move(cand));
    } else {
      for (int prev : endingAt_[node.start]) {
        const Choice& before = choices_[prev];
        std::string cand = userModel->suggest(UserKey(before.node->reading, spelling(before), reading), now_).candidate;
        if (!cand.empty()) remembered.insert(std::move(cand));
      }
    }
  }
  if (remembered.empty()) return;
  for (size_t k = unigramCount; k < unigrams.size(); k++) {
    if (IsMacro(unigrams[k].rawValue())) continue;
    if (remembered.count(unigrams[k].value())) {
      addWord(node, unigrams[k].value(), unigrams[k].score(), /*applyReadingPrior=*/true, k);
    }
  }
}

void LatticeDecoder::Walk::addSandhiWords(const LatticeNode& node, size_t unigramCount) {
  const size_t end = node.start + node.length;
  if (!lattice_.allowSandhi || !decoder_.hasNgram() || node.unitCount != 1 || node.punctuation || end >= lattice_.unitReadings.size()) return;
  const std::string sandhiReading = SandhiReading(node.reading, lattice_.unitReadings[end]);
  if (sandhiReading.empty()) return;
  const auto sandhiUnigrams = decoder_.lexicon_->getUnigrams(sandhiReading);
  const auto& unigrams = node.unigrams();
  std::string_view sandhiAdded[kMaxSandhiCandidates]{};
  size_t added = 0;
  for (const auto& su : sandhiUnigrams) {
    if (added >= kMaxSandhiCandidates) break;
    const std::string& val = su.value();
    const auto walked = unigrams.begin() + static_cast<ptrdiff_t>(unigramCount);
    const bool duplicate = std::any_of(unigrams.begin(), walked, [&](const auto& unigram) { return unigram.value() == val; }) ||
                           std::find(sandhiAdded, sandhiAdded + added, val) != sandhiAdded + added;
    if (duplicate) continue;
    sandhiAdded[added++] = val;
    addWord(node, temporary_.emplace_back(val), su.score() - kSandhiPenalty, /*applyReadingPrior=*/false);
  }
}

void LatticeDecoder::Walk::addWords() {
  if (lattice_.allowPickExtension) {
    for (const LatticeNode& node : lattice_.nodes) {
      if (node.overridden && !node.overrideMacro) {
        picks_.push_back({node.start, node.length, DecodeCodePoints(node.overrideValue), node.overrideLift});
      }
    }
  }
  const bool onlyUnigrams = !decoder_.hasNgram() && !decoder_.userModel_ && !decoder_.personal_ && !decoder_.userChoices_ &&
                            decoder_.recurBigrams_.empty();
  for (const LatticeNode& node : lattice_.nodes) {
    checkCancel();
    const size_t end = node.start + node.length;
    if (!node.punctuation && node.unitCount == 2) {
      coveredPairs_.insert(PairKey(static_cast<uint32_t>(node.start), static_cast<uint32_t>(end)));
    }
    if (!node.punctuation && node.unitCount == 1 && !singleEndingAt_[end]) singleEndingAt_[end] = &node;

    if (node.overridden) {
      addWord(node, node.overrideValue, node.overrideScore, /*applyReadingPrior=*/false, SIZE_MAX, node.overrideMacro);
      continue;
    }
    const auto& unigrams = node.unigrams();
    if (onlyUnigrams) {
      bool added = false;
      for (const auto& unigram : unigrams) {
        if (IsMacro(unigram.rawValue())) continue;
        addWord(node, unigram.value(), unigram.score(), /*applyReadingPrior=*/false);
        added = true;
        break;
      }
      if (!added && node.unitCount == 1 && !unigrams.empty()) {
        addWord(node, unigrams[0].value(), unigrams[0].score(), /*applyReadingPrior=*/false, 0, /*isMacro=*/true);
      }
      continue;
    }
    const size_t choicesBefore = choices_.size();
    const bool hasAnyTone = node.reading.find(kAnyTone) != std::string::npos;
    const bool hasInit = node.abbreviated || node.reading.find(Reading::kInitialSuffix) != std::string::npos;
    const bool wildcardPhrase = node.unitCount >= 2 && !node.punctuation && hasAnyTone;
    size_t wordLimit = kWordsPerNode;
    if (wildcardPhrase) {
      // Full toneless Pinyin multi-syllable spans carry dense homophone lists; 16 words matches
      // 48 in accuracy while keeping lattice fan-out tight. Initial-only abbreviations keep 48.
      wordLimit = (lattice_.isRomanized && !hasInit) ? kPinyinMultiWordsPerNode : kAbbrevWordsPerNode;
    } else if (lattice_.isRomanized && node.unitCount == 1 && !node.punctuation && hasAnyTone && !hasInit) {
      // Toneless Pinyin merges all 4 tones on single syllables; widen beyond 10 so common homophones
      // enter Viterbi and gatherPaths() directly instead of relying solely on single-word proposals.
      wordLimit = kPinyinSingleWordsPerNode;
    }
    size_t added = 0, scanned = 0;
    for (; scanned < unigrams.size() && added < wordLimit; scanned++) {
      if (IsMacro(unigrams[scanned].rawValue())) continue;
      addWord(node, unigrams[scanned].value(), unigrams[scanned].score(), /*applyReadingPrior=*/true, scanned);
      added++;
    }
    addRememberedWords(node, scanned);
    addSandhiWords(node, scanned);
    if (choices_.size() == choicesBefore && node.unitCount == 1 && !unigrams.empty()) {
      addWord(node, unigrams[0].value(), unigrams[0].score(), /*applyReadingPrior=*/false, 0, /*isMacro=*/true);
    }
  }
}

int LatticeDecoder::Walk::addProposal(int like, const std::string& value, double unigramScore) {
  Choice word = choices_[like];
  word.surface = surfaceId(temporary_.emplace_back(value));
  word.id = idOf(value);
  word.unigramScore = unigramScore;
  const UnigramTerms terms = unigramTerms(unigramScore);
  word.unigramTerm = terms.term;
  word.noPairScore = terms.noPairScore;
  word.readingBonus = word.node->extraPenalty;
  word.sentenceReadingPenalty = 0.0;
  word.rareReading = false;
  if (!word.node->punctuation) {
    ApplyReadingPrior(*decoder_.lexicon_, *word.node, value, word.readingBonus, word.sentenceReadingPenalty,
                      word.rareReading);
  }
  word.macro = false;
  word.states.clear();
  if (!word.chars.empty()) word.chars = DecodeCodePoints(value);
  choices_.push_back(std::move(word));
  return static_cast<int>(choices_.size()) - 1;
}

void LatticeDecoder::Walk::restoreMemo() {
  static const bool noMemo = std::getenv("PK_NO_WALK_MEMO") != nullptr;
  std::vector<WalkMemo>& memo = decoder_.memo_;
  const std::vector<std::string>& memoReadings = decoder_.memoReadings_;
  const std::vector<std::string>& keys = lattice_.memoKeys.empty() ? lattice_.unitReadings : lattice_.memoKeys;
  const size_t n = length();
  if (!lattice_.keepMemo || decoder_.memoProfile_ != decoder_.profile_ || noMemo || keys.size() != n) memo.clear();
  if (memo.empty()) return;
  size_t same = 0;
  while (same < n && same < memoReadings.size() && keys[same] == memoReadings[same]) same++;
  // userBoost() peeks at unitReadings[end] only when userChoices_ is non-empty and unitReadings is populated.
  const bool peeksNextUnit = !lattice_.unitReadings.empty() && decoder_.userChoices_ && !decoder_.userChoices_->empty();
  const size_t restoreLimit = peeksNextUnit ? same : same + 1;
  std::vector<int> newIndex(memo.size(), -1);
  std::vector<size_t> kept(n + 1, 0);
  size_t group = 0;
  for (size_t c = 0; c < choices_.size(); c++) {
    Choice& choice = choices_[c];
    const size_t end = choice.start + choice.length;
    if (end >= restoreLimit) continue;
    const std::vector<int>& before = endingAt_[choice.start];
    if (choice.start > 0 && kept[choice.start] != before.size()) continue;
    while (group < memo.size() &&
           (memo[group].start < choice.start ||
            (memo[group].start == choice.start && memo[group].length < choice.length))) {
      group++;
    }
    size_t m = group;
    while (m < memo.size() && memo[m].start == choice.start && memo[m].length == choice.length &&
           (newIndex[m] >= 0 || memo[m].id != choice.id ||
            ((choice.id == kNoWord || choice.id == boundary_) && memo[m].value != spelling(choice)) ||
            memo[m].unigramScore != choice.unigramScore || memo[m].readingBonus != choice.readingBonus)) {
      m++;
    }
    if (m >= memo.size() || memo[m].start != choice.start || memo[m].length != choice.length) continue;
    WalkMemo& old = memo[m];
    bool sameBefore = choice.start == 0 ? old.states.size() == 1 : old.states.size() == before.size();
    for (size_t k = 0; sameBefore && choice.start > 0 && k < before.size(); k++) {
      sameBefore = old.states[k].previous >= 0 && newIndex[old.states[k].previous] == before[k];
    }
    if (!sameBefore) continue;
    choice.states = std::move(old.states);
    for (size_t k = 0; choice.start > 0 && k < before.size(); k++) choice.states[k].previous = before[k];
    newIndex[m] = static_cast<int>(c);
    kept[end]++;
  }
}

void LatticeDecoder::Walk::saveMemo() {
  std::vector<WalkMemo>& memo = decoder_.memo_;
  memo.clear();
  const std::vector<std::string>& keys = lattice_.memoKeys.empty() ? lattice_.unitReadings : lattice_.memoKeys;
  if (keys.size() != length()) {
    decoder_.memoReadings_.clear();
    return;
  }
  decoder_.memoReadings_ = keys;
  decoder_.memoProfile_ = decoder_.profile_;
  memo.reserve(choices_.size());
  for (Choice& choice : choices_) {
    // Keep unreachable addWords() choices (zero predecessors -> empty states) so restoreMemo()
    // can match endingAt_[end] counts across unreachable spans, while skipping addProposal() entries.
    if (choice.states.empty() && (choice.start == 0 || !endingAt_[choice.start].empty())) continue;
    memo.push_back({choice.start, choice.length, choice.id == kNoWord || choice.id == boundary_ ? spelling(choice) : std::string{},
                    choice.id, choice.unigramScore,
                    choice.readingBonus, std::move(choice.states)});
  }
}

// Forward Viterbi pass with beam pruning.
bool LatticeDecoder::Walk::findPath() {
  static const double beam = std::getenv("PK_WALK_BEAM") ? std::atof(std::getenv("PK_WALK_BEAM")) : kWalkBeam;
  const size_t n = length();
  const bool scoresCharsFlag = decoder_.scoresChars();
  const double cWeight = decoder_.charWeight_;
  const uint32_t openLastCp = openingChars_.empty() ? CharModel::kBoundary : openingChars_.back();

  struct ActiveCharState {
    uint32_t lastCp;
    int k;
    double best;
  };
  struct PrevSummary {
    int previous = -1;
    int bestK = -1;
    double bestScore = -INFINITY;
    bool fixedChar = true;
    bool simpleSingleChar = false;  // before.chars.size() == 1
    std::vector<int> activeKs;
    std::vector<ActiveCharState> byLastCp;  // best state per distinct prev-last codepoint
  };
  std::vector<bool> posBuilt(n + 1, false);
  std::vector<std::vector<PrevSummary>> posSummaries(n + 1);

  auto ensureSummaries = [&](size_t at) -> const std::vector<PrevSummary>& {
    if (posBuilt[at]) return posSummaries[at];
    posBuilt[at] = true;
    const std::vector<int>& ending = endingAt_[at];
    double bestAt = -INFINITY;
    for (int previous : ending) {
      for (const WalkState& state : choices_[previous].states) bestAt = std::max(bestAt, state.best);
    }
    const double floor = bestAt - beam;
    auto& summaries = posSummaries[at];
    summaries.resize(ending.size());
    for (size_t pi = 0; pi < ending.size(); ++pi) {
      int previous = ending[pi];
      const Choice& before = choices_[previous];
      PrevSummary& sum = summaries[pi];
      sum.previous = previous;
      sum.fixedChar = fixesCharContext(before);
      sum.simpleSingleChar = !sum.fixedChar && scoresCharsFlag && before.chars.size() == 1;
      for (size_t k = 0; k < before.states.size(); ++k) {
        double sb = before.states[k].best;
        if (sb < floor) continue;
        sum.activeKs.push_back(static_cast<int>(k));
        if (sb > sum.bestScore) {
          sum.bestScore = sb;
          sum.bestK = static_cast<int>(k);
        }
        if (sum.simpleSingleChar) {
          int bl = before.states[k].previous;
          uint32_t lcp = bl >= 0 ? (choices_[bl].chars.empty() ? CharModel::kBoundary : choices_[bl].chars.back())
                                 : openLastCp;
          bool found = false;
          for (auto& e : sum.byLastCp) {
            if (e.lastCp == lcp) {
              if (sb > e.best) {
                e.best = sb;
                e.k = static_cast<int>(k);
              }
              found = true;
              break;
            }
          }
          if (!found) sum.byLastCp.push_back({lcp, static_cast<int>(k), sb});
        }
      }
    }
    return summaries;
  };

  for (Choice& choice : choices_) {
    checkCancel();
    if (!choice.states.empty()) continue;
    if (choice.start > 0) {
      const auto& summaries = ensureSummaries(choice.start);
      choice.states.reserve(summaries.size());
      for (const PrevSummary& sum : summaries) {
        WalkState state{sum.previous, -1, -INFINITY};
        if (sum.bestK < 0) {
          choice.states.push_back(state);
          continue;
        }
        const Choice& before = choices_[sum.previous];
        if (learned(sum.previous, choice)) {
          // Match exact tie-breaking across all states, not only >= floor.
          for (size_t k = 0; k < before.states.size(); k++) {
            if (before.states[k].best > state.best) {
              state.best = before.states[k].best;
              state.back = static_cast<int>(k);
            }
          }
          choice.states.push_back(state);
          continue;
        }
        PairLookup pair = lookupPair(before.id, choice.id, choice.unigramTerm, choice.noPairScore);
        const double fixedAdd = fixedStep(sum.previous, choice, sum.fixedChar);
        if (!pair.hasPair && sum.fixedChar) {
          state.best = sum.bestScore + pair.pairOnlyScore + fixedAdd;
          state.back = sum.bestK;
        } else if (!pair.hasPair && sum.simpleSingleChar && !choice.chars.empty()) {
          const uint32_t b0 = before.chars[0], c0 = choice.chars[0];
          const double tailLp = charTailLogP(b0, choice.chars);
          for (const ActiveCharState& ac : sum.byLastCp) {
            double cScore = cWeight * (charLogP(ac.lastCp, b0, c0) + tailLp);
            double total = ac.best + pair.pairOnlyScore + fixedAdd + cScore;
            if (total > state.best || (total == state.best && ac.k < state.back)) {
              state.best = total;
              state.back = ac.k;
            }
          }
        } else if (sum.simpleSingleChar && !choice.chars.empty()) {
          const uint32_t b0 = before.chars[0], c0 = choice.chars[0];
          const double tailLp = charTailLogP(b0, choice.chars);
          for (int k : sum.activeKs) {
            int beforeLast = before.states[k].previous;
            uint32_t first = beforeLast >= 0 ? choices_[beforeLast].id : opening_;
            double wordTerm = scoreWithPair(first, before.id, choice.id, pair, choice.unigramTerm);
            uint32_t lcp = beforeLast >= 0 ? (choices_[beforeLast].chars.empty() ? CharModel::kBoundary : choices_[beforeLast].chars.back())
                                           : openLastCp;
            double cScore = cWeight * (charLogP(lcp, b0, c0) + tailLp);
            double total = before.states[k].best + wordTerm + fixedAdd + cScore;
            if (total > state.best) {
              state.best = total;
              state.back = k;
            }
          }
        } else {
          for (int k : sum.activeKs) {
            int beforeLast = before.states[k].previous;
            uint32_t first = beforeLast >= 0 ? choices_[beforeLast].id : opening_;
            double wordTerm = scoreWithPair(first, before.id, choice.id, pair, choice.unigramTerm);
            double cScore = sum.fixedChar ? 0.0 : charScore(beforeLast >= 0 ? &choices_[beforeLast].chars : &openingChars_, before.chars, choice.chars);
            double total = before.states[k].best + wordTerm + fixedAdd + cScore;
            if (total > state.best) {
              state.best = total;
              state.back = k;
            }
          }
        }
        choice.states.push_back(state);
      }
      continue;
    }
    double first = learned(-1, choice)
                       ? 0
                       : score(kNoWord, opening_, choice.id, choice.unigramScore) + choice.readingBonus +
                             softUserBoost(-1, choice) + persistentBoost(-1, choice) +
                             charScore(nullptr, openingChars_, choice.chars) + recurBonus(nullptr, choice.chars);
    choice.states.push_back({-1, -1, first});
  }

  int last = -1, lastState = -1;
  double lastScore = -INFINITY;
  for (int end : endingAt_[n]) {
    for (size_t k = 0; k < choices_[end].states.size(); k++) {
      const WalkState& state = choices_[end].states[k];
      if (!std::isfinite(state.best)) continue;
      uint32_t first = state.previous >= 0 ? choices_[state.previous].id : opening_;
      double total = state.best + score(first, choices_[end].id, boundary_, kEndScore) +
                     charScore(state.previous >= 0 ? &choices_[state.previous].chars : &openingChars_, choices_[end].chars, EndChars());
      if (total > lastScore) {
        lastScore = total;
        last = end;
        lastState = static_cast<int>(k);
      }
    }
  }
  for (int at = last, k = lastState; at >= 0;) {
    path_.push_back(at);
    const WalkState& state = choices_[at].states[k];
    at = state.previous;
    k = state.back;
  }
  std::reverse(path_.begin(), path_.end());
  return !path_.empty();
}

}  // namespace ProjectKey
