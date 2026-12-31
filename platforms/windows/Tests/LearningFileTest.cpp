#include <cassert>
#include <fstream>
#include <random>
#include "common/Utf8.h"
#include "common/PhraseFile.h"
#include "common/TypingStats.h"
#include "model/LearningRecords.h"
#include "model/PersonalModel.h"

using namespace ProjectKey;
namespace fs = std::filesystem;

static std::string ReadBytes(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

int main() {
  auto dir = fs::temp_directory_path() / ("ProjectKey-learning-" + std::to_string(std::random_device{}()));
  if (!fs::create_directory(dir)) return 1;
  static int notifications = 0;
  LearningFile::notifyFailure = [](const std::string&, const char* reason) {
    assert(reason && std::string_view(reason).find("台北市") == std::string_view::npos);
    ++notifications;
  };
  auto personal = dir / "personal.txt";
  std::ofstream(personal) << "#\t1\n1\t台北市\n";
  for (auto name : {"choices.txt", "pinyin-choices.txt"})
    std::ofstream(dir / name) << "#\treading\t台北市\t2\t12345\n";
  PersonalModel model;
  auto legacy = ReadBytes(personal);
  assert(!model.save(Utf8(personal)) && ReadBytes(personal) == legacy);
  assert(notifications == 1 && LearningFile::lastFailure == LearningFile::kMigrationError);
  LearningFile::lastFailure = nullptr;
  auto choices = LearningRecords::Choices(dir);
  assert(!LearningFile::lastFailure);
  assert(choices.size() == 2 && choices.front().word == "台北市");
  auto typed = LearningRecords::TypedText(dir);
  assert(typed.size() == 1 && typed.front().text == "台北市");
  for (auto name : {"personal.txt", "choices.txt", "pinyin-choices.txt"}) {
    auto bytes = ReadBytes(dir / name);
    assert(bytes.starts_with("PK-DPAPI-1\n") && bytes.find("台北市") == std::string::npos);
  }
  assert(LearningRecords::ForgetChoices(dir, choices));
  assert(LearningRecords::Choices(dir).empty());
  assert(ReadBytes(dir / "choices.txt").starts_with("PK-DPAPI-1\n"));
  assert(model.load(Utf8(personal)) && !model.empty());
  auto damaged = ReadBytes(personal);
  damaged.resize(damaged.size() / 2);
  std::ofstream(personal, std::ios::binary) << damaged;
  assert(!model.load(Utf8(personal)) && !model.empty());
  assert(!model.save(Utf8(personal)) && ReadBytes(personal) == damaged);
  assert(LearningFile::lastFailure == LearningFile::kDecryptError);
  assert(LearningRecords::Clear(dir));
  assert(model.save(Utf8(personal)));
  assert(LearningRecords::ForgetTyped(dir, {"台北市"}));
  assert(model.load(Utf8(personal)) && model.empty());
  for (auto name : {"phrases.txt", "exclude-phrases.txt", "english-phrases.txt", "japanese-phrases.txt", "japanese-exclude-phrases.txt"}) {
    auto file = dir / name;
    auto path = Utf8(file);
    std::ofstream(file, std::ios::binary) << "台北市";
    assert(ReadWholeFile(path) == "台北市");
    assert(ReadBytes(file).starts_with("PK-DPAPI-1\n") && ReadBytes(file).find("台北市") == std::string::npos);
    assert(AppendLine(path, "漢字 か-ん-じ\n"));
    assert(!LearningFile::UpdatePhrases(path, "台北市", "stale"));
    assert(LearningFile::lastFailure == LearningFile::kConflict);
    assert(ReadWholeFile(path) == "台北市\n漢字 か-ん-じ\n");
    assert(RemoveLastLine(path, "漢字 か-ん-じ\n"));
    assert(LearningFile::UpdatePhrases(path, "台北市\n", "改寫\n"));
    assert(ReadWholeFile(path) == "改寫\n");
    std::ofstream(file, std::ios::binary) << damaged;
    assert(!AppendLine(path, "保留\n") && ReadBytes(file) == damaged);
  }
  auto stats = dir / "typing-stats.txt";
  {
    std::ofstream legacyStats(stats);
    legacyStats << "PK1 77";
    for (int i = 0; i < 128 + 7 * 4; ++i) legacyStats << " 0";
  }
  TypingStats counters(Utf8(stats));
  assert(counters.saved() && ReadBytes(stats).starts_with("PK-DPAPI-1\n"));
  counters.press(14, 0, 20261220);
  counters.flush(true);
  assert(ReadBytes(stats).find("PK1 77") == std::string::npos);
  assert(TypingStats(Utf8(stats)).report().find("Backspace  1") != std::string::npos);
  std::ofstream(stats, std::ios::binary) << damaged;
  counters.press(14, 0, 20261220);
  counters.flush(true);
  assert(ReadBytes(stats) == damaged);
  assert(LearningFile::lastFailure == LearningFile::kDecryptError);
  std::ofstream(stats, std::ios::binary) << "PK-DPAPI-2\n";
  assert(!TypingStats(Utf8(stats)).saved());
  assert(LearningFile::lastFailure == LearningFile::kInvalidError);
  LearningFile::notifyFailure = nullptr;
  fs::remove_all(dir);
}
