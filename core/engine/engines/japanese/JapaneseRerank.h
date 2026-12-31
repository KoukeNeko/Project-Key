#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "common/Utf8.h"
#include "engines/japanese/JapanesePath.h"
#include "model/SentenceModel.h"

namespace ProjectKey {

// Picks among JapanesePaths' candidates by the sum of the sentence model's log10 probability and the POS
// model's costs in the same units, so a path the costs rank slightly lower wins when it reads much better.
// The sentence model (tools/lm-trainer/prepare_japanese.py) reads runs of kana and kanji. Punctuation and
// symbols, which are typed as such, split the text; a kana or kanji outside its vocabulary, and a letter or
// digit that a conversion wrote, are its unknown token, so that a candidate does not read better for them.
class JapaneseRerank {
 public:
  // Mozc costs are 500 per natural log: 1151 per log10. Measured on the development sets, not the blind set.
  static constexpr double kCostPerLog10 = 1151.0;
  static constexpr double kPathWeight = 1.0;
  // 25 or 50 paths gained at most 0.3 points of character accuracy on the development sets, at two to four
  // times the 3 ms a key that 12 take.
  static constexpr size_t kPaths = 12;

  explicit JapaneseRerank(const SentenceModel& model) : model_(model) {}

  // The index of the candidate to use: 0 when the model reads none of them.
  size_t choose(const std::vector<JapaneseCandidate>& candidates, SentenceModel::Cache& cache) const {
    if (candidates.size() < 2) return 0;
    std::vector<std::vector<uint32_t>> runs;
    std::vector<size_t> owner;
    for (size_t i = 0; i < candidates.size(); ++i) {
      std::string text;
      for (const auto& segment : candidates[i].segments) text += segment.text;
      for (auto& run : encode(text)) {
        runs.push_back(std::move(run));
        owner.push_back(i);
      }
    }
    if (runs.empty()) return 0;
    auto probabilities = model_.log10Probabilities(runs, cache);
    if (probabilities.size() != runs.size()) return 0;
    std::vector<double> scores(candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) {
      scores[i] = -kPathWeight * static_cast<double>(candidates[i].cost - candidates[0].cost) / kCostPerLog10;
    }
    for (size_t r = 0; r < runs.size(); ++r) scores[owner[r]] += probabilities[r];
    size_t chosen = 0;
    for (size_t i = 1; i < scores.size(); ++i) {
      if (std::isfinite(scores[i]) && scores[i] > scores[chosen]) chosen = i;
    }
    return std::isfinite(scores[chosen]) ? chosen : 0;
  }

  static bool IsAlphanumeric(uint32_t c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xFF10 && c <= 0xFF19) ||
           (c >= 0xFF21 && c <= 0xFF3A) || (c >= 0xFF41 && c <= 0xFF5A);
  }

  static bool IsJapanese(uint32_t c) {
    return (c >= 0x3041 && c <= 0x3096) || c == 0x309D || c == 0x309E || (c >= 0x30A1 && c <= 0x30FA) ||
           (c >= 0x30FC && c <= 0x30FE) || c == 0x3005 || c == 0x3006 ||
           (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF);
  }

 private:
  std::vector<std::vector<uint32_t>> encode(const std::string& text) const {
    std::vector<std::vector<uint32_t>> runs(1);
    for (size_t at = 0; at < text.size();) {
      uint32_t c = NextCodePoint(text, at);
      if (IsAlphanumeric(c)) {  // what a conversion wrote in place of kana, as the model has not read it
        runs.back().push_back(SentenceModel::kUnknownToken);
        continue;
      }
      if (!IsJapanese(c)) {
        if (!runs.back().empty()) runs.emplace_back();
        continue;
      }
      auto token = model_.encode({c});
      runs.back().push_back(token ? token->front() : SentenceModel::kUnknownToken);
    }
    if (runs.back().empty()) runs.pop_back();
    std::erase_if(runs, [](const auto& run) { return run.size() < 2; });  // as the model was trained
    return runs;
  }

  const SentenceModel& model_;
};

}  // namespace ProjectKey
