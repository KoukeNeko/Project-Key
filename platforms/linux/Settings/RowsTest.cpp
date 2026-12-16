// GTK and Qt share page placement and the rules for disabling incompatible controls.
#undef NDEBUG
#include <cassert>
#include <map>
#include <string>
#include "Rows.h"

using namespace ProjectKey::SettingsRows;

int main() {
  // Use a private data directory. Checking or retrying must leave partial files intact.
  char temp[] = "/tmp/projectkey-rows-XXXXXX";
  assert(mkdtemp(temp) && setenv("XDG_DATA_HOME", temp, 1) == 0);
  // Existing entries can predate the editor (added directly from the candidate panel).
  for (std::string name : {"phrases.txt", "exclude-phrases.txt"}) {
    const auto file = MadeUserFile(name);
    auto read = [&]() {
      std::ifstream in(file, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const std::string header = read();
    assert(header.find("自動推算讀音") != std::string::npos);
    const std::string entries = "小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\r\n# 保留我的備註\r\n人工智慧";
    std::ofstream(file) << entries;
    auto crlf = [](std::string_view text) {
      std::string result;
      for (char c : text) {
        if (c == '\n') result += '\r';
        result += c;
      }
      return result;
    };
    assert(MadeUserFile(name) == file && read() == crlf(header) + entries);
    const std::string old = name == "phrases.txt"
        ? "# 每行一個詞：詞、空白、注音\n# 注音的音節以 - 連接，中間不留空白\n# 一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n"
        : "# 每行一個不要出現的詞：詞、空白、注音，格式同自訂詞\n# 選字時按 Delete 也會加到這裡\n";
    const std::string bom = "\xef\xbb\xbf";
    std::ofstream(file) << bom << crlf(old + "# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n") << entries;
    for (int i = 0; i < 2; ++i)
      assert(MadeUserFile(name) == file && read() == bom + crlf(header) + entries);
    std::ofstream(file) << old << "# 我的說明\n" << entries;
    assert(MadeUserFile(name) == file && read() == old + "# 我的說明\n" + entries);
  }
  // A release is taken only as the models key signed it: tools/sign-models.sh's SHA256SUMS and
  // signature for test-2026-12-11, two files holding "test".
  {
    const std::string sum = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08", url = "https://github.com/";
    const unsigned char signature[] = {
        0x30, 0x46, 0x02, 0x21, 0x00, 0xfd, 0x98, 0x36, 0xba, 0x5c, 0x51, 0xa8, 0x81, 0xd6, 0x02, 0x0b, 0xa9, 0x51,
        0xf3, 0xf1, 0xd1, 0x98, 0x8f, 0x88, 0xf4, 0xf9, 0x3d, 0xd8, 0xa2, 0x20, 0x07, 0x9c, 0x77, 0x30, 0x0a, 0xc4,
        0x24, 0x02, 0x21, 0x00, 0xb4, 0x10, 0xd7, 0xd9, 0xab, 0x9e, 0x2b, 0x1a, 0xf3, 0xeb, 0xf1, 0x2f, 0x2c, 0xee,
        0x7c, 0xfc, 0xea, 0xaa, 0x97, 0xf4, 0x94, 0x82, 0xd9, 0xe9, 0xe5, 0x1f, 0xfe, 0xe8, 0x20, 0xb9, 0x99, 0x68,
    };
    const auto folder = std::filesystem::path(temp) / "signed";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / kSums) << sum << "  speech.gguf\n" << sum << "  speech-encoder.gguf\n";
    std::ofstream(folder / kSumsSignature, std::ios::binary).write(reinterpret_cast<const char*>(signature), sizeof(signature));
    const std::vector<ModelsFile> files{{"speech.gguf", "sha256:" + sum, url, 4}, {"speech-encoder.gguf", "sha256:" + sum, url, 4},
                                        {kSums, "", url, 0}, {kSumsSignature, "", url, 0}};
    const NewerModels release = FindNewer({{"test-2026-12-11", false, files}}, "test-", {"speech.gguf"}, "");
    assert(release.tag == "test-2026-12-11" && SignedModels(release, folder));
    assert(std::distance(std::filesystem::directory_iterator(folder), {}) == 2);  // the check leaves nothing behind
    NewerModels other = release;
    other.tag = "test-2026-12-12";  // another release's files and signature
    assert(!SignedModels(other, folder));
    other = release;
    other.files[0].digest = "sha256:" + std::string(64, 'a');  // not the file that was signed
    assert(!SignedModels(other, folder));
    other = release;
    other.files.push_back({"extra.bin", "sha256:" + sum, url, 4});  // a file the list lacks
    assert(!SignedModels(other, folder));
    auto unsignedFiles = files;
    unsignedFiles.pop_back();
    assert(FindNewer({{"test-2026-12-11", false, unsignedFiles}}, "test-", {"speech.gguf"}, "").date.empty());
  }
  const auto& speech = SpeechAddOn("blackbear");
  const auto folder = speech.downloaded();
  assert(InstalledAddOnText(speech) == "未下載");
  assert(DownloadAction(&speech) == "下載");
  std::filesystem::create_directories(folder / "invalid.partial");
  assert(!HasPartialDownload(speech));
  assert(!CanRemoveAddOn(speech));
  auto partial = StartModels("2026-12-11", folder);
  assert(partial.lock);
  assert(std::filesystem::exists(folder / "invalid.partial"));
  for (auto name : speech.files) std::ofstream(partial.path / name) << "test";
  assert(InstalledAddOnText(speech) == "下載未完成");
  assert(DownloadAction(&speech) == "重新下載");
  assert(AddOnRetry(speech).find("重試") != std::string::npos);
  assert(std::filesystem::exists(partial.path / "speech.gguf"));
  assert(!StartModels("2026-12-12", folder).lock);
  assert(!RemoveAddOn(speech));
  assert(partial.finish());
  partial = {};
  auto replacement = StartModels("2026-12-11", folder);
  assert(replacement.lock);
  std::filesystem::create_directory(replacement.path / "models-version.txt");
  assert(!replacement.finish());
  assert(std::filesystem::exists(folder / "2026-12-11/speech.gguf"));
  replacement.abandon();
  replacement = {};
  auto repair = StartModels("2026-12-11", folder);
  for (auto name : speech.files) std::ofstream(repair.path / name) << "replacement";
  assert(repair.finish());
  assert(std::filesystem::file_size(folder / "2026-12-11/speech.gguf") == 11);
  repair = {};
  assert(InstalledAddOnText(speech) == "已下載 2026-12-11");
  std::filesystem::create_directories(folder / "2026-12-12.partial");
  assert(InstalledAddOnText(speech) == "已下載 2026-12-11");
  assert(InstalledAddOnText(SpeechAddOn("speech")) == "未下載");
  const auto& qwen = SpeechAddOn("speech");
  assert(CanRemoveAddOn(speech) && !CanRemoveAddOn(qwen));
  auto interrupted = StartModels("2026-12-11", qwen.downloaded());
  assert(interrupted.lock);
  std::ofstream(interrupted.path / "speech.gguf") << "partial";
  interrupted = {};  // window closed mid-download
  assert(CanRemoveAddOn(qwen));
  assert(RemoveAddOn(qwen));
  assert(!CanRemoveAddOn(qwen) && !std::filesystem::exists(qwen.downloaded()));
  assert(InstalledAddOnText(speech) == "已下載 2026-12-11");
  assert(RemoveAddOn(speech));
  assert(!CanRemoveAddOn(speech) && !std::filesystem::exists(folder));
  assert(DownloadAction(&speech) == "下載");
  ProjectKey::TypingStats sample((UserData() / "typing-stats.txt").string());
  sample.press(30, 0, 20261214);
  sample.flush(true);
  assert(TypingReport().view.totals[0] == "1");
  assert(TypingReport(true).message.starts_with("尚無統計") && !std::filesystem::exists(UserData() / "typing-stats.txt"));
  std::filesystem::remove_all(temp);

  std::map<std::string, std::string> config = {
      {"TraditionalChinese", "True"}, {"Japanese", "關閉"}, {"KeyboardLayout", "大千"}, {"SimplifiedKeyboardLayout", "與繁體相同"}};
  std::map<std::string, const Row*> rows;
  std::map<std::string, std::string> pages;
  for (const Group& group : Groups()) {
    for (const Row& row : group.rows) {
      if (!*row.key) continue;
      assert(rows.emplace(row.key, &row).second);
      pages[row.key] = group.title;
    }
  }
  auto enabled = [&](const char* key) {
    return RowEnabled(*rows.at(key), [&](const std::string& name) { return config[name]; });
  };
  assert(pages.at("TypingStats") == "打字統計" && !enabled("SwitchLife"));
  // 自訂選字鍵 (#56): its field only with 自訂 chosen, and nine different letters or digits.
  assert(!enabled(kCustomSelectionKeys));
  config["SelectionKeys"] = "自訂";
  assert(enabled(kCustomSelectionKeys));
  assert(SelectionKeysError("qwertasdf").empty() && SelectionKeysError("QWERTasdf").empty());
  assert(SelectionKeysError("asdfqwea") == "a 重複" && SelectionKeysError("Asdfqwera") == "a 重複");
  assert(SelectionKeysError("asdf;ghjk") == "只能用英文字母和數字" && SelectionKeysError("asdf") == "需要 9 個鍵，目前 4 個");
  config["TypingStats"] = "True";
  assert(enabled("SwitchLife") && std::string(rows.at("SwitchLife")->values[3]) == "50000000");
  assert(pages.at("ShiftToggle") == "快捷鍵" && pages.at("EnglishMode") == "輸入方式");
  assert(pages.at("CandidatePosition") == "選字" && pages.at("TypingCandidates") == "候選視窗");
  assert(!enabled("TraditionalChinese") && !enabled("ShiftToggle") && !enabled("CapsLockToggle"));
  assert(!enabled("ModePerApp"));
  assert(pages.at("ShowWidthFill") == "候選視窗" && !enabled("ShowWidthFill"));
  config["FullWidthToggle"] = "True";
  assert(!enabled("ShowWidthFill") && !enabled("BadgeColor") && !enabled("ShowModeOnFocus"));
  config["ShowModeBadge"] = "True";
  assert(enabled("ShowWidthFill") && enabled("BadgeColor") && enabled("ShowModeOnFocus"));
  config["FullWidthToggle"] = "False";
  config["Japanese"] = "羅馬字";
  assert(enabled("ModePerApp"));
  assert(enabled("TraditionalChinese") && enabled("ShiftToggle") && !enabled("CapsLockToggle"));
  config["TraditionalChinese"] = "False";
  assert(!enabled("ShiftToggle") && !enabled("BoBan"));
  config["EnglishMode"] = "True";
  assert(enabled("ShiftToggle") && enabled("CapsLockToggle"));
  assert(!enabled("TabSwitchesMode"));
  config["ZhuyinToEnglish"] = "True";
  assert(enabled("TabSwitchesMode"));
  config["EnglishMode"] = "False";
  assert(!enabled("TabSwitchesMode"));
  config["EnglishMode"] = "True";
  config.erase("ZhuyinToEnglish");
  config["EnglishToZhuyin"] = "True";
  assert(enabled("TabSwitchesMode"));
  config.erase("EnglishToZhuyin");
  config["TraditionalChinese"] = "True";
  config["Japanese"] = "關閉";
  config["SimplifiedToggle"] = "True";
  assert(!enabled("SimplifiedKey"));
  config["Simplified"] = "True";
  assert(enabled("SimplifiedKey"));
  config["EnglishMode"] = "False";
  assert(enabled("ModePerApp"));

  config["OmitTones"] = "True";
  config["Abbreviated"] = "True";
  assert(!enabled("OmitTones"));
  config["Abbreviated"] = "False";
  assert(enabled("OmitTones") && config["OmitTones"] == "True");
  config["BoBan"] = "True";
  for (auto key : {"CandidatePosition", "SpaceAction", "ReturnAction", "AddWordCursor", "OmitTones", "Abbreviated", "TypingCandidates",
                   "KeypadPicks", "NextDoubtful", "AssociatedPhrases"}) {
    assert(!enabled(key));
  }
  assert(!enabled("CompositionLimit") && !enabled("DigitPicks"));
  config["SimplifiedKeyboardLayout"] = "漢語拼音";
  assert(enabled("CompositionLimit") && !enabled("DigitPicks"));
  assert(enabled("BoBan") && enabled("Abbreviated") && enabled("TypingCandidates") && !enabled("OmitTones"));
  config["BoBan"] = "False";
  assert(enabled("NextDoubtful") && enabled("ProofPreview") && enabled("ChoosingProof"));
  config["KeyboardLayout"] = "微軟雙拼";
  assert(!enabled("NextDoubtful") && !enabled("ProofPreview") && !enabled("ChoosingProof"));
  assert(!enabled("BoBan") && enabled("ReturnAction") && enabled("AddWordCursor"));
  config["InputWindow"] = "True";
  assert(!enabled("ProofPreview") && !enabled("ChoosingProof"));
  config["Vertical"] = "直式";
  assert(!enabled("RowWidth"));
  assert(!enabled("KeypadPicks"));
  config["TypingCandidates"] = "True";
  assert(enabled("DigitPicks") && enabled("CompositionLimit"));
  assert(enabled("KeypadPicks"));

  // The update page offers the newest published vX.Y.Z release, whichever window shows it.
  ReleaseManifest releases;
  const std::string notes = "## 繁體中文\n\n- 修正\n";
  AddRelease(releases, {.tag = "v99.0.0", .body = notes, .draft = true});
  AddRelease(releases, {.tag = "v98.0.0", .body = notes, .prerelease = true});
  AddRelease(releases, {.tag = "v97.0.0-beta.1", .body = notes});
  AddRelease(releases, {.tag = "v1.x", .body = notes});
  AddRelease(releases, {.tag = "v96.1.0", .htmlUrl = "page", .publishedAt = "2026-12-15T00:00:00Z", .body = notes, .installShUrl = "sh"});
  AddRelease(releases, {.tag = "v0.1.0", .body = "no notes"});
  assert(releases.latest == "96.1.0" && releases.htmlUrl == "page" && releases.installShUrl == "sh");
  assert(releases.releases.size() == 1 && releases.releases[0].date == "2026-12-15");
  assert(IsNewerThanInstalled(releases.latest) && !IsNewerThanInstalled("0.1.0") && !IsNewerThanInstalled(PROJECTKEY_VERSION));
  assert(SafeUpdateUrl("https://github.com/KoukeNeko/Project-Key/releases/download/v1.0.0/install.sh"));
  assert(!SafeUpdateUrl("https://evil.example/install.sh"));
  assert(ScriptUpdateCommand("https://github.com/KoukeNeko/Project-Key/releases/download/v1.0.0/install.sh", "").empty());
  assert(ScriptUpdateCommand("https://evil.example/install.sh", std::string(64, 'a')).empty());
  assert(!ScriptUpdateCommand("https://github.com/KoukeNeko/Project-Key/releases/download/v1.0.0/install.sh", "sha256:" + std::string(64, 'a')).empty());
}
