#include "KeyOdds.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

// Row-major order matching kRows[0..3][0..9] in KeyboardViewController.mm, followed by ㄦ at index 40.
constexpr const char* kKeySymbols[KeyOdds::kKeyCount] = {
    "ㄅ", "ㄉ", "ˇ", "ˋ", "ㄓ", "ˊ", "˙", "ㄚ", "ㄞ", "ㄢ",
    "ㄆ", "ㄊ", "ㄍ", "ㄐ", "ㄔ", "ㄗ", "ㄧ", "ㄛ", "ㄟ", "ㄣ",
    "ㄇ", "ㄋ", "ㄎ", "ㄑ", "ㄕ", "ㄘ", "ㄨ", "ㄜ", "ㄠ", "ㄤ",
    "ㄈ", "ㄌ", "ㄏ", "ㄒ", "ㄖ", "ㄙ", "ㄩ", "ㄝ", "ㄡ", "ㄥ",
    "ㄦ",
};

// The symbols of each place in a syllable, in the order they are typed; tone 1 has no mark.
const std::vector<std::string> kPlaces[4] = {
    {"ㄅ", "ㄆ", "ㄇ", "ㄈ", "ㄉ", "ㄊ", "ㄋ", "ㄌ", "ㄍ", "ㄎ", "ㄏ", "ㄐ", "ㄑ", "ㄒ", "ㄓ", "ㄔ", "ㄕ", "ㄖ", "ㄗ", "ㄘ", "ㄙ"},
    {"ㄧ", "ㄨ", "ㄩ"},
    {"ㄚ", "ㄛ", "ㄜ", "ㄝ", "ㄞ", "ㄟ", "ㄠ", "ㄡ", "ㄢ", "ㄣ", "ㄤ", "ㄥ", "ㄦ"},
    {"ˊ", "ˇ", "ˋ", "˙"},
};
constexpr double kTyped = 0.5;          // how often a closed syllable gets its tone key rather than the next syllable
constexpr double kFloor = 0.15;         // the share spread evenly, so no key becomes unreachable
constexpr double kContextBlend = 0.65;  // blend weight of contextual CharModel odds when context exists
constexpr size_t kTopCharsPerSyllable = 4;
constexpr size_t kMaxContextCache = 4;

int PlaceOf(std::string_view symbol) {
  for (int place = 0; place < 4; place++) {
    for (const std::string& s : kPlaces[place]) {
      if (s == symbol) return place;
    }
  }
  return -1;
}

}  // namespace

int KeyOdds::IndexOf(std::string_view symbol) {
  for (size_t i = 0; i < kKeyCount; ++i) {
    if (symbol == kKeySymbols[i]) return static_cast<int>(i);
  }
  return -1;
}

const char* KeyOdds::SymbolAt(size_t index) {
  return index < kKeyCount ? kKeySymbols[index] : "";
}

KeyOdds::KeyOdds(ProjectKey::Lexicon& lexicon, const ProjectKey::CharModel* chars)
    : baseChars_(chars && chars->isLoaded() ? chars : nullptr) {
  std::vector<std::string> options[4];
  for (int place = 0; place < 4; place++) {
    options[place] = kPlaces[place];
    options[place].insert(options[place].begin(), "");
  }
  for (const std::string& c : options[0]) {
    const int8_t ci = static_cast<int8_t>(c.empty() ? -1 : IndexOf(c));
    for (const std::string& m : options[1]) {
      const int8_t mi = static_cast<int8_t>(m.empty() ? -1 : IndexOf(m));
      for (const std::string& v : options[2]) {
        if (c.empty() && m.empty() && v.empty()) continue;
        const int8_t vi = static_cast<int8_t>(v.empty() ? -1 : IndexOf(v));
        for (const std::string& t : options[3]) {
          double weight = 0.0;
          std::vector<uint32_t> topChars;
          for (const auto& unigram : lexicon.getUnigrams(c + m + v + t)) {
            weight += std::pow(10, unigram.score());
            if (topChars.size() < kTopCharsPerSyllable) {
              std::vector<uint32_t> cps = ProjectKey::CharModel::CodePoints(unigram.value());
              if (cps.size() == 1 && ProjectKey::CharModel::IsHan(cps[0])) topChars.push_back(cps[0]);
            }
          }
          if (weight <= 0.0) continue;
          const int8_t ti = static_cast<int8_t>(t.empty() ? -1 : IndexOf(t));
          Syllable s;
          s.parts[0] = ci;
          s.parts[1] = mi;
          s.parts[2] = vi;
          s.parts[3] = ti;
          s.firstSymbol = ci >= 0 ? ci : (mi >= 0 ? mi : vi);
          s.weight = weight;
          if (baseChars_) {
            for (uint32_t cp : topChars) s.baseCharProbSum += baseChars_->unigramProbability(cp);
          }
          if (s.firstSymbol >= 0) {
            baseStart_[static_cast<size_t>(s.firstSymbol)] += weight;
            baseStartTotal_ += weight;
          }
          const size_t idx = syllables_.size();
          if (idx <= std::numeric_limits<uint16_t>::max()) {
            for (uint32_t cp : topChars) charToSyllables_[cp].push_back(static_cast<uint16_t>(idx));
          }
          s.topChars = std::move(topChars);
          syllables_.push_back(std::move(s));
        }
      }
    }
  }
  if (baseStartTotal_ > 0.0) {
    for (double& share : baseStart_) share /= baseStartTotal_;
  }
}

std::vector<uint32_t> KeyOdds::ExtractTrailingHan(const std::string& text, size_t maxCount) {
  std::vector<uint32_t> cps = ProjectKey::CharModel::CodePoints(text);
  std::vector<uint32_t> han;
  for (size_t i = cps.size(); i > 0 && han.size() < maxCount; i--) {
    if (!ProjectKey::CharModel::IsHan(cps[i - 1])) break;
    han.push_back(cps[i - 1]);
  }
  std::reverse(han.begin(), han.end());
  return han;
}

const KeyOdds::ContextEntry& KeyOdds::resolveContext(uint32_t ctxFirst, uint32_t ctxSecond,
                                                     const ProjectKey::CharModel* chars) const {
  const uint64_t key = (static_cast<uint64_t>(ctxFirst) << ProjectKey::CharModel::kBits) | ctxSecond;
  for (size_t i = 0; i < contextCache_.size(); ++i) {
    if (contextCache_[i].key == key && contextCache_[i].chars == chars) {
      if (i + 1 < contextCache_.size()) {
        std::rotate(contextCache_.begin() + static_cast<ptrdiff_t>(i),
                    contextCache_.begin() + static_cast<ptrdiff_t>(i + 1), contextCache_.end());
      }
      return contextCache_.back();
    }
  }
  ContextEntry entry;
  entry.key = key;
  entry.chars = chars;
  entry.ctxWeights.assign(syllables_.size(), 0.0);
  const double scale = chars->continuations(ctxFirst, ctxSecond, scratchDeltas_);
  if (chars == baseChars_) {
    for (size_t i = 0; i < syllables_.size(); ++i) entry.ctxWeights[i] = scale * syllables_[i].baseCharProbSum;
  } else {
    for (size_t i = 0; i < syllables_.size(); ++i) {
      double sum = 0.0;
      for (uint32_t cp : syllables_[i].topChars) sum += chars->unigramProbability(cp);
      entry.ctxWeights[i] = scale * sum;
    }
  }
  for (const ProjectKey::CharModel::Continuation& cont : scratchDeltas_) {
    auto it = charToSyllables_.find(cont.codePoint);
    if (it == charToSyllables_.end()) continue;
    for (uint16_t si : it->second) entry.ctxWeights[si] += cont.delta;
  }
  std::array<double, kKeyCount> ctxStart{};
  double ctxStarts = 0.0;
  for (size_t i = 0; i < syllables_.size(); ++i) {
    const double cw = entry.ctxWeights[i];
    const int8_t first = syllables_[i].firstSymbol;
    if (cw > 0.0 && first >= 0) {
      ctxStart[static_cast<size_t>(first)] += cw;
      ctxStarts += cw;
    }
  }
  if (ctxStarts > 0.0 && baseStartTotal_ > 0.0) {
    for (size_t k = 0; k < kKeyCount; ++k) {
      entry.blendedStart[k] = (1.0 - kContextBlend) * baseStart_[k] + kContextBlend * (ctxStart[k] / ctxStarts);
    }
  } else {
    entry.blendedStart = baseStart_;
  }
  if (contextCache_.size() >= kMaxContextCache) contextCache_.erase(contextCache_.begin());
  contextCache_.push_back(std::move(entry));
  return contextCache_.back();
}

std::array<float, KeyOdds::kKeyCount> KeyOdds::logOddsAfter(const std::string& reading, const std::string& hanBefore,
                                                            const ProjectKey::CharModel* chars) const {
  int8_t typed[3] = {-1, -1, -1};
  int last = -1;  // the last place typed
  for (size_t i = 0; i < reading.size();) {
    size_t length = (static_cast<unsigned char>(reading[i]) & 0xE0) == 0xE0 ? 3 : 1;  // Zhuyin is 3 bytes in UTF-8
    std::string_view symbol(reading.data() + i, std::min(length, reading.size() - i));
    i += length;
    int place = PlaceOf(symbol);
    if (place < 0 || place > 2) continue;
    typed[place] = static_cast<int8_t>(IndexOf(symbol));
    last = std::max(last, place);
  }

  std::vector<uint32_t> ctxHan = ExtractTrailingHan(hanBefore, 2);
  const bool useCharCtx = chars && chars->isLoaded() && !ctxHan.empty();
  std::array<double, kKeyCount> odds{};

  auto computeWith = [&](const std::array<double, kKeyCount>& blendedStart, const std::vector<double>* ctxWeights) {
    if (last < 0) {
      odds = blendedStart;
      return;
    }
    double next = 0.0;
    for (size_t i = 0; i < syllables_.size(); ++i) {
      const Syllable& syllable = syllables_[i];
      bool matches = true;
      for (int place = 0; place <= last && matches; place++) matches = syllable.parts[place] == typed[place];
      if (!matches) continue;
      double effectiveWeight = syllable.weight;
      if (ctxWeights) {
        const double cw = (*ctxWeights)[i];
        if (cw > 0.0) effectiveWeight = (1.0 - kContextBlend) * syllable.weight + kContextBlend * cw;
      }
      int place = last + 1;
      while (place < 3 && syllable.parts[place] < 0) place++;
      if (place < 3) {
        odds[static_cast<size_t>(syllable.parts[place])] += effectiveWeight;  // the syllable goes on
      } else if (syllable.parts[3] >= 0) {
        odds[static_cast<size_t>(syllable.parts[3])] += kTyped * effectiveWeight;  // its tone
        next += (1.0 - kTyped) * effectiveWeight;                                  // or the next syllable
      } else {
        next += effectiveWeight;  // tone 1 has no key: the next syllable starts
      }
    }
    for (size_t k = 0; k < kKeyCount; ++k) odds[k] += next * blendedStart[k];
  };

  if (useCharCtx) {
    const uint32_t ctxFirst = ctxHan.size() >= 2 ? ctxHan[0] : ProjectKey::CharModel::kBoundary;
    const uint32_t ctxSecond = ctxHan.back();
    std::lock_guard<std::mutex> lock(cacheMutex_);
    const ContextEntry& entry = resolveContext(ctxFirst, ctxSecond, chars);
    computeWith(entry.blendedStart, &entry.ctxWeights);
  } else {
    computeWith(baseStart_, nullptr);
  }

  double total = 0.0;
  for (double weight : odds) total += weight;
  std::array<float, kKeyCount> result{};
  for (size_t k = 0; k < kKeyCount; ++k) {
    const double share = total > 0.0 ? odds[k] / total : 0.0;
    const double prob = (1.0 - kFloor) * share + kFloor / static_cast<double>(kKeyCount);
    result[k] = static_cast<float>(std::log(prob));
  }
  return result;
}

std::unordered_map<std::string, double> KeyOdds::after(const std::string& reading) const {
  return after(reading, "", nullptr);
}

std::unordered_map<std::string, double> KeyOdds::after(const std::string& reading, const std::string& hanBefore,
                                                       const ProjectKey::CharModel* chars) const {
  const auto logs = logOddsAfter(reading, hanBefore, chars);
  std::unordered_map<std::string, double> result;
  result.reserve(kKeyCount);
  for (size_t k = 0; k < kKeyCount; ++k) result[kKeySymbols[k]] = std::exp(static_cast<double>(logs[k]));
  return result;
}
