// Taiwan mixed English+Chinese word table (CP值, T恤, QR碼, hold住...) and official
// casing table (ChatGPT, macOS, GitHub, TypeScript...) loaded from core/data/mixed-words.txt
// with built-in defaults when no external file is present.
#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ProjectKey {

class MixedWords {
 public:
  MixedWords();

  // Loads additional/override entries from a TSV file (M\tlatin\treading\tdisplay or C\tlatin\tcased).
  bool load(const std::string& path);

  // Official casing for an ASCII English/brand token (case-insensitive), e.g. "chatgpt" -> "ChatGPT".
  std::optional<std::string> officialCase(const std::string& latin) const;

  // Mixed-word display forms matching a Latin prefix (case-insensitive) + Zhuyin reading,
  // e.g. ("cp", "ㄓˊ") -> {"CP值"}.
  std::vector<std::string> matches(const std::string& latinPrefix, const std::string& zhuyinReading) const;

  // Whether `latinPrefix` starts at least one mixed-word entry.
  bool hasPrefix(const std::string& latinPrefix) const;

 private:
  void seedDefaults();
  static std::string NormalizeLatin(const std::string& latin);

  std::unordered_map<std::string, std::string> officialCases_;
  std::unordered_map<std::string, std::vector<std::string>> byPrefixAndReading_;
  std::unordered_set<std::string> prefixes_;
};

}  // namespace ProjectKey
