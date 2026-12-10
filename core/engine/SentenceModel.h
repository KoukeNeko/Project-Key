// A small character-level GPT-2 (tools/lm-trainer) that scores whole sentences, so the
// composer can rerank its best paths by how the sentence reads as a whole rather than by the
// two words before each word. Supports both FP16 (PKSM0001) and per-row symmetric INT8
// (PKSM0002) read-only memory-mapped weights, with Apple Accelerate
// on macOS/iOS and a multithreaded blocked SIMD-friendly path elsewhere.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "FileReads.h"
#include "MemoryMappedFile.h"

namespace ProjectKey {

class SentenceModel {
 public:
  SentenceModel() = default;
  SentenceModel(const SentenceModel&) = delete;
  SentenceModel& operator=(const SentenceModel&) = delete;

  // File layout: tools/lm-trainer/export.py (PKSM0001 FP16 or PKSM0002 per-row INT8).
  static constexpr uint32_t kFlagSelfNormalized = 1u << 1;
  // [CLS] and [SEP], which tools/lm-trainer/prepare.py puts around each sentence, and [UNK], which it writes for rare characters.
  static constexpr uint32_t kStartToken = 2, kEndToken = 3, kUnknownToken = 1;

  bool load(const std::string& path);
  bool isLoaded() const { return layers_ > 0; }
  int context() const { return context_; }
  uint32_t formatVersion() const { return formatVersion_; }
  uint32_t flags() const { return flags_; }
  // Advises the OS to drop read-only mapped weight pages between compositions.
  void releasePages() const;

  // Token ids for Han characters, or nullopt when one is outside the vocabulary.
  std::optional<std::vector<uint32_t>> encode(const std::vector<uint32_t>& codePoints) const;

  struct Node {
    std::vector<float> keys;          // per layer, this position's attention keys (halves moved scores by up to 0.016)
    std::vector<uint16_t> values;     // and values, as halves (fp16)
    std::vector<float> output;        // final hidden state, which predicts the next token
    float logSum = 0;                 // log of the softmax normalizer over that prediction
    const Node* parent = nullptr;
    int position = 0;
    unsigned used = 0;  // the call that last read it
  };
  // Prefix of token ids -> its last position's state. Past kCacheSize, the nodes the last call
  // did not read go (with their descendants, which it did not read either), then, during a call, the
  // ones no sentence it has still to read needs (log10Probabilities).
  struct Cache {
    struct Scratch {
      std::vector<float> x, a, qkv, attended, out, hidden, all, weights, tokRow, widened;
    };
    std::unordered_map<std::u32string, Node> nodes;
    Scratch scratch;
    unsigned call = 0;
    size_t computed = 0;  // nodes run, for measurements
    void clear() { nodes.clear(); }
    // Between compositions: keeps the nodes the last call read, which the text before the next
    // composition reads again, and frees the others and the working buffers.
    void trim() {
      std::erase_if(nodes, [this](const auto& entry) { return entry.second.used != call; });
      scratch = {};
    }
  };
  // What is kept between calls: about 7 MB with the 512-wide, 8-layer model (26 KB a node). A call holds
  // up to one sentence (context) and one run more.
  static constexpr size_t kCacheSize = 256;

  // log10 P(sentence, then its end) for each encoded sentence.
  std::vector<double> log10Probabilities(const std::vector<std::vector<uint32_t>>& sentences, Cache& cache) const;
  // log10 P(token | the sentence's first `length` tokens), from what log10Probabilities left in the cache
  // for that sentence: one dot product, so the composer can ask of every character a syllable could be.
  // The sentence is read again when the cache no longer has it; NaN past the model's context.
  double log10Next(const std::vector<uint32_t>& sentence, size_t length, uint32_t token, Cache& cache) const;

 private:
  struct WeightMatrix {
    int rows = 0;
    int cols = 0;
    const uint16_t* fp16 = nullptr;   // PKSM0001 read-only mmap pointer
    const int8_t* int8 = nullptr;     // PKSM0002 read-only mmap pointer
    std::vector<float> scales;        // PKSM0002 per-row scale (length = rows)
  };

  struct Layer {
    std::vector<float> ln1w, ln1b, attnB, projB, ln2w, ln2b, fcB, fcProjB;
    WeightMatrix attnW, projW, fcW, fcProjW;
  };

  bool loadFp16(const uint8_t* base, size_t size);
  bool loadInt8(const uint8_t* base, size_t size);
  void run(Node* const* nodes, const uint32_t* tokens, int rows, Cache::Scratch& scratch) const;
  void matMul(const float* x, int rows, const WeightMatrix& weight, const std::vector<float>& bias, float* y,
              std::vector<float>* scratch) const;
  void matMulTransposed(const float* x, int rows, const WeightMatrix& weight, float* y, std::vector<float>* scratch) const;

  McBopomofo::MemoryMappedFile file_;
  FileReads pages_;  // only to give file_'s pages back (FileReads::release)
  int vocab_ = 0, layers_ = 0, heads_ = 0, embd_ = 0, context_ = 0;
  uint32_t formatVersion_ = 0;
  uint32_t flags_ = 0;
  float selfNormLogZ_ = 0.0f;
  std::unordered_map<uint32_t, uint32_t> ids_;  // code point -> token id
  WeightMatrix tokenEmbedding_;
  std::vector<float> positionEmbedding_, lnfW_, lnfB_;
  std::vector<Layer> blocks_;

};

}  // namespace ProjectKey
