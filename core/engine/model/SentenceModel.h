// A small character-level GPT-2 (tools/lm-trainer) that scores whole sentences, so the
// composer can rerank its best paths by how the sentence reads as a whole rather than by the
// two words before each word. Supports FP16 (PKSM0001), per-row symmetric INT8 (PKSM0002),
// and Group-32 symmetric INT4 (PKSM0003) read-only memory-mapped weights, with Apple Accelerate
// on macOS/iOS and a multithreaded blocked SIMD-friendly path elsewhere.
#pragma once

#include "common/ScratchBuffer.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/FileReads.h"
#include "common/Sha256.h"
#include "MemoryMappedFile.h"

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

namespace ProjectKey {

// A rerank run in the background (RefineCoordinator) goes stale once a newer one starts: the model then stops it
// before its next batch, or after any layer, by throwing Cancelled.
struct CancelToken {
  const std::atomic<uint64_t>* active = nullptr;
  uint64_t generation = 0;
  void* owner = nullptr;
  void (*checkpoint)(void*, uint64_t) = nullptr;
  const std::atomic<int64_t>* bidirDeadlineNs = nullptr;
  int64_t bidirReserveNs = 0;  // extra headroom reserved ahead of bidirDeadlineNs (e.g. for downstream U16)
  bool isStale() const { return active && active->load(std::memory_order_acquire) != generation; }
  bool isBidirExpired() const {
    if (!bidirDeadlineNs) return false;
    const int64_t limitNs = bidirDeadlineNs->load(std::memory_order_acquire);
    if (limitNs <= 0) return false;
    const auto nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    return static_cast<int64_t>(nowNs) + bidirReserveNs >= limitNs;
  }
};
struct Cancelled {};
struct BidirTimeout {};

#ifdef _WIN32
// Whether sentence models (causal and bidirectional) stream layer pages on Windows (see
// SentenceModel::run / scoreMaskedQueries); off by default now that the compact dual-Q4
// models stay resident during active typing (~109–114 MiB PeakWS, as on macOS desktop,
// released when idle via ReleaseModelPages). PROJECTKEY_LAYER_STREAM=1 enables streaming for
// both models (~35–37 MiB PeakWS); PROJECTKEY_LAYER_STREAM=0 explicitly disables streaming.
bool LayerStreamActive();
#endif

class SentenceModel {
 public:
  SentenceModel() = default;
  SentenceModel(const SentenceModel&) = delete;
  SentenceModel& operator=(const SentenceModel&) = delete;

  // File layout: tools/lm-trainer/export.py (PKSM0001 FP16, PKSM0002 per-row INT8,
  // PKSM0003 Group-32 INT4), plus bidirectional masked LM weights (PKBM0001 INT8,
  // PKBM0002 Group-32 INT4).
  static constexpr uint32_t kFlagSelfNormalized = 1u << 1;
  static constexpr uint32_t kFlagBidirectional = 1u << 2;
  // [CLS] and [SEP], which tools/lm-trainer/prepare.py puts around each sentence, [UNK] for rare characters,
  // and [MASK] for bidirectional masked scoring.
  static constexpr uint32_t kStartToken = 2, kEndToken = 3, kUnknownToken = 1, kMaskToken = 4;

  bool load(const std::string& path);
  bool isLoaded() const { return layers_ > 0; }
  bool isCausal() const { return layers_ > 0 && bidir_ == nullptr; }
  bool isBidirectional() const { return bidir_ != nullptr && !bidir_->outB.empty(); }
  bool isRewardReranker() const { return bidir_ != nullptr && !bidir_->clsProjW.empty(); }
  bool isReadStreaming() const { return readStream_; }
  bool isShanjie() const { return isShanjie_; }
  uint32_t sepToken() const { return sepToken_; }
  bool hasEndToken() const { return endToken_ != UINT32_MAX; }
  int shanjieLeftLen() const { return shanjieLeftLen_; }
  int shanjieBoundaryK() const { return shanjieBoundaryK_; }
  double shanjieAlpha() const { return shanjieAlpha_; }
  double shanjieTau() const { return shanjieTau_; }
  double shanjieDelta() const { return shanjieDelta_; }
  bool matchesShanjieLm(const Sha256::Digest& ngSha, const std::optional<Sha256::Digest>& knSha) const;
  bool hasPhoneticEmbeddings() const { return isBidirectional() && (bidir_->zyEmbW.int8 != nullptr || bidir_->zyEmbW.rows > 0); }
  uint32_t zhuyinId(std::string_view zy) const;
  int context() const { return context_; }
  uint32_t formatVersion() const { return formatVersion_; }
  uint32_t flags() const { return flags_; }
  // Advises the OS to drop read-only mapped weight pages between compositions.
  void releasePages() const;
  // The same as a composition ends, except on Windows, which keeps them for the next one: mapping them back took most
  // of a sentence's first passes. They go once typing pauses (ReleaseModelPages).
  void releaseComposedPages() const;
  // Called on each thread of the pool the matrix products share, as it starts, so that a platform can
  // schedule them like the thread that waits on them. Set it before the first call to a model.
  // Background batches can use eight physical cores when available.
  static void SetWorkerStart(void (*start)(), bool wideBatches = false);

  std::optional<uint32_t> tokenId(uint32_t codePoint) const;
  // Token ids for Han characters, or nullopt when one is outside the vocabulary.
  std::optional<std::vector<uint32_t>> encode(const std::vector<uint32_t>& codePoints) const;

  // Per calling thread, for replay tools. A batch can contain many new prefixes.
  struct InferenceStats {
    size_t batches = 0, prefixes = 0;
  };
  static InferenceStats& inferenceStats() {
    static thread_local InferenceStats stats;
    return stats;
  }

  struct Node {
    uint32_t slot = UINT32_MAX;       // index into Cache's key/value/output slabs
    float logSum = std::numeric_limits<float>::quiet_NaN();  // log of softmax normalizer (NaN when skipped on prefix)
    const Node* parent = nullptr;
    int position = 0;
    unsigned used = 0;  // the call that last read it
    bool ephemeral = false;  // speculative branch (proposals/following): evicted before persistent prefixes
  };
  // Prefix of token ids -> its last position's state. Before a batch would take it past
  // kCacheSize + 32 nodes, the ones no sentence the call has still to read needs go, the
  // longest unread first, only until there is room (log10Probabilities).
  struct Cache {
    struct Scratch {
      ScratchBuffer<float> x, a, out, hidden;
      std::vector<float> weights, tokRow;
      std::vector<int8_t> rawTok;
      ScratchBuffer<float> all, widened, maskedA;
      std::vector<float> posRow, headIn, headOut;
      void releaseBuffers() {
        ScratchBuffer<float>().swap(x);
        ScratchBuffer<float>().swap(a);
        ScratchBuffer<float>().swap(out);
        ScratchBuffer<float>().swap(hidden);
        ScratchBuffer<float>().swap(maskedA);
        ScratchBuffer<float>().swap(all);
        ScratchBuffer<float>().swap(widened);
      }
      void releaseAll() {
        releaseBuffers();
        std::vector<float>().swap(weights);
        std::vector<float>().swap(tokRow);
        std::vector<int8_t>().swap(rawTok);
        std::vector<float>().swap(posRow);
        std::vector<float>().swap(headIn);
        std::vector<float>().swap(headOut);
      }
    };
    std::unordered_map<std::u32string, Node> nodes;
    // Per-node KV and output storage in contiguous ScratchBuffers so macOS/Windows/Linux return them on clear().
    // Keys and Values both use symmetric per-head INT8 (4x smaller than float32, ~1e-3 logit diff).
    ScratchBuffer<int8_t> keySlab;       // slot * layers * embd
    ScratchBuffer<float> keyScaleSlab;   // slot * layers * heads
    ScratchBuffer<int8_t> valueSlab;     // slot * layers * embd
    ScratchBuffer<float> valueScaleSlab; // slot * layers * heads
    ScratchBuffer<float> outputSlab;     // slot * embd, final hidden state predicting next token
    std::vector<uint32_t> freeSlots;
    uint32_t slotCount = 0;
    Scratch scratch;
    unsigned call = 0;
    size_t computed = 0;  // nodes run, for measurements
    const CancelToken* cancel = nullptr;  // while a background rerank reads through the cache
    void clear() {
      nodes.clear();
      ScratchBuffer<int8_t>().swap(keySlab);
      ScratchBuffer<float>().swap(keyScaleSlab);
      ScratchBuffer<int8_t>().swap(valueSlab);
      ScratchBuffer<float>().swap(valueScaleSlab);
      ScratchBuffer<float>().swap(outputSlab);
      scratch.releaseAll();
      freeSlots.clear();
      slotCount = 0;
    }
  };
  // With kSentencePaths = 24, a typed sentence reaches 150-240 prefixes: 256 avoids mid-sentence
  // cache thrashing on desktop (~4.75 MiB more 12L causal KV slab vs 128); iOS keeps 64 for
  // extension limits.
#if defined(__APPLE__) && TARGET_OS_IOS
  static constexpr size_t kCacheSize = 64;   // ~1.7 MiB of cached prefixes to fit iOS extension memory limits
#else
  static constexpr size_t kCacheSize = 256;
#endif

  // log10 P(sentence[prefixSkip..], then its end | sentence[0..prefixSkip-1]) for each encoded sentence.
  // Skipping the shared left-context prefix avoids projecting prefix tokens over the full vocabulary.
  // Set `ephemeral` for speculative branches (proposals / candidate re-ranking) so they are evicted first.
  std::vector<double> log10Probabilities(const std::vector<std::vector<uint32_t>>& sentences, Cache& cache,
                                         bool ephemeral = false, size_t prefixSkip = 0) const;
  // log10 P(token | the sentence's first `length` tokens), from what log10Probabilities left in the cache
  // for that sentence: one dot product, so the composer can ask of every character a syllable could be.
  // The sentence is read again when the cache no longer has it; NaN past the model's context.
  double log10Next(const std::vector<uint32_t>& sentence, size_t length, uint32_t token, Cache& cache) const;

  // Score only edges at index >= `prefixSkip` whose parent is cached. With a normalized softmax the
  // remaining conditional probabilities cannot increase this log score.
  double cachedLog10Bound(const std::vector<uint32_t>& sentence, Cache& cache, size_t prefixSkip = 0) const;

  // Bidirectional masked LM scoring (PKBM0001/PKBM0002): for each masked sequence seqs[i] wrapped with
  // kStartToken ... kMaskToken at maskPos[i] ... kEndToken, returns log10 P(tok | seqs[i]) for each tok in
  // targetTokens[i]. Set normalize=false when all targets come from one masked sequence and only relative scores
  // matter, skipping the full-vocabulary softmax.
  std::vector<std::vector<double>> scoreMaskedQueries(
      const std::vector<std::vector<uint32_t>>& seqs,
      const std::vector<int>& maskPos,
      const std::vector<std::vector<uint32_t>>& targetTokens,
      const CancelToken* cancel = nullptr,
      bool normalize = true,
      Cache::Scratch* scratch = nullptr) const;

  // Phonetic-conditioned bidirectional scoring (PKBM0003): runs a single sequence `seq` with per-position
  // Zhuyin embedding IDs `zyIds` (0 = none), projects positions [compStart, compStart + candTokens.size()),
  // and returns reading-constrained log10 probabilities over each position's unique `candTokens[j]`.
  std::vector<std::vector<double>> scorePhoneticSequence(
      const std::vector<uint32_t>& seq,
      const std::vector<uint32_t>& zyIds,
      int compStart,
      const std::vector<std::vector<uint32_t>>& candTokens,
      const CancelToken* cancel = nullptr,
      Cache::Scratch* scratch = nullptr) const;

  // Batched phonetic-conditioned bidirectional scoring (PKBM0003): runs multiple sequences `seqs` sharing
  // per-position Zhuyin IDs `zyIds` in a single weight pass, projects each query `(querySeqIdx[q], queryPos[q])`,
  // and returns reading-constrained log10 probabilities over `queryTargets[q]`.
  std::vector<std::vector<double>> scorePhoneticQueries(
      const std::vector<std::vector<uint32_t>>& seqs,
      const std::vector<uint32_t>& zyIds,
      const std::vector<int>& querySeqIdx,
      const std::vector<int>& queryPos,
      const std::vector<std::vector<uint32_t>>& queryTargets,
      const CancelToken* cancel = nullptr,
      Cache::Scratch* scratch = nullptr) const;

  // Full-sentence discriminative reward scoring (PKRR0001: ELECTRA-RTD + ListNet):
  // batches unmasked sequences [CLS] ctx [SEP] cand [SEP] and returns r_seq + sum_j(r_tok[j]) / sqrt(compLen).
  std::vector<double> scoreSequenceRewards(
      const std::vector<std::vector<uint32_t>>& seqs,
      const std::vector<int>& compStarts,
      const std::vector<int>& compLens,
      const CancelToken* cancel = nullptr,
      Cache::Scratch* scratch = nullptr) const;

 private:
  double cachedNext(const Node& node, uint32_t token, Cache& cache) const;
  struct WeightMatrix {
    int rows = 0;
    int cols = 0;
    const float* fp32 = nullptr;      // SJTL wtype==0 read-only mmap pointer
    const uint16_t* fp16 = nullptr;   // PKSM0001 read-only mmap pointer
    const int8_t* int8 = nullptr;     // PKSM0002 / PKBM0001 / SJTL wtype==1 read-only mmap pointer
    const uint8_t* q4 = nullptr;      // PKSM0003 / PKBM0002 Group-32 INT4 (18 bytes per 32 cols) read-only mmap pointer
    uint64_t fileOffset = 0;          // byte offset in model file for zero-mmap FileReads::readRange streaming
    bool isQ4 = false;
    std::vector<float> scales;        // per-row scale for int8 (length = rows)
  };

  struct Layer {
    std::vector<float> ln1w, ln1b, attnB, projB, ln2w, ln2b, fcB, fcProjB;
    WeightMatrix attnW, projW, fcW, fcProjW;
  };

  struct BidirectionalHead {
    const uint8_t* posEmbBytes = nullptr;  // read-only mmap pointer to float32[context * embd]
    uint64_t posEmbOffset = 0;             // byte offset for zero-mmap FileReads::readRange streaming
    std::vector<float> embLnW, embLnB;
    WeightMatrix headW;
    std::vector<float> headB, headLnW, headLnB, outB;
    WeightMatrix zyEmbW;  // PKBM0003 optional INT8 [numZy x embd]
    std::unordered_map<std::string, uint32_t> zyToId;
    std::vector<float> clsProjW, rtdProjW;  // PKRR0001 discriminative sequence + ELECTRA-RTD heads
    float clsProjB = 0.0f, rtdProjB = 0.0f;
  };

  bool loadFp16(const uint8_t* base, size_t size);
  bool loadQuantized(const uint8_t* base, size_t size, bool q4);
  bool loadSjtl(const uint8_t* base, size_t size);
  bool loadPkbm(const uint8_t* base, size_t size, bool q4, bool hasPhonetic = false, bool isReward = false);
  static void matMulColsRange(const float* x, int rows, int in, int out, const WeightMatrix& weight,
                              const std::vector<float>& bias, float* y, int from, int to);
  // False when the cache's CancelToken went stale part way or a streaming read failed.
  bool run(Node* const* nodes, const uint32_t* tokens, int rows, Cache& cache,
           const uint8_t* needSoftmax = nullptr) const;
  bool shouldSkipSoftmax() const;
  bool fillLogSum(Node& node, Cache& cache) const;
  size_t cacheLimit(const Cache& cache) const;
  size_t batchRowLimit(const Cache& cache) const;
  void assignSlots(Node* const* nodes, int rows, Cache& cache) const;
  // The cache's [CLS] node, copied from what load() read: every composition starts there.
  Node& root(Cache& cache) const;
  bool computeRoot();
  std::pair<size_t, size_t> weightByteRange(const WeightMatrix& w) const;
  bool dequantizeInt8RowAt(const WeightMatrix& w, uint32_t row, float* dst, std::vector<int8_t>& raw) const;
  bool readPosRow(const BidirectionalHead& head, int pos, float* dst) const;
  bool loadQ4Matrix(const WeightMatrix& src, ScratchBuffer<uint8_t>& buf, WeightMatrix& view) const;
  size_t maxMatrixQ4Bytes() const;
  // Readies input[begin..end) for the column kernels to multiply by `w`: once for each input, where it is produced.
  static void scaleInput(float* input, const WeightMatrix& w, int begin, int end);
  void matMul(const float* x, int rows, const WeightMatrix& weight, const std::vector<float>& bias, float* y,
              ScratchBuffer<float>* scratch) const;
  void matMulTransposedSlice(const float* x, int rows, const WeightMatrix& weight, int fromRow, int countRows, float* y,
                             ScratchBuffer<float>* scratch) const;

  McBopomofo::MemoryMappedFile file_;
  FileReads pages_;  // FileReads::readRange for zero-mmap streaming, and FileReads::release for mmap fallback
  bool readStream_ = false;
  size_t fileLength_ = 0;
  int vocab_ = 0, layers_ = 0, heads_ = 0, embd_ = 0, context_ = 0;
  uint32_t formatVersion_ = 0;
  uint32_t flags_ = 0;
  float selfNormLogZ_ = 0.0f;
  uint32_t sepToken_ = kEndToken;
  uint32_t endToken_ = kEndToken;
  bool isShanjie_ = false;
  int shanjieLeftLen_ = 0;
  int shanjieBoundaryK_ = 0;
  double shanjieAlpha_ = 1.4;
  double shanjieTau_ = 3.0;
  double shanjieDelta_ = 0.0;
  Sha256::Digest shanjieNgSha_{};
  std::optional<Sha256::Digest> shanjieKnSha_;
  void indexTokens(const std::vector<uint32_t>& codePoints);
  std::vector<uint16_t> hanIds_;  // U+4E00 to U+9FFF, UINT16_MAX means absent
  std::vector<std::pair<uint32_t, uint32_t>> ids_;  // sorted (code point, token id)
  WeightMatrix tokenEmbedding_;
  std::vector<float> positionEmbedding_, lnfW_, lnfB_;
  std::vector<Layer> blocks_;
  std::unique_ptr<BidirectionalHead> bidir_;
  std::vector<int8_t> rootKeys_, rootValues_;
  std::vector<float> rootKeyScales_, rootValueScales_, rootOutput_;
  float rootLogSum_ = 0;

};

}  // namespace ProjectKey
