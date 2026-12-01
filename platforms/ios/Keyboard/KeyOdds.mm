#include "KeyOdds.h"

#include <algorithm>
#include <cmath>

namespace {

// The symbols of each place in a syllable, in the order they are typed; tone 1 has no mark.
const std::vector<std::string> kPlaces[4] = {
    {"ㄅ", "ㄆ", "ㄇ", "ㄈ", "ㄉ", "ㄊ", "ㄋ", "ㄌ", "ㄍ", "ㄎ", "ㄏ", "ㄐ", "ㄑ", "ㄒ", "ㄓ", "ㄔ", "ㄕ", "ㄖ", "ㄗ", "ㄘ", "ㄙ"},
    {"ㄧ", "ㄨ", "ㄩ"},
    {"ㄚ", "ㄛ", "ㄜ", "ㄝ", "ㄞ", "ㄟ", "ㄠ", "ㄡ", "ㄢ", "ㄣ", "ㄤ", "ㄥ", "ㄦ"},
    {"ˊ", "ˇ", "ˋ", "˙"},
};
constexpr double kTyped = 0.5;         // how often a closed syllable gets its tone key rather than the next syllable
constexpr double kFloor = 0.15;        // the share spread evenly, so no key becomes unreachable
constexpr double kContextBlend = 0.65; // blend weight of contextual CharModel/Bigram odds when context exists
constexpr size_t kTopCharsPerSyllable = 4;

int PlaceOf(const std::string& symbol) {
  for (int place = 0; place < 4; place++) {
    for (const std::string& s : kPlaces[place]) {
      if (s == symbol) return place;
    }
  }
  return -1;
}

}  // namespace

KeyOdds::KeyOdds(ProjectKey::Lexicon& lexicon) {
  std::vector<std::string> options[4];
  for (int place = 0; place < 4; place++) {
    options[place] = kPlaces[place];
    options[place].insert(options[place].begin(), "");
  }
  for (const std::string& c : options[0]) {
    for (const std::string& m : options[1]) {
      for (const std::string& v : options[2]) {
        if (c.empty() && m.empty() && v.empty()) continue;
        for (const std::string& t : options[3]) {
          double weight = 0;
          std::vector<uint32_t> topChars;
          for (const auto& unigram : lexicon.getUnigrams(c + m + v + t)) {
            weight += std::pow(10, unigram.score());
            if (topChars.size() < kTopCharsPerSyllable) {
              std::vector<uint32_t> cps = ProjectKey::CharModel::CodePoints(unigram.value());
              if (cps.size() == 1 && ProjectKey::CharModel::IsHan(cps[0])) topChars.push_back(cps[0]);
            }
          }
          if (weight > 0) syllables_.push_back({{c, m, v, t}, weight, std::move(topChars)});
        }
      }
    }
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

std::unordered_map<std::string, double> KeyOdds::after(const std::string& reading) const {
  return after(reading, "", nullptr, nullptr);
}

std::unordered_map<std::string, double> KeyOdds::after(const std::string& reading, const std::string& hanBefore,
                                                       const ProjectKey::Bigram* bigram,
                                                       const ProjectKey::CharModel* chars) const {
  std::string typed[3];
  int last = -1;  // the last place typed
  for (size_t i = 0; i < reading.size();) {
    size_t length = (static_cast<unsigned char>(reading[i]) & 0xE0) == 0xE0 ? 3 : 1;  // Zhuyin is 3 bytes in UTF-8
    std::string symbol = reading.substr(i, length);
    i += length;
    int place = PlaceOf(symbol);
    if (place < 0 || place > 2) continue;
    typed[place] = symbol;
    last = std::max(last, place);
  }

  std::vector<uint32_t> ctxHan = ExtractTrailingHan(hanBefore, 2);
  bool useCharCtx = chars && chars->isLoaded() && !ctxHan.empty();
  uint32_t ctxFirst = ctxHan.size() >= 2 ? ctxHan[0] : ProjectKey::CharModel::kBoundary;
  uint32_t ctxSecond = !ctxHan.empty() ? ctxHan.back() : ProjectKey::CharModel::kBoundary;
  (void)bigram;  // reserved for future word-level key biasing

  std::unordered_map<std::string, double> odds;
  double next = 0, starts = 0, ctxStarts = 0;
  std::unordered_map<std::string, double> start, ctxStart;
  for (const Syllable& syllable : syllables_) {
    double ctxWeight = 0.0;
    if (useCharCtx) {
      for (uint32_t ch : syllable.topChars) ctxWeight += chars->probability(ctxFirst, ctxSecond, ch);
    }
    for (int place = 0; place < 3; place++) {  // the first symbol of a syllable starts it
      if (!syllable.parts[place].empty()) {
        start[syllable.parts[place]] += syllable.weight;
        starts += syllable.weight;
        if (useCharCtx && ctxWeight > 0.0) {
          ctxStart[syllable.parts[place]] += ctxWeight;
          ctxStarts += ctxWeight;
        }
        break;
      }
    }
    if (last < 0) continue;
    bool matches = true;
    for (int place = 0; place <= last && matches; place++) matches = syllable.parts[place] == typed[place];
    if (!matches) continue;
    double effectiveWeight = syllable.weight;
    if (useCharCtx && ctxWeight > 0.0) effectiveWeight = (1.0 - kContextBlend) * syllable.weight + kContextBlend * ctxWeight;
    int place = last + 1;
    while (place < 3 && syllable.parts[place].empty()) place++;
    if (place < 3) {
      odds[syllable.parts[place]] += effectiveWeight;  // the syllable goes on
    } else if (!syllable.parts[3].empty()) {
      odds[syllable.parts[3]] += kTyped * effectiveWeight;  // its tone
      next += (1 - kTyped) * effectiveWeight;               // or, the tone left out, the next syllable
    } else {
      next += effectiveWeight;  // tone 1 has no key: the next syllable starts
    }
  }

  // Blend dictionary-wide syllable start odds with context-conditioned start odds.
  std::unordered_map<std::string, double> blendedStart;
  if (useCharCtx && ctxStarts > 0.0 && starts > 0.0) {
    for (const auto& [symbol, weight] : start) {
      double baseShare = weight / starts;
      double ctxShare = ctxStart[symbol] / ctxStarts;
      blendedStart[symbol] = (1.0 - kContextBlend) * baseShare + kContextBlend * ctxShare;
    }
  } else if (starts > 0.0) {
    for (const auto& [symbol, weight] : start) blendedStart[symbol] = weight / starts;
  }

  if (last < 0) {
    odds = blendedStart;
  } else {
    for (const auto& [symbol, share] : blendedStart) odds[symbol] += next * share;
  }
  double total = 0;
  for (const auto& [symbol, weight] : odds) total += weight;
  size_t count = 0;
  for (const auto& place : kPlaces) count += place.size();
  std::unordered_map<std::string, double> result;
  for (const auto& place : kPlaces) {
    for (const std::string& symbol : place) {
      double share = total > 0 ? odds[symbol] / total : 0;
      result[symbol] = (1 - kFloor) * share + kFloor / count;
    }
  }
  return result;
}
