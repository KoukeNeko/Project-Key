// Shared data model, validation, encrypted file I/O, and RFC 4180 CSV import/export for text
// snippets (#275). Lives in common/ so the engine and every desktop settings window share one
// source of truth.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ProjectKey {

inline constexpr char kTextSnippetsFile[] = "snippets.txt";
inline constexpr size_t kMaxSnippetCodeBytes = 64;
inline constexpr size_t kMaxSnippetTextBytes = 4096;
inline constexpr size_t kMaxSnippetCount = 5000;
// Must exceed worst-case FormatSnippetsCsv output of any kMaxSnippetStorageBytes set
// (all-quote escaping doubles bytes + header/delimiters <= ~16.02 MiB).
inline constexpr size_t kMaxSnippetCsvBytes = 20 * 1024 * 1024;
inline constexpr size_t kMaxSnippetStorageBytes = 8 * 1024 * 1024;
inline constexpr size_t kMaxSnippetPreviewDisplayRows = 200;

struct TextSnippet {
  std::string code;  // normalized lowercase ASCII printable non-whitespace (1..64 bytes)
  std::string text;  // UTF-8 expansion text (1..4096 bytes, may contain '\n')
  bool operator==(const TextSnippet&) const = default;
};

enum class SnippetConflictPolicy : int {
  kSkip = 0,
  kOverwrite = 1,
  kReplaceAll = 2,
};

enum class SnippetCsvStatus : int {
  kOk = 0,
  kTooLarge = 1,
  kInvalidUtf8 = 2,
  kEmpty = 3,
};

enum class SnippetImportRowKind : int {
  kAdd = 0,
  kDuplicate = 1,
  kError = 2,
};

struct SnippetImportRow {
  size_t lineNumber = 0;  // 1-based line number in the CSV file
  std::string code;
  std::string text;
  std::string existingText;  // populated when kind == kDuplicate
  SnippetImportRowKind kind = SnippetImportRowKind::kAdd;
  std::string error;  // static translation key when kind == kError
  bool operator==(const SnippetImportRow&) const = default;
};

struct SnippetCsvPreview {
  SnippetCsvStatus status = SnippetCsvStatus::kOk;
  std::string error;  // static translation key when status != kOk
  bool detectedHeader = false;
  std::vector<SnippetImportRow> rows;
  size_t addCount = 0;
  size_t duplicateCount = 0;
  size_t errorCount = 0;
};

struct SnippetImportResult {
  std::vector<TextSnippet> snippets;
  size_t added = 0;
  size_t updated = 0;
  size_t skipped = 0;
  size_t errors = 0;
  bool limitReached = false;
};

struct TextSnippetIndex {
  std::unordered_map<std::string, std::string> byCode;
  size_t maxCodeLength = 0;

  // Case-insensitive lookup by ASCII code; nullptr if absent or invalid.
  const std::string* find(std::string_view rawCode) const;
};

// Strict RFC 3629 UTF-8 validation rejecting embedded NUL bytes.
bool IsValidSnippetUtf8(std::string_view text);

// Normalizes a snippet code: trims outer ASCII spaces/tabs and lowercases ASCII A-Z.
std::string NormalizeSnippetCode(std::string_view raw);

// Normalizes CRLF/CR line endings in snippet text to LF.
std::string NormalizeSnippetText(std::string_view raw);

// Static translation key describing what is wrong with a code/text, or nullptr when valid.
const char* ValidateSnippetCode(std::string_view raw);
const char* ValidateSnippetText(std::string_view text);

// Storage format: one escaped TSV entry per line ("code\ttext").
std::vector<TextSnippet> ParseSnippetsStorage(std::string_view data);
std::string SerializeSnippetsStorage(const std::vector<TextSnippet>& snippets);

// Builds an O(1) lookup table for runtime expansion in Controller.
TextSnippetIndex BuildTextSnippetIndex(const std::vector<TextSnippet>& snippets);

// Single-line compact preview for the floating candidate/hint bar.
std::string FormatSnippetPreview(std::string_view text, size_t maxCodePoints = 48);

// Detects whether the first non-empty RFC 4180 CSV row looks like a column header.
bool DetectSnippetCsvHeader(std::string_view csvBytes);

// Parses an RFC 4180 UTF-8 CSV and classifies every row against `existing`.
SnippetCsvPreview PreviewSnippetsCsv(std::string_view csvBytes,
                                     const std::vector<TextSnippet>& existing,
                                     bool skipHeader);

// Applies a previously computed CSV preview using the selected conflict policy.
SnippetImportResult ApplySnippetsImport(const std::vector<TextSnippet>& existing,
                                        const SnippetCsvPreview& preview,
                                        SnippetConflictPolicy policy);

// Formats snippets as RFC 4180 CSV with UTF-8 BOM and header ("代碼,內容").
std::string FormatSnippetsCsv(const std::vector<TextSnippet>& snippets);

// JSON serializers for Swift (macOS) and C# (WinUI 3) settings bridges.
std::string SnippetsToJson(const std::vector<TextSnippet>& snippets);
std::string SnippetCsvPreviewToJson(const SnippetCsvPreview& preview);

// Encrypted storage helpers (backed by LearningFile with cross-process locking).
// Sets LearningFile::lastFailure on error and preserves the original file.
bool ReadSnippetsFile(const std::string& path,
                      std::vector<TextSnippet>& snippets,
                      std::string& rawOriginal);

bool SaveSnippetsFile(const std::string& path,
                      const std::string& rawOriginal,
                      const std::vector<TextSnippet>& snippets,
                      std::string* savedRaw = nullptr);

// Reads a user-selected CSV file with strict size validation (<= kMaxSnippetCsvBytes).
// On error, sets `errorKey` to a static translation key and returns false.
bool ReadCsvImportFile(const std::string& path, std::string& bytes, const char*& errorKey);

// Writes exported CSV bytes to a user-selected file.
bool WriteCsvExportFile(const std::string& path, std::string_view bytes);

}  // namespace ProjectKey
