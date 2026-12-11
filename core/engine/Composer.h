// Composition state for one input session: a Daqian reading buffer feeding a
// McBopomofo reading grid. Platform independent so it can be tested without
// InputMethodKit.
#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Bigram.h"
#include "CharModel.h"
#include "SentenceModel.h"
#include "UserChoices.h"
#include "Mandarin/Mandarin.h"
#include "Reading.h"
#include "McBopomofoLM.h"
#include "MemoryMappedFile.h"
#include "ParselessPhraseDB.h"
#include "PersonalModel.h"
#include "UserOverrideModel.h"
#include "gramambular2/reading_grid.h"

namespace ProjectKey {

struct Segment {
  std::string text;
  std::string reading;  // joined with the grid's separator; a syllable typed without a tone ends in kAnyTone
  size_t start = 0;     // in readings
  size_t length = 0;  // in readings
  bool doubtful = false;
  bool chosen = false;  // picked from the candidates
};

// McBopomofo's language model, which also finds data.txt's rows by the start of a reading.
class Lexicon : public McBopomofo::McBopomofoLM {
 public:
  // With McBopomofo's input macros (InputMacro.h) as the local date and time they stand for.
  Lexicon();
  // Hides McBopomofoLM's own, which loads only the exact lookups.
  void loadLanguageModel(const char* path);
  // The user's own words, one "word reading" line each (小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ), '#' starting a
  // comment; they win over the dictionary's words of the same reading. The words of the excluded
  // file, in the same form, are never offered. A missing file has none. With a romanization, a reading
  // may be spelled in it instead (xiao3-jian4), a syllable without a tone digit standing for any tone.
  void loadUserPhrases(const std::string& path, const std::string& excludedPath, Romanization romanization = Romanization::kNone);
  // What is wrong with the first line of those files that has no effect, for the user; empty for none.
  const std::string& userPhrasesProblem() const { return userPhrasesProblem_; }
  // The emoji (core/data/emoji.txt; a missing file has none): each word's reading offers its emoji
  // after the dictionary's words, and the table's groups stand for the readings _emoji_groups (what
  // ~ types, ～, then the groups' names) and _emoji_list_<n> (the n-th group's emoji), which ~ opens.
  void loadEmoji(const std::string& path);
  std::string emojiGroupName(size_t group) const { return group < emojiGroups_.size() ? emojiGroups_[group].first : ""; }
  size_t emojiGroupCount() const { return emojiGroups_.size(); }
  std::vector<Formosa::Gramambular2::LanguageModel::Unigram> getUnigrams(const std::string& key) override;
  bool hasUnigrams(const std::string& key) override;
  // The "reading word score" rows whose reading starts with `prefix`, then the user's
  // readings that do, each a row of the reading alone.
  std::vector<std::string_view> rowsStartingWith(const std::string& prefix) const;
  // Whether `value` is one of the user's own words (loadUserPhrases) for the exact `reading`.
  bool isUserPhrase(const std::string& reading, const std::string& value);
  // Log10 reading-prior penalty (<= 0) for a single-character polyphone secondary reading,
  // normalized per syllable with multi-char reading-mass estimation and sandhi exemptions.
  double readingPenalty(const std::string& reading, const std::string& value) const;
  // The lexicon is 日's, its readings kana: each word's reading is offered after its words as hiragana and as
  // katakana, and the reading penalties are not Mandarin's but the file's (japanese.py), "reading TAB word TAB
  // log10 P(reading | word)" a line: the word pairs do not know 今日 read こんにち from 今日 read きょう.
  void setJapanese(const std::string& penaltiesPath = "");
  bool isJapanese() const { return japanese_; }
  // Unmaps the pages lookups have read, as Bigram::releasePages; a composer does when a composition ends,
  // so the lexicon (10 MB, read whole for the reading penalties) and 日's add little to what the models hold.
  void releasePages() const;

 private:
  void ensureReadingPriors() const;
  McBopomofo::MemoryMappedFile file_;
  FileReads pages_;  // only to give file_'s pages back (FileReads::release)
  std::unique_ptr<McBopomofo::ParselessPhraseDB> rows_;
  std::string userPhrasesText_;            // the user phrases file, which McBopomofo's points into
  std::string excludedPhrasesText_;        // the excluded phrases file, likewise
  std::vector<std::string> userReadings_;  // sorted, unique
  std::string userPhrasesProblem_;
  std::vector<std::pair<std::string, std::vector<std::string>>> emojiGroups_;  // name, emoji
  std::unordered_map<std::string, std::vector<std::string>> emojiByReading_;
  bool japanese_ = false;
  mutable bool readingPriorsBuilt_ = false;
  mutable std::unordered_map<std::string, double> readingPenalties_;
};

class Composer {
 public:
  // With a context model, each word is scored in the context of the two words
  // before it: log10(weight * context + (1 - weight) * 10^unigram score), where
  // context is P(word | previous), mixed with P(word | two previous) by
  // trigramWeight when the model has that triple.
  // With a user model, choices are remembered by the word before them and the
  // reading, and a remembered word wins the walk the next time.
  // Without abbreviated, a lone symbol is no syllable of its own and a Zhuyin key edits the open
  // syllable (ㄅ then ㄆ is ㄆ) until it is a whole one; then a key before the symbol it ends in
  // starts the next (ㄖㄣㄨㄟ for 認為), one in that symbol's place replaces it (ㄋㄧ then ㄨ is
  // ㄋㄨ) or, with omitTones, starts the next too (ㄕㄉㄜ for 是的), and the open syllable shows
  // as its symbols until it ends.
  explicit Composer(std::shared_ptr<Lexicon> lm, std::shared_ptr<const Bigram> bigram = nullptr,
                    std::shared_ptr<McBopomofo::UserOverrideModel> userModel = nullptr,
                    double contextWeight = kContextWeight, double trigramWeight = kTrigramWeight,
                    std::shared_ptr<const CharModel> chars = nullptr,
                    double charWeight = kCharWeight,
                    std::shared_ptr<const PersonalModel> personal = nullptr, bool abbreviated = true, bool omitTones = false,
                    bool fuzzy = false,
                    const Formosa::Mandarin::BopomofoKeyboardLayout* layout =
                        Formosa::Mandarin::BopomofoKeyboardLayout::StandardLayout(),
                    Romanization romanization = Romanization::kNone);

  static constexpr double kContextWeight = 0.3, kTrigramWeight = 0.5;
  // How much the character model's log10 probability adds to a word's score (it only works with a Bigram).
  static constexpr double kCharWeight = 0.2;
  // Ends a grid reading's syllable that was typed without a tone; it reads as any of its tones,
  // and, when abbreviated, a lone symbol as any syllable it begins (ㄋ for 你 or 那).
  static constexpr char kAnyTone = '*';

  enum class KeyResult { kHandled, kInvalid };

  bool isEmpty() const { return grid_.length() == 0 && reading_.isEmpty(); }
  // A syllable is open: a tone key or Space completes it.
  bool hasPendingReading() const { return !reading_.isEmpty(); }
  bool isReadingKey(char key) const { return reading_.isValidKey(key); }
  // Whether `key` types a tone and nothing else (大千's 3, 4, 6, 7). 許氏's and 倚天 26 鍵's tone keys
  // are consonants too, so they have none.
  bool isToneKey(char key) const;
  // Whether `keys` type exactly one dictionary syllable: each key sets its own
  // component (none replaces another, as in English words), ending with a tone
  // key, a space for the first tone, or neither for any tone.
  bool isSyllableKeys(const std::string& keys) const;

  // Adds a key of the layout; a tone key completes the syllable. Without a tone, a whole
  // syllable, or a lone symbol, is in the text as its word right away, and it ends
  // where a key starts the next one.
  KeyResult typeReadingKey(char key);
  // Completes the pending syllable with tone 1 (the space bar).
  KeyResult completeWithFirstTone();
  // Inserts a punctuation reading such as "<" for "，". False if unknown.
  bool insertPunctuation(char key);
  // Inserts a reading of symbols, such as "_punctuation_list" for the list ` opens. False if unknown.
  bool insertSymbols(const std::string& reading);
  // Inserts text no reading spells, such as German's ü, as its own word. False for none.
  bool insertLiteral(const std::string& text);
  // Removes the last reading key, or the syllable before the cursor.
  bool backspace();
  // Removes the syllable after the cursor.
  bool deleteForward();

  // Position between syllables, 0...readingCount(). New syllables go here.
  size_t cursor() const { return grid_.cursor(); }
  size_t readingCount() const { return grid_.length(); }
  void setCursor(size_t cursor);
  void clearPendingReading();
  // Shows the open syllable as its symbols rather than as a word, as Enter sends it.
  void showSymbols();
  // Puts a whole syllable still open without a tone, and shown as its symbols, in as its word,
  // as a key starting the next syllable would.
  void endOpenSyllable();
  // The app's text before the caret where the composition starts. When it ends in a Han
  // character the first word follows the word there instead of starting a phrase.
  void setTextBefore(const std::string& text);
  void clear();
  // Reranks the best whole paths by the sentence model (SentenceModel.h); null turns it off.
  void setSentenceModel(std::shared_ptr<const SentenceModel> sentences);
  // Deferred reranking, for a front end that can update the composition after a key: the key
  // walks without the sentence model, so it costs what the word models cost, and refinePending()
  // says the sentence model has paths to read. The front end shows the key's result, then calls
  // refine(), which reranks and returns whether the text changed. Call refine() before committing.
  void setDeferredRerank(bool deferred) { deferRerank_ = deferred; }
  // The open syllable goes in the grid while it is typed, its word shown, as abbreviated has it.
  void setOpenWord(bool openWord) { openWord_ = openWord; }
  bool refinePending() const { return refinePending_; }
  bool refine();
  // Persistent user correction memory (UserChoices.h); null turns it off.
  void setUserChoices(std::shared_ptr<UserChoices> userChoices);
  // Removes all persistent learned records for (reading, value) and re-walks.
  bool forgetLearnedWord(const Segment& segment, const std::string& value, bool fromEnd = false);
  // App-aware decoding profile (chat apps vs formal writing).
  enum class Profile { kDefault, kChat, kFormal };
  void setProfile(Profile profile) { profile_ = profile; }
  // How much the sentence model's log10 P(sentence) adds to a path's score, and how many paths
  // it reranks: 0.5 and 10 put 229 of the 240 corpus sentences right instead of 224, and 1448 of
  // 2000 held-out Wikipedia sentences instead of 1353 (20 paths do no better, 5 slightly worse).
  // With the 29M-parameter model of 2026-12-07 the weight is 3: 684 of the 798 benchmark sentences
  // right, where 2 gives 686 but fewer of the short everyday ones, and 0.8 far fewer of both.
  static constexpr double kSentenceWeight = 3.0;
  static constexpr double kChatSentenceWeight = 3.0;
  static constexpr size_t kSentencePaths = 10;
  // How many times the best path takes on what another path changed elsewhere (see walk()).
  static constexpr int kSentenceJoins = 3;
  // The model's own proposals (Composer.cpp): how many are read each round, how much likelier (log10) than
  // the best sentence's character one must be there, how far the sentence must then beat it, and the rounds.
  static constexpr size_t kSentenceProposals = 12;
  static constexpr double kSentenceProposalGain = -1.5;
  static constexpr double kSentenceFunctionWorse = 2.0;  // what the walk holds against 得 for 的 and the like
  static constexpr double kSentenceProposalMargin = 0.2;  // 0.5 kept 開得 and 這支程式 out (benchmark 736 for 738); the unseen sets are the same
  static constexpr int kSentenceProposalRounds = 2;
  // How far (fused score) behind the walk's own a change may be and still be tried together with another:
  // 5 to 12 give the same sentences on every set (dev302 291 for 290), 3 does nothing.
  static constexpr double kSentencePairGap = 5.0;
  // Confidence gate (tau) and swap margin (delta) for SentenceModel reranking.
  static constexpr double kSentenceSkipGap = 3.0;
  static constexpr double kSentenceSwapMargin = 0.05;
  // Reading-prior weight/cap (applied additively outside Bigram's reading-blind mixture),
  // 64-char left-context recurrence bonus, and sentence-level doubtful gap.
  static constexpr double kReadingWeight = 0.7;
  static constexpr double kReadingCap = 3.5;
  // A pair of characters the text before has is worth this much: at 3.5 to 8 a name written just before is
  // written the same way again (加曼清真寺; benchmark 685 for 683, talk150 136 for 135), at 2 and under it is not.
  static constexpr double kRecurBonus = 3.5;
  static constexpr double kSentenceDoubtfulGap = 1.8;
  static constexpr double kSentencePathPruneGap = 3.5;
  // What a word read through tone sandhi (a second tone typed for a third) is held back by. At 1.1 the sentence
  // model took such words for the ones typed (騎起來 as 起起來; benchmark 736 for 738); 3.5 and 20 give the same.
  static constexpr double kSandhiPenalty = 3.5;
  // How far (log10) behind the best path ending at the same place a path is still walked on.
  static constexpr double kWalkBeam = 8.0;

  const std::vector<Segment>& segments() const { return segments_; }
  // The open syllable's symbols while they are not in the text as a word.
  std::string pendingReading() const { return readingShown_ ? "" : reading_.composedString(); }
  // The open syllable's symbols while its word is in the text, just before the cursor.
  std::string shownReading() const { return readingShown_ ? reading_.composedString() : ""; }
  std::string text() const;
  // The letters a romanization's syllable at `index` was typed as: r for the ㄖ it went in as, tia for
  // the syllables it begins. Empty for one typed otherwise (雙拼 shows 漢語拼音), picked or punctuation.
  std::string typedLetters(size_t index) const { return index < typed_.size() ? typed_[index] : ""; }

  // The word the syllables from..to hold and their reading ("小鍵", "ㄒㄧㄠˇ-ㄐㄧㄢˋ"), to add to the user's
  // words, a syllable typed without a tone read as its word has it (ownReading); none when a word has no
  // such reading, or the characters do not stand one to a syllable.
  std::optional<std::pair<std::string, std::string>> wordIn(size_t from, size_t to) const;
  // The whole reading of `word` that `reading` stands for when typed without a tone or as a spelling of
  // several syllables, the likeliest of them, as the user's word files need; empty for none. Any other
  // reading is already whole.
  std::string ownReading(const std::string& reading, const std::string& word) const;

  // The segment starting at `start`, or, inside a segment, its part from
  // `start` on (with empty text), so a later syllable of a phrase can be chosen.
  std::optional<Segment> segmentFrom(size_t start) const;

  // Candidates for the segment: same-length phrases first, then the shorter
  // phrases that start where the segment starts, or, fromEnd, the engine's chosen
  // word first (unless overridden), then the longer phrases that end where it ends,
  // then its remaining words and the shorter ones (for the word before the cursor:
  // 打字, then 字 and the like for its ㄗˋ). Each reading's words come first, then
  // those of the same syllables in other tones (偽造 for ㄨㄟˇ-ㄗㄠˋ).
  std::vector<std::string> candidates(const Segment& segment, bool fromEnd = false);
  // The reading `value`, one of candidates(segment, fromEnd), has; empty for none.
  std::string readingOf(const Segment& segment, const std::string& value, bool fromEnd = false);
  // Looks the words of the composition up again, after the lexicon changed (words excluded).
  // The words chosen for it are not kept.
  void reloadWords();
  // Puts `value`, one of candidates(segment, fromEnd), in the grid where it stands.
  bool choose(const Segment& segment, const std::string& value, bool fromEnd = false);

 private:
  KeyResult insertPendingSyllable(const Reading& untoned);
  bool startsSyllable(char key) const;
  bool moveInitialForward(char key);
  bool joinPrevious(const Formosa::Mandarin::BopomofoSyllable& toned);
  void showReading(bool ending = false);
  void hideReading();
  void endReading();
  void replaceReadings(size_t start, size_t length, const std::string& reading);
  // The grid's own, keeping typed_ in step with its readings: every change to them goes through these.
  bool insertReading(const std::string& reading, const std::string& letters = "");
  void deleteReadingBeforeCursor();
  bool deleteReadingAfterCursor();
  // A romanization's letters as typedLetters() keeps them.
  std::string lettersOf(const Reading& reading) const;
  // The two-syllable readings a toneless romanized grid reading also splits into ("ㄩ*-ㄜ*" for yue).
  std::vector<std::string> splitsOf(const std::string& reading) const;
  // candidates() with where each one starts, in its order.
  std::vector<std::pair<size_t, Formosa::Gramambular2::ReadingGrid::Candidate>> choices(const Segment& segment, bool fromEnd);
  void walk();
  double wordScore(uint32_t first, uint32_t second, uint32_t word, double unigramScore) const;

  std::shared_ptr<McBopomofo::McBopomofoLM> lm_;
  // lm_, reading syllables that end in kAnyTone as described there.
  std::shared_ptr<Formosa::Gramambular2::LanguageModel> dictionary_;
  std::shared_ptr<const Bigram> bigram_;
  double contextWeight_;
  double trigramWeight_;
  std::shared_ptr<const CharModel> chars_;
  double charWeight_;
  // What the user typed; it scores characters even without chars_.
  std::shared_ptr<const PersonalModel> personal_;
  uint64_t personalVersion_ = 0;  // personal_'s version when charCache_ was filled
  bool scoresChars() const { return chars_ || personal_; }
  static constexpr size_t kCharCacheSlots = 1 << 16;
  struct CharCacheEntry {
    uint64_t key = UINT64_MAX;
    double value = 0.0;
  };
  mutable std::vector<CharCacheEntry> charCache_;
  mutable size_t charCacheCount_ = 0;
  std::shared_ptr<McBopomofo::UserOverrideModel> userModel_;
  std::shared_ptr<UserChoices> userChoices_;
  std::shared_ptr<const SentenceModel> sentences_;
  bool deferRerank_ = false, refinePending_ = false, refining_ = false;
  bool openWord_ = false;
  SentenceModel::Cache sentenceCache_;  // states for the sentences of the keys before
  bool abbreviated_;
  bool omitTones_;
  bool fuzzy_;
  Formosa::Gramambular2::ReadingGrid grid_;
  std::vector<std::string> typed_;  // typedLetters() of each of grid_'s readings
  Reading reading_;
  bool afterApostrophe_ = false;  // the open syllable began after ' ended the one before
  bool readingShown_ = false;  // the open syllable is in the grid, toneless, right before the cursor
  std::string hanBefore_;      // the Han characters right before the composition, at most kSentenceBeforeLength
  std::vector<uint32_t> sentenceBefore_;  // the text before as the sentence model was trained on it; 0 ends a sentence
  std::unordered_set<uint64_t> recurBigrams_;  // adjacent Han pairs in the last 64 Han chars before caret
  Profile profile_ = Profile::kDefault;
  // Consecutive single-character user picks within this composition, for auto new-word learning.
  struct SinglePick {
    size_t pos = 0;
    std::string reading;
    std::string word;
  };
  std::vector<SinglePick> recentSinglePicks_;
  std::vector<Segment> segments_;
  // Each segment's word, then its node's other top words, best in context first (walk()).
  std::vector<std::vector<std::string>> segmentWords_;
  // Runner-up path alternatives at differing spans when sentence-level posterior is close.
  struct SentenceAlternative {
    size_t start = 0;
    size_t length = 0;
    std::string text;
    std::string reading;
  };
  std::vector<SentenceAlternative> sentenceAlternatives_;
  // walk()'s choices and the states it gave them, for the next typing key's walk to take.
  struct WalkState {
    int previous;  // choice before this one, -1 at the start
    double best;
    int back;  // index into the previous choice's states
  };
  struct WalkMemo {
    size_t start, length;
    std::string value;
    uint32_t id;
    double unigramScore, readingBonus;
    std::vector<WalkState> states;
  };
  std::vector<WalkMemo> memo_;
  std::vector<std::string> memoReadings_;
  Profile memoProfile_ = Profile::kDefault;
  bool keepMemo_ = false;  // a typing key is walking
};

}  // namespace ProjectKey
