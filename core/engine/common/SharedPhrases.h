#pragma once

#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#include "common/Utf8.h"

namespace ProjectKey {

// Optional metadata follows an explicit Mandarin reading. Stop at the first comment.
struct SharedPhrase {
  std::string word, reading, kana, shortcut;
  bool zhuyin = true, pinyin = true, speech = true;

  explicit SharedPhrase(const std::string& line) {
    std::istringstream fields(line);
    fields >> word >> reading;
    if (word.starts_with("\xef\xbb\xbf")) word.erase(0, 3);
    if (word.starts_with('#')) word.clear();
    for (std::string tag; fields >> tag && tag.starts_with('@');) {
      if (tag == "@zhuyin") pinyin = speech = false;
      if (tag == "@pinyin") zhuyin = speech = false;
      if (tag == "@nospeech") speech = false;
      if (tag.starts_with("@key=") && tag.size() <= 69 &&
          tag.find_first_not_of("abcdefghijklmnopqrstuvwxyz", 5) == std::string::npos)
        shortcut = tag.substr(5);
      if (tag.starts_with("@ja=")) kana = tag.substr(4);
    }
  }
};

// english-phrases.txt: a whole line is a word as 中英混打 writes it (Orca Slicer), found by its letters and digits
// alone, up to the 32 keys it reads as one word. `problem` is what the first line that is no such word says.
inline std::vector<std::string> EnglishPhrases(const std::string& text, std::string* problem = nullptr) {
  std::vector<std::string> words;
  std::istringstream lines(text);
  std::string line;
  for (int number = 1; std::getline(lines, line); number++) {
    if (number == 1 && line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
    size_t first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos || line[first] == '#') continue;
    std::string word = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
    size_t letters = 0, digits = 0;
    bool ascii = true;
    for (char c : word) {
      letters += (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
      digits += c >= '0' && c <= '9';
      ascii = ascii && c >= ' ' && c <= '~';
    }
    if (ascii && letters && letters + digits >= 2 && letters + digits <= 32) {
      words.push_back(std::move(word));
    } else if (problem && problem->empty()) {
      *problem = "英文自訂詞第 " + std::to_string(number) + " 行的「" + word + "」無法辨識，不會出現";
    }
  }
  return words;
}

inline std::string JapaneseAliases(const std::string& text) {
  std::istringstream lines(text);
  std::string result;
  for (std::string line; std::getline(lines, line);) {
    SharedPhrase phrase(line);
    if (phrase.word.empty() || phrase.kana.empty()) continue;
    std::string normalized;
    for (size_t i = 0; i < phrase.kana.size();) {
      size_t start = i;
      auto cp = NextCodePoint(phrase.kana, i);
      if (cp == '-') continue;
      if ((cp < 0x3041 || cp > 0x3096) && cp != 0x30fc) {
        normalized.clear();
        break;
      }
      if (!normalized.empty()) normalized += '-';
      normalized.append(phrase.kana, start, i - start);
    }
    if (!normalized.empty()) result += phrase.word + " " + normalized + "\n";
  }
  return result;
}

// The shape engine supplies its own character table. Never index a partial phrase.
inline std::unordered_map<std::string, std::vector<std::string>> ShapePhrases(
    const std::string& text, const std::unordered_map<char32_t, std::string>& codes, bool quick) {
  std::unordered_map<std::string, std::vector<std::string>> index;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    SharedPhrase phrase(line);
    if (!phrase.zhuyin || !phrase.pinyin) continue;
    std::string key;
    for (size_t i = 0; i < phrase.word.size();) {
      auto it = codes.find(NextCodePoint(phrase.word, i));
      if (it == codes.end() || it->second.empty()) { key.clear(); break; }
      const auto& code = it->second;
      if (!key.empty()) key += '-';
      key += quick && code.size() > 2 ? code.substr(0, 1) + code.back() : code;
    }
    if (!key.empty()) index[key].push_back(phrase.word);
  }
  return index;
}

}  // namespace ProjectKey
