// Unit tests for core/engine/common/TextSnippets.h (#275): validation, storage escaping,
// RFC 4180 CSV import/export, conflict policies, encryption, and concurrent conflict detection.
#undef NDEBUG
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "common/LearningFile.h"
#include "common/TextSnippets.h"

namespace {

using namespace ProjectKey;

std::filesystem::path MakeTempDir(const std::string& name) {
  auto dir = std::filesystem::temp_directory_path() / ("projectkey-snippets-test-" + name);
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  return dir;
}

void TestValidation() {
  assert(ValidateSnippetCode("") != nullptr);
  assert(ValidateSnippetCode("   ") != nullptr);
  assert(ValidateSnippetCode("bad code") != nullptr);
  assert(ValidateSnippetCode("a\tb") != nullptr);
  assert(ValidateSnippetCode("中文") != nullptr);
  assert(ValidateSnippetCode(std::string(65, 'a')) != nullptr);
  assert(ValidateSnippetCode("ad") == nullptr);
  assert(ValidateSnippetCode("  AD  ") == nullptr);
  assert(ValidateSnippetCode(";addr-1_2") == nullptr);
  assert(ValidateSnippetCode(std::string(64, 'z')) == nullptr);

  assert(NormalizeSnippetCode("  AD  ") == "ad");
  assert(NormalizeSnippetCode(";Mail_01") == ";mail_01");

  assert(ValidateSnippetText("") != nullptr);
  assert(ValidateSnippetText(std::string(4097, 'x')) != nullptr);
  assert(ValidateSnippetText(std::string("a\0b", 3)) != nullptr);
  assert(ValidateSnippetText("\xFF\xFE") != nullptr);
  assert(ValidateSnippetText("台北市信義區市府路 1 號\n10 樓") == nullptr);
  assert(NormalizeSnippetText("a\r\nb\rc") == "a\nb\nc");
}

void TestStorageRoundTrip() {
  std::vector<TextSnippet> input = {
      {"ad", "台北市信義區市府路 1 號"},
      {"sig", "王小明\n產品經理\tProject Key\\Taiwan"},
      {"#tag", "以井字號開頭的代碼"},
      {"emoji", "感謝您 😊"},
  };
  std::string serialized = SerializeSnippetsStorage(input);
  auto parsed = ParseSnippetsStorage(serialized);
  assert(parsed == input);

  // Duplicate lines keep last value; `#` is a valid code prefix and must NOT be skipped as a comment.
  std::string hand = "\xef\xbb\xbf#note\t井字號範本\nad\told\nad\tnew\nbadline\n\n";
  auto parsedHand = ParseSnippetsStorage(hand);
  assert(parsedHand.size() == 2);
  assert(parsedHand[0].code == "#note" && parsedHand[0].text == "井字號範本");
  assert(parsedHand[1].code == "ad" && parsedHand[1].text == "new");

  // Index lookup is case-insensitive.
  auto index = BuildTextSnippetIndex(input);
  assert(index.find("AD") != nullptr && *index.find("AD") == "台北市信義區市府路 1 號");
  assert(index.find("sig") != nullptr && *index.find("sig") == "王小明\n產品經理\tProject Key\\Taiwan");
  assert(index.find("missing") == nullptr);
  assert(index.find("") == nullptr);

  // Preview collapses newlines and truncates cleanly.
  assert(FormatSnippetPreview("第一行\n第二行", 48) == "第一行 ↵ 第二行");
  assert(FormatSnippetPreview("一二三四五六", 4) == "一二三四…");
}

void TestCsvImportAndExport() {
  std::vector<TextSnippet> existing = {
      {"ad", "台北市信義區市府路 1 號"},
      {"mail", "old@example.com"},
  };

  // UTF-8 BOM + Chinese header + quoted commas + escaped quotes + multiline CRLF + error rows + in-file duplicate.
  std::string csv =
      "\xef\xbb\xbf"
      "代碼,內容\r\n"
      "tel,\"02-2720-8889, 分機 123\"\r\n"
      "AD,\"台北市大安區仁愛路四段 100 號\"\r\n"
      "sig,\"王小明\r\n\"\"Project Key\"\" 團隊\"\r\n"
      "bad code,無效代碼\r\n"
      "emptytext,\r\n"
      "onlyonecol\r\n"
      "tel,02-9999-0000\r\n";

  assert(DetectSnippetCsvHeader(csv));
  auto preview = PreviewSnippetsCsv(csv, existing, /*skipHeader=*/true);
  assert(preview.status == SnippetCsvStatus::kOk);
  assert(preview.detectedHeader);
  assert(preview.addCount == 2);        // tel (deduped in-file), sig
  assert(preview.duplicateCount == 1);  // ad
  assert(preview.errorCount == 3);      // bad code, emptytext, onlyonecol
  assert(preview.rows.size() == 6);

  // Verify in-file duplicate took the later value for `tel`.
  assert(preview.rows[0].code == "tel");
  assert(preview.rows[0].text == "02-9999-0000");
  // Verify duplicate captures existingText.
  assert(preview.rows[1].code == "ad");
  assert(preview.rows[1].kind == SnippetImportRowKind::kDuplicate);
  assert(preview.rows[1].existingText == "台北市信義區市府路 1 號");
  // Verify multiline + escaped quotes.
  assert(preview.rows[2].code == "sig");
  assert(preview.rows[2].text == "王小明\n\"Project Key\" 團隊");
  // Verify line numbers stayed accurate across the multiline field!
  assert(preview.rows[3].lineNumber == 6);  // bad code
  assert(preview.rows[4].lineNumber == 7);  // emptytext
  assert(preview.rows[5].lineNumber == 8);  // onlyonecol

  // Policy: kSkip
  auto skipped = ApplySnippetsImport(existing, preview, SnippetConflictPolicy::kSkip);
  assert(skipped.added == 2 && skipped.updated == 0 && skipped.skipped == 1 && skipped.errors == 3);
  assert(skipped.snippets.size() == 4);
  assert(skipped.snippets[0].text == "台北市信義區市府路 1 號");

  // Policy: kOverwrite
  auto overwritten = ApplySnippetsImport(existing, preview, SnippetConflictPolicy::kOverwrite);
  assert(overwritten.added == 2 && overwritten.updated == 1 && overwritten.skipped == 0);
  assert(overwritten.snippets.size() == 4);
  assert(overwritten.snippets[0].text == "台北市大安區仁愛路四段 100 號");

  // Policy: kReplaceAll
  auto replaced = ApplySnippetsImport(existing, preview, SnippetConflictPolicy::kReplaceAll);
  assert(replaced.added == 3 && replaced.updated == 0 && replaced.skipped == 0);
  assert(replaced.snippets.size() == 3);

  // Export -> re-import round-trip preserves commas, quotes, and newlines.
  std::string exported = FormatSnippetsCsv(overwritten.snippets);
  assert(DetectSnippetCsvHeader(exported));
  auto roundTrip = PreviewSnippetsCsv(exported, {}, /*skipHeader=*/true);
  assert(roundTrip.status == SnippetCsvStatus::kOk);
  assert(roundTrip.errorCount == 0);
  auto applied = ApplySnippetsImport({}, roundTrip, SnippetConflictPolicy::kReplaceAll);
  assert(applied.snippets == overwritten.snippets);

  // Headerless CSV works when skipHeader=false.
  std::string headerless = "gm,早安！\nby,晚安！\n";
  assert(!DetectSnippetCsvHeader(headerless));
  auto hlPreview = PreviewSnippetsCsv(headerless, {}, /*skipHeader=*/false);
  assert(hlPreview.status == SnippetCsvStatus::kOk && hlPreview.addCount == 2 && !hlPreview.detectedHeader);

  // Single-row CSV `code,text` must NOT false-positive as a header row.
  std::string singleRow = "code,text\n";
  assert(!DetectSnippetCsvHeader(singleRow));
  auto singlePreview = PreviewSnippetsCsv(singleRow, {}, /*skipHeader=*/false);
  assert(singlePreview.status == SnippetCsvStatus::kOk && !singlePreview.detectedHeader && singlePreview.addCount == 1);
  assert(singlePreview.rows[0].code == "code" && singlePreview.rows[0].text == "text");

  // RFC 4180 malformed quotes and extra columns must be flagged as row errors, never silently dropped.
  std::string malformedCsv =
      "ad,\"hello\"junk\n"
      "bc,hel\"lo\n"
      "de,hello,ignored\n"
      "fg,hello,\n"
      "ok,正常資料\n";
  auto malformedPreview = PreviewSnippetsCsv(malformedCsv, {}, /*skipHeader=*/false);
  assert(malformedPreview.status == SnippetCsvStatus::kOk);
  assert(malformedPreview.addCount == 1);
  assert(malformedPreview.errorCount == 4);
  assert(malformedPreview.rows[0].kind == SnippetImportRowKind::kError && malformedPreview.rows[0].error == "引號格式錯誤");
  assert(malformedPreview.rows[1].kind == SnippetImportRowKind::kError && malformedPreview.rows[1].error == "引號格式錯誤");
  assert(malformedPreview.rows[2].kind == SnippetImportRowKind::kError && malformedPreview.rows[2].error == "欄位過多，僅支援「代碼,內容」兩欄");
  assert(malformedPreview.rows[3].kind == SnippetImportRowKind::kError && malformedPreview.rows[3].error == "欄位過多，僅支援「代碼,內容」兩欄");
  assert(malformedPreview.rows[4].kind == SnippetImportRowKind::kAdd && malformedPreview.rows[4].code == "ok");

  // Unclosed quote on an otherwise empty trailing row must NOT be skipped as a blank line.
  {
    auto p = PreviewSnippetsCsv("ok,value\n\"", {}, false);
    assert(p.status == SnippetCsvStatus::kOk);
    assert(p.addCount == 1 && p.errorCount == 1);
    assert(p.rows.size() == 2 && p.rows[1].kind == SnippetImportRowKind::kError);
  }

  // Huge error CSV keeps accurate errorCount while capping stored preview rows.
  {
    std::string manyErrors;
    manyErrors.reserve(4000);
    for (size_t i = 0; i < 1000; ++i) manyErrors += "x\n";
    auto p = PreviewSnippetsCsv(manyErrors, {}, false);
    assert(p.status == SnippetCsvStatus::kOk);
    assert(p.errorCount == 1000);
    assert(p.rows.size() == kMaxSnippetPreviewDisplayRows);
  }

  // Exported CSV of a valid >2 MiB collection must re-import cleanly via the same pipeline.
  {
    std::vector<TextSnippet> large;
    const std::string body(kMaxSnippetTextBytes, 'a');
    for (size_t i = 0; i < 520; ++i) {
      large.push_back({"k" + std::to_string(i), body});
    }
    const std::string exported = FormatSnippetsCsv(large);
    assert(exported.size() > 2 * 1024 * 1024);
    assert(DetectSnippetCsvHeader(exported));
    auto p = PreviewSnippetsCsv(exported, {}, true);
    assert(p.status == SnippetCsvStatus::kOk);
    assert(p.addCount == 520 && p.errorCount == 0);
    auto applied = ApplySnippetsImport({}, p, SnippetConflictPolicy::kSkip);
    assert(applied.snippets == large);
  }

  // Invalid UTF-8 (e.g. Big5 bytes) rejected clearly.
  std::string big5 = "ad,\xA5\x78\xA5\x5F\xA5\xAB\n";
  auto badUtf8 = PreviewSnippetsCsv(big5, {}, false);
  assert(badUtf8.status == SnippetCsvStatus::kInvalidUtf8);
  assert(!badUtf8.error.empty());

  // NUL byte rejected.
  std::string withNul("ad,hello\0world", 14);
  assert(PreviewSnippetsCsv(withNul, {}, false).status == SnippetCsvStatus::kInvalidUtf8);

  // Oversized CSV rejected.
  std::string huge(kMaxSnippetCsvBytes + 1, 'a');
  assert(PreviewSnippetsCsv(huge, {}, false).status == SnippetCsvStatus::kTooLarge);

  // JSON serializers produce valid structured strings.
  std::string listJson = SnippetsToJson(overwritten.snippets);
  assert(listJson.find("\"code\":\"sig\"") != std::string::npos);
  assert(listJson.find("\\\"Project Key\\\"") != std::string::npos);
  std::string previewJson = SnippetCsvPreviewToJson(preview);
  assert(previewJson.find("\"detectedHeader\":true") != std::string::npos);
  assert(previewJson.find("\"addCount\":2") != std::string::npos);
}

void TestFileIoAndEncryption() {
  auto dir = MakeTempDir("io");
  const std::string file = Utf8(dir / kTextSnippetsFile);

  // Missing file reads as empty successfully.
  std::vector<TextSnippet> loaded;
  std::string raw;
  assert(ReadSnippetsFile(file, loaded, raw));
  assert(loaded.empty() && raw.empty());

  // Save and reload (plaintext mode without codec), including `#`-prefixed code.
  std::vector<TextSnippet> initial = {{"ad", "台北市"}, {"#hash", "井字號"}, {"sig", "第一行\n第二行"}};
  std::string savedRaw;
  assert(SaveSnippetsFile(file, raw, initial, &savedRaw));
  assert(ReadSnippetsFile(file, loaded, raw));
  assert(loaded == initial && raw == savedRaw);

  // Exceeding kMaxSnippetCount (5,000) is rejected in SaveSnippetsFile and preserves existing data.
  {
    std::vector<TextSnippet> tooMany;
    tooMany.reserve(kMaxSnippetCount + 1);
    for (size_t i = 0; i <= kMaxSnippetCount; ++i) {
      tooMany.push_back({"k" + std::to_string(i), "v"});
    }
    assert(!SaveSnippetsFile(file, raw, tooMany));
    assert(LearningFile::lastFailure != nullptr);
    assert(std::string_view(LearningFile::lastFailure) == "已達範本數量上限（5,000 筆）");
    assert(ReadSnippetsFile(file, loaded, raw));
    assert(loaded == initial);
  }

  // Corrupt plaintext storage (malformed lines, NUL bytes, invalid UTF-8) must fail and stay untouched.
  {
    const std::string corruptFile = Utf8(dir / "corrupt-snippets.txt");
    const std::string garbage("not-a-tsv-line\n\x00\xFF\xFE\n", 19);
    {
      std::ofstream out(Path(corruptFile), std::ios::binary | std::ios::trunc);
      assert(out);
      out.write(garbage.data(), static_cast<std::streamsize>(garbage.size()));
    }
    std::vector<TextSnippet> corruptLoaded;
    std::string corruptRaw;
    assert(!ReadSnippetsFile(corruptFile, corruptLoaded, corruptRaw));
    assert(LearningFile::lastFailure == LearningFile::kInvalidError);
    assert(corruptLoaded.empty() && corruptRaw.empty());
    // Saving with empty rawOriginal must NOT overwrite the corrupt file.
    assert(!SaveSnippetsFile(corruptFile, corruptRaw, {{"a", "b"}}));
    std::ifstream in(Path(corruptFile), std::ios::binary);
    assert(in);
    std::string onDisk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    assert(onDisk == garbage);
  }

  // Conflict detection: stale original fails and preserves newer data.
  assert(!SaveSnippetsFile(file, "", {{"x", "y"}}));
  assert(LearningFile::lastFailure == LearningFile::kConflict);
  assert(ReadSnippetsFile(file, loaded, raw));
  assert(loaded == initial);

  // Encrypted codec test (on non-Windows where LearningFile::codec is hookable).
#ifndef _WIN32
  auto xorCodec = +[](bool encrypt, std::string_view input, std::string& output) -> bool {
    output.assign(input.size(), '\0');
    for (size_t i = 0; i < input.size(); ++i) output[i] = static_cast<char>(input[i] ^ 0x5A);
    (void)encrypt;
    return true;
  };
  LearningFile::codec = xorCodec;
  assert(ReadSnippetsFile(file, loaded, raw));  // migrates plaintext -> encrypted
  assert(loaded == initial);
  {
    std::ifstream in(file, std::ios::binary);
    std::string onDisk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    assert(onDisk.starts_with(LearningFile::kHeader));
    assert(onDisk.find("台北市") == std::string::npos);  // must NOT be plaintext on disk!
  }
  // Failing decryption preserves original file and reports error.
  LearningFile::codec = +[](bool, std::string_view, std::string&) -> bool { return false; };
  assert(!ReadSnippetsFile(file, loaded, raw));
  assert(LearningFile::lastFailure == LearningFile::kDecryptError);
  assert(!SaveSnippetsFile(file, raw, {{"new", "overwrite"}}));
  // Restoring real codec recovers original data untouched!
  LearningFile::codec = xorCodec;
  assert(ReadSnippetsFile(file, loaded, raw));
  assert(loaded == initial);

  // Re-entrant same-thread Lock allows callers holding the folder lock to trigger migration reads.
  {
    const std::string plainFile = Utf8(dir / "plain-migrate.txt");
    {
      std::ofstream out(Path(plainFile), std::ios::binary | std::ios::trunc);
      assert(out);
      out << "ad\t台北市\n";
    }
    LearningFile::Lock outer(plainFile);
    assert(outer);
    std::vector<TextSnippet> migrated;
    std::string migratedRaw;
    assert(ReadSnippetsFile(plainFile, migrated, migratedRaw));
    assert(migrated.size() == 1 && migrated[0].code == "ad");
  }
  LearningFile::codec = nullptr;
#endif

  // CSV file import/export helpers.
  const std::string csvFile = Utf8(dir / "export.csv");
  assert(WriteCsvExportFile(csvFile, FormatSnippetsCsv(initial)));
  std::string csvBytes;
  const char* err = nullptr;
  assert(ReadCsvImportFile(csvFile, csvBytes, err));
  assert(err == nullptr && DetectSnippetCsvHeader(csvBytes));

  std::filesystem::remove_all(dir);
}

}  // namespace

int main() {
  TestValidation();
  TestStorageRoundTrip();
  TestCsvImportAndExport();
  TestFileIoAndEncryption();
  std::cout << "TextSnippetsTest passed\n";
  return 0;
}
