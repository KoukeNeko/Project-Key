#include "model/SentenceModel.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <numeric>

#include "model/SentenceKernels.h"
#include "model/ThreadPool.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#if defined(__linux__) || defined(__APPLE__)
#include <unistd.h>  // sysconf
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

// On desktop macOS keep clean, reclaimable model pages and the widening
// tile across keystrokes. Composer reset frees the tile, and the input
// method gives the pages back once typing pauses (ReleaseModelPages). Keep
// the smaller working set on memory-constrained Apple keyboards.
#if PK_USE_APPLE_ACCELERATE && TARGET_OS_OSX && defined(__aarch64__)
#define PK_KEEP_COMPOSITION_PAGES 1
#else
#define PK_KEEP_COMPOSITION_PAGES 0
#endif

namespace ProjectKey {

namespace {

constexpr char kMagicV1[8] = {'P', 'K', 'S', 'M', '0', '0', '0', '1'};
constexpr char kMagicV2[8] = {'P', 'K', 'S', 'M', '0', '0', '0', '2'};
constexpr char kMagicV3[8] = {'P', 'K', 'S', 'M', '0', '0', '0', '3'};
constexpr char kMagicPkbm[8] = {'P', 'K', 'B', 'M', '0', '0', '0', '1'};
constexpr char kMagicPkbmV2[8] = {'P', 'K', 'B', 'M', '0', '0', '0', '2'};
constexpr char kMagicPkbmV3[8] = {'P', 'K', 'B', 'M', '0', '0', '0', '3'};
constexpr char kMagicPkrr[8] = {'P', 'K', 'R', 'R', '0', '0', '0', '1'};
constexpr uint32_t kStart = 2, kEnd = 3;  // [CLS] and [SEP], as tools/lm-trainer/prepare.py wraps sentences
constexpr int kMaxVocab = 1 << 20;
constexpr int kMaxLayers = 64;
constexpr int kMaxEmbd = 4096;
constexpr int kMaxContext = 4096;
constexpr size_t kCacheSlack = 32;
// Keep enough hot prefixes for incremental reads across kSentencePaths = 24 without thrashing.
// makeRoom protects every ancestor still needed by a live branch, even beyond this target.
#if defined(__APPLE__) && TARGET_OS_IOS
constexpr size_t kPrefixBudget = 48 + kCacheSlack;
#else
constexpr size_t kPrefixBudget = 160;
#endif
#if (defined(__linux__) || defined(_WIN32)) && (defined(__x86_64__) || defined(_M_X64))
constexpr size_t kPrefixRows = 64;
constexpr size_t kRunRows = 128;
#else
constexpr size_t kPrefixRows = 32;
constexpr size_t kRunRows = 32;
#endif
#if PK_USE_APPLE_ACCELERATE
#if TARGET_OS_OSX
constexpr size_t kAccelerateTileFloats = 524288;  // 2 MiB widening tile on desktop macOS (freed on clear)
#else
constexpr size_t kAccelerateTileFloats = 131072;  // 512 KiB widening tile on memory-constrained Apple keyboards
#endif
constexpr int kLogitChunk = 2048;                 // online log-sum-exp chunk for Accelerate path
#else
constexpr int kVocabTile = 72;                    // L1-resident tile (multiple of 3, 4, 8) for fused vocab matmul + logSumExp
#endif

#if !PK_USE_APPLE_ACCELERATE
// Partitions [0, total) across threads aligned to `align` (power of 2) so SIMD strips stay aligned.
std::pair<int, int> ThreadRange(int total, int tid, int numThreads, int align = 1) {
  const int units = (total + align - 1) / align;
  const int uFrom = (units * tid) / numThreads;
  const int uTo = (units * (tid + 1)) / numThreads;
  return {std::min(total, uFrom * align), std::min(total, uTo * align)};
}
#endif

// Symmetric per-head INT8 quantization for causal KV cache keys and values (4x smaller than float32).
inline void QuantizeRowInt8(const float* src, int heads, int headSize, int8_t* dst, float* scales) {
  for (int h = 0; h < heads; ++h) {
    const float* sh = src + static_cast<size_t>(h) * headSize;
    int8_t* dh = dst + static_cast<size_t>(h) * headSize;
    float mx = 0.0f;
    for (int i = 0; i < headSize; ++i) {
      const float a = std::fabs(sh[i]);
      if (a > mx) mx = a;
    }
    const float sc = mx > 0.0f ? (mx / 127.0f) : 0.0f;
    const float inv = mx > 0.0f ? (127.0f / mx) : 0.0f;
    scales[h] = sc;
    for (int i = 0; i < headSize; ++i) {
      const float q = sh[i] * inv;
      const int v = static_cast<int>(q >= 0.0f ? q + 0.5f : q - 0.5f);
      dh[i] = static_cast<int8_t>(std::clamp(v, -127, 127));
    }
  }
}

bool ValidateDimensions(int vocab, int layers, int heads, int embd, int context) {
  return vocab > 4 && layers > 0 && heads > 0 && embd > 0 && (embd % heads == 0) && context > 1 &&
         vocab <= kMaxVocab && layers <= kMaxLayers && embd <= kMaxEmbd && context <= kMaxContext;
}

}  // namespace

#ifdef _WIN32
// On Windows desktop keep both compact Q4 models' clean, read-only pages resident during active
// typing (as macOS desktop does, ~109–114 MiB PeakWS while eliminating ~20 ms soft page faults
// on ambiguous sentences) and release them when typing pauses (ReleaseModelPages).
// PROJECTKEY_LAYER_STREAM=1 opts into per-layer streaming for both models (~35–37 MiB PeakWS).
bool LayerStreamActive() {
  static const bool enabled = [] {
    const char* value = std::getenv("PROJECTKEY_LAYER_STREAM");
    return value && value[0] == '1';
  }();
  return enabled;
}
#endif

// Zero-mmap single-buffer FileReads::readRange() streaming for Q4 models (PKSM0003/PKBM0003/PKRR0001).
// Eliminates both Linux/macOS mapped RSS bloat and Windows VirtualUnlock soft page-fault stalls!
bool ReadStreamActive() {
  static const bool enabled = [] {
    const char* value = std::getenv("PROJECTKEY_READ_STREAM");
    if (value) return value[0] == '1';
    return true;
  }();
  return enabled;
}

void SentenceModel::SetWorkerStart(void (*start)(), bool wideBatches) {
  gWideBatches.store(wideBatches);
  gWorkerStart.store(start, std::memory_order_release);
}

void SentenceModel::releasePages() const {
  if (readStream_) return;
  // The pages stay in the system's file cache, so the next composition maps them back cheaply.
  pages_.release(0, file_.length());
}

void SentenceModel::releaseComposedPages() const {
#ifdef _WIN32
  if (!LayerStreamActive()) return;
#endif
  releasePages();
}

#if PK_USE_APPLE_ACCELERATE
namespace {
// The rows of weight from `from` on, count of them, as floats: what cblas_sgemm reads.
void Widen(const float* fp32, const uint16_t* fp16, const int8_t* int8, const uint8_t* q4,
           const std::vector<float>& scales, int cols, int from, int count, float* dst) {
  if (fp32) {
    std::memcpy(dst, fp32 + static_cast<size_t>(from) * cols, static_cast<size_t>(count) * cols * sizeof(float));
    return;
  }
  if (fp16) {
    WidenFp16Row(fp16 + static_cast<size_t>(from) * cols, dst, count * cols);
    return;
  }
  if (q4) {
    const size_t rowBytes = static_cast<size_t>(cols >> 5) * kQ4BlockBytes;
    for (int r = 0; r < count; ++r) {
      DequantizeQ4Row(q4 + static_cast<size_t>(from + r) * rowBytes, cols, dst + static_cast<size_t>(r) * cols);
    }
    return;
  }
  for (int r = 0; r < count; r++) {
    DequantizeInt8Row(int8 + static_cast<size_t>(from + r) * cols, scales[from + r], dst + static_cast<size_t>(r) * cols, cols);
  }
}
}  // namespace
#endif

bool SentenceModel::loadFp16(const uint8_t* base, size_t size) {
  size_t offset = sizeof(kMagicV1);
  auto readBytes = [&](void* dst, size_t bytes) -> bool {
    if (bytes > size - offset) return false;
    std::memcpy(dst, base + offset, bytes);
    offset += bytes;
    return true;
  };
  uint32_t header[5]{};
  if (!readBytes(header, sizeof(header))) return false;
  int vocab = static_cast<int>(header[0]), layers = static_cast<int>(header[1]),
      heads = static_cast<int>(header[2]), embd = static_cast<int>(header[3]),
      context = static_cast<int>(header[4]);
  if (!ValidateDimensions(vocab, layers, heads, embd, context)) return false;

  std::vector<uint32_t> codePoints(vocab);
  if (!readBytes(codePoints.data(), static_cast<size_t>(vocab) * sizeof(uint32_t))) return false;

  bool ok = true;
  auto takeHalfMatrix = [&](int rows, int cols) -> WeightMatrix {
    size_t count = static_cast<size_t>(rows) * static_cast<size_t>(cols);
    size_t bytes = count * sizeof(uint16_t);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    WeightMatrix matrix;
    matrix.rows = rows;
    matrix.cols = cols;
    matrix.fp16 = reinterpret_cast<const uint16_t*>(base + offset);
    offset += bytes;
    return matrix;
  };
  auto takeFloatFromHalf = [&](size_t count) -> std::vector<float> {
    size_t bytes = count * sizeof(uint16_t);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    const uint16_t* src = reinterpret_cast<const uint16_t*>(base + offset);
    offset += bytes;
    std::vector<float> values(count);
    for (size_t i = 0; i < count; i++) values[i] = HalfToFloat(src[i]);
    return values;
  };

  size_t e = static_cast<size_t>(embd);
  tokenEmbedding_ = takeHalfMatrix(vocab, embd);
  positionEmbedding_ = takeFloatFromHalf(static_cast<size_t>(context) * e);
  blocks_.clear();
  blocks_.reserve(static_cast<size_t>(layers));
  for (int l = 0; l < layers && ok; l++) {
    Layer layer;
    layer.ln1w = takeFloatFromHalf(e);
    layer.ln1b = takeFloatFromHalf(e);
    layer.attnW = takeHalfMatrix(embd, 3 * embd);
    layer.attnB = takeFloatFromHalf(3 * e);
    layer.projW = takeHalfMatrix(embd, embd);
    layer.projB = takeFloatFromHalf(e);
    layer.ln2w = takeFloatFromHalf(e);
    layer.ln2b = takeFloatFromHalf(e);
    layer.fcW = takeHalfMatrix(embd, 4 * embd);
    layer.fcB = takeFloatFromHalf(4 * e);
    layer.fcProjW = takeHalfMatrix(4 * embd, embd);
    layer.fcProjB = takeFloatFromHalf(e);
    blocks_.push_back(std::move(layer));
  }
  lnfW_ = takeFloatFromHalf(e);
  lnfB_ = takeFloatFromHalf(e);
  if (!ok) return false;

  indexTokens(codePoints);
  vocab_ = vocab;
  heads_ = heads;
  embd_ = embd;
  context_ = context;
  layers_ = layers;
  formatVersion_ = 1;
  flags_ = 0;
  selfNormLogZ_ = 0.0f;
  return true;
}

bool SentenceModel::loadQuantized(const uint8_t* base, size_t size, bool q4) {
  size_t offset = sizeof(kMagicV2);
  auto readBytes = [&](void* dst, size_t bytes) -> bool {
    if (bytes > size - offset) return false;
    if (base) {
      std::copy_n(base + offset, bytes, static_cast<uint8_t*>(dst));
    } else if (!pages_.readRange(dst, bytes, static_cast<int64_t>(offset))) {
      return false;
    }
    offset += bytes;
    return true;
  };
  uint32_t header[6]{};
  if (!readBytes(header, sizeof(header))) return false;
  int vocab = static_cast<int>(header[0]), layers = static_cast<int>(header[1]),
      heads = static_cast<int>(header[2]), embd = static_cast<int>(header[3]),
      context = static_cast<int>(header[4]);
  uint32_t flags = header[5];
  if (!ValidateDimensions(vocab, layers, heads, embd, context)) return false;
  if (q4 && (embd % 32 != 0)) return false;

  std::vector<uint32_t> codePoints(vocab);
  if (!readBytes(codePoints.data(), static_cast<size_t>(vocab) * sizeof(uint32_t))) return false;

  bool ok = true;
  auto takeFloatVec = [&](size_t count) -> std::vector<float> {
    size_t bytes = count * sizeof(float);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    std::vector<float> values(count);
    if (!readBytes(values.data(), bytes)) {
      ok = false;
      return {};
    }
    return values;
  };
  auto takeInt8Matrix = [&](int rows, int cols) -> WeightMatrix {
    WeightMatrix matrix;
    matrix.rows = rows;
    matrix.cols = cols;
    matrix.scales = takeFloatVec(static_cast<size_t>(rows));
    size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    matrix.fileOffset = offset;
    matrix.int8 = base ? reinterpret_cast<const int8_t*>(base + offset) : nullptr;
    offset += bytes;
    return matrix;
  };
  auto takeBlockMatrix = [&](int rows, int cols) -> WeightMatrix {
    if (!q4) return takeInt8Matrix(rows, cols);
    WeightMatrix matrix;
    matrix.rows = rows;
    matrix.cols = cols;
    matrix.isQ4 = true;
    size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols >> 5) * kQ4BlockBytes;
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    matrix.fileOffset = offset;
    matrix.q4 = base ? (base + offset) : nullptr;
    offset += bytes;
    return matrix;
  };

  size_t e = static_cast<size_t>(embd);
  tokenEmbedding_ = takeInt8Matrix(vocab, embd);
  positionEmbedding_ = takeFloatVec(static_cast<size_t>(context) * e);
  blocks_.clear();
  blocks_.reserve(static_cast<size_t>(layers));
  for (int l = 0; l < layers && ok; l++) {
    Layer layer;
    layer.ln1w = takeFloatVec(e);
    layer.ln1b = takeFloatVec(e);
    layer.attnW = takeBlockMatrix(embd, 3 * embd);
    layer.attnB = takeFloatVec(3 * e);
    layer.projW = takeBlockMatrix(embd, embd);
    layer.projB = takeFloatVec(e);
    layer.ln2w = takeFloatVec(e);
    layer.ln2b = takeFloatVec(e);
    layer.fcW = takeBlockMatrix(embd, 4 * embd);
    layer.fcB = takeFloatVec(4 * e);
    layer.fcProjW = takeBlockMatrix(4 * embd, embd);
    layer.fcProjB = takeFloatVec(e);
    blocks_.push_back(std::move(layer));
  }
  lnfW_ = takeFloatVec(e);
  lnfB_ = takeFloatVec(e);
  float selfNormLogZ = 0.0f;
  if ((flags & kFlagSelfNormalized) != 0) {
    if (!ok || !readBytes(&selfNormLogZ, sizeof(float))) return false;
  }
  if (!ok) return false;

  indexTokens(codePoints);
  vocab_ = vocab;
  heads_ = heads;
  embd_ = embd;
  context_ = context;
  layers_ = layers;
  formatVersion_ = q4 ? 5 : 2;
  flags_ = flags;
  selfNormLogZ_ = selfNormLogZ;
  return true;
}

bool SentenceModel::matchesShanjieLm(const Sha256::Digest& ngSha, const std::optional<Sha256::Digest>& knSha) const {
  if (!isShanjie_) return false;
  if (shanjieNgSha_ != ngSha) return false;
  if (shanjieKnSha_.has_value() != knSha.has_value()) return false;
  if (shanjieKnSha_.has_value() && *shanjieKnSha_ != *knSha) return false;
  return true;
}

bool SentenceModel::loadSjtl(const uint8_t* base, size_t size) {
  constexpr size_t kMaxSjtlFile = 64u * 1024u * 1024u;
  constexpr double kMaxDelta = 1000.0;
  if (size < 100 || size > kMaxSjtlFile) return false;

  auto u32At = [&](size_t at) -> uint32_t {
    uint32_t v = 0;
    std::memcpy(&v, base + at, sizeof v);
    return v;
  };
  auto f64At = [&](size_t at) -> double {
    double v = 0.0;
    std::memcpy(&v, base + at, sizeof v);
    return v;
  };

  if (std::memcmp(base, "SJTL000", 7) != 0 || base[7] < '1' || base[7] > '7') return false;
  const uint32_t magicVer = static_cast<uint32_t>(base[7] - '0');
  const uint32_t version = u32At(8);
  if (version != magicVer) return false;

  size_t headerLen = 100;
  if (version == 2) headerLen = 116;
  else if (version == 3) headerLen = 212;
  else if (version == 4) headerLen = 244;
  else if (version == 5) headerLen = 248;
  else if (version >= 6) headerLen = 256;
  if (size < headerLen) return false;

  const uint32_t wtype = u32At(12);
  const uint32_t layersU = u32At(16);
  const uint32_t headsU = u32At(20);
  const uint32_t embdU = u32At(24);
  const uint32_t contextU = u32At(28);
  const uint32_t vocabU = u32At(32);
  if (wtype > 1 || layersU == 0 || layersU > 64 || headsU == 0 || embdU == 0 || embdU > 2048 ||
      (embdU % headsU) != 0 || contextU < 2 || contextU > 1024 || vocabU < 3 || vocabU > 65536) {
    return false;
  }

  const double chatDelta = version >= 2 ? f64At(100) : 0.0;
  const double formalDelta = version >= 2 ? f64At(108) : 0.0;
  const double chatAlpha = f64At(36), chatTau = f64At(44);
  const double formalAlpha = f64At(52), formalTau = f64At(60);
  auto validParams = [&](double alpha, double tau, double delta) {
    return std::isfinite(alpha) && !std::isnan(tau) && delta >= 0.0 && delta <= kMaxDelta;
  };
  if (!validParams(chatAlpha, chatTau, chatDelta) || !validParams(formalAlpha, formalTau, formalDelta)) return false;
  if (version >= 3) {
    for (size_t off : {size_t{116}, size_t{140}, size_t{164}, size_t{188}}) {
      if (!validParams(f64At(off), f64At(off + 8), f64At(off + 16))) return false;
    }
  }

  int leftLen = 0;
  if (version >= 5) {
    const uint32_t l = u32At(244);
    if (l == 0 || l > contextU - 2) return false;
    leftLen = static_cast<int>(l);
  }

  bool hasSep = false, hasEos = false;
  int boundaryK = 0;
  if (version == 6) {
    const uint32_t flags = u32At(248);
    const uint32_t k = u32At(252);
    if (flags == 0) {
      if (k != 0) return false;
    } else if (flags == 1) {
      if (k == 0 || k > contextU - 2) return false;
      hasSep = true;
      boundaryK = static_cast<int>(k);
    } else {
      return false;
    }
  } else if (version == 7) {
    const uint32_t flags = u32At(248);
    const uint32_t k = u32At(252);
    if (flags != 3u || k == 0 || k > contextU - 2) return false;
    hasSep = true;
    hasEos = true;
    boundaryK = static_cast<int>(k);
  }

  const uint32_t specials = 3u + (hasSep ? 1u : 0u) + (hasEos ? 1u : 0u);
  if (vocabU < specials) return false;
  const uint32_t nChars = vocabU - specials;
  const bool int8 = (wtype == 1);

  // Exact file length check in 64-bit arithmetic (matches tinylm.rs sjtl_len).
  auto matBytes = [&](uint64_t r, uint64_t c) -> uint64_t {
    return int8 ? (r * c + r * 4ULL) : (r * c * 4ULL);
  };
  const uint64_t d64 = embdU;
  const uint64_t layerBytes =
      4ULL * d64 * 4ULL + matBytes(d64, 3ULL * d64) + 3ULL * d64 * 4ULL + matBytes(d64, d64) + d64 * 4ULL +
      matBytes(d64, 4ULL * d64) + 4ULL * d64 * 4ULL + matBytes(4ULL * d64, d64) + d64 * 4ULL;
  const uint64_t expectedSize = static_cast<uint64_t>(headerLen) + static_cast<uint64_t>(nChars) * 4ULL +
                                matBytes(vocabU, d64) + matBytes(contextU, d64) + 2ULL * d64 * 4ULL +
                                static_cast<uint64_t>(layersU) * layerBytes;
  if (expectedSize != static_cast<uint64_t>(size)) return false;

  std::vector<uint32_t> codePoints(vocabU, 0);
  for (uint32_t i = 0; i < nChars; ++i) {
    uint32_t cp = u32At(headerLen + static_cast<size_t>(i) * 4);
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
    codePoints[3 + i] = cp;
  }

  size_t offset = headerLen + static_cast<size_t>(nChars) * 4;
  bool ok = true;
  auto takeFloatVec = [&](size_t count) -> std::vector<float> {
    size_t bytes = count * sizeof(float);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    std::vector<float> values(count);
    std::memcpy(values.data(), base + offset, bytes);
    offset += bytes;
    for (float v : values) {
      if (!std::isfinite(v)) {
        ok = false;
        return {};
      }
    }
    return values;
  };
  auto takeScales = [&](size_t rows) -> std::vector<float> {
    std::vector<float> scales = takeFloatVec(rows);
    for (float s : scales) {
      if (!std::isfinite(128.0f * s)) {
        ok = false;
        return {};
      }
    }
    return scales;
  };
  auto takeSjtlMatrix = [&](int rows, int cols) -> WeightMatrix {
    WeightMatrix m;
    m.rows = rows;
    m.cols = cols;
    if (int8) {
      size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols);
      if (!ok || bytes > size - offset) {
        ok = false;
        return {};
      }
      m.fileOffset = offset;
      m.int8 = reinterpret_cast<const int8_t*>(base + offset);
      offset += bytes;
      m.scales = takeScales(static_cast<size_t>(rows));
    } else {
      size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols) * sizeof(float);
      if (!ok || bytes > size - offset) {
        ok = false;
        return {};
      }
      m.fileOffset = offset;
      m.fp32 = reinterpret_cast<const float*>(base + offset);
      for (size_t i = 0; i < static_cast<size_t>(rows) * static_cast<size_t>(cols); ++i) {
        if (!std::isfinite(m.fp32[i])) {
          ok = false;
          return {};
        }
      }
      offset += bytes;
    }
    return m;
  };
  auto takeDenseMatrix = [&](int rows, int cols) -> std::vector<float> {
    if (!int8) return takeFloatVec(static_cast<size_t>(rows) * static_cast<size_t>(cols));
    size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    const int8_t* raw = reinterpret_cast<const int8_t*>(base + offset);
    offset += bytes;
    std::vector<float> scales = takeScales(static_cast<size_t>(rows));
    if (!ok) return {};
    std::vector<float> out(bytes);
    for (int r = 0; r < rows; ++r) {
      DequantizeInt8Row(raw + static_cast<size_t>(r) * cols, scales[static_cast<size_t>(r)],
                        out.data() + static_cast<size_t>(r) * cols, cols);
    }
    return out;
  };

  const int vocab = static_cast<int>(vocabU);
  const int layers = static_cast<int>(layersU);
  const int heads = static_cast<int>(headsU);
  const int embd = static_cast<int>(embdU);
  const int context = static_cast<int>(contextU);
  const size_t e = static_cast<size_t>(embd);

  // SJTL tensor order: emb, pos, lnf_w, lnf_b, then per-layer tensors.
  tokenEmbedding_ = takeSjtlMatrix(vocab, embd);
  positionEmbedding_ = takeDenseMatrix(context, embd);
  lnfW_ = takeFloatVec(e);
  lnfB_ = takeFloatVec(e);
  blocks_.clear();
  blocks_.reserve(static_cast<size_t>(layers));
  for (int l = 0; l < layers && ok; ++l) {
    Layer layer;
    layer.ln1w = takeFloatVec(e);
    layer.ln1b = takeFloatVec(e);
    layer.attnW = takeSjtlMatrix(embd, 3 * embd);
    layer.attnB = takeFloatVec(3 * e);
    layer.projW = takeSjtlMatrix(embd, embd);
    layer.projB = takeFloatVec(e);
    layer.ln2w = takeFloatVec(e);
    layer.ln2b = takeFloatVec(e);
    layer.fcW = takeSjtlMatrix(embd, 4 * embd);
    layer.fcB = takeFloatVec(4 * e);
    layer.fcProjW = takeSjtlMatrix(4 * embd, embd);
    layer.fcProjB = takeFloatVec(e);
    blocks_.push_back(std::move(layer));
  }
  if (!ok || offset != size) return false;

  indexTokens(codePoints);
  vocab_ = vocab;
  heads_ = heads;
  embd_ = embd;
  context_ = context;
  layers_ = layers;
  formatVersion_ = 100u + version;  // distinct from PKSM/PKBM versions
  flags_ = 0;
  selfNormLogZ_ = 0.0f;
  isShanjie_ = true;
  sepToken_ = hasSep ? (hasEos ? vocabU - 2u : vocabU - 1u) : kUnknownToken;
  endToken_ = hasEos ? (vocabU - 1u) : UINT32_MAX;
  shanjieLeftLen_ = leftLen;
  shanjieBoundaryK_ = boundaryK;
  shanjieAlpha_ = chatAlpha;
  shanjieTau_ = chatTau;
  shanjieDelta_ = chatDelta;
  std::memcpy(shanjieNgSha_.data(), base + 68, 32);
  shanjieKnSha_.reset();
  if (version >= 4) {
    Sha256::Digest kn{};
    std::memcpy(kn.data(), base + 212, 32);
    if (std::any_of(kn.begin(), kn.end(), [](uint8_t b) { return b != 0; })) shanjieKnSha_ = kn;
  }
  return true;
}

bool SentenceModel::load(const std::string& path) {
  layers_ = 0;
  formatVersion_ = 0;
  flags_ = 0;
  selfNormLogZ_ = 0.0f;
  sepToken_ = kEndToken;
  endToken_ = kEndToken;
  isShanjie_ = false;
  shanjieLeftLen_ = 0;
  shanjieBoundaryK_ = 0;
  shanjieAlpha_ = 1.4;
  shanjieTau_ = 3.0;
  shanjieDelta_ = 0.0;
  shanjieNgSha_ = {};
  shanjieKnSha_.reset();
  bidir_.reset();
  std::vector<uint16_t>().swap(hanIds_);
  ids_.clear();
  // The weights stay on disk (zero-mmap readStream_ for Q4 models, or mapped file fallback).
  file_.close();
  pages_.close();
  readStream_ = false;
  fileLength_ = 0;

  bool loaded = false;
  if (ReadStreamActive()) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(
        std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size())), ec);
    if (!ec && sz >= sizeof(kMagicV1)) {
      pages_.open(path.c_str(), nullptr);
      char magic[8]{};
      if (pages_.readRange(magic, sizeof(magic), 0)) {
        const bool isQ4Causal = std::memcmp(magic, kMagicV3, sizeof(kMagicV3)) == 0;
        const bool isQ4P2h = std::memcmp(magic, kMagicPkbmV3, sizeof(kMagicPkbmV3)) == 0;
        const bool isQ4Reward = std::memcmp(magic, kMagicPkrr, sizeof(kMagicPkrr)) == 0;
        if (isQ4Causal || isQ4P2h || isQ4Reward) {
          readStream_ = true;
          fileLength_ = static_cast<size_t>(sz);
          if (isQ4Causal) loaded = loadQuantized(nullptr, fileLength_, /*q4=*/true);
          else if (isQ4P2h) loaded = loadPkbm(nullptr, fileLength_, /*q4=*/true, /*hasPhonetic=*/true, /*isReward=*/false);
          else loaded = loadPkbm(nullptr, fileLength_, /*q4=*/true, /*hasPhonetic=*/false, /*isReward=*/true);
        }
      }
      if (!readStream_) pages_.close();
    }
  }
  if (!readStream_) {
    if (!file_.open(path.c_str()) || file_.length() < sizeof(kMagicV1)) {
      file_.close();
      return false;
    }
    fileLength_ = file_.length();
    pages_.open(path.c_str(), file_.data());
    const uint8_t* base = reinterpret_cast<const uint8_t*>(file_.data());
    if (std::memcmp(base, kMagicV1, sizeof(kMagicV1)) == 0) {
      loaded = loadFp16(base, fileLength_);
    } else if (std::memcmp(base, kMagicV2, sizeof(kMagicV2)) == 0) {
      loaded = loadQuantized(base, fileLength_, /*q4=*/false);
    } else if (std::memcmp(base, kMagicV3, sizeof(kMagicV3)) == 0) {
      loaded = loadQuantized(base, fileLength_, /*q4=*/true);
    } else if (std::memcmp(base, kMagicPkbm, sizeof(kMagicPkbm)) == 0) {
      loaded = loadPkbm(base, fileLength_, /*q4=*/false, /*hasPhonetic=*/false);
    } else if (std::memcmp(base, kMagicPkbmV2, sizeof(kMagicPkbmV2)) == 0) {
      loaded = loadPkbm(base, fileLength_, /*q4=*/true, /*hasPhonetic=*/false);
    } else if (std::memcmp(base, kMagicPkbmV3, sizeof(kMagicPkbmV3)) == 0) {
      loaded = loadPkbm(base, fileLength_, /*q4=*/true, /*hasPhonetic=*/true, /*isReward=*/false);
    } else if (std::memcmp(base, kMagicPkrr, sizeof(kMagicPkrr)) == 0) {
      loaded = loadPkbm(base, fileLength_, /*q4=*/true, /*hasPhonetic=*/false, /*isReward=*/true);
    } else if (fileLength_ >= 8 && std::memcmp(base, "SJTL000", 7) == 0 && base[7] >= '1' && base[7] <= '7') {
      loaded = loadSjtl(base, fileLength_);
    }
  }
  if (loaded && isCausal()) loaded = computeRoot();
  if (!loaded) {
    layers_ = 0;
    readStream_ = false;
    fileLength_ = 0;
    blocks_.clear();
    bidir_.reset();
    ids_.clear();
    file_.close();
    pages_.close();
    return false;
  }
  releasePages();  // header, biases and scales are in memory; drop clean file pages from startup RSS
  return true;
}

void SentenceModel::indexTokens(const std::vector<uint32_t>& codePoints) {
  ids_.reserve(codePoints.size());
  for (size_t i = 0; i < codePoints.size(); ++i) {
    if (codePoints[i]) ids_.emplace_back(codePoints[i], static_cast<uint32_t>(i));
  }
  std::sort(ids_.begin(), ids_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  // Only build the direct table when it saves space over sorted pairs.
  constexpr size_t count = 0xA000 - 0x4E00;
  const auto first = std::lower_bound(ids_.begin(), ids_.end(), std::pair<uint32_t, uint32_t>{0x4E00, 0});
  const auto last = std::lower_bound(first, ids_.end(), std::pair<uint32_t, uint32_t>{0xA000, 0});
  if (codePoints.size() <= UINT16_MAX &&
      static_cast<size_t>(last - first) * sizeof(ids_[0]) >= count * sizeof(uint16_t)) {
    hanIds_.assign(count, UINT16_MAX);
    for (auto it = first; it != last; ++it) {
      auto& id = hanIds_[it->first - 0x4E00];
      if (id == UINT16_MAX) id = static_cast<uint16_t>(it->second);
    }
    ids_.erase(first, last);
  }
  ids_.shrink_to_fit();
}

std::optional<uint32_t> SentenceModel::tokenId(uint32_t c) const {
  const uint32_t index = c - 0x4E00;
  if (index < hanIds_.size()) {
    if (hanIds_[index] == UINT16_MAX) return std::nullopt;
    return hanIds_[index];
  }
  auto it = std::lower_bound(ids_.begin(), ids_.end(), c,
                             [](const auto& entry, uint32_t key) { return entry.first < key; });
  if (it == ids_.end() || it->first != c) return std::nullopt;
  return it->second;
}

std::optional<std::vector<uint32_t>> SentenceModel::encode(const std::vector<uint32_t>& codePoints) const {
  std::vector<uint32_t> tokens;
  tokens.reserve(codePoints.size());
  for (uint32_t c : codePoints) {
    auto id = tokenId(c);
    if (!id) return std::nullopt;
    tokens.push_back(*id);
  }
  return tokens;
}

namespace {

void MatMulColsRange(const float* x, int rows, int in, int out, const float* fp32, const uint16_t* fp16,
                     const int8_t* int8, const float* scales, const float* bias, float* y, int from, int to) {
  if (from >= to) return;
  if (fp32) {
    constexpr int kBlock = 64;
    for (int blockFrom = from; blockFrom < to; blockFrom += kBlock) {
      int blockTo = std::min(to, blockFrom + kBlock);
      int width = blockTo - blockFrom;
      for (int b = 0; b < rows; b++) {
        std::memcpy(y + static_cast<size_t>(b) * out + blockFrom, bias + blockFrom,
                    static_cast<size_t>(width) * sizeof(float));
      }
      for (int k = 0; k < in; k++) {
        const float* wrow = fp32 + static_cast<size_t>(k) * out + blockFrom;
        for (int b = 0; b < rows; b++) {
          AddScaled(y + static_cast<size_t>(b) * out + blockFrom, wrow, x[static_cast<size_t>(b) * in + k], width);
        }
      }
    }
    return;
  }
#if PK_X86_SIMD
  const CpuFeatures& cpu = X86Features();
  if (fp16 && cpu.avx2Fma && cpu.f16c) {
    MatMulBlockFp16Avx2(x, rows, in, out, fp16, bias, y, from, to, Halves());
    return;
  }
  if (!fp16 && cpu.avx2Fma) {
    if (cpu.avx512) from = MatMulBlockInt8Avx512(x, rows, in, out, int8, bias, y, from, to);
    if (from < to) MatMulBlockInt8Avx2(x, rows, in, out, int8, bias, y, from, to);
    return;
  }
#elif PK_ARM_NEON
  if (fp16) {
    MatMulBlockFp16Neon(x, rows, in, out, fp16, bias, y, from, to, Halves());
    return;
  }
  MatMulBlockInt8Neon(x, rows, in, out, int8, scales, bias, y, from, to);
  return;
#endif
  constexpr int kBlock = 64;
  float row[kBlock];
  for (int blockFrom = from; blockFrom < to; blockFrom += kBlock) {
    int blockTo = std::min(to, blockFrom + kBlock);
    int width = blockTo - blockFrom;
    for (int b = 0; b < rows; b++) {
      std::memcpy(y + static_cast<size_t>(b) * out + blockFrom, bias + blockFrom,
                  static_cast<size_t>(width) * sizeof(float));
    }
    for (int k = 0; k < in; k++) {
      if (fp16) {
        WidenFp16Row(fp16 + static_cast<size_t>(k) * out + blockFrom, row, width);
      } else {
        DequantizeInt8Row(int8 + static_cast<size_t>(k) * out + blockFrom, scales[k], row, width);
      }
      for (int b = 0; b < rows; b++) {
        AddScaled(y + static_cast<size_t>(b) * out + blockFrom, row, x[static_cast<size_t>(b) * in + k], width);
      }
    }
  }
}

void MatMulTransposedRange(const float* x, int rows, int in, int out, const float* fp32Slice, const uint16_t* fp16Slice,
                           const int8_t* int8Slice, const float* scalesSlice, float* y, int from, int to) {
  if (from >= to) return;
  if (fp32Slice) {
    for (int v = from; v < to; v++) {
      const float* wrow = fp32Slice + static_cast<size_t>(v) * in;
      for (int b = 0; b < rows; b++) {
        const float* xb = x + static_cast<size_t>(b) * in;
        y[static_cast<size_t>(b) * out + v] = DotProduct(xb, wrow, in);
      }
    }
    return;
  }
#if PK_X86_SIMD
  const CpuFeatures& cpu = X86Features();
  if (fp16Slice && cpu.avx2Fma && cpu.f16c) {
    MatMulTransposedBlockFp16Avx2(x, rows, in, out, fp16Slice, y, from, to, Halves());
    return;
  }
  if (!fp16Slice && cpu.avx2Fma) {
    MatMulTransposedBlockInt8Avx2(x, rows, in, out, int8Slice, scalesSlice, y, from, to);
    return;
  }
#elif PK_ARM_NEON
  if (fp16Slice) {
    MatMulTransposedBlockFp16Neon(x, rows, in, out, fp16Slice, y, from, to, Halves());
    return;
  }
  MatMulTransposedBlockInt8Neon(x, rows, in, out, int8Slice, scalesSlice, y, from, to);
  return;
#endif
  std::vector<float> row(static_cast<size_t>(in));
  for (int v = from; v < to; v++) {
    if (fp16Slice) {
      WidenFp16Row(fp16Slice + static_cast<size_t>(v) * in, row.data(), in);
    } else {
      DequantizeInt8Row(int8Slice + static_cast<size_t>(v) * in, scalesSlice[v], row.data(), in);
    }
    for (int b = 0; b < rows; b++) {
      const float* xb = x + static_cast<size_t>(b) * in;
      y[static_cast<size_t>(b) * out + v] = DotProduct(xb, row.data(), in);
    }
  }
}

}  // namespace

std::pair<size_t, size_t> SentenceModel::weightByteRange(const WeightMatrix& w) const {
  const size_t from = readStream_ ? static_cast<size_t>(w.fileOffset)
                                  : static_cast<size_t>((w.fp32 ? reinterpret_cast<const char*>(w.fp32)
                                                                : w.fp16 ? reinterpret_cast<const char*>(w.fp16)
                                                                         : w.q4 ? reinterpret_cast<const char*>(w.q4)
                                                                                : reinterpret_cast<const char*>(w.int8)) -
                                                        file_.data());
  const size_t bytes = w.fp32 ? static_cast<size_t>(w.rows) * w.cols * sizeof(float)
                              : w.fp16 ? static_cast<size_t>(w.rows) * w.cols * sizeof(uint16_t)
                                       : (w.q4 || w.isQ4) ? static_cast<size_t>(w.rows) * static_cast<size_t>(w.cols >> 5) * kQ4BlockBytes
                                                          : static_cast<size_t>(w.rows) * w.cols * sizeof(int8_t);
  return {from, from + bytes};
}

bool SentenceModel::dequantizeInt8RowAt(const WeightMatrix& w, uint32_t row, float* dst, std::vector<int8_t>& raw) const {
  const int cols = w.cols;
  if (w.int8) {
    DequantizeInt8Row(w.int8 + static_cast<size_t>(row) * cols, w.scales[row], dst, cols);
    return true;
  }
  raw.resize(static_cast<size_t>(cols));
  const int64_t off = static_cast<int64_t>(w.fileOffset) + static_cast<int64_t>(row) * cols;
  if (!pages_.readRange(raw.data(), static_cast<size_t>(cols), off)) return false;
  DequantizeInt8Row(raw.data(), w.scales[row], dst, cols);
  return true;
}

bool SentenceModel::readPosRow(const BidirectionalHead& head, int pos, float* dst) const {
  const size_t bytes = static_cast<size_t>(embd_) * sizeof(float);
  if (head.posEmbBytes) {
    std::copy_n(head.posEmbBytes + static_cast<size_t>(pos) * bytes, bytes, reinterpret_cast<uint8_t*>(dst));
    return true;
  }
  return pages_.readRange(dst, bytes, static_cast<int64_t>(head.posEmbOffset) + static_cast<int64_t>(pos) * bytes);
}

size_t SentenceModel::maxMatrixQ4Bytes() const {
  size_t mx = 0;
  auto acc = [&](const WeightMatrix& w) {
    if (!w.isQ4) return;
    const auto r = weightByteRange(w);
    if (r.second > r.first) mx = std::max(mx, r.second - r.first);
  };
  for (const Layer& l : blocks_) {
    acc(l.attnW);
    acc(l.projW);
    acc(l.fcW);
    acc(l.fcProjW);
  }
  if (bidir_) acc(bidir_->headW);
  return mx;
}

bool SentenceModel::loadQ4Matrix(const WeightMatrix& src, ScratchBuffer<uint8_t>& buf, WeightMatrix& view) const {
  const auto r = weightByteRange(src);
  const size_t span = r.second - r.first;
  if (buf.size() < span) buf.resize(span);
  if (!pages_.readRange(buf.data(), span, static_cast<int64_t>(r.first))) return false;
  view.rows = src.rows;
  view.cols = src.cols;
  view.isQ4 = true;
  view.fp16 = nullptr;
  view.int8 = nullptr;
  view.q4 = buf.data();
  return true;
}

// The AVX INT8 kernels MatMulColsRange picks take each input already multiplied by its weight row's scale. Doing it
// where the input is produced, before the existing barrier, does it once instead of once per output strip. The other
// kernels scale the weights instead.
void SentenceModel::scaleInput([[maybe_unused]] float* input, [[maybe_unused]] const WeightMatrix& w,
                               [[maybe_unused]] int begin, [[maybe_unused]] int end) {
#if PK_X86_SIMD
  if (w.int8 && X86Features().avx2Fma) {
    for (int i = begin; i < end; ++i) input[i] *= w.scales[i];
  }
#endif
}

void SentenceModel::matMulColsRange(const float* x, int rows, int in, int out, const WeightMatrix& weight,
                                    const std::vector<float>& bias, float* y, int from, int to) {
  if (weight.q4) {
    MatMulColsRangeQ4(x, rows, in, out, weight.q4, bias.data(), y, from, to);
  } else {
    const float* scales = weight.scales.empty() ? nullptr : weight.scales.data();
    MatMulColsRange(x, rows, in, out, weight.fp32, weight.fp16, weight.int8, scales, bias.data(), y, from, to);
  }
}

void SentenceModel::matMul(const float* x, int rows, const WeightMatrix& weight, const std::vector<float>& bias,
                           float* y, ScratchBuffer<float>* scratch) const {
  const int in = weight.rows;
  const int out = weight.cols;
#if PK_USE_APPLE_ACCELERATE
  if (scratch) {
    if (__builtin_available(macOS 13.3, iOS 16.4, *)) {
      float* w = scratch->data();
      const int chunk = std::max(1, static_cast<int>(scratch->size()) / out);
      for (int from = 0; from < in; from += chunk) {
        int count = std::min(chunk, in - from);
        Widen(weight.fp32, weight.fp16, weight.int8, weight.q4, weight.scales, out, from, count, w);
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, rows, out, count, 1.0f, x + from, in, w, out,
                    from == 0 ? 0.0f : 1.0f, y, out);
      }
      for (int b = 0; b < rows; b++) {
        vDSP_vadd(y + static_cast<size_t>(b) * out, 1, bias.data(), 1, y + static_cast<size_t>(b) * out, 1,
                  static_cast<vDSP_Length>(out));
      }
      return;
    }
  }
#else
  (void)scratch;
#endif
  constexpr int kBlock = 64;
  int blocks = (out + kBlock - 1) / kBlock;
  Pool::Shared().run(blocks, [&](int block) {
    int from = block * kBlock, to = std::min(out, from + kBlock);
    matMulColsRange(x, rows, in, out, weight, bias, y, from, to);
  });
}

// y[rows][countRows] = x[rows][weight.cols] * weight[fromRow..fromRow+countRows)^T.
void SentenceModel::matMulTransposedSlice(const float* x, int rows, const WeightMatrix& weight, int fromRow,
                                          int countRows, float* y, ScratchBuffer<float>* scratch) const {
  const int out = countRows;
  const int in = weight.cols;
#if PK_USE_APPLE_ACCELERATE
  if (scratch) {
    if (__builtin_available(macOS 13.3, iOS 16.4, *)) {
      float* w = scratch->data();
      const int chunk = std::max(1, static_cast<int>(scratch->size()) / in);
      for (int off = 0; off < out; off += chunk) {
        int count = std::min(chunk, out - off);
        Widen(weight.fp32, weight.fp16, weight.int8, weight.q4, weight.scales, in, fromRow + off, count, w);
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, rows, count, in, 1.0f, x, in, w, in, 0.0f, y + off, out);
      }
      return;
    }
  }
#else
  (void)scratch;
#endif
  constexpr int kVocabBlock = 256;
  int blocks = (out + kVocabBlock - 1) / kVocabBlock;
  const float* fp32Slice = weight.fp32 ? weight.fp32 + static_cast<size_t>(fromRow) * in : nullptr;
  const uint16_t* fp16Slice = weight.fp16 ? weight.fp16 + static_cast<size_t>(fromRow) * in : nullptr;
  const int8_t* int8Slice = weight.int8 ? weight.int8 + static_cast<size_t>(fromRow) * in : nullptr;
  const float* scalesSlice = weight.scales.empty() ? nullptr : weight.scales.data() + fromRow;
  Pool::Shared().run(blocks, [&](int block) {
    int from = block * kVocabBlock, to = std::min(out, from + kVocabBlock);
    MatMulTransposedRange(x, rows, in, out, fp32Slice, fp16Slice, int8Slice, scalesSlice, y, from, to);
  });
}

size_t SentenceModel::cacheLimit(const Cache& cache) const {
  if (layers_ <= 12) {
    return cache.cancel && cache.cancel->checkpoint ? kPrefixBudget : kCacheSize + kCacheSlack;
  }
  // Deeper models (16L/24L): cap persistent prefix nodes so KV/output slabs (including batchRowLimit
  // transient slots) stay bounded within desktop footprint budgets.
  const size_t depthCap = static_cast<size_t>(std::max<int>(64, 1280 / std::max(1, layers_)));
  const size_t baseCap = std::min(kCacheSize, depthCap);
  return cache.cancel && cache.cancel->checkpoint ? std::min(kPrefixBudget, baseCap) : baseCap + 16;
}

size_t SentenceModel::batchRowLimit(const Cache& cache) const {
  return (layers_ <= 12 && cache.cancel && cache.cancel->checkpoint) ? kPrefixRows : kRunRows;
}

void SentenceModel::assignSlots(Node* const* nodes, int rows, Cache& cache) const {
  for (int r = 0; r < rows; r++) {
    Node& node = *nodes[r];
    if (node.slot != UINT32_MAX) continue;
    if (!cache.freeSlots.empty()) {
      node.slot = cache.freeSlots.back();
      cache.freeSlots.pop_back();
    } else {
      node.slot = cache.slotCount++;
    }
  }
  const size_t kvStride = static_cast<size_t>(layers_) * embd_;
  const size_t ksStride = static_cast<size_t>(layers_) * heads_;
  if (static_cast<size_t>(cache.slotCount) * kvStride > cache.keySlab.size()) {
    // Grow on demand in 64-slot steps instead of pre-reserving the worst-case upper bound upfront.
    const size_t slots = cache.slotCount;
    if (slots * kvStride > cache.keySlab.capacity()) {
      const size_t nextCap = ((slots + 63) / 64) * 64;
      cache.keySlab.reserve(nextCap * kvStride);
      cache.keyScaleSlab.reserve(nextCap * ksStride);
      cache.valueSlab.reserve(nextCap * kvStride);
      cache.valueScaleSlab.reserve(nextCap * ksStride);
      cache.outputSlab.reserve(nextCap * embd_);
    }
    cache.keySlab.resize(slots * kvStride);
    cache.keyScaleSlab.resize(slots * ksStride);
    cache.valueSlab.resize(slots * kvStride);
    cache.valueScaleSlab.resize(slots * ksStride);
    cache.outputSlab.resize(slots * embd_);
  }
}

SentenceModel::Node& SentenceModel::root(Cache& cache) const {
  auto [at, added] = cache.nodes.try_emplace(std::u32string(1, kStart));
  Node& node = at->second;
  if (added) {
    Node* seeded = &node;
    assignSlots(&seeded, 1, cache);
    const size_t kvStride = rootKeys_.size();
    const size_t ksStride = rootKeyScales_.size();
    std::copy_n(rootKeys_.data(), kvStride, cache.keySlab.data() + node.slot * kvStride);
    std::copy_n(rootKeyScales_.data(), ksStride, cache.keyScaleSlab.data() + node.slot * ksStride);
    std::copy_n(rootValues_.data(), kvStride, cache.valueSlab.data() + node.slot * kvStride);
    std::copy_n(rootValueScales_.data(), ksStride, cache.valueScaleSlab.data() + node.slot * ksStride);
    std::copy_n(rootOutput_.data(), rootOutput_.size(),
                cache.outputSlab.data() + static_cast<size_t>(node.slot) * embd_);
    node.logSum = rootLogSum_;
    node.used = cache.call;
  }
  return node;
}

bool SentenceModel::computeRoot() {
  // With a second row, as a composition's first read had: Accelerate sums a single row differently.
  Cache cache;
  Node& node = cache.nodes[std::u32string(1, kStart)];
  Node& after = cache.nodes[std::u32string{kStart, kEnd}];
  after.parent = &node;
  after.position = 1;
  Node* nodes[] = {&node, &after};
  const uint32_t tokens[] = {kStart, kEnd};
  if (!run(nodes, tokens, 2, cache)) return false;
  const size_t kvStride = static_cast<size_t>(layers_) * embd_;
  const size_t ksStride = static_cast<size_t>(layers_) * heads_;
  rootKeys_.assign(cache.keySlab.data() + node.slot * kvStride, cache.keySlab.data() + (node.slot + 1) * kvStride);
  rootKeyScales_.assign(cache.keyScaleSlab.data() + node.slot * ksStride,
                        cache.keyScaleSlab.data() + (node.slot + 1) * ksStride);
  rootValues_.assign(cache.valueSlab.data() + node.slot * kvStride, cache.valueSlab.data() + (node.slot + 1) * kvStride);
  rootValueScales_.assign(cache.valueScaleSlab.data() + node.slot * ksStride,
                          cache.valueScaleSlab.data() + (node.slot + 1) * ksStride);
  rootOutput_.assign(cache.outputSlab.data() + static_cast<size_t>(node.slot) * embd_,
                     cache.outputSlab.data() + static_cast<size_t>(node.slot + 1) * embd_);
  rootLogSum_ = node.logSum;
  return true;
}

// Runs each node's position; a parent is in the cache already or earlier in the batch, whose keys
// and values for a layer are all in place before any node attends in that layer.
bool SentenceModel::run(Node* const* nodes, const uint32_t* tokens, int rows, Cache& cache,
                        const uint8_t* needSoftmax) const {
  Cache::Scratch& buf = cache.scratch;
  const int e = embd_, headSize = e / heads_;
  const size_t kvStride = static_cast<size_t>(layers_) * e;
  const float invSqrtHead = 1.0f / std::sqrt(static_cast<float>(headSize));
  const size_t xSize = static_cast<size_t>(rows) * e;
  if (buf.x.empty() && cache.cancel && cache.cancel->checkpoint) {
    buf.x.reserve(kPrefixRows * e);
    buf.a.reserve(kPrefixRows * e);
    buf.out.reserve(kPrefixRows * e);
    buf.hidden.reserve(kPrefixRows * 4 * e);
  }
  buf.x.resize(xSize);
  buf.a.resize(xSize);
  buf.out.resize(xSize);
  buf.hidden.resize(static_cast<size_t>(rows) * 4 * e);
  buf.tokRow.resize(static_cast<size_t>(e));
  buf.weights.resize(static_cast<size_t>(context_));
  ScratchBuffer<float>& x = buf.x;
  ScratchBuffer<float>& a = buf.a;
  // QKV is dead before the feed-forward expansion. Attention consumes
  // QKV only, so it can overwrite the normalized input after projection.
  ScratchBuffer<float>& qkv = buf.hidden;
  ScratchBuffer<float>& attended = buf.a;
  ScratchBuffer<float>& out = buf.out;
  ScratchBuffer<float>& hidden = buf.hidden;
  std::vector<float>& tokRow = buf.tokRow;
  assignSlots(nodes, rows, cache);
  for (int r = 0; r < rows; r++) {
    const Node& node = *nodes[r];
    const float* tokPtr = nullptr;
    if (tokenEmbedding_.fp32) {
      tokPtr = tokenEmbedding_.fp32 + static_cast<size_t>(tokens[r]) * e;
    } else if (tokenEmbedding_.fp16) {
      WidenFp16Row(tokenEmbedding_.fp16 + static_cast<size_t>(tokens[r]) * e, tokRow.data(), e);
      tokPtr = tokRow.data();
    } else {
      if (!dequantizeInt8RowAt(tokenEmbedding_, tokens[r], tokRow.data(), buf.rawTok)) return false;
      tokPtr = tokRow.data();
    }
    const float* posPtr = positionEmbedding_.data() + static_cast<size_t>(node.position) * e;
    float* dst = x.data() + static_cast<size_t>(r) * e;
    for (int i = 0; i < e; i++) dst[i] = tokPtr[i] + posPtr[i];
  }
  int8_t* const keySlab = cache.keySlab.data();
  float* const keyScaleSlab = cache.keyScaleSlab.data();
  const size_t ksStride = static_cast<size_t>(layers_) * heads_;
  int8_t* const valueSlab = cache.valueSlab.data();
  float* const valueScaleSlab = cache.valueScaleSlab.data();
  float* const outputSlab = cache.outputSlab.data();
  const bool skipSoftmax = shouldSkipSoftmax();

#if defined(_WIN32)
  // Stream the layers' pages on Windows as the Linux/Apple path does: a layer's pages go back to
  // the system once it has run and the next layer's are prefetched, keeping only the active layer
  // resident instead of the whole weight file. VirtualUnlock only removes pages from the working
  // set without invalidating addresses, so concurrent worker threads stay safe.
  const bool streamLayers = LayerStreamActive();
#endif
#if (!PK_KEEP_COMPOSITION_PAGES && (defined(__linux__) || defined(__APPLE__))) || defined(_WIN32)
  // Both formats store the four matrices in order. Treat them and their small
  // intervening biases/scales as one page range per layer.
  auto layerPages = [&](const Layer& layer, auto use) {
    if (readStream_) return;
#if defined(_WIN32)
    static const size_t page = [] {
      SYSTEM_INFO info{};
      GetSystemInfo(&info);
      return static_cast<size_t>(info.dwPageSize);
    }();
#else
    static const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
#endif
    const size_t from = weightByteRange(layer.attnW).first & ~(page - 1);
    const size_t to = weightByteRange(layer.fcProjW).second;
    if (from < to && to <= file_.length()) use(from, to - from);
  };
  // The sparse embedding lookups can bring most of the vocabulary into RSS.
  // It isn't needed again until the last layer has left memory.
  if (!readStream_) {
#if defined(_WIN32)
    if (streamLayers)
#endif
    pages_.release(0, weightByteRange(tokenEmbedding_).second);
  }
#endif

#if PK_USE_APPLE_ACCELERATE
  std::vector<float>& weights = buf.weights;
  const size_t tileFloats =
      std::max(static_cast<size_t>(4) * e, std::min(static_cast<size_t>(4) * e * e, kAccelerateTileFloats));
  buf.widened.resize(tileFloats);
  ScratchBuffer<float>* scratch = &buf.widened;
  // Between the two feed-forward projections the widening tile is idle.
  // Small models can have a tile shorter than the batch, so use slices.
  auto& geluInner = buf.widened;
  ScratchBuffer<uint8_t> layerBuf(readStream_ ? maxMatrixQ4Bytes() : 0);
  WeightMatrix matView;
  for (int l = 0; l < layers_; l++) {
    const Layer& layer = blocks_[l];
    if (readStream_ && !loadQ4Matrix(layer.attnW, layerBuf, matView)) return false;
    LayerNorm(x.data(), rows, e, layer.ln1w, layer.ln1b, a.data());
    matMul(a.data(), rows, readStream_ ? matView : layer.attnW, layer.attnB, qkv.data(), scratch);
    for (int r = 0; r < rows; r++) {
      const size_t kvBase = static_cast<size_t>(nodes[r]->slot) * kvStride + static_cast<size_t>(l) * e;
      const size_t ksBase = static_cast<size_t>(nodes[r]->slot) * ksStride + static_cast<size_t>(l) * heads_;
      QuantizeRowInt8(&qkv[static_cast<size_t>(r) * 3 * e + e], heads_, headSize, keySlab + kvBase,
                      keyScaleSlab + ksBase);
      QuantizeRowInt8(&qkv[static_cast<size_t>(r) * 3 * e + 2 * e], heads_, headSize, valueSlab + kvBase,
                      valueScaleSlab + ksBase);
    }
    for (int r = 0; r < rows; r++) {
      const float* q = &qkv[static_cast<size_t>(r) * 3 * e];
      for (int h = 0; h < heads_; h++) {
        float most = -std::numeric_limits<float>::infinity();
        int count = 0;
        for (const Node* at = nodes[r]; at; at = at->parent, count++) {
          const int8_t* kh = keySlab + static_cast<size_t>(at->slot) * kvStride + static_cast<size_t>(l) * e +
                             static_cast<size_t>(h) * headSize;
          const float ksc = keyScaleSlab[static_cast<size_t>(at->slot) * ksStride + static_cast<size_t>(l) * heads_ + h];
          const float* qh = &q[static_cast<size_t>(h) * headSize];
          float dot = DotProductInt8Key(qh, kh, ksc, headSize);
          weights[count] = dot * invSqrtHead;
          most = std::max(most, weights[count]);
        }
        float sum = 0.0f;
        for (int k = 0; k < count; k++) sum += weights[k] = std::exp(weights[k] - most);
        float invSum = 1.0f / sum;
        float* o = &attended[static_cast<size_t>(r) * e + static_cast<size_t>(h) * headSize];
        std::fill(o, o + headSize, 0.0f);
        int k = 0;
        for (const Node* at = nodes[r]; at; at = at->parent, k++) {
          const float vsc =
              valueScaleSlab[static_cast<size_t>(at->slot) * ksStride + static_cast<size_t>(l) * heads_ + h];
          const float weight = weights[k] * invSum * vsc;
          const int8_t* vh = valueSlab + static_cast<size_t>(at->slot) * kvStride + static_cast<size_t>(l) * e +
                             static_cast<size_t>(h) * headSize;
          AddScaledInt8(o, vh, weight, headSize);
        }
      }
    }
    if (readStream_ && !loadQ4Matrix(layer.projW, layerBuf, matView)) return false;
    matMul(attended.data(), rows, readStream_ ? matView : layer.projW, layer.projB, out.data(), scratch);
    for (size_t i = 0; i < xSize; i++) x[i] += out[i];
    LayerNorm(x.data(), rows, e, layer.ln2w, layer.ln2b, a.data());
    if (readStream_ && !loadQ4Matrix(layer.fcW, layerBuf, matView)) return false;
    matMul(a.data(), rows, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), scratch);
    for (size_t offset = 0; offset < hidden.size(); offset += geluInner.size()) {
      const int hCount = static_cast<int>(std::min(geluInner.size(), hidden.size() - offset));
      float* values = hidden.data() + offset;
      for (int i = 0; i < hCount; i++) {
        float v = values[i];
        geluInner[i] = kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v);
      }
      vvtanhf(geluInner.data(), geluInner.data(), &hCount);
      for (int i = 0; i < hCount; i++) values[i] = 0.5f * values[i] * (1.0f + geluInner[i]);
    }
    if (readStream_ && !loadQ4Matrix(layer.fcProjW, layerBuf, matView)) return false;
    matMul(hidden.data(), rows, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), scratch);
    for (size_t i = 0; i < xSize; i++) x[i] += out[i];
#if !PK_KEEP_COMPOSITION_PAGES
    layerPages(layer, [&](size_t from, size_t length) { pages_.release(from, length); });
#endif
    if (cache.cancel && cache.cancel->isStale()) return false;
  }
  LayerNorm(x.data(), rows, e, lnfW_, lnfB_, a.data());
  if (skipSoftmax) {
    for (int r = 0; r < rows; r++) {
      nodes[r]->logSum = selfNormLogZ_;
      std::memcpy(outputSlab + static_cast<size_t>(nodes[r]->slot) * e, a.data() + static_cast<size_t>(r) * e,
                  static_cast<size_t>(e) * sizeof(float));
    }
    return true;
  }
  ScratchBuffer<uint8_t>().swap(layerBuf);
  std::array<int, kRunRows> smRows{};
  int smCount = 0;
  for (int r = 0; r < rows; r++) {
    if (!needSoftmax || needSoftmax[r]) smRows[smCount++] = r;
  }
  if (smCount > 0) {
    const float* smInput = a.data();
    if (smCount < rows) {
      for (int sr = 0; sr < smCount; sr++) {
        std::memcpy(out.data() + static_cast<size_t>(sr) * e, a.data() + static_cast<size_t>(smRows[sr]) * e,
                    static_cast<size_t>(e) * sizeof(float));
      }
      smInput = out.data();
    }
    const int logitChunk = std::min(vocab_, kLogitChunk);
    // The last feed-forward layer has finished. Reuse its storage for logits
    // when it fits, without changing the softmax reduction boundaries.
    const size_t logitsSize = static_cast<size_t>(smCount) * logitChunk;
    if (logitsSize > hidden.size()) buf.all.resize(logitsSize);
    float* all = logitsSize <= hidden.size() ? hidden.data() : buf.all.data();
    std::vector<double> rowMax(static_cast<size_t>(smCount), -std::numeric_limits<double>::infinity());
    std::vector<double> rowSum(static_cast<size_t>(smCount), 0.0);
    std::array<float, kLogitChunk> shifted;
    std::array<float, kLogitChunk> exps;
    ScratchBuffer<int8_t> embChunkBuf(readStream_ ? static_cast<size_t>(logitChunk) * e : 0);
    WeightMatrix embChunkMat;
    for (int from = 0; from < vocab_; from += logitChunk) {
      const int count = std::min(logitChunk, vocab_ - from);
      if (readStream_) {
        if (!pages_.readRange(embChunkBuf.data(), static_cast<size_t>(count) * e,
                              static_cast<int64_t>(tokenEmbedding_.fileOffset) + static_cast<int64_t>(from) * e)) {
          return false;
        }
        embChunkMat.rows = count;
        embChunkMat.cols = e;
        embChunkMat.int8 = embChunkBuf.data();
        embChunkMat.scales.assign(tokenEmbedding_.scales.begin() + from,
                                  tokenEmbedding_.scales.begin() + from + count);
        matMulTransposedSlice(smInput, smCount, embChunkMat, 0, count, all, scratch);
      } else {
        matMulTransposedSlice(smInput, smCount, tokenEmbedding_, from, count, all, scratch);
      }
      for (int sr = 0; sr < smCount; sr++) {
        const float* logits = &all[static_cast<size_t>(sr) * count];
        float most = 0.0f;
        vDSP_maxv(logits, 1, &most, static_cast<vDSP_Length>(count));
        float negMost = -most;
        vDSP_vsadd(logits, 1, &negMost, shifted.data(), 1, static_cast<vDSP_Length>(count));
        vvexpf(exps.data(), shifted.data(), &count);
        float sum = 0.0f;
        vDSP_sve(exps.data(), 1, &sum, static_cast<vDSP_Length>(count));
        MergeLogSumExp(rowMax[sr], rowSum[sr], static_cast<double>(most), static_cast<double>(sum));
      }
    }
    for (int sr = 0; sr < smCount; sr++) {
      nodes[smRows[sr]]->logSum = static_cast<float>(rowMax[sr] + std::log(rowSum[sr]));
    }
  }
  for (int r = 0; r < rows; r++) {
    std::memcpy(outputSlab + static_cast<size_t>(nodes[r]->slot) * e, a.data() + static_cast<size_t>(r) * e,
                static_cast<size_t>(e) * sizeof(float));
  }
  return true;
#else
  // Pre-collect each row's ancestor slot chain once so attention avoids repeated pointer chasing.
  std::array<int, kRunRows> chainOffsets{};
  std::array<int, kRunRows> chainLens{};
  int totalChain = 0;
  for (int r = 0; r < rows; r++) {
    chainOffsets[r] = totalChain;
    int len = 0;
    for (const Node* at = nodes[r]; at; at = at->parent) len++;
    chainLens[r] = len;
    totalChain += len;
  }
  std::vector<uint32_t> chainSlots(static_cast<size_t>(totalChain));
  for (int r = 0; r < rows; r++) {
    int atIdx = chainOffsets[r];
    for (const Node* at = nodes[r]; at; at = at->parent) chainSlots[atIdx++] = at->slot;
  }

  // Under four rows the extra barriers and the narrower projection strips cost what eight threads would gain.
  const int maxPool = std::min(Pool::Shared().maxThreads(), rows >= 4 && cache.cancel ? kWideThreads : kDefaultThreads);
  const int chunks = rows == 1 && skipSoftmax ? 1 : maxPool;  // per stage, one per thread
  std::array<std::array<double, kRunRows>, kWideThreads> chunkMax{};
  std::array<std::array<double, kRunRows>, kWideThreads> chunkSum{};

#if defined(__linux__) || defined(__APPLE__)
  auto populateLayerPages = [&](const Layer& layer) {
    layerPages(layer, [&](size_t from, size_t length) { pages_.populate(from, length); });
  };
  // Then the next layer's, so that only one layer's pages are in at a time.
  auto releaseLayerPages = [&](const Layer& layer, const Layer* next) {
    layerPages(layer, [&](size_t from, size_t length) { pages_.release(from, length); });
    if (next) populateLayerPages(*next);
  };
#elif defined(_WIN32)
  // PrefetchVirtualMemory brings the next layer's pages into standby/memory before the first touch.
  auto prefetch = [&](size_t from, size_t length) {
    WIN32_MEMORY_RANGE_ENTRY range{const_cast<char*>(file_.data()) + from, length};
    PrefetchVirtualMemory(GetCurrentProcess(), 1, &range, 0);
  };
  auto populateLayerPages = [&](const Layer& layer) {
    if (streamLayers) layerPages(layer, prefetch);
  };
  auto releaseLayerPages = [&](const Layer& layer, const Layer* next) {
    if (!streamLayers) return;
    layerPages(layer, [&](size_t from, size_t length) { pages_.release(from, length); });
    if (next) populateLayerPages(*next);
  };
#else
  auto populateLayerPages = [](const Layer&) {};
  auto releaseLayerPages = [](const Layer&, const Layer*) {};
#endif

  // One wakeup for the whole forward pass and the fused vocab logSumExp; each stage splits its work into `chunks`.
  constexpr int kStagesPerLayer = 9;
  constexpr int kRunVocabSlices = 4;
  BurstStages stages(2 + layers_ * kStagesPerLayer + 2 * kRunVocabSlices);
  const int sliceSizeOuter = (vocab_ + kRunVocabSlices - 1) / kRunVocabSlices;
  std::array<int, kRunRows> smRows{};
  int smCount = 0;
  for (int r = 0; r < rows; ++r) {
    if (!needSoftmax || needSoftmax[r]) smRows[smCount++] = r;
  }
  // Share one reusable per-matrix streaming buffer between transformer weights and vocab slices (~1.33 MiB vs 4.0 MiB).
  const size_t embSliceBytes = (!skipSoftmax && smCount > 0 && readStream_) ? static_cast<size_t>(sliceSizeOuter) * e : 0;
  ScratchBuffer<uint8_t> layerBuf(readStream_ ? std::max(maxMatrixQ4Bytes(), embSliceBytes) : 0);
  WeightMatrix matView;
  int8_t* const embSlicePtr = readStream_ ? reinterpret_cast<int8_t*>(layerBuf.data()) : nullptr;
  for (int t = 0; t < chunks; ++t) {
    chunkMax[t].fill(-std::numeric_limits<double>::infinity());
    chunkSum[t].fill(0.0);
  }
  // Read by one thread in a stage's work, and by all after its barrier: every thread leaves at the same layer.
  std::atomic<bool> stale{false};
  std::atomic<bool> ioFailed{false};
  Pool::Shared().runBurst(chunks, [&] {
    int stage = 0;
    std::vector<float> localWeights(static_cast<size_t>(context_));

    stages.run(stage++, chunks, [&](int c) {  // the first layer's LayerNorm
      if (c == 0) {
        if (readStream_) {
          if (!loadQ4Matrix(blocks_[0].attnW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
        } else {
          populateLayerPages(blocks_[0]);
        }
      }
      const auto [rFrom, rTo] = ThreadRange(rows, c, chunks, 1);
      for (int r = rFrom; r < rTo; r++) {
        LayerNormRow(x.data() + static_cast<size_t>(r) * e, e, blocks_[0].ln1w.data(), blocks_[0].ln1b.data(),
                     a.data() + static_cast<size_t>(r) * e);
        scaleInput(a.data() + static_cast<size_t>(r) * e, blocks_[0].attnW, 0, e);
      }
    });
    if (ioFailed.load(std::memory_order_acquire)) return;

    const int colAlign = (blocks_[0].attnW.q4 || blocks_[0].attnW.isQ4) ? 32 : 16;
    for (int l = 0; l < layers_; l++) {
      const Layer& layer = blocks_[l];
      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(3 * e, c, chunks, colAlign);
        matMulColsRange(a.data(), rows, e, 3 * e, readStream_ ? matView : layer.attnW, layer.attnB, qkv.data(), from, to);
      });

      stages.run(stage++, chunks, [&](int c) {
        const auto [rFrom, rTo] = ThreadRange(rows, c, chunks, 1);
        for (int r = rFrom; r < rTo; r++) {
          const size_t kvBase = static_cast<size_t>(nodes[r]->slot) * kvStride + static_cast<size_t>(l) * e;
          const size_t ksBase = static_cast<size_t>(nodes[r]->slot) * ksStride + static_cast<size_t>(l) * heads_;
          QuantizeRowInt8(&qkv[static_cast<size_t>(r) * 3 * e + e], heads_, headSize, keySlab + kvBase,
                             keyScaleSlab + ksBase);
          QuantizeRowInt8(&qkv[static_cast<size_t>(r) * 3 * e + 2 * e], heads_, headSize, valueSlab + kvBase,
                             valueScaleSlab + ksBase);
        }
      });

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && readStream_) {
          if (!loadQ4Matrix(layer.projW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
        }
        const auto [from, to] = ThreadRange(rows * heads_, c, chunks, 1);
        for (int item = from; item < to; item++) {
          const int r = item / heads_;
          const int h = item % heads_;
          const float* qh = &qkv[static_cast<size_t>(r) * 3 * e + static_cast<size_t>(h) * headSize];
          const int cOff = chainOffsets[r];
          const int count = chainLens[r];
          float most = -std::numeric_limits<float>::infinity();
          for (int k = 0; k < count; k++) {
            const uint32_t slot = chainSlots[cOff + k];
            const size_t kvBase = static_cast<size_t>(slot) * kvStride + static_cast<size_t>(l) * e +
                                  static_cast<size_t>(h) * headSize;
            const float ksc = keyScaleSlab[static_cast<size_t>(slot) * ksStride + static_cast<size_t>(l) * heads_ + h];
            float score = DotProductInt8Key(qh, keySlab + kvBase, ksc, headSize) * invSqrtHead;
            localWeights[k] = score;
            most = std::max(most, score);
          }
          float sum = 0.0f;
          for (int k = 0; k < count; k++) sum += localWeights[k] = std::exp(localWeights[k] - most);
          const float invSum = 1.0f / sum;
          float* o = &attended[static_cast<size_t>(r) * e + static_cast<size_t>(h) * headSize];
          std::fill(o, o + headSize, 0.0f);
          for (int k = 0; k < count; k++) {
            const uint32_t slot = chainSlots[cOff + k];
            const size_t kvBase = static_cast<size_t>(slot) * kvStride + static_cast<size_t>(l) * e +
                                  static_cast<size_t>(h) * headSize;
            const float vsc = valueScaleSlab[static_cast<size_t>(slot) * ksStride + static_cast<size_t>(l) * heads_ + h];
            AddScaledInt8(o, valueSlab + kvBase, localWeights[k] * invSum * vsc, headSize);
          }
          scaleInput(attended.data() + static_cast<size_t>(r) * e, layer.projW, h * headSize, (h + 1) * headSize);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
        matMulColsRange(attended.data(), rows, e, e, readStream_ ? matView : layer.projW, layer.projB, out.data(), from, to);
      });

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && readStream_) {
          if (!loadQ4Matrix(layer.fcW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
        }
        const auto [rFrom, rTo] = ThreadRange(rows, c, chunks, 1);
        for (int r = rFrom; r < rTo; r++) {
          float* xr = x.data() + static_cast<size_t>(r) * e;
          const float* orow = out.data() + static_cast<size_t>(r) * e;
          for (int i = 0; i < e; i++) xr[i] += orow[i];
          LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), a.data() + static_cast<size_t>(r) * e);
          scaleInput(a.data() + static_cast<size_t>(r) * e, layer.fcW, 0, e);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(4 * e, c, chunks, colAlign);
        matMulColsRange(a.data(), rows, e, 4 * e, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), from, to);
        // GELU on the columns just written, while they are in this thread's cache.
        if (from < to) {
          for (int r = 0; r < rows; r++) {
            float* row = hidden.data() + static_cast<size_t>(r) * 4 * e;
            GeluRange(row + from, to - from);
            scaleInput(row, layer.fcProjW, from, to);
          }
        }
      });

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && readStream_) {
          if (!loadQ4Matrix(layer.fcProjW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
        matMulColsRange(hidden.data(), rows, 4 * e, e, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), from, to);
      });

      const std::vector<float>& nextLnW = (l + 1 < layers_) ? blocks_[l + 1].ln1w : lnfW_;
      const std::vector<float>& nextLnB = (l + 1 < layers_) ? blocks_[l + 1].ln1b : lnfB_;
      stages.run(stage++, chunks, [&](int c) {
        const auto [rFrom, rTo] = ThreadRange(rows, c, chunks, 1);
        for (int r = rFrom; r < rTo; r++) {
          float* xr = x.data() + static_cast<size_t>(r) * e;
          const float* orow = out.data() + static_cast<size_t>(r) * e;
          for (int i = 0; i < e; i++) xr[i] += orow[i];
          LayerNormRow(xr, e, nextLnW.data(), nextLnB.data(), a.data() + static_cast<size_t>(r) * e);
          if (l + 1 < layers_) scaleInput(a.data() + static_cast<size_t>(r) * e, blocks_[l + 1].attnW, 0, e);
        }
        if (c == 0) {
          if (readStream_) {
            if (l + 1 < layers_) {
              if (!loadQ4Matrix(blocks_[l + 1].attnW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
            } else if (!skipSoftmax && smCount > 0) {
              const int s0End = std::min(vocab_, sliceSizeOuter);
              if (!pages_.readRange(embSlicePtr, static_cast<size_t>(s0End) * e,
                                    static_cast<int64_t>(tokenEmbedding_.fileOffset))) {
                ioFailed.store(true, std::memory_order_release);
              }
            }
          } else {
            releaseLayerPages(layer, l + 1 < layers_ ? &blocks_[l + 1] : nullptr);
          }
        }
        if (c == 0 && cache.cancel) stale.store(cache.cancel->isStale(), std::memory_order_release);
      });
      if (stale.load(std::memory_order_acquire) || ioFailed.load(std::memory_order_acquire)) return;
    }

    if (skipSoftmax || smCount == 0) return;
    const float* smInput = a.data();
    if (smCount < rows) {
      stages.run(stage++, 1, [&](int) {
        for (int sr = 0; sr < smCount; ++sr) {
          std::memcpy(out.data() + static_cast<size_t>(sr) * e,
                      a.data() + static_cast<size_t>(smRows[sr]) * e,
                      static_cast<size_t>(e) * sizeof(float));
        }
      });
      smInput = out.data();
    }
    // Stream tokenEmbedding in 4 slices (~2.5-4.5 MiB each) so peak RSS stays bounded.
    const int sliceSize = sliceSizeOuter;
    const size_t embBaseOff = weightByteRange(tokenEmbedding_).first;
    const size_t embRowBytes = tokenEmbedding_.fp32 ? static_cast<size_t>(e) * sizeof(float)
                                                    : tokenEmbedding_.fp16 ? static_cast<size_t>(e) * sizeof(uint16_t)
                                                                           : static_cast<size_t>(e);
    for (int sv = 0; sv < kRunVocabSlices; ++sv) {
      const int sBegin = sv * sliceSize;
      const int sEnd = std::min(vocab_, sBegin + sliceSize);
      if (sBegin >= sEnd) break;
      stages.run(stage++, chunks, [&](int c) {
        const auto [relFrom, relTo] = ThreadRange(sEnd - sBegin, c, chunks, 8);
        const int vFrom = sBegin + relFrom;
        const int vTo = sBegin + relTo;
        std::array<double, kRunRows> localSum{};
        std::array<double, kRunRows> localMax{};
        localMax.fill(-std::numeric_limits<double>::infinity());
        float tileLogits[kRunRows * kVocabTile];
        for (int off = vFrom; off < vTo; off += kVocabTile) {
          const int count = std::min(kVocabTile, vTo - off);
          const float* fp32Slice = tokenEmbedding_.fp32 ? tokenEmbedding_.fp32 + static_cast<size_t>(off) * e : nullptr;
          const uint16_t* fp16Slice = tokenEmbedding_.fp16 ? tokenEmbedding_.fp16 + static_cast<size_t>(off) * e : nullptr;
          const int8_t* int8Slice = readStream_ ? (embSlicePtr + static_cast<size_t>(off - sBegin) * e)
                                                : (tokenEmbedding_.int8 ? tokenEmbedding_.int8 + static_cast<size_t>(off) * e : nullptr);
          const float* scalesSlice = tokenEmbedding_.scales.empty() ? nullptr : tokenEmbedding_.scales.data() + off;
          MatMulTransposedRange(smInput, smCount, e, count, fp32Slice, fp16Slice, int8Slice, scalesSlice, tileLogits, 0, count);
          for (int sr = 0; sr < smCount; sr++) {
            const float* logits = tileLogits + static_cast<size_t>(sr) * count;
            float most = logits[0];
            for (int v = 1; v < count; v++) most = std::max(most, logits[v]);
            double sum = SumExpNeg(logits, most, count);
            MergeLogSumExp(localMax[sr], localSum[sr], static_cast<double>(most), sum);
          }
        }
        for (int sr = 0; sr < smCount; sr++) {
          const int r = smRows[sr];
          if (localSum[sr] > 0.0) MergeLogSumExp(chunkMax[c][r], chunkSum[c][r], localMax[sr], localSum[sr]);
        }
      });
      stages.run(stage++, chunks, [&](int c) {
        if (c == 0) {
          if (readStream_) {
            const int nBegin = (sv + 1) * sliceSize;
            const int nEnd = std::min(vocab_, nBegin + sliceSize);
            if (nBegin < nEnd) {
              if (!pages_.readRange(embSlicePtr, static_cast<size_t>(nEnd - nBegin) * e,
                                    static_cast<int64_t>(tokenEmbedding_.fileOffset) + static_cast<int64_t>(nBegin) * e)) {
                ioFailed.store(true, std::memory_order_relaxed);
              }
            }
          } else {
#if defined(_WIN32)
            if (streamLayers)
#endif
            {
              const size_t fromB = embBaseOff + static_cast<size_t>(sBegin) * embRowBytes;
              const size_t toB = embBaseOff + static_cast<size_t>(sEnd) * embRowBytes;
#if defined(_WIN32)
              static const size_t page = [] { SYSTEM_INFO info{}; GetSystemInfo(&info); return static_cast<size_t>(info.dwPageSize); }();
#else
              static const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
#endif
              const size_t aFrom = (fromB + page - 1) & ~(page - 1);
              const size_t aTo = std::min(toB, file_.length()) & ~(page - 1);
              if (aFrom < aTo) pages_.release(aFrom, aTo - aFrom);
            }
          }
        }
      });
      if (ioFailed.load(std::memory_order_relaxed)) return;
    }
  });
  if (stale.load(std::memory_order_relaxed) || ioFailed.load(std::memory_order_relaxed)) return false;

  for (int r = 0; r < rows; r++) {
    if (skipSoftmax) {
      nodes[r]->logSum = selfNormLogZ_;
    } else if (!needSoftmax || needSoftmax[r]) {
      double rowMax = -std::numeric_limits<double>::infinity();
      double rowSum = 0.0;
      for (int c = 0; c < chunks; c++) {
        if (chunkSum[c][r] > 0.0) MergeLogSumExp(rowMax, rowSum, chunkMax[c][r], chunkSum[c][r]);
      }
      nodes[r]->logSum = static_cast<float>(rowMax + std::log(rowSum));
    }
    std::memcpy(outputSlab + static_cast<size_t>(nodes[r]->slot) * e, a.data() + static_cast<size_t>(r) * e,
                static_cast<size_t>(e) * sizeof(float));
  }
  return true;
#endif
}

bool SentenceModel::shouldSkipSoftmax() const {
  static const bool forceExactSoftmax = std::getenv("PK_EXACT_SOFTMAX") != nullptr;
  return (flags_ & kFlagSelfNormalized) != 0 && !forceExactSoftmax;
}

bool SentenceModel::fillLogSum(Node& node, Cache& cache) const {
  if (node.slot == UINT32_MAX) return false;
  if (shouldSkipSoftmax()) {
    node.logSum = selfNormLogZ_;
    return true;
  }
  const int e = embd_;
  const float* nodeOut = cache.outputSlab.data() + static_cast<size_t>(node.slot) * e;
  constexpr int kChunk = 1024;
  std::vector<int8_t> chunkBuf(readStream_ && !tokenEmbedding_.fp16 ? static_cast<size_t>(std::min(vocab_, kChunk)) * e : 0);
  std::vector<float> logits(static_cast<size_t>(std::min(vocab_, kChunk)));
  double rowMax = -std::numeric_limits<double>::infinity();
  double rowSum = 0.0;
  for (int from = 0; from < vocab_; from += kChunk) {
    const int count = std::min(kChunk, vocab_ - from);
    const float* fp32Slice = tokenEmbedding_.fp32 ? tokenEmbedding_.fp32 + static_cast<size_t>(from) * e : nullptr;
    const uint16_t* fp16Slice = tokenEmbedding_.fp16 ? tokenEmbedding_.fp16 + static_cast<size_t>(from) * e : nullptr;
    const int8_t* int8Slice = nullptr;
    if (!fp32Slice && !fp16Slice) {
      if (readStream_) {
        if (!pages_.readRange(chunkBuf.data(), static_cast<size_t>(count) * e,
                              static_cast<int64_t>(tokenEmbedding_.fileOffset) + static_cast<int64_t>(from) * e)) {
          return false;
        }
        int8Slice = chunkBuf.data();
      } else {
        int8Slice = tokenEmbedding_.int8 ? tokenEmbedding_.int8 + static_cast<size_t>(from) * e : nullptr;
      }
    }
    const float* scalesSlice = tokenEmbedding_.scales.empty() ? nullptr : tokenEmbedding_.scales.data() + from;
    MatMulTransposedRange(nodeOut, 1, e, count, fp32Slice, fp16Slice, int8Slice, scalesSlice, logits.data(), 0, count);
    float most = logits[0];
    for (int v = 1; v < count; ++v) most = std::max(most, logits[v]);
    MergeLogSumExp(rowMax, rowSum, static_cast<double>(most), SumExpNeg(logits.data(), most, count));
  }
  node.logSum = static_cast<float>(rowMax + std::log(rowSum));
  return true;
}

std::vector<double> SentenceModel::log10Probabilities(const std::vector<std::vector<uint32_t>>& sentences,
                                                      Cache& cache, bool ephemeral, size_t prefixSkip) const {
  std::vector<double> result(sentences.size(), 0.0);
  if (!isCausal() || sentences.empty()) return result;

  cache.call++;
  root(cache);
  // In token order each sentence's new prefixes follow the last one's, so a parent is cached or earlier in the
  // batch, and the sentences that read a node come one after another: once they are read, it can go.
  std::vector<size_t> order(sentences.size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return sentences[a] < sentences[b]; });
  std::vector<Node*> batch;
  std::vector<uint32_t> tokens;
  std::vector<uint8_t> batchNeedSm;
  size_t scored = 0;
  std::vector<std::unordered_map<std::u32string, Node>::iterator> picked;
  // Before the batch takes its slots, drops what no sentence still to be scored (order[scored] on) reads until
  // cacheLimit(cache) nodes are left with the batch: first speculative ones, then what this call has not read,
  // then what it has; in each, the longest unread first, then the deepest.
  auto makeRoom = [&] {
    const size_t limit = cacheLimit(cache);
    if (cache.nodes.size() <= limit) return;
    const auto first = order.begin() + static_cast<ptrdiff_t>(scored);
    auto ahead = [&](const std::u32string& prefix) {  // if any sentence from first on starts with it, the first not before it does
      auto at = std::lower_bound(first, order.end(), prefix, [&](size_t s, const std::u32string& p) {
        return std::lexicographical_compare(sentences[s].begin(), sentences[s].end(), p.begin() + 1, p.end());
      });
      return at != order.end() && sentences[*at].size() + 1 >= prefix.size() &&
             std::equal(prefix.begin() + 1, prefix.end(), sentences[*at].begin());
    };
    // A node's descendants are picked with it and sort before it, so none outlives its parent.
    auto dropIf = [&](auto pred) {
      picked.clear();
      for (auto it = cache.nodes.begin(); it != cache.nodes.end(); ++it) {
        if (pred(*it)) picked.push_back(it);
      }
      std::sort(picked.begin(), picked.end(), [](const auto& a, const auto& b) {
        return a->second.used != b->second.used ? a->second.used < b->second.used : a->second.position > b->second.position;
      });
      for (auto it : picked) {
        if (cache.nodes.size() <= limit) break;
        if (it->second.slot != UINT32_MAX) cache.freeSlots.push_back(it->second.slot);
        cache.nodes.erase(it);
      }
    };
    dropIf([&](const auto& entry) { return entry.second.ephemeral && !ahead(entry.first); });
    if (cache.nodes.size() > limit) dropIf([&](const auto& entry) { return entry.second.used != cache.call && !ahead(entry.first); });
    if (cache.nodes.size() > limit) dropIf([&](const auto& entry) { return !ahead(entry.first); });
  };
  // A stale rerank or failed read leaves the cache as its last finished batch did.
  auto eraseBatch = [&] {
#if defined(__linux__)
    releasePages();
#endif
    for (auto it = cache.nodes.begin(); it != cache.nodes.end();) {
      if (std::find(batch.begin(), batch.end(), &it->second) == batch.end()) {
        ++it;
        continue;
      }
      if (it->second.slot != UINT32_MAX) cache.freeSlots.push_back(it->second.slot);
      it = cache.nodes.erase(it);
    }
    batch.clear();
    tokens.clear();
    batchNeedSm.clear();
  };
  auto dropBatch = [&] {
    eraseBatch();
    throw Cancelled{};
  };
  // Runs the batch and scores the sentences before order[until]. Returns false on I/O read failure.
  auto flush = [&](size_t until) -> bool {
    if (!batch.empty()) {
      if (cache.cancel && cache.cancel->isStale()) dropBatch();
      makeRoom();
      // On Linux each run populates and releases the model one layer at a time.
      ++inferenceStats().batches;
      inferenceStats().prefixes += batch.size();
      const uint8_t* needPtr = prefixSkip > 0 ? batchNeedSm.data() : nullptr;
      if (!run(batch.data(), tokens.data(), static_cast<int>(batch.size()), cache, needPtr)) {
        if (cache.cancel && cache.cancel->isStale()) dropBatch();
        eraseBatch();
        return false;
      }
      if (!ephemeral && cache.cancel && cache.cancel->checkpoint) {
        cache.cancel->checkpoint(cache.cancel->owner, cache.cancel->generation);
      }
    }
    cache.computed += batch.size();
    batch.clear();
    tokens.clear();
    batchNeedSm.clear();
    cache.scratch.tokRow.resize(static_cast<size_t>(embd_));
    std::vector<float>& tokRow = cache.scratch.tokRow;
    const float* const outputSlab = cache.outputSlab.data();
    for (; scored < until; scored++) {
      const size_t s = order[scored];
      std::u32string prefix(1, kStart);
      double total = 0.0;
      const bool scoreEnd = hasEndToken() && (!isShanjie_ || !sentences[s].empty());
      const size_t maxTokens = static_cast<size_t>(context_) - (scoreEnd && isShanjie_ ? 2 : 1);
      const size_t usable = std::min(sentences[s].size(), maxTokens);
      const size_t steps = scoreEnd ? (usable + 1) : usable;
      for (size_t i = 0; i < steps; i++) {
        uint32_t next = i < usable ? sentences[s][i] : endToken_;
        if (i >= prefixSkip) {
          Node& node = cache.nodes.at(prefix);
          if (std::isnan(node.logSum) && !fillLogSum(node, cache)) return false;
          const float* nodeOut = outputSlab + static_cast<size_t>(node.slot) * embd_;
          float dot = 0.0f;
          if (tokenEmbedding_.fp32) {
            dot = DotProduct(nodeOut, tokenEmbedding_.fp32 + static_cast<size_t>(next) * embd_, embd_);
          } else if (tokenEmbedding_.fp16) {
            WidenFp16Row(tokenEmbedding_.fp16 + static_cast<size_t>(next) * embd_, tokRow.data(), embd_);
            dot = DotProduct(nodeOut, tokRow.data(), embd_);
          } else {
            if (!dequantizeInt8RowAt(tokenEmbedding_, next, tokRow.data(), cache.scratch.rawTok)) {
              return false;
            }
            dot = DotProduct(nodeOut, tokRow.data(), embd_);
          }
          total += dot - node.logSum;
        }
        if (i < usable) prefix += static_cast<char32_t>(next);
      }
      result[s] = total / std::log(10.0);
    }
    return true;
  };
  const size_t maxBatch = batchRowLimit(cache);
  for (size_t k = 0; k < order.size(); k++) {
    const std::vector<uint32_t>& sentence = sentences[order[k]];
    std::u32string prefix(1, kStart);
    const Node* parent = nullptr;
    const bool scoreEnd = hasEndToken() && (!isShanjie_ || !sentence.empty());
    const size_t maxTokens = static_cast<size_t>(context_) - (scoreEnd && isShanjie_ ? 2 : 1);
    const size_t usable = std::min(sentence.size(), maxTokens);
    if (usable == 0 && !scoreEnd) continue;
    const size_t maxDepth = scoreEnd ? usable : (usable - 1);
    for (size_t depth = 0; depth <= maxDepth; depth++) {
      if (depth > 0) prefix += static_cast<char32_t>(sentence[depth - 1]);
      auto [at, added] = cache.nodes.try_emplace(prefix);
      Node& node = at->second;
      node.used = cache.call;
      if (added) {
        node.ephemeral = ephemeral;
        node.position = static_cast<int>(depth);
        node.parent = parent;
        batch.push_back(&node);
        tokens.push_back(prefix.back());
        batchNeedSm.push_back(depth >= prefixSkip ? uint8_t{1} : uint8_t{0});
        if (batch.size() == maxBatch) {
          if (!flush(k)) return {};
        }
      } else if (!ephemeral) {
        node.ephemeral = false;
      }
      parent = &node;
    }
  }
  if (!flush(order.size())) return {};
#if !PK_KEEP_COMPOSITION_PAGES
  // Release transient widened/logit scratch buffers immediately so they do not stay resident while composing.
  ScratchBuffer<float>().swap(cache.scratch.widened);
  ScratchBuffer<float>().swap(cache.scratch.all);
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
#if defined(_WIN32)
  if (LayerStreamActive())
#endif
  releasePages();  // the token rows, which the layers' pages have gone before (run)
#endif
#endif
  return result;
}

double SentenceModel::log10Next(const std::vector<uint32_t>& sentence, size_t length, uint32_t token, Cache& cache) const {
  if (!isCausal()) return std::nan("");
  root(cache);
  std::u32string prefix(1, kStart);
  for (size_t i = 0; i < length && i < sentence.size(); i++) prefix += static_cast<char32_t>(sentence[i]);
  auto found = cache.nodes.find(prefix);
  // A later read past kCacheSize may have dropped this sentence's nodes: read it again.
  if (found == cache.nodes.end() && length < static_cast<size_t>(context_)) {
    log10Probabilities({sentence}, cache, /*ephemeral=*/false, length);
    found = cache.nodes.find(prefix);
  }
  if (found == cache.nodes.end() || found->second.slot == UINT32_MAX || token >= static_cast<uint32_t>(vocab_)) return std::nan("");
  if (std::isnan(found->second.logSum) && !fillLogSum(found->second, cache)) return std::nan("");
  return cachedNext(found->second, token, cache);
}

double SentenceModel::cachedLog10Bound(const std::vector<uint32_t>& sentence, Cache& cache, size_t prefixSkip) const {
  if (!isCausal() || (flags_ & kFlagSelfNormalized)) return std::numeric_limits<double>::infinity();
  root(cache);
  const size_t maxTokens = static_cast<size_t>(context_ - (hasEndToken() && isShanjie_ ? 2 : 1));
  const size_t usable = std::min(sentence.size(), maxTokens);
  std::u32string prefix(1, kStart);
  const size_t start = std::min(prefixSkip, usable);
  for (size_t i = 0; i < start; ++i) prefix += static_cast<char32_t>(sentence[i]);
  double score = 0;
  for (size_t i = start; i < usable; ++i) {
    const auto found = cache.nodes.find(prefix);
    if (found == cache.nodes.end() || found->second.slot == UINT32_MAX || std::isnan(found->second.logSum)) break;
    if (sentence[i] >= static_cast<uint32_t>(vocab_)) return std::numeric_limits<double>::infinity();
    const double step = cachedNext(found->second, sentence[i], cache);
    if (std::isnan(step)) return std::numeric_limits<double>::infinity();
    score += step;
    prefix += static_cast<char32_t>(sentence[i]);
  }
  // Allow for rounding differences between the dot and batched projection.
  return score + 0.001 * (usable - start + 1);
}

double SentenceModel::cachedNext(const Node& node, uint32_t token, Cache& cache) const {
  const float* nodeOut = cache.outputSlab.data() + static_cast<size_t>(node.slot) * embd_;
  if (tokenEmbedding_.fp32) {
    return (DotProduct(nodeOut, tokenEmbedding_.fp32 + static_cast<size_t>(token) * embd_, embd_) - node.logSum) / std::log(10.0);
  }
  cache.scratch.tokRow.resize(static_cast<size_t>(embd_));
  float* row = cache.scratch.tokRow.data();
  if (tokenEmbedding_.fp16) {
    WidenFp16Row(tokenEmbedding_.fp16 + static_cast<size_t>(token) * embd_, row, embd_);
  } else {
    if (!dequantizeInt8RowAt(tokenEmbedding_, token, row, cache.scratch.rawTok)) return std::nan("");
  }
  return (DotProduct(nodeOut, row, embd_) - node.logSum) / std::log(10.0);
}

uint32_t SentenceModel::zhuyinId(std::string_view zy) const {
  if (!bidir_ || bidir_->zyToId.empty() || zy.empty()) return 0;
  // Normalize optional leading neutral tone '˙' (U+02D9, UTF-8 "\xCB\x99") to trailing '˙'.
  std::string key;
  if (zy.size() >= 2 && static_cast<unsigned char>(zy[0]) == 0xCB && static_cast<unsigned char>(zy[1]) == 0x99) {
    key.assign(zy.substr(2));
    key.append("\xCB\x99", 2);
  } else {
    key.assign(zy);
  }
  auto it = bidir_->zyToId.find(key);
  if (it != bidir_->zyToId.end()) return it->second;
  return 1;  // <UNK_ZY>
}

bool SentenceModel::loadPkbm(const uint8_t* base, size_t size, bool q4, bool hasPhonetic, bool isReward) {
  size_t offset = sizeof(kMagicPkbm);
  auto readBytes = [&](void* dst, size_t bytes) -> bool {
    if (bytes > size - offset) return false;
    if (base) {
      std::copy_n(base + offset, bytes, static_cast<uint8_t*>(dst));
    } else if (!pages_.readRange(dst, bytes, static_cast<int64_t>(offset))) {
      return false;
    }
    offset += bytes;
    return true;
  };
  uint32_t header[6]{};
  if (!readBytes(header, sizeof(header))) return false;
  int vocab = static_cast<int>(header[0]), layers = static_cast<int>(header[1]),
      heads = static_cast<int>(header[2]), embd = static_cast<int>(header[3]),
      context = static_cast<int>(header[4]);
  if (!ValidateDimensions(vocab, layers, heads, embd, context)) return false;
  if (q4 && (embd % 32 != 0)) return false;

  std::vector<uint32_t> codePoints(vocab);
  if (!readBytes(codePoints.data(), static_cast<size_t>(vocab) * sizeof(uint32_t))) return false;

  bool ok = true;
  auto takeFloatVec = [&](size_t count) -> std::vector<float> {
    size_t bytes = count * sizeof(float);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    std::vector<float> values(count);
    if (!readBytes(values.data(), bytes)) {
      ok = false;
      return {};
    }
    return values;
  };
  auto takeInt8Matrix = [&](int rows, int cols) -> WeightMatrix {
    WeightMatrix matrix;
    matrix.rows = rows;
    matrix.cols = cols;
    matrix.scales = takeFloatVec(static_cast<size_t>(rows));
    size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    matrix.fileOffset = offset;
    matrix.int8 = base ? reinterpret_cast<const int8_t*>(base + offset) : nullptr;
    offset += bytes;
    return matrix;
  };
  auto takeBlockMatrix = [&](int rows, int cols) -> WeightMatrix {
    if (!q4) return takeInt8Matrix(rows, cols);
    WeightMatrix matrix;
    matrix.rows = rows;
    matrix.cols = cols;
    matrix.isQ4 = true;
    size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols >> 5) * kQ4BlockBytes;
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    matrix.fileOffset = offset;
    matrix.q4 = base ? (base + offset) : nullptr;
    offset += bytes;
    return matrix;
  };

  size_t e = static_cast<size_t>(embd);
  auto head = std::make_unique<BidirectionalHead>();
  tokenEmbedding_ = takeInt8Matrix(vocab, embd);
  // Keep position embeddings on disk instead of copying context*embd floats to heap.
  positionEmbedding_.clear();
  {
    const size_t posBytes = static_cast<size_t>(context) * e * sizeof(float);
    if (!ok || posBytes > size - offset) {
      ok = false;
    } else {
      head->posEmbOffset = offset;
      head->posEmbBytes = base ? (base + offset) : nullptr;
      offset += posBytes;
    }
  }
  head->embLnW = takeFloatVec(e);
  head->embLnB = takeFloatVec(e);
  blocks_.clear();
  blocks_.reserve(static_cast<size_t>(layers));
  for (int l = 0; l < layers && ok; ++l) {
    Layer layer;
    layer.attnW = takeBlockMatrix(embd, 3 * embd);
    layer.attnB = takeFloatVec(3 * e);
    layer.projW = takeBlockMatrix(embd, embd);
    layer.projB = takeFloatVec(e);
    layer.ln1w = takeFloatVec(e);
    layer.ln1b = takeFloatVec(e);
    layer.fcW = takeBlockMatrix(embd, 4 * embd);
    layer.fcB = takeFloatVec(4 * e);
    layer.fcProjW = takeBlockMatrix(4 * embd, embd);
    layer.fcProjB = takeFloatVec(e);
    layer.ln2w = takeFloatVec(e);
    layer.ln2b = takeFloatVec(e);
    blocks_.push_back(std::move(layer));
  }
  head->headW = takeBlockMatrix(embd, embd);
  head->headB = takeFloatVec(e);
  head->headLnW = takeFloatVec(e);
  head->headLnB = takeFloatVec(e);
  if (isReward) {
    head->clsProjW = takeFloatVec(e);
    auto cb = takeFloatVec(1);
    head->rtdProjW = takeFloatVec(e);
    auto rb = takeFloatVec(1);
    if (ok && cb.size() == 1 && rb.size() == 1) {
      head->clsProjB = cb[0];
      head->rtdProjB = rb[0];
    }
  } else {
    head->outB = takeFloatVec(static_cast<size_t>(vocab));
  }
  if (hasPhonetic && ok) {
    uint32_t zyHeader[2]{};
    if (!readBytes(zyHeader, sizeof(zyHeader))) {
      ok = false;
    } else {
      const uint32_t numZy = zyHeader[0];
      const uint32_t zyBytes = zyHeader[1];
      if (numZy == 0 || numZy > 65536 || zyBytes > size - offset) {
        ok = false;
      } else {
        std::vector<char> blobVec(zyBytes);
        if (!readBytes(blobVec.data(), zyBytes)) {
          ok = false;
        }
        const char* blob = blobVec.data();
        head->zyToId.reserve(numZy);
        size_t pos = 0;
        for (uint32_t zid = 0; ok && zid < numZy; ++zid) {
          size_t end = pos;
          while (end < zyBytes && blob[end] != '\0') ++end;
          if (end >= zyBytes) {
            ok = false;
            break;
          }
          if (zid >= 2 && end > pos) {
            head->zyToId.emplace(std::string(blob + pos, end - pos), zid);
          }
          pos = end + 1;
        }
        if (ok) {
          head->zyEmbW = takeInt8Matrix(static_cast<int>(numZy), embd);
        }
      }
    }
  }
  if (!ok) return false;

  bidir_ = std::move(head);
  indexTokens(codePoints);
  vocab_ = vocab;
  heads_ = heads;
  embd_ = embd;
  context_ = context;
  layers_ = layers;
  formatVersion_ = isReward ? 7 : (hasPhonetic ? 6 : (q4 ? 4 : 3));
  flags_ = kFlagBidirectional;
  selfNormLogZ_ = 0.0f;
  return true;
}

std::vector<std::vector<double>> SentenceModel::scoreMaskedQueries(
    const std::vector<std::vector<uint32_t>>& seqs,
    const std::vector<int>& maskPos,
    const std::vector<std::vector<uint32_t>>& targetTokens,
    const CancelToken* cancel,
    bool normalize,
    Cache::Scratch* externalScratch) const {
  std::vector<std::vector<double>> results(seqs.size());
  if (maskPos.size() != seqs.size() || targetTokens.size() != seqs.size()) return results;
  for (size_t i = 0; i < seqs.size(); ++i) results[i].assign(targetTokens[i].size(), 0.0);
  if (!isLoaded() || !isBidirectional() || seqs.empty()) return results;

  const int e = embd_, headSize = e / heads_;
  const float invSqrtHead = 1.0f / std::sqrt(static_cast<float>(headSize));
  const double invLn10 = 1.0 / std::log(10.0);
  const BidirectionalHead& head = *bidir_;

#if defined(_WIN32)
  const bool streamLayers = LayerStreamActive();
#endif
#if (!PK_KEEP_COMPOSITION_PAGES && (defined(__linux__) || defined(__APPLE__))) || defined(_WIN32)
  auto pageSize = []() -> size_t {
#if defined(_WIN32)
    static const size_t page = [] {
      SYSTEM_INFO info{};
      GetSystemInfo(&info);
      return static_cast<size_t>(info.dwPageSize);
    }();
    return page;
#else
    static const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    return page;
#endif
  };
  auto releaseRange = [&](size_t from, size_t to) {
    const size_t page = pageSize();
    // Round inward so an adjacent matrix sharing a boundary page is not needlessly evicted.
    const size_t alignedFrom = (from + page - 1) & ~(page - 1);
    const size_t alignedTo = std::min(to, file_.length()) & ~(page - 1);
    if (alignedFrom < alignedTo) pages_.release(alignedFrom, alignedTo - alignedFrom);
  };
  auto populateRange = [&](size_t from, size_t to) {
    const size_t page = pageSize();
    const size_t alignedFrom = from & ~(page - 1);
    const size_t clampedTo = std::min(to, file_.length());
    if (alignedFrom >= clampedTo) return;
#if defined(_WIN32)
    if (!streamLayers) return;
    WIN32_MEMORY_RANGE_ENTRY range{const_cast<char*>(file_.data()) + alignedFrom, clampedTo - alignedFrom};
    PrefetchVirtualMemory(GetCurrentProcess(), 1, &range, 0);
#elif !PK_KEEP_COMPOSITION_PAGES
    pages_.populate(alignedFrom, clampedTo - alignedFrom);
#endif
  };
  auto releaseMatrix = [&](const WeightMatrix& first, const WeightMatrix& last) {
#if defined(_WIN32)
    if (!streamLayers) return;
#endif
    releaseRange(weightByteRange(first).first, weightByteRange(last).second);
  };
  auto populateMatrix = [&](const WeightMatrix& first, const WeightMatrix& last) {
    populateRange(weightByteRange(first).first, weightByteRange(last).second);
  };
  struct PageReleaseGuard {
    const SentenceModel& model;
    bool active;
    ~PageReleaseGuard() {
      if (active) model.releasePages();
    }
  } pageGuard{
      *this,
#if defined(_WIN32)
      streamLayers
#else
      true
#endif
  };
#else
  [[maybe_unused]] auto releaseMatrix = [](const WeightMatrix&, const WeightMatrix&) {};
  [[maybe_unused]] auto populateMatrix = [](const WeightMatrix&, const WeightMatrix&) {};
  [[maybe_unused]] auto releaseRange = [](size_t, size_t) {};
  [[maybe_unused]] auto populateRange = [](size_t, size_t) {};
#endif

  // Bound peak activation buffers while keeping 4-candidate long sentences within 1 sweep on desktop.
  constexpr size_t kChunkSeqs = 16;
#if defined(__APPLE__) && TARGET_OS_IOS
  constexpr int kMaxChunkRows = 160;
#else
  constexpr int kMaxChunkRows = 256;
#endif
  [[maybe_unused]] constexpr int kVocabSlices = 3;
  Cache::Scratch localScratch;
  Cache::Scratch& buf = externalScratch ? *externalScratch : localScratch;
  buf.tokRow.resize(static_cast<size_t>(e));
  buf.posRow.resize(static_cast<size_t>(e));
  std::vector<float>& tokRow = buf.tokRow;
  std::vector<float>& posRow = buf.posRow;
  ScratchBuffer<float>& x = buf.x;
  ScratchBuffer<float>& a = buf.a;
  ScratchBuffer<float>& out = buf.out;
  ScratchBuffer<float>& hidden = buf.hidden;
  ScratchBuffer<float>& maskedA = buf.maskedA;
#if PK_USE_APPLE_ACCELERATE
  const size_t tileFloats =
      std::max(static_cast<size_t>(4) * e, std::min(static_cast<size_t>(4) * e * e, kAccelerateTileFloats));
  buf.widened.resize(tileFloats);
  ScratchBuffer<float>& widened = buf.widened;
  ScratchBuffer<float>& all = buf.all;
  buf.weights.resize(static_cast<size_t>(context_));
  std::vector<float>& weights = buf.weights;
  buf.headIn.resize(kChunkSeqs * static_cast<size_t>(e));
  buf.headOut.resize(kChunkSeqs * static_cast<size_t>(e));
  std::vector<float>& maskedIn = buf.headIn;
  std::vector<float>& maskedOut = buf.headOut;
#else
  buf.headIn.resize(kChunkSeqs * static_cast<size_t>(e));
  buf.headOut.resize(kChunkSeqs * static_cast<size_t>(e));
  std::vector<float>& headInBatch = buf.headIn;
  std::vector<float>& headOutBatch = buf.headOut;
#endif

  for (size_t chunkStart = 0; chunkStart < seqs.size();) {
    if (cancel) {
      if (cancel->isStale()) throw Cancelled{};
      if (cancel->isBidirExpired()) throw BidirTimeout{};
    }
    std::array<int, kChunkSeqs> seqStart{}, seqLen{}, mRow{};
    size_t B = 0;
    int totalRows = 0;
    while (chunkStart + B < seqs.size() && B < kChunkSeqs) {
      const int len = static_cast<int>(std::min(seqs[chunkStart + B].size(), static_cast<size_t>(context_)));
      if (B > 0 && totalRows + len > kMaxChunkRows) break;
      seqStart[B] = totalRows;
      seqLen[B] = len;
      mRow[B] = totalRows + std::clamp(maskPos[chunkStart + B], 0, std::max(0, len - 1));
      totalRows += len;
      ++B;
    }
    if (totalRows == 0) {
      chunkStart += B;
      continue;
    }

    x.resize(static_cast<size_t>(totalRows) * e);
    a.resize(static_cast<size_t>(totalRows) * e);
    out.resize(static_cast<size_t>(totalRows) * e);
    hidden.resize(static_cast<size_t>(totalRows) * 4 * e);
    maskedA.resize(B * e);
    float* qkv = hidden.data();
    float* attended = a.data();

    std::vector<int> rowSeq(static_cast<size_t>(totalRows));
    std::vector<int8_t> rawTokM;
    for (size_t b = 0; b < B; ++b) {
      const auto& s = seqs[chunkStart + b];
      for (int t = 0; t < seqLen[b]; ++t) {
        const int r = seqStart[b] + t;
        rowSeq[r] = static_cast<int>(b);
        const uint32_t tok = s[t] < static_cast<uint32_t>(vocab_) ? s[t] : kUnknownToken;
        if (!dequantizeInt8RowAt(tokenEmbedding_, tok, tokRow.data(), rawTokM)) return {};
        if (!readPosRow(head, t, posRow.data())) return {};
        float* dst = x.data() + static_cast<size_t>(r) * e;
        for (int i = 0; i < e; ++i) dst[i] = tokRow[i] + posRow[i];
      }
    }
#if (!PK_KEEP_COMPOSITION_PAGES && (defined(__linux__) || defined(__APPLE__))) || defined(_WIN32)
    if (!readStream_) {
#if defined(_WIN32)
      if (streamLayers)
#endif
      pages_.release(0, weightByteRange(blocks_[0].attnW).first);
    }
#endif

#if PK_USE_APPLE_ACCELERATE
    for (int r = 0; r < totalRows; ++r) {
      float* xr = x.data() + static_cast<size_t>(r) * e;
      LayerNormRow(xr, e, head.embLnW.data(), head.embLnB.data(), xr, 1e-12f);
    }
    auto applyGelu = [&](float* values, size_t count) {
      for (size_t offset = 0; offset < count; offset += widened.size()) {
        const int hCount = static_cast<int>(std::min(widened.size(), count - offset));
        float* slice = values + offset;
        for (int i = 0; i < hCount; ++i) {
          float v = slice[i];
          widened[i] = kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v);
        }
        vvtanhf(widened.data(), widened.data(), &hCount);
        for (int i = 0; i < hCount; ++i) slice[i] = 0.5f * slice[i] * (1.0f + widened[i]);
      }
    };
    ScratchBuffer<uint8_t> layerBuf(readStream_ ? maxMatrixQ4Bytes() : 0);
    WeightMatrix matView;
    WeightMatrix headWView;
    for (int l = 0; l < layers_; ++l) {
      const Layer& layer = blocks_[l];
      if (readStream_ && !loadQ4Matrix(layer.attnW, layerBuf, matView)) return {};
      // Only the masked rows are read after the last layer: past its keys and values, compute just those.
      const bool last = l + 1 == layers_;
      const int rows = last ? static_cast<int>(B) : totalRows;
      auto rowAt = [&](int i) { return last ? mRow[i] : i; };
      matMul(x.data(), totalRows, readStream_ ? matView : layer.attnW, layer.attnB, qkv, &widened);
      for (int i = 0; i < rows; ++i) {
        const int r = rowAt(i);
        const int b = rowSeq[r];
        const int s0 = seqStart[b];
        const int len = seqLen[b];
        for (int h = 0; h < heads_; ++h) {
          const float* qh = qkv + static_cast<size_t>(r) * 3 * e + static_cast<size_t>(h) * headSize;
          float most = -std::numeric_limits<float>::infinity();
          for (int k = 0; k < len; ++k) {
            const float* kh = qkv + static_cast<size_t>(s0 + k) * 3 * e + e + static_cast<size_t>(h) * headSize;
            float score = DotProduct(qh, kh, headSize) * invSqrtHead;
            weights[k] = score;
            most = std::max(most, score);
          }
          float sum = 0.0f;
          for (int k = 0; k < len; ++k) sum += weights[k] = std::exp(weights[k] - most);
          const float invSum = 1.0f / sum;
          float* o = attended + static_cast<size_t>(i) * e + static_cast<size_t>(h) * headSize;
          std::fill(o, o + headSize, 0.0f);
          for (int k = 0; k < len; ++k) {
            const float* vh = qkv + static_cast<size_t>(s0 + k) * 3 * e + 2 * e + static_cast<size_t>(h) * headSize;
            AddScaled(o, vh, weights[k] * invSum, headSize);
          }
        }
      }
      if (readStream_ && !loadQ4Matrix(layer.projW, layerBuf, matView)) return {};
      matMul(attended, rows, readStream_ ? matView : layer.projW, layer.projB, out.data(), &widened);
#if !PK_KEEP_COMPOSITION_PAGES
      if (!readStream_) releaseMatrix(layer.attnW, layer.projW);
#endif
      for (int r = 0; r < rows; ++r) {
        float* xr = x.data() + static_cast<size_t>(rowAt(r)) * e;
        float* ar = a.data() + static_cast<size_t>(r) * e;
        const float* orow = out.data() + static_cast<size_t>(r) * e;
        for (int i = 0; i < e; ++i) xr[i] += orow[i];
        LayerNormRow(xr, e, layer.ln1w.data(), layer.ln1b.data(), xr, 1e-12f);
        if (last) std::copy_n(xr, e, ar);
      }
      if (readStream_ && !loadQ4Matrix(layer.fcW, layerBuf, matView)) return {};
      matMul(last ? a.data() : x.data(), rows, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), &widened);
#if !PK_KEEP_COMPOSITION_PAGES
      if (!readStream_) releaseMatrix(layer.fcW, layer.fcW);
#endif
      applyGelu(hidden.data(), static_cast<size_t>(rows) * 4 * e);
      if (readStream_ && !loadQ4Matrix(layer.fcProjW, layerBuf, matView)) return {};
      matMul(hidden.data(), rows, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), &widened);
      if (!last) {
        for (int r = 0; r < totalRows; ++r) {
          float* xr = x.data() + static_cast<size_t>(r) * e;
          const float* orow = out.data() + static_cast<size_t>(r) * e;
          for (int i = 0; i < e; ++i) xr[i] += orow[i];
          LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), xr, 1e-12f);
        }
      } else {
        for (size_t b = 0; b < B; ++b) {
          float* xr = x.data() + static_cast<size_t>(mRow[b]) * e;
          const float* orow = out.data() + b * static_cast<size_t>(e);
          for (int i = 0; i < e; ++i) xr[i] += orow[i];
          LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), maskedIn.data() + b * e, 1e-12f);
        }
        if (readStream_ && !loadQ4Matrix(head.headW, layerBuf, headWView)) return {};
        matMul(maskedIn.data(), static_cast<int>(B), readStream_ ? headWView : head.headW, head.headB,
               maskedOut.data(), &widened);
        applyGelu(maskedOut.data(), B * static_cast<size_t>(e));
        for (size_t b = 0; b < B; ++b) {
          LayerNormRow(maskedOut.data() + b * e, e, head.headLnW.data(), head.headLnB.data(),
                       maskedA.data() + b * e, 1e-12f);
        }
      }
#if !PK_KEEP_COMPOSITION_PAGES
      if (!readStream_) releaseMatrix(layer.fcProjW, layer.fcProjW);
#endif
      if (cancel) {
        if (cancel->isStale()) throw Cancelled{};
        if (cancel->isBidirExpired()) throw BidirTimeout{};
      }
    }

    std::array<double, kChunkSeqs> rowMax{};
    std::array<double, kChunkSeqs> rowSum{};
    rowMax.fill(-std::numeric_limits<double>::infinity());
    if (normalize) {
      const int logitChunk = std::min(vocab_, kLogitChunk);
      const size_t logitsSize = B * static_cast<size_t>(logitChunk);
      if (logitsSize > hidden.size()) all.resize(logitsSize);
      float* logitsBuf = logitsSize <= hidden.size() ? hidden.data() : all.data();
      std::array<float, kLogitChunk> shifted;
      std::array<float, kLogitChunk> exps;
      ScratchBuffer<int8_t> embChunkBuf(readStream_ ? static_cast<size_t>(logitChunk) * e : 0);
      WeightMatrix embChunkMat;
      for (int from = 0; from < vocab_; from += logitChunk) {
        const int count = std::min(logitChunk, vocab_ - from);
        if (readStream_) {
          if (!pages_.readRange(embChunkBuf.data(), static_cast<size_t>(count) * e,
                                static_cast<int64_t>(tokenEmbedding_.fileOffset) + static_cast<int64_t>(from) * e)) {
            return {};
          }
          embChunkMat.rows = count;
          embChunkMat.cols = e;
          embChunkMat.int8 = embChunkBuf.data();
          embChunkMat.scales.assign(tokenEmbedding_.scales.begin() + from,
                                    tokenEmbedding_.scales.begin() + from + count);
          matMulTransposedSlice(maskedA.data(), static_cast<int>(B), embChunkMat, 0, count, logitsBuf, &widened);
        } else {
          matMulTransposedSlice(maskedA.data(), static_cast<int>(B), tokenEmbedding_, from, count, logitsBuf, &widened);
        }
        for (size_t b = 0; b < B; ++b) {
          float* logits = logitsBuf + b * static_cast<size_t>(count);
          vDSP_vadd(logits, 1, head.outB.data() + from, 1, logits, 1, static_cast<vDSP_Length>(count));
          float most = 0.0f;
          vDSP_maxv(logits, 1, &most, static_cast<vDSP_Length>(count));
          float negMost = -most;
          vDSP_vsadd(logits, 1, &negMost, shifted.data(), 1, static_cast<vDSP_Length>(count));
          vvexpf(exps.data(), shifted.data(), &count);
          float sum = 0.0f;
          vDSP_sve(exps.data(), 1, &sum, static_cast<vDSP_Length>(count));
          MergeLogSumExp(rowMax[b], rowSum[b], static_cast<double>(most), static_cast<double>(sum));
        }
      }
    }
    for (size_t b = 0; b < B; ++b) {
      const double logSum = normalize ? (rowMax[b] + std::log(rowSum[b])) : 0.0;
      const float* h = maskedA.data() + b * e;
      const auto& tgts = targetTokens[chunkStart + b];
      for (size_t k = 0; k < tgts.size(); ++k) {
        const uint32_t tok = tgts[k] < static_cast<uint32_t>(vocab_) ? tgts[k] : kUnknownToken;
        if (!dequantizeInt8RowAt(tokenEmbedding_, tok, tokRow.data(), rawTokM)) return {};
        const double bias = static_cast<double>(head.outB[tok]);
        results[chunkStart + b][k] = (static_cast<double>(DotProduct(h, tokRow.data(), e)) + bias - logSum) * invLn10;
      }
    }
#else
    const int maxPool =
        std::min(Pool::Shared().maxThreads(), cancel ? kWideThreads : kDefaultThreads);
    const int chunks = totalRows <= 1 ? 1 : maxPool;
    std::array<std::array<double, kChunkSeqs>, kWideThreads> chunkMax{};
    std::array<std::array<double, kChunkSeqs>, kWideThreads> chunkSum{};
    for (auto& arr : chunkMax) arr.fill(-std::numeric_limits<double>::infinity());

    const bool isQ4 = blocks_[0].attnW.q4 != nullptr || blocks_[0].attnW.isQ4;
    constexpr int kStagesPerLayer = 8;
    const int vocabStages = normalize ? kVocabSlices : 0;
    BurstStages stages(1 + layers_ * kStagesPerLayer + 2 + 2 * vocabStages);
    std::atomic<bool> stale{false};
    std::atomic<bool> timedOut{false};
    std::atomic<bool> ioFailed{false};
    const size_t tokEmbBase = readStream_ ? static_cast<size_t>(tokenEmbedding_.fileOffset)
                                          : static_cast<size_t>(reinterpret_cast<const char*>(tokenEmbedding_.int8) - file_.data());
    const int maxSliceLen = (vocab_ + kVocabSlices - 1) / kVocabSlices;
    const size_t embSliceBytesM = (readStream_ && normalize) ? static_cast<size_t>(maxSliceLen) * e : 0;
    ScratchBuffer<uint8_t> layerBuf(readStream_ ? std::max(maxMatrixQ4Bytes(), embSliceBytesM) : 0);
    WeightMatrix matView;
    WeightMatrix headWView;
    int8_t* const embSlicePtrM = readStream_ ? reinterpret_cast<int8_t*>(layerBuf.data()) : nullptr;
    Pool::Shared().runBurst(chunks, [&] {
      int stage = 0;
      std::vector<float> localWeights(static_cast<size_t>(context_));

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0) {
          if (readStream_) {
            if (!loadQ4Matrix(blocks_[0].attnW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
          } else if (isQ4) populateMatrix(blocks_[0].attnW, blocks_[0].fcProjW);
          else populateMatrix(blocks_[0].attnW, blocks_[0].projW);
        }
        const auto [rFrom, rTo] = ThreadRange(totalRows, c, chunks, 1);
        for (int r = rFrom; r < rTo; ++r) {
          float* xr = x.data() + static_cast<size_t>(r) * e;
          float* ar = a.data() + static_cast<size_t>(r) * e;
          LayerNormRow(xr, e, head.embLnW.data(), head.embLnB.data(), xr, 1e-12f);
          std::copy_n(xr, e, ar);
          scaleInput(ar, blocks_[0].attnW, 0, e);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      const int colAlign = isQ4 ? 32 : 16;
      for (int l = 0; l < layers_; ++l) {
        const Layer& layer = blocks_[l];
        // Only the masked rows are read after the last layer: past its keys and values, compute just those,
        // row i of a, out and hidden being the i-th masked one.
        const bool last = l + 1 == layers_;
        const int rows = last ? static_cast<int>(B) : totalRows;
        auto rowAt = [&](int i) { return last ? mRow[i] : i; };
        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(3 * e, c, chunks, colAlign);
          matMulColsRange(a.data(), totalRows, e, 3 * e, readStream_ ? matView : layer.attnW, layer.attnB, qkv, from, to);
        });

        // Full bidirectional multi-head self-attention within each sequence [seqStart[b], seqStart[b]+seqLen[b]).
        stages.run(stage++, chunks, [&](int c) {
          if (c == 0 && readStream_) {
            if (!loadQ4Matrix(layer.projW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
          }
          const auto [from, to] = ThreadRange(rows * heads_, c, chunks, 1);
          for (int item = from; item < to; ++item) {
            const int i = item / heads_;
            const int r = rowAt(i);
            const int h = item % heads_;
            const int b = rowSeq[r];
            const int s0 = seqStart[b];
            const int len = seqLen[b];
            const float* qh = qkv + static_cast<size_t>(r) * 3 * e + static_cast<size_t>(h) * headSize;
            float most = -std::numeric_limits<float>::infinity();
            for (int k = 0; k < len; ++k) {
              const float* kh = qkv + static_cast<size_t>(s0 + k) * 3 * e + e + static_cast<size_t>(h) * headSize;
              float score = DotProduct(qh, kh, headSize) * invSqrtHead;
              localWeights[k] = score;
              most = std::max(most, score);
            }
            float sum = 0.0f;
            for (int k = 0; k < len; ++k) sum += localWeights[k] = std::exp(localWeights[k] - most);
            const float invSum = 1.0f / sum;
            float* o = attended + static_cast<size_t>(i) * e + static_cast<size_t>(h) * headSize;
            std::fill(o, o + headSize, 0.0f);
            for (int k = 0; k < len; ++k) {
              const float* vh = qkv + static_cast<size_t>(s0 + k) * 3 * e + 2 * e + static_cast<size_t>(h) * headSize;
              AddScaled(o, vh, localWeights[k] * invSum, headSize);
            }
            scaleInput(attended + static_cast<size_t>(i) * e, layer.projW, h * headSize, (h + 1) * headSize);
          }
        });
        if (ioFailed.load(std::memory_order_acquire)) return;

        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
          matMulColsRange(attended, rows, e, e, readStream_ ? matView : layer.projW, layer.projB, out.data(), from, to);
        });

        stages.run(stage++, chunks, [&](int c) {
          if (c == 0) {
            if (readStream_) {
              if (!loadQ4Matrix(layer.fcW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
            } else if (!isQ4) {
              releaseMatrix(layer.attnW, layer.projW);
              populateMatrix(layer.fcW, layer.fcW);
            }
          }
          const auto [rFrom, rTo] = ThreadRange(rows, c, chunks, 1);
          for (int r = rFrom; r < rTo; ++r) {
            float* xr = x.data() + static_cast<size_t>(rowAt(r)) * e;
            float* ar = a.data() + static_cast<size_t>(r) * e;
            const float* orow = out.data() + static_cast<size_t>(r) * e;
            for (int i = 0; i < e; ++i) xr[i] += orow[i];
            LayerNormRow(xr, e, layer.ln1w.data(), layer.ln1b.data(), xr, 1e-12f);
            std::copy_n(xr, e, ar);
            scaleInput(ar, layer.fcW, 0, e);
          }
        });
        if (ioFailed.load(std::memory_order_acquire)) return;

        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(4 * e, c, chunks, colAlign);
          matMulColsRange(a.data(), rows, e, 4 * e, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), from, to);
          if (from < to) {
            for (int r = 0; r < rows; ++r) {
              float* row = hidden.data() + static_cast<size_t>(r) * 4 * e;
              GeluRange(row + from, to - from);
              scaleInput(row, layer.fcProjW, from, to);
            }
          }
        });

        stages.run(stage++, chunks, [&](int c) {
          if (c == 0) {
            if (readStream_) {
              if (!loadQ4Matrix(layer.fcProjW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
            } else if (!isQ4) {
              releaseMatrix(layer.fcW, layer.fcW);
              populateMatrix(layer.fcProjW, layer.fcProjW);
            }
          }
        });
        if (ioFailed.load(std::memory_order_acquire)) return;

        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
          matMulColsRange(hidden.data(), rows, 4 * e, e, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), from, to);
        });

        stages.run(stage++, chunks, [&](int c) {
          if (!last) {
            const auto [rFrom, rTo] = ThreadRange(totalRows, c, chunks, 1);
            for (int r = rFrom; r < rTo; ++r) {
              float* xr = x.data() + static_cast<size_t>(r) * e;
              float* ar = a.data() + static_cast<size_t>(r) * e;
              const float* orow = out.data() + static_cast<size_t>(r) * e;
              for (int i = 0; i < e; ++i) xr[i] += orow[i];
              LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), xr, 1e-12f);
              std::copy_n(xr, e, ar);
              scaleInput(ar, blocks_[l + 1].attnW, 0, e);
            }
            if (c == 0) {
              if (readStream_) {
                if (!loadQ4Matrix(blocks_[l + 1].attnW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
              } else if (isQ4) {
                releaseMatrix(layer.attnW, layer.fcProjW);
                populateMatrix(blocks_[l + 1].attnW, blocks_[l + 1].fcProjW);
              } else {
                releaseMatrix(layer.fcProjW, layer.fcProjW);
                populateMatrix(blocks_[l + 1].attnW, blocks_[l + 1].projW);
              }
            }
          } else {
            const auto [bFrom, bTo] = ThreadRange(static_cast<int>(B), c, chunks, 1);
            for (int b = bFrom; b < bTo; ++b) {
              float* xr = x.data() + static_cast<size_t>(mRow[b]) * e;
              const float* orow = out.data() + static_cast<size_t>(b) * e;
              for (int i = 0; i < e; ++i) xr[i] += orow[i];
              float* hi = headInBatch.data() + static_cast<size_t>(b) * e;
              LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), hi, 1e-12f);
              scaleInput(hi, head.headW, 0, e);
            }
            if (c == 0) {
              if (readStream_) {
                if (!loadQ4Matrix(head.headW, layerBuf, headWView)) ioFailed.store(true, std::memory_order_release);
              } else {
                if (isQ4) releaseMatrix(layer.attnW, layer.fcProjW);
                else releaseMatrix(layer.fcProjW, layer.fcProjW);
                populateMatrix(head.headW, head.headW);
              }
            }
          }
          if (c == 0 && cancel) {
            if (cancel->isStale()) stale.store(true, std::memory_order_release);
            else if (cancel->isBidirExpired()) timedOut.store(true, std::memory_order_release);
          }
        });
        if (stale.load(std::memory_order_acquire) || timedOut.load(std::memory_order_acquire) ||
            ioFailed.load(std::memory_order_acquire)) {
          return;
        }
      }

      // Parallel BERT MLM head projection + GELU + LayerNorm across chunks threads.
      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
        matMulColsRange(headInBatch.data(), static_cast<int>(B), e, e, readStream_ ? headWView : head.headW,
                        head.headB, headOutBatch.data(), from, to);
      });
      stages.run(stage++, chunks, [&](int c) {
        const auto [bFrom, bTo] = ThreadRange(static_cast<int>(B), c, chunks, 1);
        for (int b = bFrom; b < bTo; ++b) {
          float* ho = headOutBatch.data() + static_cast<size_t>(b) * e;
          GeluRange(ho, e);
          LayerNormRow(ho, e, head.headLnW.data(), head.headLnB.data(), maskedA.data() + static_cast<size_t>(b) * e, 1e-12f);
        }
        if (c == 0) {
          if (!readStream_) releaseMatrix(head.headW, head.headW);
          if (cancel) {
            if (cancel->isStale()) stale.store(true, std::memory_order_relaxed);
            else if (cancel->isBidirExpired()) timedOut.store(true, std::memory_order_relaxed);
          }
          if (normalize && !stale.load(std::memory_order_relaxed) && !timedOut.load(std::memory_order_relaxed)) {
            const int slice0End = vocab_ / kVocabSlices;
            if (readStream_) {
              if (slice0End > 0 &&
                  !pages_.readRange(embSlicePtrM, static_cast<size_t>(slice0End) * e, static_cast<int64_t>(tokEmbBase))) {
                ioFailed.store(true, std::memory_order_relaxed);
              }
            } else {
              populateRange(tokEmbBase, tokEmbBase + static_cast<size_t>(std::min(vocab_, (vocab_ + kVocabSlices - 1) / kVocabSlices)) * e);
            }
          }
        }
      });
      if (stale.load(std::memory_order_relaxed) || timedOut.load(std::memory_order_relaxed) ||
          ioFailed.load(std::memory_order_relaxed)) {
        return;
      }

      // Stream tokenEmbedding in kVocabSlices slices (~2.1 MiB each) only when logSumExp is needed.
      // Use a dedicated stage to advance embSlicePtrM so every chunk finishes reading the current slice first.
      for (int s = 0; s < vocabStages; ++s) {
        const int sliceBegin = (vocab_ * s) / kVocabSlices;
        const int sliceEnd = (vocab_ * (s + 1)) / kVocabSlices;
        const int sliceLen = sliceEnd - sliceBegin;
        stages.run(stage++, chunks, [&](int c) {
          if (sliceLen > 0) {
            const auto [relFrom, relTo] = ThreadRange(sliceLen, c, chunks, 8);
            const int vFrom = sliceBegin + relFrom;
            const int vTo = sliceBegin + relTo;
            float tileLogits[kChunkSeqs * kVocabTile];
            for (int off = vFrom; off < vTo; off += kVocabTile) {
              const int count = std::min(kVocabTile, vTo - off);
              const int8_t* int8Slice = readStream_ ? (embSlicePtrM + static_cast<size_t>(off - sliceBegin) * e)
                                                    : (tokenEmbedding_.int8 + static_cast<size_t>(off) * e);
              const float* scalesSlice = tokenEmbedding_.scales.data() + off;
              MatMulTransposedRange(maskedA.data(), static_cast<int>(B), e, count, nullptr, nullptr, int8Slice,
                                    scalesSlice, tileLogits, 0, count);
              for (size_t b = 0; b < B; ++b) {
                float* logits = tileLogits + b * count;
                for (int v = 0; v < count; ++v) logits[v] += head.outB[off + v];
                float most = logits[0];
                for (int v = 1; v < count; ++v) most = std::max(most, logits[v]);
                double sum = SumExpNeg(logits, most, count);
                MergeLogSumExp(chunkMax[c][b], chunkSum[c][b], static_cast<double>(most), sum);
              }
            }
          }
        });
        stages.run(stage++, chunks, [&](int c) {
          if (c == 0) {
            if (readStream_) {
              if (s + 1 < kVocabSlices) {
                const int nextBegin = (vocab_ * (s + 1)) / kVocabSlices;
                const int nextEnd = (vocab_ * (s + 2)) / kVocabSlices;
                if (nextEnd > nextBegin &&
                    !pages_.readRange(embSlicePtrM, static_cast<size_t>(nextEnd - nextBegin) * e,
                                      static_cast<int64_t>(tokEmbBase) + static_cast<int64_t>(nextBegin) * e)) {
                  ioFailed.store(true, std::memory_order_relaxed);
                }
              }
            } else {
              if (s > 0) {
                const int prevBegin = (vocab_ * (s - 1)) / kVocabSlices;
                const int prevEnd = (vocab_ * s) / kVocabSlices;
#if defined(_WIN32)
                if (streamLayers)
#endif
                releaseRange(tokEmbBase + static_cast<size_t>(prevBegin) * e,
                             tokEmbBase + static_cast<size_t>(prevEnd) * e);
              }
              if (s + 1 < kVocabSlices) {
                const int nextBegin = (vocab_ * (s + 1)) / kVocabSlices;
                const int nextEnd = (vocab_ * (s + 2)) / kVocabSlices;
                populateRange(tokEmbBase + static_cast<size_t>(nextBegin) * e,
                              tokEmbBase + static_cast<size_t>(nextEnd) * e);
              }
            }
          }
        });
        if (ioFailed.load(std::memory_order_relaxed)) return;
      }
    });
    if (stale.load(std::memory_order_relaxed)) throw Cancelled{};
    if (timedOut.load(std::memory_order_relaxed)) throw BidirTimeout{};
    if (ioFailed.load(std::memory_order_relaxed)) return {};

    for (size_t b = 0; b < B; ++b) {
      double logSum = 0.0;
      if (normalize) {
        double rowMax = -std::numeric_limits<double>::infinity();
        double rowSum = 0.0;
        for (int c = 0; c < chunks; ++c) {
          if (chunkSum[c][b] > 0.0) MergeLogSumExp(rowMax, rowSum, chunkMax[c][b], chunkSum[c][b]);
        }
        logSum = rowMax + std::log(rowSum);
      }
      const float* h = maskedA.data() + b * e;
      const auto& tgts = targetTokens[chunkStart + b];
      for (size_t k = 0; k < tgts.size(); ++k) {
        const uint32_t tok = tgts[k] < static_cast<uint32_t>(vocab_) ? tgts[k] : kUnknownToken;
        if (!dequantizeInt8RowAt(tokenEmbedding_, tok, tokRow.data(), rawTokM)) return {};
        const double bias = static_cast<double>(head.outB[tok]);
        results[chunkStart + b][k] = (static_cast<double>(DotProduct(h, tokRow.data(), e)) + bias - logSum) * invLn10;
      }
    }
#endif
    chunkStart += B;
  }
  return results;
}

std::vector<std::vector<double>> SentenceModel::scorePhoneticSequence(
    const std::vector<uint32_t>& seq,
    const std::vector<uint32_t>& zyIds,
    int compStart,
    const std::vector<std::vector<uint32_t>>& candTokens,
    const CancelToken* cancel,
    Cache::Scratch* externalScratch) const {
  const size_t compLen = candTokens.size();
  if (compLen == 0) return {};
  std::vector<int> qSeq(compLen, 0);
  std::vector<int> qPos(compLen);
  for (size_t j = 0; j < compLen; ++j) qPos[j] = compStart + static_cast<int>(j);
  return scorePhoneticQueries({seq}, zyIds, qSeq, qPos, candTokens, cancel, externalScratch);
}

std::vector<std::vector<double>> SentenceModel::scorePhoneticQueries(
    const std::vector<std::vector<uint32_t>>& seqs,
    const std::vector<uint32_t>& zyIds,
    const std::vector<int>& querySeqIdx,
    const std::vector<int>& queryPos,
    const std::vector<std::vector<uint32_t>>& queryTargets,
    const CancelToken* cancel,
    Cache::Scratch* externalScratch) const {
  const size_t B = seqs.size();
  const size_t Q = queryTargets.size();
  if (!isLoaded() || !isBidirectional() || (!bidir_->zyEmbW.int8 && bidir_->zyEmbW.rows <= 0) || B == 0 || Q == 0 ||
      querySeqIdx.size() != Q || queryPos.size() != Q) {
    return {};
  }
  std::vector<int> seqStart(B), seqLen(B), rowSeq;
  int totalRows = 0;
  int maxSeqLen = 0;
  for (size_t b = 0; b < B; ++b) {
    if (seqs[b].empty() || seqs[b].size() != zyIds.size()) return {};
    const int len = static_cast<int>(std::min(seqs[b].size(), static_cast<size_t>(context_)));
    if (len <= 0) return {};
    seqStart[b] = totalRows;
    seqLen[b] = len;
    maxSeqLen = std::max(maxSeqLen, len);
    rowSeq.insert(rowSeq.end(), static_cast<size_t>(len), static_cast<int>(b));
    totalRows += len;
  }
  std::vector<int> queryRow(Q);
  for (size_t q = 0; q < Q; ++q) {
    if (querySeqIdx[q] < 0 || static_cast<size_t>(querySeqIdx[q]) >= B) return {};
    const int b = querySeqIdx[q];
    if (queryPos[q] < 0 || queryPos[q] >= seqLen[b]) return {};
    queryRow[q] = seqStart[b] + queryPos[q];
  }
  if (cancel) {
    if (cancel->isStale()) throw Cancelled{};
    if (cancel->isBidirExpired()) throw BidirTimeout{};
  }

  const int e = embd_, headSize = e / heads_;
  const float invSqrtHead = 1.0f / std::sqrt(static_cast<float>(headSize));
  const double invLn10 = 1.0 / std::log(10.0);
  const BidirectionalHead& head = *bidir_;
  const uint32_t numZy = static_cast<uint32_t>(head.zyEmbW.rows);

#if defined(_WIN32)
  const bool streamLayers = LayerStreamActive();
#endif
#if (!PK_KEEP_COMPOSITION_PAGES && (defined(__linux__) || defined(__APPLE__))) || defined(_WIN32)
  auto pageSize = []() -> size_t {
#if defined(_WIN32)
    static const size_t page = [] {
      SYSTEM_INFO info{};
      GetSystemInfo(&info);
      return static_cast<size_t>(info.dwPageSize);
    }();
    return page;
#else
    static const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    return page;
#endif
  };
  auto releaseRange = [&](size_t from, size_t to) {
    const size_t page = pageSize();
    const size_t alignedFrom = (from + page - 1) & ~(page - 1);
    const size_t alignedTo = std::min(to, file_.length()) & ~(page - 1);
    if (alignedFrom < alignedTo) pages_.release(alignedFrom, alignedTo - alignedFrom);
  };
  auto populateRange = [&](size_t from, size_t to) {
    const size_t page = pageSize();
    const size_t alignedFrom = from & ~(page - 1);
    const size_t clampedTo = std::min(to, file_.length());
    if (alignedFrom >= clampedTo) return;
#if defined(_WIN32)
    if (!streamLayers) return;
    WIN32_MEMORY_RANGE_ENTRY range{const_cast<char*>(file_.data()) + alignedFrom, clampedTo - alignedFrom};
    PrefetchVirtualMemory(GetCurrentProcess(), 1, &range, 0);
#elif !PK_KEEP_COMPOSITION_PAGES
    pages_.populate(alignedFrom, clampedTo - alignedFrom);
#endif
  };
  auto releaseMatrix = [&](const WeightMatrix& first, const WeightMatrix& last) {
#if defined(_WIN32)
    if (!streamLayers) return;
#endif
    releaseRange(weightByteRange(first).first, weightByteRange(last).second);
  };
  auto populateMatrix = [&](const WeightMatrix& first, const WeightMatrix& last) {
    populateRange(weightByteRange(first).first, weightByteRange(last).second);
  };
  struct PageReleaseGuard {
    const SentenceModel& model;
    bool active;
    ~PageReleaseGuard() {
      if (active) model.releasePages();
    }
  } pageGuard{
      *this,
#if defined(_WIN32)
      streamLayers
#else
      true
#endif
  };
#else
  [[maybe_unused]] auto releaseMatrix = [](const WeightMatrix&, const WeightMatrix&) {};
  [[maybe_unused]] auto populateMatrix = [](const WeightMatrix&, const WeightMatrix&) {};
  [[maybe_unused]] auto releaseRange = [](size_t, size_t) {};
  [[maybe_unused]] auto populateRange = [](size_t, size_t) {};
#endif

  Cache::Scratch localScratch;
  Cache::Scratch& buf = externalScratch ? *externalScratch : localScratch;
  buf.tokRow.resize(static_cast<size_t>(e));
  buf.posRow.resize(static_cast<size_t>(e));
  std::vector<float>& tokRow = buf.tokRow;
  std::vector<float>& posRow = buf.posRow;
  std::vector<float> zyRow(static_cast<size_t>(e));
  ScratchBuffer<float>& x = buf.x;
  ScratchBuffer<float>& a = buf.a;
  ScratchBuffer<float>& out = buf.out;
  ScratchBuffer<float>& hidden = buf.hidden;
  ScratchBuffer<float>& maskedA = buf.maskedA;

  const size_t workRows = std::max(static_cast<size_t>(totalRows), Q);
  x.resize(static_cast<size_t>(totalRows) * e);
  a.resize(workRows * e);
  out.resize(workRows * e);
  hidden.resize(workRows * 4 * e);
  maskedA.resize(Q * static_cast<size_t>(e));
  buf.headIn.resize(Q * static_cast<size_t>(e));
  buf.headOut.resize(Q * static_cast<size_t>(e));

  float* qkv = hidden.data();
  float* attended = a.data();
  std::vector<int8_t> rawTok;
  // Precompute shared (pos + zy) embeddings once across all sequences in the batch.
  std::vector<float> posZy(static_cast<size_t>(maxSeqLen) * e);
  for (int t = 0; t < maxSeqLen; ++t) {
    if (!readPosRow(head, t, posRow.data())) return {};
    const uint32_t zid = zyIds[t] < numZy ? zyIds[t] : 0u;
    float* pz = posZy.data() + static_cast<size_t>(t) * e;
    if (zid > 0) {
      if (!dequantizeInt8RowAt(head.zyEmbW, zid, zyRow.data(), rawTok)) return {};
      for (int i = 0; i < e; ++i) pz[i] = posRow[i] + zyRow[i];
    } else {
      std::copy_n(posRow.data(), e, pz);
    }
  }
  for (size_t b = 0; b < B; ++b) {
    for (int t = 0; t < seqLen[b]; ++t) {
      const uint32_t tok = seqs[b][t] < static_cast<uint32_t>(vocab_) ? seqs[b][t] : kUnknownToken;
      if (!dequantizeInt8RowAt(tokenEmbedding_, tok, tokRow.data(), rawTok)) return {};
      const float* pz = posZy.data() + static_cast<size_t>(t) * e;
      float* dst = x.data() + static_cast<size_t>(seqStart[b] + t) * e;
      for (int i = 0; i < e; ++i) dst[i] = tokRow[i] + pz[i];
    }
  }
#if (!PK_KEEP_COMPOSITION_PAGES && (defined(__linux__) || defined(__APPLE__))) || defined(_WIN32)
  if (!readStream_) {
#if defined(_WIN32)
    if (streamLayers)
#endif
    pages_.release(0, weightByteRange(blocks_[0].attnW).first);
    populateMatrix(blocks_[0].attnW, blocks_[0].fcProjW);
  }
#endif

#if PK_USE_APPLE_ACCELERATE
  const size_t tileFloats =
      std::max(static_cast<size_t>(4) * e, std::min(static_cast<size_t>(4) * e * e, kAccelerateTileFloats));
  buf.widened.resize(tileFloats);
  ScratchBuffer<float>& widened = buf.widened;
  buf.weights.resize(static_cast<size_t>(context_));
  std::vector<float>& weights = buf.weights;
  std::vector<float>& maskedIn = buf.headIn;
  std::vector<float>& maskedOut = buf.headOut;

  for (int r = 0; r < totalRows; ++r) {
    float* xr = x.data() + static_cast<size_t>(r) * e;
    LayerNormRow(xr, e, head.embLnW.data(), head.embLnB.data(), xr, 1e-12f);
  }
  auto applyGelu = [&](float* values, size_t count) {
    for (size_t offset = 0; offset < count; offset += widened.size()) {
      const int hCount = static_cast<int>(std::min(widened.size(), count - offset));
      float* slice = values + offset;
      for (int i = 0; i < hCount; ++i) {
        float v = slice[i];
        widened[i] = kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v);
      }
      vvtanhf(widened.data(), widened.data(), &hCount);
      for (int i = 0; i < hCount; ++i) slice[i] = 0.5f * slice[i] * (1.0f + widened[i]);
    }
  };
  ScratchBuffer<uint8_t> layerBuf(readStream_ ? maxMatrixQ4Bytes() : 0);
  WeightMatrix matView;
  WeightMatrix headWView;
  for (int l = 0; l < layers_; ++l) {
    const Layer& layer = blocks_[l];
    if (readStream_ && !loadQ4Matrix(layer.attnW, layerBuf, matView)) return {};
    const bool last = l + 1 == layers_;
    const int rows = last ? static_cast<int>(Q) : totalRows;
    auto rowAt = [&](int i) { return last ? queryRow[static_cast<size_t>(i)] : i; };
    matMul(x.data(), totalRows, readStream_ ? matView : layer.attnW, layer.attnB, qkv, &widened);
    for (int i = 0; i < rows; ++i) {
      const int r = rowAt(i);
      const int b = rowSeq[static_cast<size_t>(r)];
      const int s0 = seqStart[static_cast<size_t>(b)];
      const int sLen = seqLen[static_cast<size_t>(b)];
      for (int h = 0; h < heads_; ++h) {
        const float* qh = qkv + static_cast<size_t>(r) * 3 * e + static_cast<size_t>(h) * headSize;
        float most = -std::numeric_limits<float>::infinity();
        for (int k = 0; k < sLen; ++k) {
          const float* kh = qkv + static_cast<size_t>(s0 + k) * 3 * e + e + static_cast<size_t>(h) * headSize;
          float score = DotProduct(qh, kh, headSize) * invSqrtHead;
          weights[k] = score;
          most = std::max(most, score);
        }
        float sum = 0.0f;
        for (int k = 0; k < sLen; ++k) sum += weights[k] = std::exp(weights[k] - most);
        const float invSum = 1.0f / sum;
        float* o = attended + static_cast<size_t>(i) * e + static_cast<size_t>(h) * headSize;
        std::fill(o, o + headSize, 0.0f);
        for (int k = 0; k < sLen; ++k) {
          const float* vh = qkv + static_cast<size_t>(s0 + k) * 3 * e + 2 * e + static_cast<size_t>(h) * headSize;
          AddScaled(o, vh, weights[k] * invSum, headSize);
        }
      }
    }
    if (readStream_ && !loadQ4Matrix(layer.projW, layerBuf, matView)) return {};
    matMul(attended, rows, readStream_ ? matView : layer.projW, layer.projB, out.data(), &widened);
    for (int r = 0; r < rows; ++r) {
      float* xr = x.data() + static_cast<size_t>(rowAt(r)) * e;
      const float* orow = out.data() + static_cast<size_t>(r) * e;
      if (!last) {
        for (int i = 0; i < e; ++i) xr[i] += orow[i];
        LayerNormRow(xr, e, layer.ln1w.data(), layer.ln1b.data(), xr, 1e-12f);
      } else {
        float* ar = a.data() + static_cast<size_t>(r) * e;
        for (int i = 0; i < e; ++i) ar[i] = xr[i] + orow[i];
        LayerNormRow(ar, e, layer.ln1w.data(), layer.ln1b.data(), ar, 1e-12f);
        std::copy_n(ar, e, maskedA.data() + static_cast<size_t>(r) * e);
      }
    }
    if (readStream_ && !loadQ4Matrix(layer.fcW, layerBuf, matView)) return {};
    matMul(last ? a.data() : x.data(), rows, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), &widened);
    applyGelu(hidden.data(), static_cast<size_t>(rows) * 4 * e);
    if (readStream_ && !loadQ4Matrix(layer.fcProjW, layerBuf, matView)) return {};
    matMul(hidden.data(), rows, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), &widened);
    if (!last) {
      for (int r = 0; r < totalRows; ++r) {
        float* xr = x.data() + static_cast<size_t>(r) * e;
        const float* orow = out.data() + static_cast<size_t>(r) * e;
        for (int i = 0; i < e; ++i) xr[i] += orow[i];
        LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), xr, 1e-12f);
      }
    } else {
      for (size_t j = 0; j < Q; ++j) {
        const float* ma = maskedA.data() + j * static_cast<size_t>(e);
        const float* orow = out.data() + j * static_cast<size_t>(e);
        float* mi = maskedIn.data() + j * static_cast<size_t>(e);
        for (int i = 0; i < e; ++i) mi[i] = ma[i] + orow[i];
        LayerNormRow(mi, e, layer.ln2w.data(), layer.ln2b.data(), mi, 1e-12f);
      }
      if (readStream_ && !loadQ4Matrix(head.headW, layerBuf, headWView)) return {};
      matMul(maskedIn.data(), static_cast<int>(Q), readStream_ ? headWView : head.headW, head.headB,
             maskedOut.data(), &widened);
      applyGelu(maskedOut.data(), Q * static_cast<size_t>(e));
      for (size_t j = 0; j < Q; ++j) {
        LayerNormRow(maskedOut.data() + j * e, e, head.headLnW.data(), head.headLnB.data(),
                     maskedA.data() + j * e, 1e-12f);
      }
    }
    if (cancel) {
      if (cancel->isStale()) throw Cancelled{};
      if (cancel->isBidirExpired()) throw BidirTimeout{};
    }
    if (!readStream_) releaseMatrix(layer.attnW, layer.fcProjW);
  }
#else
  std::vector<float>& headInBatch = buf.headIn;
  std::vector<float>& headOutBatch = buf.headOut;
  const int maxPool = std::min(Pool::Shared().maxThreads(), cancel ? kWideThreads : kDefaultThreads);
  const int chunks = totalRows <= 1 ? 1 : maxPool;
  const bool isQ4 = blocks_[0].attnW.q4 != nullptr || blocks_[0].attnW.isQ4;
  const int colAlign = isQ4 ? 32 : 16;
  constexpr int kStagesPerLayer = 8;
  BurstStages stages(1 + layers_ * kStagesPerLayer + 2);
  std::atomic<bool> stale{false};
  std::atomic<bool> timedOut{false};
  std::atomic<bool> ioFailed{false};
  ScratchBuffer<uint8_t> layerBuf(readStream_ ? maxMatrixQ4Bytes() : 0);
  WeightMatrix matView;
  WeightMatrix headWView;

  Pool::Shared().runBurst(chunks, [&] {
    int stage = 0;
    std::vector<float> localWeights(static_cast<size_t>(context_));

    stages.run(stage++, chunks, [&](int c) {
      if (c == 0 && readStream_ && !loadQ4Matrix(blocks_[0].attnW, layerBuf, matView)) {
        ioFailed.store(true, std::memory_order_release);
      }
      const auto [rFrom, rTo] = ThreadRange(totalRows, c, chunks, 1);
      for (int r = rFrom; r < rTo; ++r) {
        float* xr = x.data() + static_cast<size_t>(r) * e;
        float* ar = a.data() + static_cast<size_t>(r) * e;
        LayerNormRow(xr, e, head.embLnW.data(), head.embLnB.data(), xr, 1e-12f);
        std::copy_n(xr, e, ar);
        scaleInput(ar, blocks_[0].attnW, 0, e);
      }
    });
    if (ioFailed.load(std::memory_order_acquire)) return;

    for (int l = 0; l < layers_; ++l) {
      const Layer& layer = blocks_[l];
      const bool last = l + 1 == layers_;
      const int rows = last ? static_cast<int>(Q) : totalRows;
      auto rowAt = [&](int i) { return last ? queryRow[static_cast<size_t>(i)] : i; };

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(3 * e, c, chunks, colAlign);
        matMulColsRange(a.data(), totalRows, e, 3 * e, readStream_ ? matView : layer.attnW, layer.attnB, qkv, from, to);
      });

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && readStream_ && !loadQ4Matrix(layer.projW, layerBuf, matView)) {
          ioFailed.store(true, std::memory_order_release);
        }
        const auto [from, to] = ThreadRange(rows * heads_, c, chunks, 1);
        for (int item = from; item < to; ++item) {
          const int i = item / heads_;
          const int r = rowAt(i);
          const int b = rowSeq[static_cast<size_t>(r)];
          const int s0 = seqStart[static_cast<size_t>(b)];
          const int sLen = seqLen[static_cast<size_t>(b)];
          const int h = item % heads_;
          const float* qh = qkv + static_cast<size_t>(r) * 3 * e + static_cast<size_t>(h) * headSize;
          float most = -std::numeric_limits<float>::infinity();
          for (int k = 0; k < sLen; ++k) {
            const float* kh = qkv + static_cast<size_t>(s0 + k) * 3 * e + e + static_cast<size_t>(h) * headSize;
            float score = DotProduct(qh, kh, headSize) * invSqrtHead;
            localWeights[k] = score;
            most = std::max(most, score);
          }
          float sum = 0.0f;
          for (int k = 0; k < sLen; ++k) sum += localWeights[k] = std::exp(localWeights[k] - most);
          const float invSum = 1.0f / sum;
          float* o = attended + static_cast<size_t>(i) * e + static_cast<size_t>(h) * headSize;
          std::fill(o, o + headSize, 0.0f);
          for (int k = 0; k < sLen; ++k) {
            const float* vh = qkv + static_cast<size_t>(s0 + k) * 3 * e + 2 * e + static_cast<size_t>(h) * headSize;
            AddScaled(o, vh, localWeights[k] * invSum, headSize);
          }
          scaleInput(attended + static_cast<size_t>(i) * e, layer.projW, h * headSize, (h + 1) * headSize);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
        matMulColsRange(attended, rows, e, e, readStream_ ? matView : layer.projW, layer.projB, out.data(), from, to);
      });

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && readStream_ && !loadQ4Matrix(layer.fcW, layerBuf, matView)) {
          ioFailed.store(true, std::memory_order_release);
        }
        const auto [rFrom, rTo] = ThreadRange(rows, c, chunks, 1);
        for (int r = rFrom; r < rTo; ++r) {
          float* xr = x.data() + static_cast<size_t>(rowAt(r)) * e;
          float* ar = a.data() + static_cast<size_t>(r) * e;
          const float* orow = out.data() + static_cast<size_t>(r) * e;
          if (!last) {
            for (int i = 0; i < e; ++i) xr[i] += orow[i];
            LayerNormRow(xr, e, layer.ln1w.data(), layer.ln1b.data(), xr, 1e-12f);
            std::copy_n(xr, e, ar);
          } else {
            float* ma = maskedA.data() + static_cast<size_t>(r) * e;
            for (int i = 0; i < e; ++i) ma[i] = xr[i] + orow[i];
            LayerNormRow(ma, e, layer.ln1w.data(), layer.ln1b.data(), ma, 1e-12f);
            std::copy_n(ma, e, ar);
          }
          scaleInput(ar, layer.fcW, 0, e);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(4 * e, c, chunks, colAlign);
        matMulColsRange(a.data(), rows, e, 4 * e, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), from, to);
        if (from < to) {
          for (int r = 0; r < rows; ++r) {
            float* row = hidden.data() + static_cast<size_t>(r) * 4 * e;
            GeluRange(row + from, to - from);
            scaleInput(row, layer.fcProjW, from, to);
          }
        }
      });

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && readStream_ && !loadQ4Matrix(layer.fcProjW, layerBuf, matView)) {
          ioFailed.store(true, std::memory_order_release);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
        matMulColsRange(hidden.data(), rows, 4 * e, e, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), from, to);
      });

      stages.run(stage++, chunks, [&](int c) {
        if (!last) {
          const auto [rFrom, rTo] = ThreadRange(totalRows, c, chunks, 1);
          for (int r = rFrom; r < rTo; ++r) {
            float* xr = x.data() + static_cast<size_t>(r) * e;
            float* ar = a.data() + static_cast<size_t>(r) * e;
            const float* orow = out.data() + static_cast<size_t>(r) * e;
            for (int i = 0; i < e; ++i) xr[i] += orow[i];
            LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), xr, 1e-12f);
            std::copy_n(xr, e, ar);
            scaleInput(ar, blocks_[l + 1].attnW, 0, e);
          }
        } else {
          const auto [bFrom, bTo] = ThreadRange(static_cast<int>(Q), c, chunks, 1);
          for (int j = bFrom; j < bTo; ++j) {
            const float* ma = maskedA.data() + static_cast<size_t>(j) * e;
            const float* orow = out.data() + static_cast<size_t>(j) * e;
            float* hi = headInBatch.data() + static_cast<size_t>(j) * e;
            for (int i = 0; i < e; ++i) hi[i] = ma[i] + orow[i];
            LayerNormRow(hi, e, layer.ln2w.data(), layer.ln2b.data(), hi, 1e-12f);
            scaleInput(hi, head.headW, 0, e);
          }
        }
        if (c == 0) {
          if (readStream_) {
            if (!last) {
              if (!loadQ4Matrix(blocks_[l + 1].attnW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
            } else {
              if (!loadQ4Matrix(head.headW, layerBuf, headWView)) ioFailed.store(true, std::memory_order_release);
            }
          } else {
            releaseMatrix(layer.attnW, layer.fcProjW);
            if (!last) {
              populateMatrix(blocks_[l + 1].attnW, blocks_[l + 1].fcProjW);
            } else {
              populateMatrix(head.headW, head.headW);
            }
          }
          if (cancel) {
            if (cancel->isStale()) stale.store(true, std::memory_order_release);
            else if (cancel->isBidirExpired()) timedOut.store(true, std::memory_order_release);
          }
        }
      });
      if (stale.load(std::memory_order_acquire) || timedOut.load(std::memory_order_acquire) ||
          ioFailed.load(std::memory_order_acquire)) {
        return;
      }
    }

    stages.run(stage++, chunks, [&](int c) {
      const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
      matMulColsRange(headInBatch.data(), static_cast<int>(Q), e, e, readStream_ ? headWView : head.headW,
                      head.headB, headOutBatch.data(), from, to);
    });
    stages.run(stage++, chunks, [&](int c) {
      if (c == 0 && !readStream_) releaseMatrix(head.headW, head.headW);
      const auto [bFrom, bTo] = ThreadRange(static_cast<int>(Q), c, chunks, 1);
      for (int j = bFrom; j < bTo; ++j) {
        float* ho = headOutBatch.data() + static_cast<size_t>(j) * e;
        GeluRange(ho, e);
        LayerNormRow(ho, e, head.headLnW.data(), head.headLnB.data(), maskedA.data() + static_cast<size_t>(j) * e, 1e-12f);
      }
      if (c == 0 && cancel) {
        if (cancel->isStale()) stale.store(true, std::memory_order_relaxed);
        else if (cancel->isBidirExpired()) timedOut.store(true, std::memory_order_relaxed);
      }
    });
  });
  if (stale.load(std::memory_order_relaxed)) throw Cancelled{};
  if (timedOut.load(std::memory_order_relaxed)) throw BidirTimeout{};
  if (ioFailed.load(std::memory_order_relaxed)) return {};
#endif

  std::vector<std::vector<double>> results(Q);
  for (size_t j = 0; j < Q; ++j) results[j].assign(queryTargets[j].size(), 0.0);
  std::vector<double> logits;
  for (size_t j = 0; j < Q; ++j) {
    const auto& cands = queryTargets[j];
    if (cands.empty()) continue;
    logits.resize(cands.size());
    const float* h = maskedA.data() + j * static_cast<size_t>(e);
    double most = -std::numeric_limits<double>::infinity();
    for (size_t k = 0; k < cands.size(); ++k) {
      const uint32_t tok = cands[k] < static_cast<uint32_t>(vocab_) ? cands[k] : kUnknownToken;
      if (!dequantizeInt8RowAt(tokenEmbedding_, tok, tokRow.data(), rawTok)) return {};
      const double lg = static_cast<double>(DotProduct(h, tokRow.data(), e)) + static_cast<double>(head.outB[tok]);
      logits[k] = lg;
      if (lg > most) most = lg;
    }
    double sumExp = 0.0;
    for (size_t k = 0; k < cands.size(); ++k) sumExp += std::exp(logits[k] - most);
    const double logZ = most + std::log(std::max(sumExp, 1e-300));
    for (size_t k = 0; k < cands.size(); ++k) {
      results[j][k] = (logits[k] - logZ) * invLn10;
    }
  }
  return results;
}

std::vector<double> SentenceModel::scoreSequenceRewards(
    const std::vector<std::vector<uint32_t>>& seqs,
    const std::vector<int>& compStarts,
    const std::vector<int>& compLens,
    const CancelToken* cancel,
    Cache::Scratch* externalScratch) const {
  const size_t B = seqs.size();
  if (!isLoaded() || !isRewardReranker() || B == 0 || compStarts.size() != B || compLens.size() != B) return {};

  const int e = embd_, headSize = e / heads_;
  const float invSqrtHead = 1.0f / std::sqrt(static_cast<float>(headSize));
  const BidirectionalHead& head = *bidir_;

#if defined(_WIN32)
  const bool streamLayers = LayerStreamActive();
#endif
#if (!PK_KEEP_COMPOSITION_PAGES && (defined(__linux__) || defined(__APPLE__))) || defined(_WIN32)
  auto pageSize = []() -> size_t {
#if defined(_WIN32)
    static const size_t page = [] {
      SYSTEM_INFO info{};
      GetSystemInfo(&info);
      return static_cast<size_t>(info.dwPageSize);
    }();
    return page;
#else
    static const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    return page;
#endif
  };
  auto releaseRange = [&](size_t from, size_t to) {
    const size_t page = pageSize();
    const size_t alignedFrom = (from + page - 1) & ~(page - 1);
    const size_t alignedTo = std::min(to, file_.length()) & ~(page - 1);
    if (alignedFrom < alignedTo) pages_.release(alignedFrom, alignedTo - alignedFrom);
  };
  auto populateRange = [&](size_t from, size_t to) {
    const size_t page = pageSize();
    const size_t alignedFrom = from & ~(page - 1);
    const size_t clampedTo = std::min(to, file_.length());
    if (alignedFrom >= clampedTo) return;
#if defined(_WIN32)
    if (!streamLayers) return;
    WIN32_MEMORY_RANGE_ENTRY range{const_cast<char*>(file_.data()) + alignedFrom, clampedTo - alignedFrom};
    PrefetchVirtualMemory(GetCurrentProcess(), 1, &range, 0);
#elif !PK_KEEP_COMPOSITION_PAGES
    pages_.populate(alignedFrom, clampedTo - alignedFrom);
#endif
  };
  auto releaseMatrix = [&](const WeightMatrix& first, const WeightMatrix& last) {
#if defined(_WIN32)
    if (!streamLayers) return;
#endif
    releaseRange(weightByteRange(first).first, weightByteRange(last).second);
  };
  auto populateMatrix = [&](const WeightMatrix& first, const WeightMatrix& last) {
    populateRange(weightByteRange(first).first, weightByteRange(last).second);
  };
  struct PageReleaseGuard {
    const SentenceModel& model;
    bool active;
    ~PageReleaseGuard() {
      if (active) model.releasePages();
    }
  } pageGuard{
      *this,
#if defined(_WIN32)
      streamLayers
#else
      true
#endif
  };
#else
  [[maybe_unused]] auto releaseMatrix = [](const WeightMatrix&, const WeightMatrix&) {};
  [[maybe_unused]] auto populateMatrix = [](const WeightMatrix&, const WeightMatrix&) {};
#endif

  for (size_t b = 0; b < B; ++b) {
    const int len = static_cast<int>(std::min<size_t>(seqs[b].size(), static_cast<size_t>(context_)));
    if (len <= 0 || compStarts[b] < 0 || compLens[b] < 0) return {};
  }

  // Target row budget per reward mini-batch; a single sequence longer than this still runs alone in its own chunk.
  constexpr int kMaxRewardBatchRows = 128;

  Cache::Scratch localScratch;
  Cache::Scratch& buf = externalScratch ? *externalScratch : localScratch;
  buf.tokRow.resize(static_cast<size_t>(e));
  buf.posRow.resize(static_cast<size_t>(e));
  ScratchBuffer<float>& x = buf.x;
  ScratchBuffer<float>& a = buf.a;
  ScratchBuffer<float>& out = buf.out;
  ScratchBuffer<float>& hidden = buf.hidden;
  ScratchBuffer<float>& maskedA = buf.maskedA;
  ScratchBuffer<uint8_t> layerBuf(readStream_ ? maxMatrixQ4Bytes() : 0);
  std::vector<int8_t> rawTokR;
  std::vector<double> results(B, 0.0);

  for (size_t chunkStart = 0; chunkStart < B; ) {
    size_t chunkCount = 0;
    int totalRows = 0;
    while (chunkStart + chunkCount < B) {
      const int len = static_cast<int>(std::min<size_t>(seqs[chunkStart + chunkCount].size(), static_cast<size_t>(context_)));
      if (chunkCount > 0 && totalRows + len > kMaxRewardBatchRows) break;
      totalRows += len;
      ++chunkCount;
    }
    std::vector<int> seqStart(chunkCount), seqLen(chunkCount), rowSeq;
    rowSeq.reserve(static_cast<size_t>(totalRows));
    int rowOff = 0;
    for (size_t b = 0; b < chunkCount; ++b) {
      const int len = static_cast<int>(std::min<size_t>(seqs[chunkStart + b].size(), static_cast<size_t>(context_)));
      seqStart[b] = rowOff;
      seqLen[b] = len;
      for (int t = 0; t < len; ++t) rowSeq.push_back(static_cast<int>(b));
      rowOff += len;
    }

    const size_t workRows = std::max(static_cast<size_t>(totalRows), chunkCount);
    x.resize(static_cast<size_t>(totalRows) * e);
    a.resize(workRows * e);
    out.resize(workRows * e);
    hidden.resize(workRows * 4 * e);
    maskedA.resize(chunkCount * static_cast<size_t>(e));
    buf.headIn.resize(chunkCount * static_cast<size_t>(e));
    buf.headOut.resize(chunkCount * static_cast<size_t>(e));

    for (size_t b = 0; b < chunkCount; ++b) {
      const int s0 = seqStart[b], len = seqLen[b];
      for (int t = 0; t < len; ++t) {
        const uint32_t tok = seqs[chunkStart + b][t] < static_cast<uint32_t>(vocab_) ? seqs[chunkStart + b][t] : kUnknownToken;
        if (!dequantizeInt8RowAt(tokenEmbedding_, tok, buf.tokRow.data(), rawTokR)) return {};
        if (!readPosRow(head, t, buf.posRow.data())) return {};
        float* dst = x.data() + static_cast<size_t>(s0 + t) * e;
        for (int i = 0; i < e; ++i) dst[i] = buf.tokRow[i] + buf.posRow[i];
      }
    }
#if (!PK_KEEP_COMPOSITION_PAGES && (defined(__linux__) || defined(__APPLE__))) || defined(_WIN32)
    if (!readStream_) {
#if defined(_WIN32)
      if (streamLayers)
#endif
      pages_.release(0, weightByteRange(blocks_[0].attnW).first);
      populateMatrix(blocks_[0].attnW, blocks_[0].fcProjW);
    }
#endif

    float* qkv = hidden.data();
    float* attended = a.data();

#if PK_USE_APPLE_ACCELERATE
    const size_t tileFloats =
        std::max(static_cast<size_t>(4) * e, std::min(static_cast<size_t>(4) * e * e, kAccelerateTileFloats));
    buf.widened.resize(tileFloats);
    buf.weights.resize(static_cast<size_t>(context_));
    for (int r = 0; r < totalRows; ++r) {
      float* xr = x.data() + static_cast<size_t>(r) * e;
      LayerNormRow(xr, e, head.embLnW.data(), head.embLnB.data(), xr, 1e-12f);
    }
    auto applyGelu = [&](float* values, size_t count) {
      for (size_t off = 0; off < count; off += buf.widened.size()) {
        const int hCount = static_cast<int>(std::min(buf.widened.size(), count - off));
        float* slice = values + off;
        for (int i = 0; i < hCount; ++i) {
          const float v = slice[i];
          buf.widened[i] = kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v);
        }
        vvtanhf(buf.widened.data(), buf.widened.data(), &hCount);
        for (int i = 0; i < hCount; ++i) slice[i] *= 0.5f * (1.0f + buf.widened[i]);
      }
    };
    WeightMatrix matView;
    WeightMatrix headWView;
    for (int l = 0; l < layers_; ++l) {
      if (cancel) {
        if (cancel->isStale()) throw Cancelled{};
        if (cancel->isBidirExpired()) throw BidirTimeout{};
      }
      const Layer& layer = blocks_[l];
      if (readStream_ && !loadQ4Matrix(layer.attnW, layerBuf, matView)) return {};
      matMul(x.data(), totalRows, readStream_ ? matView : layer.attnW, layer.attnB, qkv, &buf.widened);
      for (int r = 0; r < totalRows; ++r) {
        const int b = rowSeq[r], s0 = seqStart[b], len = seqLen[b];
        for (int h = 0; h < heads_; ++h) {
          const float* qh = qkv + static_cast<size_t>(r) * 3 * e + static_cast<size_t>(h) * headSize;
          float most = -std::numeric_limits<float>::infinity();
          for (int k = 0; k < len; ++k) {
            const float* kh = qkv + static_cast<size_t>(s0 + k) * 3 * e + e + static_cast<size_t>(h) * headSize;
            float sc = DotProduct(qh, kh, headSize) * invSqrtHead;
            buf.weights[k] = sc;
            most = std::max(most, sc);
          }
          float sum = 0.0f;
          for (int k = 0; k < len; ++k) sum += buf.weights[k] = std::exp(buf.weights[k] - most);
          const float invSum = 1.0f / sum;
          float* o = attended + static_cast<size_t>(r) * e + static_cast<size_t>(h) * headSize;
          std::fill(o, o + headSize, 0.0f);
          for (int k = 0; k < len; ++k) {
            const float* vh = qkv + static_cast<size_t>(s0 + k) * 3 * e + 2 * e + static_cast<size_t>(h) * headSize;
            AddScaled(o, vh, buf.weights[k] * invSum, headSize);
          }
        }
      }
      if (readStream_ && !loadQ4Matrix(layer.projW, layerBuf, matView)) return {};
      matMul(attended, totalRows, readStream_ ? matView : layer.projW, layer.projB, out.data(), &buf.widened);
      for (int r = 0; r < totalRows; ++r) {
        float* xr = x.data() + static_cast<size_t>(r) * e;
        const float* orow = out.data() + static_cast<size_t>(r) * e;
        for (int i = 0; i < e; ++i) xr[i] += orow[i];
        LayerNormRow(xr, e, layer.ln1w.data(), layer.ln1b.data(), xr, 1e-12f);
      }
      if (readStream_ && !loadQ4Matrix(layer.fcW, layerBuf, matView)) return {};
      matMul(x.data(), totalRows, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), &buf.widened);
      applyGelu(hidden.data(), static_cast<size_t>(totalRows) * 4 * e);
      if (readStream_ && !loadQ4Matrix(layer.fcProjW, layerBuf, matView)) return {};
      matMul(hidden.data(), totalRows, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), &buf.widened);
      for (int r = 0; r < totalRows; ++r) {
        float* xr = x.data() + static_cast<size_t>(r) * e;
        const float* orow = out.data() + static_cast<size_t>(r) * e;
        for (int i = 0; i < e; ++i) xr[i] += orow[i];
        LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), xr, 1e-12f);
      }
      if (!readStream_) releaseMatrix(layer.attnW, layer.fcProjW);
    }
    for (size_t b = 0; b < chunkCount; ++b) {
      std::copy_n(x.data() + static_cast<size_t>(seqStart[b]) * e, e, buf.headIn.data() + b * static_cast<size_t>(e));
    }
    if (readStream_ && !loadQ4Matrix(head.headW, layerBuf, headWView)) return {};
    matMul(buf.headIn.data(), static_cast<int>(chunkCount), readStream_ ? headWView : head.headW, head.headB,
           buf.headOut.data(), &buf.widened);
    applyGelu(buf.headOut.data(), chunkCount * static_cast<size_t>(e));
    for (size_t b = 0; b < chunkCount; ++b) {
      LayerNormRow(buf.headOut.data() + b * static_cast<size_t>(e), e, head.headLnW.data(), head.headLnB.data(),
                   maskedA.data() + b * static_cast<size_t>(e), 1e-12f);
    }
#else
    const int maxPool = std::min(Pool::Shared().maxThreads(), cancel ? kWideThreads : kDefaultThreads);
    const int chunks = totalRows <= 1 ? 1 : maxPool;
    const int colAlign = 32;
    constexpr int kStagesPerLayer = 8;
    BurstStages stages(1 + layers_ * kStagesPerLayer + 2);
    std::atomic<bool> stale{false}, timedOut{false}, ioFailed{false};
    std::vector<float>& headInBatch = buf.headIn;
    std::vector<float>& headOutBatch = buf.headOut;
    WeightMatrix matView;
    WeightMatrix headWView;

    Pool::Shared().runBurst(chunks, [&] {
      int stage = 0;
      std::vector<float> localWeights(static_cast<size_t>(context_));

      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && readStream_ && !loadQ4Matrix(blocks_[0].attnW, layerBuf, matView)) {
          ioFailed.store(true, std::memory_order_release);
        }
        const auto [rFrom, rTo] = ThreadRange(totalRows, c, chunks, 1);
        for (int r = rFrom; r < rTo; ++r) {
          float* xr = x.data() + static_cast<size_t>(r) * e;
          float* ar = a.data() + static_cast<size_t>(r) * e;
          LayerNormRow(xr, e, head.embLnW.data(), head.embLnB.data(), xr, 1e-12f);
          std::copy_n(xr, e, ar);
          scaleInput(ar, blocks_[0].attnW, 0, e);
        }
      });
      if (ioFailed.load(std::memory_order_acquire)) return;

      for (int l = 0; l < layers_; ++l) {
        const Layer& layer = blocks_[l];
        const bool last = l + 1 == layers_;

        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(3 * e, c, chunks, colAlign);
          matMulColsRange(a.data(), totalRows, e, 3 * e, readStream_ ? matView : layer.attnW, layer.attnB, qkv, from, to);
        });

        stages.run(stage++, chunks, [&](int c) {
          if (c == 0 && readStream_ && !loadQ4Matrix(layer.projW, layerBuf, matView)) {
            ioFailed.store(true, std::memory_order_release);
          }
          const auto [from, to] = ThreadRange(totalRows * heads_, c, chunks, 1);
          for (int item = from; item < to; ++item) {
            const int r = item / heads_;
            const int h = item % heads_;
            const int b = rowSeq[r], s0 = seqStart[b], len = seqLen[b];
            const float* qh = qkv + static_cast<size_t>(r) * 3 * e + static_cast<size_t>(h) * headSize;
            float most = -std::numeric_limits<float>::infinity();
            for (int k = 0; k < len; ++k) {
              const float* kh = qkv + static_cast<size_t>(s0 + k) * 3 * e + e + static_cast<size_t>(h) * headSize;
              float sc = DotProduct(qh, kh, headSize) * invSqrtHead;
              localWeights[k] = sc;
              most = std::max(most, sc);
            }
            float sum = 0.0f;
            for (int k = 0; k < len; ++k) sum += localWeights[k] = std::exp(localWeights[k] - most);
            const float invSum = 1.0f / sum;
            float* o = attended + static_cast<size_t>(r) * e + static_cast<size_t>(h) * headSize;
            std::fill(o, o + headSize, 0.0f);
            for (int k = 0; k < len; ++k) {
              const float* vh = qkv + static_cast<size_t>(s0 + k) * 3 * e + 2 * e + static_cast<size_t>(h) * headSize;
              AddScaled(o, vh, localWeights[k] * invSum, headSize);
            }
            scaleInput(attended + static_cast<size_t>(r) * e, layer.projW, h * headSize, (h + 1) * headSize);
          }
        });
        if (ioFailed.load(std::memory_order_acquire)) return;

        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
          matMulColsRange(attended, totalRows, e, e, readStream_ ? matView : layer.projW, layer.projB, out.data(), from, to);
        });

        stages.run(stage++, chunks, [&](int c) {
          if (c == 0 && readStream_ && !loadQ4Matrix(layer.fcW, layerBuf, matView)) {
            ioFailed.store(true, std::memory_order_release);
          }
          const auto [rFrom, rTo] = ThreadRange(totalRows, c, chunks, 1);
          for (int r = rFrom; r < rTo; ++r) {
            float* xr = x.data() + static_cast<size_t>(r) * e;
            float* ar = a.data() + static_cast<size_t>(r) * e;
            const float* orow = out.data() + static_cast<size_t>(r) * e;
            for (int i = 0; i < e; ++i) xr[i] += orow[i];
            LayerNormRow(xr, e, layer.ln1w.data(), layer.ln1b.data(), xr, 1e-12f);
            std::copy_n(xr, e, ar);
            scaleInput(ar, layer.fcW, 0, e);
          }
        });
        if (ioFailed.load(std::memory_order_acquire)) return;

        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(4 * e, c, chunks, colAlign);
          matMulColsRange(a.data(), totalRows, e, 4 * e, readStream_ ? matView : layer.fcW, layer.fcB, hidden.data(), from, to);
          if (from < to) {
            for (int r = 0; r < totalRows; ++r) {
              float* row = hidden.data() + static_cast<size_t>(r) * 4 * e;
              GeluRange(row + from, to - from);
              scaleInput(row, layer.fcProjW, from, to);
            }
          }
        });

        stages.run(stage++, chunks, [&](int c) {
          if (c == 0 && readStream_ && !loadQ4Matrix(layer.fcProjW, layerBuf, matView)) {
            ioFailed.store(true, std::memory_order_release);
          }
        });
        if (ioFailed.load(std::memory_order_acquire)) return;

        stages.run(stage++, chunks, [&](int c) {
          const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
          matMulColsRange(hidden.data(), totalRows, 4 * e, e, readStream_ ? matView : layer.fcProjW, layer.fcProjB, out.data(), from, to);
        });

        stages.run(stage++, chunks, [&](int c) {
          const auto [rFrom, rTo] = ThreadRange(totalRows, c, chunks, 1);
          for (int r = rFrom; r < rTo; ++r) {
            float* xr = x.data() + static_cast<size_t>(r) * e;
            const float* orow = out.data() + static_cast<size_t>(r) * e;
            for (int i = 0; i < e; ++i) xr[i] += orow[i];
            LayerNormRow(xr, e, layer.ln2w.data(), layer.ln2b.data(), xr, 1e-12f);
            if (!last) {
              float* ar = a.data() + static_cast<size_t>(r) * e;
              std::copy_n(xr, e, ar);
              scaleInput(ar, blocks_[l + 1].attnW, 0, e);
            } else {
              const int b = rowSeq[r];
              if (r == seqStart[b]) {
                float* hi = headInBatch.data() + static_cast<size_t>(b) * e;
                std::copy_n(xr, e, hi);
                scaleInput(hi, head.headW, 0, e);
              }
            }
          }
          if (c == 0) {
            if (readStream_) {
              if (!last) {
                if (!loadQ4Matrix(blocks_[l + 1].attnW, layerBuf, matView)) ioFailed.store(true, std::memory_order_release);
              } else {
                if (!loadQ4Matrix(head.headW, layerBuf, headWView)) ioFailed.store(true, std::memory_order_release);
              }
            } else {
              releaseMatrix(layer.attnW, layer.fcProjW);
              if (!last) {
                populateMatrix(blocks_[l + 1].attnW, blocks_[l + 1].fcProjW);
              } else {
                populateMatrix(head.headW, head.headW);
              }
            }
            if (cancel) {
              if (cancel->isStale()) stale.store(true, std::memory_order_release);
              else if (cancel->isBidirExpired()) timedOut.store(true, std::memory_order_release);
            }
          }
        });
        if (stale.load(std::memory_order_acquire) || timedOut.load(std::memory_order_acquire) ||
            ioFailed.load(std::memory_order_acquire)) {
          return;
        }
      }

      stages.run(stage++, chunks, [&](int c) {
        const auto [from, to] = ThreadRange(e, c, chunks, colAlign);
        matMulColsRange(headInBatch.data(), static_cast<int>(chunkCount), e, e, readStream_ ? headWView : head.headW,
                        head.headB, headOutBatch.data(), from, to);
      });
      stages.run(stage++, chunks, [&](int c) {
        if (c == 0 && !readStream_) releaseMatrix(head.headW, head.headW);
        const auto [bFrom, bTo] = ThreadRange(static_cast<int>(chunkCount), c, chunks, 1);
        for (int b = bFrom; b < bTo; ++b) {
          float* ho = headOutBatch.data() + static_cast<size_t>(b) * e;
          GeluRange(ho, e);
          LayerNormRow(ho, e, head.headLnW.data(), head.headLnB.data(), maskedA.data() + static_cast<size_t>(b) * e,
                       1e-12f);
        }
      });
    });
    if (stale.load(std::memory_order_acquire)) throw Cancelled{};
    if (timedOut.load(std::memory_order_acquire)) throw BidirTimeout{};
    if (ioFailed.load(std::memory_order_acquire)) return {};
#endif

    for (size_t b = 0; b < chunkCount; ++b) {
      const float* clsH = maskedA.data() + b * static_cast<size_t>(e);
      const double rSeq = static_cast<double>(DotProduct(clsH, head.clsProjW.data(), e)) + static_cast<double>(head.clsProjB);
      const int cs = compStarts[chunkStart + b];
      const int cl = std::min(compLens[chunkStart + b], std::max(0, seqLen[b] - cs));
      double rTokSum = 0.0;
      for (int j = 0; j < cl; ++j) {
        const float* hj = x.data() + static_cast<size_t>(seqStart[b] + cs + j) * e;
        rTokSum += static_cast<double>(DotProduct(hj, head.rtdProjW.data(), e)) + static_cast<double>(head.rtdProjB);
      }
      results[chunkStart + b] = rSeq + rTokSum / std::sqrt(static_cast<double>(std::max(1, cl)));
    }
    chunkStart += chunkCount;
  }
  return results;
}

}  // namespace ProjectKey
