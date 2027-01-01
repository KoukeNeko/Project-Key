// The characters Cangjie (倉頡, fifth generation) and Quick (速成) codes spell, from core/data/cangjie-input.inc
// (tools/compile-cangjie-input.py). A code is one to five letters and lists its characters most used first.
// Quick's codes are not a table of their own: the first and last letters of Cangjie's (one letter is its own), which
// the table of ibus-table-chinese's quick5 agrees with for every one of its characters.
// Header only, as it is the data it holds: whoever includes it compiles the table in.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "common/Utf8.h"

namespace ProjectKey {

class CangjieTable {
 public:
  enum class Method { kCangjie, kQuick };

  static constexpr size_t kMaxKeys = 5, kMaxQuickKeys = 2;

  static constexpr size_t MaxKeys(Method method) { return method == Method::kQuick ? kMaxQuickKeys : kMaxKeys; }
  static constexpr bool IsKey(char key) { return key >= 'a' && key <= 'z'; }

  // The characters these keys spell, most used first; none when they are no code (too many, or not letters).
  static std::vector<std::string> Candidates(Method method, std::string_view keys) {
    std::vector<std::string> found;
    if (keys.empty() || keys.size() > MaxKeys(method) || !std::ranges::all_of(keys, IsKey)) return found;
    if (method == Method::kCangjie) {
      const uint64_t code = Pack(keys);
      auto table = Entries();
      auto from = std::lower_bound(table.begin(), table.end(), code << kCodeShift);
      for (; from != table.end() && *from >> kCodeShift == code; ++from) found.push_back(EncodeUtf8(*from & kCodePointMask));
    } else if (auto it = QuickIndex().find(Pack(keys)); it != QuickIndex().end()) {
      for (uint64_t entry : it->second) found.push_back(EncodeUtf8(entry & kCodePointMask));
    }
    return found;
  }

  // The mark a key types in 倉, full-width as Chinese input methods have them; empty for a key that types itself.
  static std::string_view Punctuation(char key) {
    switch (key) {
      case ',': return "，";
      case '.': return "。";
      case ';': return "；";
      case ':': return "：";
      case '!': return "！";
      case '?': return "？";
      case '\'': case '\\': return "、";
      case '[': return "「";
      case ']': return "」";
      case '{': return "『";
      case '}': return "』";
      case '(': return "（";
      case ')': return "）";
      case '<': return "《";
      case '>': return "》";
      case '~': return "～";
      default: return {};
    }
  }

  // The keys as the roots on their key caps: ab is 日月.
  static std::string Radicals(std::string_view keys) {
    static constexpr std::string_view roots[] = {"日", "月", "金", "木", "水", "火", "土", "竹", "戈", "十", "大", "中", "一",
                                                 "弓", "人", "心", "手", "口", "尸", "廿", "山", "女", "田", "難", "卜", "重"};
    std::string shown;
    for (char key : keys) shown += IsKey(key) ? roots[key - 'a'] : std::string_view(&key, 1);
    return shown;
  }

 private:
  // An entry is code << 38 | rank << 21 | code point; the code is five letters of 5 bits, the first highest.
  static constexpr int kCodeShift = 38, kRankShift = 21;
  static constexpr uint64_t kCodePointMask = (1u << kRankShift) - 1;

  static std::span<const uint64_t> Entries() {
    static constexpr uint64_t table[] = {
#include "../../../data/cangjie-input.inc"
    };
    return table;
  }

  // The letters as a code: a is 1, and the places after the last stay 0.
  static uint64_t Pack(std::string_view keys) {
    uint64_t code = 0;
    for (size_t i = 0; i < keys.size(); i++) code |= static_cast<uint64_t>(keys[i] - 'a' + 1) << (5 * (kMaxKeys - 1 - i));
    return code;
  }

  // Quick's codes to their entries by rank, a character once where several of its codes share the first and last letter.
  static const std::unordered_map<uint64_t, std::vector<uint64_t>>& QuickIndex() {
    static const auto index = [] {
      std::unordered_map<uint64_t, std::vector<uint64_t>> quick;
      for (uint64_t entry : Entries()) {
        const uint64_t code = entry >> kCodeShift;
        size_t length = kMaxKeys;
        while (!(code >> (5 * (kMaxKeys - length)) & 31)) length--;
        const uint64_t first = code >> (5 * (kMaxKeys - 1)) & 31, last = code >> (5 * (kMaxKeys - length)) & 31;
        auto& bucket = quick[length == 1 ? first << (5 * (kMaxKeys - 1)) : first << (5 * (kMaxKeys - 1)) | last << (5 * (kMaxKeys - 2))];
        bucket.push_back(entry & ((1ull << kCodeShift) - 1));  // rank << 21 | code point
      }
      for (auto& [code, bucket] : quick) {
        std::sort(bucket.begin(), bucket.end());
        bucket.erase(std::unique(bucket.begin(), bucket.end()), bucket.end());
      }
      return quick;
    }();
    return index;
  }
};

}  // namespace ProjectKey
