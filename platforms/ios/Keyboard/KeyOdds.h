// How likely each Zhuyin key is to be typed next, from the dictionary's syllables
// optionally weighted by preceding Han context via CharModel range scans, so a touch
// between two keys goes to the one more likely meant.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "engines/Composer.h"

class KeyOdds {
 public:
  // Indices 0..39 match kRows[0..3][0..9] in row-major order; index 40 is ㄦ.
  static constexpr size_t kKeyCount = 41;

  static int IndexOf(std::string_view symbol);
  static const char* SymbolAt(size_t index);

  // Reads every syllable's weight, representative Han characters, and base unigram sums once.
  explicit KeyOdds(ProjectKey::Lexicon& lexicon, const ProjectKey::CharModel* chars = nullptr);

  // Returns log(probability) for each of the 41 Zhuyin keys with zero per-call map allocations.
  // Context lookups use CharModel::continuations() and a small (ctxFirst, ctxSecond) cache.
  std::array<float, kKeyCount> logOddsAfter(const std::string& reading, const std::string& hanBefore,
                                            const ProjectKey::CharModel* chars) const;

  // Each Zhuyin symbol's probability of coming after `reading`, the open syllable without its tone
  // (empty when none is open); every symbol keeps some.
  std::unordered_map<std::string, double> after(const std::string& reading) const;
  // Context-aware next-key probability combining dictionary syllable weights with CharModel
  // probabilities conditioned on trailing Han characters in `hanBefore`.
  std::unordered_map<std::string, double> after(const std::string& reading, const std::string& hanBefore,
                                                const ProjectKey::CharModel* chars) const;

 private:
  struct Syllable {
    int8_t parts[4] = {-1, -1, -1, -1};  // key index in [0, kKeyCount), or -1 when absent
    int8_t firstSymbol = -1;
    double weight = 0.0;
    double baseCharProbSum = 0.0;
    std::vector<uint32_t> topChars;  // top single-Han-char code points for contextual weighting
  };
  struct ContextEntry {
    uint64_t key = 0;
    const ProjectKey::CharModel* chars = nullptr;
    std::vector<double> ctxWeights;
    std::array<double, kKeyCount> blendedStart{};
  };

  const ContextEntry& resolveContext(uint32_t ctxFirst, uint32_t ctxSecond,
                                     const ProjectKey::CharModel* chars) const;
  static std::vector<uint32_t> ExtractTrailingHan(const std::string& text, size_t maxCount);

  const ProjectKey::CharModel* baseChars_ = nullptr;
  std::vector<Syllable> syllables_;
  std::unordered_map<uint32_t, std::vector<uint16_t>> charToSyllables_;
  std::array<double, kKeyCount> baseStart_{};
  double baseStartTotal_ = 0.0;

  mutable std::mutex cacheMutex_;
  mutable std::vector<ContextEntry> contextCache_;
  mutable std::vector<ProjectKey::CharModel::Continuation> scratchDeltas_;
};
