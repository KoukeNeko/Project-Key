#include "common/SharedPhrases.h"
#include "controller/Environment.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_set>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include "common/FileReads.h"
#include "common/PhraseFile.h"
#include "common/TypingStats.h"
#include "controller/LearningStore.h"
#include "model/EnglishWords.h"
#include "model/Models.h"

namespace ProjectKey {

std::string PinyinUserChoicesPath(const Environment& env) {
  if (!env.pinyinUserChoicesPath.empty()) return env.pinyinUserChoicesPath;
  if (env.userChoicesPath.empty()) return "";
  return Utf8(Path(env.userChoicesPath).replace_filename("pinyin-choices.txt"));
}

void EnsurePinyinLearning(Environment& env) {
  if (env.userModel && !env.pinyinUserModel) env.pinyinUserModel = NewUserModel();
  if (env.userChoices && !env.pinyinUserChoices) {
    env.pinyinUserChoices = std::make_shared<UserChoices>();
    std::string path = PinyinUserChoicesPath(env);
    if (!path.empty()) env.pinyinUserChoices->load(path);
  }
  if (env.userChoices && env.pinyinUserChoices) {
    env.userChoices->shareWith(env.pinyinUserChoices);
    env.pinyinUserChoices->shareWith(env.userChoices);
  }
}

void ClearPinyinChoices(Environment& env) {
  if (env.pinyinUserModel) *env.pinyinUserModel = *NewUserModel();
  if (env.pinyinUserChoices) {
    env.pinyinUserChoices->clear();
    env.pinyinUserChoicesDirty = true;
    env.pinyinUserChoicesStamp = FileStamp(PinyinUserChoicesPath(env));
    SaveUserChoices(env, /*force=*/true);
  }
}

void ClearRecentChoices(Environment& env) {
  for (const auto& model : {env.userModel, env.japaneseUserModel}) if (model) *model = *NewUserModel();
}

void ClearChoices(Environment& env, bool clearStats) {
  env.refines->cancelAndWait();
  // All data was deleted, with counts not saved yet. Clearing only the choices leaves the counts.
  if (clearStats && env.typingStats && env.typingStats->missing()) env.typingStats.reset();
  ClearRecentChoices(env);
  // Whatever the files hold by now goes too: it is not read again first.
  if (env.userChoices) {
    env.userChoices->clear();
    env.userChoicesDirty = true;
    env.userChoicesStamp = FileStamp(env.userChoicesPath);
  }
  ClearPinyinChoices(env);
  if (env.userChoicesDirty) SaveUserChoices(env, /*force=*/true);
  if (!env.personal) return;
  env.personal->clear();
  env.personalDirty = true;
  env.personalStamp = FileStamp(env.personalPath);
  SavePersonal(env, /*force=*/true);
}

bool UseNewestModels(Environment& env, const std::string& bundled, const std::string& downloaded) {
  std::filesystem::path dir = ModelsDirectory(Path(bundled), Path(downloaded));
  auto lm = std::make_shared<Lexicon>();
  lm->loadLanguageModel(Utf8(dir / "data.txt").c_str());
  // A damaged download at start, with nothing loaded yet: the bundled models serve. Later, the
  // models in use stay, as below.
  if (!lm->isDataModelLoaded() && !env.lm && dir != Path(bundled)) {
    dir = Path(bundled);
    lm = std::make_shared<Lexicon>();
    lm->loadLanguageModel(Utf8(dir / "data.txt").c_str());
  }
  if (!lm->isDataModelLoaded()) return false;
  lm->loadEmoji(Utf8(Path(bundled) / "emoji.txt"));  // not a model: the bundled one always serves
  if (!env.simplified) env.simplified = LoadSimplified(Utf8(Path(bundled) / "TSCharacters.txt"));  // likewise
  if (!env.mixedWords) {
    env.mixedWords = std::make_shared<MixedWords>();
    if (!env.mixedWords->load(Utf8(Path(bundled) / "mixed-words"))) {
      env.mixedWords->load(Utf8(Path(bundled) / "mixed-words.txt"));
    }
  }
  if (!env.isEnglish) {  // likewise
    auto english = std::make_shared<EnglishWords>();
    if (english->load(Utf8(Path(bundled) / "english-words.txt"))) {
      env.isEnglish = [english](const std::string& text) { return english->contains(text); };
    }
  }
  env.japanesePath = Utf8(Path(bundled) / "japanese.txt");  // likewise, and read when 日 is first switched to
  auto bigram = std::make_shared<Bigram>();
  auto chars = std::make_shared<CharModel>();
  env.lm = lm;
  env.bigram = bigram->load(Utf8(dir / "bigram.bin")) ? bigram : nullptr;
  env.chars = chars->load(Utf8(dir / "chars.bin")) ? chars : nullptr;
  // Optional, and not in model releases yet: the bundled one serves when the newest release lacks it.
  auto sentences = std::make_shared<SentenceModel>();
  env.sentences = sentences->load(Utf8(dir / "sentence.bin")) || sentences->load(Utf8(Path(bundled) / "sentence.bin"))
                      ? sentences
                      : nullptr;
  FileReads::DropCache();  // what the loads read; typing reads its own
  ++env.models;
  env.userPhrasesStamp.reset();  // the new lexicon has none yet
  env.excludedPhrasesStamp.reset();
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(Path(downloaded), error)) {
    // Best effort: Windows keeps a release open while a composer still maps it; the next start removes it.
    if (entry.path() != dir && entry.path().extension() != ".partial") std::filesystem::remove_all(entry.path(), error);
  }
  // Clean up the retired advanced model folder (advanced.gguf, ~1.3 GB) beside downloaded models.
  if (!downloaded.empty()) {
    std::filesystem::path retired = Path(downloaded).parent_path() / "advanced";
    if (!retired.empty()) std::filesystem::remove_all(retired, error);
  }
  return true;
}

void ReleaseModelPages(const Environment& env) {
  if (env.lm) env.lm->releasePages();
  if (env.bigram) env.bigram->releasePages();
  if (env.chars) env.chars->releasePages();
  if (env.sentences) env.sentences->releasePages();
  if (env.japanese) env.japanese->releasePages();
  if (env.japaneseBigram) env.japaneseBigram->releasePages();
  if (env.japaneseSentences) env.japaneseSentences->releasePages();
}

std::string ExcludedPhrasesPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "exclude-phrases.txt");
}

std::string JapanesePhrasesPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "japanese-phrases.txt");
}

std::string JapaneseExcludedPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "japanese-exclude-phrases.txt");
}

void ReloadLearning(Environment& env) {
  RefineCoordinator* refines = env.refines.get();
  if (ReloadLearningFile(env.userChoices, env.userChoicesPath, env.userChoicesStamp, env.userChoicesDirty, refines)) {
    ClearRecentChoices(env);
  }
  if (ReloadLearningFile(env.pinyinUserChoices, PinyinUserChoicesPath(env), env.pinyinUserChoicesStamp, env.pinyinUserChoicesDirty, refines) &&
      env.pinyinUserModel) {
    *env.pinyinUserModel = *NewUserModel();
  }
  ReloadLearningFile(env.personal, env.personalPath, env.personalStamp, env.personalDirty, refines);
}

void AttachLearning(Environment& env, const std::string& folder) {
  if (!env.personalPath.empty()) return;
  env.personalPath = Utf8(Path(folder) / "personal.txt");
  env.userChoicesPath = Utf8(Path(folder) / "choices.txt");
  auto attach = [&](auto& model, const std::string& path, auto& stamp, bool& dirty, auto learnedIn) {
    if (!model) return;
    auto learned = learnedIn(*model);
    // A missing or unreadable file leaves the model as it was.
    if (!ReloadLearningFile(model, path, stamp, dirty, env.refines.get()) || learned.empty()) return;
    model->merge(learned);
    dirty = true;
  };
  auto entries = [](const UserChoices& choices) { return choices.entries(); };
  attach(env.userChoices, env.userChoicesPath, env.userChoicesStamp, env.userChoicesDirty, entries);
  attach(env.pinyinUserChoices, PinyinUserChoicesPath(env), env.pinyinUserChoicesStamp, env.pinyinUserChoicesDirty, entries);
  attach(env.personal, env.personalPath, env.personalStamp, env.personalDirty,
         [](const PersonalModel& personal) { return personal.counts(); });
  SaveUserChoices(env, /*force=*/true);
  SavePersonal(env, /*force=*/true);
}

void ReloadUserPhrases(Environment& env) {
  if (env.userPhrasesPath.empty()) return;
  using Stamp = decltype(env.userPhrasesStamp);
  auto stampOf = FileStamp;
  Romanization romanization = RomanizationOf(KeyboardLayoutInUse(env));
  bool refreshAliases = false;
  auto reload = [&](Lexicon& lexicon, const std::string& path, const std::string& excludedPath, Stamp& known, Stamp& excludedKnown) {
    Stamp stamp = stampOf(path), excludedStamp = stampOf(excludedPath);
    if (!refreshAliases && stamp == known && excludedStamp == excludedKnown && (lexicon.isJapanese() || romanization == env.userPhrasesRomanization)) return;
    known = stamp;
    excludedKnown = excludedStamp;
    env.refines->cancelAndWait();  // the reranks in the background read the lexicon
    lexicon.loadUserPhrases(path, excludedPath, lexicon.isJapanese() ? Romanization::kNone : romanization,
                            lexicon.isJapanese() ? JapaneseAliases(ReadWholeFile(env.userPhrasesPath)) : "");
    env.userPhrasesVersion++;
  };
  auto previousVersion = env.userPhrasesVersion;
  reload(*env.lm, env.userPhrasesPath, ExcludedPhrasesPath(env), env.userPhrasesStamp, env.excludedPhrasesStamp);
  env.userPhrasesRomanization = romanization;
  if (env.japanese) {
    refreshAliases = previousVersion != env.userPhrasesVersion;
    reload(*env.japanese, JapanesePhrasesPath(env), JapaneseExcludedPath(env), env.japanesePhrasesStamp, env.japaneseExcludedStamp);
  }
}

std::vector<std::string> DictationWords(const Environment& env) {
  std::vector<std::string> words;
  std::unordered_set<std::string> seen, blocked;
  if (!env.userPhrasesPath.empty()) {
    std::istringstream file(ReadWholeFile(env.userPhrasesPath));
    for (std::string line; std::getline(file, line);) {
      SharedPhrase phrase(line);
      if (!phrase.speech) blocked.insert(phrase.word);
      if (phrase.speech && !phrase.word.empty() && seen.insert(phrase.word).second) words.push_back(phrase.word);
    }
    std::erase_if(words, [&](const auto& word) { return blocked.contains(word); });
    std::reverse(words.begin(), words.end());  // the file's newest words are at its end
  }
  // Flywheel: feed recently auto-learned user words into dictation vocabulary biasing as well.
  for (const auto& choices : {env.userChoices, env.pinyinUserChoices}) {
    if (!choices) continue;
    for (const std::string& learned : choices->recentNewWords()) {
      if (!blocked.contains(learned) && seen.insert(learned).second) words.push_back(learned);
    }
  }
  return words;
}

std::shared_ptr<const std::unordered_map<char32_t, char32_t>> LoadSimplified(const std::string& path) {
  std::ifstream file(Path(path));
  if (!file) return nullptr;
  auto table = std::make_shared<std::unordered_map<char32_t, char32_t>>();
  for (std::string line; std::getline(file, line);) {
    if (line.empty() || line[0] == '#') continue;
    size_t i = 0;
    char32_t traditional = NextCodePoint(line, i);
    if (i >= line.size() || line[i] != '\t') continue;
    i++;
    char32_t simplified = NextCodePoint(line, i);
    if (traditional != simplified && (traditional > 0xffff) == (simplified > 0xffff)) table->emplace(traditional, simplified);
  }
  return table;
}

std::string ToSimplified(const std::unordered_map<char32_t, char32_t>& table, const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    size_t start = i;
    auto found = table.find(NextCodePoint(text, i));
    if (found == table.end()) {
      out.append(text, start, i - start);
      continue;
    }
    AppendUtf8(out, static_cast<uint32_t>(found->second));
  }
  return out;
}

bool SimplifiedClient::on() const {
  return env_.simplified && env_.settings && WritesSimplified(env_);
}

std::string SimplifiedClient::convert(const std::string& text) const {
  return on() ? ToSimplified(*env_.simplified, text) : text;
}

void SimplifiedClient::setComposition(const Composition& composition) {
  Composition converted = composition;
  converted.text = convert(composition.text);
  converted.typed = convert(composition.typed);
  converted.sentence = convert(composition.sentence);
  app_.setComposition(converted);
}

// shortcut: two Traditional candidates can show as the same Simplified one (髮, 發 as 发); they stay apart.
PanelContent SimplifiedClient::convert(const PanelContent& content) const {
  if (!on()) return content;
  PanelContent converted = content;
  for (std::string& segment : converted.segments) segment = convert(segment);
  for (auto& row : converted.rows) {
    for (std::string& cell : row) cell = convert(cell);
  }
  for (std::string& tab : converted.tabs) tab = convert(tab);
  converted.replacedText = convert(content.replacedText);
  return converted;
}

}  // namespace ProjectKey
