#include "model/PKBPEModel.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <utility>

#include "common/ScratchBuffer.h"
#include "model/SentenceKernels.h"
#include "model/ThreadPool.h"

namespace ProjectKey {

namespace {

constexpr char kMagicPkbp[8] = {'P', 'K', 'B', 'P', '0', '0', '0', '1'};
constexpr char kMagicPkbp2[8] = {'P', 'K', 'B', 'P', '0', '0', '0', '2'};
constexpr int kMaxPkbpVocab = 1 << 18;
constexpr int kMaxPkbpLayers = 64;
constexpr int kMaxPkbpEmbd = 4096;
constexpr int kMaxPkbpFfn = 16384;
constexpr int kMaxPkbpMaxLen = 4096;
constexpr uint32_t kMaxPkbpMerges = 1u << 19;
constexpr const char* kPrefixEmpty = "\xE4\xBB\xA5\xE4\xB8\x8B\xE6\x98\xAF\xE4\xB8\x80\xE5\x8F\xA5\xE9\x80\x9A\xE9\xA0\x86\xE7\x9A\x84\xE5\x8F\xB0\xE7\x81\xA3\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87\xEF\xBC\x9A\xE3\x80\x8C";
constexpr const char* kCloseQuote = "\xE3\x80\x8D";

inline uint64_t PairKey(uint32_t a, uint32_t b) { return (static_cast<uint64_t>(a) << 32) | b; }

void RmsNormRow(const float* x, int n, const float* w, float* y) {
  float ss = 0.0f;
  for (int i = 0; i < n; ++i) ss += x[i] * x[i];
  const float scale = 1.0f / std::sqrt(ss / static_cast<float>(n) + 1e-6f);
  for (int i = 0; i < n; ++i) y[i] = x[i] * scale * w[i];
}

void ApplyRopeInterleaved(float* vec, int heads, int headDim, int pos, const float* cosTable, const float* sinTable) {
  const int half = headDim >> 1;
  const float* c = cosTable + static_cast<size_t>(pos) * half;
  const float* s = sinTable + static_cast<size_t>(pos) * half;
  for (int h = 0; h < heads; ++h) {
    float* v = vec + static_cast<size_t>(h) * headDim;
    for (int i = 0; i < half; ++i) {
      const float x1 = v[2 * i];
      const float x2 = v[2 * i + 1];
      v[2 * i] = x1 * c[i] - x2 * s[i];
      v[2 * i + 1] = x1 * s[i] + x2 * c[i];
    }
  }
}

void MatMulQ4Range(const float* x, int rows, int in, int out, const uint8_t* q4, const float* zeroBias,
                   float* y, int from, int to) {
  MatMulColsRangeQ4(x, rows, in, out, q4, zeroBias, y, from, to);
}

std::pair<int, int> SplitRange(int total, int tid, int nThreads, int align) {
  const int units = (total + align - 1) / align;
  const int u0 = (units * tid) / nThreads;
  const int u1 = (units * (tid + 1)) / nThreads;
  return {std::min(total, u0 * align), std::min(total, u1 * align)};
}

std::string LastUtf8Chars(std::string_view s, size_t maxChars) {
  std::vector<size_t> starts;
  for (size_t i = 0; i < s.size();) {
    starts.push_back(i);
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) i += 1;
    else if ((c & 0xE0) == 0xC0) i += 2;
    else if ((c & 0xF0) == 0xE0) i += 3;
    else i += 4;
  }
  if (starts.size() <= maxChars) return std::string(s);
  return std::string(s.substr(starts[starts.size() - maxChars]));
}

}  // namespace

bool PKBPEModel::load(const std::string& path) {
  file_.close();
  layers_ = 0;
  flags_ = 0;
  rwHidden_ = 0;
  rewardFc1Offset_ = 0;
  rwFc1B_.clear();
  rwFc2W_.clear();
  rwTokW_.clear();
  rwFc2B_ = rwTokB_ = 0.0f;
  pieceArena_.clear();
  vocabSorted_.clear();
  mergeSorted_.clear();
  embedScales_.clear();
  layerOffsets_.clear();
  normF_.clear();

  std::error_code ec;
  const auto fileSize = std::filesystem::file_size(
      std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size())), ec);
  if (ec || fileSize < 52) return false;

  file_.open(path.c_str(), nullptr);
  int64_t pos = 0;
  auto fail = [&]() -> bool {
    layers_ = 0;
    flags_ = 0;
    rwHidden_ = 0;
    rewardFc1Offset_ = 0;
    rwFc1B_.clear();
    rwFc2W_.clear();
    rwTokW_.clear();
    rwFc2B_ = rwTokB_ = 0.0f;
    pieceArena_.clear();
    vocabSorted_.clear();
    mergeSorted_.clear();
    embedScales_.clear();
    layerOffsets_.clear();
    normF_.clear();
    ropeCos_.clear();
    ropeSin_.clear();
    zeroBias_.clear();
    file_.close();
    return false;
  };
  auto readExact = [&](void* dst, size_t n) -> bool {
    if (pos < 0 || static_cast<uint64_t>(pos) > fileSize || n > fileSize - static_cast<uint64_t>(pos)) return false;
    if (!file_.readRange(dst, n, pos)) return false;
    pos += static_cast<int64_t>(n);
    return true;
  };

  char magic[8]{};
  if (!readExact(magic, 8)) return fail();
  const bool isV1 = std::memcmp(magic, kMagicPkbp, 8) == 0;
  const bool isV2 = std::memcmp(magic, kMagicPkbp2, 8) == 0;
  if (!isV1 && !isV2) return fail();
  uint32_t hdr[8]{};
  float theta = 10000.0f;
  uint32_t tokN = 0, mergeN = 0;
  if (!readExact(hdr, sizeof(hdr)) || !readExact(&theta, sizeof(theta)) ||
      !readExact(&tokN, sizeof(tokN)) || !readExact(&mergeN, sizeof(mergeN))) {
    return fail();
  }
  if (hdr[0] <= 4 || hdr[0] > static_cast<uint32_t>(kMaxPkbpVocab) ||
      hdr[1] == 0 || hdr[1] > static_cast<uint32_t>(kMaxPkbpLayers) ||
      hdr[2] == 0 || hdr[3] == 0 || (hdr[2] % hdr[3]) != 0 ||
      hdr[4] == 0 || hdr[4] > static_cast<uint32_t>(kMaxPkbpEmbd) ||
      (hdr[4] % hdr[2]) != 0 || (hdr[4] % 32) != 0 ||
      hdr[5] == 0 || hdr[5] > static_cast<uint32_t>(kMaxPkbpFfn) || (hdr[5] % 32) != 0 ||
      hdr[6] < 4 || hdr[6] > static_cast<uint32_t>(kMaxPkbpMaxLen) ||
      !std::isfinite(theta) || theta <= 0.0f ||
      tokN == 0 || tokN > hdr[0] || mergeN > kMaxPkbpMerges) {
    return fail();
  }
  vocab_ = static_cast<int>(hdr[0]);
  layers_ = static_cast<int>(hdr[1]);
  heads_ = static_cast<int>(hdr[2]);
  kvHeads_ = static_cast<int>(hdr[3]);
  embd_ = static_cast<int>(hdr[4]);
  ffnDim_ = static_cast<int>(hdr[5]);
  maxLen_ = static_cast<int>(hdr[6]);
  flags_ = hdr[7];
  ropeTheta_ = theta;
  if (isV1 && (flags_ & ~1u) != 0) return fail();
  if (isV2 && (flags_ & ~3u) != 0) return fail();
  const int headDim = embd_ / heads_;
  const int kvDim = kvHeads_ * headDim;
  const int qkvDim = embd_ + 2 * kvDim;
  if (headDim < 2 || (headDim % 2) != 0 || (qkvDim % 32) != 0) return fail();

  // Read embedded BPE vocab into compact flat arena + sorted index (~450 KiB total!)
  pieceArena_.reserve(std::min<size_t>(static_cast<size_t>(tokN) * 8, fileSize));
  vocabSorted_.reserve(tokN);
  std::fill(std::begin(byteTokIds_), std::end(byteTokIds_), UINT32_MAX);
  for (uint32_t i = 0; i < tokN; ++i) {
    uint16_t len = 0;
    if (!readExact(&len, sizeof(len))) return fail();
    if (static_cast<uint64_t>(pieceArena_.size()) + len > UINT32_MAX) return fail();
    const uint32_t off = static_cast<uint32_t>(pieceArena_.size());
    if (len > 0) {
      pieceArena_.resize(off + len);
      if (!readExact(pieceArena_.data() + off, len)) return fail();
      std::string_view piece(pieceArena_.data() + off, len);
      vocabSorted_.push_back({off, len, 0, i});
      if (len == 6 && piece[0] == '<' && piece[1] == '0' && piece[2] == 'x' && piece[5] == '>') {
        auto hex = [](char c) -> int {
          if (c >= '0' && c <= '9') return c - '0';
          if (c >= 'A' && c <= 'F') return c - 'A' + 10;
          if (c >= 'a' && c <= 'f') return c - 'a' + 10;
          return -1;
        };
        int h1 = hex(piece[3]), h2 = hex(piece[4]);
        if (h1 >= 0 && h2 >= 0) byteTokIds_[(h1 << 4) | h2] = i;
      }
    }
  }
  pieceArena_.shrink_to_fit();
  std::sort(vocabSorted_.begin(), vocabSorted_.end(), [&](const VocabEntry& a, const VocabEntry& b) {
    return std::string_view(pieceArena_.data() + a.off, a.len) < std::string_view(pieceArena_.data() + b.off, b.len);
  });
  vocabSorted_.shrink_to_fit();
  bosId_ = std::min<uint32_t>(2, static_cast<uint32_t>(vocab_ - 1));
  unkId_ = std::min<uint32_t>(3, static_cast<uint32_t>(vocab_ - 1));
  if (uint32_t id = findVocab("<bos>"); id != UINT32_MAX) bosId_ = id;
  if (uint32_t id = findVocab("<unk>"); id != UINT32_MAX) unkId_ = id;
  for (uint32_t& bid : byteTokIds_) {
    if (bid == UINT32_MAX) bid = unkId_;
  }

  // Read embedded BPE merges into compact sorted vector (~600 KiB total!)
  mergeSorted_.reserve(mergeN);
  std::string aBuf, bBuf, abBuf;
  for (uint32_t r = 0; r < mergeN; ++r) {
    uint16_t la = 0, lb = 0;
    if (!readExact(&la, sizeof(la))) return fail();
    aBuf.resize(la);
    if (la > 0 && !readExact(aBuf.data(), la)) return fail();
    if (!readExact(&lb, sizeof(lb))) return fail();
    bBuf.resize(lb);
    if (lb > 0 && !readExact(bBuf.data(), lb)) return fail();
    const uint32_t ida = findVocab(aBuf), idb = findVocab(bBuf);
    if (ida != UINT32_MAX && idb != UINT32_MAX) {
      abBuf.assign(aBuf);
      abBuf.append(bBuf);
      const uint32_t idab = findVocab(abBuf);
      if (idab != UINT32_MAX) {
        mergeSorted_.push_back({PairKey(ida, idb), r, idab});
      }
    }
  }
  std::sort(mergeSorted_.begin(), mergeSorted_.end(),
            [](const MergeEntry& x, const MergeEntry& y) { return x.key < y.key; });
  mergeSorted_.shrink_to_fit();

  // Embed metadata (data stays on disk and is read on demand!)
  if (flags_ & 1u) {
    const uint64_t embBytes = static_cast<uint64_t>(vocab_) * static_cast<uint64_t>(embd_ >> 5) * kQ4BlockBytes;
    if (embBytes > fileSize - static_cast<uint64_t>(pos)) return fail();
    embedDataOffset_ = static_cast<uint64_t>(pos);
    pos += static_cast<int64_t>(embBytes);
  } else {
    embedScales_.resize(static_cast<size_t>(vocab_));
    if (!readExact(embedScales_.data(), embedScales_.size() * sizeof(float))) return fail();
    const uint64_t embBytes = static_cast<uint64_t>(vocab_) * static_cast<uint64_t>(embd_);
    if (embBytes > fileSize - static_cast<uint64_t>(pos)) return fail();
    embedDataOffset_ = static_cast<uint64_t>(pos);
    pos += static_cast<int64_t>(embBytes);
  }

  // Layer offsets table + strict bounds verification against file size.
  layerOffsets_.resize(static_cast<size_t>(layers_) + 1);
  if (!readExact(layerOffsets_.data(), layerOffsets_.size() * sizeof(uint64_t))) return fail();
  const uint64_t normBytes = static_cast<uint64_t>(embd_) * sizeof(float);
  const uint64_t layerMinBytes =
      2 * normBytes +
      static_cast<uint64_t>(embd_) * static_cast<uint64_t>(qkvDim >> 5) * kQ4BlockBytes +
      static_cast<uint64_t>(embd_) * static_cast<uint64_t>(embd_ >> 5) * kQ4BlockBytes +
      static_cast<uint64_t>(embd_) * static_cast<uint64_t>((2 * ffnDim_) >> 5) * kQ4BlockBytes +
      static_cast<uint64_t>(ffnDim_) * static_cast<uint64_t>(embd_ >> 5) * kQ4BlockBytes;
  if (layerOffsets_[0] < static_cast<uint64_t>(pos) || layerOffsets_.back() > fileSize) return fail();
  for (int l = 0; l < layers_; ++l) {
    if (layerOffsets_[l + 1] < layerOffsets_[l] || layerOffsets_[l + 1] - layerOffsets_[l] < layerMinBytes ||
        layerOffsets_[l + 1] > fileSize) {
      return fail();
    }
  }
  if (normBytes > fileSize - layerOffsets_.back()) return fail();
  pos = static_cast<int64_t>(layerOffsets_.back());
  normF_.resize(static_cast<size_t>(embd_));
  if (!readExact(normF_.data(), normF_.size() * sizeof(float))) return fail();

  if (isV2 && (flags_ & 2u)) {
    uint32_t rwH = 0;
    if (!readExact(&rwH, sizeof(rwH)) || rwH == 0 || rwH > 4096) return fail();
    rwHidden_ = static_cast<int>(rwH);
    const uint64_t fc1Bytes = static_cast<uint64_t>(rwHidden_) * static_cast<uint64_t>(2 * embd_) * sizeof(float);
    if (fc1Bytes > fileSize - static_cast<uint64_t>(pos)) return fail();
    rewardFc1Offset_ = static_cast<uint64_t>(pos);
    pos += static_cast<int64_t>(fc1Bytes);
    rwFc1B_.resize(static_cast<size_t>(rwHidden_));
    rwFc2W_.resize(static_cast<size_t>(rwHidden_));
    rwTokW_.resize(static_cast<size_t>(embd_));
    if (!readExact(rwFc1B_.data(), rwFc1B_.size() * sizeof(float)) ||
        !readExact(rwFc2W_.data(), rwFc2W_.size() * sizeof(float)) ||
        !readExact(&rwFc2B_, sizeof(rwFc2B_)) ||
        !readExact(rwTokW_.data(), rwTokW_.size() * sizeof(float)) ||
        !readExact(&rwTokB_, sizeof(rwTokB_))) {
      return fail();
    }
  }

  // Precompute RoPE cos/sin tables
  const int half = headDim >> 1;
  ropeCos_.resize(static_cast<size_t>(maxLen_) * half);
  ropeSin_.resize(static_cast<size_t>(maxLen_) * half);
  for (int i = 0; i < half; ++i) {
    const double freq = 1.0 / std::pow(static_cast<double>(ropeTheta_), static_cast<double>(2 * i) / headDim);
    for (int p = 0; p < maxLen_; ++p) {
      const double ang = p * freq;
      ropeCos_[static_cast<size_t>(p) * half + i] = static_cast<float>(std::cos(ang));
      ropeSin_[static_cast<size_t>(p) * half + i] = static_cast<float>(std::sin(ang));
    }
  }
  zeroBias_.assign(static_cast<size_t>(std::max(2 * ffnDim_, qkvDim)), 0.0f);
  return true;
}

uint32_t PKBPEModel::findVocab(std::string_view piece) const {
  auto it = std::lower_bound(vocabSorted_.begin(), vocabSorted_.end(), piece,
                             [&](const VocabEntry& e, std::string_view p) {
                               return std::string_view(pieceArena_.data() + e.off, e.len) < p;
                             });
  if (it != vocabSorted_.end() && std::string_view(pieceArena_.data() + it->off, it->len) == piece) {
    return it->id;
  }
  return UINT32_MAX;
}

const PKBPEModel::MergeEntry* PKBPEModel::findMerge(uint64_t key) const {
  auto it = std::lower_bound(mergeSorted_.begin(), mergeSorted_.end(), key,
                             [](const MergeEntry& e, uint64_t k) { return e.key < k; });
  if (it != mergeSorted_.end() && it->key == key) return &(*it);
  return nullptr;
}

std::vector<uint32_t> PKBPEModel::encode(std::string_view utf8) const {
  if (utf8.empty() || !isLoaded()) return {};
  // Normalizer: replace ASCII space ' ' with SentencePiece metaspace '▁' (\xE2\x96\x81).
  std::string norm;
  norm.reserve(utf8.size() + 16);
  for (char ch : utf8) {
    if (ch == ' ') norm.append("\xE2\x96\x81", 3);
    else norm.push_back(ch);
  }
  // Initial UTF-8 codepoint symbols (or byte fallback <0xXX> if unknown).
  std::vector<uint32_t> ids;
  ids.reserve(norm.size());
  for (size_t i = 0; i < norm.size();) {
    const unsigned char c = static_cast<unsigned char>(norm[i]);
    size_t clen = 1;
    if (c < 0x80) clen = 1;
    else if ((c & 0xE0) == 0xC0) clen = 2;
    else if ((c & 0xF0) == 0xE0) clen = 3;
    else clen = 4;
    if (i + clen > norm.size()) clen = norm.size() - i;
    std::string_view cp(norm.data() + i, clen);
    const uint32_t vid = findVocab(cp);
    if (vid != UINT32_MAX) {
      ids.push_back(vid);
    } else {
      for (size_t k = 0; k < clen; ++k) {
        ids.push_back(byteTokIds_[static_cast<unsigned char>(norm[i + k])]);
      }
    }
    i += clen;
  }
  // Standard greedy BPE merge by lowest rank.
  while (ids.size() >= 2) {
    uint32_t bestRank = UINT32_MAX;
    size_t bestIdx = SIZE_MAX;
    uint32_t bestOut = 0;
    for (size_t i = 0; i + 1 < ids.size(); ++i) {
      if (const MergeEntry* m = findMerge(PairKey(ids[i], ids[i + 1])); m && m->rank < bestRank) {
        bestRank = m->rank;
        bestIdx = i;
        bestOut = m->outId;
      }
    }
    if (bestIdx == SIZE_MAX) break;
    ids[bestIdx] = bestOut;
    ids.erase(ids.begin() + static_cast<ptrdiff_t>(bestIdx + 1));
  }
  return ids;
}

std::vector<double> PKBPEModel::scoreCandidates(std::string_view beforeUtf8,
                                                const std::vector<std::string>& candidates,
                                                const CancelToken* cancel) const {
  return scoreCandidatesDual(beforeUtf8, candidates, cancel).lm;
}

PKBPEModel::DualScores PKBPEModel::scoreCandidatesDual(std::string_view beforeUtf8,
                                                       const std::vector<std::string>& candidates,
                                                       const CancelToken* cancel) const {
  DualScores dual;
  const size_t K = candidates.size();
  if (!isLoaded() || K == 0) return {};
  std::vector<double>& scores = dual.lm;
  scores.assign(K, 0.0);
  const bool wantReward = hasRewardHead();
  if (cancel) {
    if (cancel->isStale()) throw Cancelled{};
    if (cancel->isBidirExpired()) throw BidirTimeout{};
  }

  // Build prefix + candidate token sequences (exact match to train_pkbpe_kd.py / train_pkbpe_listnet.py).
  std::vector<uint32_t> prefixIds;
  prefixIds.push_back(bosId_);
  std::vector<uint32_t> suffixIds;
  if (!beforeUtf8.empty()) {
    std::string b = LastUtf8Chars(beforeUtf8, 48);
    auto bIds = encode(b);
    prefixIds.insert(prefixIds.end(), bIds.begin(), bIds.end());
  } else {
    auto pIds = encode(kPrefixEmpty);
    prefixIds.insert(prefixIds.end(), pIds.begin(), pIds.end());
    suffixIds = encode(kCloseQuote);
  }
  const int P = static_cast<int>(prefixIds.size());
  if (P >= maxLen_ - 2) return {};

  std::vector<std::vector<uint32_t>> candFull(K);
  for (size_t k = 0; k < K; ++k) {
    auto cIds = encode(candidates[k]);
    cIds.insert(cIds.end(), suffixIds.begin(), suffixIds.end());
    const int avail = maxLen_ - P;
    if (static_cast<int>(cIds.size()) > avail) cIds.resize(static_cast<size_t>(avail));
    candFull[k] = std::move(cIds);
  }

  // Longest prefix shared by ALL candidates (their log-probs add an identical constant to every candidate).
  int sharedCand = static_cast<int>(candFull[0].size());
  int minCandLen = sharedCand;
  for (size_t k = 1; k < K; ++k) {
    const int cLen = static_cast<int>(candFull[k].size());
    minCandLen = std::min(minCandLen, cLen);
    int m = std::min(sharedCand, cLen);
    int j = 0;
    while (j < m && candFull[k][j] == candFull[0][j]) ++j;
    sharedCand = j;
  }
  if (minCandLen > 0 && sharedCand >= minCandLen) sharedCand = minCandLen - 1;

  // General prefix tree (trie) over all candidates: deduplicates every shared prefix across any subset of candidates.
  std::vector<uint32_t> rowToks;
  std::vector<int> rowPos;
  std::vector<int> rowParent;
  rowToks.reserve(static_cast<size_t>(P + sharedCand) + K * 12);
  rowPos.reserve(static_cast<size_t>(P + sharedCand) + K * 12);
  rowParent.reserve(static_cast<size_t>(P + sharedCand) + K * 12);
  for (int i = 0; i < P; ++i) {
    rowToks.push_back(prefixIds[i]);
    rowPos.push_back(i);
    rowParent.push_back(i - 1);
  }

  struct PredTarget {
    int rowIdx;
    uint32_t targetTok;
    int candIdx;
  };
  std::vector<PredTarget> targets;
  std::vector<std::vector<int>> candRows(K);
  std::vector<std::vector<std::pair<uint32_t, int>>> children(static_cast<size_t>(P));

  for (size_t k = 0; k < K; ++k) {
    const int cLen = static_cast<int>(candFull[k].size());
    const int feedEnd = wantReward ? cLen : std::max(sharedCand, cLen - 1);
    candRows[k].reserve(static_cast<size_t>(cLen));
    int par = P - 1;
    for (int i = 0; i < cLen; ++i) {
      const uint32_t tid = candFull[k][i];
      if (i >= sharedCand) {
        targets.push_back({par, tid, static_cast<int>(k)});
      }
      if (i < feedEnd) {
        int child = -1;
        for (const auto& [ctok, crow] : children[static_cast<size_t>(par)]) {
          if (ctok == tid) {
            child = crow;
            break;
          }
        }
        if (child < 0) {
          child = static_cast<int>(rowToks.size());
          rowToks.push_back(tid);
          rowPos.push_back(P + i);
          rowParent.push_back(par);
          children[static_cast<size_t>(par)].push_back({tid, child});
          children.emplace_back();
        }
        candRows[k].push_back(child);
        par = child;
      }
    }
  }

  // Precompute flat causal ancestor chains for trie rows r >= P (rows 0..P-1 simply attend to 0..r).
  const int R = static_cast<int>(rowToks.size());
  if (R == 0 || targets.empty()) return {};
  std::vector<int> sufAncOff(static_cast<size_t>(R), 0);
  std::vector<int> sufAncLen(static_cast<size_t>(R), 0);
  std::vector<int> sufAncRows;
  sufAncRows.reserve(static_cast<size_t>(std::max(0, R - P)) * 16);
  std::vector<int> tmpChain;
  for (int r = P; r < R; ++r) {
    tmpChain.clear();
    for (int cur = r; cur >= P; cur = rowParent[cur]) tmpChain.push_back(cur);
    std::reverse(tmpChain.begin(), tmpChain.end());
    sufAncOff[r] = static_cast<int>(sufAncRows.size());
    sufAncLen[r] = static_cast<int>(tmpChain.size());
    sufAncRows.insert(sufAncRows.end(), tmpChain.begin(), tmpChain.end());
  }

  const int e = embd_;
  const int headDim = e / heads_;
  const int kvDim = kvHeads_ * headDim;
  const int qkvDim = e + 2 * kvDim;
  const int gqaRatio = heads_ / kvHeads_;
  const float invSqrtHead = 1.0f / std::sqrt(static_cast<float>(headDim));

  // Allocate minimal aliased ScratchBuffers (freed via munmap/VirtualFree on return!).
  // qkv and ffnGateUp never overlap in liveness; attnOut and ffnAct never overlap; normBuf and projOut never overlap.
  ScratchBuffer<float> x(static_cast<size_t>(R) * e);
  ScratchBuffer<float> normOrProj(static_cast<size_t>(R) * e);
  ScratchBuffer<float> bigBuf1(static_cast<size_t>(R) * std::max(qkvDim, 2 * ffnDim_));
  ScratchBuffer<float> bigBuf2(static_cast<size_t>(R) * std::max(e, ffnDim_));
  float* const normBuf = normOrProj.data();
  float* const projOut = normOrProj.data();
  float* const qkv = bigBuf1.data();
  float* const ffnGateUp = bigBuf1.data();
  float* const attnOut = bigBuf2.data();
  float* const ffnAct = bigBuf2.data();

  // Read token embeddings directly from disk (tiny reads, zero mmap!).
  {
    std::vector<uint8_t> rawRow(flags_ & 1u ? static_cast<size_t>(e >> 5) * kQ4BlockBytes : static_cast<size_t>(e));
    for (int r = 0; r < R; ++r) {
      if (cancel && (r & 15) == 0) {
        if (cancel->isStale()) throw Cancelled{};
        if (cancel->isBidirExpired()) throw BidirTimeout{};
      }
      const uint32_t tid = rowToks[r] < static_cast<uint32_t>(vocab_) ? rowToks[r] : unkId_;
      if (flags_ & 1u) {
        const int64_t off = static_cast<int64_t>(embedDataOffset_) + static_cast<int64_t>(tid) * rawRow.size();
        if (!file_.readRange(rawRow.data(), rawRow.size(), off)) return {};
        DequantizeQ4Row(rawRow.data(), e, x.data() + static_cast<size_t>(r) * e);
      } else {
        const int64_t off = static_cast<int64_t>(embedDataOffset_) + static_cast<int64_t>(tid) * e;
        if (!file_.readRange(rawRow.data(), static_cast<size_t>(e), off)) return {};
        DequantizeInt8Row(reinterpret_cast<const int8_t*>(rawRow.data()), embedScales_[tid],
                          x.data() + static_cast<size_t>(r) * e, e);
      }
    }
  }

  // Single reusable per-matrix streaming buffer (~1.73 MiB max for w_gateup instead of 3.4 MiB full layer!).
  const size_t normBytes = static_cast<size_t>(e) * sizeof(float);
  const size_t wqkvBytes = static_cast<size_t>(e) * (qkvDim >> 5) * kQ4BlockBytes;
  const size_t woBytes = static_cast<size_t>(e) * (e >> 5) * kQ4BlockBytes;
  const size_t wguBytes = static_cast<size_t>(e) * ((2 * ffnDim_) >> 5) * kQ4BlockBytes;
  const size_t wdownBytes = static_cast<size_t>(ffnDim_) * (e >> 5) * kQ4BlockBytes;
  const size_t rwFc1Bytes = wantReward ? static_cast<size_t>(rwHidden_) * static_cast<size_t>(2 * e) * sizeof(float) : 0;
  const size_t maxMatBytes = std::max({wqkvBytes, woBytes, wguBytes, wdownBytes, rwFc1Bytes});
  ScratchBuffer<uint8_t> matBuf(maxMatBytes);
  std::vector<float> norm1W(static_cast<size_t>(e));
  std::vector<float> norm2W(static_cast<size_t>(e));
  const int maxPool = std::min(Pool::Shared().maxThreads(), cancel ? kWideThreads : kDefaultThreads);
  const int chunks = R <= 1 ? 1 : maxPool;

  for (int l = 0; l < layers_; ++l) {
    if (cancel) {
      if (cancel->isStale()) throw Cancelled{};
      if (cancel->isBidirExpired()) throw BidirTimeout{};
    }
    const int64_t lOff = static_cast<int64_t>(layerOffsets_[l]);
    if (!file_.readRange(norm1W.data(), normBytes, lOff)) return {};
    if (!file_.readRange(norm2W.data(), normBytes, lOff + static_cast<int64_t>(normBytes))) return {};
    const int64_t wqkvOff = lOff + static_cast<int64_t>(2 * normBytes);
    const int64_t woOff = wqkvOff + static_cast<int64_t>(wqkvBytes);
    const int64_t wguOff = woOff + static_cast<int64_t>(woBytes);
    const int64_t wdownOff = wguOff + static_cast<int64_t>(wguBytes);

    if (!file_.readRange(matBuf.data(), wqkvBytes, wqkvOff)) return {};
    std::atomic<bool> ioFailed{false};
    {
      BurstStages stages(4);
      Pool::Shared().runBurst(chunks, [&] {
        int st = 0;
        std::vector<float> attW(static_cast<size_t>(maxLen_));
        stages.run(st++, chunks, [&](int c) {
          const auto [r0, r1] = SplitRange(R, c, chunks, 1);
          for (int r = r0; r < r1; ++r) {
            RmsNormRow(x.data() + static_cast<size_t>(r) * e, e, norm1W.data(), normBuf + static_cast<size_t>(r) * e);
          }
        });
        stages.run(st++, chunks, [&](int c) {
          const auto [c0, c1] = SplitRange(qkvDim, c, chunks, 32);
          MatMulQ4Range(normBuf, R, e, qkvDim, matBuf.data(), zeroBias_.data(), qkv, c0, c1);
        });
        stages.run(st++, chunks, [&](int c) {
          const auto [r0, r1] = SplitRange(R, c, chunks, 1);
          for (int r = r0; r < r1; ++r) {
            float* row = qkv + static_cast<size_t>(r) * qkvDim;
            ApplyRopeInterleaved(row, heads_, headDim, rowPos[r], ropeCos_.data(), ropeSin_.data());
            ApplyRopeInterleaved(row + e, kvHeads_, headDim, rowPos[r], ropeCos_.data(), ropeSin_.data());
          }
        });
        stages.run(st++, chunks, [&](int c) {
          if (c == 0 && !file_.readRange(matBuf.data(), woBytes, woOff)) ioFailed.store(true, std::memory_order_release);
          const auto [item0, item1] = SplitRange(R * heads_, c, chunks, 1);
          for (int item = item0; item < item1; ++item) {
            const int r = item / heads_;
            const int h = item % heads_;
            const int kvh = h / gqaRatio;
            const float* qh = qkv + static_cast<size_t>(r) * qkvDim + static_cast<size_t>(h) * headDim;
            const int nPref = (r < P) ? (r + 1) : P;
            const int nSuf = (r < P) ? 0 : sufAncLen[r];
            const int* sRows = (r < P) ? nullptr : (sufAncRows.data() + sufAncOff[r]);
            const int totalK = nPref + nSuf;

            float most = -std::numeric_limits<float>::infinity();
            for (int k = 0; k < nPref; ++k) {
              const float* kh = qkv + static_cast<size_t>(k) * qkvDim + e + static_cast<size_t>(kvh) * headDim;
              const float sc = DotProduct(qh, kh, headDim) * invSqrtHead;
              attW[k] = sc;
              if (sc > most) most = sc;
            }
            for (int k = 0; k < nSuf; ++k) {
              const int kr = sRows[k];
              const float* kh = qkv + static_cast<size_t>(kr) * qkvDim + e + static_cast<size_t>(kvh) * headDim;
              const float sc = DotProduct(qh, kh, headDim) * invSqrtHead;
              attW[nPref + k] = sc;
              if (sc > most) most = sc;
            }
            float sum = 0.0f;
            for (int k = 0; k < totalK; ++k) sum += (attW[k] = std::exp(attW[k] - most));
            const float invSum = 1.0f / sum;
            float* o = attnOut + static_cast<size_t>(r) * e + static_cast<size_t>(h) * headDim;
            std::fill(o, o + headDim, 0.0f);
            for (int k = 0; k < nPref; ++k) {
              const float* vh = qkv + static_cast<size_t>(k) * qkvDim + e + kvDim + static_cast<size_t>(kvh) * headDim;
              AddScaled(o, vh, attW[k] * invSum, headDim);
            }
            for (int k = 0; k < nSuf; ++k) {
              const int kr = sRows[k];
              const float* vh = qkv + static_cast<size_t>(kr) * qkvDim + e + kvDim + static_cast<size_t>(kvh) * headDim;
              AddScaled(o, vh, attW[nPref + k] * invSum, headDim);
            }
          }
        });
      });
    }
    if (ioFailed.load(std::memory_order_acquire)) return {};

    {
      BurstStages stages(4);
      Pool::Shared().runBurst(chunks, [&] {
        int st = 0;
        stages.run(st++, chunks, [&](int c) {
          const auto [c0, c1] = SplitRange(e, c, chunks, 32);
          MatMulQ4Range(attnOut, R, e, e, matBuf.data(), zeroBias_.data(), projOut, c0, c1);
        });
        stages.run(st++, chunks, [&](int c) {
          if (c == 0 && !file_.readRange(matBuf.data(), wguBytes, wguOff)) ioFailed.store(true, std::memory_order_release);
          const auto [r0, r1] = SplitRange(R, c, chunks, 1);
          for (int r = r0; r < r1; ++r) {
            float* xr = x.data() + static_cast<size_t>(r) * e;
            const float* pr = projOut + static_cast<size_t>(r) * e;
            for (int i = 0; i < e; ++i) xr[i] += pr[i];
            RmsNormRow(xr, e, norm2W.data(), normBuf + static_cast<size_t>(r) * e);
          }
        });
        if (ioFailed.load(std::memory_order_acquire)) return;
        stages.run(st++, chunks, [&](int c) {
          const auto [c0, c1] = SplitRange(2 * ffnDim_, c, chunks, 32);
          MatMulQ4Range(normBuf, R, e, 2 * ffnDim_, matBuf.data(), zeroBias_.data(), ffnGateUp, c0, c1);
        });
        stages.run(st++, chunks, [&](int c) {
          if (c == 0 && !file_.readRange(matBuf.data(), wdownBytes, wdownOff)) ioFailed.store(true, std::memory_order_release);
          const auto [r0, r1] = SplitRange(R, c, chunks, 1);
          for (int r = r0; r < r1; ++r) {
            const float* gu = ffnGateUp + static_cast<size_t>(r) * (2 * ffnDim_);
            const float* up = gu + ffnDim_;
            float* act = ffnAct + static_cast<size_t>(r) * ffnDim_;
            for (int i = 0; i < ffnDim_; ++i) {
              const float g = gu[i];
              act[i] = (g / (1.0f + std::exp(-g))) * up[i];
            }
          }
        });
      });
    }
    if (ioFailed.load(std::memory_order_acquire)) return {};

    // Down projection + residual
    {
      BurstStages stages2(2);
      Pool::Shared().runBurst(chunks, [&] {
        int st = 0;
        stages2.run(st++, chunks, [&](int c) {
          const auto [c0, c1] = SplitRange(e, c, chunks, 32);
          MatMulQ4Range(ffnAct, R, ffnDim_, e, matBuf.data(), zeroBias_.data(), projOut, c0, c1);
        });
        stages2.run(st++, chunks, [&](int c) {
          const auto [r0, r1] = SplitRange(R, c, chunks, 1);
          for (int r = r0; r < r1; ++r) {
            float* xr = x.data() + static_cast<size_t>(r) * e;
            const float* pr = projOut + static_cast<size_t>(r) * e;
            for (int i = 0; i < e; ++i) xr[i] += pr[i];
          }
        });
      });
    }
  }

  // Free all intermediate transformer activations before reward & lm_head streaming!
  ScratchBuffer<float>().swap(normOrProj);
  ScratchBuffer<float>().swap(bigBuf1);
  ScratchBuffer<float>().swap(bigBuf2);

  // Dual-Head Discriminative Sequence+Token Reward Head (PKBP0002 flags & 2): computed before freeing x!
  if (wantReward) {
    if (cancel) {
      if (cancel->isStale()) throw Cancelled{};
      if (cancel->isBidirExpired()) throw BidirTimeout{};
    }
    dual.reward.assign(K, 0.0);
    if (!file_.readRange(matBuf.data(), rwFc1Bytes, static_cast<int64_t>(rewardFc1Offset_))) return {};
    const float* fc1W = reinterpret_cast<const float*>(matBuf.data());
    std::vector<float> hRow(static_cast<size_t>(e));
    std::vector<float> feat(static_cast<size_t>(2 * e));
    for (size_t k = 0; k < K; ++k) {
      if (cancel) {
        if (cancel->isStale()) throw Cancelled{};
        if (cancel->isBidirExpired()) throw BidirTimeout{};
      }
      std::fill(feat.begin(), feat.end(), 0.0f);
      double rTokSum = 0.0;
      int cnt = 0;
      auto visitRow = [&](int r) {
        RmsNormRow(x.data() + static_cast<size_t>(r) * e, e, normF_.data(), hRow.data());
        for (int i = 0; i < e; ++i) feat[i] += hRow[i];
        std::copy_n(hRow.data(), e, feat.data() + e);  // last visited row becomes h_last
        rTokSum += static_cast<double>(DotProduct(hRow.data(), rwTokW_.data(), e)) + static_cast<double>(rwTokB_);
        ++cnt;
      };
      for (int r : candRows[k]) visitRow(r);
      if (cnt > 0) {
        const float invC = 1.0f / static_cast<float>(cnt);
        for (int i = 0; i < e; ++i) feat[i] *= invC;
        double rSeq = static_cast<double>(rwFc2B_);
        for (int h = 0; h < rwHidden_; ++h) {
          const float v = DotProduct(feat.data(), fc1W + static_cast<size_t>(h) * (2 * e), 2 * e) + rwFc1B_[h];
          const float g = 0.5f * v * (1.0f + std::erf(v * 0.7071067812f));
          rSeq += static_cast<double>(g) * static_cast<double>(rwFc2W_[h]);
        }
        dual.reward[k] = rSeq + rTokSum / std::sqrt(static_cast<double>(cnt));
      }
    }
  }

  // Collect unique rows that actually predict a candidate token (skipping prefix positions 0..P-2!).
  std::vector<int> uniqRows;
  uniqRows.reserve(targets.size());
  for (const auto& t : targets) uniqRows.push_back(t.rowIdx);
  std::sort(uniqRows.begin(), uniqRows.end());
  uniqRows.erase(std::unique(uniqRows.begin(), uniqRows.end()), uniqRows.end());
  const int U = static_cast<int>(uniqRows.size());
  std::vector<int> rowToU(static_cast<size_t>(R), -1);
  for (int u = 0; u < U; ++u) rowToU[uniqRows[u]] = u;

  ScratchBuffer<float> hFinal(static_cast<size_t>(U) * e);
  for (int u = 0; u < U; ++u) {
    RmsNormRow(x.data() + static_cast<size_t>(uniqRows[u]) * e, e, normF_.data(),
               hFinal.data() + static_cast<size_t>(u) * e);
  }
  ScratchBuffer<float>().swap(x);

  // Reuse matBuf (~1.73 MiB) to stream tied embed/lm_head in 1,024-row slices (~0.75 MiB INT8 / 0.42 MiB Q4)!
  constexpr int kSliceVocab = 1024;
  const size_t embRowBytes = (flags_ & 1u) ? static_cast<size_t>(e >> 5) * kQ4BlockBytes : static_cast<size_t>(e);
  if (matBuf.size() < static_cast<size_t>(kSliceVocab) * embRowBytes) {
    matBuf.resize(static_cast<size_t>(kSliceVocab) * embRowBytes);
  }
  ScratchBuffer<uint8_t>& embSlice = matBuf;
  std::vector<double> uMax(static_cast<size_t>(U), -std::numeric_limits<double>::infinity());
  std::vector<double> uSum(static_cast<size_t>(U), 0.0);
  std::vector<float> tgtLogits(targets.size(), -100.0f);

  std::vector<std::vector<double>> chunkMax(static_cast<size_t>(chunks),
                                            std::vector<double>(static_cast<size_t>(U), -std::numeric_limits<double>::infinity()));
  std::vector<std::vector<double>> chunkSum(static_cast<size_t>(chunks), std::vector<double>(static_cast<size_t>(U), 0.0));

  const int numSlices = (vocab_ + kSliceVocab - 1) / kSliceVocab;
  BurstStages lmSt(2 * numSlices);
  std::atomic<bool> lmStale{false};
  std::atomic<bool> lmTimedOut{false};
  std::atomic<bool> lmIoFailed{false};

  Pool::Shared().runBurst(chunks, [&] {
    constexpr int kTile = 64;
    std::vector<float> scratchTile(static_cast<size_t>(kTile) * e);
    std::vector<float> tileLogits(static_cast<size_t>(U) * kTile);
    int stage = 0;

    for (int s = 0; s < numSlices; ++s) {
      const int vStart = s * kSliceVocab;
      const int vCount = std::min(kSliceVocab, vocab_ - vStart);

      lmSt.run(stage++, chunks, [&](int c) {
        if (c != 0) return;
        if (cancel) {
          if (cancel->isStale()) {
            lmStale.store(true, std::memory_order_relaxed);
            return;
          }
          if (cancel->isBidirExpired()) {
            lmTimedOut.store(true, std::memory_order_relaxed);
            return;
          }
        }
        const int64_t off = static_cast<int64_t>(embedDataOffset_) + static_cast<int64_t>(vStart) * embRowBytes;
        if (!file_.readRange(embSlice.data(), static_cast<size_t>(vCount) * embRowBytes, off)) {
          lmIoFailed.store(true, std::memory_order_relaxed);
          return;
        }
        // Extract exact target logits for targets in [vStart, vStart + vCount).
        for (size_t ti = 0; ti < targets.size(); ++ti) {
          const int tid = static_cast<int>(targets[ti].targetTok);
          if (tid < vStart || tid >= vStart + vCount) continue;
          const int rel = tid - vStart;
          if (flags_ & 1u) {
            DequantizeQ4Row(embSlice.data() + static_cast<size_t>(rel) * embRowBytes, e, scratchTile.data());
          } else {
            const int8_t* q8 = reinterpret_cast<const int8_t*>(embSlice.data()) + static_cast<size_t>(rel) * e;
            DequantizeInt8Row(q8, embedScales_[tid], scratchTile.data(), e);
          }
          const int u = rowToU[targets[ti].rowIdx];
          tgtLogits[ti] = DotProduct(hFinal.data() + static_cast<size_t>(u) * e, scratchTile.data(), e);
        }
      });

      if (lmStale.load(std::memory_order_relaxed) || lmTimedOut.load(std::memory_order_relaxed) ||
          lmIoFailed.load(std::memory_order_relaxed)) {
        return;
      }

      lmSt.run(stage++, chunks, [&](int c) {
        const auto [rel0, rel1] = SplitRange(vCount, c, chunks, 8);
        if (rel0 >= rel1) return;

        for (int offV = rel0; offV < rel1; offV += kTile) {
          const int cnt = std::min(kTile, rel1 - offV);
          if (flags_ & 1u) {
            MatMulTransposedBlockQ4(hFinal.data(), U, e, cnt,
                                    embSlice.data() + static_cast<size_t>(offV) * embRowBytes, tileLogits.data(), 0,
                                    cnt, scratchTile.data());
          } else {
            const int8_t* int8Slice = reinterpret_cast<const int8_t*>(embSlice.data()) + static_cast<size_t>(offV) * e;
            const float* scSlice = embedScales_.data() + vStart + offV;
#if PK_X86_SIMD
            if (X86Features().avx2Fma) {
              MatMulTransposedBlockInt8Avx2(hFinal.data(), U, e, cnt, int8Slice, scSlice, tileLogits.data(), 0, cnt);
            } else {
              for (int vi = 0; vi < cnt; ++vi) {
                DequantizeInt8Row(int8Slice + static_cast<size_t>(vi) * e, scSlice[vi], scratchTile.data(), e);
                for (int u = 0; u < U; ++u) {
                  tileLogits[static_cast<size_t>(u) * cnt + vi] =
                      DotProduct(hFinal.data() + static_cast<size_t>(u) * e, scratchTile.data(), e);
                }
              }
            }
#elif PK_ARM_NEON
            MatMulTransposedBlockInt8Neon(hFinal.data(), U, e, cnt, int8Slice, scSlice, tileLogits.data(), 0, cnt);
#elif PK_USE_APPLE_ACCELERATE
            if (__builtin_available(macOS 13.3, iOS 16.4, *)) {
              for (int vi = 0; vi < cnt; ++vi) {
                DequantizeInt8Row(int8Slice + static_cast<size_t>(vi) * e, scSlice[vi],
                                  scratchTile.data() + static_cast<size_t>(vi) * e, e);
              }
              cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, U, cnt, e, 1.0f, hFinal.data(), e,
                          scratchTile.data(), e, 0.0f, tileLogits.data(), cnt);
            } else {
              for (int vi = 0; vi < cnt; ++vi) {
                DequantizeInt8Row(int8Slice + static_cast<size_t>(vi) * e, scSlice[vi], scratchTile.data(), e);
                for (int u = 0; u < U; ++u) {
                  tileLogits[static_cast<size_t>(u) * cnt + vi] =
                      DotProduct(hFinal.data() + static_cast<size_t>(u) * e, scratchTile.data(), e);
                }
              }
            }
#else
            for (int vi = 0; vi < cnt; ++vi) {
              DequantizeInt8Row(int8Slice + static_cast<size_t>(vi) * e, scSlice[vi], scratchTile.data(), e);
              for (int u = 0; u < U; ++u) {
                tileLogits[static_cast<size_t>(u) * cnt + vi] =
                    DotProduct(hFinal.data() + static_cast<size_t>(u) * e, scratchTile.data(), e);
              }
            }
#endif
          }
          for (int u = 0; u < U; ++u) {
            const float* lg = tileLogits.data() + static_cast<size_t>(u) * cnt;
            float most = lg[0];
            for (int vi = 1; vi < cnt; ++vi) {
              if (lg[vi] > most) most = lg[vi];
            }
            const double sum = SumExpNeg(lg, most, cnt);
            MergeLogSumExp(chunkMax[c][u], chunkSum[c][u], static_cast<double>(most), sum);
          }
        }
      });
    }
  });
  if (lmStale.load(std::memory_order_relaxed)) throw Cancelled{};
  if (lmTimedOut.load(std::memory_order_relaxed)) throw BidirTimeout{};
  if (lmIoFailed.load(std::memory_order_relaxed)) return {};

  for (int u = 0; u < U; ++u) {
    for (int c = 0; c < chunks; ++c) {
      if (chunkSum[c][u] > 0.0) MergeLogSumExp(uMax[u], uSum[u], chunkMax[c][u], chunkSum[c][u]);
    }
  }

  const double invLn10 = 1.0 / std::log(10.0);
  std::vector<double> uLogZ(static_cast<size_t>(U));
  for (int u = 0; u < U; ++u) uLogZ[u] = uMax[u] + std::log(std::max(uSum[u], 1e-300));

  for (size_t ti = 0; ti < targets.size(); ++ti) {
    const int u = rowToU[targets[ti].rowIdx];
    const double lp = (static_cast<double>(tgtLogits[ti]) - uLogZ[u]) * invLn10;
    scores[static_cast<size_t>(targets[ti].candIdx)] += lp;
  }
  return dual;
}

}  // namespace ProjectKey
