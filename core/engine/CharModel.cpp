#include "CharModel.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <optional>
#include <utility>

#include <sys/mman.h>

#include "Utf8.h"

namespace ProjectKey {

namespace {

// A character the text never had.
constexpr double kUnseen = 1e-8;

void WriteTable(std::ofstream& out, const std::vector<CharModel::Record>& records) {
  uint32_t count = static_cast<uint32_t>(records.size());
  out.write(reinterpret_cast<const char*>(&count), sizeof count);
  out.write(reinterpret_cast<const char*>(records.data()), static_cast<std::streamsize>(count * sizeof(CharModel::Record)));
}

// Records start at any offset in the file, so they are read byte by byte.
uint64_t KeyAt(const char* record) {
  uint64_t key;
  std::memcpy(&key, record + offsetof(CharModel::Record, key), sizeof key);
  return key;
}

// The first record in [low, high) whose key is not below `key`, and its bytes when the records the search read
// (into `buffer`, room for kGroup of them) hold it, else nullptr.
std::pair<size_t, const char*> Search(const CharModel::Table& table, uint64_t key, size_t low, size_t high, char* buffer) {
  // That record in the whole table is past the last group starting below `key` and not past the
  // first group starting at or above it; in [low, high) it is that one clamped.
  size_t group = std::lower_bound(table.groups.begin(), table.groups.end(), key) - table.groups.begin();
  size_t from = group > 0 ? (group - 1) * CharModel::kGroup + 1 : 0, to = std::min(group * CharModel::kGroup, table.count);
  // The records the search reads, [first, end).
  const size_t first = from, end = to;
  const char* records = table.data + first * sizeof(CharModel::Record);
  if (first < end) records = table.reads->at(records, (end - first) * sizeof(CharModel::Record), buffer);
  while (from < to) {
    size_t middle = from + (to - from) / 2;
    if (KeyAt(records + (middle - first) * sizeof(CharModel::Record)) < key) {
      from = middle + 1;
    } else {
      to = middle;
    }
  }
  const size_t at = std::clamp(from, low, high);
  return {at, at >= first && at < end ? records + (at - first) * sizeof(CharModel::Record) : nullptr};
}

size_t LowerBound(const CharModel::Table& table, uint64_t key, size_t low, size_t high) {
  char buffer[CharModel::kGroup * sizeof(CharModel::Record)];
  return Search(table, key, low, high, buffer).first;
}

std::optional<double> Find(const CharModel::Table& table, uint64_t key, size_t low = 0, size_t high = SIZE_MAX) {
  high = std::min(high, table.count);
  // A read of the record alone would take another of FileReads' cache blocks: a third of all reads, most of them misses.
  char records[CharModel::kGroup * sizeof(CharModel::Record)];
  auto [at, record] = Search(table, key, low, high, records);
  if (at == high) return std::nullopt;
  char buffer[sizeof(CharModel::Record)];
  if (!record) record = table.reads->at(table.data + at * sizeof(CharModel::Record), sizeof buffer, buffer);
  if (KeyAt(record) != key) return std::nullopt;
  float value;
  std::memcpy(&value, record + offsetof(CharModel::Record, value), sizeof value);
  return value;
}

// [first, last) of the records whose key, shifted right by `shift`, is `prefix`.
void RangeOf(const CharModel::Table& table, uint64_t prefix, int shift, uint32_t range[2]) {
  range[0] = static_cast<uint32_t>(LowerBound(table, prefix << shift, 0, table.count));
  range[1] = static_cast<uint32_t>(LowerBound(table, (prefix + 1) << shift, range[0], table.count));
}

}  // namespace

bool CharModel::load(const std::string& path) {
  unigrams_ = bigramContexts_ = bigrams_ = trigramContexts_ = trigrams_ = {};
  // The tables stay in the mapped file: the system can drop those pages under memory
  // pressure, which an iOS keyboard needs.
  file_.close();
  if (!file_.open(path.c_str())) return false;
  reads_.open(path.c_str(), file_.data());
  const char* at = file_.data();
  const char* end = at + file_.length();
  bool ok = file_.length() >= sizeof kMagic && std::memcmp(at, kMagic, sizeof kMagic) == 0;
  at += sizeof kMagic;
  for (Table* table : {&unigrams_, &bigramContexts_, &bigrams_, &trigramContexts_, &trigrams_}) {
    uint32_t count = 0;
    ok = ok && static_cast<size_t>(end - at) >= sizeof count;
    if (ok) std::memcpy(&count, at, sizeof count);
    ok = ok && static_cast<size_t>(end - at - sizeof count) / sizeof(Record) >= count;
    if (!ok) break;
    *table = {at + sizeof count, count, {}, &reads_};
    table->groups.reserve((count + kGroup - 1) / kGroup);
    for (size_t i = 0; i < count; i += kGroup) {
      table->groups.push_back(KeyAt(table->data + i * sizeof(Record)));
      // Every 16 MB read goes back, or the whole file is in memory at once while a program starts.
      if (i / kGroup % 4096 == 4095) reads_.release(0, table->data + i * sizeof(Record) - file_.data());
    }
    at += sizeof count + count * sizeof(Record);
  }
  if (!ok) {
    unigrams_ = bigramContexts_ = bigrams_ = trigramContexts_ = trigrams_ = {};
    file_.close();
    reads_.close();
    return false;
  }
  entries_.clear();
  entries_.reserve(unigrams_.count);
  for (size_t i = 0; i < unigrams_.count; i++) {
    const char* record = unigrams_.data + i * sizeof(Record);
    uint32_t c = static_cast<uint32_t>(KeyAt(record));
    Entry& entry = entries_[c];
    std::memcpy(&entry.probability, record + offsetof(Record, value), sizeof entry.probability);
    entry.backoff = static_cast<float>(Find(bigramContexts_, c).value_or(-1));
    RangeOf(bigrams_, c, kBits, entry.bigrams);
    RangeOf(trigramContexts_, c, kBits, entry.trigramContexts);
    RangeOf(trigrams_, c, 2 * kBits, entry.trigrams);
  }
  // The start of a run is no character the text has, but it begins pairs and triples.
  Entry& boundary = entries_[kBoundary];
  boundary.backoff = static_cast<float>(Find(bigramContexts_, kBoundary).value_or(-1));
  RangeOf(bigrams_, kBoundary, kBits, boundary.bigrams);
  RangeOf(trigramContexts_, kBoundary, kBits, boundary.trigramContexts);
  RangeOf(trigrams_, kBoundary, 2 * kBits, boundary.trigrams);
  releasePages();  // loading read every page; lookups read back only the groups they need
  return true;
}

void CharModel::releasePages() const {
  // The pages stay in the system's file cache, so the next lookups map them back cheaply.
  reads_.release(0, file_.length());
}

bool CharModel::save(const std::string& path, const Tables& tables) {
  std::ofstream out(path, std::ios::binary);
  out.write(kMagic, sizeof kMagic);
  for (const std::vector<Record>* table : {&tables.unigrams, &tables.bigramContexts, &tables.bigrams, &tables.trigramContexts, &tables.trigrams}) {
    WriteTable(out, *table);
  }
  return static_cast<bool>(out);
}

void CharModel::readAhead() const {
  if (file_.data()) madvise(const_cast<char*>(file_.data()), file_.length(), MADV_WILLNEED);  // advice: failing it changes nothing
}

double CharModel::probability(uint32_t next) const {
  auto it = entries_.find(next);
  return it != entries_.end() && it->second.probability > 0 ? it->second.probability : kUnseen;
}

double CharModel::probability(uint32_t second, uint32_t next) const {
  auto it = entries_.find(second);
  if (it == entries_.end() || it->second.backoff < 0) return probability(next);
  const Entry& entry = it->second;
  double kept = Find(bigrams_, static_cast<uint64_t>(second) << kBits | next, entry.bigrams[0], entry.bigrams[1]).value_or(0);
  return kept + entry.backoff * probability(next);
}

double CharModel::probability(uint32_t first, uint32_t second, uint32_t next) const {
  auto it = entries_.find(first);
  if (it == entries_.end()) return probability(second, next);
  const Entry& entry = it->second;
  uint64_t context = static_cast<uint64_t>(first) << kBits | second;
  std::optional<double> backoff = Find(trigramContexts_, context, entry.trigramContexts[0], entry.trigramContexts[1]);
  if (!backoff) return probability(second, next);
  double kept = Find(trigrams_, context << kBits | next, entry.trigrams[0], entry.trigrams[1]).value_or(0);
  return kept + *backoff * probability(second, next);
}

std::vector<uint32_t> CharModel::CodePoints(const std::string& utf8) {
  std::vector<uint32_t> result;
  for (size_t i = 0; i < utf8.size();) result.push_back(NextCodePoint(utf8, i));
  return result;
}

}  // namespace ProjectKey
