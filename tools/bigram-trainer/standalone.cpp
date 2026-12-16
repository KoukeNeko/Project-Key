// Samples where a character with several readings stands as a word of its own,
// for reading_shares.py to tag. A character inside a dictionary word takes the
// word's reading; alone, only its own row in data.txt says how it is read, and
// that row's score is what these samples measure.
// Usage: standalone <data.txt> <samples per character> < text > samples.tsv
// Cuts the text as train.cpp does (segment.h), then prints tab-separated lines:
//   <character> <times it stood alone> <index of it in the context> <context>
// with at most the given number of contexts per character, drawn evenly from
// the whole text (reservoir sampling, fixed seed).
#include <iostream>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "segment.h"

namespace {

constexpr size_t kContextChars = 32;  // each side; the tagger reads no further (G2PWModel/config.py window_size)

struct Reservoir {
  uint64_t seen = 0;
  std::vector<std::pair<size_t, std::string>> samples;  // index of the character in the context, the context
};

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: " << argv[0] << " <data.txt> <samples per character> < text\n";
    return 2;
  }
  const size_t limit = std::stoul(argv[2]);
  Segment::Lexicon lexicon;
  if (!Segment::LoadLexicon(argv[1], lexicon)) {
    std::cerr << "cannot read " << argv[1] << "\n";
    return 1;
  }
  // Characters data.txt gives more than one reading of their own.
  std::unordered_map<std::string, std::unordered_set<std::string>> readings;
  {
    std::ifstream data(argv[1]);
    std::string line, reading, word;
    while (std::getline(data, line)) {
      if (line.empty() || line[0] == '#' || line[0] == '_') continue;
      std::istringstream fields(line);
      if ((fields >> reading >> word) && reading.find('-') == std::string::npos) readings[word].insert(reading);
    }
  }
  std::unordered_map<std::string, Reservoir> reservoirs;
  for (const auto& [word, own] : readings) {
    if (own.size() > 1) reservoirs[word];
  }

  std::mt19937_64 random(20261216);
  std::string line;
  std::vector<std::string> chars;  // the line's characters
  std::vector<size_t> runStarts;   // where each run of Han characters starts, in characters
  while (std::getline(std::cin, line)) {
    chars.clear();
    runStarts.clear();
    bool inRun = false;
    for (size_t i = 0; i < line.size();) {
      unsigned char lead = line[i];
      size_t length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
      if (i + length > line.size()) break;
      char32_t point = length == 1 ? lead : lead & (0xff >> (length + 1));
      for (size_t k = 1; k < length; k++) point = point << 6 | (line[i + k] & 0x3f);
      bool han = Segment::IsHan(point);
      if (han && !inRun) runStarts.push_back(chars.size());
      inRun = han;
      chars.push_back(line[i] == '\t' ? " " : line.substr(i, length));
      i += length;
    }
    size_t run = 0;
    Segment::ForEachRun(line, lexicon, [&](const std::vector<std::string>& words) {
      size_t at = runStarts[run++];
      for (const std::string& word : words) {
        size_t length = 0;
        for (char c : word) length += (c & 0xc0) != 0x80;
        auto found = length == 1 ? reservoirs.find(word) : reservoirs.end();
        if (found != reservoirs.end()) {
          Reservoir& reservoir = found->second;
          size_t slot = reservoir.seen++;
          if (slot >= limit) slot = std::uniform_int_distribution<uint64_t>(0, reservoir.seen - 1)(random);
          if (slot < limit) {
            size_t begin = at > kContextChars ? at - kContextChars : 0;
            size_t end = std::min(chars.size(), at + kContextChars + 1);
            std::string context;
            for (size_t k = begin; k < end; k++) context += chars[k];
            if (slot < reservoir.samples.size()) {
              reservoir.samples[slot] = {at - begin, std::move(context)};
            } else {
              reservoir.samples.emplace_back(at - begin, std::move(context));
            }
          }
        }
        at += length;
      }
    });
  }
  for (const auto& [word, reservoir] : reservoirs) {
    for (const auto& [index, context] : reservoir.samples) {
      std::cout << word << '\t' << reservoir.seen << '\t' << index << '\t' << context << '\n';
    }
  }
}
