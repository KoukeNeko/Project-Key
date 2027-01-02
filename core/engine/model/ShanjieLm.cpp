#include "model/ShanjieLm.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <system_error>

#include "common/ScratchBuffer.h"
#include "common/Utf8.h"

namespace ProjectKey {

namespace {

constexpr char kMagicLmV1[8] = {'S', 'J', 'L', 'M', '0', '0', '0', '1'};
constexpr char kMagicLmV2[8] = {'S', 'J', 'L', 'M', '0', '0', '0', '2'};
constexpr char kMagicClasses[8] = {'S', 'J', 'C', 'L', '0', '0', '0', '1'};
constexpr char kMagicKn[8] = {'S', 'J', 'K', 'N', '0', '0', '0', '2'};
constexpr char kMagicTriV1[8] = {'S', 'J', 'T', '3', '0', '0', '0', '1'};
constexpr char kMagicTriV2[8] = {'S', 'J', 'T', '3', '0', '0', '0', '2'};
constexpr uint32_t kMaxVV2 = 1u << 24;
constexpr uint32_t kHiDegThreshold = 16;
constexpr uint32_t kTriBlockSize = 64;
constexpr uint32_t kVocabFenceStep = 256;
constexpr size_t kPageSize = 4096;
constexpr size_t kCacheSlots = 2048;
constexpr size_t kCacheMask = kCacheSlots - 1;
constexpr double kProbFloor = 1e-30;

uint64_t NextInstanceId() {
  static std::atomic<uint64_t> counter{0};
  return ++counter;
}

inline size_t HashMix(uint64_t k) {
  k ^= k >> 33;
  k *= 0xFF51AFD7ED558CCDULL;
  k ^= k >> 33;
  k *= 0xC4CEB9FE1A85EC53ULL;
  k ^= k >> 33;
  return static_cast<size_t>(k) & kCacheMask;
}

inline uint16_t ReadU16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t ReadU24(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16);
}

inline uint32_t ReadU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t ReadU64(const uint8_t* p) {
  return static_cast<uint64_t>(ReadU32(p)) | (static_cast<uint64_t>(ReadU32(p + 4)) << 32);
}

inline double ReadF64(const uint8_t* p) {
  return std::bit_cast<double>(ReadU64(p));
}

// Page-aligned reads go through FileReads's per-thread 4 KiB block cache so neighboring
// probes share one cached page instead of issuing an OS read per 2-8 byte lookup.
inline bool ReadAt(const FileReads& reads, const McBopomofo::MemoryMappedFile& file, size_t off, void* dst, size_t n) {
  if (off > file.length() || n > file.length() - off) return false;
  if (n == 0) return true;
  const char* const base = file.data();
  if (!base) return false;
  uint8_t* out = static_cast<uint8_t*>(dst);
  size_t cur = off;
  size_t rem = n;
  while (rem > 0) {
    const size_t pageOff = cur & ~(kPageSize - 1);
    const size_t pageLen = std::min<size_t>(kPageSize, file.length() - pageOff);
    const size_t inPage = cur - pageOff;
    const size_t take = std::min(rem, pageLen - inPage);
    const char* page = reads.view(base + pageOff, pageLen);
    std::copy_n(reinterpret_cast<const uint8_t*>(page + inPage), take, out);
    out += take;
    cur += take;
    rem -= take;
  }
  return true;
}

inline uint8_t FileU8(const FileReads& reads, const McBopomofo::MemoryMappedFile& file, size_t off) {
  uint8_t v = 0;
  ReadAt(reads, file, off, &v, 1);
  return v;
}

inline uint16_t FileU16(const FileReads& reads, const McBopomofo::MemoryMappedFile& file, size_t off) {
  uint8_t b[2]{};
  ReadAt(reads, file, off, b, 2);
  return ReadU16(b);
}

inline uint32_t FileU24(const FileReads& reads, const McBopomofo::MemoryMappedFile& file, size_t off) {
  uint8_t b[3]{};
  ReadAt(reads, file, off, b, 3);
  return ReadU24(b);
}

inline uint32_t FileU32(const FileReads& reads, const McBopomofo::MemoryMappedFile& file, size_t off) {
  uint8_t b[4]{};
  ReadAt(reads, file, off, b, 4);
  return ReadU32(b);
}

inline uint64_t FileU64(const FileReads& reads, const McBopomofo::MemoryMappedFile& file, size_t off) {
  uint8_t b[8]{};
  ReadAt(reads, file, off, b, 8);
  return ReadU64(b);
}

inline double FileF64(const FileReads& reads, const McBopomofo::MemoryMappedFile& file, size_t off) {
  uint8_t b[8]{};
  ReadAt(reads, file, off, b, 8);
  return ReadF64(b);
}

// Binary search for `target` in an ascending u32 array at `baseOff` of length `count`.
// Once the remaining span fits in 4 KiB, finishes inside a single stack-buffered slice.
std::optional<uint32_t> BinarySearchU32(const FileReads& reads, const McBopomofo::MemoryMappedFile& file,
                                        size_t baseOff, uint32_t count, uint32_t target) {
  uint32_t lo = 0, hi = count;
  while (hi - lo > 1024) {
    uint32_t mid = lo + (hi - lo) / 2;
    uint32_t val = FileU32(reads, file, baseOff + static_cast<size_t>(mid) * 4);
    if (val < target) lo = mid + 1;
    else if (val > target) hi = mid;
    else return mid;
  }
  if (lo >= hi) return std::nullopt;
  const uint32_t span = hi - lo;
  uint8_t buf[kPageSize]{};
  ReadAt(reads, file, baseOff + static_cast<size_t>(lo) * 4, buf, static_cast<size_t>(span) * 4);
  uint32_t l = 0, r = span;
  while (l < r) {
    uint32_t m = l + (r - l) / 2;
    uint32_t val = ReadU32(buf + static_cast<size_t>(m) * 4);
    if (val < target) l = m + 1;
    else if (val > target) r = m;
    else return lo + m;
  }
  return std::nullopt;
}

std::optional<uint32_t> BinarySearchU24(const FileReads& reads, const McBopomofo::MemoryMappedFile& file,
                                        size_t baseOff, uint32_t loInit, uint32_t hiInit, uint32_t target) {
  uint32_t lo = loInit, hi = hiInit;
  while (hi - lo > 1365) {
    uint32_t mid = lo + (hi - lo) / 2;
    uint32_t val = FileU24(reads, file, baseOff + static_cast<size_t>(mid) * 3);
    if (val < target) lo = mid + 1;
    else if (val > target) hi = mid;
    else return mid;
  }
  if (lo >= hi) return std::nullopt;
  const uint32_t span = hi - lo;
  uint8_t buf[kPageSize]{};
  ReadAt(reads, file, baseOff + static_cast<size_t>(lo) * 3, buf, static_cast<size_t>(span) * 3);
  uint32_t l = 0, r = span;
  while (l < r) {
    uint32_t m = l + (r - l) / 2;
    uint32_t val = ReadU24(buf + static_cast<size_t>(m) * 3);
    if (val < target) l = m + 1;
    else if (val > target) r = m;
    else return lo + m;
  }
  return std::nullopt;
}

std::optional<uint32_t> BinarySearchU64(const FileReads& reads, const McBopomofo::MemoryMappedFile& file,
                                        size_t baseOff, uint32_t count, uint64_t target) {
  uint32_t lo = 0, hi = count;
  while (hi - lo > 512) {
    uint32_t mid = lo + (hi - lo) / 2;
    uint64_t val = FileU64(reads, file, baseOff + static_cast<size_t>(mid) * 8);
    if (val < target) lo = mid + 1;
    else if (val > target) hi = mid;
    else return mid;
  }
  if (lo >= hi) return std::nullopt;
  const uint32_t span = hi - lo;
  uint8_t buf[kPageSize]{};
  ReadAt(reads, file, baseOff + static_cast<size_t>(lo) * 8, buf, static_cast<size_t>(span) * 8);
  uint32_t l = 0, r = span;
  while (l < r) {
    uint32_t m = l + (r - l) / 2;
    uint64_t val = ReadU64(buf + static_cast<size_t>(m) * 8);
    if (val < target) l = m + 1;
    else if (val > target) r = m;
    else return lo + m;
  }
  return std::nullopt;
}

// Per-thread lazily allocated lock-free caches keyed by monotonic instanceId so:
// - built-in model users pay 0 bytes of static .tls and 0 bytes of heap;
// - concurrent foreground/refiner threads share immutable tables safely without locking;
// - releasePages() releases the backing memory back to the allocator when idle.
struct ClassesWordCacheEntry {
  uint64_t instance;
  uint32_t id;
  uint16_t cls;
  double emit;
};

struct KnWordCacheEntry {
  uint64_t instance;
  uint32_t id;
  uint64_t np1;
};

struct BigramCtxCacheEntry {
  uint64_t instance;
  uint32_t vId;
  uint32_t lo;
  uint32_t hi;
  uint64_t total;
  double back;
  uint16_t cls;
};

struct TrigramCtxCacheEntry {
  uint64_t instance;
  uint64_t uvKey;
  bool exists;
  uint32_t edgeLo;
  uint32_t edgeHi;
  uint64_t total;
  double back;
};

struct ShanjieThreadCaches {
  ScratchBuffer<ClassesWordCacheEntry> classes;
  ScratchBuffer<KnWordCacheEntry> kn;
  ScratchBuffer<BigramCtxCacheEntry> bigram;
  ScratchBuffer<TrigramCtxCacheEntry> trigram;

  void release() {
    ScratchBuffer<ClassesWordCacheEntry>().swap(classes);
    ScratchBuffer<KnWordCacheEntry>().swap(kn);
    ScratchBuffer<BigramCtxCacheEntry>().swap(bigram);
    ScratchBuffer<TrigramCtxCacheEntry>().swap(trigram);
  }
};

ShanjieThreadCaches& ThreadCaches() {
  static thread_local ShanjieThreadCaches caches;
  return caches;
}

template <typename Entry>
Entry& CacheSlot(ScratchBuffer<Entry>& buf, uint64_t key) {
  if (buf.empty()) {
    buf.resize(kCacheSlots);
    std::memset(buf.data(), 0, kCacheSlots * sizeof(Entry));
  }
  return buf[HashMix(key)];
}

bool AddChecked(uint64_t& acc, uint64_t count, uint64_t elemSize, uint64_t limit) {
  if (elemSize != 0 && count > (limit - acc) / elemSize) return false;
  acc += count * elemSize;
  return true;
}

const ClassesWordCacheEntry& LookupClassesWord(uint64_t instanceId, const FileReads& reads,
                                               const McBopomofo::MemoryMappedFile& file, size_t clsOff, size_t emitOff,
                                               uint32_t id) {
  auto& slot = CacheSlot(ThreadCaches().classes, id);
  if (slot.instance == instanceId && slot.id == id) return slot;
  slot.instance = instanceId;
  slot.id = id;
  slot.cls = FileU16(reads, file, clsOff + static_cast<size_t>(id) * 2);
  slot.emit = FileF64(reads, file, emitOff + static_cast<size_t>(id) * 8);
  return slot;
}

}  // namespace

uint16_t ShanjieLm::ClassesTable::cls(uint32_t id) const {
  return LookupClassesWord(instanceId, reads, file, clsOff, emitOff, id).cls;
}

double ShanjieLm::ClassesTable::emit(uint32_t id) const {
  return LookupClassesWord(instanceId, reads, file, clsOff, emitOff, id).emit;
}

double ShanjieLm::ClassesTable::pc(uint32_t c, uint32_t d) const {
  return FileF64(reads, file, pcOff + (static_cast<size_t>(c) * k3 + d) * 8);
}

uint64_t ShanjieLm::KnTable::np1(uint32_t id) const {
  auto& slot = CacheSlot(ThreadCaches().kn, id);
  if (slot.instance == instanceId && slot.id == id) return slot.np1;
  slot.instance = instanceId;
  slot.id = id;
  slot.np1 = static_cast<uint64_t>(FileU32(reads, file, countsOff + static_cast<size_t>(id) * 4)) + 1ULL;
  return slot.np1;
}

bool ShanjieLm::loadDirectory(const std::string& dir) {
  const std::filesystem::path root = Path(dir);
  if (!loadBigram(Utf8(root / "bigram.sjlm"))) return false;
  std::error_code ec;
  if (std::filesystem::is_regular_file(root / "classes.sjc", ec) && !loadClasses(Utf8(root / "classes.sjc"))) {
    return false;
  }
  if (std::filesystem::is_regular_file(root / "kn.sjkn", ec) && !loadKn(Utf8(root / "kn.sjkn"))) {
    return false;
  }
  if (std::filesystem::is_regular_file(root / "trigram.sjt3", ec) && !loadTrigram(Utf8(root / "trigram.sjt3"))) {
    return false;
  }
  return true;
}

bool ShanjieLm::loadBigram(const std::string& path) {
  instanceId_ = 0;
  v_ = c_ = 0;
  n_ = 0;
  d_ = 0.75;
  pEos_ = 0.0;
  isV2_ = false;
  v1VocabOff_.clear();
  v1CtxBack_.clear();
  vocabFences_.clear();
  classes_.reset();
  kn_.reset();
  knSha_.reset();
  tri_.reset();
  file_.close();
  reads_.close();

  if (!file_.open(path.c_str()) || file_.length() < 32) {
    file_.close();
    return false;
  }
  reads_.open(path.c_str(), file_.data());
  const auto* base = reinterpret_cast<const uint8_t*>(file_.data());
  const size_t size = file_.length();

  bool ok = false;
  if (std::memcmp(base, kMagicLmV1, 8) == 0) {
    ok = loadBigramV1(base, size);
  } else if (std::memcmp(base, kMagicLmV2, 8) == 0) {
    ok = loadBigramV2(base, size);
  }
  if (!ok) {
    v_ = c_ = 0;
    v1VocabOff_.clear();
    v1CtxBack_.clear();
    vocabFences_.clear();
    file_.close();
    reads_.close();
    return false;
  }
  instanceId_ = NextInstanceId();
  modelSha_ = Sha256::HashBytes(base, size);
  releasePages();
  return true;
}

bool ShanjieLm::loadBigramV1(const uint8_t* data, size_t size) {
  if (size < 36) return false;
  const uint32_t v = ReadU32(data + 8);
  const uint64_t n = ReadU64(data + 12);
  const uint64_t eosTotal = ReadU64(data + 20);
  const double d = ReadF64(data + 28);
  // Each vocab entry occupies at least 2 bytes (u16 length) + 8 bytes (u64 unigram count).
  if (v < 2 || v > (size - 36) / 10 || n == 0 || !std::isfinite(d) || d <= 0.0) return false;

  size_t pos = 36;
  v1VocabOff_.clear();
  v1VocabOff_.reserve(v);
  vocabFences_.clear();
  vocabFences_.reserve((v - 2 + kVocabFenceStep - 1) / kVocabFenceStep);
  std::string_view prevWord;
  for (uint32_t i = 0; i < v; ++i) {
    if (pos + 2 > size || pos > UINT32_MAX) return false;
    v1VocabOff_.push_back(static_cast<uint32_t>(pos));
    uint16_t len = ReadU16(data + pos);
    pos += 2;
    if (len > size - pos) return false;
    std::string_view w(reinterpret_cast<const char*>(data + pos), len);
    if (i == 0) {
      if (w != "<s>") return false;
    } else if (i == 1) {
      if (w != "</s>") return false;
    } else {
      if (w == "<s>" || w == "</s>") return false;
      if (i > 2 && w <= prevWord) return false;
      if ((i - 2) % kVocabFenceStep == 0) vocabFences_.emplace_back(w);
      prevWord = w;
    }
    pos += len;
  }

  uint64_t checkPos = pos;
  // unigram: u64[V]
  if (!AddChecked(checkPos, v, 8, size)) return false;
  pos = static_cast<size_t>(checkPos);
  if (pos + 4 > size) return false;
  const uint32_t c = ReadU32(data + pos);
  pos += 4;
  if (c > v) return false;

  checkPos = pos;
  const size_t ctxIdOff = pos;
  if (!AddChecked(checkPos, c, 4, size)) return false;
  const size_t ctxTotOff = static_cast<size_t>(checkPos);
  if (!AddChecked(checkPos, c, 8, size)) return false;
  const size_t ctxOffOff = static_cast<size_t>(checkPos);
  if (!AddChecked(checkPos, static_cast<uint64_t>(c) + 1, 4, size)) return false;
  pos = static_cast<size_t>(checkPos);
  if (pos + 4 > size) return false;
  const uint32_t e = ReadU32(data + pos);
  pos += 4;

  checkPos = pos;
  const size_t nextOff = pos;
  if (!AddChecked(checkPos, e, 4, size)) return false;
  const size_t countOff = static_cast<size_t>(checkPos);
  if (!AddChecked(checkPos, e, 4, size)) return false;
  if (checkPos != size) return false;

  if (ReadU32(data + ctxOffOff) != 0 || ReadU32(data + ctxOffOff + static_cast<size_t>(c) * 4) != e) return false;
  v1CtxBack_.resize(c);
  uint32_t prevCtx = 0;
  for (uint32_t i = 0; i < c; ++i) {
    uint32_t cid = ReadU32(data + ctxIdOff + static_cast<size_t>(i) * 4);
    if (cid >= v || (i > 0 && cid <= prevCtx)) return false;
    prevCtx = cid;
    uint64_t tot = ReadU64(data + ctxTotOff + static_cast<size_t>(i) * 8);
    if (tot == 0) return false;
    uint32_t lo = ReadU32(data + ctxOffOff + static_cast<size_t>(i) * 4);
    uint32_t hi = ReadU32(data + ctxOffOff + static_cast<size_t>(i + 1) * 4);
    if (lo > hi || hi > e) return false;
    double sumDisc = 0.0;
    uint32_t prevNext = 0;
    for (uint32_t j = lo; j < hi; ++j) {
      uint32_t nid = ReadU32(data + nextOff + static_cast<size_t>(j) * 4);
      if (nid >= v || (j > lo && nid <= prevNext)) return false;
      prevNext = nid;
      uint32_t cnt = ReadU32(data + countOff + static_cast<size_t>(j) * 4);
      if (cnt > 0) sumDisc += static_cast<double>(cnt) - d;
    }
    v1CtxBack_[i] = 1.0 - sumDisc / static_cast<double>(tot);
  }

  isV2_ = false;
  v_ = v;
  c_ = c;
  n_ = n;
  d_ = d;
  pEos_ = static_cast<double>(eosTotal) / static_cast<double>(n);
  v1CtxIdOff_ = ctxIdOff;
  v1CtxTotOff_ = ctxTotOff;
  v1CtxOffOff_ = ctxOffOff;
  v1NextOff_ = nextOff;
  v1CountOff_ = countOff;
  return true;
}

bool ShanjieLm::loadBigramV2(const uint8_t* data, size_t size) {
  constexpr size_t kHead = 96;
  if (size < kHead) return false;
  const uint32_t v = ReadU32(data + 8);
  const uint32_t c = ReadU32(data + 12);
  const uint32_t e = ReadU32(data + 16);
  const uint32_t flags = ReadU32(data + 20);
  const uint64_t n = ReadU64(data + 24);
  const uint64_t eosTotal = ReadU64(data + 32);
  const double d = ReadF64(data + 40);
  const uint32_t vocabBytes = ReadU32(data + 48);
  const uint32_t nOvUni = ReadU32(data + 52);
  const uint32_t nOvTot = ReadU32(data + 56);
  const uint32_t nOvCnt = ReadU32(data + 60);
  const uint32_t nHiBack = ReadU32(data + 64);
  if (flags != 0 || v < 2 || v > kMaxVV2 || c > v || n == 0 || !std::isfinite(d) || d <= 0.0) return false;
  if (nOvUni > v || nOvTot > c || nOvCnt > e || nHiBack > c) return false;
  for (size_t i = 68; i < kHead; ++i) {
    if (data[i] != 0) return false;
  }

  uint64_t p = kHead;
  const size_t voffOff = static_cast<size_t>(p);
  if (!AddChecked(p, static_cast<uint64_t>(v) + 1, 4, size)) return false;
  const size_t vocabOff = static_cast<size_t>(p);
  if (!AddChecked(p, vocabBytes, 1, size)) return false;
  // uni_low[V], uni_ov_idx[n_ov_uni], uni_ov_val[n_ov_uni]
  if (!AddChecked(p, v, 1, size)) return false;
  if (!AddChecked(p, nOvUni, 4, size)) return false;
  if (!AddChecked(p, nOvUni, 8, size)) return false;
  // ctx_off[V+1], tot_low[V], tot_ov_idx[n_ov_tot], tot_ov_val[n_ov_tot]
  const size_t ctxOffOff = static_cast<size_t>(p);
  if (!AddChecked(p, static_cast<uint64_t>(v) + 1, 4, size)) return false;
  const size_t totLowOff = static_cast<size_t>(p);
  if (!AddChecked(p, v, 1, size)) return false;
  const size_t totOvIdxOff = static_cast<size_t>(p);
  if (!AddChecked(p, nOvTot, 4, size)) return false;
  const size_t totOvValOff = static_cast<size_t>(p);
  if (!AddChecked(p, nOvTot, 8, size)) return false;
  // edges[E], cnt_ov_idx[n_ov_cnt], cnt_ov_val[n_ov_cnt]
  const size_t edgesOff = static_cast<size_t>(p);
  if (!AddChecked(p, e, 4, size)) return false;
  const size_t cntOvIdxOff = static_cast<size_t>(p);
  if (!AddChecked(p, nOvCnt, 4, size)) return false;
  const size_t cntOvValOff = static_cast<size_t>(p);
  if (!AddChecked(p, nOvCnt, 4, size)) return false;
  // hi_idx[n_hi_back], hi_back[n_hi_back]
  const size_t hiIdxOff = static_cast<size_t>(p);
  if (!AddChecked(p, nHiBack, 4, size)) return false;
  const size_t hiBackOff = static_cast<size_t>(p);
  if (!AddChecked(p, nHiBack, 8, size)) return false;
  if (p != size) return false;

  // Validate vocab boundaries and sorting, recording sparse RAM fences for fast id().
  if (ReadU32(data + voffOff) != 0 || ReadU32(data + voffOff + static_cast<size_t>(v) * 4) != vocabBytes) return false;
  vocabFences_.clear();
  vocabFences_.reserve((v - 2 + kVocabFenceStep - 1) / kVocabFenceStep);
  uint32_t prevOff = 0;
  std::string_view prevWord;
  for (uint32_t i = 0; i < v; ++i) {
    uint32_t endOff = ReadU32(data + voffOff + static_cast<size_t>(i + 1) * 4);
    if (endOff < prevOff || endOff > vocabBytes) return false;
    std::string_view w(reinterpret_cast<const char*>(data + vocabOff + prevOff), endOff - prevOff);
    if (i == 0) {
      if (w != "<s>") return false;
    } else if (i == 1) {
      if (w != "</s>") return false;
    } else {
      if (w == "<s>" || w == "</s>") return false;
      if (i > 2 && w <= prevWord) return false;
      if ((i - 2) % kVocabFenceStep == 0) vocabFences_.emplace_back(w);
      prevWord = w;
    }
    prevOff = endOff;
  }

  // Validate ctx_off, tot_low/overflow, edges, and hi_idx/hi_back invariants.
  if (ReadU32(data + ctxOffOff) != 0 || ReadU32(data + ctxOffOff + static_cast<size_t>(v) * 4) != e) return false;
  if (ReadU32(data + ctxOffOff + 4) != ReadU32(data + ctxOffOff + 8)) return false;  // </s> has no outgoing edges
  uint32_t nonEmpty = 0, totOvCur = 0, cntOvCur = 0, hiCur = 0;
  for (uint32_t i = 0; i < v; ++i) {
    uint32_t lo = ReadU32(data + ctxOffOff + static_cast<size_t>(i) * 4);
    uint32_t hi = ReadU32(data + ctxOffOff + static_cast<size_t>(i + 1) * 4);
    if (lo > hi || hi > e) return false;
    uint8_t tLow = data[totLowOff + i];
    if (lo == hi) {
      if (tLow != 0) return false;
      continue;
    }
    ++nonEmpty;
    if (tLow == 0) return false;
    uint64_t tot = tLow;
    if (tLow == 255) {
      if (totOvCur >= nOvTot || ReadU32(data + totOvIdxOff + static_cast<size_t>(totOvCur) * 4) != i) return false;
      tot = ReadU64(data + totOvValOff + static_cast<size_t>(totOvCur) * 8);
      if (tot < 255) return false;
      ++totOvCur;
    }
    uint32_t prevNext = 0;
    uint64_t cntSum = 0;
    for (uint32_t j = lo; j < hi; ++j) {
      uint32_t edge = ReadU32(data + edgesOff + static_cast<size_t>(j) * 4);
      uint32_t nid = edge & 0xFFFFFFu;
      uint8_t cLow = static_cast<uint8_t>(edge >> 24);
      if (nid >= v || cLow == 0 || (j > lo && nid <= prevNext)) return false;
      prevNext = nid;
      uint32_t cnt = cLow;
      if (cLow == 255) {
        if (cntOvCur >= nOvCnt || ReadU32(data + cntOvIdxOff + static_cast<size_t>(cntOvCur) * 4) != j) return false;
        cnt = ReadU32(data + cntOvValOff + static_cast<size_t>(cntOvCur) * 4);
        if (cnt < 255) return false;
        ++cntOvCur;
      }
      cntSum += cnt;
    }
    if (cntSum > tot) return false;
    if (hi - lo >= kHiDegThreshold) {
      if (hiCur >= nHiBack || ReadU32(data + hiIdxOff + static_cast<size_t>(hiCur) * 4) != i) return false;
      if (!std::isfinite(ReadF64(data + hiBackOff + static_cast<size_t>(hiCur) * 8))) return false;
      ++hiCur;
    }
  }
  if (nonEmpty != c || totOvCur != nOvTot || cntOvCur != nOvCnt || hiCur != nHiBack) return false;

  isV2_ = true;
  v_ = v;
  c_ = c;
  n_ = n;
  d_ = d;
  pEos_ = static_cast<double>(eosTotal) / static_cast<double>(n);
  v2VoffOff_ = voffOff;
  v2VocabOff_ = vocabOff;
  v2CtxOffOff_ = ctxOffOff;
  v2TotLowOff_ = totLowOff;
  v2TotOvIdxOff_ = totOvIdxOff;
  v2TotOvValOff_ = totOvValOff;
  v2NOvTot_ = nOvTot;
  v2EdgesOff_ = edgesOff;
  v2CntOvIdxOff_ = cntOvIdxOff;
  v2CntOvValOff_ = cntOvValOff;
  v2NOvCnt_ = nOvCnt;
  v2HiIdxOff_ = hiIdxOff;
  v2HiBackOff_ = hiBackOff;
  v2NHiBack_ = nHiBack;
  return true;
}

bool ShanjieLm::loadClasses(const std::string& path) {
  classes_.reset();
  if (!isLoaded()) return false;
  if (!classes_.file.open(path.c_str()) || classes_.file.length() < 56) {
    classes_.file.close();
    return false;
  }
  classes_.reads.open(path.c_str(), classes_.file.data());
  const auto* base = reinterpret_cast<const uint8_t*>(classes_.file.data());
  const size_t size = classes_.file.length();
  if (std::memcmp(base, kMagicClasses, 8) != 0) return false;
  if (std::memcmp(base + 8, modelSha_.data(), 32) != 0) return false;
  const uint32_t k = ReadU32(base + 40);
  const double mu = ReadF64(base + 44);
  const uint32_t v = ReadU32(base + 52);
  if (v != v_ || !std::isfinite(mu) || mu < 0.0 || mu > 1.0 || k > 65530) return false;
  const uint32_t k3 = k + 3;
  uint64_t p = 56;
  const size_t clsOff = static_cast<size_t>(p);
  if (!AddChecked(p, v, 2, size)) return false;
  const size_t emitOff = static_cast<size_t>(p);
  if (!AddChecked(p, v, 8, size)) return false;
  const size_t pcOff = static_cast<size_t>(p);
  if (!AddChecked(p, static_cast<uint64_t>(k3) * k3, 8, size)) return false;
  if (p != size) return false;

  for (uint32_t i = 0; i < v; ++i) {
    uint16_t cId = ReadU16(base + clsOff + static_cast<size_t>(i) * 2);
    if (cId != 0xFFFFu && cId >= k3) return false;
    double em = ReadF64(base + emitOff + static_cast<size_t>(i) * 8);
    if (!std::isfinite(em) || em < 0.0 || em > 1.0) return false;
  }
  const size_t pcCount = static_cast<size_t>(k3) * k3;
  for (size_t i = 0; i < pcCount; ++i) {
    double prob = ReadF64(base + pcOff + i * 8);
    if (!std::isfinite(prob) || prob < 0.0 || prob > 1.0) return false;
  }

  classes_.loaded = true;
  classes_.instanceId = NextInstanceId();
  classes_.k3 = k3;
  classes_.mu = mu;
  classes_.clsOff = clsOff;
  classes_.emitOff = emitOff;
  classes_.pcOff = pcOff;
  classes_.reads.release(0, size);
  instanceId_ = NextInstanceId();
  return true;
}

bool ShanjieLm::loadKn(const std::string& path) {
  kn_.reset();
  knSha_.reset();
  if (!isLoaded()) return false;
  if (!kn_.file.open(path.c_str()) || kn_.file.length() < 64) {
    kn_.file.close();
    return false;
  }
  kn_.reads.open(path.c_str(), kn_.file.data());
  const auto* base = reinterpret_cast<const uint8_t*>(kn_.file.data());
  const size_t size = kn_.file.length();
  if (std::memcmp(base, kMagicKn, 8) != 0) return false;
  const uint32_t v = ReadU32(base + 8);
  if (v != v_ || std::memcmp(base + 12, modelSha_.data(), 32) != 0) return false;
  const double beta = ReadF64(base + 48);
  const uint64_t total = ReadU64(base + 56);
  if (!std::isfinite(beta) || beta < 0.0 || beta > 1.0 || total == 0) return false;
  if (size != 64ULL + static_cast<uint64_t>(v) * 4ULL) return false;
  uint64_t maxNp1 = 0, sumNp1 = 0;
  for (uint32_t i = 2; i < v; ++i) {
    uint64_t np1 = static_cast<uint64_t>(ReadU32(base + 64 + static_cast<size_t>(i) * 4)) + 1ULL;
    if (np1 > maxNp1) maxNp1 = np1;
    sumNp1 += np1;
  }
  if (total < maxNp1 || total > sumNp1) return false;

  knSha_ = Sha256::HashBytes(base, size);
  kn_.loaded = true;
  kn_.instanceId = NextInstanceId();
  kn_.beta = beta;
  kn_.total = total;
  kn_.countsOff = 64;
  kn_.reads.release(0, size);
  return true;
}

bool ShanjieLm::loadTrigram(const std::string& path) {
  tri_.reset();
  if (!isLoaded()) return false;
  if (!tri_.file.open(path.c_str()) || tri_.file.length() < 60) {
    tri_.file.close();
    return false;
  }
  tri_.reads.open(path.c_str(), tri_.file.data());
  const auto* base = reinterpret_cast<const uint8_t*>(tri_.file.data());
  const size_t size = tri_.file.length();

  if (std::memcmp(base, kMagicTriV1, 8) == 0) {
    const uint32_t v = ReadU32(base + 8);
    const double d = ReadF64(base + 12);
    if (v != v_ || d != 0.75 || std::memcmp(base + 20, modelSha_.data(), 32) != 0) return false;
    const uint32_t c = ReadU32(base + 52);
    const uint32_t e = ReadU32(base + 56);
    uint64_t p = 60;
    const size_t keyOff = static_cast<size_t>(p);
    if (!AddChecked(p, c, 8, size)) return false;
    const size_t totalOff = static_cast<size_t>(p);
    if (!AddChecked(p, c, 8, size)) return false;
    const size_t offOff = static_cast<size_t>(p);
    if (!AddChecked(p, static_cast<uint64_t>(c) + 1, 4, size)) return false;
    const size_t nextOff = static_cast<size_t>(p);
    if (!AddChecked(p, e, 4, size)) return false;
    const size_t countOff = static_cast<size_t>(p);
    if (!AddChecked(p, e, 4, size)) return false;
    if (p != size) return false;

    if (ReadU32(base + offOff) != 0 || ReadU32(base + offOff + static_cast<size_t>(c) * 4) != e) return false;
    const uint64_t v2 = static_cast<uint64_t>(v) * v;
    uint64_t prevKey = 0;
    for (uint32_t i = 0; i < c; ++i) {
      uint64_t key = ReadU64(base + keyOff + static_cast<size_t>(i) * 8);
      if (key >= v2 || (i > 0 && key <= prevKey)) return false;
      prevKey = key;
      uint64_t tot = ReadU64(base + totalOff + static_cast<size_t>(i) * 8);
      if (tot == 0) return false;
      uint32_t lo = ReadU32(base + offOff + static_cast<size_t>(i) * 4);
      uint32_t hi = ReadU32(base + offOff + static_cast<size_t>(i + 1) * 4);
      if (lo > hi || hi > e) return false;
      uint64_t sum = 0;
      uint32_t prevNext = 0;
      for (uint32_t j = lo; j < hi; ++j) {
        uint32_t nid = ReadU32(base + nextOff + static_cast<size_t>(j) * 4);
        if (nid >= v || (j > lo && nid <= prevNext)) return false;
        prevNext = nid;
        sum += ReadU32(base + countOff + static_cast<size_t>(j) * 4);
      }
      if (sum > tot) return false;
    }

    tri_.loaded = true;
    tri_.isV2 = false;
    tri_.instanceId = NextInstanceId();
    tri_.v = v;
    tri_.c = c;
    tri_.d = d;
    tri_.keyOff = keyOff;
    tri_.totalOff = totalOff;
    tri_.offOff = offOff;
    tri_.nextOff = nextOff;
    tri_.countOff = countOff;
    tri_.reads.release(0, size);
    return true;
  }

  if (std::memcmp(base, kMagicTriV2, 8) == 0) {
    constexpr size_t kHead = 88;
    if (size < kHead) return false;
    const uint32_t v = ReadU32(base + 8);
    const double d = ReadF64(base + 12);
    if (v != v_ || v == 0 || v > kMaxVV2 || d != 0.75 || std::memcmp(base + 20, modelSha_.data(), 32) != 0) {
      return false;
    }
    const uint32_t c = ReadU32(base + 52);
    const uint32_t e = ReadU32(base + 56);
    const uint32_t flags = ReadU32(base + 60);
    const uint32_t uLen = ReadU32(base + 64);
    const uint32_t nOvTot = ReadU32(base + 68);
    const uint32_t nOvDeg = ReadU32(base + 72);
    const uint32_t nOvCnt = ReadU32(base + 76);
    const uint32_t nHiBack = ReadU32(base + 80);
    const uint32_t reserved = ReadU32(base + 84);
    if ((flags & ~1u) != 0 || reserved != 0) return false;
    const bool denseU = (flags & 1u) != 0;
    if (denseU) {
      if (uLen != v) return false;
    } else if (uLen > v || uLen > c || ((c == 0) != (uLen == 0))) {
      return false;
    }
    if (nOvTot > c || nOvDeg > c || nOvCnt > e || nHiBack > c) return false;
    if (static_cast<uint64_t>(c) > static_cast<uint64_t>(v) * v) return false;

    const uint64_t bBlocks = static_cast<uint64_t>(c) / kTriBlockSize + 1;
    uint64_t p = kHead;
    const size_t uIdOff = static_cast<size_t>(p);
    if (!denseU && !AddChecked(p, uLen, 4, size)) return false;
    const size_t uOffOff = static_cast<size_t>(p);
    if (!AddChecked(p, static_cast<uint64_t>(uLen) + 1, 4, size)) return false;
    const size_t vU24Off = static_cast<size_t>(p);
    if (!AddChecked(p, c, 3, size)) return false;
    const size_t totLowOff = static_cast<size_t>(p);
    if (!AddChecked(p, c, 1, size)) return false;
    const size_t totOvIdxOff = static_cast<size_t>(p);
    if (!AddChecked(p, nOvTot, 4, size)) return false;
    const size_t totOvValOff = static_cast<size_t>(p);
    if (!AddChecked(p, nOvTot, 8, size)) return false;
    const size_t blkStartsOff = static_cast<size_t>(p);
    if (!AddChecked(p, bBlocks, 4, size)) return false;
    const size_t degLowOff = static_cast<size_t>(p);
    if (!AddChecked(p, c, 1, size)) return false;
    const size_t degOvIdxOff = static_cast<size_t>(p);
    if (!AddChecked(p, nOvDeg, 4, size)) return false;
    const size_t degOvValOff = static_cast<size_t>(p);
    if (!AddChecked(p, nOvDeg, 4, size)) return false;
    const size_t nxtU24Off = static_cast<size_t>(p);
    if (!AddChecked(p, e, 3, size)) return false;
    const size_t cntLowOff = static_cast<size_t>(p);
    if (!AddChecked(p, e, 1, size)) return false;
    const size_t cntOvIdxOff = static_cast<size_t>(p);
    if (!AddChecked(p, nOvCnt, 4, size)) return false;
    const size_t cntOvValOff = static_cast<size_t>(p);
    if (!AddChecked(p, nOvCnt, 4, size)) return false;
    const size_t hiIdxOff = static_cast<size_t>(p);
    if (!AddChecked(p, nHiBack, 4, size)) return false;
    const size_t hiBackOff = static_cast<size_t>(p);
    if (!AddChecked(p, nHiBack, 8, size)) return false;
    if (p != size) return false;

    if (ReadU32(base + uOffOff) != 0 || ReadU32(base + uOffOff + static_cast<size_t>(uLen) * 4) != c) return false;
    uint32_t prevU = 0;
    for (uint32_t row = 0; row < uLen; ++row) {
      if (!denseU) {
        uint32_t uid = ReadU32(base + uIdOff + static_cast<size_t>(row) * 4);
        if (uid >= v || (row > 0 && uid <= prevU)) return false;
        prevU = uid;
      }
      uint32_t lo = ReadU32(base + uOffOff + static_cast<size_t>(row) * 4);
      uint32_t hi = ReadU32(base + uOffOff + static_cast<size_t>(row + 1) * 4);
      if (lo > hi || hi > c || (!denseU && lo == hi)) return false;
      uint32_t prevV = 0;
      for (uint32_t j = lo; j < hi; ++j) {
        uint32_t vid = ReadU24(base + vU24Off + static_cast<size_t>(j) * 3);
        if (vid >= v || (j > lo && vid <= prevV)) return false;
        prevV = vid;
      }
    }

    // Validate block starts, degrees, totals, edges, and hi_back cursors in one O(C + E) pass.
    uint32_t totOvCur = 0, degOvCur = 0, cntOvCur = 0, hiCur = 0;
    uint32_t edgePos = 0;
    for (uint32_t i = 0; i < c; ++i) {
      if (i % kTriBlockSize == 0) {
        if (ReadU32(base + blkStartsOff + static_cast<size_t>(i / kTriBlockSize) * 4) != edgePos) return false;
      }
      uint8_t tLow = base[totLowOff + i];
      if (tLow == 0) return false;
      uint64_t tot = tLow;
      if (tLow == 255) {
        if (totOvCur >= nOvTot || ReadU32(base + totOvIdxOff + static_cast<size_t>(totOvCur) * 4) != i) return false;
        tot = ReadU64(base + totOvValOff + static_cast<size_t>(totOvCur) * 8);
        if (tot < 255) return false;
        ++totOvCur;
      }
      uint8_t dLow = base[degLowOff + i];
      uint32_t deg = dLow;
      if (dLow == 255) {
        if (degOvCur >= nOvDeg || ReadU32(base + degOvIdxOff + static_cast<size_t>(degOvCur) * 4) != i) return false;
        deg = ReadU32(base + degOvValOff + static_cast<size_t>(degOvCur) * 4);
        if (deg < 255) return false;
        ++degOvCur;
      }
      if (deg > e - edgePos) return false;
      uint32_t prevNext = 0;
      uint64_t cntSum = 0;
      for (uint32_t j = edgePos; j < edgePos + deg; ++j) {
        uint32_t nid = ReadU24(base + nxtU24Off + static_cast<size_t>(j) * 3);
        if (nid >= v || (j > edgePos && nid <= prevNext)) return false;
        prevNext = nid;
        uint8_t cLow = base[cntLowOff + j];
        uint32_t cnt = cLow;
        if (cLow == 255) {
          if (cntOvCur >= nOvCnt || ReadU32(base + cntOvIdxOff + static_cast<size_t>(cntOvCur) * 4) != j) return false;
          cnt = ReadU32(base + cntOvValOff + static_cast<size_t>(cntOvCur) * 4);
          if (cnt < 255) return false;
          ++cntOvCur;
        }
        cntSum += cnt;
      }
      if (cntSum > tot) return false;
      if (deg >= kHiDegThreshold) {
        if (hiCur >= nHiBack || ReadU32(base + hiIdxOff + static_cast<size_t>(hiCur) * 4) != i) return false;
        if (!std::isfinite(ReadF64(base + hiBackOff + static_cast<size_t>(hiCur) * 8))) return false;
        ++hiCur;
      }
      edgePos += deg;
    }
    if (c % kTriBlockSize == 0) {
      if (ReadU32(base + blkStartsOff + static_cast<size_t>(c / kTriBlockSize) * 4) != edgePos) return false;
    }
    if (edgePos != e || totOvCur != nOvTot || degOvCur != nOvDeg || cntOvCur != nOvCnt || hiCur != nHiBack) {
      return false;
    }

    tri_.loaded = true;
    tri_.isV2 = true;
    tri_.instanceId = NextInstanceId();
    tri_.v = v;
    tri_.c = c;
    tri_.d = d;
    tri_.denseU = denseU;
    tri_.uLen = uLen;
    tri_.nOvTot = nOvTot;
    tri_.nOvDeg = nOvDeg;
    tri_.nOvCnt = nOvCnt;
    tri_.nHiBack = nHiBack;
    tri_.uIdOff = uIdOff;
    tri_.uOffOff = uOffOff;
    tri_.vU24Off = vU24Off;
    tri_.totLowOff = totLowOff;
    tri_.totOvIdxOff = totOvIdxOff;
    tri_.totOvValOff = totOvValOff;
    tri_.blkStartsOff = blkStartsOff;
    tri_.degLowOff = degLowOff;
    tri_.degOvIdxOff = degOvIdxOff;
    tri_.degOvValOff = degOvValOff;
    tri_.nxtU24Off = nxtU24Off;
    tri_.cntLowOff = cntLowOff;
    tri_.cntOvIdxOff = cntOvIdxOff;
    tri_.cntOvValOff = cntOvValOff;
    tri_.hiIdxOff = hiIdxOff;
    tri_.hiBackOff = hiBackOff;
    tri_.reads.release(0, size);
    return true;
  }
  return false;
}

void ShanjieLm::releasePages() const {
  ThreadCaches().release();
  if (file_.data()) reads_.release(0, file_.length());
  if (classes_.loaded && classes_.file.data()) classes_.reads.release(0, classes_.file.length());
  if (kn_.loaded && kn_.file.data()) kn_.reads.release(0, kn_.file.length());
  if (tri_.loaded && tri_.file.data()) tri_.reads.release(0, tri_.file.length());
}

int ShanjieLm::compareWord(uint32_t id, std::string_view target) const {
  size_t off = 0, len = 0;
  if (!isV2_) {
    const size_t recOff = v1VocabOff_[id];
    len = FileU16(reads_, file_, recOff);
    off = recOff + 2;
  } else {
    uint8_t pair[8]{};
    ReadAt(reads_, file_, v2VoffOff_ + static_cast<size_t>(id) * 4, pair, 8);
    const uint32_t start = ReadU32(pair);
    const uint32_t end = ReadU32(pair + 4);
    off = v2VocabOff_ + start;
    len = end - start;
  }
  char stackBuf[256];
  std::string heapBuf;
  char* dst = stackBuf;
  if (len > sizeof(stackBuf)) {
    heapBuf.resize(len);
    dst = heapBuf.data();
  }
  if (len > 0) ReadAt(reads_, file_, off, dst, len);
  const size_t cmpLen = std::min(len, target.size());
  const int cmp = cmpLen > 0 ? std::memcmp(dst, target.data(), cmpLen) : 0;
  if (cmp != 0) return cmp;
  return len < target.size() ? -1 : (len > target.size() ? 1 : 0);
}

std::optional<uint32_t> ShanjieLm::id(std::string_view word) const {
  if (v_ <= 2 || word.empty() || word == "<s>" || word == "</s>") return std::nullopt;
  uint32_t lo = 2, hi = v_;
  if (!vocabFences_.empty()) {
    auto it = std::upper_bound(vocabFences_.begin(), vocabFences_.end(), word,
                               [](std::string_view target, const std::string& fence) { return target < fence; });
    if (it == vocabFences_.begin()) return std::nullopt;
    const uint32_t block = static_cast<uint32_t>(it - vocabFences_.begin() - 1);
    lo = 2 + block * kVocabFenceStep;
    hi = std::min<uint32_t>(v_, lo + kVocabFenceStep);
  }
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    int cmp = compareWord(mid, word);
    if (cmp < 0) lo = mid + 1;
    else if (cmp > 0) hi = mid;
    else return mid;
  }
  return std::nullopt;
}

ShanjieLm::BigramCtx ShanjieLm::contextOf(uint32_t vId) const {
  if (vId >= v_) return {};
  auto& slot = CacheSlot(ThreadCaches().bigram, vId);
  if (slot.instance == instanceId_ && slot.vId == vId) {
    return {slot.lo, slot.hi, slot.total, slot.back, slot.cls};
  }
  BigramCtx ctx;
  if (classes_.loaded) ctx.cls = classes_.cls(vId);
  if (!isV2_) {
    if (auto found = BinarySearchU32(reads_, file_, v1CtxIdOff_, c_, vId)) {
      const uint32_t ci = *found;
      ctx.total = FileU64(reads_, file_, v1CtxTotOff_ + static_cast<size_t>(ci) * 8);
      uint8_t offs[8]{};
      ReadAt(reads_, file_, v1CtxOffOff_ + static_cast<size_t>(ci) * 4, offs, 8);
      ctx.lo = ReadU32(offs);
      ctx.hi = ReadU32(offs + 4);
      ctx.back = v1CtxBack_[ci];
    }
  } else {
    uint8_t offs[8]{};
    ReadAt(reads_, file_, v2CtxOffOff_ + static_cast<size_t>(vId) * 4, offs, 8);
    ctx.lo = ReadU32(offs);
    ctx.hi = ReadU32(offs + 4);
    if (ctx.lo < ctx.hi) {
      const uint8_t tLow = FileU8(reads_, file_, v2TotLowOff_ + vId);
      bool ok = true;
      if (tLow < 255) {
        ctx.total = tLow;
      } else if (auto idx = BinarySearchU32(reads_, file_, v2TotOvIdxOff_, v2NOvTot_, vId)) {
        ctx.total = FileU64(reads_, file_, v2TotOvValOff_ + static_cast<size_t>(*idx) * 8);
      } else {
        ok = false;
      }
      if (ok) {
        const uint32_t deg = ctx.hi - ctx.lo;
        if (deg >= kHiDegThreshold) {
          if (auto hIdx = BinarySearchU32(reads_, file_, v2HiIdxOff_, v2NHiBack_, vId)) {
            ctx.back = FileF64(reads_, file_, v2HiBackOff_ + static_cast<size_t>(*hIdx) * 8);
          } else {
            ctx = {};
          }
        } else {
          uint8_t edgeBuf[kHiDegThreshold * 4]{};
          ReadAt(reads_, file_, v2EdgesOff_ + static_cast<size_t>(ctx.lo) * 4, edgeBuf, static_cast<size_t>(deg) * 4);
          double sumDisc = 0.0;
          for (uint32_t k = 0; k < deg; ++k) {
            uint32_t edge = ReadU32(edgeBuf + static_cast<size_t>(k) * 4);
            uint8_t cLow = static_cast<uint8_t>(edge >> 24);
            uint32_t cnt = cLow;
            if (cLow == 255) {
              auto cIdx = BinarySearchU32(reads_, file_, v2CntOvIdxOff_, v2NOvCnt_, ctx.lo + k);
              if (cIdx) cnt = FileU32(reads_, file_, v2CntOvValOff_ + static_cast<size_t>(*cIdx) * 4);
            }
            sumDisc += static_cast<double>(cnt) - d_;
          }
          ctx.back = 1.0 - sumDisc / static_cast<double>(ctx.total);
        }
      } else {
        ctx = {};
      }
    }
  }
  slot = {instanceId_, vId, ctx.lo, ctx.hi, ctx.total, ctx.back, ctx.cls};
  return ctx;
}

double ShanjieLm::probBigram(uint32_t prev, uint32_t word, double unigramScore, bool isEos) const {
  if (!isLoaded()) return std::pow(10.0, unigramScore);
  double pb = isEos ? pEos_ : std::pow(10.0, unigramScore);
  if (!isEos && kn_.loaded && word >= 2 && word < v_) {
    pb = kn_.beta * (static_cast<double>(kn_.np1(word)) / static_cast<double>(kn_.total)) + (1.0 - kn_.beta) * pb;
  }
  const BigramCtx ctx = contextOf(prev);
  const uint32_t target = isEos ? kEos : word;
  if (ctx.lo < ctx.hi && target < v_) {
    if (!isV2_) {
      uint32_t lo = ctx.lo, hi = ctx.hi;
      while (hi - lo > 1024) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t nid = FileU32(reads_, file_, v1NextOff_ + static_cast<size_t>(mid) * 4);
        if (nid < target) lo = mid + 1;
        else if (nid > target) hi = mid;
        else {
          uint32_t cnt = FileU32(reads_, file_, v1CountOff_ + static_cast<size_t>(mid) * 4);
          if (cnt != 0) return (static_cast<double>(cnt) - d_) / static_cast<double>(ctx.total) + ctx.back * pb;
          lo = hi;
          break;
        }
      }
      if (lo < hi) {
        const uint32_t span = hi - lo;
        uint8_t buf[kPageSize]{};
        ReadAt(reads_, file_, v1NextOff_ + static_cast<size_t>(lo) * 4, buf, static_cast<size_t>(span) * 4);
        uint32_t l = 0, r = span;
        while (l < r) {
          uint32_t m = l + (r - l) / 2;
          uint32_t nid = ReadU32(buf + static_cast<size_t>(m) * 4);
          if (nid < target) l = m + 1;
          else if (nid > target) r = m;
          else {
            uint32_t cnt = FileU32(reads_, file_, v1CountOff_ + static_cast<size_t>(lo + m) * 4);
            if (cnt != 0) return (static_cast<double>(cnt) - d_) / static_cast<double>(ctx.total) + ctx.back * pb;
            break;
          }
        }
      }
    } else {
      uint32_t lo = ctx.lo, hi = ctx.hi;
      auto finishV2Edge = [&](uint32_t idx, uint32_t edge) -> double {
        uint8_t cLow = static_cast<uint8_t>(edge >> 24);
        uint32_t cnt = cLow;
        if (cLow == 255) {
          auto cIdx = BinarySearchU32(reads_, file_, v2CntOvIdxOff_, v2NOvCnt_, idx);
          if (cIdx) cnt = FileU32(reads_, file_, v2CntOvValOff_ + static_cast<size_t>(*cIdx) * 4);
        }
        return (static_cast<double>(cnt) - d_) / static_cast<double>(ctx.total) + ctx.back * pb;
      };
      while (hi - lo > 1024) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t edge = FileU32(reads_, file_, v2EdgesOff_ + static_cast<size_t>(mid) * 4);
        uint32_t nid = edge & 0xFFFFFFu;
        if (nid < target) lo = mid + 1;
        else if (nid > target) hi = mid;
        else return finishV2Edge(mid, edge);
      }
      if (lo < hi) {
        const uint32_t span = hi - lo;
        uint8_t buf[kPageSize]{};
        ReadAt(reads_, file_, v2EdgesOff_ + static_cast<size_t>(lo) * 4, buf, static_cast<size_t>(span) * 4);
        uint32_t l = 0, r = span;
        while (l < r) {
          uint32_t m = l + (r - l) / 2;
          uint32_t edge = ReadU32(buf + static_cast<size_t>(m) * 4);
          uint32_t nid = edge & 0xFFFFFFu;
          if (nid < target) l = m + 1;
          else if (nid > target) r = m;
          else return finishV2Edge(lo + m, edge);
        }
      }
    }
  }
  if (ctx.cls != 0xFFFFu && classes_.loaded && target < v_) {
    const uint16_t cw = classes_.cls(target);
    if (cw != 0xFFFFu) {
      return ctx.back * ((1.0 - classes_.mu) * pb + classes_.mu * classes_.pc(ctx.cls, cw) * classes_.emit(target));
    }
  }
  return ctx.back * pb;
}

bool ShanjieLm::TrigramTable::lookup(uint32_t u, uint32_t vId, uint32_t w,
                                     double& countOut, uint64_t& totalOut, double& backOut) const {
  if (!loaded || u >= v || vId >= v) return false;
  const uint64_t uvKey = (static_cast<uint64_t>(u) << 32) | vId;
  auto& slot = CacheSlot(ThreadCaches().trigram, uvKey);

  bool exists = false;
  uint32_t edgeLo = 0, edgeHi = 0;
  uint64_t total = 0;
  double back = 1.0;

  if (slot.instance == instanceId && slot.uvKey == uvKey) {
    exists = slot.exists;
    edgeLo = slot.edgeLo;
    edgeHi = slot.edgeHi;
    total = slot.total;
    back = slot.back;
  } else {
    if (!isV2) {
      const uint64_t key = static_cast<uint64_t>(u) * v + vId;
      if (auto found = BinarySearchU64(reads, file, keyOff, c, key)) {
        const uint32_t ci = *found;
        total = FileU64(reads, file, totalOff + static_cast<size_t>(ci) * 8);
        uint8_t offs[8]{};
        ReadAt(reads, file, offOff + static_cast<size_t>(ci) * 4, offs, 8);
        edgeLo = ReadU32(offs);
        edgeHi = ReadU32(offs + 4);
        double sumDisc = 0.0;
        for (uint32_t j = edgeLo; j < edgeHi; ++j) {
          uint32_t cnt = FileU32(reads, file, countOff + static_cast<size_t>(j) * 4);
          if (cnt > 0) sumDisc += static_cast<double>(cnt) - d;
        }
        back = 1.0 - sumDisc / static_cast<double>(total);
        exists = true;
      }
    } else {
      uint32_t row = 0;
      bool hasU = denseU;
      if (denseU) {
        row = u;
      } else if (auto foundU = BinarySearchU32(reads, file, uIdOff, uLen, u)) {
        row = *foundU;
        hasU = true;
      }
      if (hasU) {
        uint8_t uOffs[8]{};
        ReadAt(reads, file, uOffOff + static_cast<size_t>(row) * 4, uOffs, 8);
        const uint32_t uLo = ReadU32(uOffs);
        const uint32_t uHi = ReadU32(uOffs + 4);
        if (uLo < uHi) {
          if (auto foundCtx = BinarySearchU24(reads, file, vU24Off, uLo, uHi, vId)) {
            const uint32_t ci = *foundCtx;
            bool ok = true;
            const uint8_t tLow = FileU8(reads, file, totLowOff + ci);
            if (tLow < 255) {
              total = tLow;
            } else if (auto tIdx = BinarySearchU32(reads, file, totOvIdxOff, nOvTot, ci)) {
              total = FileU64(reads, file, totOvValOff + static_cast<size_t>(*tIdx) * 8);
            } else {
              ok = false;
            }
            if (ok) {
              const uint32_t blk = ci / kTriBlockSize;
              const uint32_t blkFirst = blk * kTriBlockSize;
              edgeLo = FileU32(reads, file, blkStartsOff + static_cast<size_t>(blk) * 4);
              uint8_t degBuf[kTriBlockSize]{};
              const uint32_t span = (ci - blkFirst) + 1;
              ReadAt(reads, file, degLowOff + blkFirst, degBuf, span);
              uint32_t deg = 0;
              for (uint32_t k = 0; k < span; ++k) {
                uint32_t dk = degBuf[k];
                if (dk == 255) {
                  auto dIdx = BinarySearchU32(reads, file, degOvIdxOff, nOvDeg, blkFirst + k);
                  if (!dIdx) {
                    ok = false;
                    break;
                  }
                  dk = FileU32(reads, file, degOvValOff + static_cast<size_t>(*dIdx) * 4);
                }
                if (k + 1 < span) edgeLo += dk;
                else deg = dk;
              }
              if (ok) {
                edgeHi = edgeLo + deg;
                if (deg >= kHiDegThreshold) {
                  if (auto hIdx = BinarySearchU32(reads, file, hiIdxOff, nHiBack, ci)) {
                    back = FileF64(reads, file, hiBackOff + static_cast<size_t>(*hIdx) * 8);
                    exists = true;
                  }
                } else {
                  uint8_t cBuf[kHiDegThreshold]{};
                  if (deg > 0) ReadAt(reads, file, cntLowOff + edgeLo, cBuf, deg);
                  double sumDisc = 0.0;
                  for (uint32_t k = 0; k < deg; ++k) {
                    uint32_t cnt = cBuf[k];
                    if (cnt == 255) {
                      auto cIdx = BinarySearchU32(reads, file, cntOvIdxOff, nOvCnt, edgeLo + k);
                      if (cIdx) cnt = FileU32(reads, file, cntOvValOff + static_cast<size_t>(*cIdx) * 4);
                    }
                    if (cnt > 0) sumDisc += static_cast<double>(cnt) - d;
                  }
                  back = 1.0 - sumDisc / static_cast<double>(total);
                  exists = true;
                }
              }
            }
          }
        }
      }
    }
    slot = {instanceId, uvKey, exists, edgeLo, edgeHi, total, back};
  }

  if (!exists) return false;
  totalOut = total;
  backOut = back;
  countOut = 0.0;
  if (w >= v || edgeLo >= edgeHi) return true;

  if (!isV2) {
    uint32_t lo = edgeLo, hi = edgeHi;
    while (hi - lo > 1024) {
      uint32_t mid = lo + (hi - lo) / 2;
      uint32_t nid = FileU32(reads, file, nextOff + static_cast<size_t>(mid) * 4);
      if (nid < w) lo = mid + 1;
      else if (nid > w) hi = mid;
      else {
        countOut = static_cast<double>(FileU32(reads, file, countOff + static_cast<size_t>(mid) * 4));
        return true;
      }
    }
    const uint32_t span = hi - lo;
    uint8_t buf[kPageSize]{};
    ReadAt(reads, file, nextOff + static_cast<size_t>(lo) * 4, buf, static_cast<size_t>(span) * 4);
    uint32_t l = 0, r = span;
    while (l < r) {
      uint32_t m = l + (r - l) / 2;
      uint32_t nid = ReadU32(buf + static_cast<size_t>(m) * 4);
      if (nid < w) l = m + 1;
      else if (nid > w) r = m;
      else {
        countOut = static_cast<double>(FileU32(reads, file, countOff + static_cast<size_t>(lo + m) * 4));
        return true;
      }
    }
    return true;
  }

  if (auto foundW = BinarySearchU24(reads, file, nxtU24Off, edgeLo, edgeHi, w)) {
    const uint8_t cLow = FileU8(reads, file, cntLowOff + *foundW);
    uint32_t cnt = cLow;
    if (cLow == 255) {
      auto cIdx = BinarySearchU32(reads, file, cntOvIdxOff, nOvCnt, *foundW);
      if (cIdx) cnt = FileU32(reads, file, cntOvValOff + static_cast<size_t>(*cIdx) * 4);
    }
    countOut = static_cast<double>(cnt);
  }
  return true;
}

double ShanjieLm::probTrigram(uint32_t first, uint32_t second, uint32_t word, double p2) const {
  if (!tri_.loaded || first >= v_ || second >= v_) return p2;
  double cnt = 0.0, back3 = 1.0;
  uint64_t total = 0;
  if (!tri_.lookup(first, second, word, cnt, total, back3) || total == 0) return p2;
  double raw = back3 * p2;
  if (cnt > 0.0) raw += (cnt - tri_.d) / static_cast<double>(total);
  return std::max(raw, kTriFloor * p2);
}

double ShanjieLm::wordTerm(double prob, double unigramScore, bool isEos) {
  const double lp = std::log10(std::max(prob, kProbFloor));
  if (isEos) return kLambda * kEosScale * lp;
  return kLambda * lp + (1.0 - kLambda) * unigramScore + kWordPen;
}

double ShanjieLm::score(uint32_t first, uint32_t second, uint32_t word, double unigramScore, bool isEos) const {
  const uint32_t target = isEos ? kEos : word;
  const double p2 = probBigram(second, target, unigramScore, isEos);
  const double p = tri_.loaded && first < v_ && second < v_ ? probTrigram(first, second, target, p2) : p2;
  return wordTerm(p, unigramScore, isEos);
}

}  // namespace ProjectKey
