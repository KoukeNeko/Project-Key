// PKLX0001, produced by tools/compile-lexicon.py. All offsets are section
// relative, all integers little endian. Records are not necessarily aligned.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "MemoryMappedFile.h"
#include "common/FileReads.h"

namespace ProjectKey {

class FlatLexicon {
 public:
  struct Range {
    uint32_t first, end;
  };
  struct Entry {
    uint32_t word;
    std::string_view value;
    double score;
  };

  bool loaded() const { return file_.data() != nullptr; }
  void release() const { pages_.release(0, file_.length()); }

  void load(const std::string& path, std::string_view source, const FileReads& sourcePages) {
    pages_.close();
    file_.close();
    symOffsets_.clear();
    symPool_.clear();
    scoresCache_.clear();
    if (std::endian::native != std::endian::little || source.empty() || !file_.open(path.c_str())) return;
    pages_.open(path.c_str(), file_.data());
    if (!parse(source, sourcePages)) {
      pages_.close();
      file_.close();
      symOffsets_.clear();
      symPool_.clear();
      scoresCache_.clear();
    } else {
      release();
    }
  }

  Range find(std::string_view reading) const {
    if (!loaded()) return {};
    std::vector<uint16_t> key;
    if (!encode(reading, key, false)) return {};
    const size_t group = lowerBound(key);
    if (group == groupCount() || compare(group, key) != 0) return {};
    Range range{read<uint32_t>(groups_, group * 8 + 4), read<uint32_t>(groups_, group * 8 + 12)};
    if (range.first > range.end || range.end > entries_.size() / 6) return {};
    return range;
  }

  struct ReadingConstraint {
    std::string symbols;
    bool anyTone = false;
    bool anySyllable = false;
  };

  // UTF-8 byte order ("ˇ"=CB 87 < "ˊ"=CB 8A < "ˋ"=CB 8B < "˙"=CB 99) matches dictionary and symbol-ID order.
  static constexpr const char* kTones[5] = {"", "ˇ", "ˊ", "ˋ", "˙"};

  // Single source of truth for matching one syllable against a ReadingConstraint (used by both
  // FlatLexicon's prefix-pruned DFS and Lexicon's fallback / user-phrase matching).
  static bool matchesSyllable(const ReadingConstraint& c, std::string_view syl) {
    if (!c.anyTone) return syl == c.symbols;
    if (syl.size() < c.symbols.size() || syl.substr(0, c.symbols.size()) != c.symbols) return false;
    const std::string_view rest = syl.substr(c.symbols.size());
    if (c.anySyllable) return true;
    for (const char* mark : kTones) {
      if (rest == mark) return true;
    }
    return false;
  }

  // Selects up to `topK` highest-scoring distinct matching readings directly from the compact
  // 6-byte `entries_` table without decoding losing reading strings or touching `wordsTable_`.
  // Callers expand the returned readings through Lexicon::getUnigrams() so all filtering rules stay in one place.
  void matchTopReadings(const std::vector<ReadingConstraint>& pattern, size_t topK,
                        std::vector<std::string>& out) const {
    out.clear();
    if (!loaded() || pattern.empty() || topK == 0) return;
    struct GroupScore {
      uint32_t group = 0;
      double score = 0.0;
    };
    auto cmpHeap = [](const GroupScore& a, const GroupScore& b) {
      return a.score != b.score ? a.score > b.score : a.group < b.group;
    };
    std::vector<GroupScore> heap;
    heap.reserve(topK + 1);
    const size_t totalEntries = entries_.size() / 6;
    const size_t totalScores = scoresCache_.size();
    forEachMatchingGroup(pattern, [&](size_t g) -> bool {
      const uint32_t begin = read<uint32_t>(groups_, g * 8 + 4);
      const uint32_t end = read<uint32_t>(groups_, g * 8 + 12);
      if (begin >= end || end > totalEntries) return true;
      double bestScore = -std::numeric_limits<double>::infinity();
      for (uint32_t i = begin; i < end; ++i) {
        const uint16_t sIdx = read<uint16_t>(entries_, static_cast<size_t>(i) * 6 + 4);
        if (sIdx < totalScores && scoresCache_[sIdx] > bestScore) bestScore = scoresCache_[sIdx];
      }
      if (!std::isfinite(bestScore)) return true;
      const GroupScore gs{static_cast<uint32_t>(g), bestScore};
      if (heap.size() < topK) {
        heap.push_back(gs);
        std::push_heap(heap.begin(), heap.end(), cmpHeap);
      } else if (bestScore > heap.front().score) {
        std::pop_heap(heap.begin(), heap.end(), cmpHeap);
        heap.back() = gs;
        std::push_heap(heap.begin(), heap.end(), cmpHeap);
      }
      return true;
    });
    // Restore dictionary (group) order so equal-score words keep the exact reading order of a full scan.
    std::sort(heap.begin(), heap.end(), [](const GroupScore& a, const GroupScore& b) {
      return a.group < b.group;
    });
    out.reserve(heap.size());
    std::string reading;
    for (const auto& gs : heap) {
      if (decodeReading(gs.group, reading)) out.push_back(reading);
    }
  }

  // Exact prefix-pruned search over sorted symbol-ID groups for a multi-syllable reading pattern
  // (handles exact syllables, 5-tone toneless syllables, and abbreviated initial wildcards without
  // scanning unrelated multi-syllable subtrees). If `limit > 0`, stops after `limit` matches.
  void matchReadings(const std::vector<ReadingConstraint>& pattern, std::vector<std::string>& out,
                     size_t limit = 0) const {
    if (!loaded() || pattern.empty()) return;
    forEachMatchingGroup(pattern, [&](size_t g) -> bool {
      std::string reading;
      if (decodeReading(g, reading)) out.push_back(std::move(reading));
      return !(limit && out.size() >= limit);
    });
  }

  // All complete syllables before the final partial syllable match exactly.
  // Bound the last one by its range of symbol IDs, skipping other lengths
  // before materializing any spelling.
  void readings(std::string_view prefix, size_t length, std::vector<std::string>& out) const {
    if (!loaded() || !length) return;
    if (length == 1) {
      // Single-syllable prefix scan: probe each matching symbol ID directly (O(k log G)) instead of linearly
      // scanning tens of thousands of multi-syllable groups sharing the same leading syllable.
      const uint16_t loSym = symbolLowerBound(prefix);
      std::string upper(prefix);
      upper.push_back(static_cast<char>(0xff));
      const uint16_t hiSym = symbolLowerBound(upper);
      std::vector<uint16_t> one(1);
      for (uint16_t sym = loSym; sym < hiSym; ++sym) {
        one[0] = sym;
        const size_t group = lowerBound(one);
        if (group < groupCount() && compare(group, one) == 0) {
          out.emplace_back(symbolAt(sym));
        }
      }
      return;
    }
    std::vector<uint16_t> key;
    if (!encode(prefix, key, true)) return;
    const size_t first = lowerBound(key);
    const size_t last = prefix.rfind('-');
    std::string upper(prefix.substr(last == std::string_view::npos ? 0 : last + 1));
    upper.push_back(static_cast<char>(0xff));
    key.back() = symbolLowerBound(upper);
    const size_t end = lowerBound(key);
    for (size_t group = first; group < end; ++group) {
      const auto ids = groupKey(group);
      if (ids.size() / 2 != length) continue;
      std::string reading;
      if (!decodeReading(group, reading)) return;
      out.push_back(std::move(reading));
    }
  }

  bool decodeReading(size_t group, std::string& reading) const {
    if (!loaded() || group >= groupCount()) return false;
    const auto ids = groupKey(group);
    reading.clear();
    for (size_t i = 0; i < ids.size() / 2; ++i) {
      const auto id = read<uint16_t>(ids, i * 2);
      if (id >= symbols_) return false;
      if (i) reading += '-';
      reading += symbolAt(id);
    }
    return !reading.empty();
  }

  std::string_view word(uint32_t id) const {
    if (!loaded() || id >= words_) return {};
    return stringAt(wordsTable_, words_, id);
  }

  template <class Visit>
  void scan(Visit visit) const {
    if (!loaded()) return;
    std::string reading;
    for (size_t group = 0; group < groupCount(); ++group) {
      if (!decodeReading(group, reading) || reading.front() == '_') continue;
      const auto begin = read<uint32_t>(groups_, group * 8 + 4);
      const auto end = read<uint32_t>(groups_, group * 8 + 12);
      if (end > entries_.size() / 6) return;
      for (auto i = begin; i < end; ++i) {
        const Entry item = entry(i);
        if (!item.value.empty()) visit(reading, item.value, item.score, static_cast<uint32_t>(group), item.word);
      }
    }
  }

  Entry entry(uint32_t index) const {
    const size_t pos = size_t{index} * 6;
    if (pos + 6 > entries_.size()) return {};
    const auto word = read<uint32_t>(entries_, pos);
    const size_t score = read<uint16_t>(entries_, pos + 4);
    if (word >= words_ || score >= scoresCache_.size()) return {};
    return {word, stringAt(wordsTable_, words_, word), scoresCache_[score]};
  }

 private:
  std::string_view symbolAt(uint32_t id) const {
    if (id >= symbols_) return {};
    const uint32_t begin = symOffsets_[id];
    const uint32_t end = symOffsets_[id + 1];
    return std::string_view(symPool_.data() + begin, end - begin);
  }

  template <class Fn>
  void forEachMatchingGroup(const std::vector<ReadingConstraint>& pattern, Fn&& fn) const {
    const size_t L = pattern.size();
    std::vector<std::vector<std::pair<uint16_t, uint16_t>>> symRanges(L);
    for (size_t d = 0; d < L; ++d) {
      const auto& c = pattern[d];
      if (!c.anyTone) {
        const uint16_t id = symbolLowerBound(c.symbols);
        if (id >= symbols_ || symbolAt(id) != c.symbols) return;
        symRanges[d].push_back({id, static_cast<uint16_t>(id + 1)});
      } else if (!c.anySyllable) {
        std::string cand;
        cand.reserve(c.symbols.size() + 2);
        for (const char* mark : kTones) {
          cand.assign(c.symbols);
          cand.append(mark);
          const uint16_t id = symbolLowerBound(cand);
          if (id < symbols_ && symbolAt(id) == cand) {
            symRanges[d].push_back({id, static_cast<uint16_t>(id + 1)});
          }
        }
        if (symRanges[d].empty()) return;
      } else {
        const uint16_t lo = symbolLowerBound(c.symbols);
        std::string upper(c.symbols);
        upper.push_back(static_cast<char>(0xff));
        const uint16_t hi = symbolLowerBound(upper);
        if (lo >= hi) return;
        symRanges[d].push_back({lo, hi});
      }
    }

    std::vector<uint16_t> keyBuf;
    keyBuf.reserve(L);
    bool keepGoing = true;
    auto dfs = [&](auto&& self, size_t d, size_t gFirst, size_t gEnd) -> void {
      if (!keepGoing || gFirst >= gEnd) return;
      if (d == L) {
        if (groupKey(gFirst).size() / 2 == L) keepGoing = fn(gFirst);
        return;
      }
      if (groupKey(gFirst).size() / 2 == d) {
        ++gFirst;
        if (gFirst >= gEnd) return;
      }
      keyBuf.push_back(0);
      for (const auto& [loSym, hiSym] : symRanges[d]) {
        if (!keepGoing) break;
        keyBuf.back() = loSym;
        const size_t loG = lowerBoundIn(gFirst, gEnd, keyBuf);
        size_t hiG = gEnd;
        if (hiSym < symbols_) {
          keyBuf.back() = hiSym;
          hiG = lowerBoundIn(loG, gEnd, keyBuf);
        }
        size_t g = loG;
        while (g < hiG && keepGoing) {
          const auto gk = groupKey(g);
          if (gk.size() / 2 <= d) {
            ++g;
            continue;
          }
          const uint16_t s = read<uint16_t>(gk, 2 * d);
          size_t nextG = hiG;
          if (loSym + 1 < hiSym && static_cast<uint32_t>(s) + 1 < hiSym) {
            keyBuf.back() = static_cast<uint16_t>(s + 1);
            nextG = lowerBoundIn(g, hiG, keyBuf);
          }
          keyBuf.back() = s;
          self(self, d + 1, g, nextG);
          g = nextG > g ? nextG : g + 1;
        }
      }
      keyBuf.pop_back();
    };
    dfs(dfs, 0, 0, groupCount());
  }

  uint16_t symbolLowerBound(std::string_view text) const {
    uint32_t lo = 0, hi = symbols_;
    while (lo < hi) {
      const auto mid = lo + (hi - lo) / 2;
      if (symbolAt(mid) < text) lo = mid + 1;
      else hi = mid;
    }
    return static_cast<uint16_t>(lo);
  }

  bool encode(std::string_view reading, std::vector<uint16_t>& key, bool partial) const {
    for (;;) {
      const size_t sep = reading.find('-');
      const auto syllable = reading.substr(0, sep);
      const auto id = symbolLowerBound(syllable);
      if (id == symbols_) return false;
      if ((!partial || sep != std::string_view::npos) && symbolAt(id) != syllable) return false;
      key.push_back(id);
      if (sep == std::string_view::npos) return true;
      reading.remove_prefix(sep + 1);
    }
  }

  size_t groupCount() const { return groups_.size() / 8 - 1; }
  std::string_view groupKey(size_t group) const {
    const uint32_t from = read<uint32_t>(groups_, group * 8);
    const uint32_t to = read<uint32_t>(groups_, group * 8 + 8);
    if (from > to || to > keys_.size()) return {};
    return keys_.substr(from, to - from);
  }
  int compare(size_t group, const std::vector<uint16_t>& key) const {
    const auto ids = groupKey(group);
    const size_t count = ids.size() / 2;
    for (size_t i = 0; i < std::min(count, key.size()); ++i) {
      const int delta = static_cast<int>(read<uint16_t>(ids, 2 * i)) - key[i];
      if (delta) return delta;
    }
    return (count > key.size()) - (count < key.size());
  }
  size_t lowerBoundIn(size_t lo, size_t hi, const std::vector<uint16_t>& key) const {
    while (lo < hi) {
      const auto mid = lo + (hi - lo) / 2;
      if (compare(mid, key) < 0) lo = mid + 1;
      else hi = mid;
    }
    return lo;
  }
  size_t lowerBound(const std::vector<uint16_t>& key) const { return lowerBoundIn(0, groupCount(), key); }

  // Borrow a bounded cache page for sparse reads. Consume the returned
  // spelling before the next lookup, including a lookup in another file.
  const char* view(const char* p, size_t size) const {
    const size_t offset = static_cast<size_t>(p - file_.data());
    const size_t inPage = offset % 4096;
    if (size > 4096 - inPage) return pages_.view(p, size);
    const size_t length = std::min<size_t>(4096, file_.length() - (offset - inPage));
    return pages_.view(p - inPage, length) + inPage;
  }
  template <class T>
  T read(std::string_view bytes, size_t pos) const {
    if (pos > bytes.size() || sizeof(T) > bytes.size() - pos) return T{};
    T value;
    std::memcpy(&value, view(bytes.data() + pos, sizeof value), sizeof value);
    return value;
  }
  std::string_view stringAt(std::string_view table, uint32_t count, uint32_t id) const {
    const auto begin = read<uint32_t>(table, size_t{id} * 4);
    const auto end = read<uint32_t>(table, size_t{id} * 4 + 4);
    const auto pool = table.substr((size_t{count} + 1) * 4);
    if (begin > end || end > pool.size()) return {};
    if (begin == end) return {};
    return {view(pool.data() + begin, end - begin), end - begin};
  }

  // Adler-32 binds the optional index to the exact source and detects damaged
  // builds. Release checked pages incrementally to bound startup residency.
  static uint32_t checksum(std::string_view data, const FileReads& pages, size_t offset) {
    uint32_t a = 1, b = 0;
    size_t released = 0;
    while (!data.empty()) {
      const size_t n = std::min<size_t>(5552, data.size());
      for (unsigned char c : data.substr(0, n)) {
        a += c;
        b += a;
      }
      a %= 65521;
      b %= 65521;
      data.remove_prefix(n);
      offset += n;
      constexpr size_t chunk = 1 << 20;
      if (offset - released >= chunk) {
        pages.release(released, chunk);
        released += chunk;
      }
    }
    return (b << 16) | a;
  }

  bool parse(std::string_view source, const FileReads& sourcePages) {
    std::string_view data(file_.data(), file_.length());
    if (data.size() < 52 || !data.starts_with("PKLX0001") ||
        read<uint32_t>(data, 8) != source.size() ||
        read<uint32_t>(data, 12) != checksum(source, sourcePages, 0) ||
        read<uint32_t>(data, 16) != checksum(data.substr(20), pages_, 20)) return false;
    symbols_ = read<uint32_t>(data, 20);
    words_ = read<uint32_t>(data, 24);
    std::string_view symbolsTable, scores;
    size_t pos = 52, sizeAt = 28;
    for (auto part : {&symbolsTable, &groups_, &keys_, &entries_, &wordsTable_, &scores}) {
      const auto size = read<uint32_t>(data, sizeAt);
      if (size > data.size() - pos) return false;
      *part = data.substr(pos, size);
      sizeAt += 4;
      pos += size;
    }
    if (!(pos == data.size() && symbols_ <= UINT16_MAX && symbols_ < symbolsTable.size() / 4 &&
          words_ < wordsTable_.size() / 4 && groups_.size() >= 8 && groups_.size() % 8 == 0 &&
          keys_.size() % 2 == 0 && entries_.size() % 6 == 0 && scores.size() % 8 == 0)) {
      return false;
    }
    // Cache the tiny symbols table (~27 KiB) and scores table (~104 KiB) in RAM so binary searches
    // and top-K wildcard scans avoid per-element FileReads lookups.
    const size_t offBytes = (static_cast<size_t>(symbols_) + 1) * sizeof(uint32_t);
    symOffsets_.resize(static_cast<size_t>(symbols_) + 1);
    const size_t poolBytes = symbolsTable.size() - offBytes;
    for (size_t i = 0; i < symOffsets_.size(); ++i) {
      symOffsets_[i] = read<uint32_t>(symbolsTable, i * sizeof(uint32_t));
      if (symOffsets_[i] > poolBytes || (i > 0 && symOffsets_[i] < symOffsets_[i - 1])) {
        symOffsets_.clear();
        return false;
      }
    }
    symPool_.resize(poolBytes);
    for (size_t off = 0; off < poolBytes;) {
      const size_t take = std::min<size_t>(4096, poolBytes - off);
      const char* src = view(symbolsTable.data() + offBytes + off, take);
      std::copy_n(src, take, symPool_.data() + off);
      off += take;
    }
    const size_t numScores = scores.size() / sizeof(double);
    scoresCache_.resize(numScores);
    for (size_t i = 0; i < numScores; ++i) {
      scoresCache_[i] = read<double>(scores, i * sizeof(double));
    }
    return true;
  }

  McBopomofo::MemoryMappedFile file_;
  FileReads pages_;
  uint32_t symbols_ = 0, words_ = 0;
  std::string_view groups_, keys_, entries_, wordsTable_;
  std::vector<uint32_t> symOffsets_;
  std::string symPool_;
  std::vector<double> scoresCache_;
};

}  // namespace ProjectKey
