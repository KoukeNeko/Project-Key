#include "controller/Controller.h"

#include <algorithm>
#include <cctype>
#include <string_view>

#include "common/TypingStats.h"
#include "common/PhraseFile.h"
#include "controller/PhraseIndex.h"
#include "controller/LearningStore.h"
#include "controller/Typing.h"
#include "engines/japanese/JapaneseComposer.h"
#include "engines/pinyin/PinyinComposer.h"
#include "engines/zhuyin/ZhuyinComposer.h"

namespace ProjectKey {

namespace {

// Require a full first syllable followed by one initial (she + d). Short English
// words such as "the" and "not" collide too often with looser abbreviations.
bool MatchesAbbreviatedWord(const IComposer& composer, const std::string& keys) {
  const auto& segments = composer.segments();
  if (keys.size() < 4 || segments.size() != 1 || segments.front().length != 2) return false;
  const auto first = composer.typedLetters(0);
  const auto last = composer.typedLetters(1);
  return last.size() == 1 && first + last == keys &&
         !Reading::WholeSyllables(Romanization::kHanyu, first).empty() &&
         !Reading::InitialsFor(Romanization::kHanyu, last).empty();
}

// How long a key that sends the composition waits for its background rerank, past which it sends the text as shown.
constexpr std::chrono::milliseconds kRefineJoinLimit{30};
// Hard ceiling for requireSettledRefine_ past kRefineJoinLimit, staying well below a front end's IPC timeout (2000 ms on Windows).
constexpr std::chrono::milliseconds kSettledRefineLimit{500};

// Keys that delete, cancel or move the cursor, sending nothing: they act on the composition as shown, and drop
// its background rerank rather than wait for it.
bool LeavesCompositionUnsent(const KeyEvent& event) {
  if (event.control || event.alt || event.win) return false;
  switch (event.key) {
    case Key::kBackspace:
    case Key::kForwardDelete:
    case Key::kEscape:
    case Key::kLeft:
    case Key::kRight:
    case Key::kHome:
    case Key::kEnd:
      return true;
    default:
      return false;
  }
}

// Keys that open the candidate list or move in it: startChoosingAt settles the rerank only if they open it.
bool MovesInCandidates(const KeyEvent& event) {
  if (event.control || event.alt || event.win) return false;
  return event.key == Key::kUp || event.key == Key::kDown || event.key == Key::kPageUp || event.key == Key::kPageDown;
}

// Whether text outside ASCII is a character, unlike a function key's, which macOS names in Unicode's private use area.
bool IsTypedCharacter(const std::string& text) {
  size_t i = 0;
  char32_t cp = text.empty() ? 0 : NextCodePoint(text, i);
  return cp >= 0xa0 && (cp < 0xe000 || cp > 0xf8ff);
}

// The layout Setting::kKeyboardLayout names; 大千 for a value it does not know.
const Formosa::Mandarin::BopomofoKeyboardLayout* KeyboardLayout(int value) {
  using Formosa::Mandarin::BopomofoKeyboardLayout;
  switch (value) {
    case 1: return BopomofoKeyboardLayout::ETenLayout();
    case 2: return BopomofoKeyboardLayout::HsuLayout();
    case 3: return BopomofoKeyboardLayout::ETen26Layout();
    case 4: return BopomofoKeyboardLayout::IBMLayout();
    default: return BopomofoKeyboardLayout::StandardLayout();
  }
}

std::string KeysAfter(const std::string& keys, const std::vector<std::string>& sent, bool paired) {
  size_t at = 0;
  for (const std::string& letters : sent) {
    size_t length = paired ? 2 : letters.size();
    if (length == 0 || at + length > keys.size() || (!paired && keys.compare(at, length, letters) != 0)) return {};
    at += length;
    while (at < keys.size() && (std::isdigit(static_cast<unsigned char>(keys[at])) || keys[at] == '\'')) at++;
  }
  return keys.substr(at);
}

}  // namespace

Controller::Controller(Environment& environment, Client& client, bool personal)
    : env_(environment),
      personal_(personal),
      output_(environment, client),
      client_(output_),
      dictation_(environment.dictation, client_) {
  makeComposer();
}

Controller::~Controller() { env_.refines->drop(refineGeneration_); }

bool Controller::privateJapanese() const {
  return JapaneseModeActive(env_) && env_.settings->flag(Setting::kJapanesePrivate);
}

void Controller::setPersonalEnabled(bool enabled) {
  if (personal_ == enabled) return;
  env_.refines->drop(refineGeneration_);
  if (!enabled) endLookup();
  personal_ = enabled;
  if (!enabled) finishReview(false);
  lastJapaneseText_.clear();
  lastJapaneseKana_.clear();
  // Rebuild composer immediately on next empty state or pause persistent choices right away.
  if (composer_) {
    bool active = personal_ && !privateJapanese() && env_.settings->flag(Setting::kRememberChoices);
    auto choices = romanized() ? env_.pinyinUserChoices : env_.userChoices;
    composer_->setUserChoices(active ? choices : nullptr);
    if (auto* kana = japaneseComposer()) kana->setLearning(active);
    if (composer_->isEmpty()) {
      composer_.reset();
      makeComposer();
    }
  }
}

void Controller::setProfile(Composer::Profile profile) {
  profile_ = profile;
  if (composer_) composer_->setProfile(profile_);
}

void Controller::makeComposer() {
  if (!composer_) replacing_ = 0;
  int keyboardLayout = KeyboardLayoutInUse(env_);
  bool single = RomanizationOf(keyboardLayout) == Romanization::kNone && env_.settings->flag(Setting::kBoBan);
  bool abbreviated = !single && env_.settings->flag(Setting::kAbbreviated);
  bool omitTones = !single && !abbreviated && RomanizationOf(keyboardLayout) == Romanization::kNone && env_.settings->flag(Setting::kOmitTones);
  bool fuzzy = env_.settings->flag(Setting::kFuzzySounds);
  bool rememberChoices = !privateJapanese() && env_.settings->flag(Setting::kRememberChoices);
  bool openWord = !single && env_.settings->get(Setting::kReturnAction) == 1;
  bool mixedInput = !single && env_.settings->flag(Setting::kMixedInput);
  bool zhuyinToEnglish = !single && (mixedInput || env_.settings->flag(Setting::kZhuyinToEnglish));
  bool englishPhraseFirst = zhuyinToEnglish && env_.settings->flag(Setting::kEnglishPhraseFirst);
  if (!ChineseOn(*env_.settings)) loadJapanese(/*pairs=*/true);  // 日 alone: what is typed from the start
  int japanese = JapaneseModeActive(env_) ? env_.settings->get(Setting::kJapanese) : 0;
  if (!env_.settings->flag(Setting::kFullWidthToggle)) env_.fullWidth = false;  // turned off while it was on
  ReloadUserPhrases(env_);
  ReloadLearning(env_);
  if (env_.lm) env_.lm->setJuche(env_.settings->flag(Setting::kJuche));  // a new composition looks dates up again
  // The composer keeps the words it looked up, so new user phrases need a new one.
  ComposerSpec next{personal_, abbreviated, omitTones, fuzzy, rememberChoices, openWord,
                    zhuyinToEnglish, englishPhraseFirst, mixedInput, single, keyboardLayout, japanese,
                    japanese && env_.settings->flag(Setting::kJapaneseTraditional),
                    env_.models, env_.userPhrasesVersion};
  if (composer_ && next == spec_) return;
  env_.refines->drop(refineGeneration_);  // a rerank shows its result in the composer it was made from
  spec_ = next;
  japanese_ = japanese;
  dropMandarin();
  if (japanese_) {  // its lexicon's words by themselves: the other models are Mandarin's, but for the user
    // model, whose kana readings never meet Zhuyin's.
    // On the layout's keys, which trackZhuyin keeps for Tab to make 中 of.
    composer_ = std::make_unique<JapaneseComposer>(env_.japanese, env_.lm, env_.japaneseBigram,
                                                   spec_.rememberChoices && personal_ ? env_.userModel : nullptr,
                                                   japanese_, KeyboardLayout(spec_.keyboardLayout));
    japaneseComposer()->setTraditional(spec_.japaneseTraditional);
    if (env_.japaneseSentences) composer_->setSentenceModel(env_.japaneseSentences);
    return;
  }
  composer_ = makeMandarin();
  composer_->setOpenWord(spec_.openWord);
}

ZhuyinComposer* Controller::zhuyinComposer() const { return dynamic_cast<ZhuyinComposer*>(composer_.get()); }

PinyinComposer* Controller::pinyinComposer() const { return dynamic_cast<PinyinComposer*>(composer_.get()); }

JapaneseComposer* Controller::japaneseComposer() const { return dynamic_cast<JapaneseComposer*>(composer_.get()); }

void Controller::flushKana() {
  if (JapaneseComposer* kana = japaneseComposer()) kana->flushPendingInput();
}

std::unique_ptr<IComposer> Controller::makeMandarin() const {
  // An app that is not trusted with what was typed elsewhere neither reads nor teaches the choices either.
  bool learns = spec_.rememberChoices && personal_;
  Romanization rom = RomanizationOf(spec_.keyboardLayout);
  if (learns || rom != Romanization::kNone) EnsurePinyinLearning(env_);
  auto userModel = rom != Romanization::kNone ? env_.pinyinUserModel : env_.userModel;
  auto userChoices = rom != Romanization::kNone ? env_.pinyinUserChoices : env_.userChoices;
  std::unique_ptr<IComposer> composer;
  if (rom != Romanization::kNone) {
    composer = std::make_unique<PinyinComposer>(env_.lm, env_.bigram, learns ? userModel : nullptr,
                                                LatticeDecoder::kContextWeight, LatticeDecoder::kTrigramWeight,
                                                env_.chars, LatticeDecoder::kCharWeight,
                                                learns ? env_.personal : nullptr, spec_.abbreviated, spec_.fuzzy, rom);
  } else {
    auto zhuyin = std::make_unique<ZhuyinComposer>(env_.lm, env_.bigram, learns ? userModel : nullptr,
                                                   LatticeDecoder::kContextWeight, LatticeDecoder::kTrigramWeight,
                                                   env_.chars, LatticeDecoder::kCharWeight,
                                                   learns ? env_.personal : nullptr, spec_.abbreviated,
                                                   spec_.omitTones, spec_.fuzzy, KeyboardLayout(spec_.keyboardLayout));
    if (!spec_.boBan && spec_.mixedInput) {
      zhuyin->setMixedConfig(ZhuyinMixedConfig{env_.mixedWords, env_.isEnglish,
                                               spec_.zhuyinToEnglish, spec_.englishPhraseFirst});
    }
    composer = std::move(zhuyin);
  }
  composer->setProfile(profile_);
  composer->setDeferredRerank(deferRerank_);
  if (learns && userChoices) composer->setUserChoices(userChoices);
  if (env_.sentences) composer->setSentenceModel(env_.sentences);
  return composer;
}

void Controller::learn(const std::string& committed) {
  if (!spec_.rememberChoices || !personal_ || !env_.personal || japanese_) return;  // the personal model is Mandarin's
  env_.refines->cancel();
  env_.personal->learn(committed);
  env_.personalDirty = true;
  SavePersonal(env_, /*force=*/false);
}

bool Controller::canReviewCommit() const {
  return personal_ && !japanese_ && !romanized() && !boBan() && !WritesSimplified(env_) && !lookup_ &&
      !composer_->isEmpty() && CurrentMode(env_) == InputMode::kChinese;
}

bool Controller::handleReviewableCommit(const KeyEvent& event) {
  captureReview_ = (event.key == Key::kReturn || event.key == Key::kTab) && !choosing_ && !event.control &&
      !event.alt && !event.win && canReviewCommit();
  bool handled = handleKey(event);
  captureReview_ = false;
  return handled;
}

void Controller::chooseReviewableCommit(int index) {
  captureReview_ = canReviewCommit();
  chooseAndCommit(index);
  captureReview_ = false;
}

std::string Controller::reviewText() const {
  return review_ ? review_->sent() : std::string{};
}

void Controller::finishReview(bool applied) {
  if (!review_) return;
  auto review = std::move(*review_);
  review_.reset();
  if (review.showing()) client_.hidePanel();
  auto result = std::move(review).finish(applied);
  if (result.corrected) {
    recentText_ = std::move(result.previous);
    rememberCommitted(*result.corrected);
  }
  learn(result.learningText);
}

bool Controller::reviewKey(const KeyEvent& event, std::string& replacement) {
  replacement.clear();
  if (!review_ || japanese_ || romanized() || boBan() || !personal_ || isComposing() || choosing_ ||
      CurrentMode(env_) != InputMode::kChinese || WritesSimplified(env_) ||
      (event.control && !review_->showing()) || event.alt || event.win ||
      (!review_->showing() && review_->expired(CommitReview::Clock::now())))
    return false;
  shiftAlone_ = false;
  auto lookup = [this](const std::string& reading) { return env_.lm->getUnigrams(reading); };
  switch (review_->handle(event, lookup)) {
    case CommitReview::Action::Cancel:
      finishReview(false);
      return true;
    case CommitReview::Action::Confirm:
      replacement = review_->replacement();
      return true;
    case CommitReview::Action::Ignore: return true;
    case CommitReview::Action::PassThrough: return false;
    case CommitReview::Action::Update:
      client_.showPanel(review_->panel());
      return true;
  }
  return false;
}

bool Controller::trySendReviewable(const std::string& text, const std::vector<Segment>& segments) {
  if (!captureReview_ || segments.empty() || segments.size() > 64 || composer_->readingCount() > 64 ||
      !pendingLearn_.empty() || text.size() > 1024 || composer_->hasPendingReading() || text != composer_->text())
    return false;

  const auto captured = CommitReview::Clock::now();
  size_t bytes = 0;
  for (const auto& segment : segments) bytes += segment.reading.size() + segment.text.size();
  if (bytes > 4096) return false;

  // The host can reset or deactivate synchronously in insertText. Transfer learning
  // to the review and retire the composition first. Keep the outgoing text alive
  // independently of both objects, since the callback can clear them.
  const auto sent = composedText(text);
  // A key kept only as the spacing boundary is no context for the corrected text either (rememberCommitted).
  review_.emplace(text, sent, boundaryOnly_ ? std::string{} : recentText_, segments, captured);
  composer_->clear();
  rememberCommitted(sent);  // A reset during insertion must leave the history empty.
  insertText(sent);
  return true;
}

std::string Controller::composedText(const std::string& text) const {
  return !japanese_ && env_.settings->flag(Setting::kCjkSpacing) ? CjkSpaced(text, recentText_) : text;
}

void Controller::sendComposed(const std::string& text) {
  const auto sent = composedText(text);
  insertText(sent);
  rememberCommitted(sent);
}

void Controller::rememberCommitted(const std::string& text) {
  lastJapaneseText_.clear();
  lastJapaneseKana_.clear();
  if (auto* kana = japaneseComposer(); kana && personal_ && !privateJapanese() && !kana->isEmpty() && text == kana->text() &&
      kana->readingCount() <= 64 && std::none_of(kana->segments().begin(), kana->segments().end(),
          [](const Segment& s) { return s.reading.starts_with('_'); })) {
    // Surrounding text APIs differ on UTF-16 units versus code points.
    auto count = CharModel::CodePoints(text).size();
    if (count == Utf16Length(text)) {
      lastJapaneseText_ = text;
      lastJapaneseKana_ = kana->convertKanaForm(Key::kF6);
    }
  }
  constexpr size_t kMaxRecentBytes = 96;
  // A key kept only as the spacing boundary has done its part once text follows: left before the text, it
  // would be context to the sentence model and change what is converted next.
  if (!text.empty() && std::exchange(boundaryOnly_, false) && recentText_.size() == 1) recentText_.clear();
  recentText_ += text;
  if (recentText_.size() <= kMaxRecentBytes) return;
  size_t cut = recentText_.size() - kMaxRecentBytes;
  while (cut < recentText_.size() && (static_cast<unsigned char>(recentText_[cut]) & 0xC0) == 0x80) cut++;
  recentText_.erase(0, cut);
}

// Without surrounding text, keep just the last printable ASCII key that typed itself as the spacing
// boundary. The callers clear recentText_ first, so navigation and editing keys invalidate it.
void Controller::rememberTypedKey(const KeyEvent& event) {
  if (event.key != Key::kCharacter || event.control || client_.knowsTextBeforeCaret() ||
      !env_.settings->flag(Setting::kCjkSpacing)) {
    return;
  }
  char c = SingleCharacter(event);
  if (c < '!' || c > '~') return;
  recentText_.assign(1, c);
  boundaryOnly_ = !env_.englishMode;
}

void Controller::clearTransientState() {
  closeCorrection();
  endLookup();
  lastJapaneseText_.clear();
  lastJapaneseKana_.clear();
  shiftAlone_ = false;
  roman_ = {};
  zhuyinKeys_.clear();
  zhuyinEdited_ = false;
  backToEnglish_ = false;
  capital_ = 0;
  replacing_ = 0;
  selectAnchor_.reset();
  kanaForm_.clear();
  symbolReading_.clear();
  excludeConfirm_ = false;
  notice_.clear();
  toast_.clear();
  toastHintShown_ = false;
  undoLine_.clear();
  undoPath_.clear();
  pendingLearn_.clear();
}

void Controller::deactivate() {
  finishReview(false);
  forgetEnglishRun();
  dictation_.interrupt();
  commit();  // learns the text, so it is saved after
  clearTransientState();
  recentText_.clear();
  if (env_.typingStats) env_.typingStats->flush(true);
  SavePersonal(env_, /*force=*/true);
  SaveUserChoices(env_, /*force=*/true);
}

void Controller::reset() {
  finishReview(false);
  if (env_.typingStats) env_.typingStats->flush(true);
  forgetEnglishRun();
  dictation_.interrupt();
  dropRefine();
  composer_->clear();
  choosing_ = false;
  clearTransientState();
  recentText_.clear();
  hidePanel();
  flushDictation();
}

// MARK: Proof preview setting

// While choosing, the candidate window's own setting applies; otherwise the bubble's.

void Controller::dictationKey(bool down, std::chrono::steady_clock::time_point now) {
  shiftAlone_ = false;
  dictation_.key(down, now);
}

void Controller::dictationUnavailable(bool loading) {
  shiftAlone_ = false;
  dictation_.unavailable(loading);
}

void Controller::dictationTick(float level, std::chrono::steady_clock::time_point now) { dictation_.tick(level, now); }

void Controller::insertDictation(const std::string& text) {
  std::string said = dictation_.finish(text);
  if (said.empty()) return;
  dictated_ += said;
  flushDictation();
}

void Controller::dictationFailed() { dictation_.failed(); }

void Controller::flushDictation() {
  if (dictated_.empty() || !composer_->isEmpty() || choosing_) return;
  std::string text = std::exchange(dictated_, {});
  client_.insertText(text);
  rememberCommitted(text);
  learn(text);
}

TypingStats* Controller::stats() {
  if (!personal_ || privateJapanese() || env_.userPhrasesPath.empty() || !env_.settings->flag(Setting::kTypingStats)) return nullptr;
  if (!env_.typingStats) {
    auto folder = Path(env_.userPhrasesPath).parent_path();
    if (folder.empty()) return nullptr;
    env_.typingStats = std::make_shared<TypingStats>(Utf8(folder / TypingStats::kFile));
  }
  return env_.typingStats.get();
}

void Controller::insertText(const std::string& text) {
  client_.insertText(text);
  if (auto* counts = stats()) {
    size_t count = std::count_if(text.begin(), text.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; });
    counts->commit(count, TypingStats::localDay());
  }
}

bool Controller::resumeZhuyin(const std::string& initial, char next, bool replaceInitial) {
  if (isComposing() || choosing_ || englishMode() || !zhuyinComposer() || !composer_->isReadingKey(next)) return false;
  const auto* layout = KeyboardLayout(spec_.keyboardLayout);
  auto first = layout->keySequenceFromSyllable(Formosa::Mandarin::BopomofoSyllable::FromComposedString(initial));
  if (first.size() != 1 || layout->syllableFromKeySequence(first).composedString() != initial) return false;
  auto joined = layout->syllableFromKeySequence(first + next);
  if (layout->keySequenceFromSyllable(joined) != first + next ||
      !joined.composedString().starts_with(initial)) return false;
  if (composer_->typeReadingKey(first.front(), boBan()) != Composer::KeyResult::kHandled) return false;
  replacing_ = replaceInitial ? 1 : 0;
  return true;
}

bool Controller::handleKey(const KeyEvent& event) {
  if (review_) finishReview(false);
  if (event.physicalKey) {
    if (auto* counts = stats()) {
      counts->resume();
      int limit = env_.settings->get(Setting::kSwitchLife);
      auto reminder = counts->press(event.physicalKey, std::max(0, limit), TypingStats::localDay(),
                                    env_.settings->get(Setting::kStatsShape), env_.settings->get(Setting::kStatsLegends));
      if (!reminder.empty()) client_.showIndicator(reminder);
      counts->flush(!reminder.empty());
    }
  }
  // A key ends a run of Shift taps, and the mode it is typed in is the one the next tap leaves.
  env_.shiftWalk.reset();
  if (InputMode now = CurrentMode(env_); now != env_.typedIn) env_.typedBefore = std::exchange(env_.typedIn, now);
  // Escape takes back a composition or a row first, then dictation.
  if (event.key == Key::kEscape && !event.control && !event.alt && !event.win && composer_->isEmpty() &&
      dictation_.escape(std::chrono::steady_clock::now())) {
    return true;
  }
  keyDeadline_ = std::chrono::steady_clock::now() + kRefineJoinLimit;
  bool handled = handleKeyEvent(event);
  keyDeadline_.reset();
  // Sent or dropped, the composition Tab made of English gives way to 英 (Setting::kTabSwitchesMode).
  if (backToEnglish_ && composer_->isEmpty()) setMode(InputMode::kEnglish);
  flushDictation();
  return handled;
}

void Controller::setDeferredRerank(bool deferred) {
  deferRerank_ = deferred;
  composer_->setDeferredRerank(deferred);
}

// Pinyin reranks synchronously, even with a background coordinator. A new word
// boundary can change the Space/Tab decision without changing the sentence text.
bool Controller::refineComposer() {
  const bool checkWord = composer_->refinePending() && roman_.known && !roman_.literal &&
                         spec_.abbreviated && RomanizationOf(spec_.keyboardLayout) == Romanization::kHanyu;
  const bool wasWord = checkWord && MatchesAbbreviatedWord(*composer_, roman_.keys);
  const bool changed = composer_->refine();
  if (checkWord && wasWord != MatchesAbbreviatedWord(*composer_, roman_.keys)) {
    updateRomanOffers();
    return true;
  }
  return changed;
}

void Controller::refine(bool synchronous) {
  // Not under an open candidate list, whose words are those of the text as it stands.
  if (choosing_) return;
  if (!synchronous && env_.refines->background() && (refining() || submitRefine())) return;
  if (synchronous && env_.refines->background()) {
    dropRefine();  // A legacy client must not cancel another connection.
    env_.refines->waitOwner(this);  // Only wait if this controller's own refiner is still running on the worker.
  }
  const bool pending = composer_->refinePending();
  const std::vector<Segment> shown = composer_->segments();
  if (refineComposer() || pending) showRefined(shown);
}

// Drawn again only where the rerank changes it: with the segments as they were, at most the row of guesses,
// which is ranked anew.
void Controller::showRefined(const std::vector<Segment>& shown) {
  sameComposition_ = composer_->segments() == shown;
  if (!sameComposition_ || rowSegment_) refresh();
  sameComposition_ = false;
}

bool Controller::submitRefine() {
  IComposer::RefineJob job = composer_->refineJob();
  if (!job) return false;
  refineGeneration_ = env_.refines->submit(
      std::move(job), [this](RefineCoordinator::Apply apply) { onRefineReady(std::move(apply)); }, incrementalRefine_, this);
  return true;
}

void Controller::onRefineReady(RefineCoordinator::Apply apply) {
  refineGeneration_ = 0;
  // As in refine(), and not once the composition is gone. The composer shows nothing if it changed meanwhile.
  if (choosing_ || composer_->isEmpty()) return;
  const std::vector<Segment> shown = composer_->segments();
  apply();
  showRefined(shown);
}

// In the background, the rerank waits kRefineJoinLimit at most, and the text goes as shown if it is not done;
// either way no result of it shows after. A key's waits share that limit: Enter settles as it arrives and again
// as it commits.
bool Controller::settleRefine() {
  if (!env_.refines->background()) return refineComposer();
  if (env_.refines->current(refineGeneration_) || submitRefine()) {
    const uint64_t generation = std::exchange(refineGeneration_, 0);
    const auto now = std::chrono::steady_clock::now();
    const auto limit = keyDeadline_ ? std::max(*keyDeadline_, now) - now : std::chrono::steady_clock::duration(kRefineJoinLimit);
    if (RefineCoordinator::Apply apply = env_.refines->join(generation, limit)) return apply();
    if (requireSettledRefine_) {
      // Keep the valid result past kRefineJoinLimit instead of decoding the same sentence twice,
      // while staying well within a front end's IPC reply deadline.
      if (auto apply = env_.refines->join(generation, kSettledRefineLimit)) return apply();
      if (!env_.refines->current(generation)) {
        env_.refines->waitOwner(this);
        return refineComposer();
      }
    }
    env_.refines->drop(generation);
    return false;
  }
  env_.refines->waitOwner(this);
  return refineComposer();  // nothing to rerank, or a composer that reranks only in refine()
}

void Controller::endLookup() {
  if (!lookup_) return;
  lookup_.reset();
  client_.setComposition(Composition{});
}

bool Controller::lookupKey(const KeyEvent& event) {
  if (!lookup_) {
    auto text = ReadWholeFile(env_.userPhrasesPath);
    auto index = BuildPhraseIndex(text);
    if (index.empty()) return false;
    lookup_.emplace(std::move(index));
    hidePanel();
  } else {
    switch (lookup_->handle(event)) {
      case PhraseLookup::Action::Cancel:
        endLookup();
        return true;
      case PhraseLookup::Action::PassThrough:
        endLookup();
        return false;
      case PhraseLookup::Action::Commit: {
        auto word = lookup_->selected();
        endLookup();
        insertText(word);
        rememberCommitted(word);
        return true;
      }
      case PhraseLookup::Action::NoMatch:
        client_.beep();
        break;
      case PhraseLookup::Action::Update:
        break;
    }
  }
  auto marked = lookup_->markedText();
  Composition shown;
  shown.text = marked;
  shown.caret = Utf16Length(marked);
  client_.setComposition(shown);
  return true;
}

bool Controller::handleKeyEvent(const KeyEvent& original) {
  if (!env_.lm) return false;  // no dictionary loaded, even the bundled one: the keys go to the app
  if (lookup_ || (original.control && original.shift && !original.alt && !original.win &&
                  (original.characters == ";" || original.characters == ":") && personal_ &&
                  CurrentMode(env_) == InputMode::kChinese && composer_->isEmpty() &&
                  !choosing_ && !env_.userPhrasesPath.empty())) {
    shiftAlone_ = false;
    dictation_.interrupt();
    return lookupKey(original);
  }
  // Let ordinary Zhuyin reading keys and non-ASCII literals keep typing without stalling on a deferred sentence rerank.
  auto defersRefine = [&]() {
    if (choosing_ || env_.englishMode || japanese_ || romanized() || composer_->isEmpty() ||
        !corrections_.empty() || original.control || original.alt || original.win || original.numpad || original.dead) {
      return false;
    }
    if (original.key == Key::kSpace) return !original.shift && composer_->hasPendingReading();
    if (original.key != Key::kCharacter) return false;
    char c = SingleCharacter(original);
    if (c < 0x20 || c > 0x7e) return !original.emojiList;  // Non-ASCII characters (e.g. ü) insert into the composition without committing.
    return !original.shift && !digitsPick() && composer_->isReadingKey(c);
  };
  const bool commitsDirectly = !choosing_ && !selectAnchor_ && corrections_.empty() &&
                               !original.control && !original.alt && !original.win &&
                               (original.key == Key::kReturn || (original.key == Key::kTab && !original.shift));
  if (!env_.refines->background()) {
    if (!defersRefine()) {
      if (commitsDirectly) refineComposer();
      else refine();  // what the front end has not asked for yet: the key acts on the text as the sentence model has it
    }
  } else if (defersRefine() || LeavesCompositionUnsent(original)) {
    env_.refines->drop(refineGeneration_);  // its rerank is of the text before the key
  } else if (choosing_) {
    env_.refines->drop(refineGeneration_);
  } else if (!MovesInCandidates(original)) {
    if (settleRefine() && !commitsDirectly) refresh();
  }
  KeyEvent event = original;
  shiftAlone_ = false;
  dictation_.interrupt();
  typed_ = false;
  if (!choosing_) {
    notice_.clear();
    toast_.clear();
    toastHintShown_ = false;
  }
  if ((!corrections_.empty() || (choosing_ && event.shift && event.key == Key::kReturn)) &&
      handleCorrection(event)) return true;
  if (composer_->isEmpty()) {
    roman_ = {};
    // Before the composer is made, which is 中's again if 日 is left here.
    syncEnglishMode();
    // With both switches turned off, there is no way back to 中, but from 英 with the system's.
    InputMode now = CurrentMode(env_);
    if (now != InputMode::kChinese && !(now == InputMode::kEnglish && env_.systemSwitch) &&
        !SwitchesMode(*env_.settings, Setting::kShiftToggle) && !SwitchesMode(*env_.settings, Setting::kCapsLockToggle)) {
      env_.englishMode = env_.japaneseMode = false;
    }
    uint64_t loaded = env_.userPhrasesVersion;
    makeComposer();
    // The files were just edited: a line they hold to no effect is said once, in the proof row.
    if (env_.userPhrasesVersion != loaded) notice_ = env_.lm->userPhrasesProblem();
  }
  // A dead key types nothing itself; only the system's layout can join it to the next key, in the app.
  if (event.key == Key::kBackspace && event.shift && !event.control && !event.alt && !event.win &&
      composer_->isEmpty() && reconvertJapanese()) return true;
  lastJapaneseText_.clear();
  lastJapaneseKana_.clear();
  if (event.dead) {
    forgetEnglishRun();
    commit();
    recentText_.clear();
    return false;
  }
  // 全拼 types ü as v, which a keyboard with an ü key types with it too, within a syllable (lü: 綠).
  if (romanized() && RomanizationOf(spec_.keyboardLayout) < Romanization::kMicrosoft && event.characters == "ü" &&
      composer_->hasPendingReading() && composer_->isReadingKey('v')) {
    event.characters = "v";
  }
  // With Caps Lock the switch, the lock it leaves on does not capitalize; and in 中 a lock left on
  // never does, so Caps Lock alone never turns 中 into English. The key acts as its lowercase
  // letter (Shift still capitalizes).
  env_.capsLock = event.capsLock;
  std::string lowered = Lowercase(event.characters);
  bool capsLetter = event.capsLock && !event.shift && lowered != event.characters &&
                    (!env_.englishMode || SwitchesMode(*env_.settings, Setting::kCapsLockToggle));
  if (capsLetter) {
    event.capsLock = false;
    event.characters = lowered;
  }
  // The Shift a layout takes for a digit or a mark, as AZERTY's tones and German's ', is part of the character.
  if (char c = SingleCharacter(event); event.key == Key::kCharacter && c >= 0x20 && !std::isalpha(c) && !event.control &&
                                       !event.alt && !event.win) {
    event.shift = false;
  }

  if (event.emojiList && !env_.englishMode && !choosing_ && !composer_->hasPendingReading() && openSymbolList("_emoji_groups_alone")) {
    return true;
  }
  // Ctrl 輸入標點: it goes on as Shift's punctuation does, the Ctrl in the event keeping the key from typing Zhuyin.
  bool controlPunctuation = event.control && !event.alt && !event.win && CurrentMode(env_) == InputMode::kChinese &&
                            env_.settings->flag(Setting::kControlPunctuation) &&
                            composer_->hasPunctuation(SingleCharacter(event), /*control=*/true);
  bool choosingAltForget = choosing_ && event.alt && !event.control && !event.win && event.key == Key::kBackspace;
  if ((event.control || event.alt || event.win) && !controlPunctuation && !choosingAltForget) {
    forgetEnglishRun();
    bool proofToggle = event.control && event.shift && event.isP;
    if (proofToggle && !composer_->isEmpty()) {
      if (!romanized()) toggleProof();
      refresh();
      return true;
    }
    commit();  // let the shortcut act on committed text
    recentText_.clear();
    return false;
  }
  if (event.key == Key::kSpace && event.shift && !(japanese_ && choosing_) && env_.settings->flag(Setting::kFullWidthToggle)) {
    toggleFullWidth();
    return true;
  }
  bool plainTab = event.key == Key::kTab && !event.shift;
  if (env_.englishMode) {
    // Only the first key after switching can still follow our own commit.
    if (!env_.fullWidth && !recentText_.empty() && event.key == Key::kCharacter &&
        SingleCharacter(event) && composedText(event.characters) != event.characters) {
      insertText(" ");
      if (client_.knowsTextBeforeCaret()) spacedPrefix_ = event.characters;
    } else if (!spacedPrefix_.empty()) {
      // The first letter cannot distinguish a word from a URL or email.
      // Only undo our own space if the app still reports the exact prefix.
      char c = SingleCharacter(event);
      if (event.key != Key::kCharacter || env_.fullWidth || spacedPrefix_.size() >= 96 ||
          !env_.settings->flag(Setting::kCjkSpacing)) {
        spacedPrefix_.clear();
      } else if (c == '@' || (c == '/' && spacedPrefix_.ends_with(":/"))) {
        auto prefix = std::exchange(spacedPrefix_, "");
        auto before = client_.textBeforeCaret();
        if (before.ends_with(" " + prefix) &&
            CjkSpaced(prefix, before.substr(0, before.size() - prefix.size() - 1)).starts_with(' ')) {
          Composition replacement;
          replacement.text = prefix + c;
          replacement.caret = static_cast<uint32_t>(replacement.text.size());
          replacement.replaceBefore = replacement.caret;
          client_.setComposition(replacement);
          client_.insertText(replacement.text);
          forgetEnglishRun();
          recentText_.clear();
          return true;
        }
      } else if ((c > 0 && std::isalnum(static_cast<unsigned char>(c))) ||
                 (c && std::string_view("._+-:").find(c) != std::string_view::npos) ||
                 (c == '/' && spacedPrefix_.ends_with(':'))) {
        spacedPrefix_ += c;
      } else {
        spacedPrefix_.clear();
      }
    }
    recentText_.clear();
    if (typeFullWidth(SingleCharacter(event))) return true;
    if (plainTab && convertEnglishRun()) return true;
    rememberTypedKey(event);
    trackEnglish(event);
    // Passed through, the app would capitalize it; insert the lowercase letter instead.
    if (capsLetter) insertText(event.characters);
    showEnglishHint();
    return capsLetter;
  }
  if (plainTab && convertComposition()) return true;
  // Accept the highlighted word before tracking the next Zhuyin syllable. Numbered
  // choices take priority over the same keys on the phonetic layout.
  if (choosing_ && boBan() && symbolReading_.empty() && event.key == Key::kCharacter && !event.shift && !event.control &&
      !event.numpad) {
    char c = SingleCharacter(event);
    if (c && selectionKey(event) < 0 && composer_->isReadingKey(c) && !composer_->isToneKey(c)) {
      pick(selection_);
    }
  }
  if (!romanized()) trackZhuyin(event);
  if (handleKanaForm(event)) return true;
  bool handled = choosing_ ? handleChoosing(event) : handleComposing(event);
  if (!handled) {
    recentText_.clear();
    rememberTypedKey(event);
  }
  return handled;
}

// MARK: English typed as Zhuyin

bool Controller::romanCandidate(int index) const {
  if (!symbolReading_.empty() || roman_.offers.empty()) return false;
  std::optional<Segment> segment = activeSegment();
  return segment && offersAt(*segment) &&
         std::find(roman_.offers.begin(), roman_.offers.end(), candidates_[index]) != roman_.offers.end();
}

bool Controller::offersAt(const Segment& segment) const {
  return romanized() && !roman_.offers.empty() && segment.start == 0;
}

void Controller::updateRomanOffers() {
  roman_.offers.clear();
  roman_.preferred = roman_.known = roman_.tabOnly = false;
  const auto& keys = roman_.keys;
  std::string lower = Lowercase(keys);
  if (keys.empty()) return;
  if (lower.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos) {
    if (roman_.literal) {
      roman_.offers.push_back(keys);
      roman_.preferred = true;
    }
    return;
  }
  if (keys.size() == 1 && !roman_.literal) return;
  if (!spec_.mixedInput && !roman_.literal) return;
  static const MixedWords defaults;
  const MixedWords& words = env_.mixedWords ? *env_.mixedWords : defaults;
  bool mixed = false;
  bool whole = false;
  if (keys.size() <= 64) {
    whole = !roman_.literal && composer_->isSyllableKeys(lower);
    roman_.offers = words.pinyinMatches(RomanizationOf(spec_.keyboardLayout), lower);
    mixed = !roman_.offers.empty();
    if (auto name = words.officialCase(lower)) roman_.offers.push_back(*name);
    // Keep common words available on systems without a spelling service.
    static constexpr std::string_view common[] = {
        "hello", "world", "test", "can", "english", "thanks", "good", "morning", "please", "sorry", "yes", "no",
        "computer", "email", "project", "key", "code", "open", "file", "input", "method", "keyboard", "git"};
    // Only split at real segment boundaries. Never ask the system spell checker about every suffix.
    if (roman_.offers.empty() && !roman_.literal && !whole) {
      std::string prefix, typed;
      for (const auto& segment : composer_->segments()) {
        prefix += segment.text;
        for (size_t i = segment.start; i < segment.start + segment.length; ++i) typed += composer_->typedLetters(i);
        if (typed.empty() || !lower.starts_with(typed) || typed.size() + 4 > lower.size()) break;
        std::string tail = lower.substr(typed.size());
        auto brand = words.officialCase(tail);
        if (brand || std::find(std::begin(common), std::end(common), tail) != std::end(common)) {
          roman_.offers.push_back(prefix + brand.value_or(tail));
          mixed = true;
          break;
        }
      }
    }
    bool builtIn = !roman_.offers.empty() || std::find(std::begin(common), std::end(common), lower) != std::end(common);
    roman_.known = builtIn || (env_.isEnglish && env_.isEnglish(lower));
    roman_.tabOnly = !builtIn && roman_.known && !whole && !roman_.literal && keys == lower &&
                     spec_.abbreviated && RomanizationOf(spec_.keyboardLayout) == Romanization::kHanyu &&
                     MatchesAbbreviatedWord(*composer_, lower);
  }
  bool explicitCase = keys != lower;
  std::erase(roman_.offers, keys);
  if (explicitCase) roman_.offers.insert(roman_.offers.begin(), keys);
  else roman_.offers.push_back(keys);
  roman_.preferred = roman_.literal || explicitCase || mixed || (roman_.known && !whole && !roman_.tabOnly);
  if (!explicitCase && roman_.known && personal_ && spec_.rememberChoices && env_.userChoices) {
    double best = 0;
    for (auto it = roman_.offers.begin(); it != roman_.offers.end(); ++it) {
      double score = env_.userChoices->boost("", "", "latin:" + lower, *it);
      if (score > best) {
        best = score;
        std::rotate(roman_.offers.begin(), it, it + 1);
        roman_.preferred = true;
        roman_.tabOnly = false;
      }
    }
  }
}

void Controller::sendRoman(std::string word, bool learn) {
  if (learn && roman_.known && personal_ && spec_.rememberChoices && env_.userChoices) {
    env_.refines->cancelAndWait();
    env_.userChoices->observe("", "", "latin:" + Lowercase(roman_.keys), word, roman_.offers.front());
    env_.userChoicesDirty = true;
    SaveUserChoices(env_, false);
  }
  sendComposed(word);
  composer_->clear();
  roman_ = {};
  choosing_ = false;
  hidePanel();
}

bool Controller::handleComposing(const KeyEvent& event) {
  bool empty = composer_->isEmpty();
  // Space stays in Chinese. Only an explicit Tab may switch languages.
  const bool plainTab = event.key == Key::kTab && !event.shift;
  const bool acceptPreferred = roman_.preferred &&
      (event.key == Key::kSpace || plainTab || (event.key == Key::kTab && roman_.literal) ||
       (event.key == Key::kReturn && env_.settings->get(Setting::kReturnAction) == 1));
  if (!selectAnchor_ && (acceptPreferred || (roman_.tabOnly && plainTab))) {
    bool english = plainTab && roman_.known &&
                   (spec_.mixedInput || env_.settings->flag(Setting::kZhuyinToEnglish)) && env_.settings->flag(Setting::kEnglishMode) &&
                   env_.settings->flag(Setting::kTabSwitchesMode) &&
                   roman_.offers.front().find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-") == std::string::npos;
    sendRoman(roman_.offers.front());
    if (english) setMode(InputMode::kEnglish);
    return true;
  }
  bool extending = event.shift && (event.key == Key::kLeft || event.key == Key::kRight);
  if (!extending && event.key != Key::kReturn) selectAnchor_.reset();
  // Any key that is not typing ends the open romaji first, so it acts on kana.
  if (event.key != Key::kCharacter && event.key != Key::kBackspace && event.key != Key::kEscape) {
    flushKana();
  }
  switch (event.key) {
    case Key::kSpace:
      // Space accepts the sentence. The first tone is 1, and Down opens the candidates. With numbered
      // words, it first goes through them one at a time.
      if (romanized() && !empty) {
        if (!pickHighlighted()) commitSentence();
        return true;
      }
      if (composer_->hasPendingReading()) {
        typed_ = true;
        if (composer_->completeWithFirstTone() == Composer::KeyResult::kInvalid) client_.beep();
        else if (boBan()) startChoosingAt(0, /*render=*/false);
        refresh();
        return true;
      }
      // Symbols an English word took, which the first tone makes a syllable of out of order.
      if (zhuyinComposer() && zhuyinComposer()->completeWithFirstTone() == Composer::KeyResult::kHandled) {
        typed_ = true;
        refresh();
        return true;
      }
      if (!japanese_ && !romanized() && !boBan() && env_.settings->get(Setting::kSpaceAction) == 0 &&
          zhuyinComposer() && zhuyinComposer()->trailingPureEnglish() && zhuyinComposer()->insertEnglishSpace()) {
        typed_ = true;
        refresh();
        return true;
      }
      if (!composer_->hasPendingReading()) {
        composer_->clearPendingReading();
        if (composer_->isEmpty()) {
          if (!empty) refresh();
          return typeFullWidth(' ');
        }
      }
      if (empty) return typeFullWidth(' ');
      if (auto* kana = japaneseComposer()) {
        kana->beginConversion();
        if (!cursorMoved_ && kana->cursor() == kana->readingCount()) {
          auto initial = kana->initialConversion();
          openListAt(initial.start, true, "", initial.start + initial.length);
        } else {
          startChoosingAt(defaultSegment());
        }
        return true;
      }
      switch (env_.settings->get(Setting::kSpaceAction)) {
        case 1:  // 輸入空白
          commit();
          if (!typeFullWidth(' ')) insertText(" ");
          break;
        case 2:  // 送出整句
          commitText(composer_->text());
          break;
        case 3:  // 無動作
          break;
        default:
          startChoosingAt(defaultSegment());
      }
      return true;
    case Key::kDown:
      if (empty) return false;
      if (auto* zhuyin = zhuyinComposer()) {
        size_t start = segmentBeforeCursor().value_or(0);
        auto domain = zhuyin->domainOffer(start);
        bool numberedColumn = digitsPick() && rowSegment_ && env_.settings->flag(Setting::kVertical);
        if (!domain.empty() && !(numberedColumn && composer_->pendingReading().empty())) {
          // Preserve the highlighted word and its digit when the grid can
          // expand. A vertical list can only show the selected row.
          startChoosingAt(start, false);
          if (choosing_) {
            auto it = std::find(candidates_.begin(), candidates_.end(), domain);
            if (it != candidates_.end()) {
              int index = static_cast<int>(it - candidates_.begin());
              if (rowOf(index) != rowOf(selection_)) {
                if (!env_.settings->flag(Setting::kVertical) && rowOf(index) < kExpandedRows) expanded_ = true;
                else selection_ = index;
              }
              refresh();
              return true;
            }
            choosing_ = false;
          }
        }
      }
      if (!composer_->pendingReading().empty() || composer_->readingCount() == 0) return true;
      if (!composer_->hasPendingReading()) composer_->clearPendingReading();
      // A numbered column highlights its first word already, so Down moves on from it.
      if (digitsPick() && rowSegment_ && env_.settings->flag(Setting::kVertical)) startChoosingAtNext();
      else startChoosingAt(openSegment().value_or(defaultSegment()));
      return true;
    case Key::kTab: {
      // The sentence as the proof row has it: guesses for syllables still shown as Zhuyin. Shift+Tab
      // when Tab offers English instead.
      if (empty) return false;
      commitSentence();
      return true;
    }
    case Key::kReturn:
      if (empty) return false;
      if (selectAnchor_) return addSelectedWord();
      if (!boBan() && env_.settings->get(Setting::kReturnAction) == 1) {
        commitSentence();
        return true;
      }
      // A romanization's Return sends the letters as they were typed, as English; once a candidate was
      // picked or the composition edited otherwise, it sends what the composition shows.
      if (!roman_.keys.empty()) {
        sendRoman(roman_.keys);
        return true;
      }
      if (romanized()) {  // as shown: the words picked, the other syllables' letters, run together
        Composition shown;
        spell(shown);
        std::string text;
        std::copy_if(shown.text.begin(), shown.text.end(), std::back_inserter(text), [](char c) { return c != ' '; });
        commitText(text);
        return true;
      }
      // The text as shown, except that a syllable still open without a tone goes as its
      // Zhuyin, which is a candidate of its own; Zhuyin that is no word yet goes as it is.
      composer_->showSymbols();
      settleRefine();  // hideReading()'s walk dropped the deferred reranking the text was shown with
      commitText(shownText());
      return true;
    case Key::kBackspace:
      if (empty) return false;
      if (undoChoice()) return true;
      if (!roman_.keys.empty()) {
        roman_.keys.pop_back();
        if (roman_.literal) {
          composer_->clear();
          roman_.literal = false;
          for (char c : roman_.keys) {
            if (composer_->typeReadingKey(c) == Composer::KeyResult::kInvalid) {
              composer_->clear();
              composer_->insertLiteral(roman_.keys);
              roman_.literal = true;
              break;
            }
          }
        } else composer_->backspace();
        updateRomanOffers();
      } else {
        composer_->backspace();
      }
      typed_ = !cursorMoved_;
      refresh();
      return true;
    case Key::kEscape:
      if (empty) return false;
      if (!romanized() && composer_->hasPendingReading()) composer_->clearPendingReading();
      else composer_->clear();
      refresh();
      return true;
    case Key::kRight:
      // At the end, where the cursor has nowhere to go, Right opens the candidates and moves on to the
      // next one, as the highlighted guess in the row shown while typing is the one it moves on from.
      if (!empty && !extending && composer_->pendingReading().empty() && composer_->cursor() == composer_->readingCount()) {
        startChoosingAtNext();
        return true;
      }
      [[fallthrough]];
    case Key::kLeft:
    case Key::kHome:
    case Key::kEnd:
      if (empty) return false;
      // The cursor moves between whole syllables, so finish typing one first.
      if (composer_->pendingReading().empty()) {
        size_t cursor = composer_->cursor();
        if (extending && !selectAnchor_) selectAnchor_ = cursor;
        switch (event.key) {
          case Key::kLeft: cursor = cursor > 0 ? cursor - 1 : 0; break;
          case Key::kRight: cursor++; break;
          case Key::kHome: cursor = 0; break;
          default: cursor = composer_->readingCount(); break;
        }
        roman_ = {};
        composer_->setCursor(cursor);
        cursorMoved_ = true;
        refresh();
      }
      return true;
    case Key::kForwardDelete:
      if (empty) return false;
      if (composer_->pendingReading().empty() && composer_->deleteForward()) refresh();
      return true;
    case Key::kUp:
    case Key::kPageUp:
    case Key::kPageDown:
      return !empty;  // keep the app's caret still while composing
    default:
      break;
  }

  char key = SingleCharacter(event);
  if (key < 0x20 || key > 0x7e) {
    if (empty || !IsTypedCharacter(event.characters)) return !empty;
    // A character outside ASCII, as German's ü, goes into the composition as itself, for Backspace to take back.
    cursorMoved_ = false;
    typed_ = true;
    roman_ = {};
    composer_->insertLiteral(event.characters);
    refresh();
    return true;
  }
  cursorMoved_ = false;
  typed_ = true;
  // The keypad's digits pick from the row shown while typing, as they say, and with a romanization the
  // digit row's too when set to; typing goes on.
  bool picks = event.numpad ? env_.settings->flag(Setting::kKeypadPicks) : !event.shift && digitsPick();
  if (picks && key >= '1' && key < '1' + columns() && rowSegment_ && !composer_->isEmpty()) {
    pickFromTypingRow(key - '1');
    return true;
  }
  // Any other key on the numeric keypad types itself rather than Zhuyin or punctuation; while composing Zhuyin
  // it does so in the composition, where the text before it can still be corrected (#130).
  if (event.numpad && !empty && zhuyinComposer() && !boBan() && !roman_.preferred &&
      std::string_view("0123456789.+-*/").find(key) != std::string_view::npos) {
    roman_ = {};
    composer_->insertLiteral(env_.fullWidth ? FullWidth(key) : std::string(1, key));
    refresh();
    return true;
  }
  if (!event.numpad) {
    // 日 keeps a tone digit that ends Zhuyin syllables of the keys, for Tab to make them 中 (compositionOffer);
    // IBM's tone keys are letters and marks, which romaji has its own uses for.
    if (keepsTones() && !event.shift && !zhuyinEdited_ && key >= '0' && key <= '9' && mandarin().isToneKey(key) &&
        ZhuyinAtEnd(mandarin(), zhuyinKeys_, nullptr) == zhuyinKeys_) {
      flushKana();
      composer_->insertLiteral(env_.fullWidth ? FullWidth(key) : std::string(1, key));
      refresh();
      return true;
    }
    if (japaneseComposer() && japaneseComposer()->typeModeKey(event, key)) {
      refresh();
      return true;
    }
    flushKana();
    bool letter = (key >= 'a' && key <= 'z') || (key >= 'A' && key <= 'Z');
    bool run = romanized() && !event.control && (empty || !roman_.keys.empty()) &&
               (letter || (!roman_.literal && !empty && composer_->isReadingKey(key)));
    if (run || (!japanese_ && !event.shift && !event.control && composer_->isReadingKey(key))) {
      if (empty) {
        std::string before = client_.textBeforeCaret();
        if (before.empty() && !client_.knowsTextBeforeCaret()) before = recentText_;
        // 中英間加空格 spaces the composition from what the app says is before it, as English typed in
        // English mode, which the app types itself (#74).
        if (recentText_.empty()) recentText_ = before;
        composer_->setTextBefore(before);
        if (capital_ && zhuyinComposer()) zhuyinComposer()->setLeadingCapital(capital_);
        if (capital_) {
          recentText_ = std::string(1, capital_);  // what the app typed right before the composition
          boundaryOnly_ = false;
        }
      }
      if (run) {
        roman_.keys += key;
        if (roman_.literal || composer_->typeReadingKey(key) == Composer::KeyResult::kInvalid) {
          composer_->clear();
          composer_->insertLiteral(roman_.keys);
          roman_.literal = true;
        }
        updateRomanOffers();
        commitOverflow();
        refresh();
        return true;
      }
      bool single = boBan();
      if (composer_->typeReadingKey(key, single) == Composer::KeyResult::kInvalid) client_.beep();
      else if (single && !composer_->hasPendingReading()) startChoosingAt(0, /*render=*/false);
      commitOverflow();
      refresh();
      return true;
    }
    if (roman_.preferred) sendRoman(roman_.offers.front());
    roman_ = {};
    if (!composer_->hasPendingReading() && ((key == '`' && openSymbolList("_punctuation_list")) || (key == '~' && env_.settings->flag(Setting::kEmojiList) && openSymbolList("_emoji_groups")))) {
      return true;
    }
    bool chinese = CurrentMode(env_) == InputMode::kChinese, control = event.control;
    // With Ctrl's punctuation, Shift's marks type themselves, as Microsoft 注音's do; with \ 鍵輸入反斜線, \ does.
    bool typesItself = chinese && !control &&
                       (key == '\\' ? env_.settings->flag(Setting::kBackslashKey)
                                    : env_.settings->flag(Setting::kControlPunctuation) && std::string_view("<>\"?:!").find(key) != std::string_view::npos);
    // Apple's Zhuyin keyboard prints 、 on the \ key; McBopomofo's table has it on Ctrl+' whatever the layout, and
    // on ' in some.
    if (key == '\\' && !typesItself && (chinese || !composer_->isReadingKey('\''))) {
      key = '\'';
      control = chinese;
    }
    if (japaneseComposer()) key = japaneseComposer()->mapPunctuationKey(key);
    // 半形標點: the mark goes into the composition half-width, where it has such a form.
    std::string halfWidth;
    if (chinese && env_.settings->flag(Setting::kHalfWidthPunctuation)) {
      std::string reading = composer_->punctuationReading(key, control);
      if (!reading.empty()) halfWidth = HalfWidthPunctuation(env_.lm->getUnigrams(reading).front().value());
    }
    if (!typesItself &&
        (halfWidth.empty() ? composer_->insertPunctuation(key, control) : composer_->insertLiteral(halfWidth))) {
      // A romanization's punctuation sends the sentence with it, as pinyin input methods do: the
      // composition shows letters, so punctuation kept in it would open the window for itself.
      // A standalone Chinese mark needs no selection if there is no alternative.
      bool standalone = empty && !japanese_ && !romanized() && !boBan() &&
                        composer_->segments().size() == 1 &&
                        composer_->candidates(composer_->segments().front()).size() <= 1;
      if (romanized() || boBan() || standalone) {
        commit();
      } else {
        refresh();
      }
      return true;
    }
  }
  // Otherwise the key types itself, after the composition is sent; with 中英間加空格, a letter or digit
  // after the Han sent just before it is spaced from it.
  if (!empty) {
    composer_->endOpenSyllable();  // a syllable typed last without a tone goes with it, as before punctuation
    commit();
  }
  if (!env_.fullWidth && !japanese_ && env_.settings->flag(Setting::kCjkSpacing) &&
      CjkSpaced(std::string(1, key), recentText_).starts_with(' ')) {
    insertText(" ");
  }
  if (empty) return typeFullWidth(key);
  recentText_.clear();
  if (typeFullWidth(key)) return true;
  if (env_.appTypesUnhandledKeys) return false;
  rememberTypedKey(event);
  insertText(event.characters);
  return true;
}

void Controller::commitOverflow() {
  int limit = env_.settings->get(Setting::kCompositionLimit);
  if (limit <= 0 || !romanized() || choosing_ || selectAnchor_ || roman_.literal || roman_.preferred) return;
  if (composer_->cursor() != composer_->readingCount()) return;  // the user is correcting an earlier word
  settleRefine();
  size_t count = composer_->overflow(static_cast<size_t>(limit));
  if (!count) return;
  std::vector<std::string> sent;
  for (size_t i = 0; i < count; i++) sent.push_back(composer_->typedLetters(i));
  std::string text = composer_->popFront(count);
  sendComposed(text);
  // Defer personal.txt learning until the full sentence is explicitly confirmed (avoiding half-baked overflow pollution).
  pendingLearn_ += text;
  roman_.keys = KeysAfter(roman_.keys, sent, RomanizationOf(spec_.keyboardLayout) >= Romanization::kMicrosoft);
  updateRomanOffers();
  pinnedRow_.reset();
}

void Controller::commit() {
  endLookup();
  if (roman_.preferred && !composer_->isEmpty()) {
    sendRoman(roman_.offers.front());
    return;
  }
  roman_ = {};
  flushKana();
  if (!choosing_) settleRefine();
  bool listOpen = choosing_ && !symbolReading_.empty();
  dropSymbolList();  // leaving the app with a list open sends nothing of it
  if (!composer_->isEmpty()) {
    // A pending reading alone commits nothing but still ends the composition.
    std::string text = kanaForm_.empty() ? composer_->text() : std::exchange(kanaForm_, "");
    std::string sent = composedText(text);
    std::string learning = std::exchange(pendingLearn_, "") + text;
    rememberCommitted(sent);
    composer_->clear();
    learn(learning);
    insertText(sent);
    if (isComposing()) return;
  } else if (listOpen) {
    client_.setComposition(Composition{});  // the list was all there was: nothing replaces it
  }
  choosing_ = false;
  hidePanel();
  flushDictation();
}

void Controller::commitSentence() {
  composer_->endOpenSyllable();  // 為 for ㄨㄟ typed last without a tone, where 簡拼 is off
  settleRefine();                // that walk dropped the deferred reranking the text was shown with
  commitText(composer_->text() + composer_->pendingReading());
}

void Controller::commitText(const std::string& text) {
  roman_ = {};
  if (trySendReviewable(text, composer_->segments())) {
    // A synchronous host callback may have started the next composition or a phrase lookup.
    if (isComposing()) return;
  } else {
    std::string sent = composedText(text);
    std::string learning = std::exchange(pendingLearn_, "") + text;
    rememberCommitted(sent);
    composer_->clear();
    learn(learning);
    insertText(sent);
    if (isComposing()) return;
  }
  commit();
}

}  // namespace ProjectKey
