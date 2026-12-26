// 自訂選字鍵's check and 自訂標點寬度's marks for the settings window: the engine's own (common/Settings.h), so
// the window says what the engine takes.
#include "Returned.h"
#include "common/Settings.h"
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
