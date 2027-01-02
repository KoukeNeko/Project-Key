// Native loader and scorer for BopoMola (善解輸入法) n-gram models:
//   - bigram.sjlm (SJLM0001 and compact dense SJLM0002 v2.0)
//   - classes.sjc (SJCL0001 word-class backoff smoothing)
//   - kn.sjkn     (SJKN0002 Kneser-Ney continuation counts)
//   - trigram.sjt3 (SJT30001 and compact u24 SJT30002)
// All tables stay on disk behind MemoryMappedFile + FileReads so working-set RSS stays bounded.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/FileReads.h"
#include "common/Sha256.h"
#include "MemoryMappedFile.h"

namespace ProjectKey {

class ShanjieLm {
 public:
  static constexpr uint32_t kBos = 0;  // "<s>"
  static constexpr uint32_t kEos = 1;  // "</s>"

  static constexpr double kLambda = 0.75;
  static constexpr double kWordPen = -0.1;
  static constexpr double kEosScale = 1.75;
  static constexpr double kTriFloor = 0.5;

  ShanjieLm() = default;
  ShanjieLm(const ShanjieLm&) = delete;
  ShanjieLm& operator=(const ShanjieLm&) = delete;

  // Loads bigram.sjlm and any present companion files (classes.sjc, kn.sjkn, trigram.sjt3) from dir.
  // Returns false if bigram.sjlm cannot be loaded or any present companion fails format/SHA-256 checks.
  bool loadDirectory(const std::string& dir);

  bool loadBigram(const std::string& path);
  bool loadClasses(const std::string& path);
  bool loadKn(const std::string& path);
  bool loadTrigram(const std::string& path);

  bool isLoaded() const { return v_ >= 2; }
  bool hasClasses() const { return classes_.loaded; }
  bool hasKn() const { return kn_.loaded; }
  bool hasTrigram() const { return tri_.loaded; }
  uint32_t vocabSize() const { return v_; }
  const Sha256::Digest& modelSha() const { return modelSha_; }
  const std::optional<Sha256::Digest>& knSha() const { return knSha_; }

  void releasePages() const;

  // Binary search in sorted UTF-8 vocabulary [2..V). Returns nullopt for OOV, "<s>", or "</s>".
  std::optional<uint32_t> id(std::string_view word) const;

  // Bigram probability P2(word | prev) including Kneser-Ney blend and word-class smoothing.
  // Pass word == kEos with isEos = true for end-of-sentence transitions.
  double probBigram(uint32_t prev, uint32_t word, double unigramScore, bool isEos = false) const;

  // Trigram probability P3(word | first, second) floored at kTriFloor * p2.
  double probTrigram(uint32_t first, uint32_t second, uint32_t word, double p2) const;

  // Decoder step score:
  //   normal: kLambda * log10(prob) + (1 - kLambda) * unigramScore + kWordPen
  //   EOS:    kLambda * kEosScale * log10(prob)
  static double wordTerm(double prob, double unigramScore, bool isEos = false);

  // Full combined score for (first, second -> word).
  double score(uint32_t first, uint32_t second, uint32_t word, double unigramScore, bool isEos = false) const;

 private:
  struct BigramCtx {
    uint32_t lo = 0;
    uint32_t hi = 0;
    uint64_t total = 0;
    double back = 1.0;
    uint16_t cls = 0xFFFF;
  };

  struct ClassesTable {
    bool loaded = false;
    uint64_t instanceId = 0;
    McBopomofo::MemoryMappedFile file;
    FileReads reads;
    uint32_t k3 = 0;  // K + 3
    double mu = 0.0;
    size_t clsOff = 0;
    size_t emitOff = 0;
    size_t pcOff = 0;

    void reset() {
      loaded = false;
      instanceId = 0;
      file.close();
      reads.close();
      k3 = 0;
      mu = 0.0;
      clsOff = emitOff = pcOff = 0;
    }

    uint16_t cls(uint32_t id) const;
    double emit(uint32_t id) const;
    double pc(uint32_t c, uint32_t d) const;
  };

  struct KnTable {
    bool loaded = false;
    uint64_t instanceId = 0;
    McBopomofo::MemoryMappedFile file;
    FileReads reads;
    double beta = 0.0;
    uint64_t total = 1;
    size_t countsOff = 0;

    void reset() {
      loaded = false;
      instanceId = 0;
      file.close();
      reads.close();
      beta = 0.0;
      total = 1;
      countsOff = 0;
    }

    uint64_t np1(uint32_t id) const;
  };

  struct TrigramTable {
    bool loaded = false;
    bool isV2 = false;
    uint64_t instanceId = 0;
    McBopomofo::MemoryMappedFile file;
    FileReads reads;
    uint32_t v = 0;
    uint32_t c = 0;
    double d = 0.75;

    // V1 offsets
    size_t keyOff = 0;
    size_t totalOff = 0;
    size_t offOff = 0;
    size_t nextOff = 0;
    size_t countOff = 0;

    // V2 offsets
    bool denseU = false;
    uint32_t uLen = 0;
    uint32_t nOvTot = 0;
    uint32_t nOvDeg = 0;
    uint32_t nOvCnt = 0;
    uint32_t nHiBack = 0;
    size_t uIdOff = 0;
    size_t uOffOff = 0;
    size_t vU24Off = 0;
    size_t totLowOff = 0;
    size_t totOvIdxOff = 0;
    size_t totOvValOff = 0;
    size_t blkStartsOff = 0;
    size_t degLowOff = 0;
    size_t degOvIdxOff = 0;
    size_t degOvValOff = 0;
    size_t nxtU24Off = 0;
    size_t cntLowOff = 0;
    size_t cntOvIdxOff = 0;
    size_t cntOvValOff = 0;
    size_t hiIdxOff = 0;
    size_t hiBackOff = 0;

    void reset() {
      loaded = false;
      isV2 = false;
      instanceId = 0;
      file.close();
      reads.close();
      v = c = 0;
      d = 0.75;
      keyOff = totalOff = offOff = nextOff = countOff = 0;
      denseU = false;
      uLen = nOvTot = nOvDeg = nOvCnt = nHiBack = 0;
      uIdOff = uOffOff = vU24Off = totLowOff = totOvIdxOff = totOvValOff = 0;
      blkStartsOff = degLowOff = degOvIdxOff = degOvValOff = nxtU24Off = 0;
      cntLowOff = cntOvIdxOff = cntOvValOff = hiIdxOff = hiBackOff = 0;
    }

    bool lookup(uint32_t u, uint32_t vId, uint32_t w, double& countOut, uint64_t& totalOut, double& backOut) const;
  };

  bool loadBigramV1(const uint8_t* data, size_t size);
  bool loadBigramV2(const uint8_t* data, size_t size);
  int compareWord(uint32_t id, std::string_view target) const;
  BigramCtx contextOf(uint32_t vId) const;

  McBopomofo::MemoryMappedFile file_;
  FileReads reads_;
  uint64_t instanceId_ = 0;
  bool isV2_ = false;
  uint32_t v_ = 0;
  uint32_t c_ = 0;
  uint64_t n_ = 0;
  double d_ = 0.75;
  double pEos_ = 0.0;
  Sha256::Digest modelSha_{};
  std::optional<Sha256::Digest> knSha_;
  std::vector<std::string> vocabFences_;

  // V1 layout
  std::vector<uint32_t> v1VocabOff_;
  std::vector<double> v1CtxBack_;
  size_t v1CtxIdOff_ = 0;
  size_t v1CtxTotOff_ = 0;
  size_t v1CtxOffOff_ = 0;
  size_t v1NextOff_ = 0;
  size_t v1CountOff_ = 0;

  // V2 layout
  size_t v2VoffOff_ = 0;
  size_t v2VocabOff_ = 0;
  size_t v2CtxOffOff_ = 0;
  size_t v2TotLowOff_ = 0;
  size_t v2TotOvIdxOff_ = 0;
  size_t v2TotOvValOff_ = 0;
  uint32_t v2NOvTot_ = 0;
  size_t v2EdgesOff_ = 0;
  size_t v2CntOvIdxOff_ = 0;
  size_t v2CntOvValOff_ = 0;
  uint32_t v2NOvCnt_ = 0;
  size_t v2HiIdxOff_ = 0;
  size_t v2HiBackOff_ = 0;
  uint32_t v2NHiBack_ = 0;

  ClassesTable classes_;
  KnTable kn_;
  TrigramTable tri_;
};

}  // namespace ProjectKey
