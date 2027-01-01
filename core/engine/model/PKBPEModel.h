// Pure native C++20 subword causal LM reranker (`PKBP0001`: GQA + RoPE + RMSNorm + SwiGLU + Group-32 Q4_0).
// Streams each layer (~3.38 MiB) and lm_head slice (~3.0 MiB) directly via FileReads::readRange (pread/ReadFile)
// with zero mmap working-set footprint across Linux, Windows, and macOS.
#pragma once

#include "common/FileReads.h"
#include "model/SentenceModel.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ProjectKey {

class PKBPEModel {
 public:
  PKBPEModel() = default;
  PKBPEModel(const PKBPEModel&) = delete;
  PKBPEModel& operator=(const PKBPEModel&) = delete;

  bool load(const std::string& path);
  bool isLoaded() const { return layers_ > 0; }
  bool hasRewardHead() const { return (flags_ & 2u) != 0 && rwHidden_ > 0; }

  // Encode UTF-8 text into tw32k BPE token IDs (without leading BOS).
  std::vector<uint32_t> encode(std::string_view utf8) const;

  struct DualScores {
    std::vector<double> lm;
    std::vector<double> reward;
  };

  // Score candidate strings given optional left context `beforeUtf8`.
  // Returns candidate log10 probabilities up to a shared-prefix constant (pairwise differences are exact),
  // using shared-prefix KV caching and per-layer streaming.
  std::vector<double> scoreCandidates(std::string_view beforeUtf8,
                                      const std::vector<std::string>& candidates,
                                      const CancelToken* cancel = nullptr) const;

  // Dual-head scoring (PKBP0002): returns both subword causal log10P (`lm`) and discriminative
  // sequence+token reward (`reward`, empty if model has no reward head) in a single forward pass.
  DualScores scoreCandidatesDual(std::string_view beforeUtf8,
                                 const std::vector<std::string>& candidates,
                                 const CancelToken* cancel = nullptr) const;

 private:
  FileReads file_;
  int vocab_ = 0, layers_ = 0, heads_ = 0, kvHeads_ = 0, embd_ = 0, ffnDim_ = 0, maxLen_ = 0;
  uint32_t flags_ = 0;
  float ropeTheta_ = 10000.0f;

  // Embedded BPE tokenizer (tw32k) stored in compact flat arrays (~0.95 MiB vs ~7 MiB hash maps).
  struct VocabEntry {
    uint32_t off;
    uint16_t len;
    uint16_t pad;
    uint32_t id;
  };
  struct MergeEntry {
    uint64_t key;
    uint32_t rank;
    uint32_t outId;
  };
  std::string pieceArena_;
  std::vector<VocabEntry> vocabSorted_;
  std::vector<MergeEntry> mergeSorted_;
  uint32_t byteTokIds_[256]{};
  uint32_t bosId_ = 2, unkId_ = 3;

  uint32_t findVocab(std::string_view piece) const;
  const MergeEntry* findMerge(uint64_t key) const;

  // File offsets for zero-mmap streaming
  uint64_t embedDataOffset_ = 0;
  std::vector<float> embedScales_;   // [vocab_] for INT8 embed (empty if Q4 embed)
  std::vector<uint64_t> layerOffsets_;  // [layers_ + 1]
  std::vector<float> normF_;
  std::vector<float> ropeCos_, ropeSin_;  // [maxLen_ * (headDim/2)]
  std::vector<float> zeroBias_;           // [max(2*ffnDim, embd + 2*kvDim)]

  // Optional PKBP0002 Dual-Head Discriminative Reward Head (fc1W streamed from disk via rewardFc1Offset_).
  int rwHidden_ = 0;
  uint64_t rewardFc1Offset_ = 0;
  std::vector<float> rwFc1B_, rwFc2W_, rwTokW_;
  float rwFc2B_ = 0.0f, rwTokB_ = 0.0f;
};

}  // namespace ProjectKey
