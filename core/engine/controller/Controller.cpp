#include "controller/Controller.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>
#include <unordered_set>

#include "common/TypingStats.h"
#include "controller/LearningStore.h"
#include "controller/Typing.h"
#include "engines/japanese/JapaneseComposer.h"
#include "engines/pinyin/PinyinComposer.h"
#include "engines/zhuyin/ZhuyinComposer.h"

namespace ProjectKey {

namespace {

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

void Controller::setPersonalEnabled(bool enabled) {
  if (personal_ == enabled) return;
  personal_ = enabled;
  // Rebuild composer immediately on next empty state or pause persistent choices right away.
  if (composer_) {
    bool active = personal_ && env_.settings->flag(Setting::kRememberChoices);
    auto choices = romanized() ? env_.pinyinUserChoices : env_.userChoices;
    composer_->setUserChoices(active ? choices : nullptr);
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
  bool rememberChoices = env_.settings->flag(Setting::kRememberChoices);
  bool openWord = !single && env_.settings->get(Setting::kReturnAction) == 1;
  bool zhuyinToEnglish = !single && env_.settings->flag(Setting::kZhuyinToEnglish);
  bool englishPhraseFirst = zhuyinToEnglish && env_.settings->flag(Setting::kEnglishPhraseFirst);
  if (!ChineseOn(*env_.settings)) loadJapanese(/*pairs=*/true);  // 日 alone: what is typed from the start
  int japanese = JapaneseModeActive(env_) ? env_.settings->get(Setting::kJapanese) : 0;
  if (!env_.settings->flag(Setting::kFullWidthToggle)) env_.fullWidth = false;  // turned off while it was on
  ReloadUserPhrases(env_);
  if (env_.lm) env_.lm->setJuche(env_.settings->flag(Setting::kJuche));  // a new composition looks dates up again
  // The composer keeps the words it looked up, so new user phrases need a new one.
  ComposerSpec next{personal_, abbreviated, omitTones, fuzzy, rememberChoices, openWord,
                    zhuyinToEnglish, englishPhraseFirst, single, keyboardLayout, japanese,
                    env_.models, env_.userPhrasesVersion};
  if (composer_ && next == spec_) return;
  spec_ = next;
  japanese_ = japanese;
  mandarin_.reset();
  if (japanese_) {  // its lexicon's words by themselves: the other models are Mandarin's, but for the user
    // model, whose kana readings never meet Zhuyin's.
    // On the layout's keys, which trackZhuyin keeps for Tab to make 中 of.
    composer_ = std::make_unique<JapaneseComposer>(env_.japanese, env_.lm, env_.japaneseBigram,
                                                   spec_.rememberChoices && personal_ ? env_.userModel : nullptr,
                                                   japanese_, KeyboardLayout(spec_.keyboardLayout));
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
  if (rom != Romanization::kNone) EnsurePinyinLearning(env_);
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
    if (!spec_.boBan) {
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
  env_.personal->learn(committed);
  env_.personalDirty = true;
  SavePersonal(env_, /*force=*/false);
}

void Controller::rememberCommitted(const std::string& text) {
  constexpr size_t kMaxRecentBytes = 96;
  recentText_ += text;
  if (recentText_.size() <= kMaxRecentBytes) return;
  size_t cut = recentText_.size() - kMaxRecentBytes;
  while (cut < recentText_.size() && (static_cast<unsigned char>(recentText_[cut]) & 0xC0) == 0x80) cut++;
  recentText_.erase(0, cut);
}

void Controller::clearTransientState() {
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
  if (env_.typingStats) env_.typingStats->flush(true);
  forgetEnglishRun();
  dictation_.interrupt();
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

void Controller::flushDictation() {
  if (dictated_.empty() || !composer_->isEmpty() || choosing_) return;
  std::string text = std::exchange(dictated_, {});
  client_.insertText(text);
  rememberCommitted(text);
  learn(text);
}

TypingStats* Controller::stats() {
  if (!personal_ || env_.userPhrasesPath.empty() || !env_.settings->flag(Setting::kTypingStats)) return nullptr;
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

bool Controller::handleKey(const KeyEvent& event) {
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
  if (event.key == Key::kEscape && !event.control && !event.alt && !event.win && composer_->isEmpty() && associated_.empty() &&
      dictation_.escape(std::chrono::steady_clock::now())) {
    return true;
  }
  bool handled = handleKeyEvent(event);
  // Sent or dropped, the composition Tab made of English gives way to 英 (Setting::kTabSwitchesMode).
  if (backToEnglish_ && composer_->isEmpty() && associated_.empty()) setMode(InputMode::kEnglish);
  flushDictation();
  return handled;
}

void Controller::setDeferredRerank(bool deferred) {
  deferRerank_ = deferred;
  composer_->setDeferredRerank(deferred);
}

void Controller::refine() {
  // Not under an open candidate list, whose words are those of the text as it stands.
  if (!choosing_ && composer_->refine()) refresh();
}

bool Controller::handleKeyEvent(const KeyEvent& original) {
  if (!env_.lm) return false;  // no dictionary loaded, even the bundled one: the keys go to the app
  refine();  // what the front end has not asked for yet: the key acts on the text as the sentence model has it
  KeyEvent event = original;
  shiftAlone_ = false;
  dictation_.interrupt();
  typed_ = false;
  if (!choosing_) {
    notice_.clear();
    toast_.clear();
    toastHintShown_ = false;
  }
  if (composer_->isEmpty()) {
    roman_ = {};
    // Before the composer is made, which is 中's again if 日 is left here.
    syncEnglishMode();
    // With both switches turned off, there is no way back to 中.
    if (CurrentMode(env_) != InputMode::kChinese && !SwitchesMode(*env_.settings, Setting::kShiftToggle) &&
        !SwitchesMode(*env_.settings, Setting::kCapsLockToggle)) {
      env_.englishMode = env_.japaneseMode = false;
    }
    uint64_t loaded = env_.userPhrasesVersion;
    makeComposer();
    // The files were just edited: a line they hold to no effect is said once, in the proof row.
    if (env_.userPhrasesVersion != loaded) notice_ = env_.lm->userPhrasesProblem();
  }
  // A dead key types nothing itself; only the system's layout can join it to the next key, in the app.
  if (event.dead) {
    forgetEnglishRun();
    commit();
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
  if (!associated_.empty() && handleAssociated(event)) return true;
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
  if (event.key == Key::kSpace && event.shift && env_.settings->flag(Setting::kFullWidthToggle)) {
    toggleFullWidth();
    return true;
  }
  bool plainTab = event.key == Key::kTab && !event.shift;
  if (env_.englishMode) {
    recentText_.clear();
    if (typeFullWidth(SingleCharacter(event))) return true;
    if (plainTab && convertEnglishRun()) return true;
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
  if (!handled) recentText_.clear();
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
  roman_.preferred = roman_.known = false;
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
    roman_.known = !roman_.offers.empty() || std::find(std::begin(common), std::end(common), lower) != std::end(common) ||
                   (env_.isEnglish && env_.isEnglish(lower));
  }
  bool explicitCase = keys != lower;
  std::erase(roman_.offers, keys);
  if (explicitCase) roman_.offers.insert(roman_.offers.begin(), keys);
  else roman_.offers.push_back(keys);
  roman_.preferred = roman_.literal || explicitCase || mixed || (roman_.known && !whole);
  if (!explicitCase && roman_.known && personal_ && spec_.rememberChoices && env_.userChoices) {
    double best = 0;
    for (auto it = roman_.offers.begin(); it != roman_.offers.end(); ++it) {
      double score = env_.userChoices->boost("", "", "latin:" + lower, *it);
      if (score > best) {
        best = score;
        std::rotate(roman_.offers.begin(), it, it + 1);
        roman_.preferred = true;
      }
    }
  }
}

void Controller::sendRoman(std::string word, bool learn) {
  if (learn && roman_.known && personal_ && spec_.rememberChoices && env_.userChoices) {
    env_.userChoices->observe("", "", "latin:" + Lowercase(roman_.keys), word, roman_.offers.front());
    env_.userChoicesDirty = true;
    SaveUserChoices(env_, false);
  }
  insertText(word);
  rememberCommitted(word);
  composer_->clear();
  roman_ = {};
  choosing_ = false;
  hidePanel();
}

bool Controller::handleComposing(const KeyEvent& event) {
  bool empty = composer_->isEmpty();
  // Space stays in Chinese. Only an explicit Tab may switch languages.
  if (roman_.preferred && !selectAnchor_ &&
      (event.key == Key::kSpace || (event.key == Key::kTab && (!event.shift || roman_.literal)) ||
       (event.key == Key::kReturn && env_.settings->get(Setting::kReturnAction) == 1))) {
    bool english = event.key == Key::kTab && !event.shift && roman_.known &&
                   env_.settings->flag(Setting::kZhuyinToEnglish) && env_.settings->flag(Setting::kEnglishMode) &&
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
      if (!composer_->hasPendingReading()) composer_->clearPendingReading();
      if (empty) return typeFullWidth(' ');
      switch (env_.settings->get(Setting::kSpaceAction)) {
        case 1:  // 輸入空白
          commit();
          if (!typeFullWidth(' ')) insertText(" ");
          break;
        case 2:  // 送出整句
          commitWithAssociated(composer_->text());
          break;
        case 3:  // 無動作
          break;
        default:
          startChoosingAt(defaultSegment());
      }
      return true;
    case Key::kDown:
      if (empty) return false;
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
        commitWithAssociated(text);
        return true;
      }
      // The text as shown, except that a syllable still open without a tone goes as its
      // Zhuyin, which is a candidate of its own; Zhuyin that is no word yet goes as it is.
      composer_->showSymbols();
      refresh();
      commitWithAssociated(shown_);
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
  // Any other key on the numeric keypad types itself rather than Zhuyin or punctuation.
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
        std::string before = textBeforeCaret();
        if (before.empty() && (!personal_ || !client_.knowsTextBeforeCaret())) before = recentText_;
        composer_->setTextBefore(before);
        if (capital_ && zhuyinComposer()) zhuyinComposer()->setLeadingCapital(capital_);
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
    // Apple's Zhuyin keyboard prints 、 on the \ key; McBopomofo's table has it on ', where ' is no Zhuyin.
    if (key == '\\' && !event.shift && !composer_->isReadingKey('\'')) key = '\'';
    if (japaneseComposer()) key = japaneseComposer()->mapPunctuationKey(key);
    // With Ctrl's punctuation, Shift's marks type themselves, as Microsoft 注音's do.
    bool shiftTypesItself = !event.control && CurrentMode(env_) == InputMode::kChinese &&
                            env_.settings->flag(Setting::kControlPunctuation) && std::string_view("<>\"?:!").find(key) != std::string_view::npos;
    if (!shiftTypesItself && composer_->insertPunctuation(key, event.control)) {
      // A romanization's punctuation sends the sentence with it, as pinyin input methods do: the
      // composition shows letters, so punctuation kept in it would open the window for itself.
      if (romanized() || boBan()) {
        commit();
      } else {
        refresh();
      }
      return true;
    }
  }
  // Otherwise the key types itself.
  if (empty) return typeFullWidth(key);
  // Commit, then type the character after it.
  commit();
  recentText_.clear();
  if (typeFullWidth(key)) return true;
  if (env_.appTypesUnhandledKeys) return false;
  insertText(event.characters);
  return true;
}

void Controller::commitOverflow() {
  int limit = env_.settings->get(Setting::kCompositionLimit);
  if (limit <= 0 || !romanized() || choosing_ || selectAnchor_ || roman_.literal || roman_.preferred) return;
  if (composer_->cursor() != composer_->readingCount()) return;  // the user is correcting an earlier word
  composer_->refine();
  size_t count = composer_->overflow(static_cast<size_t>(limit));
  if (!count) return;
  std::vector<std::string> sent;
  for (size_t i = 0; i < count; i++) sent.push_back(composer_->typedLetters(i));
  std::string text = composer_->popFront(count);
  insertText(text);
  rememberCommitted(text);
  // Defer personal.txt learning until the full sentence is explicitly confirmed (avoiding half-baked overflow pollution).
  pendingLearn_ += text;
  roman_.keys = KeysAfter(roman_.keys, sent, RomanizationOf(spec_.keyboardLayout) >= Romanization::kMicrosoft);
  updateRomanOffers();
  pinnedRow_.reset();
}

void Controller::commit() {
  if (roman_.preferred && !composer_->isEmpty()) {
    sendRoman(roman_.offers.front());
    return;
  }
  roman_ = {};
  flushKana();
  if (!choosing_) composer_->refine();
  bool listOpen = choosing_ && !symbolReading_.empty();
  dropSymbolList();  // leaving the app with a list open sends nothing of it
  if (!composer_->isEmpty()) {
    // A pending reading alone commits nothing but still ends the composition.
    std::string text = kanaForm_.empty() ? composer_->text() : std::exchange(kanaForm_, "");
    insertText(text);
    rememberCommitted(text);
    learn(std::exchange(pendingLearn_, "") + text);
    composer_->clear();
  } else if (listOpen) {
    client_.setComposition(Composition{});  // the list was all there was: nothing replaces it
  }
  choosing_ = false;
  hidePanel();
  flushDictation();
}

void Controller::commitSentence() {
  composer_->endOpenSyllable();  // 為 for ㄨㄟ typed last without a tone, where 簡拼 is off
  composer_->refine();           // that walk dropped the deferred reranking the text was shown with
  commitWithAssociated(composer_->text() + composer_->pendingReading());
}

void Controller::commitWithAssociated(const std::string& text) {
  roman_ = {};
  std::vector<std::string> phrases;
  const std::vector<Segment>& segments = composer_->segments();
  // The last word, unless the text ends otherwise (in a syllable sent as its Zhuyin), or it is punctuation.
  if (!boBan() && env_.settings->flag(Setting::kAssociatedPhrases) && !japanese_ && !segments.empty() && !segments.back().text.empty() &&
      segments.back().reading[0] != '_' && text.ends_with(segments.back().text)) {
    const Segment& last = segments.back();
    // A syllable typed without a tone, or spelled as several, has no reading to look up, so then the
    // phrases are those that start with the word's first character, in any reading.
    size_t first = 0;
    NextCodePoint(last.text, first);
    std::vector<McBopomofo::AssociatedPhrasesV2::Phrase> found =
        last.reading.find(Composer::kAnyTone) == std::string::npos && last.reading.find(Reading::kOr) == std::string::npos
            ? env_.lm->findAssociatedPhrasesV2(last.text, McBopomofo::AssociatedPhrasesV2::SplitReadings(last.reading))
            : env_.lm->findAssociatedPhrasesV2(last.text.substr(0, first), {});
    std::unordered_set<std::string> seen;
    for (const auto& phrase : found) {
      if (phrase.value.size() > last.text.size() && phrase.value.starts_with(last.text)) {
        std::string suffix = phrase.value.substr(last.text.size());
        if (seen.insert(suffix).second) phrases.push_back(std::move(suffix));
      }
    }
    // The table ranks the whole phrases by how common each is; the character model, with what
    // the user typed, ranks what follows by how likely it is to follow this text. Dividing by
    // len^0.35 keeps longer phrases from losing automatically to single-character suffixes.
    if (env_.chars) {
      std::vector<uint32_t> before = CharModel::CodePoints(text);
      std::vector<std::pair<double, std::string>> scored;
      for (std::string& phrase : phrases) {
        uint32_t first = before.size() > 1 ? before[before.size() - 2] : CharModel::kBoundary;
        uint32_t second = before.empty() ? CharModel::kBoundary : before.back();
        std::vector<uint32_t> codePoints = CharModel::CodePoints(phrase);
        double log10P = 0;
        for (uint32_t next : codePoints) {
          double p = env_.chars->probability(first, second, next);
          if (env_.personal) p = env_.personal->blend(p, first, second, next);
          log10P += std::log10(p);
          first = second;
          second = next;
        }
        double score = codePoints.empty() ? log10P : log10P / std::pow(static_cast<double>(codePoints.size()), 0.35);
        scored.emplace_back(score, std::move(phrase));
      }
      std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
      for (size_t i = 0; i < scored.size(); i++) phrases[i] = std::move(scored[i].second);
    }
    phrases.resize(firstRowSize(phrases));
  }
  insertText(text);
  rememberCommitted(text);
  learn(std::exchange(pendingLearn_, "") + text);
  composer_->clear();
  commit();
  if (phrases.empty()) return;
  PanelContent content;
  content.columns = columns();
  content.rows = {phrases};
  content.selectedRow = -1;  // no digit labels: the digits alone still type Zhuyin
  content.selection = -1;
  showPanel(content);
  associated_ = std::move(phrases);
}

}  // namespace ProjectKey
