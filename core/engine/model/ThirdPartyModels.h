// Third-party selection model manifests, discovery, validation, and local import (header-only,
// mirrors model/Models.h and ocr/OcrModel.h so Linux/Windows/macOS settings windows share one
// single source of truth without linking the full engine).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include "common/Sha256.h"

namespace ProjectKey::ThirdPartyModels {

// Values stored in Setting::kSelectionModel.
enum class SelectionModel : int {
  kBuiltIn = 0,  // Project Key built-in / downloaded models
  kShanjie = 1,  // 善解輸入法（BopoMola）5-file model pack
};

// Subfolder under the platform's user data directory storing installed third-party model packs:
//   <userData>/third-party/<pack.folder>/<version>/
inline constexpr char kRootFolder[] = "third-party";
inline constexpr char kImportedVersion[] = "imported";

struct Asset {
  const char* file;
  const char* url;
  const char* sha256;
  uint64_t size;
};

// Official BopoMola (善解輸入法) v1.4.0 5-file model pack (CC BY-SA 4.0).
// Source: https://github.com/Nanako0129/BopoMola/blob/main/data/models.tsv
inline constexpr char kShanjieFolder[] = "shanjie";
inline constexpr char kShanjieVersion[] = "1.4.0";

inline constexpr std::array<Asset, 5> kShanjieAssets = {{
    {"bigram.sjlm",
     "https://github.com/Nanako0129/BopoMola/releases/download/sj-lm-8-18m/bigram.sjlm",
     "9b7d6f95b3f10b4faf43a621e9d532b56d2f1728536e3ddc42a4200b9943606b", 90452619ULL},
    {"classes.sjc",
     "https://github.com/Nanako0129/BopoMola/releases/download/sj-wc-7-512c/classes.sjc",
     "94f421fc602c836d9d24a44eeebde73b36bc4651d0063288734634f23418647f", 8626526ULL},
    {"kn.sjkn",
     "https://github.com/Nanako0129/BopoMola/releases/download/sj-kn-3-650k/kn.sjkn",
     "35256dc82134403ed77d51421cc3872ab0664a44175d93ab7473e68c8391c49b", 2601932ULL},
    {"trigram.sjt3",
     "https://github.com/Nanako0129/BopoMola/releases/download/sj-cx-4-11m/trigram.sjt3",
     "f4407990cd682597df2f943463134900c1d057d757a92b75b7a50bd64e2a0146", 71963778ULL},
    {"tinylm.sjtl",
     "https://github.com/Nanako0129/BopoMola/releases/download/sj-sr-11-31m/tinylm.sjtl",
     "b871e095a0a1aea99a9d8b86cc8a781c4539854173d5970dc0c304af3530c35b", 30927940ULL},
}};

inline constexpr uint64_t ShanjieTotalBytes() {
  uint64_t total = 0;
  for (const Asset& asset : kShanjieAssets) total += asset.size;
  return total;
}

inline std::filesystem::path PackRoot(const std::filesystem::path& userDataDir, std::string_view folder) {
  if (userDataDir.empty()) return {};
  return userDataDir / kRootFolder / folder;
}

inline std::filesystem::path ShanjieRoot(const std::filesystem::path& userDataDir) {
  return PackRoot(userDataDir, kShanjieFolder);
}

inline std::string VersionIn(const std::filesystem::path& dir) {
  std::ifstream file(dir / "models-version.txt");
  std::string version;
  file >> version;
  return version;
}

inline bool IsImportedVersion(std::string_view version) {
  return version == kImportedVersion ||
         (version.size() > 9 && version.starts_with("imported-") &&
          std::all_of(version.begin() + 9, version.end(), [](char c) { return c >= '0' && c <= '9'; }));
}

namespace detail {

inline uint16_t ReadLe16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t ReadLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t ReadLe64(const uint8_t* p) {
  return static_cast<uint64_t>(ReadLe32(p)) | (static_cast<uint64_t>(ReadLe32(p + 4)) << 32);
}

inline double ReadLeF64(const uint8_t* p) {
  return std::bit_cast<double>(ReadLe64(p));
}

inline bool AddChecked(uint64_t& acc, uint64_t count, uint64_t elemSize, uint64_t limit) {
  if (elemSize != 0 && count > (limit - acc) / elemSize) return false;
  acc += count * elemSize;
  return true;
}

inline uint64_t ParseImportedSeq(std::string_view version) {
  if (version == kImportedVersion) return 0;
  if (version.size() <= 9 || !version.starts_with("imported-")) return 0;
  uint64_t seq = 0;
  for (size_t i = 9; i < version.size(); ++i) {
    char c = version[i];
    if (c < '0' || c > '9') return 0;
    seq = seq * 10 + static_cast<uint64_t>(c - '0');
  }
  return seq;
}

// Numeric comparison for dotted version strings (e.g. "1.10.0" > "1.4.0").
inline int CompareSemver(std::string_view a, std::string_view b) {
  size_t ia = 0, ib = 0;
  while (ia < a.size() || ib < b.size()) {
    uint64_t na = 0, nb = 0;
    bool da = false, db = false;
    while (ia < a.size() && a[ia] != '.') {
      if (a[ia] < '0' || a[ia] > '9') return a < b ? -1 : (a > b ? 1 : 0);
      na = na * 10 + static_cast<uint64_t>(a[ia++] - '0');
      da = true;
    }
    while (ib < b.size() && b[ib] != '.') {
      if (b[ib] < '0' || b[ib] > '9') return a < b ? -1 : (a > b ? 1 : 0);
      nb = nb * 10 + static_cast<uint64_t>(b[ib++] - '0');
      db = true;
    }
    if (ia < a.size() && a[ia] == '.') ++ia;
    if (ib < b.size() && b[ib] == '.') ++ib;
    if (!da && !db) break;
    if (na != nb) return na < nb ? -1 : 1;
  }
  return 0;
}

// True if `candidate` should take precedence over `current`.
inline bool IsNewerShanjieVersion(std::string_view candidate, std::string_view current) {
  if (current.empty()) return true;
  const bool candImp = IsImportedVersion(candidate);
  const bool curImp = IsImportedVersion(current);
  if (candImp && curImp) return ParseImportedSeq(candidate) > ParseImportedSeq(current);
  if (candImp != curImp) return candImp;
  return CompareSemver(candidate, current) > 0;
}

inline bool ReadHeader(const std::filesystem::path& file, uint8_t* buf, size_t want, uint64_t& fileSize) {
  std::error_code ec;
  fileSize = std::filesystem::file_size(file, ec);
  if (ec || fileSize < want) return false;
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  in.read(reinterpret_cast<char*>(buf), static_cast<std::streamsize>(want));
  return in.gcount() == static_cast<std::streamsize>(want);
}

inline bool ValidateBigramFile(const std::filesystem::path& file, uint32_t& vocabOut, Sha256::Digest& shaOut) {
  uint8_t head[96]{};
  uint64_t fileSize = 0;
  if (!ReadHeader(file, head, 36, fileSize)) return false;
  if (std::memcmp(head, "SJLM0001", 8) == 0) {
    const uint32_t v = ReadLe32(head + 8);
    const uint64_t n = ReadLe64(head + 12);
    const double d = ReadLeF64(head + 28);
    if (v < 2 || v > (fileSize - 36) / 10 || n == 0 || !std::isfinite(d) || d <= 0.0) return false;
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    in.seekg(36, std::ios::beg);
    uint64_t pos = 36;
    for (uint32_t i = 0; i < v; ++i) {
      uint8_t lb[2]{};
      if (pos + 2 > fileSize || !in.read(reinterpret_cast<char*>(lb), 2)) return false;
      uint16_t len = ReadLe16(lb);
      pos += 2;
      if (len > fileSize - pos) return false;
      if (i == 0 || i == 1) {
        if (len > 8) return false;
        char w[8]{};
        if (!in.read(w, len)) return false;
        const std::string_view sv(w, len);
        if ((i == 0 && sv != "<s>") || (i == 1 && sv != "</s>")) return false;
      } else {
        in.seekg(len, std::ios::cur);
        if (!in) return false;
      }
      pos += len;
    }
    if (!AddChecked(pos, v, 8, fileSize) || pos + 4 > fileSize) return false;
    in.seekg(static_cast<std::streamoff>(pos), std::ios::beg);
    uint8_t cb[4]{};
    if (!in.read(reinterpret_cast<char*>(cb), 4)) return false;
    const uint32_t c = ReadLe32(cb);
    pos += 4;
    if (c > v) return false;
    if (!AddChecked(pos, c, 4, fileSize) || !AddChecked(pos, c, 8, fileSize) ||
        !AddChecked(pos, static_cast<uint64_t>(c) + 1, 4, fileSize) || pos + 4 > fileSize) {
      return false;
    }
    in.seekg(static_cast<std::streamoff>(pos), std::ios::beg);
    uint8_t eb[4]{};
    if (!in.read(reinterpret_cast<char*>(eb), 4)) return false;
    const uint32_t e = ReadLe32(eb);
    pos += 4;
    if (!AddChecked(pos, e, 4, fileSize) || !AddChecked(pos, e, 4, fileSize) || pos != fileSize) return false;
    vocabOut = v;
  } else if (std::memcmp(head, "SJLM0002", 8) == 0) {
    if (!ReadHeader(file, head, 96, fileSize)) return false;
    const uint32_t v = ReadLe32(head + 8);
    const uint32_t c = ReadLe32(head + 12);
    const uint32_t e = ReadLe32(head + 16);
    const uint32_t flags = ReadLe32(head + 20);
    const uint64_t n = ReadLe64(head + 24);
    const double d = ReadLeF64(head + 40);
    const uint32_t vocabBytes = ReadLe32(head + 48);
    const uint32_t nOvUni = ReadLe32(head + 52);
    const uint32_t nOvTot = ReadLe32(head + 56);
    const uint32_t nOvCnt = ReadLe32(head + 60);
    const uint32_t nHiBack = ReadLe32(head + 64);
    if (flags != 0 || v < 2 || v > (1u << 24) || c > v || n == 0 || !std::isfinite(d) || d <= 0.0) return false;
    if (nOvUni > v || nOvTot > c || nOvCnt > e || nHiBack > c) return false;
    for (size_t i = 68; i < 96; ++i) {
      if (head[i] != 0) return false;
    }
    uint64_t p = 96;
    if (!AddChecked(p, static_cast<uint64_t>(v) + 1, 4, fileSize) || !AddChecked(p, vocabBytes, 1, fileSize) ||
        !AddChecked(p, v, 1, fileSize) || !AddChecked(p, nOvUni, 4, fileSize) || !AddChecked(p, nOvUni, 8, fileSize) ||
        !AddChecked(p, static_cast<uint64_t>(v) + 1, 4, fileSize) || !AddChecked(p, v, 1, fileSize) ||
        !AddChecked(p, nOvTot, 4, fileSize) || !AddChecked(p, nOvTot, 8, fileSize) ||
        !AddChecked(p, e, 4, fileSize) || !AddChecked(p, nOvCnt, 4, fileSize) || !AddChecked(p, nOvCnt, 4, fileSize) ||
        !AddChecked(p, nHiBack, 4, fileSize) || !AddChecked(p, nHiBack, 8, fileSize) || p != fileSize) {
      return false;
    }
    vocabOut = v;
  } else {
    return false;
  }
  return Sha256::HashFile(file, shaOut);
}

inline bool ValidateClassesFile(const std::filesystem::path& file, uint32_t expectedV,
                                const Sha256::Digest& expectedSha) {
  uint8_t head[56]{};
  uint64_t fileSize = 0;
  if (!ReadHeader(file, head, 56, fileSize)) return false;
  if (std::memcmp(head, "SJCL0001", 8) != 0) return false;
  if (std::memcmp(head + 8, expectedSha.data(), 32) != 0) return false;
  const uint32_t k = ReadLe32(head + 40);
  const double mu = ReadLeF64(head + 44);
  const uint32_t v = ReadLe32(head + 52);
  if (v != expectedV || k > 65530 || !std::isfinite(mu) || mu < 0.0 || mu > 1.0) return false;
  const uint64_t k3 = static_cast<uint64_t>(k) + 3ULL;
  uint64_t p = 56;
  return AddChecked(p, v, 2, fileSize) && AddChecked(p, v, 8, fileSize) && AddChecked(p, k3 * k3, 8, fileSize) &&
         p == fileSize;
}

inline bool ValidateKnFile(const std::filesystem::path& file, uint32_t expectedV, const Sha256::Digest& expectedSha,
                           Sha256::Digest& knShaOut) {
  uint8_t head[64]{};
  uint64_t fileSize = 0;
  if (!ReadHeader(file, head, 64, fileSize)) return false;
  if (std::memcmp(head, "SJKN0002", 8) != 0) return false;
  const uint32_t v = ReadLe32(head + 8);
  if (v != expectedV || std::memcmp(head + 12, expectedSha.data(), 32) != 0) return false;
  const double beta = ReadLeF64(head + 48);
  const uint64_t total = ReadLe64(head + 56);
  if (!std::isfinite(beta) || beta < 0.0 || beta > 1.0 || total == 0) return false;
  uint64_t p = 64;
  if (!AddChecked(p, expectedV, 4, fileSize) || p != fileSize) return false;
  return Sha256::HashFile(file, knShaOut);
}

inline bool ValidateTrigramFile(const std::filesystem::path& file, uint32_t expectedV,
                                const Sha256::Digest& expectedSha) {
  uint8_t head[88]{};
  uint64_t fileSize = 0;
  if (!ReadHeader(file, head, 60, fileSize)) return false;
  const uint32_t v = ReadLe32(head + 8);
  const double d = ReadLeF64(head + 12);
  if (v != expectedV || d != 0.75 || std::memcmp(head + 20, expectedSha.data(), 32) != 0) return false;
  const uint32_t c = ReadLe32(head + 52);
  const uint32_t e = ReadLe32(head + 56);
  if (std::memcmp(head, "SJT30001", 8) == 0) {
    uint64_t p = 60;
    return AddChecked(p, c, 8, fileSize) && AddChecked(p, c, 8, fileSize) &&
           AddChecked(p, static_cast<uint64_t>(c) + 1, 4, fileSize) && AddChecked(p, e, 4, fileSize) &&
           AddChecked(p, e, 4, fileSize) && p == fileSize;
  }
  if (std::memcmp(head, "SJT30002", 8) == 0) {
    if (!ReadHeader(file, head, 88, fileSize)) return false;
    const uint32_t flags = ReadLe32(head + 60);
    const uint32_t uLen = ReadLe32(head + 64);
    const uint32_t nOvTot = ReadLe32(head + 68);
    const uint32_t nOvDeg = ReadLe32(head + 72);
    const uint32_t nOvCnt = ReadLe32(head + 76);
    const uint32_t nHiBack = ReadLe32(head + 80);
    const uint32_t reserved = ReadLe32(head + 84);
    if (v == 0 || v > (1u << 24) || (flags & ~1u) != 0 || reserved != 0) return false;
    const bool denseU = (flags & 1u) != 0;
    if (denseU) {
      if (uLen != v) return false;
    } else if (uLen > v || uLen > c || ((c == 0) != (uLen == 0))) {
      return false;
    }
    if (nOvTot > c || nOvDeg > c || nOvCnt > e || nHiBack > c) return false;
    const uint64_t bBlocks = static_cast<uint64_t>(c) / 64ULL + 1ULL;
    uint64_t p = 88;
    if (!denseU && !AddChecked(p, uLen, 4, fileSize)) return false;
    return AddChecked(p, static_cast<uint64_t>(uLen) + 1, 4, fileSize) && AddChecked(p, c, 3, fileSize) &&
           AddChecked(p, c, 1, fileSize) && AddChecked(p, nOvTot, 4, fileSize) && AddChecked(p, nOvTot, 8, fileSize) &&
           AddChecked(p, bBlocks, 4, fileSize) && AddChecked(p, c, 1, fileSize) &&
           AddChecked(p, nOvDeg, 4, fileSize) && AddChecked(p, nOvDeg, 4, fileSize) && AddChecked(p, e, 3, fileSize) &&
           AddChecked(p, e, 1, fileSize) && AddChecked(p, nOvCnt, 4, fileSize) && AddChecked(p, nOvCnt, 4, fileSize) &&
           AddChecked(p, nHiBack, 4, fileSize) && AddChecked(p, nHiBack, 8, fileSize) && p == fileSize;
  }
  return false;
}

inline bool ValidateTinyLmFile(const std::filesystem::path& file, const std::optional<Sha256::Digest>& expectedNgSha,
                               const std::optional<Sha256::Digest>& expectedKnSha) {
  constexpr uint64_t kMaxSjtlFile = 64ULL * 1024ULL * 1024ULL;
  uint8_t head[256]{};
  uint64_t fileSize = 0;
  if (!ReadHeader(file, head, 100, fileSize) || fileSize > kMaxSjtlFile) return false;
  if (std::memcmp(head, "SJTL000", 7) != 0 || head[7] < '1' || head[7] > '7') return false;
  const uint32_t ver = static_cast<uint32_t>(head[7] - '0');
  if (ReadLe32(head + 8) != ver) return false;
  size_t headerLen = 100;
  if (ver == 2) headerLen = 116;
  else if (ver == 3) headerLen = 212;
  else if (ver == 4) headerLen = 244;
  else if (ver == 5) headerLen = 248;
  else if (ver >= 6) headerLen = 256;
  if (!ReadHeader(file, head, headerLen, fileSize)) return false;

  const uint32_t wtype = ReadLe32(head + 12);
  const uint32_t layers = ReadLe32(head + 16);
  const uint32_t heads = ReadLe32(head + 20);
  const uint32_t embd = ReadLe32(head + 24);
  const uint32_t ctx = ReadLe32(head + 28);
  const uint32_t vocab = ReadLe32(head + 32);
  if (wtype > 1 || layers == 0 || layers > 64 || heads == 0 || embd == 0 || embd > 2048 || (embd % heads) != 0 ||
      ctx < 2 || ctx > 1024 || vocab < 3 || vocab > 65536) {
    return false;
  }
  constexpr double kMaxDelta = 1000.0;
  auto validParams = [&](double alpha, double tau, double delta) {
    return std::isfinite(alpha) && !std::isnan(tau) && delta >= 0.0 && delta <= kMaxDelta;
  };
  const double chatDelta = ver >= 2 ? ReadLeF64(head + 100) : 0.0;
  const double formalDelta = ver >= 2 ? ReadLeF64(head + 108) : 0.0;
  if (!validParams(ReadLeF64(head + 36), ReadLeF64(head + 44), chatDelta) ||
      !validParams(ReadLeF64(head + 52), ReadLeF64(head + 60), formalDelta)) {
    return false;
  }
  if (ver >= 3) {
    for (size_t off : {size_t{116}, size_t{140}, size_t{164}, size_t{188}}) {
      if (!validParams(ReadLeF64(head + off), ReadLeF64(head + off + 8), ReadLeF64(head + off + 16))) return false;
    }
  }
  if (ver >= 5) {
    const uint32_t l = ReadLe32(head + 244);
    if (l == 0 || l > ctx - 2) return false;
  }
  bool hasSep = false, hasEos = false;
  if (ver == 6) {
    const uint32_t flags = ReadLe32(head + 248), k = ReadLe32(head + 252);
    if (flags == 0) {
      if (k != 0) return false;
    } else if (flags == 1) {
      if (k == 0 || k > ctx - 2) return false;
      hasSep = true;
    } else {
      return false;
    }
  } else if (ver == 7) {
    const uint32_t flags = ReadLe32(head + 248), k = ReadLe32(head + 252);
    if (flags != 3u || k == 0 || k > ctx - 2) return false;
    hasSep = hasEos = true;
  }
  const uint32_t specials = 3u + (hasSep ? 1u : 0u) + (hasEos ? 1u : 0u);
  if (vocab < specials) return false;
  const uint32_t nChars = vocab - specials;
  const bool int8 = (wtype == 1);
  auto matBytes = [&](uint64_t r, uint64_t c) -> uint64_t {
    return int8 ? (r * c + r * 4ULL) : (r * c * 4ULL);
  };
  const uint64_t d64 = embd;
  const uint64_t layerBytes =
      4ULL * d64 * 4ULL + matBytes(d64, 3ULL * d64) + 3ULL * d64 * 4ULL + matBytes(d64, d64) + d64 * 4ULL +
      matBytes(d64, 4ULL * d64) + 4ULL * d64 * 4ULL + matBytes(4ULL * d64, d64) + d64 * 4ULL;
  const uint64_t expectedSize = static_cast<uint64_t>(headerLen) + static_cast<uint64_t>(nChars) * 4ULL +
                                matBytes(vocab, d64) + matBytes(ctx, d64) + 2ULL * d64 * 4ULL +
                                static_cast<uint64_t>(layers) * layerBytes;
  if (expectedSize != fileSize) return false;

  if (expectedNgSha) {
    if (std::memcmp(head + 68, expectedNgSha->data(), 32) != 0) return false;
    if (ver >= 4) {
      bool allZero = true;
      for (size_t i = 0; i < 32; ++i) {
        if (head[212 + i] != 0) {
          allZero = false;
          break;
        }
      }
      if (!allZero) {
        if (!expectedKnSha || std::memcmp(head + 212, expectedKnSha->data(), 32) != 0) return false;
      } else if (expectedKnSha) {
        return false;
      }
    }
  }
  return true;
}

}  // namespace detail

inline bool HasMagicPrefix(const std::filesystem::path& file, std::string_view prefix) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  char buf[8]{};
  in.read(buf, static_cast<std::streamsize>(prefix.size()));
  return in.gcount() == static_cast<std::streamsize>(prefix.size()) &&
         std::memcmp(buf, prefix.data(), prefix.size()) == 0;
}

// Fast structural pre-check used during directory discovery.
inline bool HasValidShanjieFiles(const std::filesystem::path& dir) {
  std::error_code ec;
  const bool hasBigram = std::filesystem::is_regular_file(dir / "bigram.sjlm", ec);
  const bool hasTinyLm = std::filesystem::is_regular_file(dir / "tinylm.sjtl", ec);
  if (!hasBigram && !hasTinyLm) return false;
  if (hasBigram && !HasMagicPrefix(dir / "bigram.sjlm", "SJLM")) return false;
  if (hasTinyLm && !HasMagicPrefix(dir / "tinylm.sjtl", "SJTL")) return false;
  if (std::filesystem::is_regular_file(dir / "classes.sjc", ec) &&
      (!hasBigram || !HasMagicPrefix(dir / "classes.sjc", "SJCL"))) {
    return false;
  }
  if (std::filesystem::is_regular_file(dir / "kn.sjkn", ec) &&
      (!hasBigram || !HasMagicPrefix(dir / "kn.sjkn", "SJKN"))) {
    return false;
  }
  if (std::filesystem::is_regular_file(dir / "trigram.sjt3", ec) &&
      (!hasBigram || !HasMagicPrefix(dir / "trigram.sjt3", "SJT3"))) {
    return false;
  }
  return true;
}

// Full structural, size, and SHA-256 cross-validation of a staged Shanjie pack directory.
inline bool ValidateShanjiePack(const std::filesystem::path& dir, std::string& errorOut) {
  errorOut.clear();
  std::error_code ec;
  const bool hasBigram = std::filesystem::is_regular_file(dir / "bigram.sjlm", ec);
  const bool hasClasses = std::filesystem::is_regular_file(dir / "classes.sjc", ec);
  const bool hasKn = std::filesystem::is_regular_file(dir / "kn.sjkn", ec);
  const bool hasTri = std::filesystem::is_regular_file(dir / "trigram.sjt3", ec);
  const bool hasTiny = std::filesystem::is_regular_file(dir / "tinylm.sjtl", ec);
  if (!hasBigram && !hasTiny) {
    errorOut = "資料夾中找不到有效的善解模型檔";
    return false;
  }
  if (!hasBigram && (hasClasses || hasKn || hasTri)) {
    errorOut = "模型檔損毀或彼此不符";
    return false;
  }
  uint32_t bigramV = 0;
  std::optional<Sha256::Digest> ngSha;
  std::optional<Sha256::Digest> knSha;
  if (hasBigram) {
    Sha256::Digest sha{};
    if (!detail::ValidateBigramFile(dir / "bigram.sjlm", bigramV, sha)) {
      errorOut = "模型檔損毀或彼此不符";
      return false;
    }
    ngSha = sha;
  }
  if (hasClasses && !detail::ValidateClassesFile(dir / "classes.sjc", bigramV, *ngSha)) {
    errorOut = "模型檔損毀或彼此不符";
    return false;
  }
  if (hasKn) {
    Sha256::Digest sha{};
    if (!detail::ValidateKnFile(dir / "kn.sjkn", bigramV, *ngSha, sha)) {
      errorOut = "模型檔損毀或彼此不符";
      return false;
    }
    knSha = sha;
  }
  if (hasTri && !detail::ValidateTrigramFile(dir / "trigram.sjt3", bigramV, *ngSha)) {
    errorOut = "模型檔損毀或彼此不符";
    return false;
  }
  if (hasTiny && !detail::ValidateTinyLmFile(dir / "tinylm.sjtl", ngSha, knSha)) {
    errorOut = "模型檔損毀或彼此不符";
    return false;
  }
  return true;
}

// Returns the active installed Shanjie model directory under <userData>/third-party/shanjie,
// preferring the newest valid version folder whose models-version.txt matches its directory name.
inline std::filesystem::path FindInstalledShanjie(const std::filesystem::path& userDataDir) {
  const std::filesystem::path base = ShanjieRoot(userDataDir);
  if (base.empty()) return {};
  std::filesystem::path newest;
  std::string newestVersion;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(base, ec)) {
    if (!entry.is_directory(ec)) continue;
    const std::string version = VersionIn(entry.path());
    if (version.empty() || version != entry.path().filename().string()) continue;
    if (!HasValidShanjieFiles(entry.path())) continue;
    if (detail::IsNewerShanjieVersion(version, newestVersion)) {
      newest = entry.path();
      newestVersion = version;
    }
  }
  return newest;
}

// Returns "imported" for any imported pack, the semver string (e.g. "1.4.0") for a downloaded pack,
// or an empty string when no valid Shanjie pack is installed.
inline std::string InstalledShanjieVersion(const std::filesystem::path& userDataDir) {
  const std::filesystem::path dir = FindInstalledShanjie(userDataDir);
  if (dir.empty()) return {};
  const std::string ver = VersionIn(dir);
  return IsImportedVersion(ver) ? std::string(kImportedVersion) : ver;
}

// Deactivates and best-effort removes any imported Shanjie pack folders (e.g. after downloading an
// official release). Deleting models-version.txt first succeeds on Windows even while model files
// in the old folder are still memory-mapped by the server.
inline void DeactivateShanjieImported(const std::filesystem::path& userDataDir) {
  const std::filesystem::path base = ShanjieRoot(userDataDir);
  if (base.empty()) return;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(base, ec)) {
    if (!entry.is_directory(ec)) continue;
    const std::string name = entry.path().filename().string();
    if (!IsImportedVersion(name)) continue;
    std::error_code rmEc;
    std::filesystem::remove(entry.path() / "models-version.txt", rmEc);
    std::filesystem::remove_all(entry.path(), rmEc);
  }
}

// Copies and validates recognized Shanjie model files from `srcDir` into a fresh uniquely named
// `<userData>/third-party/shanjie/imported-<seq>` folder so re-importing succeeds on Windows even
// while the previously imported pack is still memory-mapped by the running server.
inline bool ImportShanjieDirectory(const std::filesystem::path& srcDir,
                                   const std::filesystem::path& userDataDir,
                                   std::string& errorOut) {
  errorOut.clear();
  if (!HasValidShanjieFiles(srcDir)) {
    errorOut = "資料夾中找不到有效的善解模型檔";
    return false;
  }
  const std::filesystem::path base = ShanjieRoot(userDataDir);
  if (base.empty()) {
    errorOut = "匯入失敗";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(base, ec);
  if (ec) {
    errorOut = "匯入失敗";
    return false;
  }
  uint64_t nextSeq = 1;
  for (const auto& entry : std::filesystem::directory_iterator(base, ec)) {
    const std::string name = entry.path().filename().string();
    if (IsImportedVersion(name)) {
      nextSeq = std::max(nextSeq, detail::ParseImportedSeq(name) + 1);
    }
  }
  ec.clear();
  const std::string versionName = std::string(kImportedVersion) + "-" + std::to_string(nextSeq);
  const std::filesystem::path partial = base / (versionName + ".partial");
  const std::filesystem::path target = base / versionName;
  std::filesystem::remove_all(partial, ec);
  ec.clear();
  std::filesystem::create_directories(partial, ec);
  if (ec) {
    errorOut = "匯入失敗";
    return false;
  }
  for (const Asset& asset : kShanjieAssets) {
    const std::filesystem::path src = srcDir / asset.file;
    if (!std::filesystem::is_regular_file(src, ec)) continue;
    std::filesystem::copy_file(src, partial / asset.file, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
      std::filesystem::remove_all(partial, ec);
      errorOut = "匯入失敗";
      return false;
    }
  }
  if (!ValidateShanjiePack(partial, errorOut)) {
    std::filesystem::remove_all(partial, ec);
    return false;
  }
  {
    std::ofstream ver(partial / "models-version.txt", std::ios::binary | std::ios::trunc);
    ver << versionName << "\n";
    if (!ver) {
      std::filesystem::remove_all(partial, ec);
      errorOut = "匯入失敗";
      return false;
    }
  }
  std::filesystem::rename(partial, target, ec);
  if (ec) {
    std::filesystem::remove_all(partial, ec);
    errorOut = "匯入失敗";
    return false;
  }
  // Deactivate older imported folders immediately by deleting models-version.txt (never mapped),
  // then best-effort remove them (any still-mapped folder on Windows is cleaned up on a later pass).
  for (const auto& entry : std::filesystem::directory_iterator(base, ec)) {
    if (!entry.is_directory(ec)) continue;
    const std::string name = entry.path().filename().string();
    if (name == versionName || !IsImportedVersion(name)) continue;
    std::error_code rmEc;
    std::filesystem::remove(entry.path() / "models-version.txt", rmEc);
    std::filesystem::remove_all(entry.path(), rmEc);
  }
  return true;
}

}  // namespace ProjectKey::ThirdPartyModels
