// Compare every compiled record with the source, then check fallback and overlays.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "TestDirectory.h"
#include "engines/zhuyin/ZhuyinModel.h"
#include "model/Lexicon.h"

int main(int argc, char** argv) {
  assert(argc == 3);
  namespace fs = std::filesystem;
  const auto text = TestRoot() / "data.txt";
  const auto binary = TestRoot() / "data.txt.pklx";
  fs::copy_file(argv[1], text);
  fs::copy_file(argv[2], binary);
  ProjectKey::Lexicon plain, compiled;
  plain.loadLanguageModel(argv[1]);
  compiled.loadLanguageModel(text.string().c_str());
  assert(compiled.hasFlatLexicon());
  assert(!compiled.hasUnigrams("nonexistent-reading-123456"));
  std::ifstream input(text);
  std::string line, previous;
  size_t keys = 0;
  while (std::getline(input, line)) {
    if (line.empty() || line[0] == '#') continue;
    auto key = line.substr(0, line.find(' '));
    if (key == previous) continue;
    previous = key;
    ++keys;
    const auto a = plain.getUnigrams(key);
    const auto b = compiled.getUnigrams(key);
    assert(compiled.hasUnigrams(key) && a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
      assert(a[i].rawValue() == b[i].rawValue() && a[i].score() == b[i].score());
    }
  }
  assert(keys > 0);
  for (const auto& prefix : {"ㄋ", "ㄋㄧˇ-", "ㄓㄨㄥ-ㄨ"}) {
    for (size_t length : {1, 2, 3}) {
      auto expected = plain.matchingReadings(prefix, length);
      std::erase_if(expected, [&](const std::string& s) {
        return static_cast<size_t>(std::count(s.begin(), s.end(), '-')) + 1 != length;
      });
      assert(expected == compiled.matchingReadings(prefix, length));
    }
  }
  // Pattern-pruned matchingReadings (exact, toneless, wildcard, limit=1) and matchingTopReadings
  // must match the plain lexicon and preserve ZhuyinModel results.
  {
    using RC = ProjectKey::FlatLexicon::ReadingConstraint;
    const std::vector<std::vector<RC>> patterns = {
        {RC{"ㄋㄧˇ", false, false}, RC{"ㄏㄠˇ", false, false}},
        {RC{"ㄐㄧㄣ", true, false}, RC{"ㄊㄧㄢ", true, false}},
        {RC{"ㄒ", true, true}, RC{"ㄧ", true, true}},
        {RC{"ㄓㄨㄥ", true, false}, RC{"ㄨ", true, true}},
    };
    for (const auto& pat : patterns) {
      auto expAll = plain.matchingReadings(pat);
      auto gotAll = compiled.matchingReadings(pat);
      std::sort(expAll.begin(), expAll.end());
      std::sort(gotAll.begin(), gotAll.end());
      assert(expAll == gotAll);
      const auto one = compiled.matchingReadings(pat, /*limit=*/1);
      assert(one.size() == (expAll.empty() ? 0u : 1u));
      if (!one.empty()) assert(std::find(expAll.begin(), expAll.end(), one[0]) != expAll.end());
    }
    const auto topReadings = compiled.matchingTopReadings({RC{"ㄒ", true, true}, RC{"ㄧ", true, true}}, 160);
    assert(!topReadings.empty() && topReadings.size() <= 160);
    auto plainShared = std::make_shared<ProjectKey::Lexicon>();
    plainShared->loadLanguageModel(argv[1]);
    auto compShared = std::make_shared<ProjectKey::Lexicon>();
    compShared->loadLanguageModel(text.string().c_str());
    assert(compShared->hasFlatLexicon());
    ProjectKey::ZhuyinModel zmPlain(plainShared, /*abbreviated=*/true, /*fuzzy=*/false);
    ProjectKey::ZhuyinModel zmComp(compShared, /*abbreviated=*/true, /*fuzzy=*/false);
    assert(zmPlain.hasUnigrams("ㄒ*-ㄧ*") == zmComp.hasUnigrams("ㄒ*-ㄧ*"));
    assert(zmComp.hasUnigrams("ㄒ*-ㄧ*"));
    const auto wPlain = zmPlain.getUnigrams("ㄒ*-ㄧ*");
    const auto wComp = zmComp.getUnigrams("ㄒ*-ㄧ*");
    assert(!wPlain.empty() && !wComp.empty());
    // Top-scoring words must match identically between plain and compiled top-160 readings.
    for (size_t i = 0; i < std::min<size_t>(20, std::min(wPlain.size(), wComp.size())); ++i) {
      assert(wPlain[i].value() == wComp[i].value() && wPlain[i].score() == wComp[i].score());
    }
  }
  const auto user = TestRoot() / "user.txt", excluded = TestRoot() / "excluded.txt";
  std::ofstream(user) << "測試詞 ㄋㄧˇ-ㄏㄠˇ\n";
  std::ofstream(excluded) << "你好 ㄋㄧˇ-ㄏㄠˇ\n";
  compiled.loadUserPhrases(user.string(), excluded.string());
  const auto words = compiled.getUnigrams("ㄋㄧˇ-ㄏㄠˇ");
  assert(!words.empty() && words.front().value() == "測試詞");
  for (const auto& w : words) assert(w.value() != "你好");
  {
    using RC = ProjectKey::FlatLexicon::ReadingConstraint;
    const auto topWithUser = compiled.matchingTopReadings({RC{"ㄋ", true, true}, RC{"ㄏ", true, true}}, 160);
    assert(std::find(topWithUser.begin(), topWithUser.end(), "ㄋㄧˇ-ㄏㄠˇ") != topWithUser.end());
  }

  // Test a different source of the same length and a truncated binary.
  const auto other = TestRoot() / "other.txt";
  fs::copy_file(text, other);
  std::fstream(other, std::ios::binary | std::ios::in | std::ios::out).seekp(-1, std::ios::end).put(' ');
  fs::copy_file(binary, other.string() + ".pklx");
  compiled.loadLanguageModel(other.string().c_str());
  assert(!compiled.hasFlatLexicon());
  fs::resize_file(binary, 51);
  compiled.loadLanguageModel(text.string().c_str());
  assert(!compiled.hasFlatLexicon() && compiled.hasUnigrams("ㄋㄧˇ"));
  std::cout << "FlatLexiconTest passed: " << keys << " keys\n";
}
