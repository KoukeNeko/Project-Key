#include "common/TextSnippets.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

#include "common/LearningFile.h"
#include "common/PrivateFile.h"
#include "common/Utf8.h"

namespace ProjectKey {

namespace {

constexpr std::string_view kUtf8Bom = "\xef\xbb\xbf";

std::string_view TrimAsciiSpaces(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

std::string ToLowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char ch : s) {
    out.push_back(ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : static_cast<char>(ch));
  }
  return out;
}

std::string EscapeStorageField(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char ch : s) {
    switch (ch) {
      case '\\': out += "\\\\"; break;
      case '\t': out += "\\t"; break;
      case '\r': out += "\\r"; break;
      case '\n': out += "\\n"; break;
      default: out.push_back(ch); break;
    }
  }
  return out;
}

std::string UnescapeStorageField(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      switch (s[i + 1]) {
        case '\\': out.push_back('\\'); ++i; continue;
        case 't': out.push_back('\t'); ++i; continue;
        case 'r': out.push_back('\r'); ++i; continue;
        case 'n': out.push_back('\n'); ++i; continue;
        default: break;
      }
    }
    out.push_back(s[i]);
  }
  return out;
}

struct RawCsvRecord {
  size_t startLine = 1;
  std::vector<std::string> fields;
  bool unclosedQuote = false;
  bool malformedQuote = false;
};

// Streaming RFC 4180 parser that tracks 1-based starting line numbers even across quoted
// multi-line fields without materializing all records in memory up front.
template <typename Callback>
void ForEachRfc4180Record(std::string_view input, Callback&& onRecord) {
  if (input.starts_with(kUtf8Bom)) input.remove_prefix(kUtf8Bom.size());
  size_t pos = 0;
  size_t line = 1;
  const size_t size = input.size();
  RawCsvRecord record;

  while (pos < size) {
    record.startLine = line;
    record.fields.clear();
    record.unclosedQuote = false;
    record.malformedQuote = false;
    bool recordHasContent = false;

    while (true) {
      std::string field;
      if (pos < size && input[pos] == '"') {
        recordHasContent = true;
        ++pos;  // skip opening quote
        bool closed = false;
        while (pos < size) {
          char ch = input[pos++];
          if (ch == '"') {
            if (pos < size && input[pos] == '"') {
              field.push_back('"');
              ++pos;
            } else {
              closed = true;
              break;
            }
          } else {
            if (ch == '\r') {
              if (pos < size && input[pos] == '\n') ++pos;
              field.push_back('\n');
              ++line;
            } else {
              if (ch == '\n') ++line;
              field.push_back(ch);
            }
          }
        }
        if (!closed) record.unclosedQuote = true;
        // RFC 4180 forbids trailing characters after a closing quote before the delimiter or newline.
        while (pos < size && input[pos] != ',' && input[pos] != '\r' && input[pos] != '\n') {
          record.malformedQuote = true;
          ++pos;
        }
      } else {
        while (pos < size && input[pos] != ',' && input[pos] != '\r' && input[pos] != '\n') {
          if (input[pos] == '"') record.malformedQuote = true;
          field.push_back(input[pos++]);
          recordHasContent = true;
        }
      }

      record.fields.push_back(std::move(field));
      if (pos < size && input[pos] == ',') {
        recordHasContent = true;
        ++pos;
        continue;
      }
      if (pos < size && input[pos] == '\r') {
        ++pos;
        if (pos < size && input[pos] == '\n') ++pos;
        ++line;
      } else if (pos < size && input[pos] == '\n') {
        ++pos;
        ++line;
      }
      break;
    }

    const bool allEmpty = std::all_of(record.fields.begin(), record.fields.end(), [](const std::string& f) {
      return TrimAsciiSpaces(f).empty();
    });
    if (record.unclosedQuote || record.malformedQuote || (recordHasContent && !allEmpty)) {
      if (!onRecord(record)) return;
    }
  }
}

bool IsHeaderCodeLabel(std::string_view raw) {
  const std::string lower = ToLowerAscii(TrimAsciiSpaces(raw));
  static constexpr std::string_view kLabels[] = {
      "code", "shortcut", "key", "trigger", "abbr", "abbreviation", "keyword", "input",
      "代碼", "代码", "輸入碼", "输入码", "縮寫", "缩写", "快速鍵", "快捷键", "觸發碼", "触发码",
  };
  return std::any_of(std::begin(kLabels), std::end(kLabels), [&](std::string_view label) { return lower == label; });
}

bool IsHeaderTextLabel(std::string_view raw) {
  const std::string lower = ToLowerAscii(TrimAsciiSpaces(raw));
  static constexpr std::string_view kLabels[] = {
      "text", "content", "phrase", "value", "expansion", "replacement", "snippet", "template", "word", "output",
      "內容", "内容", "文字", "字詞", "字词", "範本", "范本", "範本內容", "范本内容", "展開文字", "展开文字", "替代文字",
  };
  return std::any_of(std::begin(kLabels), std::end(kLabels), [&](std::string_view label) { return lower == label; });
}

bool LooksLikeHeaderRecord(const RawCsvRecord& record) {
  return record.fields.size() == 2 && !record.unclosedQuote && !record.malformedQuote &&
         IsHeaderCodeLabel(record.fields[0]) && IsHeaderTextLabel(record.fields[1]);
}

std::string EscapeCsvField(std::string_view field) {
  const bool needsQuotes = field.find_first_of(",\"\r\n") != std::string_view::npos;
  if (!needsQuotes) return std::string(field);
  std::string out;
  out.reserve(field.size() + 2);
  out.push_back('"');
  for (char ch : field) {
    if (ch == '"') out += "\"\"";
    else out.push_back(ch);
  }
  out.push_back('"');
  return out;
}

void AppendJsonString(std::string& out, std::string_view text) {
  out.push_back('"');
  for (unsigned char ch : text) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (ch < 0x20) {
          char buf[7];
          std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  out.push_back('"');
}

}  // namespace

bool IsValidSnippetUtf8(std::string_view text) {
  size_t i = 0;
  const size_t n = text.size();
  while (i < n) {
    const unsigned char b0 = static_cast<unsigned char>(text[i]);
    if (b0 == 0x00) return false;
    if (b0 <= 0x7F) {
      ++i;
      continue;
    }
    if (b0 >= 0xC2 && b0 <= 0xDF) {
      if (i + 1 >= n) return false;
      const unsigned char b1 = static_cast<unsigned char>(text[i + 1]);
      if ((b1 & 0xC0) != 0x80) return false;
      i += 2;
      continue;
    }
    if (b0 >= 0xE0 && b0 <= 0xEF) {
      if (i + 2 >= n) return false;
      const unsigned char b1 = static_cast<unsigned char>(text[i + 1]);
      const unsigned char b2 = static_cast<unsigned char>(text[i + 2]);
      if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return false;
      if (b0 == 0xE0 && b1 < 0xA0) return false;  // overlong
      if (b0 == 0xED && b1 >= 0xA0) return false;  // UTF-16 surrogates
      i += 3;
      continue;
    }
    if (b0 >= 0xF0 && b0 <= 0xF4) {
      if (i + 3 >= n) return false;
      const unsigned char b1 = static_cast<unsigned char>(text[i + 1]);
      const unsigned char b2 = static_cast<unsigned char>(text[i + 2]);
      const unsigned char b3 = static_cast<unsigned char>(text[i + 3]);
      if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return false;
      if (b0 == 0xF0 && b1 < 0x90) return false;  // overlong
      if (b0 == 0xF4 && b1 > 0x8F) return false;  // > U+10FFFF
      i += 4;
      continue;
    }
    return false;
  }
  return true;
}

std::string NormalizeSnippetCode(std::string_view raw) {
  return ToLowerAscii(TrimAsciiSpaces(raw));
}

std::string NormalizeSnippetText(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '\r') {
      if (i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
      out.push_back('\n');
    } else {
      out.push_back(raw[i]);
    }
  }
  return out;
}

const char* ValidateSnippetCode(std::string_view raw) {
  const std::string_view trimmed = TrimAsciiSpaces(raw);
  if (trimmed.empty()) return "請輸入代碼";
  if (trimmed.size() > kMaxSnippetCodeBytes) return "代碼不可超過 64 個字元";
  for (unsigned char ch : trimmed) {
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') return "代碼不可包含空白";
    if (ch < 0x21 || ch > 0x7E) return "代碼只能包含英文字母、數字與半形符號";
  }
  return nullptr;
}

const char* ValidateSnippetText(std::string_view text) {
  if (text.empty()) return "請輸入範本內容";
  if (text.size() > kMaxSnippetTextBytes) return "範本內容不可超過 4096 位元組";
  if (!IsValidSnippetUtf8(text)) return "範本內容格式無效";
  return nullptr;
}

std::vector<TextSnippet> ParseSnippetsStorage(std::string_view data) {
  if (data.starts_with(kUtf8Bom)) data.remove_prefix(kUtf8Bom.size());
  std::vector<TextSnippet> snippets;
  std::unordered_map<std::string, size_t> positions;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string_view::npos) end = data.size();
    std::string_view line = data.substr(pos, end - pos);
    pos = end < data.size() ? end + 1 : end;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    const size_t tab = line.find('\t');
    if (tab == std::string_view::npos) continue;
    std::string code = NormalizeSnippetCode(UnescapeStorageField(line.substr(0, tab)));
    std::string text = NormalizeSnippetText(UnescapeStorageField(line.substr(tab + 1)));
    if (ValidateSnippetCode(code) != nullptr || ValidateSnippetText(text) != nullptr) continue;
    auto it = positions.find(code);
    if (it != positions.end()) {
      snippets[it->second].text = std::move(text);
    } else if (snippets.size() <= kMaxSnippetCount) {
      positions.emplace(code, snippets.size());
      snippets.push_back({std::move(code), std::move(text)});
    }
  }
  return snippets;
}

namespace {

bool ParseSnippetsStorageStrict(std::string_view data, std::vector<TextSnippet>& out) {
  out.clear();
  if (data.empty()) return true;
  if (!IsValidSnippetUtf8(data)) return false;
  if (data.starts_with(kUtf8Bom)) data.remove_prefix(kUtf8Bom.size());
  std::unordered_map<std::string, size_t> positions;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t end = data.find('\n', pos);
    if (end == std::string_view::npos) end = data.size();
    std::string_view line = data.substr(pos, end - pos);
    pos = end < data.size() ? end + 1 : end;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    const size_t tab = line.find('\t');
    if (tab == std::string_view::npos) return false;
    std::string code = NormalizeSnippetCode(UnescapeStorageField(line.substr(0, tab)));
    std::string text = NormalizeSnippetText(UnescapeStorageField(line.substr(tab + 1)));
    if (ValidateSnippetCode(code) != nullptr || ValidateSnippetText(text) != nullptr) return false;
    auto it = positions.find(code);
    if (it != positions.end()) {
      out[it->second].text = std::move(text);
    } else {
      if (out.size() >= kMaxSnippetCount) return false;
      positions.emplace(code, out.size());
      out.push_back({std::move(code), std::move(text)});
    }
  }
  return true;
}

}  // namespace

std::string SerializeSnippetsStorage(const std::vector<TextSnippet>& snippets) {
  std::string out;
  for (const auto& snippet : snippets) {
    if (ValidateSnippetCode(snippet.code) != nullptr || ValidateSnippetText(snippet.text) != nullptr) continue;
    out += EscapeStorageField(NormalizeSnippetCode(snippet.code));
    out.push_back('\t');
    out += EscapeStorageField(NormalizeSnippetText(snippet.text));
    out.push_back('\n');
  }
  return out;
}

TextSnippetIndex BuildTextSnippetIndex(const std::vector<TextSnippet>& snippets) {
  TextSnippetIndex index;
  index.byCode.reserve(snippets.size());
  for (const auto& snippet : snippets) {
    const std::string code = NormalizeSnippetCode(snippet.code);
    if (ValidateSnippetCode(code) != nullptr || ValidateSnippetText(snippet.text) != nullptr) continue;
    index.maxCodeLength = std::max(index.maxCodeLength, code.size());
    index.byCode[code] = snippet.text;
  }
  return index;
}

const std::string* TextSnippetIndex::find(std::string_view rawCode) const {
  if (rawCode.empty() || rawCode.size() > maxCodeLength || byCode.empty()) return nullptr;
  std::string lower;
  lower.reserve(rawCode.size());
  for (unsigned char ch : rawCode) {
    if (ch < 0x21 || ch > 0x7E) return nullptr;
    lower.push_back(ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : static_cast<char>(ch));
  }
  auto it = byCode.find(lower);
  return it == byCode.end() ? nullptr : &it->second;
}

std::string FormatSnippetPreview(std::string_view text, size_t maxCodePoints) {
  std::string out;
  size_t count = 0;
  for (size_t i = 0; i < text.size();) {
    if (count >= maxCodePoints) {
      out += "…";
      break;
    }
    const size_t start = i;
    const char32_t cp = NextCodePoint(text, i);
    if (cp == '\r') {
      if (i < text.size() && text[i] == '\n') ++i;
      out += " ↵ ";
      ++count;
    } else if (cp == '\n') {
      out += " ↵ ";
      ++count;
    } else if (cp == '\t') {
      out.push_back(' ');
      ++count;
    } else {
      out.append(text, start, i - start);
      ++count;
    }
  }
  return out;
}

bool DetectSnippetCsvHeader(std::string_view csvBytes) {
  if (csvBytes.empty() || csvBytes.size() > kMaxSnippetCsvBytes || !IsValidSnippetUtf8(csvBytes)) return false;
  size_t seen = 0;
  bool firstIsHeader = false;
  ForEachRfc4180Record(csvBytes, [&](const RawCsvRecord& record) {
    ++seen;
    if (seen == 1) {
      firstIsHeader = LooksLikeHeaderRecord(record);
      return firstIsHeader;  // no need to scan further if the first row isn't a header
    }
    return false;  // found at least 2 records; done
  });
  return seen >= 2 && firstIsHeader;
}

SnippetCsvPreview PreviewSnippetsCsv(std::string_view csvBytes,
                                     const std::vector<TextSnippet>& existing,
                                     bool skipHeader) {
  SnippetCsvPreview preview;
  if (csvBytes.size() > kMaxSnippetCsvBytes) {
    preview.status = SnippetCsvStatus::kTooLarge;
    preview.error = "CSV 檔案超過 20 MB 上限";
    return preview;
  }
  if (!IsValidSnippetUtf8(csvBytes)) {
    preview.status = SnippetCsvStatus::kInvalidUtf8;
    preview.error = "檔案非 UTF-8 編碼，請另存為「CSV UTF-8」後再試";
    return preview;
  }

  std::unordered_map<std::string, std::string> existingMap;
  existingMap.reserve(existing.size());
  for (const auto& item : existing) {
    existingMap[NormalizeSnippetCode(item.code)] = item.text;
  }

  // Deduplicate codes inside the same CSV file: keep the last occurrence so counts match ApplySnippetsImport.
  std::unordered_map<std::string, size_t> seenInCsv;
  size_t storedErrorRows = 0;
  size_t recordCount = 0;
  bool firstIsHeader = false;
  auto pushErrorRow = [&](SnippetImportRow row) {
    ++preview.errorCount;
    if (storedErrorRows < kMaxSnippetPreviewDisplayRows) {
      preview.rows.push_back(std::move(row));
      ++storedErrorRows;
    }
  };

  ForEachRfc4180Record(csvBytes, [&](const RawCsvRecord& record) {
    const size_t index = recordCount++;
    if (index == 0) {
      firstIsHeader = LooksLikeHeaderRecord(record);
      if (skipHeader) return true;
    } else if (index == 1 && firstIsHeader) {
      preview.detectedHeader = true;
    }

    SnippetImportRow row;
    row.lineNumber = record.startLine;

    if (record.unclosedQuote) {
      row.kind = SnippetImportRowKind::kError;
      row.code = record.fields.empty() ? "" : std::string(TrimAsciiSpaces(record.fields[0]));
      row.error = "引號未正確閉合";
      pushErrorRow(std::move(row));
      return true;
    }
    if (record.malformedQuote) {
      row.kind = SnippetImportRowKind::kError;
      row.code = record.fields.empty() ? "" : std::string(TrimAsciiSpaces(record.fields[0]));
      row.error = "引號格式錯誤";
      pushErrorRow(std::move(row));
      return true;
    }
    if (record.fields.size() < 2) {
      row.kind = SnippetImportRowKind::kError;
      row.code = record.fields.empty() ? "" : std::string(TrimAsciiSpaces(record.fields[0]));
      row.error = "欄位不足，需要「代碼,內容」兩欄";
      pushErrorRow(std::move(row));
      return true;
    }
    if (record.fields.size() > 2) {
      row.kind = SnippetImportRowKind::kError;
      row.code = std::string(TrimAsciiSpaces(record.fields[0]));
      row.error = "欄位過多，僅支援「代碼,內容」兩欄";
      pushErrorRow(std::move(row));
      return true;
    }

    const std::string_view rawCode = record.fields[0];
    const std::string normalizedText = NormalizeSnippetText(record.fields[1]);
    if (const char* codeErr = ValidateSnippetCode(rawCode)) {
      row.kind = SnippetImportRowKind::kError;
      row.code = std::string(TrimAsciiSpaces(rawCode));
      row.text = normalizedText;
      row.error = codeErr;
      pushErrorRow(std::move(row));
      return true;
    }
    if (const char* textErr = ValidateSnippetText(normalizedText)) {
      row.kind = SnippetImportRowKind::kError;
      row.code = NormalizeSnippetCode(rawCode);
      row.error = textErr;
      pushErrorRow(std::move(row));
      return true;
    }

    row.code = NormalizeSnippetCode(rawCode);
    row.text = normalizedText;
    auto existingIt = existingMap.find(row.code);
    if (existingIt != existingMap.end()) {
      row.kind = SnippetImportRowKind::kDuplicate;
      row.existingText = existingIt->second;
    } else {
      row.kind = SnippetImportRowKind::kAdd;
    }

    auto prevIt = seenInCsv.find(row.code);
    if (prevIt != seenInCsv.end()) {
      // Replace the earlier row in-place so the preview reflects the final value for this code.
      preview.rows[prevIt->second].text = std::move(row.text);
      preview.rows[prevIt->second].lineNumber = row.lineNumber;
    } else {
      if (row.kind == SnippetImportRowKind::kDuplicate) ++preview.duplicateCount;
      else ++preview.addCount;
      seenInCsv.emplace(row.code, preview.rows.size());
      preview.rows.push_back(std::move(row));
    }
    return true;
  });

  if (recordCount == 0 || (skipHeader && recordCount <= 1)) {
    preview.status = SnippetCsvStatus::kEmpty;
    preview.error = "CSV 檔案中沒有可匯入的資料";
    return preview;
  }

  return preview;
}

SnippetImportResult ApplySnippetsImport(const std::vector<TextSnippet>& existing,
                                        const SnippetCsvPreview& preview,
                                        SnippetConflictPolicy policy) {
  SnippetImportResult result;
  result.errors = preview.errorCount;
  if (policy != SnippetConflictPolicy::kReplaceAll) {
    result.snippets = existing;
  }

  std::unordered_map<std::string, size_t> indexByCode;
  indexByCode.reserve(result.snippets.size() + preview.rows.size());
  for (size_t i = 0; i < result.snippets.size(); ++i) {
    indexByCode[NormalizeSnippetCode(result.snippets[i].code)] = i;
  }

  for (const auto& row : preview.rows) {
    if (row.kind == SnippetImportRowKind::kError) continue;
    auto it = indexByCode.find(row.code);
    if (it != indexByCode.end()) {
      if (policy == SnippetConflictPolicy::kSkip) {
        ++result.skipped;
      } else {
        result.snippets[it->second].text = row.text;
        ++result.updated;
      }
    } else {
      if (result.snippets.size() >= kMaxSnippetCount) {
        result.limitReached = true;
        ++result.skipped;
        continue;
      }
      indexByCode.emplace(row.code, result.snippets.size());
      result.snippets.push_back({row.code, row.text});
      ++result.added;
    }
  }
  return result;
}

std::string FormatSnippetsCsv(const std::vector<TextSnippet>& snippets) {
  std::string out(kUtf8Bom);
  out += "代碼,內容\r\n";
  for (const auto& snippet : snippets) {
    if (ValidateSnippetCode(snippet.code) != nullptr || ValidateSnippetText(snippet.text) != nullptr) continue;
    out += EscapeCsvField(NormalizeSnippetCode(snippet.code));
    out.push_back(',');
    out += EscapeCsvField(NormalizeSnippetText(snippet.text));
    out += "\r\n";
  }
  return out;
}

std::string SnippetsToJson(const std::vector<TextSnippet>& snippets) {
  std::string out = "[";
  for (size_t i = 0; i < snippets.size(); ++i) {
    if (i > 0) out.push_back(',');
    out += "{\"code\":";
    AppendJsonString(out, snippets[i].code);
    out += ",\"text\":";
    AppendJsonString(out, snippets[i].text);
    out.push_back('}');
  }
  out.push_back(']');
  return out;
}

std::string SnippetCsvPreviewToJson(const SnippetCsvPreview& preview) {
  std::string out = "{\"status\":";
  out += std::to_string(static_cast<int>(preview.status));
  out += ",\"error\":";
  AppendJsonString(out, preview.error);
  out += ",\"detectedHeader\":";
  out += preview.detectedHeader ? "true" : "false";
  out += ",\"addCount\":";
  out += std::to_string(preview.addCount);
  out += ",\"duplicateCount\":";
  out += std::to_string(preview.duplicateCount);
  out += ",\"errorCount\":";
  out += std::to_string(preview.errorCount);
  out += ",\"rows\":[";
  const size_t shown = std::min(preview.rows.size(), kMaxSnippetPreviewDisplayRows);
  for (size_t i = 0; i < shown; ++i) {
    const auto& row = preview.rows[i];
    if (i > 0) out.push_back(',');
    out += "{\"line\":";
    out += std::to_string(row.lineNumber);
    out += ",\"code\":";
    AppendJsonString(out, row.code);
    out += ",\"text\":";
    AppendJsonString(out, row.text);
    out += ",\"existingText\":";
    AppendJsonString(out, row.existingText);
    out += ",\"kind\":";
    out += std::to_string(static_cast<int>(row.kind));
    out += ",\"error\":";
    AppendJsonString(out, row.error);
    out.push_back('}');
  }
  out += "]}";
  return out;
}

bool ReadSnippetsFile(const std::string& path,
                      std::vector<TextSnippet>& snippets,
                      std::string& rawOriginal) {
  snippets.clear();
  rawOriginal.clear();
  LearningFile::lastFailure = nullptr;
  if (!LearningFile::Read(path, rawOriginal, true, LearningFile::Format::Phrases)) return false;
  if (rawOriginal.size() > kMaxSnippetStorageBytes || !ParseSnippetsStorageStrict(rawOriginal, snippets)) {
    snippets.clear();
    rawOriginal.clear();
    return LearningFile::Fail(path, LearningFile::kInvalidError);
  }
  return true;
}

bool SaveSnippetsFile(const std::string& path,
                      const std::string& rawOriginal,
                      const std::vector<TextSnippet>& snippets,
                      std::string* savedRaw) {
  LearningFile::lastFailure = nullptr;
  if (snippets.size() > kMaxSnippetCount) {
    return LearningFile::Fail(path, "已達範本數量上限（5,000 筆）");
  }
  std::string serialized = SerializeSnippetsStorage(snippets);
  if (serialized.size() > kMaxSnippetStorageBytes) {
    return LearningFile::Fail(path, LearningFile::kSaveError);
  }
  bool ok = false;
  if (LearningFile::Enabled()) {
    ok = LearningFile::UpdatePhrases(path, rawOriginal, serialized);
  } else {
    LearningFile::Lock lock(path);
    if (!lock) return false;
    std::string current;
    if (!LearningFile::Read(path, current, false, LearningFile::Format::Phrases)) return false;
    if (current != rawOriginal) return LearningFile::Fail(path, LearningFile::kConflict);
    ok = SavePrivateFile(path, [&](std::ostream& out) { out.write(serialized.data(), static_cast<std::streamsize>(serialized.size())); }) ||
         LearningFile::Fail(path, LearningFile::kSaveError);
  }
  if (ok && savedRaw) *savedRaw = std::move(serialized);
  return ok;
}

bool ReadCsvImportFile(const std::string& path, std::string& bytes, const char*& errorKey) {
  bytes.clear();
  errorKey = nullptr;
  std::error_code ec;
  const auto status = std::filesystem::symlink_status(Path(path), ec);
  if (ec || !std::filesystem::exists(status)) {
    errorKey = LearningFile::kReadError;
    return false;
  }
  // Follow symlinks only if the final target is a regular file (users may pick symlinked CSVs).
  const auto targetStatus = std::filesystem::status(Path(path), ec);
  if (ec || !std::filesystem::is_regular_file(targetStatus)) {
    errorKey = LearningFile::kReadError;
    return false;
  }
  const auto fileSize = std::filesystem::file_size(Path(path), ec);
  if (ec) {
    errorKey = LearningFile::kReadError;
    return false;
  }
  if (fileSize > kMaxSnippetCsvBytes) {
    errorKey = "CSV 檔案超過 20 MB 上限";
    return false;
  }
  std::ifstream in(Path(path), std::ios::binary);
  if (!in) {
    errorKey = LearningFile::kReadError;
    return false;
  }
  bytes.resize(static_cast<size_t>(fileSize));
  if (fileSize > 0 && !in.read(bytes.data(), static_cast<std::streamsize>(fileSize))) {
    bytes.clear();
    errorKey = LearningFile::kReadError;
    return false;
  }
  return true;
}

bool WriteCsvExportFile(const std::string& path, std::string_view bytes) {
  std::ofstream out(Path(path), std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.flush();
  return out.good();
}

}  // namespace ProjectKey
