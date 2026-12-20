#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "AssociatedPhrasesV2.h"
#include "McBopomofoLM.h"
#include "common/Utf8.h"
#include "engines/pinyin/Reading.h"
#include "model/CharModel.h"
#include "model/LatticeDecoder.h"
#include "model/PersonalModel.h"

namespace ProjectKey {

// Several readings of a phrase can share one suffix, so each suffix is kept once, in the table's order.
inline std::vector<std::string> AssociatedSuffixes(
    const std::string& prefix, const std::vector<McBopomofo::AssociatedPhrasesV2::Phrase>& matches) {
  std::vector<std::string> suffixes;
  std::unordered_set<std::string> seen;
  for (const auto& phrase : matches) {
    if (phrase.value.size() <= prefix.size() || !phrase.value.starts_with(prefix)) continue;
    auto suffix = phrase.value.substr(prefix.size());
    if (seen.insert(suffix).second) suffixes.push_back(std::move(suffix));
  }
  return suffixes;
}

// The table ranks the whole phrases by how common each is; the character model, with what
// the user typed, ranks what follows by how likely it is to follow this text.
template <typename Probability>
void RankAssociatedSuffixes(const std::string& text, std::vector<std::string>& suffixes, Probability probability) {
  if (suffixes.size() < 2) return;
  const auto before = CharModel::CodePoints(text);
  std::vector<std::pair<double, std::string>> scored;
  scored.reserve(suffixes.size());
  for (auto& suffix : suffixes) {
    uint32_t first = before.size() > 1 ? before[before.size() - 2] : CharModel::kBoundary;
    uint32_t second = before.empty() ? CharModel::kBoundary : before.back();
    const auto points = CharModel::CodePoints(suffix);
    double score = 0;
    for (uint32_t next : points) {
      score += std::log10(probability(first, second, next));
      first = second;
      second = next;
    }
    // Dividing by len^0.35 keeps longer phrases from losing automatically to single-character suffixes.
    if (!points.empty()) score /= std::pow(static_cast<double>(points.size()), 0.35);
    scored.emplace_back(score, std::move(suffix));
  }
  std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (size_t i = 0; i < scored.size(); ++i) suffixes[i] = std::move(scored[i].second);
}

// The phrases that may follow the last word, unless the text ends otherwise (in a syllable sent
// as its Zhuyin), or it is punctuation.
inline std::vector<std::string> AssociatedSuggestions(
    const std::string& text, const std::vector<Segment>& segments, const McBopomofo::McBopomofoLM& dictionary,
    const CharModel* chars, const PersonalModel* personal) {
  if (segments.empty()) return {};
  const auto& last = segments.back();
  if (last.text.empty() || last.reading.starts_with('_') || !text.ends_with(last.text)) return {};

  // A syllable typed without a tone, or spelled as several, has no reading to look up, so then the
  // phrases are those that start with the word's first character, in any reading.
  std::string key = last.text;
  std::vector<std::string> readings;
  if (last.reading.find(LatticeDecoder::kAnyTone) != std::string::npos ||
      last.reading.find(Reading::kOr) != std::string::npos) {
    size_t end = 0;
    NextCodePoint(last.text, end);
    key.resize(end);
  } else {
    readings = McBopomofo::AssociatedPhrasesV2::SplitReadings(last.reading);
  }
  auto suffixes = AssociatedSuffixes(last.text, dictionary.findAssociatedPhrasesV2(key, readings));
  if (chars) {
    RankAssociatedSuffixes(text, suffixes, [chars, personal](uint32_t first, uint32_t second, uint32_t next) {
      const double p = chars->probability(first, second, next);
      return personal ? personal->blend(p, first, second, next) : p;
    });
  }
  return suffixes;
}

}  // namespace ProjectKey
