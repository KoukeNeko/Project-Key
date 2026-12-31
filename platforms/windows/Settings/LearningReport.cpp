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

std::vector<ProjectKey::TextSnippet> SnippetsFromArrays(const char* const* codes, const char* const* texts, int count) {
  std::vector<ProjectKey::TextSnippet> list;
  if (!codes || !texts || count <= 0) return list;
  list.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    list.push_back({codes[i] ? codes[i] : "", texts[i] ? texts[i] : ""});
  }
  return list;
}

}  // namespace

// Text snippets (#275) bridge for WinUI 3 settings window.
extern "C" __declspec(dllexport) int MaxSnippetCount() noexcept {
  return static_cast<int>(ProjectKey::kMaxSnippetCount);
}

extern "C" __declspec(dllexport) int LoadSnippetsData(const wchar_t* file, char** jsonOut, char** rawOut) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  if (jsonOut) *jsonOut = nullptr;
  if (rawOut) *rawOut = nullptr;
  try {
    std::vector<ProjectKey::TextSnippet> snippets;
    std::string raw;
    if (!ProjectKey::ReadSnippetsFile(ProjectKey::Utf8(file), snippets, raw)) return 0;
    char* json = jsonOut ? CopyUtf8ToCom(ProjectKey::SnippetsToJson(snippets)) : nullptr;
    char* rawCopy = rawOut ? CopyUtf8ToCom(raw) : nullptr;
    if ((jsonOut && !json) || (rawOut && !rawCopy)) {
      if (json) CoTaskMemFree(json);
      if (rawCopy) CoTaskMemFree(rawCopy);
      return 0;
    }
    if (jsonOut) *jsonOut = json;
    if (rawOut) *rawOut = rawCopy;
    return 1;
  } catch (...) {
    return 0;
  }
}

extern "C" __declspec(dllexport) int SaveSnippetsData(const wchar_t* file, const char* rawOriginal,
                                                      const char* const* codes, const char* const* texts, int count,
                                                      char** savedRawOut) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  if (savedRawOut) *savedRawOut = nullptr;
  try {
    auto snippets = SnippetsFromArrays(codes, texts, count);
    std::string saved;
    if (!ProjectKey::SaveSnippetsFile(ProjectKey::Utf8(file), rawOriginal ? rawOriginal : "", snippets, &saved)) return 0;
    // The write has already committed on disk; if copying savedRawOut fails, leave it null so the
    // caller reloads instead of misreporting a completed save as failed.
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

extern "C" __declspec(dllexport) char* PreviewSnippetsCsvJson(const char* csvUtf8,
                                                              const char* const* existingCodes,
                                                              const char* const* existingTexts,
                                                              int existingCount, int skipHeader) noexcept {
  try {
    auto existing = SnippetsFromArrays(existingCodes, existingTexts, existingCount);
    auto preview = ProjectKey::PreviewSnippetsCsv(csvUtf8 ? csvUtf8 : "", existing, skipHeader != 0);
    return CopyUtf8ToCom(ProjectKey::SnippetCsvPreviewToJson(preview));
  } catch (...) {
    return nullptr;
  }
}

extern "C" __declspec(dllexport) char* ApplySnippetsCsvJson(const char* csvUtf8,
                                                            const char* const* existingCodes,
                                                            const char* const* existingTexts,
                                                            int existingCount, int skipHeader, int policy) noexcept {
  ProjectKey::LearningFile::lastFailure = nullptr;
  try {
    auto existing = SnippetsFromArrays(existingCodes, existingTexts, existingCount);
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

extern "C" __declspec(dllexport) char* FormatSnippetsCsvText(const char* const* codes, const char* const* texts,
                                                             int count) noexcept {
  try {
    auto snippets = SnippetsFromArrays(codes, texts, count);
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

// Removes all user learning, phrase, snippet, and statistics files while holding LearningFile::Lock
// so concurrent plaintext migrations cannot re-create a deleted file.
extern "C" __declspec(dllexport) int RemoveUserDataFiles(const wchar_t* folder) noexcept {
  try {
    if (!folder || !*folder) return 1;
    std::filesystem::path dir(folder);
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return !ec ? 1 : 0;
    ProjectKey::LearningFile::Lock lock(ProjectKey::Utf8(dir / ProjectKey::kTextSnippetsFile));
    if (!lock) return 0;
    bool ok = true;
    for (const wchar_t* name : {L"phrases.txt", L"exclude-phrases.txt", L"english-phrases.txt",
                                L"japanese-phrases.txt", L"japanese-exclude-phrases.txt", L"snippets.txt", L"symbol-keyboard.txt",
                                L"personal.txt", L"choices.txt", L"pinyin-choices.txt", L"typing-stats.txt"}) {
      std::error_code removeError;
      std::filesystem::remove(dir / name, removeError);
      if (removeError) ok = false;
    }
    return ok ? 1 : 0;
  } catch (...) {
    return 0;
  }
}
