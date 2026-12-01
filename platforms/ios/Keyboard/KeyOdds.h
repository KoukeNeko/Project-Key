// How likely each Zhuyin key is to be typed next, from the dictionary's syllables
// optionally weighted by preceding Han context via Bigram/CharModel, so a touch
// between two keys goes to the one more likely meant.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "Composer.h"

class KeyOdds {
 public:
  // Reads every syllable's weight and representative Han characters from the dictionary once.
  explicit KeyOdds(ProjectKey::Lexicon& lexicon);
  // Each Zhuyin symbol's probability of coming after `reading`, the open syllable without its tone
  // (empty when none is open); every symbol keeps some.
  std::unordered_map<std::string, double> after(const std::string& reading) const;
  // Context-aware next-key probability combining dictionary syllable weights with CharModel/Bigram
  // probabilities conditioned on trailing Han characters in `hanBefore`.
  std::unordered_map<std::string, double> after(const std::string& reading, const std::string& hanBefore,
                                                const ProjectKey::Bigram* bigram,
                                                const ProjectKey::CharModel* chars) const;

 private:
  // A syllable's consonant, medial, vowel and tone; "" where it has none.
  struct Syllable {
    std::string parts[4];
    double weight;
    std::vector<uint32_t> topChars;  // top single-Han-char code points for contextual weighting
  };
  static std::vector<uint32_t> ExtractTrailingHan(const std::string& text, size_t maxCount);
  std::vector<Syllable> syllables_;
};
