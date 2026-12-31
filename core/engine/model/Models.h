// Which dictionary and context models (tools/bigram-trainer) to use: the ones installed with the
// input method, or a newer release the settings window downloaded. Header-only so the Linux
// settings windows, which do not link the engine, show the version the engine uses.
#pragma once

#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

namespace ProjectKey {

// GitHub release tag prefix for downloadable dictionary and context models (tools/bigram-trainer/fetch-models.sh).
// Bumped from "modelsv2-" to "modelsv3-" (not starting with "models-" or "modelsv2-") for the multi-stage
// Route 1 reranker pack (PKSM0003 16L + PKBM0003 phonetic 24L + PKRR0001 reward 24L + PKBP0001 BPE 20L)
// so older installed releases never download formats their engine cannot load.
inline constexpr const char* kModelsReleasePrefix = "modelsv3-";

// Complete modelsv3-* release asset set required before an in-app updater accepts and activates a release.
inline constexpr std::array<const char*, 10> kModelsRequiredFiles = {
    "data.txt",   "bigram.bin", "chars.bin",          "sentence.bin",         "bidir.bin",
    "reward.bin", "pkbpe.bin",  "MODELS-NOTICE.txt",  "LICENSE-LGPL-2.1.txt", "Apache-2.0.txt",
};

inline bool IsModelsReleaseDate(std::string_view date) {
  if (date.size() != 10) return false;
  for (size_t i = 0; i < date.size(); ++i) {
    const bool hyphen = (i == 4 || i == 7);
    if (hyphen ? date[i] != '-' : (date[i] < '0' || date[i] > '9')) return false;
  }
  return true;
}

// The date the models in dir were released or trained (models-version.txt, from
// fetch-models.sh or train.sh), or empty when dir has none.
inline std::string ModelsVersion(const std::filesystem::path& dir) {
  std::ifstream file(dir / "models-version.txt");
  std::string version;
  file >> version;
  return version;
}

// The newest complete YYYY-MM-DD release under downloaded, or empty when there is none.
inline std::filesystem::path NewestDownload(const std::filesystem::path& downloaded) {
  std::filesystem::path newest;
  std::string newestVersion;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(downloaded, error)) {
    std::string version = ModelsVersion(entry.path());
    if (IsModelsReleaseDate(version) && version == entry.path().filename().string() && version > newestVersion) {
      newest = entry.path();
      newestVersion = version;
    }
  }
  return newest;
}

// The folder to load data.txt, bigram.bin and chars.bin from: the newest release under downloaded
// when it is newer than bundled's, else bundled. The settings windows download a release into
// downloaded/<date>.partial, write models-version.txt last and rename the folder to <date>, so a
// folder named by its own version is complete.
inline std::filesystem::path ModelsDirectory(const std::filesystem::path& bundled, const std::filesystem::path& downloaded) {
  std::filesystem::path newest = NewestDownload(downloaded);
  return !newest.empty() && ModelsVersion(newest) > ModelsVersion(bundled) ? newest : bundled;
}

}  // namespace ProjectKey
