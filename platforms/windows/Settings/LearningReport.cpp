// 學習紀錄 for the settings window: the engine's own reading and writing of what it learned
// (core/engine/model/LearningRecords.h). The CLR frees the returned UTF-8 buffer with CoTaskMemFree.
#include <windows.h>
#include <objbase.h>
#include <cstring>
#include <sstream>
#include "model/LearningRecords.h"
#include "common/LearningFile.h"
#include "common/TextSnippets.h"

namespace LearningRecords = ProjectKey::LearningRecords;

namespace {

std::vector<std::string> Lines(const char* text) {
  std::vector<std::string> lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) {
    if (!line.empty()) lines.push_back(line);
  }
  return lines;
}

}  // namespace

// A borrowed, static UTF-8 translation key. Read on the calling UI thread.
extern "C" __declspec(dllexport) const char* StorageFailure() noexcept {
  return ProjectKey::LearningFile::lastFailure;
}

extern "C" __declspec(dllexport) char* LearningReport(const wchar_t* folder) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    auto json = LearningRecords::Report(std::filesystem::path(folder));
    if (ProjectKey::LearningFile::lastFailure) return nullptr;
    auto* result = static_cast<char*>(CoTaskMemAlloc(json.size() + 1));
    if (result) std::memcpy(result, json.c_str(), json.size() + 1);
    return result;
  } catch (...) {
    return nullptr;
  }
}

// One "pinyin<TAB>reading<TAB>word" line for each, pinyin 1 or 0; the files keep tabs and newlines out of them.
extern "C" __declspec(dllexport) int ForgetChoices(const wchar_t* folder, const char* lines) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    std::vector<LearningRecords::Choice> choices;
    for (const std::string& line : Lines(lines)) {
      size_t first = line.find('\t'), second = line.find('\t', first + 1);
      if (first == std::string::npos || second == std::string::npos) return 0;
      LearningRecords::Choice choice;
      choice.pinyin = line.substr(0, first) == "1";
      choice.reading = line.substr(first + 1, second - first - 1);
      choice.word = line.substr(second + 1);
      choices.push_back(choice);
    }
    return LearningRecords::ForgetChoices(std::filesystem::path(folder), choices);
  } catch (...) {
    return 0;
  }
}

// One triple a line, as LearningReport gives them.
extern "C" __declspec(dllexport) int ForgetTyped(const wchar_t* folder, const char* lines) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    return LearningRecords::ForgetTyped(std::filesystem::path(folder), Lines(lines));
  } catch (...) {
    return 0;
  }
}

extern "C" __declspec(dllexport) int ClearLearning(const wchar_t* folder) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    return LearningRecords::Clear(std::filesystem::path(folder));
  } catch (...) {
    return 0;
  }
}

extern "C" __declspec(dllexport) char* ReadPhraseText(const wchar_t* file) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    std::string text;
    if (!ProjectKey::LearningFile::Read(ProjectKey::Utf8(file), text, true, ProjectKey::LearningFile::Format::Phrases))
      return nullptr;
    auto* result = static_cast<char*>(CoTaskMemAlloc(text.size() + 1));
    if (result) std::memcpy(result, text.c_str(), text.size() + 1);
    return result;
  } catch (...) {
    return nullptr;
  }
}

extern "C" __declspec(dllexport) int SavePhraseText(const wchar_t* file, const char* original, const char* text) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    return ProjectKey::LearningFile::UpdatePhrases(ProjectKey::Utf8(file), original, text);
  } catch (...) {
    return 0;
  }
}

namespace {

char* CopyUtf8ToCom(const std::string& text) noexcept {
  auto* result = static_cast<char*>(CoTaskMemAlloc(text.size() + 1));
  if (result) std::memcpy(result, text.c_str(), text.size() + 1);
  return result;
}

}  // namespace

// Text snippets (#275) bridge for WinUI 3 settings window.
extern "C" __declspec(dllexport) int LoadSnippetsData(const wchar_t* file, char** jsonOut, char** rawOut) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  if (jsonOut) *jsonOut = nullptr;
  if (rawOut) *rawOut = nullptr;
  try {
    std::vector<ProjectKey::TextSnippet> snippets;
    std::string raw;
    if (!ProjectKey::ReadSnippetsFile(ProjectKey::Utf8(file), snippets, raw)) return 0;
    if (jsonOut) *jsonOut = CopyUtf8ToCom(ProjectKey::SnippetsToJson(snippets));
    if (rawOut) *rawOut = CopyUtf8ToCom(raw);
    return 1;
  } catch (...) {
    return 0;
  }
}

// `serialized` is the internal escaped TSV format (ParseSnippetsStorage).
extern "C" __declspec(dllexport) int SaveSnippetsData(const wchar_t* file, const char* rawOriginal,
                                                      const char* serialized, char** savedRawOut) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  if (savedRawOut) *savedRawOut = nullptr;
  try {
    auto snippets = ProjectKey::ParseSnippetsStorage(serialized ? serialized : "");
    std::string saved;
    if (!ProjectKey::SaveSnippetsFile(ProjectKey::Utf8(file), rawOriginal ? rawOriginal : "", snippets, &saved)) return 0;
    if (savedRawOut) *savedRawOut = CopyUtf8ToCom(saved);
    return 1;
  } catch (...) {
    return 0;
  }
}

extern "C" __declspec(dllexport) const char* ValidateSnippetCodeText(const char* code) noexcept {
  return ProjectKey::ValidateSnippetCode(code ? code : "");
}

extern "C" __declspec(dllexport) const char* ValidateSnippetBodyText(const char* text) noexcept {
  return ProjectKey::ValidateSnippetText(text ? text : "");
}

extern "C" __declspec(dllexport) char* NormalizeSnippetCodeText(const char* code) noexcept {
  try {
    return CopyUtf8ToCom(ProjectKey::NormalizeSnippetCode(code ? code : ""));
  } catch (...) {
    return nullptr;
  }
}

extern "C" __declspec(dllexport) char* ReadCsvImportBytes(const wchar_t* file, const char** errorKeyOut) noexcept {
  if (errorKeyOut) *errorKeyOut = nullptr;
  try {
    std::string bytes;
    const char* err = nullptr;
    if (!ProjectKey::ReadCsvImportFile(ProjectKey::Utf8(file), bytes, err)) {
      if (errorKeyOut) *errorKeyOut = err;
      return nullptr;
    }
    if (!ProjectKey::IsValidSnippetUtf8(bytes)) {
      if (errorKeyOut) *errorKeyOut = "檔案非 UTF-8 編碼，請另存為「CSV UTF-8」後再試";
      return nullptr;
    }
    return CopyUtf8ToCom(bytes);
  } catch (...) {
    if (errorKeyOut) *errorKeyOut = ProjectKey::LearningFile::kReadError;
    return nullptr;
  }
}

extern "C" __declspec(dllexport) int DetectSnippetCsvHeaderText(const char* csvUtf8) noexcept {
  try {
    return ProjectKey::DetectSnippetCsvHeader(csvUtf8 ? csvUtf8 : "") ? 1 : 0;
  } catch (...) {
    return 0;
  }
}

extern "C" __declspec(dllexport) char* PreviewSnippetsCsvJson(const char* csvUtf8, const char* existingSerialized,
                                                              int skipHeader) noexcept {
  try {
    auto existing = ProjectKey::ParseSnippetsStorage(existingSerialized ? existingSerialized : "");
    auto preview = ProjectKey::PreviewSnippetsCsv(csvUtf8 ? csvUtf8 : "", existing, skipHeader != 0);
    return CopyUtf8ToCom(ProjectKey::SnippetCsvPreviewToJson(preview));
  } catch (...) {
    return nullptr;
  }
}

extern "C" __declspec(dllexport) char* ApplySnippetsCsvJson(const char* csvUtf8, const char* existingSerialized,
                                                            int skipHeader, int policy) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    auto existing = ProjectKey::ParseSnippetsStorage(existingSerialized ? existingSerialized : "");
    auto preview = ProjectKey::PreviewSnippetsCsv(csvUtf8 ? csvUtf8 : "", existing, skipHeader != 0);
    if (preview.status != ProjectKey::SnippetCsvStatus::kOk) return nullptr;
    auto applied = ProjectKey::ApplySnippetsImport(existing, preview, static_cast<ProjectKey::SnippetConflictPolicy>(policy));
    if (applied.limitReached) {
      ProjectKey::LearningFile::lastFailure = "已達範本數量上限（5,000 筆）";
      return nullptr;
    }
    return CopyUtf8ToCom(ProjectKey::SnippetsToJson(applied.snippets));
  } catch (...) {
    return nullptr;
  }
}

extern "C" __declspec(dllexport) char* FormatSnippetsCsvText(const char* serialized) noexcept {
  try {
    auto snippets = ProjectKey::ParseSnippetsStorage(serialized ? serialized : "");
    return CopyUtf8ToCom(ProjectKey::FormatSnippetsCsv(snippets));
  } catch (...) {
    return nullptr;
  }
}

extern "C" __declspec(dllexport) int WriteCsvExportBytes(const wchar_t* file, const char* csvUtf8) noexcept {
  try {
    return ProjectKey::WriteCsvExportFile(ProjectKey::Utf8(file), csvUtf8 ? csvUtf8 : "") ? 1 : 0;
  } catch (...) {
    return 0;
  }
}
