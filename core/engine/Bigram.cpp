#include "Bigram.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <fstream>

#include <sys/mman.h>

namespace ProjectKey {

namespace {

template <typename T>
void Write(std::ofstream& out, const T& value) {
  out.write(reinterpret_cast<const char*>(&value), sizeof value);
}

// Records start at any offset in the file, so they are read byte by byte, not as Pairs.
uint64_t KeyAt(const char* record) {
  uint64_t key;
  std::memcpy(&key, record + offsetof(Bigram::Pair, key), sizeof key);
  return key;
}

}  // namespace

bool Bigram::load(const std::string& path) {
  offsets_.clear();
  slots_.clear();
  pairs_ = triples_ = {};
  // The pair and triple tables stay in the mapped file: the system can drop those pages
  // under memory pressure, which an iOS keyboard needs.
  file_.close();
  if (!file_.open(path.c_str())) return false;
  reads_.open(path.c_str(), file_.data());
  const char* at = file_.data();
  const char* end = at + file_.length();
  auto take = [&](void* value, size_t size) {
    if (static_cast<size_t>(end - at) < size) return false;
    std::memcpy(value, at, size);
    at += size;
    return true;
  };
  auto table = [&](Table& table) {
    uint32_t count = 0;
    if (!take(&count, sizeof count) || static_cast<size_t>(end - at) / sizeof(Pair) < count) return false;
    table = {at, count, {}, &reads_};
    table.groups.reserve((count + kGroup - 1) / kGroup);
    for (size_t i = 0; i < count; i += kGroup) {
      table.groups.push_back(KeyAt(at + i * sizeof(Pair)));
      // Every 16 MB read goes back, or the whole file is in memory at once while a program starts.
      if (i / kGroup % 4096 == 4095) madvise(const_cast<char*>(file_.data()), at + i * sizeof(Pair) - file_.data(), MADV_DONTNEED);
    }
    at += count * sizeof(Pair);
    return true;
  };
  auto fail = [&] {
    offsets_.clear();
    slots_.clear();
    pairs_ = {};
    file_.close();
    reads_.close();
    return false;
  };
  char magic[sizeof kMagic];
  if (!take(magic, sizeof magic) || std::memcmp(magic, kMagic, sizeof kMagic) != 0) return fail();
  uint32_t wordCount = 0;
  if (!take(&wordCount, sizeof wordCount)) return fail();
  offsets_.reserve(std::min<size_t>(wordCount, (end - at) / sizeof(uint16_t)));  // a word is at least its length
  for (uint32_t id = 0; id < wordCount; id++) {
    uint16_t length = 0;
    if (static_cast<size_t>(at - file_.data()) > UINT32_MAX) return fail();
    offsets_.push_back(static_cast<uint32_t>(at - file_.data()));
    if (!take(&length, sizeof length) || static_cast<size_t>(end - at) < length) return fail();
    at += length;
  }
  slots_.assign(std::bit_ceil(offsets_.size() * 2 + 1), 0);  // at most half full
  for (uint32_t id = 0; id < offsets_.size(); id++) {
    uint32_t& slot = slots_[slotOf(word(id))];
    if (!slot) slot = id + 1;  // a repeated word keeps its first id
  }
  if (!table(pairs_)) return fail();
  if (!table(triples_)) triples_ = {};  // a bigram-only model
  releasePages();  // loading read every page; lookups read back only the groups they need
  return true;
}

void Bigram::releasePages() const {
  // The pages stay in the system's file cache, so the next lookups map them back cheaply.
  if (file_.data()) madvise(const_cast<char*>(file_.data()), file_.length(), MADV_DONTNEED);
}

bool Bigram::save(const std::string& path, const std::vector<std::string>& words, const std::vector<Pair>& pairs,
                  const std::vector<Pair>& triples) {
  std::ofstream out(path, std::ios::binary);
  out.write(kMagic, sizeof kMagic);
  Write(out, static_cast<uint32_t>(words.size()));
  for (const std::string& word : words) {
    Write(out, static_cast<uint16_t>(word.size()));
    out.write(word.data(), static_cast<std::streamsize>(word.size()));
  }
  Write(out, static_cast<uint32_t>(pairs.size()));
  out.write(reinterpret_cast<const char*>(pairs.data()), static_cast<std::streamsize>(pairs.size() * sizeof(Pair)));
  if (!triples.empty()) {
    Write(out, static_cast<uint32_t>(triples.size()));
    out.write(reinterpret_cast<const char*>(triples.data()), static_cast<std::streamsize>(triples.size() * sizeof(Pair)));
  }
  return static_cast<bool>(out);
}

void Bigram::readAhead() const {
  if (file_.data()) madvise(const_cast<char*>(file_.data()), file_.length(), MADV_WILLNEED);  // advice: failing it changes nothing
}

std::string_view Bigram::word(uint32_t id) const {
  const char* at = file_.data() + offsets_[id];
  uint16_t length;
  std::memcpy(&length, at, sizeof length);
  return {at + sizeof length, length};
}

size_t Bigram::slotOf(std::string_view word) const {
  size_t mask = slots_.size() - 1, slot = std::hash<std::string_view>()(word) & mask;
  while (slots_[slot] && this->word(slots_[slot] - 1) != word) slot = (slot + 1) & mask;
  return slot;
}

std::optional<uint32_t> Bigram::id(const std::string& word) const {
  uint32_t slot = slots_.empty() ? 0 : slots_[slotOf(word)];
  if (!slot) return std::nullopt;
  return slot - 1;
}

namespace {
std::optional<double> Find(const Bigram::Table& table, uint64_t key) {
  // The group of the last record whose key is not above `key`.
  size_t group = std::upper_bound(table.groups.begin(), table.groups.end(), key) - table.groups.begin();
  if (group == 0) return std::nullopt;
  size_t first = (group - 1) * Bigram::kGroup, count = std::min(Bigram::kGroup, table.count - first);
  char buffer[Bigram::kGroup * sizeof(Bigram::Pair)];
  const char* records = table.reads->at(table.data + first * sizeof(Bigram::Pair), count * sizeof(Bigram::Pair), buffer);
  size_t low = 0, high = count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (KeyAt(records + middle * sizeof(Bigram::Pair)) < key) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  const char* record = records + low * sizeof(Bigram::Pair);
  if (low == count || KeyAt(record) != key) return std::nullopt;  // past the group: a key above `key`
  float probability;
  std::memcpy(&probability, record + offsetof(Bigram::Pair, log10Probability), sizeof probability);
  return probability;
}
}  // namespace

std::optional<double> Bigram::log10Probability(uint32_t previous, uint32_t next) const {
  return Find(pairs_, static_cast<uint64_t>(previous) << 32 | next);
}

std::optional<double> Bigram::log10Probability(uint32_t first, uint32_t second, uint32_t next) const {
  return Find(triples_, TripleKey(first, second, next));
}

}  // namespace ProjectKey
