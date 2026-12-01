// A small character-level GPT-2 (tools/lm-trainer) that scores whole sentences, so the
// composer can rerank its best paths by how the sentence reads as a whole rather than by the
// two words before each word. Supports both FP16 (PKSM0001) and per-row symmetric INT8
// (PKSM0002) read-only memory-mapped weights, with Apple Accelerate + Mach purgeable cache
// on macOS/iOS and a multithreaded blocked SIMD-friendly path elsewhere.
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ProjectKey {

class SentenceModel {
 public:
  SentenceModel() = default;
  ~SentenceModel();
  SentenceModel(const SentenceModel&) = delete;
  SentenceModel& operator=(const SentenceModel&) = delete;

  // File layout: tools/lm-trainer/export.py (PKSM0001 FP16 or PKSM0002 per-row INT8).
  bool load(const std::string& path);
  bool isLoaded() const { return layers_ > 0; }
  int context() const { return context_; }
  int vocab() const { return vocab_; }
  int layers() const { return layers_; }
  int heads() const { return heads_; }
  int embd() const { return embd_; }
  uint32_t formatVersion() const { return formatVersion_; }
  uint32_t flags() const { return flags_; }
  // Advises the OS to drop read-only mapped weight pages between compositions.
  void releasePages() const;

  // Token ids for Han characters, or nullopt when one is outside the vocabulary.
  std::optional<std::vector<uint32_t>> encode(const std::vector<uint32_t>& codePoints) const;

  struct Node {
    std::vector<float> keys, values;  // per layer, this position's attention keys and values
    std::vector<float> output;        // final hidden state, which predicts the next token
    float logSum = 0;                 // log of the softmax normalizer over that prediction
    const Node* parent = nullptr;
    int position = 0;
    unsigned used = 0;  // the call that last read it
  };
  // Prefix of token ids -> its last position's state. Past kCacheSize, the nodes the last call
  // did not read go (with their descendants, which it did not read either).
  struct Cache {
    std::unordered_map<std::u32string, Node> nodes;
    unsigned call = 0;
    size_t computed = 0;  // nodes run, for measurements
    void clear() { nodes.clear(); }
  };
  static constexpr size_t kCacheSize = 512;  // about 10 MB with the 384-wide, 6-layer model

  // log10 P(sentence, then its end) for each encoded sentence.
  std::vector<double> log10Probabilities(const std::vector<std::vector<uint32_t>>& sentences, Cache& cache) const;

 private:
  struct WeightMatrix {
    int rows = 0;
    int cols = 0;
    const uint16_t* fp16 = nullptr;   // PKSM0001 read-only mmap pointer
    const int8_t* int8 = nullptr;     // PKSM0002 read-only mmap pointer
    std::vector<float> scales;        // PKSM0002 per-row scale (length = rows)
    size_t slabOffset = 0;            // float offset in Mach purgeable FP32 slab
  };

  struct Layer {
    std::vector<float> ln1w, ln1b, attnB, projB, ln2w, ln2b, fcB, fcProjB;
    WeightMatrix attnW, projW, fcW, fcProjW;
  };

  struct MappedFile {
    const uint8_t* data = nullptr;
    size_t size = 0;
    bool mapped = false;
    std::vector<uint8_t> fallback;
    bool open(const std::string& path);
    void close();
    void releasePages() const;
    ~MappedFile() { close(); }
  };

  bool loadFp16(const uint8_t* base, size_t size);
  bool loadInt8(const uint8_t* base, size_t size);
  void initSlabLayout();
  void freeSlab();
  void materializeSlab() const;
  void run(std::vector<Node*>& nodes, const std::vector<uint32_t>& tokens, const float* slab) const;
  void matMul(const float* x, int rows, const WeightMatrix& weight, const std::vector<float>& bias, float* y,
              const float* slab) const;
  void matMulTransposed(const float* x, int rows, const WeightMatrix& weight, float* y, const float* slab) const;

  MappedFile file_;
  int vocab_ = 0, layers_ = 0, heads_ = 0, embd_ = 0, context_ = 0;
  uint32_t formatVersion_ = 0;
  uint32_t flags_ = 0;
  std::unordered_map<uint32_t, uint32_t> ids_;  // code point -> token id
  WeightMatrix tokenEmbedding_;
  std::vector<float> positionEmbedding_, lnfW_, lnfB_;
  std::vector<Layer> blocks_;

  // Apple Mach purgeable FP32 weight cache: stays volatile between calls so phys_footprint stays low,
  // and lets Accelerate cblas_sgemm run at AMX speed without dirty heap retention.
  mutable std::mutex slabMutex_;
  size_t slabFloats_ = 0;
  size_t slabBytes_ = 0;
  mutable float* slab_ = nullptr;
  mutable bool slabPopulated_ = false;
};

}  // namespace ProjectKey
