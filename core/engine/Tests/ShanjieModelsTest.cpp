#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/Settings.h"
#include "common/Sha256.h"
#include "controller/Environment.h"
#include "engines/Composer.h"
#include "engines/pinyin/PinyinComposer.h"
#include "model/SentenceModel.h"
#include "model/ShanjieLm.h"
#include "model/ThirdPartyModels.h"
#include "Tests/TestDirectory.h"

namespace {

using namespace ProjectKey;

class MemorySettings : public Settings {
 public:
  std::optional<int> stored(Setting s) const override {
    auto it = values_.find(s);
    if (it == values_.end()) return std::nullopt;
    return it->second;
  }
  void set(Setting s, int v) override { values_[s] = v; }

 private:
  std::unordered_map<Setting, int> values_;
};

template <typename T>
void PushLE(std::vector<uint8_t>& buf, T value) {
  const auto* p = reinterpret_cast<const uint8_t*>(&value);
  buf.insert(buf.end(), p, p + sizeof(T));
}

void PushU24(std::vector<uint8_t>& buf, uint32_t value) {
  buf.push_back(static_cast<uint8_t>(value & 0xFFu));
  buf.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
  buf.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
}

void PushBytes(std::vector<uint8_t>& buf, const void* data, size_t n) {
  const auto* p = static_cast<const uint8_t*>(data);
  buf.insert(buf.end(), p, p + n);
}

void WriteFile(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  assert(out);
  out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  assert(out);
}

bool Near(double a, double b, double eps = 1e-9) {
  return std::fabs(a - b) <= eps;
}

// Build a synthetic SJLM0001 bigram model:
// vocab: 0="<s>", 1="</s>", then sorted words.
struct ToyEdge {
  uint32_t next;
  uint32_t count;
};
struct ToyCtx {
  uint32_t id;
  uint64_t total;
  std::vector<ToyEdge> edges;
};

std::vector<uint8_t> BuildSjlmV1(const std::vector<std::string>& words, uint64_t totalN, uint64_t eosTotal, double d,
                                 const std::vector<ToyCtx>& ctxs) {
  std::vector<uint8_t> b;
  PushBytes(b, "SJLM0001", 8);
  PushLE<uint32_t>(b, static_cast<uint32_t>(words.size()));
  PushLE<uint64_t>(b, totalN);
  PushLE<uint64_t>(b, eosTotal);
  PushLE<double>(b, d);
  for (const auto& w : words) {
    PushLE<uint16_t>(b, static_cast<uint16_t>(w.size()));
    PushBytes(b, w.data(), w.size());
  }
  for (size_t i = 0; i < words.size(); ++i) PushLE<uint64_t>(b, i < 2 ? 0ULL : 10ULL);
  PushLE<uint32_t>(b, static_cast<uint32_t>(ctxs.size()));
  for (const auto& c : ctxs) PushLE<uint32_t>(b, c.id);
  for (const auto& c : ctxs) PushLE<uint64_t>(b, c.total);
  uint32_t off = 0;
  for (const auto& c : ctxs) {
    PushLE<uint32_t>(b, off);
    off += static_cast<uint32_t>(c.edges.size());
  }
  PushLE<uint32_t>(b, off);
  PushLE<uint32_t>(b, off);
  for (const auto& c : ctxs) {
    for (const auto& e : c.edges) PushLE<uint32_t>(b, e.next);
  }
  for (const auto& c : ctxs) {
    for (const auto& e : c.edges) PushLE<uint32_t>(b, e.count);
  }
  return b;
}

std::vector<uint8_t> BuildSjlmV2(const std::vector<std::string>& words, uint64_t totalN, uint64_t eosTotal, double d,
                                 const std::vector<ToyCtx>& ctxs) {
  const uint32_t V = static_cast<uint32_t>(words.size());
  std::vector<uint32_t> voff(V + 1, 0);
  std::vector<uint8_t> vocabData;
  for (uint32_t i = 0; i < V; ++i) {
    voff[i] = static_cast<uint32_t>(vocabData.size());
    vocabData.insert(vocabData.end(), words[i].begin(), words[i].end());
  }
  voff[V] = static_cast<uint32_t>(vocabData.size());

  std::vector<uint8_t> uniLow(V, 0);
  for (uint32_t i = 2; i < V; ++i) uniLow[i] = 10;

  std::unordered_map<uint32_t, const ToyCtx*> byId;
  for (const auto& c : ctxs) byId[c.id] = &c;

  std::vector<uint32_t> ctxOff(V + 1, 0);
  std::vector<uint8_t> totLow(V, 0);
  std::vector<uint32_t> totOvIdx;
  std::vector<uint64_t> totOvVal;
  std::vector<uint32_t> edges;
  std::vector<uint32_t> cntOvIdx;
  std::vector<uint32_t> cntOvVal;
  std::vector<uint32_t> hiIdx;
  std::vector<double> hiBack;
  uint32_t nonEmpty = 0;

  for (uint32_t i = 0; i < V; ++i) {
    ctxOff[i] = static_cast<uint32_t>(edges.size());
    auto it = byId.find(i);
    if (it == byId.end() || it->second->edges.empty()) continue;
    const ToyCtx& c = *it->second;
    ++nonEmpty;
    if (c.total < 255) {
      totLow[i] = static_cast<uint8_t>(c.total);
    } else {
      totLow[i] = 255;
      totOvIdx.push_back(i);
      totOvVal.push_back(c.total);
    }
    double sumDisc = 0.0;
    for (const auto& e : c.edges) {
      uint32_t edgeIdx = static_cast<uint32_t>(edges.size());
      uint8_t cLow = e.count < 255 ? static_cast<uint8_t>(e.count) : 255;
      edges.push_back((e.next & 0xFFFFFFu) | (static_cast<uint32_t>(cLow) << 24));
      if (e.count >= 255) {
        cntOvIdx.push_back(edgeIdx);
        cntOvVal.push_back(e.count);
      }
      sumDisc += static_cast<double>(e.count) - d;
    }
    if (c.edges.size() >= 16) {
      hiIdx.push_back(i);
      hiBack.push_back(1.0 - sumDisc / static_cast<double>(c.total));
    }
  }
  ctxOff[V] = static_cast<uint32_t>(edges.size());

  std::vector<uint8_t> b;
  PushBytes(b, "SJLM0002", 8);
  PushLE<uint32_t>(b, V);
  PushLE<uint32_t>(b, nonEmpty);
  PushLE<uint32_t>(b, static_cast<uint32_t>(edges.size()));
  PushLE<uint32_t>(b, 0u);  // flags
  PushLE<uint64_t>(b, totalN);
  PushLE<uint64_t>(b, eosTotal);
  PushLE<double>(b, d);
  PushLE<uint32_t>(b, static_cast<uint32_t>(vocabData.size()));
  PushLE<uint32_t>(b, 0u);  // n_ov_uni
  PushLE<uint32_t>(b, static_cast<uint32_t>(totOvIdx.size()));
  PushLE<uint32_t>(b, static_cast<uint32_t>(cntOvIdx.size()));
  PushLE<uint32_t>(b, static_cast<uint32_t>(hiIdx.size()));
  b.resize(96, 0);

  for (uint32_t x : voff) PushLE<uint32_t>(b, x);
  PushBytes(b, vocabData.data(), vocabData.size());
  PushBytes(b, uniLow.data(), uniLow.size());
  for (uint32_t x : ctxOff) PushLE<uint32_t>(b, x);
  PushBytes(b, totLow.data(), totLow.size());
  for (uint32_t x : totOvIdx) PushLE<uint32_t>(b, x);
  for (uint64_t x : totOvVal) PushLE<uint64_t>(b, x);
  for (uint32_t x : edges) PushLE<uint32_t>(b, x);
  for (uint32_t x : cntOvIdx) PushLE<uint32_t>(b, x);
  for (uint32_t x : cntOvVal) PushLE<uint32_t>(b, x);
  for (uint32_t x : hiIdx) PushLE<uint32_t>(b, x);
  for (double x : hiBack) PushLE<double>(b, x);
  return b;
}

std::vector<uint8_t> BuildClasses(const Sha256::Digest& sha, uint32_t V, uint32_t K, double mu,
                                  const std::vector<uint16_t>& cls, const std::vector<double>& emit,
                                  const std::vector<double>& pc) {
  std::vector<uint8_t> b;
  PushBytes(b, "SJCL0001", 8);
  PushBytes(b, sha.data(), 32);
  PushLE<uint32_t>(b, K);
  PushLE<double>(b, mu);
  PushLE<uint32_t>(b, V);
  for (uint16_t x : cls) PushLE<uint16_t>(b, x);
  for (double x : emit) PushLE<double>(b, x);
  for (double x : pc) PushLE<double>(b, x);
  return b;
}

std::vector<uint8_t> BuildKn(const Sha256::Digest& sha, uint32_t V, double beta, const std::vector<uint32_t>& counts) {
  uint64_t total = 0;
  for (uint32_t i = 2; i < V; ++i) total += static_cast<uint64_t>(counts[i]) + 1ULL;
  std::vector<uint8_t> b;
  PushBytes(b, "SJKN0002", 8);
  PushLE<uint32_t>(b, V);
  PushBytes(b, sha.data(), 32);
  PushLE<uint32_t>(b, 1u);  // theta
  PushLE<double>(b, beta);
  PushLE<uint64_t>(b, total);
  for (uint32_t x : counts) PushLE<uint32_t>(b, x);
  return b;
}

struct ToyTriCtx {
  uint32_t u, v;
  uint64_t total;
  std::vector<ToyEdge> edges;
};

std::vector<uint8_t> BuildTriV1(const Sha256::Digest& sha, uint32_t V, const std::vector<ToyTriCtx>& ctxs) {
  std::vector<uint8_t> b;
  PushBytes(b, "SJT30001", 8);
  PushLE<uint32_t>(b, V);
  PushLE<double>(b, 0.75);
  PushBytes(b, sha.data(), 32);
  uint32_t E = 0;
  for (const auto& c : ctxs) E += static_cast<uint32_t>(c.edges.size());
  PushLE<uint32_t>(b, static_cast<uint32_t>(ctxs.size()));
  PushLE<uint32_t>(b, E);
  for (const auto& c : ctxs) PushLE<uint64_t>(b, static_cast<uint64_t>(c.u) * V + c.v);
  for (const auto& c : ctxs) PushLE<uint64_t>(b, c.total);
  uint32_t off = 0;
  for (const auto& c : ctxs) {
    PushLE<uint32_t>(b, off);
    off += static_cast<uint32_t>(c.edges.size());
  }
  PushLE<uint32_t>(b, off);
  for (const auto& c : ctxs) {
    for (const auto& e : c.edges) PushLE<uint32_t>(b, e.next);
  }
  for (const auto& c : ctxs) {
    for (const auto& e : c.edges) PushLE<uint32_t>(b, e.count);
  }
  return b;
}

std::vector<uint8_t> BuildTriV2(const Sha256::Digest& sha, uint32_t V, const std::vector<ToyTriCtx>& ctxs) {
  std::vector<uint32_t> uId;
  std::vector<uint32_t> uOff;
  for (size_t i = 0; i < ctxs.size(); ++i) {
    if (uId.empty() || uId.back() != ctxs[i].u) {
      uId.push_back(ctxs[i].u);
      uOff.push_back(static_cast<uint32_t>(i));
    }
  }
  uOff.push_back(static_cast<uint32_t>(ctxs.size()));

  const uint32_t C = static_cast<uint32_t>(ctxs.size());
  uint32_t E = 0;
  for (const auto& c : ctxs) E += static_cast<uint32_t>(c.edges.size());

  std::vector<uint8_t> totLow(C);
  std::vector<uint32_t> totOvIdx;
  std::vector<uint64_t> totOvVal;
  std::vector<uint32_t> blkStarts;
  std::vector<uint8_t> degLow(C);
  std::vector<uint32_t> nxt;
  std::vector<uint8_t> cntLow;
  std::vector<uint32_t> cntOvIdx;
  std::vector<uint32_t> cntOvVal;
  uint32_t edgePos = 0;
  for (uint32_t i = 0; i < C; ++i) {
    if (i % 64 == 0) blkStarts.push_back(edgePos);
    if (ctxs[i].total < 255) {
      totLow[i] = static_cast<uint8_t>(ctxs[i].total);
    } else {
      totLow[i] = 255;
      totOvIdx.push_back(i);
      totOvVal.push_back(ctxs[i].total);
    }
    degLow[i] = static_cast<uint8_t>(ctxs[i].edges.size());
    for (const auto& e : ctxs[i].edges) {
      nxt.push_back(e.next);
      if (e.count < 255) {
        cntLow.push_back(static_cast<uint8_t>(e.count));
      } else {
        cntLow.push_back(255);
        cntOvIdx.push_back(edgePos);
        cntOvVal.push_back(e.count);
      }
      ++edgePos;
    }
  }
  if (C % 64 == 0) blkStarts.push_back(edgePos);

  std::vector<uint8_t> b;
  PushBytes(b, "SJT30002", 8);
  PushLE<uint32_t>(b, V);
  PushLE<double>(b, 0.75);
  PushBytes(b, sha.data(), 32);
  PushLE<uint32_t>(b, C);
  PushLE<uint32_t>(b, E);
  PushLE<uint32_t>(b, 0u);  // sparse u
  PushLE<uint32_t>(b, static_cast<uint32_t>(uId.size()));
  PushLE<uint32_t>(b, static_cast<uint32_t>(totOvIdx.size()));
  PushLE<uint32_t>(b, 0u);  // n_ov_deg
  PushLE<uint32_t>(b, static_cast<uint32_t>(cntOvIdx.size()));
  PushLE<uint32_t>(b, 0u);  // n_hi_back
  PushLE<uint32_t>(b, 0u);  // reserved
  for (uint32_t x : uId) PushLE<uint32_t>(b, x);
  for (uint32_t x : uOff) PushLE<uint32_t>(b, x);
  for (const auto& c : ctxs) PushU24(b, c.v);
  PushBytes(b, totLow.data(), totLow.size());
  for (uint32_t x : totOvIdx) PushLE<uint32_t>(b, x);
  for (uint64_t x : totOvVal) PushLE<uint64_t>(b, x);
  for (uint32_t x : blkStarts) PushLE<uint32_t>(b, x);
  PushBytes(b, degLow.data(), degLow.size());
  for (uint32_t x : nxt) PushU24(b, x);
  PushBytes(b, cntLow.data(), cntLow.size());
  for (uint32_t x : cntOvIdx) PushLE<uint32_t>(b, x);
  for (uint32_t x : cntOvVal) PushLE<uint32_t>(b, x);
  return b;
}

// Build a synthetic SJTL0007 (or SJTL0006) model where `favoredCp` gets high logit via ln_f bias * emb[favored][0].
std::vector<uint8_t> BuildSjtl(uint32_t version, bool int8, const std::vector<uint32_t>& chars, uint32_t favoredCp,
                               const Sha256::Digest& ngSha, const std::optional<Sha256::Digest>& knSha) {
  const bool hasSep = version >= 6;
  const bool hasEos = version == 7;
  const uint32_t specials = 3u + (hasSep ? 1u : 0u) + (hasEos ? 1u : 0u);
  const uint32_t V = static_cast<uint32_t>(chars.size()) + specials;
  const uint32_t nLayer = 1, nHead = 1, d = 4, ctx = 16;

  std::vector<uint8_t> b;
  char magic[8] = {'S', 'J', 'T', 'L', '0', '0', '0', static_cast<char>('0' + version)};
  PushBytes(b, magic, 8);
  PushLE<uint32_t>(b, version);
  PushLE<uint32_t>(b, int8 ? 1u : 0u);
  PushLE<uint32_t>(b, nLayer);
  PushLE<uint32_t>(b, nHead);
  PushLE<uint32_t>(b, d);
  PushLE<uint32_t>(b, ctx);
  PushLE<uint32_t>(b, V);
  // chat (alpha, tau), formal (alpha, tau)
  PushLE<double>(b, 1.4);
  PushLE<double>(b, 3.0);
  PushLE<double>(b, 1.4);
  PushLE<double>(b, 3.0);
  PushBytes(b, ngSha.data(), 32);
  if (version >= 2) {
    PushLE<double>(b, 0.0);
    PushLE<double>(b, 0.0);
  }
  if (version >= 3) {
    for (int i = 0; i < 4; ++i) {
      PushLE<double>(b, 1.4);
      PushLE<double>(b, 3.0);
      PushLE<double>(b, 0.0);
    }
  }
  if (version >= 4) {
    Sha256::Digest zeros{};
    PushBytes(b, knSha ? knSha->data() : zeros.data(), 32);
  }
  if (version >= 5) PushLE<uint32_t>(b, 12u);  // L
  if (version >= 6) {
    PushLE<uint32_t>(b, hasEos ? 3u : 1u);  // flags
    PushLE<uint32_t>(b, 4u);                // K
  }

  for (uint32_t cp : chars) PushLE<uint32_t>(b, cp);

  auto pushMat = [&](uint32_t rows, uint32_t cols, const std::vector<float>& vals) {
    assert(vals.size() == static_cast<size_t>(rows) * cols);
    if (!int8) {
      for (float v : vals) PushLE<float>(b, v);
      return;
    }
    std::vector<float> scales(rows, 0.0f);
    for (uint32_t r = 0; r < rows; ++r) {
      float mx = 1e-12f;
      for (uint32_t c = 0; c < cols; ++c) mx = std::max(mx, std::fabs(vals[r * cols + c]));
      float sc = mx / 127.0f;
      scales[r] = sc;
      for (uint32_t c = 0; c < cols; ++c) {
        int q = static_cast<int>(std::lround(vals[r * cols + c] / sc));
        q = std::clamp(q, -127, 127);
        b.push_back(static_cast<uint8_t>(static_cast<int8_t>(q)));
      }
    }
    for (float sc : scales) PushLE<float>(b, sc);
  };
  auto pushVec = [&](const std::vector<float>& vals) {
    for (float v : vals) PushLE<float>(b, v);
  };

  std::vector<float> emb(static_cast<size_t>(V) * d, 0.0f);
  for (size_t i = 0; i < chars.size(); ++i) {
    if (chars[i] == favoredCp) emb[(3 + i) * d + 0] = 6.0f;
  }
  if (hasEos) emb[(V - 1) * d + 0] = 1.0f;

  pushMat(V, d, emb);
  pushMat(ctx, d, std::vector<float>(static_cast<size_t>(ctx) * d, 0.0f));
  pushVec(std::vector<float>(d, 0.0f));              // lnf_w
  pushVec({1.0f, 0.0f, 0.0f, 0.0f});                 // lnf_b -> favors dim 0
  // Layer 0 (all zeros -> residual stays zero, lnf outputs lnf_b = (1, 0, 0, 0))
  pushVec(std::vector<float>(d, 1.0f));
  pushVec(std::vector<float>(d, 0.0f));
  pushMat(d, 3 * d, std::vector<float>(d * 3 * d, 0.0f));
  pushVec(std::vector<float>(3 * d, 0.0f));
  pushMat(d, d, std::vector<float>(d * d, 0.0f));
  pushVec(std::vector<float>(d, 0.0f));
  pushVec(std::vector<float>(d, 1.0f));
  pushVec(std::vector<float>(d, 0.0f));
  pushMat(d, 4 * d, std::vector<float>(d * 4 * d, 0.0f));
  pushVec(std::vector<float>(4 * d, 0.0f));
  pushMat(4 * d, d, std::vector<float>(4 * d * d, 0.0f));
  pushVec(std::vector<float>(d, 0.0f));
  return b;
}

void TestSha256() {
  assert(Sha256::ToHex(Sha256::HashBytes("", 0)) ==
         "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  assert(Sha256::ToHex(Sha256::HashBytes("abc", 3)) ==
         "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

void TestShanjieLmFormats(const std::filesystem::path& tmp) {
  // Sorted UTF-8 words after <s>, </s>
  std::vector<std::string> words = {"<s>", "</s>", "今天", "天氣", "程式", "城市"};
  std::sort(words.begin() + 2, words.end());
  auto idxOf = [&](const std::string& w) -> uint32_t {
    for (uint32_t i = 0; i < words.size(); ++i) if (words[i] == w) return i;
    assert(false);
    return 0;
  };
  const uint32_t idToday = idxOf("今天");
  const uint32_t idWeather = idxOf("天氣");
  const uint32_t idCode = idxOf("程式");
  const uint32_t idCity = idxOf("城市");

  // Context 0 (<s>) -> idToday (count 300 -> tests overflow in v2!), total 500
  // Context idToday -> idWeather (count 40), idCode (count 20), total 100
  auto makeEdges = [](std::vector<ToyEdge> e) {
    std::sort(e.begin(), e.end(), [](const ToyEdge& a, const ToyEdge& b) { return a.next < b.next; });
    return e;
  };
  std::vector<ToyCtx> ctxs = {
      {0, 500, makeEdges({{idToday, 300}})},
      {idToday, 100, makeEdges({{idWeather, 40}, {idCode, 20}})},
  };
  std::sort(ctxs.begin(), ctxs.end(), [](const ToyCtx& a, const ToyCtx& b) { return a.id < b.id; });

  auto v1Bytes = BuildSjlmV1(words, 1000, 100, 0.75, ctxs);
  auto v2Bytes = BuildSjlmV2(words, 1000, 100, 0.75, ctxs);
  WriteFile(tmp / "v1.sjlm", v1Bytes);
  WriteFile(tmp / "v2.sjlm", v2Bytes);

  ShanjieLm lm1, lm2;
  assert(lm1.loadBigram((tmp / "v1.sjlm").string()));
  assert(lm2.loadBigram((tmp / "v2.sjlm").string()));
  assert(lm1.id("今天") == idToday);
  assert(lm2.id("今天") == idToday);
  assert(!lm2.id("<s>").has_value());
  assert(!lm2.id("不存在").has_value());

  // Verify V1 and V2 produce identical probabilities including overflow counts.
  const double lp = -3.0;
  const double p1a = lm1.probBigram(ShanjieLm::kBos, idToday, lp);
  const double p2a = lm2.probBigram(ShanjieLm::kBos, idToday, lp);
  const double expectedBack0 = 1.0 - (300.0 - 0.75) / 500.0;
  const double expectedP = (300.0 - 0.75) / 500.0 + expectedBack0 * std::pow(10.0, lp);
  assert(Near(p1a, expectedP));
  assert(Near(p2a, expectedP));

  // Unseen pair (idToday -> idCity) falls back to back * 10^lp.
  const double backToday = 1.0 - ((40.0 - 0.75) + (20.0 - 0.75)) / 100.0;
  assert(Near(lm2.probBigram(idToday, idCity, lp), backToday * std::pow(10.0, lp)));

  // Word classes (SJCL0001): wrong SHA rejected, right SHA accepted & shifts unseen backoff.
  Sha256::Digest badSha{};
  badSha[0] = 0xAA;
  const uint32_t V = static_cast<uint32_t>(words.size());
  const uint32_t K = 2;
  const uint32_t K3 = K + 3;
  std::vector<uint16_t> cls(V, 0);
  cls[0] = static_cast<uint16_t>(K + 1);
  cls[1] = static_cast<uint16_t>(K + 2);
  cls[idCity] = 1;
  std::vector<double> emit(V, 0.5);
  emit[0] = emit[1] = 1.0;
  std::vector<double> pc(K3 * K3, 0.2);
  pc[0 * K3 + 1] = 0.8;
  WriteFile(tmp / "bad.sjc", BuildClasses(badSha, V, K, 0.5, cls, emit, pc));
  assert(!lm2.loadClasses((tmp / "bad.sjc").string()));
  WriteFile(tmp / "good.sjc", BuildClasses(lm2.modelSha(), V, K, 0.5, cls, emit, pc));
  assert(lm2.loadClasses((tmp / "good.sjc").string()));
  const double pb = std::pow(10.0, lp);
  const double expectedClassP = backToday * (0.5 * pb + 0.5 * 0.8 * 0.5);
  assert(Near(lm2.probBigram(idToday, idCity, lp), expectedClassP));

  // Kneser-Ney (SJKN0002): wrong SHA rejected, right SHA accepted.
  std::vector<uint32_t> knCounts(V, 0);
  knCounts[idCity] = 19;  // N' = 20
  WriteFile(tmp / "bad.sjkn", BuildKn(badSha, V, 1.0, knCounts));
  assert(!lm2.loadKn((tmp / "bad.sjkn").string()));
  WriteFile(tmp / "good.sjkn", BuildKn(lm2.modelSha(), V, 1.0, knCounts));
  assert(lm2.loadKn((tmp / "good.sjkn").string()));
  assert(lm2.knSha().has_value());

  // Trigram (SJT30001 and SJT30002): wrong SHA rejected, V1 == V2, and TRI_FLOOR works.
  std::vector<ToyTriCtx> triCtxs = {
      {0, idToday, 400, makeEdges({{idCode, 300}})},
  };
  WriteFile(tmp / "bad.sjt3", BuildTriV2(badSha, V, triCtxs));
  assert(!lm2.loadTrigram((tmp / "bad.sjt3").string()));
  WriteFile(tmp / "tri1.sjt3", BuildTriV1(lm2.modelSha(), V, triCtxs));
  WriteFile(tmp / "tri2.sjt3", BuildTriV2(lm2.modelSha(), V, triCtxs));

  assert(lm2.loadTrigram((tmp / "tri1.sjt3").string()));
  const double p2Code = lm2.probBigram(idToday, idCode, lp);
  const double p2City = lm2.probBigram(idToday, idCity, lp);
  const double t1Code = lm2.probTrigram(0, idToday, idCode, p2Code);
  const double t1City = lm2.probTrigram(0, idToday, idCity, p2City);

  assert(lm2.loadTrigram((tmp / "tri2.sjt3").string()));
  const double t2Code = lm2.probTrigram(0, idToday, idCode, p2Code);
  const double t2City = lm2.probTrigram(0, idToday, idCity, p2City);
  assert(Near(t1Code, t2Code));
  assert(Near(t1City, t2City));
  // Unseen trigram continuation (back3 = 1 - 299.25/400 = 0.251875 < TRI_FLOOR 0.5) is clamped at 0.5 * p2!
  assert(Near(t2City, 0.5 * p2City));
  assert(t2Code > p2Code);
}

void TestSjtlSentenceModel(const std::filesystem::path& tmp) {
  const uint32_t cpA = 0x7A0B;  // 程
  const uint32_t cpB = 0x57CE;  // 城
  const uint32_t cpC = 0x5F0F;  // 式
  const uint32_t cpD = 0x5E02;  // 市
  Sha256::Digest ngSha{};
  ngSha[0] = 0x42;
  Sha256::Digest knSha{};
  knSha[0] = 0x99;

  for (bool int8 : {false, true}) {
    auto bytes7 = BuildSjtl(7, int8, {cpA, cpB, cpC, cpD}, cpA, ngSha, knSha);
    auto path7 = tmp / (int8 ? "v7_q8.sjtl" : "v7_f32.sjtl");
    WriteFile(path7, bytes7);
    SentenceModel model;
    assert(model.load(path7.string()));
    assert(model.isCausal());
    assert(model.isShanjie());
    assert(model.hasEndToken());
    assert(model.matchesShanjieLm(ngSha, knSha));
    assert(!model.matchesShanjieLm(ngSha, std::nullopt));
    assert(Near(model.shanjieAlpha(), 1.4));
    assert(Near(model.shanjieTau(), 3.0));

    auto tokA = model.tokenId(cpA);
    auto tokB = model.tokenId(cpB);
    auto tokC = model.tokenId(cpC);
    assert(tokA && tokB && tokC);
    SentenceModel::Cache cache;
    auto scores = model.log10Probabilities({{*tokA, *tokC}, {*tokB, *tokC}}, cache);
    assert(scores.size() == 2);
    assert(scores[0] > scores[1] + 1.0);
  }

  // SJTL0006 (no EOS, with SEP)
  auto bytes6 = BuildSjtl(6, true, {cpA, cpB, cpC}, cpA, ngSha, std::nullopt);
  auto path6 = tmp / "v6_q8.sjtl";
  WriteFile(path6, bytes6);
  SentenceModel m6;
  assert(m6.load(path6.string()));
  assert(m6.isShanjie());
  assert(!m6.hasEndToken());
  assert(m6.matchesShanjieLm(ngSha, std::nullopt));
}

void TestImportAndUseNewestModels(const std::filesystem::path& tmp, const std::string& dictPath) {
  const auto bundledDir = tmp / "bundled";
  const auto userDataDir = tmp / "userdata";
  const auto srcImportDir = tmp / "shanjie_src";
  std::filesystem::create_directories(bundledDir);
  std::filesystem::create_directories(userDataDir);
  std::filesystem::create_directories(srcImportDir);
  std::filesystem::copy_file(dictPath, bundledDir / "data.txt", std::filesystem::copy_options::overwrite_existing);

  // Build a complete 5-file synthetic Shanjie pack favoring 程式 over 城市 after 今天.
  std::vector<std::string> words = {"<s>", "</s>", "今天", "程式", "城市"};
  std::sort(words.begin() + 2, words.end());
  auto idxOf = [&](const std::string& w) -> uint32_t {
    for (uint32_t i = 0; i < words.size(); ++i) if (words[i] == w) return i;
    return 0;
  };
  const uint32_t idToday = idxOf("今天");
  const uint32_t idCode = idxOf("程式");
  std::vector<ToyCtx> ctxs = {
      {0, 200, {{idToday, 150}}},
      {idToday, 200, {{idCode, 180}}},
  };
  std::sort(ctxs.begin(), ctxs.end(), [](const ToyCtx& a, const ToyCtx& b) { return a.id < b.id; });
  auto lmBytes = BuildSjlmV2(words, 1000, 100, 0.75, ctxs);
  const auto lmSha = Sha256::HashBytes(lmBytes.data(), lmBytes.size());
  WriteFile(srcImportDir / "bigram.sjlm", lmBytes);

  const uint32_t V = static_cast<uint32_t>(words.size());
  std::vector<uint16_t> cls(V, 0);
  cls[0] = 3;
  cls[1] = 4;
  std::vector<double> emit(V, 0.5);
  emit[0] = emit[1] = 1.0;
  std::vector<double> pc(25, 0.2);
  WriteFile(srcImportDir / "classes.sjc", BuildClasses(lmSha, V, 2, 0.2, cls, emit, pc));

  std::vector<uint32_t> knCounts(V, 1);
  knCounts[0] = knCounts[1] = 0;
  auto knBytes = BuildKn(lmSha, V, 1.0, knCounts);
  const auto knSha = Sha256::HashBytes(knBytes.data(), knBytes.size());
  WriteFile(srcImportDir / "kn.sjkn", knBytes);

  WriteFile(srcImportDir / "trigram.sjt3", BuildTriV2(lmSha, V, {{0, idToday, 100, {{idCode, 90}}}}));
  WriteFile(srcImportDir / "tinylm.sjtl",
            BuildSjtl(7, true, {0x4ECA, 0x5929, 0x7A0B, 0x5F0F, 0x57CE, 0x5E02}, 0x7A0B, lmSha, knSha));

  // Verify import validation and copy.
  std::string err;
  assert(!ThirdPartyModels::ImportShanjieDirectory(bundledDir, userDataDir, err));
  assert(!err.empty());
  assert(ThirdPartyModels::ImportShanjieDirectory(srcImportDir, userDataDir, err));
  assert(err.empty());
  assert(ThirdPartyModels::InstalledShanjieVersion(userDataDir) == ThirdPartyModels::kImportedVersion);

  // UseNewestModels with SelectionModel = kBuiltIn does NOT load Shanjie.
  MemorySettings settings;
  Environment env;
  env.settings = &settings;
  assert(UseNewestModels(env, bundledDir.string(), (userDataDir / "models").string(), userDataDir.string()));
  assert(env.shanjieLm == nullptr);

  // Switch SelectionModel = kShanjie -> loads all 5 Shanjie models!
  settings.set(Setting::kSelectionModel, static_cast<int>(ThirdPartyModels::SelectionModel::kShanjie));
  assert(UseNewestModels(env, bundledDir.string(), (userDataDir / "models").string(), userDataDir.string()));
  assert(env.shanjieLm != nullptr);
  assert(env.shanjieLm->hasClasses());
  assert(env.shanjieLm->hasKn());
  assert(env.shanjieLm->hasTrigram());
  assert(env.sentences != nullptr && env.sentences->isShanjie());

  // Re-importing while the active imported pack is memory-mapped must succeed (unique imported-<seq> folder).
  const auto activeBefore = ThirdPartyModels::FindInstalledShanjie(userDataDir);
  assert(ThirdPartyModels::ImportShanjieDirectory(srcImportDir, userDataDir, err));
  assert(err.empty());
  const auto activeAfter = ThirdPartyModels::FindInstalledShanjie(userDataDir);
  assert(!activeAfter.empty() && activeAfter != activeBefore);
  assert(ThirdPartyModels::InstalledShanjieVersion(userDataDir) == ThirdPartyModels::kImportedVersion);
  assert(UseNewestModels(env, bundledDir.string(), (userDataDir / "models").string(), userDataDir.string()));
  assert(env.shanjieLm != nullptr);

  // End-to-end Zhuyin decode using the loaded Shanjie 5-model pack (with context before caret).
  Composer composer(env.lm);
  composer.setShanjieLm(env.shanjieLm);
  composer.setSentenceModel(env.sentences);
  composer.setTextBefore("今天，程式，");
  // 今天程式: ㄐㄧㄣ(rup ) ㄊㄧㄢ(wu0 ) ㄔㄥˊ(t/6) ㄕˋ(g4)
  assert(composer.typeKeys("rup wu0 t/6g4"));
  assert(composer.text() == "今天程式");

  // End-to-end Pinyin decode using the loaded Shanjie 5-model pack.
  PinyinComposer pinyin(env.lm, nullptr, nullptr, LatticeDecoder::kContextWeight, LatticeDecoder::kTrigramWeight,
                        nullptr, LatticeDecoder::kCharWeight, nullptr, false, false, Romanization::kHanyu);
  pinyin.setShanjieLm(env.shanjieLm);
  pinyin.setSentenceModel(env.sentences);
  assert(pinyin.typeKeys("jintianchengshi"));
  assert(pinyin.text() == "今天程式");

  // Malformed oversized V1 header (64 bytes claiming V = 0xFFFFFFFF) must be rejected cleanly without OOM.
  const auto badV1Dir = tmp / "shanjie_bad_v1";
  std::filesystem::create_directories(badV1Dir);
  std::vector<uint8_t> badV1(64, 0);
  std::memcpy(badV1.data(), "SJLM0001", 8);
  uint32_t hugeV = 0xFFFFFFFFu;
  uint64_t one = 1;
  double d = 0.75;
  std::memcpy(badV1.data() + 8, &hugeV, 4);
  std::memcpy(badV1.data() + 12, &one, 8);
  std::memcpy(badV1.data() + 28, &d, 8);
  WriteFile(badV1Dir / "bigram.sjlm", badV1);
  {
    ShanjieLm badLm;
    assert(!badLm.loadBigram((badV1Dir / "bigram.sjlm").string()));
    assert(!ThirdPartyModels::ImportShanjieDirectory(badV1Dir, tmp / "userdata_bad_v1", err));
    assert(!err.empty());
  }

  // Truncated companion file (kn.sjkn) must fail import AND must NOT pair unmatched tinylm.sjtl with built-in n-grams.
  const auto truncSrcDir = tmp / "shanjie_trunc_src";
  std::filesystem::create_directories(truncSrcDir);
  for (const auto& asset : ThirdPartyModels::kShanjieAssets) {
    std::filesystem::copy_file(srcImportDir / asset.file, truncSrcDir / asset.file,
                               std::filesystem::copy_options::overwrite_existing);
  }
  auto truncKn = knBytes;
  truncKn.resize(truncKn.size() - 4);
  WriteFile(truncSrcDir / "kn.sjkn", truncKn);
  assert(!ThirdPartyModels::ImportShanjieDirectory(truncSrcDir, tmp / "userdata_trunc_import", err));
  assert(!err.empty());
  {
    const auto truncUserDir = tmp / "userdata_trunc_disk";
    const auto truncInstall = ThirdPartyModels::ShanjieRoot(truncUserDir) / "1.4.0";
    std::filesystem::create_directories(truncInstall);
    for (const auto& asset : ThirdPartyModels::kShanjieAssets) {
      std::filesystem::copy_file(truncSrcDir / asset.file, truncInstall / asset.file,
                                 std::filesystem::copy_options::overwrite_existing);
    }
    WriteFile(truncInstall / "models-version.txt", {'1', '.', '4', '.', '0', '\n'});
    Environment truncEnv;
    truncEnv.settings = &settings;
    assert(UseNewestModels(truncEnv, bundledDir.string(), (truncUserDir / "models").string(), truncUserDir.string()));
    assert(truncEnv.shanjieLm == nullptr);
    assert(truncEnv.sentences == nullptr || !truncEnv.sentences->isShanjie());
  }

  // Numeric semver comparison: 1.10.0 must sort above 1.4.0.
  {
    const auto verUserDir = tmp / "userdata_semver";
    for (const char* vStr : {"1.4.0", "1.10.0"}) {
      const auto dir = ThirdPartyModels::ShanjieRoot(verUserDir) / vStr;
      std::filesystem::create_directories(dir);
      std::filesystem::copy_file(srcImportDir / "tinylm.sjtl", dir / "tinylm.sjtl",
                                 std::filesystem::copy_options::overwrite_existing);
      std::ofstream out(dir / "models-version.txt", std::ios::binary | std::ios::trunc);
      out << vStr << "\n";
    }
    assert(ThirdPartyModels::InstalledShanjieVersion(verUserDir) == "1.10.0");
  }

  // Standalone tinylm.sjtl (without bigram.sjlm) still imports and loads cleanly when SelectionModel = kShanjie.
  const auto soloSrcDir = tmp / "shanjie_solo_src";
  const auto soloUserDir = tmp / "userdata_solo";
  std::filesystem::create_directories(soloSrcDir);
  std::filesystem::create_directories(soloUserDir);
  std::filesystem::copy_file(srcImportDir / "tinylm.sjtl", soloSrcDir / "tinylm.sjtl",
                             std::filesystem::copy_options::overwrite_existing);
  assert(ThirdPartyModels::ImportShanjieDirectory(soloSrcDir, soloUserDir, err));
  Environment soloEnv;
  soloEnv.settings = &settings;
  assert(UseNewestModels(soloEnv, bundledDir.string(), (soloUserDir / "models").string(), soloUserDir.string()));
  assert(soloEnv.shanjieLm == nullptr);
  assert(soloEnv.sentences != nullptr && soloEnv.sentences->isShanjie());
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: ShanjieModelsTest <data.txt>\n";
    return 1;
  }
  TestSha256();
  const auto& tmp = TestRoot();
  TestShanjieLmFormats(tmp);
  TestSjtlSentenceModel(tmp);
  TestImportAndUseNewestModels(tmp, argv[1]);
  std::cout << "ShanjieModelsTest OK\n";
  return 0;
}
