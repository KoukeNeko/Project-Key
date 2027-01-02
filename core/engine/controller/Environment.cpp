#include "common/SharedPhrases.h"
#include "controller/Environment.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_set>
#include <utility>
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
#include "model/ThirdPartyModels.h"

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

bool UseNewestModels(Environment& env, const std::string& bundled, const std::string& downloaded,
                     const std::string& userData) {
  if (env.refines) env.refines->cancelAndWait();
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
      if (!env.isEnglishPrefix) {
        env.isEnglishPrefix = [english](const std::string& prefix) { return english->hasPrefix(prefix); };
      }
    }
  }
  env.japanesePath = Utf8(Path(bundled) / "japanese.txt");  // likewise, and read when 日 is first switched to
  env.lm = lm;
  env.shanjieLm = nullptr;

  // Check if a third-party selection model is requested and installed.
  bool loadedThirdParty = false;
  const std::filesystem::path userDataDir =
      !userData.empty() ? Path(userData) : (!downloaded.empty() ? Path(downloaded).parent_path() : std::filesystem::path());
  if (env.settings &&
      env.settings->get(Setting::kSelectionModel) == static_cast<int>(ThirdPartyModels::SelectionModel::kShanjie) &&
      !userDataDir.empty()) {
    try {
      const std::filesystem::path shanjieDir = ThirdPartyModels::FindInstalledShanjie(userDataDir);
      if (!shanjieDir.empty()) {
        std::error_code sjEc;
        const bool hasBigram = std::filesystem::is_regular_file(shanjieDir / "bigram.sjlm", sjEc);
        const bool hasTiny = std::filesystem::is_regular_file(shanjieDir / "tinylm.sjtl", sjEc);
        std::shared_ptr<ShanjieLm> sjLm;
        if (hasBigram) {
          auto candidate = std::make_shared<ShanjieLm>();
          if (candidate->loadDirectory(Utf8(shanjieDir))) sjLm = std::move(candidate);
        }
        // If bigram.sjlm is present and failed to load (e.g. corrupt/truncated companion), do NOT pair
        // an unmatched tinylm.sjtl with Project Key's built-in n-grams: fall back cleanly to built-in models.
        if (hasBigram && sjLm) {
          std::shared_ptr<SentenceModel> sjTiny;
          if (hasTiny) {
            auto candidate = std::make_shared<SentenceModel>();
            if (candidate->load(Utf8(shanjieDir / "tinylm.sjtl")) && candidate->isShanjie() &&
                candidate->matchesShanjieLm(sjLm->modelSha(), sjLm->knSha())) {
              sjTiny = std::move(candidate);
            }
          }
          env.shanjieLm = std::move(sjLm);
          env.bigram = nullptr;
          env.chars = nullptr;
          env.sentences = std::move(sjTiny);
          env.bidirectional = nullptr;
          env.reward = nullptr;
          env.pkbpe = nullptr;
          loadedThirdParty = true;
        } else if (!hasBigram && hasTiny) {
          auto candidate = std::make_shared<SentenceModel>();
          if (candidate->load(Utf8(shanjieDir / "tinylm.sjtl")) && candidate->isShanjie()) {
            // Standalone tinylm.sjtl imported without bigram.sjlm: keep Project Key's n-gram models and swap the sentence model.
            auto bigram = std::make_shared<Bigram>();
            auto chars = std::make_shared<CharModel>();
            env.bigram = bigram->load(Utf8(dir / "bigram.bin")) ? bigram : nullptr;
            env.chars = chars->load(Utf8(dir / "chars.bin")) ? chars : nullptr;
            env.sentences = std::move(candidate);
            env.bidirectional = nullptr;
            env.reward = nullptr;
            env.pkbpe = nullptr;
            loadedThirdParty = true;
          }
        }
      }
    } catch (...) {
      env.shanjieLm = nullptr;
      loadedThirdParty = false;
    }
  }

  if (!loadedThirdParty) {
    auto bigram = std::make_shared<Bigram>();
    auto chars = std::make_shared<CharModel>();
    env.bigram = bigram->load(Utf8(dir / "bigram.bin")) ? bigram : nullptr;
    env.chars = chars->load(Utf8(dir / "chars.bin")) ? chars : nullptr;
    // Optional: the bundled one serves when the newest release lacks it, or has one of the other direction.
    // Keep reward.bin and pkbpe.bin paired with the same release directory as sentence.bin so a downloaded release
    // never mixes with bundled weights from a different training run.
    std::filesystem::path sentenceDir = dir;
    auto loadSentences = [&](const char* file, bool bidirectional) -> std::shared_ptr<SentenceModel> {
      for (const std::filesystem::path& from : {dir, Path(bundled)}) {
        auto model = std::make_shared<SentenceModel>();
        if (model->load(Utf8(from / file)) && (bidirectional ? model->isBidirectional() : model->isCausal())) {
          if (!bidirectional) sentenceDir = from;
          return model;
        }
      }
      return nullptr;
    };
    env.sentences = loadSentences("sentence.bin", false);
    env.bidirectional = loadSentences("bidir.bin", true);
    env.reward = nullptr;
    {
      auto model = std::make_shared<SentenceModel>();
      if (model->load(Utf8(sentenceDir / "reward.bin")) && model->isRewardReranker()) {
        env.reward = std::move(model);
      }
    }
    env.pkbpe = nullptr;
    {
      auto model = std::make_shared<PKBPEModel>();
      if (model->load(Utf8(sentenceDir / "pkbpe.bin"))) {
        env.pkbpe = std::move(model);
      }
    }
  }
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
  if (env.shanjieLm) env.shanjieLm->releasePages();
  if (env.chars) env.chars->releasePages();
  if (env.sentences) env.sentences->releasePages();
  if (env.bidirectional) env.bidirectional->releasePages();
  if (env.reward) env.reward->releasePages();
  if (env.japanese) env.japanese->releasePages();
  if (env.japaneseBigram) env.japaneseBigram->releasePages();
  if (env.japaneseSentences) env.japaneseSentences->releasePages();
}

std::string ExcludedPhrasesPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "exclude-phrases.txt");
}

std::string EnglishPhrasesPath(const Environment& env) {
  return Utf8(Path(env.userPhrasesPath).parent_path() / "english-phrases.txt");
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
  if (!env.mixedWords) return;
  const std::string english = EnglishPhrasesPath(env);
  Stamp stamp = stampOf(english);
  if (stamp == env.englishPhrasesStamp) return;
  std::string text;
  do {
    stamp = stampOf(english);
    // Unreadable for now: the words stay as they are, and the next composition tries again.
    if (!LearningFile::Read(english, text, true, LearningFile::Format::Phrases)) return;
  } while (stampOf(english) != stamp);  // a plain file this reading encrypted, or one saved meanwhile
  env.englishPhrasesStamp = stamp;
  env.refines->cancelAndWait();
  env.mixedWords->setUserWords(text);
  env.userPhrasesVersion++;
}

std::string SymbolTablePath(const Environment& env) {
  if (!env.symbolTablePath.empty()) return env.symbolTablePath;
  if (env.userPhrasesPath.empty()) return {};
  return Utf8(Path(env.userPhrasesPath).parent_path() / kSymbolKeyboardFile);
}

void ReloadSymbolTable(Environment& env) {
  const std::string path = SymbolTablePath(env);
  if (path.empty()) {
    if (!env.symbolTable) env.symbolTable = std::make_shared<SymbolTable>(DefaultSymbolTable());
    return;
  }
  const auto stamp = FileStamp(path);
  if (env.symbolTableLoaded && env.symbolTable && stamp == env.symbolTableStamp) {
    if (stamp) return;
    std::error_code ec;
    const auto sym = std::filesystem::symlink_status(Path(path), ec);
    if (!ec && !std::filesystem::exists(sym)) return;
  }
  std::string text;
  bool existed = false;
  const SymbolFileStatus status = ReadSymbolKeyboardFile(path, text, existed);
  if (status != SymbolFileStatus::kOk) {
    // Never mark loaded on read failure: if permissions are later restored without changing
    // mtime/size/inode, or if a directory/broken symlink/unreadable file is fixed or removed,
    // the next open must retry immediately.
    auto fallback = std::make_shared<SymbolTable>(DefaultSymbolTable());
    fallback->problem = status == SymbolFileStatus::kTooLarge
                            ? "鍵盤符號表檔案過大，暫時使用預設符號表"
                            : status == SymbolFileStatus::kInvalidUtf8
                                  ? "鍵盤符號表編碼無效，暫時使用預設符號表"
                                  : "無法讀取鍵盤符號表，暫時使用預設符號表";
    const bool sameFailure = env.symbolTableFailedStamp == stamp && env.symbolTable &&
                             env.symbolTable->problem == fallback->problem;
    env.symbolTableLoaded = false;
    env.symbolTableStamp.reset();
    env.symbolTableFailedStamp = stamp;
    env.symbolTable = std::move(fallback);
    if (!sameFailure) env.symbolTableVersion++;
    return;
  }
  env.symbolTableLoaded = true;
  env.symbolTableStamp = existed ? stamp : std::nullopt;
  env.symbolTableFailedStamp.reset();
  env.symbolTableVersion++;
  env.symbolTable = std::make_shared<SymbolTable>(existed ? ParseSymbolTable(text) : DefaultSymbolTable());
}

std::string TextSnippetsPath(const Environment& env) {
  if (!env.textSnippetsPath.empty()) return env.textSnippetsPath;
  if (env.userPhrasesPath.empty()) return {};
  return Utf8(Path(env.userPhrasesPath).parent_path() / kTextSnippetsFile);
}

void ReloadTextSnippets(Environment& env) {
  const std::string path = TextSnippetsPath(env);
  if (path.empty()) {
    if (!env.textSnippets) env.textSnippets = std::make_shared<TextSnippetIndex>();
    return;
  }
  const auto stamp = FileStamp(path);
  if (env.textSnippetsLoaded && env.textSnippets && stamp == env.textSnippetsStamp) {
    if (stamp) return;
    std::error_code ec;
    const auto sym = std::filesystem::symlink_status(Path(path), ec);
    if (!ec && !std::filesystem::exists(sym)) return;
  }
  if (!env.textSnippetsLoaded && stamp && stamp == env.textSnippetsFailedStamp) {
    if (!env.textSnippets) env.textSnippets = std::make_shared<TextSnippetIndex>();
    return;
  }
  std::vector<TextSnippet> snippets;
  std::string raw;
  if (!ReadSnippetsFile(path, snippets, raw)) {
    // Keep the previous valid index (or an empty one on first load) and never overwrite the file.
    // Cache only definite invalid-format errors by stamp so transient I/O, lock, or Keychain errors
    // recover on the next reload without the file's metadata changing.
    env.textSnippetsLoaded = false;
    env.textSnippetsStamp.reset();
    if (LearningFile::lastFailure == LearningFile::kInvalidError) env.textSnippetsFailedStamp = stamp;
    else env.textSnippetsFailedStamp.reset();
    if (!env.textSnippets) env.textSnippets = std::make_shared<TextSnippetIndex>();
    return;
  }
  env.textSnippetsLoaded = true;
  env.textSnippetsStamp = stamp;
  env.textSnippetsFailedStamp.reset();
  env.textSnippetsVersion++;
  env.textSnippets = std::make_shared<TextSnippetIndex>(BuildTextSnippetIndex(snippets));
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
    // In turns with the English ones: the speech models take only the first few dozen.
    std::vector<std::string> english = EnglishPhrases(ReadWholeFile(EnglishPhrasesPath(env)));
    std::vector<std::string> phrases = std::exchange(words, {});
    for (size_t i = 0; i < std::max(phrases.size(), english.size()); i++) {
      if (i < phrases.size()) words.push_back(phrases[i]);
      if (i >= english.size()) continue;
      const std::string& word = english[english.size() - 1 - i];
      if (!blocked.contains(word) && seen.insert(word).second) words.push_back(word);
    }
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
  converted.replacedText = convert(content.replacedText);
  return converted;
}

}  // namespace ProjectKey
