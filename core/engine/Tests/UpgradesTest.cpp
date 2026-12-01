// Comprehensive verification test suite for Project Key engine upgrades:
// Reading Prior, 64-char Recurrence, Tone-3 Sandhi, Learn Guard, Sentence-Level Doubtful,
// PKSM0002 INT8 SentenceModel, UserChoices (decay/anti-pollution/new-word/forget/dictation),
// MixedWords, Privacy Gate & DiagLog, Context-Aware iOS KeyOdds, and WASM C-ABI Bridge.
// Usage: UpgradesTest <data.txt> <mixed-words.txt>
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "Composer.h"
#include "Controller.h"
#include "KeyOdds.h"
#include "MixedWords.h"
#include "UserChoices.h"
#include "../../platforms/macos/Sources/DiagLog.h"

extern "C" {
int pk_init(const char* dataPath, const char* mixedWordsPath);
void pk_reset();
void pk_set_text_before(const char* text);
int pk_type_key(int ch);
int pk_choose_segment(int segmentIndex, const char* value);
const char* pk_state_json();
}

namespace {

using ProjectKey::Composer;
using ProjectKey::Controller;
using ProjectKey::Environment;
using ProjectKey::Key;
using ProjectKey::KeyEvent;
using ProjectKey::Lexicon;
using ProjectKey::MixedWords;
using ProjectKey::SentenceModel;
using ProjectKey::Setting;
using ProjectKey::Settings;
using ProjectKey::UserChoices;

void TypeKeys(Composer& composer, const std::string& keys) {
  for (char key : keys) {
    auto res = key == ' ' ? composer.completeWithFirstTone() : composer.typeReadingKey(key);
    assert(res == Composer::KeyResult::kHandled);
  }
}

std::string TempPath(const char* name) {
  const char* dir = std::getenv("TMPDIR");
  if (!dir) dir = std::getenv("TEMP");
  return std::string(dir ? dir : "/tmp") + "/" + name;
}

class MemorySettings : public Settings {
 public:
  std::optional<int> stored(Setting setting) const override {
    auto it = values_.find(static_cast<int>(setting));
    return it == values_.end() ? std::nullopt : std::optional<int>(it->second);
  }
  void set(Setting setting, int value) override { values_[static_cast<int>(setting)] = value; }

 private:
  std::unordered_map<int, int> values_;
};

class MockClient : public ProjectKey::Client {
 public:
  std::string inserted;
  std::string beforeCaret;
  int beeps = 0;
  void insertText(const std::string& text) override { inserted += text; }
  void setComposition(const ProjectKey::Composition&) override {}
  void showPanel(const ProjectKey::PanelContent&) override {}
  void hidePanel() override {}
  void showIndicator(const std::string&) override {}
  void beep() override { beeps++; }
  std::string textBeforeCaret() override { return beforeCaret; }
};

// Writes a synthetic PKSM0002 (per-row INT8) SentenceModel mirroring ComposerTest's WriteSentenceModel.
void WriteSentenceModelV2(const std::string& path, const std::vector<std::string>& characters, const char* favored,
                          uint32_t flags = 1) {
  const uint32_t embd = 2, context = 16, vocab = 5 + static_cast<uint32_t>(characters.size());
  std::ofstream out(path, std::ios::binary);
  out.write("PKSM0002", 8);
  for (uint32_t v : {vocab, 1u, 1u, embd, context, flags}) out.write(reinterpret_cast<const char*>(&v), 4);
  std::vector<uint32_t> codePoints(5, 0);
  for (const std::string& c : characters) codePoints.push_back(ProjectKey::CharModel::CodePoints(c)[0]);
  out.write(reinterpret_cast<const char*>(codePoints.data()), codePoints.size() * 4);

  auto writeZerosF32 = [&](size_t count) {
    std::vector<float> z(count, 0.0f);
    out.write(reinterpret_cast<const char*>(z.data()), static_cast<std::streamsize>(z.size() * sizeof(float)));
  };
  auto writeZeroInt8Matrix = [&](size_t rows, size_t cols) {
    std::vector<float> scales(rows, 1.0f);
    std::vector<int8_t> data(rows * cols, 0);
    out.write(reinterpret_cast<const char*>(scales.data()), static_cast<std::streamsize>(scales.size() * sizeof(float)));
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  };

  // tokenEmbedding [vocab][embd]: favored row has [8.0, 0.0] -> scale = 8.0/127.0, q = [127, 0]
  std::vector<float> tokScales(vocab, 1.0f);
  std::vector<int8_t> tokData(vocab * embd, 0);
  for (size_t v = 5; v < vocab; v++) {
    if (favored && characters[v - 5] == favored) {
      tokScales[v] = 8.0f / 127.0f;
      tokData[v * embd] = 127;
    }
  }
  out.write(reinterpret_cast<const char*>(tokScales.data()), static_cast<std::streamsize>(tokScales.size() * sizeof(float)));
  out.write(reinterpret_cast<const char*>(tokData.data()), static_cast<std::streamsize>(tokData.size()));

  writeZerosF32(context * embd);          // positionEmbedding
  writeZerosF32(embd);                    // ln1w
  writeZerosF32(embd);                    // ln1b
  writeZeroInt8Matrix(embd, 3 * embd);    // attnW
  writeZerosF32(3 * embd);                // attnB
  writeZeroInt8Matrix(embd, embd);        // projW
  writeZerosF32(embd);                    // projB
  writeZerosF32(embd);                    // ln2w
  writeZerosF32(embd);                    // ln2b
  writeZeroInt8Matrix(embd, 4 * embd);    // fcW
  writeZerosF32(4 * embd);                // fcB
  writeZeroInt8Matrix(4 * embd, embd);    // fcProjW
  writeZerosF32(embd);                    // fcProjB
  writeZerosF32(embd);                    // lnfW
  float lnfB[2] = {favored ? 1.0f : 0.0f, 0.0f};
  out.write(reinterpret_cast<const char*>(lnfB), sizeof(lnfB));
}

void TestReadingPrior(std::shared_ptr<Lexicon> lm) {
  // Rare reading ㄎㄨㄞˋ for 會 is strongly penalized; primary ㄏㄨㄟˋ and sandhi 一/不 are untouched.
  double huiKuai = lm->readingPenalty("ㄎㄨㄞˋ", "會");
  double huiHui = lm->readingPenalty("ㄏㄨㄟˋ", "會");
  double yiSandhi = lm->readingPenalty("ㄧˊ", "一");
  double buSandhi = lm->readingPenalty("ㄅㄨˊ", "不");
  double hePrimary = lm->readingPenalty("ㄏㄜˊ", "和");
  assert(huiKuai < -2.0);
  assert(huiHui == 0.0);
  assert(yiSandhi == 0.0);
  assert(buSandhi == 0.0);
  assert(hePrimary == 0.0);
  std::printf("  [ok] ReadingPrior (ㄎㄨㄞˋ 會=%.2f, ㄏㄜˊ 和=%.2f)\n", huiKuai, hePrimary);
}

void TestRecurrence64AndSandhi(std::shared_ptr<Lexicon> lm) {
  // 1. 64-char recurrence across an intervening clause with punctuation.
  std::string bgPath = TempPath("UpgradesTest-recur-bg.bin");
  assert(ProjectKey::Bigram::save(bgPath, {"反映", "反應"}, {{0ull << 32 | 0, -5.0f}}));
  auto bg = std::make_shared<ProjectKey::Bigram>();
  assert(bg->load(bgPath));
  Composer c(lm, bg);
  TypeKeys(c, "z03u/4");  // without prior context -> 反應
  assert(c.text() == "反應");
  c.clear();
  c.setTextBefore("我們先整理一下用戶的反映，接下來還要確認這三十個字之後再繼續討論大家的");
  TypeKeys(c, "z03u/4");  // ㄈㄢˇ ㄧㄥˋ -> boosted to 反映 by 64-char recurrence!
  assert(c.text() == "反映");
  std::remove(bgPath.c_str());

  // 2. Tone-3 sandhi fallback for a tone-2 syllable absent from dictionary (ㄨㄛˊ -> ㄨㄛˇ).
  Composer sandhi(lm);
  assert(sandhi.typeReadingKey('j') == Composer::KeyResult::kHandled);
  assert(sandhi.typeReadingKey('i') == Composer::KeyResult::kHandled);
  assert(sandhi.typeReadingKey('6') == Composer::KeyResult::kHandled);  // ㄨㄛˊ -> ㄨㄛˇ
  assert(sandhi.text() == "我");
  std::printf("  [ok] Recurrence64 & Tone-3 Sandhi\n");
}

void TestPksmV2AndLearnGuard(std::shared_ptr<Lexicon> lm) {
  std::string v2Path = TempPath("UpgradesTest-v2.bin");
  WriteSentenceModelV2(v2Path, {"候", "選", "字", "自"}, "自", /*flags=*/3);
  auto model = std::make_shared<SentenceModel>();
  assert(model->load(v2Path));
  assert(model->formatVersion() == 2 && model->flags() == 3);
  SentenceModel::Cache cache;
  auto enc = model->encode(ProjectKey::CharModel::CodePoints("候選自"));
  auto encAlt = model->encode(ProjectKey::CharModel::CodePoints("候選字"));
  assert(enc && encAlt);
  auto scores = model->log10Probabilities({*enc, *encAlt}, cache);
  assert(scores[0] > scores[1] + 2.0);

  // Learn Guard: once user explicitly picks 字, SentenceModel favoring 自 must NOT revert it.
  std::string bgPath = TempPath("UpgradesTest-guard-bg.bin");
  assert(ProjectKey::Bigram::save(bgPath, {"候選", "字", "自"}, {{0ull << 32 | 0, -5.0f}}));
  auto bg = std::make_shared<ProjectKey::Bigram>();
  assert(bg->load(bgPath));
  Composer c(lm, bg);
  c.setSentenceModel(model);
  TypeKeys(c, "c.4vm03y4");  // 候選自 (sentence model favors 自)
  assert(c.text() == "候選自");
  assert(c.choose(c.segments().back(), "字", /*fromEnd=*/true));
  assert(c.text() == "候選字");  // Learn Guard keeps user's explicit choice!
  std::remove(v2Path.c_str());
  std::remove(bgPath.c_str());
  std::printf("  [ok] PKSM0002 INT8 & LearnGuard\n");
}

void TestUserChoicesAndDictationFlywheel(std::shared_ptr<Lexicon> lm) {
  UserChoices choices;
  const int64_t day0 = UserChoices::Today();

  // 1. Single-char anti-pollution: no context & no nextSyllable must NOT store globally.
  choices.observe("", "", "ㄗˋ", "自", "字", day0);
  assert(choices.empty());

  // 2. Single-char WITH 2-char Han context works only in that context.
  choices.observe("候選", "", "ㄗˋ", "自", "字", day0);
  double bSame = choices.boost("候選", "", "ㄗˋ", "自", day0);
  double bOther = choices.boost("其他", "", "ㄗˋ", "自", day0);
  assert(bSame > 0.3 && bOther == 0.0);

  // 3. 14-day half-life decay halves weight after 14 days.
  double bLater = choices.boost("候選", "", "ㄗˋ", "自", day0 + 28);
  assert(bLater > 0.0 && bLater < bSame);

  // 4. Displaced word weight is halved on opposite pick.
  choices.observe("候選", "", "ㄗˋ", "字", "自", day0);
  double bAfterDisplace = choices.boost("候選", "", "ㄗˋ", "自", day0);
  assert(bAfterDisplace < bSame);

  // 5. Auto new-word learning: rejects function words & strong dict shadow; accepts valid 2-4 Han word.
  assert(!choices.learnNewWord("ㄨㄛˇ-ㄉㄜ˙", "我的", false, day0));
  assert(!choices.learnNewWord("ㄎㄜ-ㄋㄢˊ", "柯南", true, day0));
  assert(choices.learnNewWord("ㄎㄜ-ㄋㄢˊ", "柯南", false, day0));
  auto nw = choices.newWordsFor("ㄎㄜ-ㄋㄢˊ", day0);
  assert(nw.size() == 1 && nw[0] == "柯南");

  // 6. Save (atomic 0600) + reload + DictationWords flywheel.
  std::string path = TempPath("UpgradesTest-choices.txt");
  assert(choices.save(path));
#ifndef _WIN32
  using std::filesystem::perms;
  assert(std::filesystem::status(path).permissions() == (perms::owner_read | perms::owner_write));
#endif
  auto reloaded = std::make_shared<UserChoices>();
  assert(reloaded->load(path));
  assert(reloaded->newWordsFor("ㄎㄜ-ㄋㄢˊ", day0).size() == 1);

  Environment env;
  env.userChoices = reloaded;
  auto dictWords = ProjectKey::DictationWords(env);
  assert(std::find(dictWords.begin(), dictWords.end(), "柯南") != dictWords.end());

  // 7. Forget removes all records for (reading, word).
  assert(reloaded->forget("ㄎㄜ-ㄋㄢˊ", "柯南"));
  assert(reloaded->newWordsFor("ㄎㄜ-ㄋㄢˊ", day0).empty());
  std::remove(path.c_str());

  // 8. Composer integration: learned new word surfaces in lookup & forget works.
  auto uc = std::make_shared<UserChoices>();
  uc->learnNewWord("ㄇㄛˊ-ㄌㄚ", "魔拉", false);
  Composer comp(lm);
  comp.setUserChoices(uc);
  TypeKeys(comp, "ai6x8 ");  // ㄇㄛˊ ㄌㄚ
  assert(comp.text() == "魔拉");
  std::printf("  [ok] UserChoices (decay, anti-pollution, new-word, 0600 save, forget, dictation flywheel)\n");
}

void TestMixedWordsAndControllerPrivacy(std::shared_ptr<Lexicon> lm, const std::string& mixedPath) {
  auto mixed = std::make_shared<MixedWords>();
  assert(mixed->load(mixedPath));
  auto cp = mixed->matches("cp", "ㄓˊ");
  assert(!cp.empty() && cp[0] == "CP值");
  auto hold = mixed->matches("HOLD", "ㄓㄨˋ");
  assert(!hold.empty() && hold[0] == "hold住");
  assert(mixed->officialCase("chatgpt") == std::optional<std::string>("ChatGPT"));
  assert(mixed->officialCase("macos") == std::optional<std::string>("macOS"));

  // Controller official-casing on Tab conversion + dynamic setPersonalEnabled privacy gate.
  Environment env;
  env.lm = lm;
  env.userModel = ProjectKey::NewUserModel();
  env.personal = std::make_shared<ProjectKey::PersonalModel>();
  env.userChoices = std::make_shared<UserChoices>();
  env.mixedWords = mixed;
  MemorySettings settings;
  env.settings = &settings;
  env.isEnglish = [](const std::string&) { return false; };  // even when spellchecker doesn't know "macos"
  MockClient client;
  Controller ctrl(env, client, /*personal=*/true);

  for (char c : std::string("macos")) {
    KeyEvent ev;
    ev.characters = std::string(1, c);
    ctrl.handleKey(ev);
  }
  KeyEvent tab;
  tab.key = Key::kTab;
  assert(ctrl.handleKey(tab));
  assert(client.inserted == "macOS");

  // Privacy gate: pausing personal prevents PersonalModel learning on commit.
  ctrl.toggleMode();  // back to Chinese
  ctrl.setPersonalEnabled(false);
  assert(!ctrl.personalEnabled());
  for (char c : std::string("rup wu0 ")) {
    KeyEvent ev;
    ev.key = (c == ' ') ? Key::kSpace : Key::kCharacter;
    ev.characters = std::string(1, c);
    ctrl.handleKey(ev);
  }
  KeyEvent ret;
  ret.key = Key::kReturn;
  ctrl.handleKey(ret);
  assert(env.personal->empty());

  // DiagLog must never leak user text or non-ASCII characters.
  ProjectKey::DiagLog::Shared().clear();
  ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kPrivacyPause, "com.1password.1password 秘密密碼");
  std::string report = ProjectKey::DiagLog::Shared().formatReport();
  assert(report.find("privacy_pause") != std::string::npos);
  assert(report.find("com.1password.1password") != std::string::npos);
  assert(report.find("秘密") == std::string::npos);
  std::printf("  [ok] MixedWords, Controller Privacy Gate & DiagLog\n");
}

void TestContextAwareKeyOdds(std::shared_ptr<Lexicon> lm) {
  std::string charsPath = TempPath("UpgradesTest-keyodds-chars.bin");
  auto code = [](const char* utf8) { return static_cast<uint64_t>(ProjectKey::CharModel::CodePoints(utf8)[0]); };
  ProjectKey::CharModel::Tables tables;
  for (const char* ch : {"今", "天", "年"}) tables.unigrams.push_back({code(ch), 0.01f});
  std::sort(tables.unigrams.begin(), tables.unigrams.end(),
            [](const auto& a, const auto& b) { return a.key < b.key; });
  tables.bigramContexts = {{code("今"), 0.1f}};
  tables.bigrams = {{code("今") << ProjectKey::CharModel::kBits | code("天"), 0.9f}};
  assert(ProjectKey::CharModel::save(charsPath, tables));
  ProjectKey::CharModel chars;
  assert(chars.load(charsPath));

  KeyOdds odds(*lm);
  auto base = odds.after("");
  auto afterJin = odds.after("", "今", nullptr, &chars);
  // With CharModel strongly predicting 天 (ㄊㄧㄢ) after 今, ㄊ must jump dramatically.
  assert(afterJin["ㄊ"] > base["ㄊ"] * 2.0);
  std::remove(charsPath.c_str());
  std::printf("  [ok] Context-Aware iOS KeyOdds (ㄊ base=%.4f -> after 今=%.4f)\n", base["ㄊ"], afterJin["ㄊ"]);
}

void TestWasmBridge(const std::string& dataPath, const std::string& mixedPath) {
  assert(pk_init(dataPath.c_str(), mixedPath.c_str()) == 1);
  for (char c : std::string("rup wu0 ")) assert(pk_type_key(c) == 1);
  std::string json = pk_state_json();
  assert(json.find("\"text\":\"今天\"") != std::string::npos);
  assert(json.find("\"segments\":[") != std::string::npos);
  pk_reset();
  assert(std::string(pk_state_json()).find("\"text\":\"\"") != std::string::npos);
  std::printf("  [ok] WASM Bridge C-ABI & JSON\n");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <data.txt> <mixed-words.txt>\n", argv[0]);
    return 2;
  }
  auto lm = std::make_shared<Lexicon>();
  lm->loadLanguageModel(argv[1]);
  assert(lm->isDataModelLoaded());

  std::printf("Running Project Key UpgradesTest...\n");
  TestReadingPrior(lm);
  TestRecurrence64AndSandhi(lm);
  TestPksmV2AndLearnGuard(lm);
  TestUserChoicesAndDictationFlywheel(lm);
  TestMixedWordsAndControllerPrivacy(lm, argv[2]);
  TestContextAwareKeyOdds(lm);
  TestWasmBridge(argv[1], argv[2]);
  std::printf("UpgradesTest passed (all 7 suites)!\n");
  return 0;
}
