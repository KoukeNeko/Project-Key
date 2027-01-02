// 自訂選字鍵's check and 自訂標點寬度's marks for the settings window: the engine's own (common/Settings.h), so
// the window says what the engine takes.
#include "Returned.h"
#include "common/Settings.h"
#include "common/SymbolKeyboard.h"
#include "common/Utf8.h"
#include "model/Models.h"
#include "model/ThirdPartyModels.h"
#include "ocr/OcrModel.h"

// What is wrong with the keys, in UTF-8; null when they can pick.
extern "C" __declspec(dllexport) char* SelectionKeysError(const char* keys) noexcept {
  return Returned(ProjectKey::SelectionKeysError(keys));
}

extern "C" __declspec(dllexport) int DefaultHalfWidthMarks() noexcept { return ProjectKey::kDefaultHalfWidthMarks; }

// kWidthMarks, a line each, its columns separated by tabs, with an empty line between 標點 and 符號.
extern "C" __declspec(dllexport) char* WidthMarks() noexcept {
  std::string text;
  int index = 0;
  for (const auto& mark : ProjectKey::kWidthMarks) {
    if (index > 0) text += index == ProjectKey::kPunctuationMarks ? "\n\n" : "\n";
    text += std::string(mark[0]) + '\t' + mark[1] + '\t' + mark[2];
    index++;
  }
  return Returned(text);
}

// OCR release manifest (core/engine/ocr/OcrModel.h): folder, release prefix, and required files,
// separated by tabs so Settings/MainWindow.Models.cs keeps no second copy.
extern "C" __declspec(dllexport) char* OcrModelManifest() noexcept {
  std::string text = std::string(ProjectKey::OcrModel::kFolder) + '\t' + ProjectKey::OcrModel::kReleasePrefix;
  for (const char* file : ProjectKey::OcrModel::kRequiredFiles) {
    text += '\t';
    text += file;
  }
  return Returned(text);
}

// Default editable template for symbol-keyboard.txt (core/engine/common/SymbolKeyboard.h).
extern "C" __declspec(dllexport) char* DefaultSymbolKeyboardTemplate() noexcept {
  return Returned(ProjectKey::DefaultSymbolTableTemplate());
}

extern "C" __declspec(dllexport) int ReadSymbolKeyboardText(const wchar_t* file, char** outText, int* outExisted) noexcept {
  if (outText) *outText = nullptr;
  if (outExisted) *outExisted = 0;
  if (!file) return static_cast<int>(ProjectKey::SymbolFileStatus::kReadError);
  try {
    std::string content;
    bool existed = false;
    auto status = ProjectKey::ReadSymbolKeyboardFile(ProjectKey::Utf8(file), content, existed);
    if (status == ProjectKey::SymbolFileStatus::kOk) {
      if (outExisted) *outExisted = existed ? 1 : 0;
      if (outText) {
        auto* buf = static_cast<char*>(CoTaskMemAlloc(content.size() + 1));
        if (!buf) return static_cast<int>(ProjectKey::SymbolFileStatus::kReadError);
        std::copy_n(content.c_str(), content.size() + 1, buf);
        *outText = buf;
      }
    }
    return static_cast<int>(status);
  } catch (...) {
    return static_cast<int>(ProjectKey::SymbolFileStatus::kReadError);
  }
}

extern "C" __declspec(dllexport) int SaveSymbolKeyboardText(const wchar_t* file, const char* expectedOriginal,
                                                            int expectedExisted, const char* text) noexcept {
  if (!file || !expectedOriginal || !text) return static_cast<int>(ProjectKey::SymbolFileStatus::kWriteError);
  try {
    auto status = ProjectKey::SaveSymbolKeyboardFile(ProjectKey::Utf8(file), expectedOriginal, expectedExisted != 0, text);
    return static_cast<int>(status);
  } catch (...) {
    return static_cast<int>(ProjectKey::SymbolFileStatus::kWriteError);
  }
}

extern "C" __declspec(dllexport) int ResetSymbolKeyboardText(const wchar_t* file) noexcept {
  if (!file) return 0;
  try {
    return ProjectKey::ResetSymbolKeyboardFile(ProjectKey::Utf8(file)) ? 1 : 0;
  } catch (...) {
    return 0;
  }
}

extern "C" __declspec(dllexport) char* SymbolKeyboardFileError(int status) noexcept {
  return Returned(ProjectKey::SymbolFileErrorMessage(static_cast<ProjectKey::SymbolFileStatus>(status)));
}

// Dictionary & context model release tag prefix and required assets (core/engine/model/Models.h),
// so MainWindow.Models.cs keeps no second copy.
extern "C" __declspec(dllexport) char* ModelsReleasePrefix() noexcept {
  return Returned(ProjectKey::kModelsReleasePrefix);
}

extern "C" __declspec(dllexport) char* ModelsRequiredFiles() noexcept {
  std::string joined;
  for (size_t i = 0; i < ProjectKey::kModelsRequiredFiles.size(); ++i) {
    if (i) joined += '\t';
    joined += ProjectKey::kModelsRequiredFiles[i];
  }
  return Returned(joined);
}

// Third-party Shanjie (BopoMola) model pack manifest (core/engine/model/ThirdPartyModels.h),
// line 0: rootFolder\tfolder\tversion, lines 1..N: file\turl\tsha256\tsize.
extern "C" __declspec(dllexport) char* ShanjieModelManifest() noexcept {
  std::string text = std::string(ProjectKey::ThirdPartyModels::kRootFolder) + '\t' +
                     ProjectKey::ThirdPartyModels::kShanjieFolder + '\t' +
                     ProjectKey::ThirdPartyModels::kShanjieVersion;
  for (const auto& asset : ProjectKey::ThirdPartyModels::kShanjieAssets) {
    text += '\n';
    text += asset.file;
    text += '\t';
    text += asset.url;
    text += '\t';
    text += asset.sha256;
    text += '\t';
    text += std::to_string(asset.size);
  }
  return Returned(text);
}

extern "C" __declspec(dllexport) char* InstalledShanjieModelVersion(const wchar_t* userDataDir) noexcept {
  if (!userDataDir) return Returned("");
  try {
    return Returned(ProjectKey::ThirdPartyModels::InstalledShanjieVersion(std::filesystem::path(userDataDir)));
  } catch (...) {
    return Returned("");
  }
}

extern "C" __declspec(dllexport) char* ImportShanjieModelDir(const wchar_t* srcDir, const wchar_t* userDataDir) noexcept {
  if (!srcDir || !userDataDir) return Returned("無效的路徑");
  try {
    std::string error;
    if (ProjectKey::ThirdPartyModels::ImportShanjieDirectory(std::filesystem::path(srcDir),
                                                             std::filesystem::path(userDataDir), error)) {
      return Returned("");
    }
    return Returned(error.empty() ? "匯入失敗" : error);
  } catch (...) {
    return Returned("匯入失敗");
  }
}
