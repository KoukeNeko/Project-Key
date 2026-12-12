// Drives the Controller with key events against a fake client, covering what a
// user does: type a sentence, fix a doubtful word, commit.
// Usage: ControllerTest <path to data.txt>, with associated-phrases-v2.txt beside it
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <exception>
#include <set>
#include <tuple>
#include <vector>

#ifdef _WIN32
#include <crtdbg.h>
#include <stdlib.h>
#endif

#include "Controller.h"
#include "InputMenu.h"
#include "Models.h"
#include "PanelMetrics.h"
#include "Update.h"

using namespace ProjectKey;

namespace {

class MemorySettings : public Settings {
 public:
  std::optional<int> stored(Setting setting) const override {
    auto it = values_.find(setting);
    return it == values_.end() ? std::nullopt : std::optional<int>(it->second);
  }
  void set(Setting setting, int value) override { values_[setting] = value; }
  void remove(Setting setting) { values_.erase(setting); }

 private:
  std::map<Setting, int> values_;
};

std::string ReadFileText(const std::string& path) {
  std::ifstream in(path);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

class FakeClient : public Client {
 public:
  std::string committed, marked;
  bool panelVisible = false;
  PanelContent panel;
  std::string indicator;
  uint32_t caret = 0, activeLength = 0;  // in the composition

  void insertText(const std::string& text) override {
    committed += text;
    marked.clear();
  }
  void setComposition(const Composition& composition) override {
    // The marked text takes the place of what it replaces (ASCII in these tests).
    if (composition.replaceBefore) committed.erase(committed.size() - composition.replaceBefore);
    marked = composition.text;
    caret = composition.caret;
    activeLength = composition.activeLength;
  }
  void showPanel(const PanelContent& content) override {
    panel = content;
    panelVisible = true;
  }
  void hidePanel() override { panelVisible = false; }
  std::optional<PanelContent> hint;  // the Tab hint's own window
  void showHint(const PanelContent& content) override { hint = content; }
  void hideHint() override { hint.reset(); }
  void showIndicator(const std::string& label) override { indicator = label; }
  void beep() override {}
  int textBeforeCaretCalls = 0;
  std::string textBeforeCaret() override {
    textBeforeCaretCalls++;
    return committed;
  }
  DictationView dictation;
  std::vector<DictationStep> steps;
  bool microphone = true;  // whether kRecord opens it
  void showDictation(const DictationView& view) override { dictation = view; }
  bool dictate(DictationStep step) override {
    steps.push_back(step);
    return step != DictationStep::kRecord || microphone;
  }
};

bool HasSuffix(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool Contains(const std::string& s, const std::string& part) {
  return s.find(part) != std::string::npos;
}

std::string Joined(const std::vector<std::string>& parts) {
  std::string out;
  for (const std::string& part : parts) out += part;
  return out;
}

KeyEvent Press(std::string characters, ProjectKey::Key key = ProjectKey::Key::kCharacter) {
  KeyEvent event;
  event.key = key;
  event.characters = std::move(characters);
  return event;
}

KeyEvent Special(ProjectKey::Key key) {
  return Press(key == ProjectKey::Key::kSpace ? " " : "", key);
}

KeyEvent Shifted(std::string characters) {
  KeyEvent event = Press(std::move(characters));
  event.shift = true;
  return event;
}

KeyEvent Caps(std::string characters, bool shift = false) {
  KeyEvent event = Press(std::move(characters));
  event.capsLock = true;
  event.shift = shift;
  return event;
}

void Type(Controller& controller, const std::string& keys) {
  for (char c : keys) {
    bool handled = controller.handleKey(c == ' ' ? Special(ProjectKey::Key::kSpace) : Press(std::string(1, c)));
    assert(handled);
  }
}

void TapShift(Controller& controller) {
  controller.handleShift(true);
  controller.handleShift(false);
}

void EscapeAll(Controller& controller, FakeClient& client) {
  while (!client.marked.empty()) controller.handleKey(Special(ProjectKey::Key::kEscape));
}

// About as wide as the candidate font: CJK takes a full em, ASCII half.
int Span(const std::string& candidate) {
  double width = 0;
  for (size_t i = 0; i < candidate.size(); i++) {
    unsigned char c = static_cast<unsigned char>(candidate[i]);
    if (c < 0x80) width += 0.5;
    else if ((c & 0xc0) != 0x80) width += 1;
  }
  return std::max(1, std::min(kMaxGridColumns, static_cast<int>((width + 1.5) / 2.4) + 1));
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  // Without this a failed assert aborts silently, leaving CI nothing to show.
  _set_error_mode(_OUT_TO_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  std::set_terminate([] {
    try {
      if (auto thrown = std::current_exception()) std::rethrow_exception(thrown);
    } catch (const std::exception& error) {
      std::fprintf(stderr, "uncaught exception: %s\n", error.what());
    } catch (...) {
      std::fprintf(stderr, "uncaught non-standard exception\n");
    }
    std::abort();
  });
#endif
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <data.txt>\n", argv[0]);
    return 2;
  }
  // UTF-16 positions to UTF-8 bytes: ASCII 1 byte, 國 3 bytes, an emoji 4 bytes and 2 units.
  const std::string mixed = "a國😀b";
  assert(Utf8Bytes(mixed, 0) == 0 && Utf8Bytes(mixed, 1) == 1 && Utf8Bytes(mixed, 2) == 4);
  assert(Utf8Bytes(mixed, 4) == 8 && Utf8Bytes(mixed, 5) == 9 && Utf8Bytes(mixed, 99) == mixed.size());
  assert(Utf8Bytes(mixed, Utf16Length(mixed)) == mixed.size());

  // The input method menu: 簡體中文 only while it is offered, 更新到 only with a release, ticks as they are.
  auto titles = [](const std::vector<MenuItem>& items) {
    std::string joined;
    for (const MenuItem& item : items) joined += (item.checked ? "✓" : "") + item.title + "|";
    return joined;
  };
  assert(titles(InputMenu(false, false, false, "")) == "全形||設定…|編輯自訂詞…|編輯排除詞…|");
  assert(titles(InputMenu(true, true, true, "1.2.3")) == "✓簡體中文|✓全形||更新到 1.2.3|設定…|編輯自訂詞…|編輯排除詞…|");

  // 語音模型 台灣黑熊 without it downloaded becomes the Qwen3-ASR downloaded, as an install from before 台灣黑熊 has.
  {
    MemorySettings speech;
    KeepQwen3ASR(speech, [](int) { return false; });
    KeepQwen3ASR(speech, [](int) { return true; });
    KeepQwen3ASR(speech, [](int model) { return model == 0; });
    assert(!speech.stored(Setting::kSpeechModel));
    KeepQwen3ASR(speech, [](int model) { return model == 1; });
    assert(speech.get(Setting::kSpeechModel) == 1);
  }

  MemorySettings settings;
  settings.set(Setting::kAbbreviated, 1);  // most of these tests type toneless syllables in a row
  Environment env;
  env.lm = std::make_shared<Lexicon>();
  env.lm->loadLanguageModel(argv[1]);
  assert(env.lm->isDataModelLoaded());
  env.lm->loadAssociatedPhrasesV2((std::filesystem::path(argv[1]).parent_path() / "associated-phrases-v2.txt").string().c_str());
  assert(env.lm->isAssociatedPhrasesV2Loaded());
  // Without the dates and times (InputMacro.h), which would lay out 今天's candidates by the day.
  env.lm->setMacroConverter(nullptr);
  env.userModel = ProjectKey::NewUserModel();
  env.settings = &settings;
  env.isEnglish = [](const std::string& text) { return text == "hello" || text == "hello world" || text == "ja"; };
  env.columnsSpannedBy = Span;
  FakeClient client;
  Controller controller(env, client);

  // 我們把舊的程式重構成模組: the engine guesses 城市 and nothing is committed yet.
  Type(controller, "ji3ap7183ru.42k7t/6g4tj/6e.4t/6ai6yj3");
  assert(client.committed.empty());
  assert(Contains(client.marked, "城市"));

  // Space opens candidates on the doubtful 城市; 2 picks the second one, 程式.
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(controller.handleKey(Press("2")));
  assert(Contains(client.marked, "的程式"));

  // Enter commits the sentence as shown.
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)));
  assert(Contains(client.committed, "的程式重") && client.marked.empty());

  // Enter commits what is shown, except the syllable still open without a tone, which
  // goes as its Zhuyin: a lone symbol (ㄏ after 我) as itself.
  size_t sent = client.committed.size();
  Type(controller, "ji3c");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)));
  assert(client.committed.substr(sent) == "我ㄏ");
  assert(client.marked.empty());
  // The lone symbol itself is offered by the first row (沒救ㄌ); picking it commits it.
  Type(controller, "x");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  const std::vector<std::string>& lone = controller.candidates();
  auto symbol = std::find(lone.begin(), lone.end(), "ㄌ");
  assert(symbol != lone.end() && symbol - lone.begin() <= static_cast<long>(client.panel.rows[0].size()));
  controller.choose(static_cast<int>(symbol - lone.begin()));
  assert(HasSuffix(client.committed, "ㄌ") && client.marked.empty());
  // Whole syllables without tones: the ones a later key closed as their words, the open one as Zhuyin.
  Type(controller, "sucl");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)));
  assert(HasSuffix(client.committed, "你ㄏㄠ") && client.marked.empty());

  // The open syllable shows as its Zhuyin, the closed one before it as its word. The guess
  // (你好) is marked in the row without digits that holds the words there, alone: the proof
  // row joins it only as its setting says. Down opens all of them.
  Type(controller, "sucl");
  assert(client.marked == "你ㄏㄠ");
  const PanelContent& typing = client.panel;
  assert(client.panelVisible && !typing.showsProof && typing.segments[typing.activeSegment] == "你好");
  assert(typing.selectedRow == -1 && typing.rows.size() == 1 && !typing.rows[0].empty());
  assert(typing.selection >= 0 && typing.rows[0][typing.selection] == "你好");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(client.panel.selectedRow == 0 && client.marked == "你好");
  EscapeAll(controller, client);
  // First symbols: ㄨㄇ shows 我ㄇ. Tab would make the keys English (ja), which the proof
  // row shows instead; the row still marks the guess 我們.
  Type(controller, "ja");
  assert(client.marked == "我ㄇ" && typing.replacedText == "我ㄇ" && typing.segments[0] == "ja");
  assert(typing.selectedRow == -1 && typing.rows[0][typing.selection] == "我們");
  // Looking at the candidates and coming back changes nothing, so the hint is still there.
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && client.panel.selectedRow == 0);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  assert(typing.replacedText == "我ㄇ" && typing.segments[0] == "ja");
  // Backspace among the candidates only closes them, as Escape does.
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && client.panel.selectedRow == 0);
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)));
  assert(typing.replacedText == "我ㄇ" && typing.segments[0] == "ja");
  EscapeAll(controller, client);
  // Where the hint has a window of its own, the panel keeps the guess in its proof row.
  env.hintWindow = true;
  Type(controller, "ja");
  assert(client.hint && client.hint->replacedText == "我ㄇ" && client.hint->segments[0] == "ja");
  assert(typing.segments[typing.activeSegment] == "我們" && typing.rows[0][typing.selection] == "我們");
  EscapeAll(controller, client);
  assert(!client.hint);
  env.hintWindow = false;
  // Down offers candidates while a syllable without a tone is still open; its Zhuyin has no
  // tone mark. Back from the candidates, the syllable is still open: ㄠ makes it ㄋㄧㄠ.
  Type(controller, "su");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  const std::vector<std::string>& open = controller.candidates();
  assert(std::find(open.begin(), open.end(), "ㄋㄧ") != open.end() && std::find(open.begin(), open.end(), "你") != open.end());
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  Type(controller, "l");
  assert(client.marked == "ㄋㄧㄠ" && client.panel.pendingReading.empty());
  EscapeAll(controller, client);
  // Where the candidates are always open, the syllable still open keeps its Zhuyin among them.
  env.candidatesAlwaysOpen = true;
  Type(controller, "su");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && client.marked == "ㄋㄧ");
  Type(controller, "c");  // ㄋㄧ ends as its word; ㄏ is open
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && HasSuffix(client.marked, "ㄏ"));
  EscapeAll(controller, client);
  // There the first candidate, the likeliest, is the one selected, not the word in the sentence:
  // with 好 chosen alone, the candidates up to the cursor still start with 你好.
  settings.set(Setting::kCandidatePosition, 1);
  Type(controller, "su3cl");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  const std::vector<std::string>& ending = controller.candidates();
  controller.choose(static_cast<int>(std::find(ending.begin(), ending.end(), "好") - ending.begin()));
  if (controller.panel() && controller.panel()->selectedRow >= 0) controller.handleKey(Special(ProjectKey::Key::kEscape));
  assert(client.marked == "你好" && controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(controller.candidates()[0] == "你好" && client.panel.rows[client.panel.selectedRow][client.panel.selection] == "你好");
  EscapeAll(controller, client);
  // The text shows 要現, two words, so 現 comes first, ahead of the phrase 藥線 with the same Zhuyin:
  // taking the first keeps the text as shown.
  Type(controller, "ul4vu04");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && client.marked == "要現");
  assert(controller.candidates()[0] == "現" && client.panel.rows[client.panel.selectedRow][client.panel.selection] == "現");
  EscapeAll(controller, client);
  settings.remove(Setting::kCandidatePosition);
  env.candidatesAlwaysOpen = false;
  size_t before = client.committed.size();

  // Typed twice, the sentence has two doubtful 城市 (choices not remembered, so
  // fixing the first leaves the second): picking moves on to the second, or with
  // NextDoubtful off, ends choosing.
  settings.set(Setting::kRememberChoices, 0);
  for (int nextDoubtful : {1, 0}) {
    settings.set(Setting::kNextDoubtful, nextDoubtful);
    Type(controller, "ji3ap7183ru.42k7t/6g4tj/6e.4t/6ai6yj3ji3ap7183ru.42k7t/6g4tj/6e.4t/6ai6yj3");
    assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
    assert(controller.handleKey(Press("2")));
    assert(client.panel.rows.empty() == !nextDoubtful);
    EscapeAll(controller, client);
  }
  settings.remove(Setting::kNextDoubtful);
  settings.remove(Setting::kRememberChoices);

  // Punctuation without Shift: ' and \ both give 、, [ and ] the corner brackets.
  Type(controller, "'\\[]");
  assert(client.marked == "、、「」");
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  assert(client.marked.empty());

  // Tone 1 via space, shifted punctuation, Backspace, Esc.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Shifted("<")));
  assert(client.marked == "今天，");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)));
  assert(client.marked == "今天");
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  assert(client.marked.empty() && client.committed.size() == before);

  // With the cursor inside the phrase 今天, Space offers the syllables from
  // the cursor on, so its second character can be replaced alone.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kHome)));
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)));
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  std::string second = client.panel.rows[0][1];
  assert(Utf16Length(second) == 1);
  assert(controller.handleKey(Press("2")));
  assert(HasSuffix(client.marked, second) && Utf16Length(client.marked) == 2);
  EscapeAll(controller, client);

  // Moved to the end, where nothing follows the cursor, Space offers the last character.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kHome)));
  assert(controller.handleKey(Special(ProjectKey::Key::kEnd)));
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(Utf16Length(client.panel.rows[0][0]) == 1);
  EscapeAll(controller, client);

  // Right, with nothing after the cursor, opens the candidates on the second one (the first, the
  // guess, is highlighted while typing), where Down opens them on the first; before the end it moves the cursor.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)));
  assert(client.panel.selectedRow == 0 && client.panel.selection == 1);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(client.panel.selectedRow == 0 && client.panel.selection == 0);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && controller.handleKey(Special(ProjectKey::Key::kLeft)));
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)));
  assert(client.panel.caret == 2 && (!client.panelVisible || client.panel.selectedRow == -1));
  EscapeAll(controller, client);

  // Set to the word before the cursor (macOS), the same cursor (今|天) offers the part of 今天
  // before it, 今, and at the end the whole 今天.
  settings.set(Setting::kCandidatePosition, 1);
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kHome)));
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)));
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(Utf16Length(client.panel.rows[0][0]) == 1);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && controller.handleKey(Special(ProjectKey::Key::kEnd)));
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(Utf16Length(client.panel.rows[0][0]) == 2);
  EscapeAll(controller, client);
  settings.remove(Setting::kCandidatePosition);

  // Arrows move the cursor between syllables; typing and Forward Delete act there.
  Type(controller, "rup wu0 ");
  settings.set(Setting::kProofPreview, 0);  // always show the proof row
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)));
  assert(client.panel.caret == 1);
  Type(controller, "c");
  assert(client.panel.caret == 2 && client.panel.pendingReading.empty());
  assert(client.panel.showsProof && client.panel.selectedRow == -1);  // the proof row as set, while typing too
  Type(controller, "l3");
  assert(client.panel.caret == 2);
  assert(client.marked == "今好天");
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(client.marked == "今好");
  assert(controller.handleKey(Special(ProjectKey::Key::kHome)));
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(client.marked == "好");
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  settings.remove(Setting::kProofPreview);

  // ⌃⇧P turns the proof row off and back on.
  Type(controller, "rup wu0 ");
  settings.set(Setting::kProofPreview, 0);
  KeyEvent toggle = Press("\x10");
  toggle.control = toggle.shift = toggle.isP = true;
  assert(controller.handleKey(toggle) && settings.get(Setting::kProofPreview) == 2 && !client.panelVisible);
  assert(controller.handleKey(toggle) && settings.get(Setting::kProofPreview) == 0 && client.panelVisible);
  settings.remove(Setting::kProofPreview);
  settings.remove(Setting::kProofPreviewLastOn);
  EscapeAll(controller, client);

  // A touch grid picks any candidate, past the row the panel shows.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(controller.candidates().size() > client.panel.rows[0].size());
  std::string rare = controller.candidates().back();
  controller.choose(static_cast<int>(controller.candidates().size()) - 1);
  assert(Contains(client.marked, rare));
  EscapeAll(controller, client);

  // The Zhuyin itself is a candidate after the first row; picking it commits it in place of the word.
  settings.set(Setting::kCandidatePosition, 1);
  Type(controller, "rup wu0 ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  const std::vector<std::string>& offered = controller.candidates();
  auto zhuyin = std::find(offered.begin(), offered.end(), "ㄨㄛˇ");
  assert(zhuyin != offered.end() && zhuyin - offered.begin() >= static_cast<long>(client.panel.rows[0].size()));
  controller.choose(static_cast<int>(zhuyin - offered.begin()));
  assert(client.marked.empty() && HasSuffix(client.committed, "今天ㄨㄛˇ"));
  settings.remove(Setting::kCandidatePosition);
  before = client.committed.size();

  // A Zhuyin wider than the first row's last column starts the next row instead of leaving that
  // column empty (ㄐㄧˋㄓㄨˋ after one-column words). Columns as on macOS, where one holds two characters.
  auto columnsOf = [](const std::string& candidate) {
    int characters = 0;
    for (unsigned char c : candidate) characters += (c & 0xc0) != 0x80;
    return std::max(1, (characters + 1) / 2);
  };
  env.columnsSpannedBy = columnsOf;
  Type(controller, "ru45j4");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  int columns = 0;
  for (const std::string& candidate : client.panel.rows[0]) columns += columnsOf(candidate);
  assert(columns == kGridColumns && client.panel.rows[1][0] == "ㄐㄧˋㄓㄨˋ");
  EscapeAll(controller, client);
  env.columnsSpannedBy = Span;

  // Down expands the rows into a grid; Up walks back up, folds the grid on
  // its first row, and closes the candidates after that.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(client.panel.rows.size() == 1 && !client.panel.pageLabel.empty() && !client.panel.expanded);
  assert(!client.panel.gridAligned);  // 候選列寬度 自動: the folded row packs its candidates
  for (const auto& row : client.panel.rows) {
    int columns = 0;
    for (const std::string& candidate : row) columns += Span(candidate);
    assert(columns <= kGridColumns);
  }
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(client.panel.rows.size() > 1 && client.panel.selectedRow == 1 && client.panel.pageLabel.rfind("2/", 0) == 0);
  assert(client.panel.expanded && client.panel.gridAligned);
  assert(controller.handleKey(Special(ProjectKey::Key::kUp)));
  assert(client.panel.rows.size() > 1 && client.panel.selectedRow == 0);
  settings.set(Setting::kRowWidth, 1);  // 固定: the grid's width, folded as well
  assert(controller.handleKey(Special(ProjectKey::Key::kUp)));
  assert(client.panel.rows.size() == 1 && !client.panel.expanded && client.panel.gridAligned);
  settings.remove(Setting::kRowWidth);
  assert(controller.handleKey(Special(ProjectKey::Key::kUp)));
  assert((!client.panelVisible || client.panel.rows.empty()) && client.marked == "今天");

  // 直式: a page of kGridColumns candidates whatever their width; Down and Up go along it, Right
  // and Left turn its pages, and it never unfolds.
  settings.set(Setting::kVertical, 1);
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(client.panel.vertical && client.panel.rows.size() == 1 && client.panel.rows[0].size() == kGridColumns);
  assert(client.panel.selection == 0 && client.panel.pageLabel.rfind("1/", 0) == 0);
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(client.panel.rows.size() == 1 && client.panel.selection == 1 && !client.panel.expanded);
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)));
  assert(client.panel.pageLabel.rfind("2/", 0) == 0 && client.panel.selection == 0);
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)));
  assert(client.panel.pageLabel.rfind("1/", 0) == 0);
  assert(controller.handleKey(Special(ProjectKey::Key::kUp)));  // from the first, back to the sentence
  assert((!client.panelVisible || client.panel.rows.empty()) && client.marked == "今天");
  settings.remove(Setting::kVertical);

  // In the grid, number keys pick from the selection's row.
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  std::string secondRowLast = client.panel.rows[1].back();  // the first is the Zhuyin, which commits
  assert(controller.handleKey(Press(std::to_string(client.panel.rows[1].size()))));
  assert(client.marked.rfind(secondRowLast, 0) == 0);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  assert(client.marked.empty() && client.committed.size() == before);

  // Nine columns: the rows are as wide, the panel says so, and the digits reach the ninth.
  settings.set(Setting::kGridColumns, 3);
  env.columnsSpannedBy = columnsOf;  // a column per two characters
  Type(controller, "su3");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(client.panel.columns == kMaxGridColumns);
  assert(client.panel.rows[0].size() > static_cast<size_t>(kGridColumns));
  for (const auto& row : client.panel.rows) {
    int columns = 0;
    for (const std::string& candidate : row) columns += columnsOf(candidate);
    assert(columns <= kMaxGridColumns);
  }
  std::string ninth = client.panel.rows[0][8];
  assert(controller.handleKey(Press("9")));
  assert(client.marked.rfind(ninth, 0) == 0);
  EscapeAll(controller, client);
  env.columnsSpannedBy = Span;
  settings.remove(Setting::kGridColumns);

  // With nothing composed, editing keys belong to the app.
  assert(!controller.handleKey(Special(ProjectKey::Key::kBackspace)));
  assert(!controller.handleKey(Special(ProjectKey::Key::kReturn)));

  // A shortcut commits the composition first and passes through.
  // (Not checking for 今: the grid test above taught the user model another ㄐㄧㄣ.)
  size_t committed = Utf16Length(client.committed);
  Type(controller, "rup ");
  KeyEvent copy = Press("c");
  copy.control = true;
  assert(!controller.handleKey(copy));
  assert(Utf16Length(client.committed) == committed + 1 && client.marked.empty());

  // A character that is neither a reading key nor punctuation commits the
  // composition and follows it.
  Type(controller, "rup ");
  assert(controller.handleKey(Shifted("A")));
  assert(HasSuffix(client.committed, "A") && Utf16Length(client.committed) == committed + 3 && client.marked.empty());

  // Tapping Shift switches to English: keys pass through; tapping again switches back.
  client.indicator.clear();
  controller.showMode();  // focus only reports the mode
  assert(client.indicator == "ㄅ半" && !controller.englishMode());
  TapShift(controller);
  assert(controller.englishMode() && client.indicator == "Ａ半");
  controller.showMode();
  assert(client.indicator == "Ａ半" && controller.englishMode());
  assert(!controller.handleKey(Press("r")));
  TapShift(controller);
  assert(!controller.englishMode() && client.indicator == "ㄅ半");
  assert(controller.handleKey(Press("r")));
  EscapeAll(controller, client);

  // Shift with another key in between is a capital, not a switch.
  controller.handleShift(true);
  controller.handleKey(Shifted("<"));
  controller.handleShift(false);
  assert(!controller.englishMode());
  EscapeAll(controller, client);

  // Shift held through a click (the app resets the input method) is not a lone Shift.
  controller.handleShift(true);
  controller.reset();
  controller.handleShift(false);
  assert(!controller.englishMode());

  // With each app's own mode, a focus brings back what its app left: 英 in one, 中 and full-width in
  // another, which starts in 中 and half-width.
  {
    settings.set(Setting::kModePerApp, 1);
    FakeClient chatClient;
    Controller chat(env, chatClient);
    controller.setApp("com.example.notes");
    chat.setApp("com.example.chat");
    controller.showMode();  // just turned on: the mode as it is is this app's
    TapShift(controller);
    assert(controller.englishMode());
    chat.showMode();
    assert(!chat.englishMode() && chatClient.indicator == "ㄅ半");
    chat.toggleFullWidth();
    controller.showMode();
    assert(controller.englishMode() && client.indicator == "Ａ半");
    chat.showMode();
    assert(!chat.englishMode() && chatClient.indicator == "ㄅ全");
    // Turned off, the mode the last app left is every app's.
    settings.remove(Setting::kModePerApp);
    controller.showMode();
    assert(!controller.englishMode() && client.indicator == "ㄅ全");
    chat.toggleFullWidth();
    controller.setApp({});
  }

  // Dictation (Controller::dictationKey), whose key the platform takes while it is on: a hold records
  // until released, then transcribes.
  using std::chrono::milliseconds;
  using std::chrono::seconds;
  using Step = DictationStep;
  using Steps = std::vector<DictationStep>;
  auto pressed = std::chrono::steady_clock::now();
  controller.dictationKey(true, pressed);
  assert(client.steps == Steps{Step::kRecord} && client.dictation.state == DictationView::kRecording);
  assert(client.dictation.bars.size() == Metrics::kVoiceBars && client.dictation.label.empty());
  controller.dictationKey(true, pressed + milliseconds(100));  // the key repeating
  controller.dictationKey(false, pressed + milliseconds(900));
  assert((client.steps == Steps{Step::kRecord, Step::kTranscribe}));
  assert(client.dictation.state == DictationView::kTranscribing && client.dictation.label == "辨識中");
  controller.dictationKey(true, pressed + seconds(1));  // one at a time
  controller.dictationKey(false, pressed + seconds(2));
  assert(client.steps.size() == 2);
  // Escape cancels the transcription; then it is the app's again.
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  assert(client.steps.back() == Step::kCancel && client.dictation.state == DictationView::kHidden);
  assert(!controller.handleKey(Special(ProjectKey::Key::kEscape)));
  // A tap records nothing; a press soon after it records hands-free, its release and keys going on,
  // until the key is pressed again.
  client.steps.clear();
  auto tap = pressed + seconds(10);
  controller.dictationKey(true, tap);
  controller.dictationKey(false, tap + milliseconds(100));
  assert((client.steps == Steps{Step::kRecord, Step::kCancel}) && client.dictation.state == DictationView::kHidden);
  controller.dictationKey(true, tap + milliseconds(300));
  controller.dictationKey(false, tap + milliseconds(400));
  controller.handleOtherModifier();
  controller.reset();
  assert(controller.handleKey(Press("a")) && client.marked == "ㄇ");  // typing goes on
  EscapeAll(controller, client);
  assert(client.steps.size() == 3 && client.steps.back() == Step::kRecord && client.dictation.state == DictationView::kRecording);
  controller.dictationKey(true, tap + seconds(3));
  assert(client.steps.back() == Step::kTranscribe);
  controller.insertDictation("");  // nothing recognized
  assert(client.indicator == "未辨識到語音" && client.dictation.state == DictationView::kHidden);
  // Pressed again within kDictationUndo of going hands-free, the key cancels instead.
  client.steps.clear();
  tap += seconds(10);
  controller.dictationKey(true, tap);
  controller.dictationKey(false, tap + milliseconds(100));
  controller.dictationKey(true, tap + milliseconds(300));
  controller.dictationKey(false, tap + milliseconds(350));
  controller.dictationKey(true, tap + milliseconds(500));
  assert((client.steps == Steps{Step::kRecord, Step::kCancel, Step::kRecord, Step::kCancel}));
  controller.dictationKey(false, tap + milliseconds(550));
  // Another key or modifier while the key is held drops the recording: Alt+Control, Alt+F.
  client.steps.clear();
  tap += seconds(10);
  controller.dictationKey(true, tap);
  controller.handleOtherModifier();
  controller.dictationKey(false, tap + seconds(1));
  assert((client.steps == Steps{Step::kRecord, Step::kCancel}));
  controller.dictationKey(true, tap + seconds(2));
  KeyEvent altF = Press("f");
  altF.alt = true;
  controller.handleKey(altF);
  controller.dictationKey(false, tap + seconds(3));
  assert(client.steps.back() == Step::kCancel && client.dictation.state == DictationView::kHidden);
  // While recording: the bars rise with the voice; a microphone that hears nothing says so, and the
  // last seconds count down to the limit, which transcribes.
  client.steps.clear();
  tap += seconds(10);
  controller.dictationKey(true, tap);
  controller.dictationTick(0, tap + milliseconds(500));
  assert(client.dictation.label.empty() && client.dictation.bars[2] == 0);
  controller.dictationTick(0, tap + milliseconds(1600));
  assert(client.dictation.label == "未偵測到聲音");
  controller.dictationTick(0.1f, tap + milliseconds(1700));
  assert(client.dictation.label.empty() && client.dictation.bars[2] > 0.5f && client.dictation.bars[0] < client.dictation.bars[2]);
  float loud = client.dictation.bars[2];
  controller.dictationTick(0, tap + milliseconds(1730));
  assert(client.dictation.bars[2] > 0 && client.dictation.bars[2] < loud);  // falls slowly
  controller.dictationTick(0.1f, tap + seconds(51));
  assert(client.dictation.label == "0:09");
  controller.dictationTick(0.1f, tap + seconds(60));
  assert(client.steps.back() == Step::kTranscribe && client.dictation.state == DictationView::kTranscribing);
  controller.dictationKey(false, tap + seconds(61));  // released after the limit: nothing more
  assert(client.steps.size() == 2);
  // What was said waits while a composition is being typed, and follows it once committed, without its fillers.
  client.committed.clear();
  Type(controller, "rup ");
  std::string composed = client.marked;
  controller.insertDictation("嗯，今天天氣很好。");
  assert(client.committed.empty() && client.marked == composed && client.dictation.state == DictationView::kHidden);
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)));
  assert(client.committed == composed + "今天天氣很好。" && client.marked.empty());
  // Escape in a long hands-free recording asks for a second one.
  client.steps.clear();
  auto longAgo = std::chrono::steady_clock::now() - seconds(40);
  controller.dictationKey(true, longAgo - milliseconds(400));
  controller.dictationKey(false, longAgo - milliseconds(300));
  controller.dictationKey(true, longAgo);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && client.dictation.label == "再按一次 Esc 取消");
  assert(client.steps.back() == Step::kRecord);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && client.steps.back() == Step::kCancel);
  // No microphone, no model.
  client.microphone = false;
  controller.dictationKey(true, tap + seconds(100));
  assert(client.indicator == "無法使用麥克風" && client.dictation.state == DictationView::kHidden);
  controller.dictationKey(false, tap + seconds(101));
  client.microphone = true;
  controller.dictationUnavailable(true);
  assert(client.indicator == "語音模型載入中");
  controller.dictationUnavailable(false);
  assert(client.indicator == "未下載語音模型");
  {
    std::vector<float> silent(16000, 0.001f), voice(3200, 0.2f), recording;
    recording.insert(recording.end(), silent.begin(), silent.end());
    recording.insert(recording.end(), voice.begin(), voice.end());
    recording.insert(recording.end(), silent.begin(), silent.end());
    std::vector<float> trimmed = TrimSilence(recording, 16000);
    assert(trimmed.size() == 3200 + 3200 + 4800);  // 200 ms before, 300 ms after
    assert(TrimSilence(silent, 16000).empty() && TrimSilence({}, 16000).empty());
    assert(TrimSilence(voice, 16000).size() == voice.size());
  }
  EscapeAll(controller, client);
  settings.set(Setting::kDictation, 0);
  assert(CleanDictation("呃我想說，嗯嗯，明天見。") == "我想說，明天見。");
  assert(CleanDictation("我嗯想") == "我嗯想");  // only where a clause starts
  assert(CleanDictation("欸你好 ") == "你好");
  assert(CleanDictation("嗯。") == "嗯。");  // an answer
  assert(CleanDictation("").empty());
  {
    std::filesystem::path phrases = std::filesystem::temp_directory_path() / "projectkey-dictation-phrases.txt";
    std::ofstream(phrases) << "# 註解\n小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n\n大鍵\tㄉㄚˋ-ㄐㄧㄢˋ\n";
    Environment words;
    words.userPhrasesPath = phrases.string();
    assert((DictationWords(words) == std::vector<std::string>{"大鍵", "小鍵"}));
    std::filesystem::remove(phrases);
    assert(DictationWords(Environment{}).empty());
  }

  // Escape while transcribing cancels it: the text that arrives afterwards is not typed.
  env.dictation.phase = DictationState::kTranscribing;
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && env.dictation.phase == DictationState::kIdle);
  client.committed.clear();
  controller.insertDictation("遲到");
  assert(client.committed.empty() && client.marked.empty());

  // 簡體中文: the table OpenCC writes, and what goes to the app converted while the setting is on.
  {
    auto table = LoadSimplified((std::filesystem::path(__FILE__).parent_path() / "../../data/TSCharacters.txt").string());
    assert(table && table->size() > 3000 && table->at(U'們') == U'们' && !table->count(U'我'));
    assert(ToSimplified(*table, "我們的頭髮。") == "我们的头发。" && ToSimplified(*table, "").empty());
    assert(!LoadSimplified("/nonexistent/TSCharacters.txt"));
    env.simplified = table;
  }
  client.committed.clear();
  env.dictation.phase = DictationState::kTranscribing;  // as after Controller::transcribeDictation
  controller.insertDictation("我們");
  assert(client.committed == "我們");  // off by default
  // While off, the switch does nothing and the badge names no script.
  client.indicator.clear();
  controller.toggleSimplified();
  assert(!settings.stored(Setting::kTraditional) && client.indicator.empty());
  controller.showMode();
  assert(client.indicator == "ㄅ半");
  settings.set(Setting::kSimplified, 1);
  controller.showMode();
  assert(client.indicator == "ㄅ半簡");
  client.committed.clear();
  env.dictation.phase = DictationState::kTranscribing;  // as after Controller::transcribeDictation
  controller.insertDictation("我們");
  assert(client.committed == "我们");
  Type(controller, "rup ");
  for (const std::string& cell : client.panel.rows[0]) assert(cell == ToSimplified(*env.simplified, cell));
  EscapeAll(controller, client);
  controller.toggleSimplified();
  assert(settings.flag(Setting::kTraditional) && client.indicator == "ㄅ半繁");
  client.committed.clear();
  env.dictation.phase = DictationState::kTranscribing;  // as after Controller::transcribeDictation
  controller.insertDictation("我們");
  assert(client.committed == "我們");
  controller.toggleSimplified();
  assert(!settings.flag(Setting::kTraditional) && client.indicator == "ㄅ半簡");
  settings.set(Setting::kSimplified, 0);
  client.committed.clear();
  controller.toggleFullWidth();
  assert(env.fullWidth && client.indicator == "ㄅ全");
  controller.toggleFullWidth();
  assert(!env.fullWidth);

  // Zhuyin typed in English mode: Tab turns the whole syllables at
  // the end (ji3cl3, 我好) into a composition and leaves the English alone.
  TapShift(controller);
  for (std::string key : {"h", "e", "l", "l", "o", " ", "j", "i", "3", "c", "l", "3"}) {
    assert(!controller.handleKey(key == " " ? Special(ProjectKey::Key::kSpace) : Press(key)));
    client.committed += key;  // what the app does with a key passed through
    // No preview for plain English; with a tone key in it, the preview shows the result and Tab.
    if (key == "o") assert(!client.panelVisible);
  }
  assert(client.panelVisible && client.panel.keyHint == "Tab");
  assert(Joined(client.panel.segments) == "我好" && client.panel.replacedText == "ji3cl3");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(HasSuffix(client.committed, "hello ") && client.marked == "我好");
  assert(!client.panelVisible || client.panel.replacedText.empty());
  assert(controller.handleKey(Press("r")));  // back in 中
  // Keys go by their key caps: AZERTY's " key types " (no tone), and with Shift 3, the tone.
  EscapeAll(controller, client);
  TapShift(controller);
  for (std::string key : {"j", "i", "\""}) {
    assert(!controller.handleKey(Press(key)));
    client.committed += key;
  }
  assert(!client.panelVisible || client.panel.replacedText.empty());
  for (std::string key : {"j", "i", "3"}) {
    KeyEvent event = Press(key);
    event.shift = key == "3";
    assert(!controller.handleKey(event));
    client.committed += key;
  }
  assert(client.panelVisible && client.panel.replacedText == "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && client.marked == "我" && !Contains(client.committed, "ji3"));

  // The reverse: English typed in 中 shows what Tab turns it into,
  // and Tab puts the English in place of the composition and switches to 英.
  EscapeAll(controller, client);
  Type(controller, "hello");
  assert(client.panelVisible && client.panel.keyHint == "Tab");
  assert(client.panel.segments[0] == "hello" && client.panel.replacedText == client.marked);
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(HasSuffix(client.committed, "hello") && client.marked.empty());
  assert(!controller.handleKey(Press("r")));  // now in 英
  // A lone Shift only switches: the English stays.
  for (std::string key : {"j", "i", "3"}) controller.handleKey(Press(key)), client.committed += key;
  TapShift(controller);
  assert(HasSuffix(client.committed, "ji3") && client.marked.empty() && !controller.englishMode());
  EscapeAll(controller, client);
  // Turned off in settings: no preview, and Tab sends the sentence as usual.
  settings.set(Setting::kZhuyinToEnglish, 0);
  Type(controller, "hello");
  assert(!client.panelVisible || client.panel.replacedText.empty());
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && client.marked.empty());
  EscapeAll(controller, client);
  settings.remove(Setting::kZhuyinToEnglish);
  // A capital typed with Shift begins the word: H then "ello" is Hello, and Tab adds the rest.
  assert(!controller.handleKey(Shifted("H")));
  client.committed += "H";  // what the app does with a key passed through
  Type(controller, "ello");
  assert(client.panelVisible && client.panel.segments[0] == "Hello");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(HasSuffix(client.committed, "Hello") && !HasSuffix(client.committed, "HHello") && client.marked.empty());
  TapShift(controller);  // back to 中
  // English after words with a tone: Tab sends the words (ㄋㄧˇ's) and the English.
  Type(controller, "su3hello");
  std::string withWords = client.panelVisible ? client.panel.segments[0] : "";
  assert(HasSuffix(withWords, "hello") && withWords != "hello" && client.panel.replacedText == client.marked);
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(HasSuffix(client.committed, withWords) && client.marked.empty() && controller.englishMode());
  TapShift(controller);
  // Real Zhuyin is left alone, even when it spells something: "su " is ㄋㄧ as well as "su".
  Type(controller, "su ");
  assert(!client.panelVisible || client.panel.replacedText.empty());
  EscapeAll(controller, client);

  // The English must still be right before the caret: if the app moved it, Tab is a Tab.
  TapShift(controller);
  for (std::string key : {"c", "l", "3"}) controller.handleKey(Press(key));  // passed through, but the app typed elsewhere
  assert(!controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(client.marked.empty() && controller.englishMode());
  // After plain words that only spell syllables without a tone key ("su "), Tab is a Tab too.
  for (std::string key : {"s", "u", " "}) controller.handleKey(key == " " ? Special(ProjectKey::Key::kSpace) : Press(key)), client.committed += key;
  assert(!controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(client.marked.empty() && controller.englishMode());
  TapShift(controller);

  // Keys a Shift ended by committing are not behind the next composition: "hello" in 中,
  // Shift, ji3 and Tab in 英 make 我, with no offer to turn it into "hello", and the next
  // Tab sends 我 instead of typing it.
  Type(controller, "hello");
  TapShift(controller);
  assert(controller.englishMode() && client.marked.empty());
  for (std::string key : {"j", "i", "3"}) controller.handleKey(Press(key)), client.committed += key;
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(client.marked == "我" && (!client.panelVisible || client.panel.replacedText.empty()));
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(client.marked.empty() && HasSuffix(client.committed, "我") && !controller.englishMode());
  EscapeAll(controller, client);

  // Off by default, Caps Lock leaves 中/英 alone.
  controller.handleCapsLock();
  assert(!controller.englishMode());
  // A lock left on does not turn 中 into English: the layout's capital is still the Zhuyin key.
  assert(controller.handleKey(Caps("R")) && controller.isTypingSyllable());
  EscapeAll(controller, client);
  // With its setting on, Caps Lock switches 中/英 on each press; the lock it leaves on does
  // not capitalize.
  settings.set(Setting::kCapsLockToggle, 1);
  controller.handleCapsLock();
  size_t beforeCaps = client.committed.size();
  assert(controller.handleKey(Caps("R")));
  assert(HasSuffix(client.committed, "r") && client.committed.size() == beforeCaps + 1);
  assert(!controller.handleKey(Caps("R", true)));
  controller.handleCapsLock();
  assert(controller.handleKey(Press("r")) && !client.marked.empty());  // back in 中
  EscapeAll(controller, client);
  // Back in 中 with the lock on (after Shift switched), letters are still Zhuyin keys.
  controller.handleCapsLock();
  TapShift(controller);
  assert(controller.handleKey(Caps("R")) && controller.isTypingSyllable());
  EscapeAll(controller, client);
  controller.handleCapsLock();
  TapShift(controller);  // leave it in 中
  assert(!controller.englishMode());
  // With 英文模式 off, neither switch nor the menu's toggle leaves 中.
  settings.set(Setting::kEnglishMode, 0);
  TapShift(controller);
  controller.handleCapsLock();
  controller.toggleMode();
  assert(!controller.englishMode());
  assert(controller.handleKey(Caps("R")) && controller.isTypingSyllable());  // 中 still: the lock types Zhuyin
  assert(controller.handleKey(Press("r")) && controller.isTypingSyllable());
  EscapeAll(controller, client);
  settings.remove(Setting::kEnglishMode);

  // 日, where japanese.txt is beside the dictionary (tools/bigram-trainer/japanese.py): the switch goes
  // 中, 英, 日, and romaji types kana that the lexicon's words take the place of.
  env.japanesePath = (std::filesystem::path(argv[1]).parent_path() / "japanese.txt").string();
  if (std::filesystem::exists(env.japanesePath)) {
    settings.set(Setting::kJapanese, 1);
    TapShift(controller);
    TapShift(controller);
    assert(!controller.englishMode() && client.indicator == "あ半" && ProjectKey::ModeGlyphOf("あ半")->glyph == "あ");
    Type(controller, "k");
    assert(client.marked == "k");  // open letters show as they are
    Type(controller, "anji");
    assert(client.marked == "感じ" || client.marked == "漢字");  // a word of the lexicon, whichever the counts favour
    EscapeAll(controller, client);
    auto typed = [&](const std::string& keys) {
      Type(controller, keys);
      controller.handleKey(Special(ProjectKey::Key::kReturn));
      return std::exchange(client.committed, "");
    };
    client.committed.clear();
    // っ from a doubled consonant, ん before a consonant, at the end and as nn, ー, and a spelling that waits (chu, chuu).
    assert(typed("kitte") == "切手" && typed("konnnichiha") == "こんにちは" && typed("nihon") == "日本");
    assert(typed("ra-menn") == "ラーメン" && typed("chuugoku") == "中国" && typed("watashihagakuseidesu.") == "私は学生です。");
    settings.set(Setting::kJapanese, 2);  // the same in Zhuyin, on 大千's keys: ㄨㄚ ㄊㄚ ㄒㄧ, ㄎㄧ ㄊ ㄊㄝ, ㄌㄚ ㄦ ㄇㄝ ㄣ, ㄋㄧ ㄏㄛ ㄣ
    assert(typed("j8w8vu") == "私" && typed("duww,") == "切手" && typed("x8-a,p") == "ラーメン" && typed("sucip") == "日本");
    settings.set(Setting::kJapanese, 1);
    Type(controller, "kaky");  // two letters open, each as itself
    assert(client.marked == "かky");
    controller.handleKey(Special(ProjectKey::Key::kBackspace));
    assert(client.marked == "かk");
    controller.handleKey(Special(ProjectKey::Key::kBackspace));  // the open letter, then the kana
    assert(client.marked == "か");
    controller.handleKey(Special(ProjectKey::Key::kBackspace));
    assert(client.marked.empty());
    Type(controller, "kanji ");  // Space opens the candidates
    assert(client.panelVisible && Contains(Joined(client.panel.rows[0]), "漢字"));
    assert(std::count(controller.candidates().begin(), controller.candidates().end(), "カンジ") == 1);  // the reading itself, too
    EscapeAll(controller, client);
    TapShift(controller);  // back to 中, where the keys are Zhuyin's again
    assert(client.indicator == "ㄅ半" && controller.handleKey(Press("r")) && controller.isTypingSyllable());
    EscapeAll(controller, client);
    // After typing, Shift goes back to the mode typed in before, not on to the next.
    TapShift(controller);
    assert(client.indicator == "あ半");
    Type(controller, "ka");
    EscapeAll(controller, client);
    TapShift(controller);
    assert(client.indicator == "ㄅ半");
    // Taps with no key between go on: to the mode left, then round to where they started.
    TapShift(controller);
    assert(client.indicator == "Ａ半");
    TapShift(controller);
    assert(client.indicator == "あ半");
    TapShift(controller);
    assert(client.indicator == "ㄅ半");
    // 中 to 英, typing English, and Shift is back in 中.
    Type(controller, "r");
    EscapeAll(controller, client);
    TapShift(controller);
    TapShift(controller);
    assert(client.indicator == "Ａ半");
    for (std::string key : {"h", "i"}) controller.handleKey(Press(key));  // the app types them
    TapShift(controller);
    assert(client.indicator == "ㄅ半");
    // Caps Lock switches between 英 and the other mode, 中 or 日; Shift then goes back to where they typed.
    controller.handleCapsLock();
    assert(client.indicator == "Ａ半");
    controller.handleCapsLock();
    assert(client.indicator == "ㄅ半");
    TapShift(controller);
    assert(client.indicator == "Ａ半");
    TapShift(controller);
    assert(client.indicator == "あ半");
    Type(controller, "ka");
    EscapeAll(controller, client);
    controller.handleCapsLock();
    assert(client.indicator == "Ａ半");
    controller.handleCapsLock();
    assert(client.indicator == "あ半");
    controller.handleCapsLock();
    TapShift(controller);  // the Caps Lock switch was not typed in: back to 日
    assert(client.indicator == "あ半");
    TapShift(controller);
    // 英 reached through 日 without typing there: Caps Lock goes back to 中, where they typed.
    Type(controller, "r");
    EscapeAll(controller, client);
    TapShift(controller);
    TapShift(controller);
    assert(client.indicator == "Ａ半");
    controller.handleCapsLock();
    assert(client.indicator == "ㄅ半");
    // Without the Shift switch, Caps Lock is the only way to 日: 中, 英, 日 in turn.
    settings.set(Setting::kShiftToggle, 0);
    controller.handleCapsLock();
    assert(client.indicator == "Ａ半");
    controller.handleCapsLock();
    assert(client.indicator == "あ半");
    controller.handleCapsLock();
    assert(client.indicator == "ㄅ半");
    settings.remove(Setting::kShiftToggle);

    // Tab among 中, 英 and 日: what was typed in one mode, taken as the keys of another.
    auto toMode = [&](const std::string& label) {
      for (int i = 0; i < 3 && client.indicator != label; i++) TapShift(controller);
      assert(client.indicator == label);
    };
    auto passThrough = [&](const std::string& keys) {  // 英: the app types them
      for (char c : keys) {
        controller.handleKey(c == ' ' ? Special(ProjectKey::Key::kSpace) : Press(std::string(1, c)));
        client.committed += c;
      }
    };
    client.committed.clear();
    // 英 to 日: romaji of 日's words, no English one, takes 日's place before the caret.
    toMode("Ａ半");
    passThrough("hello ");
    assert(!client.panelVisible || client.panel.keyHint.empty());  // English stays
    passThrough("kitte");
    assert(client.panel.keyHint == "Tab" && client.panel.replacedText == "kitte" && Joined(client.panel.segments) == "切手");
    assert(controller.willHandleTab(false) && !controller.willHandleTab(true));
    assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
    assert(client.committed == "hello " && client.marked == "切手" && client.indicator == "あ半");
    EscapeAll(controller, client);
    // 日 to 英: letters of an English word that are no 日 words.
    client.committed.clear();
    Type(controller, "hello");
    assert(client.panel.keyHint == "Tab" && client.panel.segments[0] == "hello");
    assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
    assert(client.committed == "hello" && client.marked.empty() && client.indicator == "Ａ半");
    // 中 to 日: romaji of 日's words that are no Zhuyin syllables.
    client.committed.clear();
    toMode("ㄅ半");
    Type(controller, "kitte");
    assert(client.panel.keyHint == "Tab" && client.panel.segments[0] == "切手");
    assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
    assert(client.committed.empty() && client.marked == "切手" && client.indicator == "あ半");
    assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && client.committed == "切手");  // then Tab sends it
    // 日 to 中: 日 keeps the tone keys that end Zhuyin syllables, and Tab makes them 中.
    client.committed.clear();
    Type(controller, "su3cl3");
    std::string preview = client.panel.segments[0];  // 你好, or 祢 as chosen above
    assert(client.panel.keyHint == "Tab" && HasSuffix(preview, "好"));
    assert(controller.handleKey(Special(ProjectKey::Key::kTab)));
    assert(client.committed.empty() && client.marked == preview && client.indicator == "ㄅ半");
    EscapeAll(controller, client);
    // No offer: Zhuyin typed in 中, 日 that is a word, romaji in 英 that is English or no word.
    Type(controller, "su3");
    assert(client.panel.keyHint != "Tab" || client.panel.replacedText.empty());
    EscapeAll(controller, client);
    toMode("あ半");
    Type(controller, "kanji");
    assert(client.panel.replacedText.empty());
    EscapeAll(controller, client);
    toMode("Ａ半");
    passThrough(" hello zzkk");
    assert(!controller.willHandleTab(false));
    client.committed += " X";  // a letter the run doesn't hold, as Shift cuts the O of Osaka
    passThrough("kitte");
    assert(!controller.willHandleTab(false) && (!client.panelVisible || client.panel.keyHint.empty()));
    client.committed.clear();
    toMode("ㄅ半");
    settings.remove(Setting::kJapanese);
    client.committed.clear();
  }

  // Turning 英文模式 off while already in 英 immediately resets the mode and badge to ㄅ,
  // including when showing mode, toggling full-width/simplified, or switching apps under kModePerApp.
  TapShift(controller);
  assert(controller.englishMode() && client.indicator == "Ａ半");
  settings.set(Setting::kEnglishMode, 0);
  assert(!controller.englishMode() && ProjectKey::ModeLabel(env) == "ㄅ半");
  assert(ProjectKey::ModeGlyphOf("ㄅ半")->glyph == "繁" && !ProjectKey::ModeGlyphOf("ㄅ半")->fullWidth);
  assert(ProjectKey::ModeGlyphOf("Ａ全簡")->glyph == "A" && ProjectKey::ModeGlyphOf("Ａ全簡")->fullWidth);
  assert(ProjectKey::ModeGlyphOf("拼半簡")->glyph == "簡");
  assert(!ProjectKey::ModeGlyphOf("無法使用麥克風") && !ProjectKey::ModeGlyphOf("錄音中"));
  controller.showMode();
  assert(!controller.englishMode() && client.indicator == "ㄅ半");
  controller.toggleFullWidth();
  assert(!controller.englishMode() && client.indicator == "ㄅ全");
  controller.toggleFullWidth();
  assert(!controller.englishMode() && client.indicator == "ㄅ半");
  settings.set(Setting::kSimplified, 1);
  controller.toggleSimplified();
  assert(!controller.englishMode() && client.indicator == "ㄅ半繁");
  settings.remove(Setting::kSimplified);
  settings.remove(Setting::kTraditional);
  settings.remove(Setting::kEnglishMode);
  {
    settings.set(Setting::kModePerApp, 1);
    FakeClient otherClient;
    Controller other(env, otherClient);
    controller.setApp("com.example.english");
    other.setApp("com.example.chinese");
    controller.showMode();
    TapShift(controller);
    assert(controller.englishMode() && client.indicator == "Ａ半");
    other.showMode();
    assert(!other.englishMode() && otherClient.indicator == "ㄅ半");
    settings.set(Setting::kEnglishMode, 0);
    controller.showMode();
    assert(!controller.englishMode() && client.indicator == "ㄅ半");
    settings.remove(Setting::kEnglishMode);
    settings.remove(Setting::kModePerApp);
    controller.showMode();
    controller.setApp({});
  }
  // With 英文模式 off, 注音轉英文 (Tab) converts the word without switching to 英 or showing Ａ.
  settings.set(Setting::kEnglishMode, 0);
  client.indicator.clear();
  assert(!controller.willHandleTab(false) && !controller.willHandleTab(true));
  Type(controller, "hello");
  assert(controller.willHandleTab(false) && controller.willHandleTab(true));
  assert(controller.handleKey(Special(Key::kTab)));
  assert(!controller.willHandleTab(false) && !controller.willHandleTab(true));
  assert(HasSuffix(client.committed, "hello") && !controller.englishMode() && client.indicator.empty());
  assert(controller.handleKey(Press("r")) && controller.isTypingSyllable());
  assert(controller.willHandleTab(false) && controller.willHandleTab(true));
  EscapeAll(controller, client);
  settings.remove(Setting::kEnglishMode);
  // willHandleTab in 英 mode: true only for plain Tab when Zhuyin with a tone is pending and enabled.
  TapShift(controller);
  assert(controller.englishMode() && client.indicator == "Ａ半");
  assert(!controller.willHandleTab(false) && !controller.willHandleTab(true));
  for (char c : std::string("hello")) {
    assert(!controller.handleKey(Press(std::string(1, c))));
    client.committed.push_back(c);
  }
  assert(!controller.willHandleTab(false) && !controller.willHandleTab(true));
  for (char c : std::string(" ji3")) {
    assert(!controller.handleKey(Press(std::string(1, c))));
    client.committed.push_back(c);
  }
  assert(controller.willHandleTab(false) && !controller.willHandleTab(true));
  settings.set(Setting::kEnglishToZhuyin, 0);
  assert(!controller.willHandleTab(false));
  settings.remove(Setting::kEnglishToZhuyin);
  // If textBeforeCaret() does not match the typed Zhuyin (e.g. terminal/non-replaceable client),
  // willHandleTab stays false in 英 mode.
  std::string savedCommitted = client.committed;
  assert(!controller.handleKey(Special(Key::kReturn)));
  client.committed = "other";
  for (char c : std::string("ji3")) assert(!controller.handleKey(Press(std::string(1, c))));
  assert(!controller.willHandleTab(false));
  // With matching text before the caret, willHandleTab is true; Tab converts to composing and Escape clears it.
  assert(!controller.handleKey(Special(Key::kReturn)));
  client.committed = savedCommitted + " ";
  for (char c : std::string("ji3")) {
    assert(!controller.handleKey(Press(std::string(1, c))));
    client.committed.push_back(c);
  }
  assert(controller.willHandleTab(false));
  assert(controller.handleKey(Special(Key::kTab)));
  assert(!controller.englishMode() && client.marked == "我");
  assert(controller.willHandleTab(false));
  EscapeAll(controller, client);
  assert(!controller.willHandleTab(false));
  client.committed = savedCommitted;
  TapShift(controller);
  assert(controller.englishMode());
  TapShift(controller);
  assert(!controller.englishMode() && client.indicator == "ㄅ半");
  settings.remove(Setting::kCapsLockToggle);

  // Losing focus commits; the app ending the composition drops it.
  Type(controller, "rup ");
  controller.deactivate();
  assert(client.marked.empty() && !controller.isComposing());
  Type(controller, "rup ");
  controller.reset();
  assert(!controller.isComposing());

  // What the user typed: a commit teaches env.personal while choices are remembered, and
  // clearing the choices forgets it too.
  env.personal = std::make_shared<PersonalModel>();
  client.marked.clear();  // reset() above left the app's marked text to the app
  Type(controller, "ji3ap7");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && !env.personal->empty());
  ClearChoices(env);
  assert(env.personal->empty());
  // A controller without personal neither learns nor ranks by it.
  {
    FakeClient sandboxed;
    Controller other(env, sandboxed, false);
    Type(other, "ji3ap7");
    assert(other.handleKey(Special(ProjectKey::Key::kReturn)) && env.personal->empty());
  }
  settings.set(Setting::kRememberChoices, 0);
  Type(controller, "ji3ap7");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && env.personal->empty());
  settings.remove(Setting::kRememberChoices);

  // 簡拼 off, the default: Zhuyin keys edit the open syllable until it is a whole one, and then
  // chain without tones; a lone symbol stands for no syllable.
  settings.remove(Setting::kAbbreviated);
  Type(controller, "ja");  // ㄨ is a whole syllable (無, 五...), so ㄇ starts the next; never 我ㄇ
  assert(HasSuffix(client.marked, "ㄇ") && !Contains(client.marked, "我"));
  EscapeAll(controller, client);
  Type(controller, "1q");  // ㄅ then ㄆ is ㄆ
  assert(client.marked == "ㄆ");
  EscapeAll(controller, client);
  Type(controller, "su");  // no guess row for the open syllable, which would come and go with each key
  assert(client.marked == "ㄋㄧ" && !client.panelVisible);
  Type(controller, "c");  // ㄋㄧ is whole, so ㄏ starts the next syllable
  assert(HasSuffix(client.marked, "ㄏ") && Utf16Length(client.marked) == 2);
  EscapeAll(controller, client);
  // ㄖㄣㄨㄟ without tones: Tab sends a word for each, ㄨㄟ last too.
  Type(controller, "bpjo");
  assert(HasSuffix(client.marked, "ㄨㄟ") && controller.handleKey(Special(ProjectKey::Key::kTab)));
  assert(client.marked.empty() && !Contains(client.committed.substr(client.committed.size() - 6), "ㄨ"));
  // Enter 鍵: Enter sends ㄨㄟ as its Zhuyin (0), or a word for it as Tab does (1), which then shows
  // as it is typed: what Enter sends.
  client.committed.clear();
  Type(controller, "bpjo");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && HasSuffix(client.committed, "ㄨㄟ"));
  settings.set(Setting::kReturnAction, 1);
  client.committed.clear();
  Type(controller, "bpjo");
  assert(!Contains(client.marked, "ㄨ"));
  std::string shownBeforeReturn = client.marked;
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.marked.empty());
  assert(!client.committed.empty() && client.committed == shownBeforeReturn);
  client.committed.clear();
  Type(controller, "su3cl");  // ㄋㄧˇ ㄏㄠ
  assert(client.marked == "你好");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.committed == "你好");
  Type(controller, "su3c");  // without 簡拼, ㄏ alone is no syllable yet
  assert(client.marked == "你ㄏ");
  EscapeAll(controller, client);
  settings.remove(Setting::kReturnAction);
  // Once a syllable ends, the panel shows its word and stays while the next one is typed.
  Type(controller, "su3c");
  assert(client.marked == "你ㄏ" && client.panelVisible && client.panel.rows[0][0] == "你");
  EscapeAll(controller, client);
  // A key in the place a whole syllable ends in replaces what is there, as in an ordinary Zhuyin
  // input method; with 省略聲調, it starts the next syllable.
  Type(controller, "suj");  // ㄋㄧ then ㄨ
  assert(client.marked == "ㄋㄨ");
  EscapeAll(controller, client);
  Type(controller, "g2");  // ㄕ then ㄉ
  assert(client.marked == "ㄉ");
  EscapeAll(controller, client);
  settings.set(Setting::kOmitTones, 1);
  Type(controller, "suj");
  assert(HasSuffix(client.marked, "ㄨ") && Utf16Length(client.marked) == 2 && client.marked != "ㄋㄨ");
  EscapeAll(controller, client);
  Type(controller, "g2");
  assert(HasSuffix(client.marked, "ㄉ") && Utf16Length(client.marked) == 2);
  EscapeAll(controller, client);
  settings.remove(Setting::kOmitTones);
  settings.set(Setting::kAbbreviated, 1);
  Type(controller, "ja");
  assert(client.marked == "我ㄇ");
  EscapeAll(controller, client);
  // A tone ends the syllable but not the panel: it shows the word just typed, without
  // digits, rather than fading out until the next key. Arrows put it away.
  Type(controller, "ji3");
  assert(client.marked == "我" && client.panelVisible && client.panel.rows[0][0] == "我" && client.panel.selectedRow == -1);
  // Folded as when choosing: more rows of words behind it show as the page label (a chevron).
  std::string typingPage = client.panel.pageLabel;
  assert(!typingPage.empty() && !client.panel.expanded);
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && client.panel.pageLabel == typingPage);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  Type(controller, "ap7");
  assert(client.marked == "我們" && client.panelVisible && client.panel.rows[0][0] == "我們");
  controller.handleKey(Special(ProjectKey::Key::kLeft));
  assert(!client.panelVisible || client.panel.rows.empty());
  EscapeAll(controller, client);
  // When set, the keypad's 1-6 pick from the row shown while typing, and typing goes on;
  // on the main row they are Zhuyin keys (2 is ㄉ), and when not picking, the keypad types
  // digits and operators directly instead of Zhuyin or punctuation.
  auto Numpad = [](std::string characters) {
    KeyEvent event = Press(std::move(characters));
    event.numpad = true;
    return event;
  };
  KeyEvent keypad = Numpad("2");
  settings.set(Setting::kKeypadPicks, 1);
  Type(controller, "su3");
  std::vector<std::string> firstRow = client.panel.rows[0];
  std::string picked = firstRow[1];
  assert(picked != "你" && client.panel.selection == 0 && controller.handleKey(keypad));
  // Picking candidate 2 keeps the typing row's order instead of swapping 1 and 2,
  // and slides the highlight box to index 1.
  assert(client.marked == picked && client.panelVisible && client.panel.selectedRow == -1);
  assert(client.panel.rows[0] == firstRow && client.panel.selection == 1);
  // Pressing numpad 1 picks the original candidate 1 back and slides the box back to 0;
  // pressing numpad 2 again re-selects candidate 2, and opening choosing keeps the same order.
  assert(controller.handleKey(Numpad("1")));
  assert(client.marked == firstRow[0] && client.panel.rows[0] == firstRow && client.panel.selection == 0);
  assert(controller.handleKey(keypad));
  assert(client.marked == picked && client.panel.rows[0] == firstRow && client.panel.selection == 1);
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(client.panel.selectedRow == 0 && client.panel.selection == 1 && client.panel.rows[0] == firstRow);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));
  assert(client.marked == picked && (!client.panelVisible || client.panel.selectedRow == -1));
  Type(controller, "2");
  assert(client.marked == picked + "ㄉ");
  EscapeAll(controller, client);
  // With KeypadPicks off, numpad 2 commits and types "2" instead of ㄉ.
  settings.set(Setting::kKeypadPicks, 0);
  Type(controller, "su3");
  before = client.committed.size();
  assert(controller.handleKey(keypad) && client.marked.empty());
  assert(client.committed.substr(before) == picked + "2");  // the choice above is remembered
  // Idle in Chinese mode: numpad digits and operators pass through in half-width, or type full-width.
  for (std::string key : {"0", "1", "2", "3", "5", "8", "9", "+", "-", "*", "/", "."}) {
    assert(!controller.handleKey(Numpad(key)) && client.marked.empty());
  }
  controller.toggleFullWidth();
  before = client.committed.size();
  assert(controller.handleKey(Numpad("1")) && controller.handleKey(Numpad("-")) && controller.handleKey(Numpad(".")));
  assert(client.committed.substr(before) == "１－．" && client.marked.empty());
  controller.toggleFullWidth();
  // With KeypadPicks on: keys outside the typing row (0, operators), or without a typing row, commit and type themselves.
  settings.set(Setting::kKeypadPicks, 1);
  Type(controller, "su3");
  before = client.committed.size();
  assert(controller.handleKey(Numpad("0")) && client.marked.empty());
  assert(client.committed.substr(before) == picked + "0");
  Type(controller, "su3");
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)));
  before = client.committed.size();
  assert(controller.handleKey(Numpad("2")) && client.marked.empty());
  assert(client.committed.substr(before) == picked + "2");
  // While choosing, numpad 0 leaves choosing, commits, and types "0" instead of ㄢ.
  Type(controller, "su3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  before = client.committed.size();
  assert(controller.handleKey(Numpad("0")) && client.marked.empty());
  assert(client.committed.substr(before) == picked + "0");
  // When the app types unhandled keys (macOS / Linux), numpad commits and returns false so the app types it.
  env.appTypesUnhandledKeys = true;
  Type(controller, "su3");
  before = client.committed.size();
  assert(!controller.handleKey(Numpad("-")) && client.marked.empty());
  assert(client.committed.substr(before) == picked);
  env.appTypesUnhandledKeys = false;
  // In Pinyin mode, numpad digits type numbers instead of tone keys.
  settings.set(Setting::kKeyboardLayout, 5);
  assert(!controller.handleKey(Numpad("3")) && client.marked.empty());
  settings.set(Setting::kKeypadPicks, 0);
  Type(controller, "ni");
  assert(controller.isTypingSyllable());
  before = client.committed.size();
  assert(controller.handleKey(Numpad("3")) && client.marked.empty() && !controller.isTypingSyllable());
  assert(HasSuffix(client.committed.substr(before), "3"));
  // The open composition is committed as the Space key would commit it (the sentence, not the letters shown), then the digit.
  before = client.committed.size();
  Type(controller, "ni3 ");
  std::string sentence = client.committed.substr(before);
  Type(controller, "ni3");
  before = client.committed.size();
  assert(controller.handleKey(Numpad("1")) && client.marked.empty());
  assert(client.committed.substr(before) == sentence + "1");
  settings.set(Setting::kKeyboardLayout, 0);

  // Choosing the word before the cursor, as macOS does, the shorter candidates end at the cursor:
  // 打字 offers 自 for its ㄗˋ, which replaces that syllable alone.
  settings.set(Setting::kCandidatePosition, 1);
  Type(controller, "283y4");
  assert(client.marked == "打字" && controller.handleKey(Special(ProjectKey::Key::kDown)));
  const std::vector<std::string>& endings = controller.candidates();
  auto self = std::find(endings.begin(), endings.end(), "自");
  assert(self != endings.end() && std::find(endings.begin(), endings.end(), "打") == endings.end());
  controller.choose(static_cast<int>(self - endings.begin()));
  assert(HasSuffix(client.marked, "自") && Utf16Length(client.marked) == 2);
  EscapeAll(controller, client);
  // With the cursor inside the word, the word before it is the part before the cursor: 今 of 今|天.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)) && controller.handleKey(Special(ProjectKey::Key::kDown)));
  const std::vector<std::string>& firsts = controller.candidates();
  auto gold = std::find(firsts.begin(), firsts.end(), "金");
  assert(gold != firsts.end() && std::find(firsts.begin(), firsts.end(), "今天") == firsts.end());
  controller.choose(static_cast<int>(gold - firsts.begin()));
  assert(client.marked == "金天");
  EscapeAll(controller, client);
  // Words in other tones than were typed are offered too: 偽造 for ㄨㄟˇ ㄗㄠˋ, after the
  // engine's chosen word which stays #1 (and highlighted at index 0 both while typing and choosing).
  Type(controller, "jo3yl4");
  assert(client.marked != "偽造");
  assert(client.panelVisible && !client.panel.rows.empty() && client.panel.selection == 0 &&
         HasSuffix(client.marked, client.panel.rows[0][0]));
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  const std::vector<std::string>& tones = controller.candidates();
  auto forged = std::find(tones.begin(), tones.end(), "偽造");
  assert(client.panel.selection == 0 && HasSuffix(client.marked, tones[0]) && forged != tones.end() && forged > tones.begin());
  controller.choose(static_cast<int>(forged - tones.begin()));
  assert(client.marked == "偽造");
  EscapeAll(controller, client);
  settings.remove(Setting::kCandidatePosition);

  // Tab sends the sentence as the proof row has it, which ends in the Tab keycap: 你好 for 你ㄏㄠ.
  settings.set(Setting::kAbbreviated, 1);
  settings.set(Setting::kProofPreview, 0);  // always show the proof row
  Type(controller, "sucl");
  assert(client.marked == "你ㄏㄠ" && client.panel.showsProof && client.panel.keyHint == "Tab");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && HasSuffix(client.committed, "你好") && client.marked.empty());
  // While Tab offers English, in a window of its own, Shift+Tab sends the sentence.
  env.hintWindow = true;
  Type(controller, "ja");
  assert(client.hint && client.panel.keyHint == "Shift+Tab");
  KeyEvent shiftTab = Special(ProjectKey::Key::kTab);
  shiftTab.shift = true;
  assert(controller.handleKey(shiftTab) && HasSuffix(client.committed, "我們") && client.marked.empty());
  env.hintWindow = false;
  settings.remove(Setting::kProofPreview);

  // A downloaded release newer than the bundled models replaces them on the next composition;
  // older releases go, a download in progress stays, and a release without data.txt is refused.
  {
    namespace fs = std::filesystem;
    fs::path root = fs::temp_directory_path() / "ControllerTest-models";
    fs::remove_all(root);
    auto release = [&](const fs::path& dir, const char* version, bool data) {
      fs::create_directories(dir);
      if (data) fs::copy_file(argv[1], dir / "data.txt");
      std::ofstream(dir / "models-version.txt") << version << "\n";
    };
    fs::path bundled = root / "bundled", downloaded = root / "downloaded";
    release(bundled, "2026-01-01", true);
    // Not in releases: the bundled one always serves.
    fs::copy_file(fs::path(argv[1]).parent_path() / "associated-phrases-v2.txt", bundled / "associated-phrases-v2.txt");
    release(downloaded / "2025-12-01", "2025-12-01", true);
    release(downloaded / "2026-03-01.partial", "2026-03-01", true);
    release(downloaded / "2026-04-01", "2026-04-01", false);
    unsigned loads = env.models;
    std::shared_ptr<Lexicon> before = env.lm;
    assert(!UseNewestModels(env, bundled.string(), downloaded.string()));
    assert(env.lm == before && env.models == loads);
    Environment starting;  // at start, with nothing to keep, the bundled models serve instead
    assert(UseNewestModels(starting, bundled.string(), downloaded.string()) && starting.lm && starting.lm->isDataModelLoaded());
    fs::remove_all(downloaded / "2026-04-01");
    release(downloaded / "2026-02-01", "2026-02-01", true);
    assert(ModelsDirectory(bundled, downloaded) == downloaded / "2026-02-01");
    assert(NewestDownload(downloaded) == downloaded / "2026-02-01");
    assert(NewestDownload(root / "none").empty());
    // The retired advanced model folder beside downloaded models is removed automatically.
    fs::create_directories(root / "advanced" / "2026-01-01");
    std::ofstream(root / "advanced" / "2026-01-01" / "advanced.gguf") << "retired";
    assert(UseNewestModels(env, bundled.string(), downloaded.string()));
    assert(!fs::exists(root / "advanced"));
    assert(env.lm != before && env.models == loads + 1 && env.lm->isAssociatedPhrasesV2Loaded());
    // The new lexicon has the dates and times, which the tests below do without, as above.
    assert(env.lm->convertMacro("MACRO@THIS_YEAR_PLAIN").ends_with("年"));
    env.lm->setMacroConverter(nullptr);
    assert(!fs::exists(downloaded / "2025-12-01") && fs::exists(downloaded / "2026-03-01.partial"));
    Type(controller, "ji3");
    assert(client.marked == "我");
    EscapeAll(controller, client);
    std::error_code mapped;  // Windows keeps the loaded release open; the next run removes it
    fs::remove_all(root, mapped);
  }

  // The user's own words win, with tones or without, from the next composition after the file
  // is written; removing the file takes them out again.
  const char* tmp = std::getenv("TMPDIR");
  if (!tmp) tmp = std::getenv("TEMP");
  env.userPhrasesPath = std::string(tmp ? tmp : "/tmp") + "/ControllerTest-phrases.txt";
  std::filesystem::remove(env.userPhrasesPath);
  Type(controller, "vul3ru04");
  assert(client.marked != "鍵小");
  EscapeAll(controller, client);
  std::ofstream(env.userPhrasesPath) << "# 詞 注音\n鍵小 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n鍵小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ-ㄒㄧㄠˇ\n";
  Type(controller, "vul3ru04");
  assert(client.marked == "鍵小");
  EscapeAll(controller, client);
  Type(controller, "vulru0vul3");  // a reading only the user's words have, the first two without tones
  assert(client.marked == "鍵小鍵");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);
  Type(controller, "vul3ru04");
  assert(client.marked != "鍵小");
  EscapeAll(controller, client);
  // A reading spelled in the romanization typed with, without tones standing for any: read again when the layout
  // changes, and of no effect in a Zhuyin one.
  std::ofstream(env.userPhrasesPath) << "鍵小 xiao-jian\n";
  settings.set(Setting::kKeyboardLayout, 5);
  for (const char* keys : {"xiaojian ", "xiao2jian3 "}) {
    size_t typedBefore = client.committed.size();
    Type(controller, keys);
    assert(client.committed.substr(typedBefore) == "鍵小");
  }
  settings.set(Setting::kKeyboardLayout, 0);
  Type(controller, "vul3ru04");
  assert(client.marked != "鍵小");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);

  // Shift+Space switches full-width: letters, symbols and spaces outside a composition, in 中 and
  // in 英, are typed full-width until it is pressed again.
  KeyEvent shiftSpace = Special(ProjectKey::Key::kSpace);
  shiftSpace.shift = true;
  assert(controller.handleKey(shiftSpace) && client.indicator == "ㄅ全");
  client.committed.clear();
  assert(controller.handleKey(Shifted("A")) && client.committed == "Ａ");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && client.committed == "Ａ　");
  Type(controller, "ji3");  // zhuyin keys still compose
  assert(client.marked == "我");
  EscapeAll(controller, client);
  TapShift(controller);
  assert(controller.handleKey(Press("a")) && Contains(client.committed, "ａ"));
  TapShift(controller);
  assert(controller.handleKey(shiftSpace) && client.indicator == "ㄅ半");
  assert(!controller.handleKey(Special(ProjectKey::Key::kSpace)));
  settings.set(Setting::kFullWidthToggle, 0);  // turned off, it is the plain space again
  assert(!controller.handleKey(shiftSpace) && client.indicator == "ㄅ半");
  settings.remove(Setting::kFullWidthToggle);

  // 空白鍵 (#20): with a composition, Space opens the candidates (0), commits and types a space (1),
  // commits as Tab does (2), or does nothing (3); a syllable still pending takes it as the first tone.
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && client.panelVisible && client.panel.selectedRow >= 0);
  EscapeAll(controller, client);
  settings.set(Setting::kSpaceAction, 1);
  client.committed.clear();
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && client.committed == "我 " && client.marked.empty());
  settings.set(Setting::kSpaceAction, 2);
  client.committed.clear();
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && client.committed == "我" && client.marked.empty());
  settings.set(Setting::kSpaceAction, 3);
  client.committed.clear();
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && client.committed.empty() && client.marked == "我");
  assert(!client.panelVisible || client.panel.selectedRow == -1);
  Type(controller, "w8");  // ㄊㄚ, pending: Space is its first tone, whatever the setting
  assert(controller.isTypingSyllable());
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && !controller.isTypingSyllable() && client.committed.empty());
  EscapeAll(controller, client);
  settings.remove(Setting::kSpaceAction);

  // A word in exclude-phrases.txt, beside the user's words, is no longer offered; removing the
  // file brings it back, though phrases.txt itself does not exist.
  std::string excludedPath = (std::filesystem::path(env.userPhrasesPath).parent_path() / "exclude-phrases.txt").string();
  Type(controller, "ji3");
  assert(client.marked == "我");
  EscapeAll(controller, client);
  std::ofstream(excludedPath) << "# 詞 注音\n我 ㄨㄛˇ\n";
  Type(controller, "ji3");
  assert(client.marked != "我");
  EscapeAll(controller, client);
  std::filesystem::remove(excludedPath);
  Type(controller, "ji3");
  assert(client.marked == "我");
  EscapeAll(controller, client);

  // Delete on the selected candidate excludes it: the composition changes at once, the word goes
  // in exclude-phrases.txt with its reading, and it stays out of the next composition.
  Type(controller, "ji3");
  assert(client.marked == "我");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  int selectedBefore = controller.panel()->selection;
  // The first Delete only asks, in the proof row, with the selection drawn as a warning; another key takes it back.
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(controller.panel() && controller.panel()->excluding && controller.panel()->keyHint.empty() &&
         controller.panel()->segments[0] == "按 " + env.deleteKeycap + " 排除「我」，之後不再出現" && !std::filesystem::exists(excludedPath));
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)));
  assert(!controller.panel()->excluding && !std::filesystem::exists(excludedPath));
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)));
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(controller.panel()->excluding);
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(client.marked != "我" && controller.panel()->segments[0] == "已排除「我」，按 " + env.backspaceKeycap + " 還原");
  assert(controller.panel()->selection == selectedBefore);  // the selection stays on the next candidate
  assert(controller.panel()->rows[controller.panel()->selectedRow][controller.panel()->selection] != "我");
  assert(ReadFileText(excludedPath) == "我 ㄨㄛˇ\n");
  EscapeAll(controller, client);
  Type(controller, "ji3");
  assert(client.marked != "我");
  EscapeAll(controller, client);
  std::filesystem::remove(excludedPath);
  // Backspace right after takes the exclusion back: the word is offered again and the line is gone.
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(client.marked != "我" && controller.panel()->keyHint.empty());
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)));
  assert(client.marked == "我" && controller.panel()->segments[0] == "已還原「我」");
  assert(ReadFileText(excludedPath).empty());
  EscapeAll(controller, client);
  std::filesystem::remove(excludedPath);

  // Shift+Backspace excludes as Delete does, for a keyboard without one; a lone Backspace still closes the list.
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  KeyEvent shiftBackspace = Special(ProjectKey::Key::kBackspace);
  shiftBackspace.shift = true;
  assert(controller.handleKey(shiftBackspace) && controller.panel()->excluding && !std::filesystem::exists(excludedPath));
  assert(controller.handleKey(shiftBackspace) && client.marked != "我");
  assert(ReadFileText(excludedPath) == "我 ㄨㄛˇ\n");
  EscapeAll(controller, client);
  std::filesystem::remove(excludedPath);

  // Punctuation is no word: Delete and + leave the files alone.
  std::filesystem::remove(env.userPhrasesPath);
  assert(controller.handleKey(Shifted("<")) && controller.handleKey(Special(ProjectKey::Key::kDown)));
  controller.handleKey(Special(ProjectKey::Key::kForwardDelete));
  controller.handleKey(Special(ProjectKey::Key::kForwardDelete));
  controller.handleKey(Press("+"));
  assert(!std::filesystem::exists(excludedPath) && !std::filesystem::exists(env.userPhrasesPath));
  EscapeAll(controller, client);

  // + makes the selected candidate one of the user's own words, which come first; Backspace takes it back.
  std::filesystem::remove(env.userPhrasesPath);
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)));
  std::string promoted = controller.candidates()[1];
  assert(controller.handleKey(Press("+")));
  assert(ReadFileText(env.userPhrasesPath) == promoted + " ㄨㄛˇ\n");
  assert(controller.candidates()[0] == promoted && controller.panel()->segments[0] == "已加入自訂詞「" + promoted + "」，按 " + env.backspaceKeycap + " 還原");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)));
  assert(ReadFileText(env.userPhrasesPath).empty());
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);

  // A file saved by an editor that starts it with a byte order mark: its first word still counts.
  std::ofstream(env.userPhrasesPath) << "\xEF\xBB\xBF鍵測 ㄘㄜˋ-ㄕˋ\n";
  Type(controller, "hk4g4");
  assert(client.marked == "鍵測");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);

  // A word file written again within one tick of a coarse clock (Windows') keeps its time; it is read again all the same.
  std::ofstream(env.userPhrasesPath) << "測試 ㄘㄜˋ-ㄕˋ\n";
  Type(controller, "hk4g4");
  EscapeAll(controller, client);
  auto written = std::filesystem::last_write_time(env.userPhrasesPath);
  std::ofstream(env.userPhrasesPath) << "# 測試\n鍵測 ㄘㄜˋ-ㄕˋ\n";
  std::filesystem::last_write_time(env.userPhrasesPath, written);
  Type(controller, "hk4g4");
  assert(client.marked == "鍵測");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);

  // A file saved by hand ends without a newline: the word goes on a line of its own, and a line
  // that is there already, last and without its newline, is not added again.
  std::ofstream(env.userPhrasesPath) << "測試 ㄘㄜˋ-ㄕˋ";
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && controller.handleKey(Special(ProjectKey::Key::kRight)));
  std::string handWord = controller.candidates()[1];
  assert(controller.handleKey(Press("+")));
  assert(ReadFileText(env.userPhrasesPath) == "測試 ㄘㄜˋ-ㄕˋ\n" + handWord + " ㄨㄛˇ\n");
  EscapeAll(controller, client);
  std::ofstream(env.userPhrasesPath) << handWord + " ㄨㄛˇ";
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && controller.candidates()[0] == handWord);
  for (size_t i = 0; i < controller.candidates().size(); i++) controller.handleKey(Special(ProjectKey::Key::kLeft));
  assert(controller.handleKey(Press("+")));  // beeps: the line is there
  assert(ReadFileText(env.userPhrasesPath) == handWord + " ㄨㄛˇ");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);

  // Shift+Left and Shift+Right select syllables, marked as a chosen word is, and Enter adds them as a word
  // of the user's own instead of committing; a single syllable is refused.
  std::filesystem::remove(env.userPhrasesPath);
  Type(controller, "vul3ru04");  // 小鍵: the dictionary has 小 and 鍵 apart or together
  KeyEvent shiftLeft = Special(ProjectKey::Key::kLeft);
  shiftLeft.shift = true;
  assert(controller.handleKey(shiftLeft) && controller.handleKey(shiftLeft));
  assert(client.activeLength == 2);
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.committed.find("小鍵") == std::string::npos);
  std::string typedWord = ReadFileText(env.userPhrasesPath);
  assert(typedWord == client.marked + " ㄒㄧㄠˇ-ㄐㄧㄢˋ\n");
  assert(controller.panel() && controller.panel()->segments[0] == "已加入自訂詞「" + client.marked + "」");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);
  Type(controller, "vul3ru04");
  assert(controller.handleKey(shiftLeft) && controller.handleKey(Special(ProjectKey::Key::kReturn)));  // one syllable
  assert(!std::filesystem::exists(env.userPhrasesPath));
  EscapeAll(controller, client);
  // Nor is a selection over punctuation a word.
  Type(controller, "ji3");
  assert(controller.handleKey(Shifted("<")));
  Type(controller, "ji3");
  assert(controller.handleKey(shiftLeft) && controller.handleKey(shiftLeft) && controller.handleKey(shiftLeft));
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && !std::filesystem::exists(env.userPhrasesPath));
  EscapeAll(controller, client);

  // A word of a near sound has no reading of the typed Zhuyin's to add: + says so in the proof row.
  settings.set(Setting::kFuzzySounds, 1);
  Type(controller, "y/3");  // ㄗㄥˇ, which 怎 (ㄗㄣˇ) is offered for
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(controller.handleKey(Special(ProjectKey::Key::kRight)) && controller.candidates()[1] == "怎");
  assert(controller.handleKey(Press("+")));
  assert(controller.panel()->segments[0] == "「怎」是近似音，不能加入自訂詞" && !std::filesystem::exists(env.userPhrasesPath));
  EscapeAll(controller, client);
  // Nor through a selection of syllables, once picked.
  Type(controller, "y/3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && controller.handleKey(Special(ProjectKey::Key::kRight)));
  assert(controller.candidates()[1] == "怎" && controller.handleKey(Special(ProjectKey::Key::kReturn)));
  Type(controller, "ji3");
  assert(client.marked.rfind("怎", 0) == 0);
  assert(controller.handleKey(shiftLeft) && controller.handleKey(shiftLeft));
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && !std::filesystem::exists(env.userPhrasesPath));
  EscapeAll(controller, client);
  settings.remove(Setting::kFuzzySounds);

  // The other layouts: 倚天, 許氏, 倚天 26 鍵 and IBM. A key that is a consonant and a tone (許氏's f, 倚天
  // 26 鍵's j) ends a whole syllable as its tone, and a key that is no Zhuyin there types the layout's
  // punctuation (許氏's , for ，).
  int abbreviated = settings.get(Setting::kAbbreviated);
  settings.set(Setting::kAbbreviated, 0);
  for (auto [layout, keys, daqian, punctuation] : std::vector<std::tuple<int, std::string, std::string, std::string>>{
           {1, "ge9 te8 xo3", "rup wu0 ji3", ""}, {2, "jen tem xhf,", "rup wu0 ji3", "，"}, {3, "xoj", "ji3", ""}, {4, "sg,", "ji3", ""}}) {
    Type(controller, daqian);  // the same Zhuyin in 大千
    std::string text = client.marked + punctuation;
    EscapeAll(controller, client);
    settings.set(Setting::kKeyboardLayout, layout);
    Type(controller, keys);
    assert(client.marked == text);
    EscapeAll(controller, client);
    settings.remove(Setting::kKeyboardLayout);
  }
  settings.set(Setting::kAbbreviated, abbreviated);

  // 漢語拼音: letters then a tone digit, and the layout's punctuation (, for ，). In English mode
  // the tone digits keep the run, so Tab turns ni3hao3 into a composition as it does Zhuyin.
  Type(controller, "su3cl3");  // the same Zhuyin in 大千
  std::string nihao = client.marked;
  EscapeAll(controller, client);
  // 獨立輸入視窗: the app holds a full-width space, and the sentence shows in the proof row, choosing too;
  // Enter sends the sentence in the space's place.
  settings.set(Setting::kInputWindow, 1);
  Type(controller, "su3cl3");
  assert(client.marked == "\u3000" && client.caret == 0 && client.panelVisible && client.panel.showsProof);
  assert(Joined(client.panel.segments) == nihao && client.panel.spelling.empty());  // Zhuyin shows in the sentence
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && client.marked == "\u3000" && client.panel.showsProof);
  EscapeAll(controller, client);
  Type(controller, "su3cl3");
  std::string committedBefore = client.committed;
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.committed == committedBefore + nihao && client.marked.empty());
  client.committed = committedBefore;
  settings.remove(Setting::kInputWindow);
  settings.set(Setting::kKeyboardLayout, 5);
  controller.toggleFullWidth();
  controller.toggleFullWidth();
  assert(client.indicator == "拼半");  // the badge tells pinyin from Zhuyin
  // The composition shows the syllables as their letters, spaced apart, and the proof row the sentence.
  Type(controller, "ni3hao3");
  assert(client.marked == "ni3 hao3" && client.panelVisible && Joined(client.panel.segments) == nihao);
  // Punctuation sends the sentence with it; alone, it goes without opening the window.
  committedBefore = client.committed;
  Type(controller, ",");
  assert(client.committed == committedBefore + nihao + "，" && client.marked.empty() && !client.panelVisible);
  Type(controller, ".");
  assert(client.committed == committedBefore + nihao + "，。" && client.marked.empty() && !client.panelVisible);
  client.committed = committedBefore;
  // Without tones, the caret after the syllable it is moved to, and letters that spell no syllable yet
  // as they are, spaced from the rest.
  Type(controller, "nihao");
  assert(client.marked == "ni hao" && client.caret == 6);
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)) && client.caret == 2);
  EscapeAll(controller, client);
  Type(controller, "nihaozh");
  assert(client.marked == "ni hao zh" && client.caret == 9);
  EscapeAll(controller, client);
  // 獨立輸入視窗: the letters go over the proof row instead, ‸ at a cursor inside them.
  settings.set(Setting::kInputWindow, 1);
  Type(controller, "nihao");
  assert(client.marked == "　" && client.panel.spelling == "ni hao" && Joined(client.panel.segments).size() == nihao.size());
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)) && client.panel.spelling == "ni‸ hao");
  EscapeAll(controller, client);
  settings.remove(Setting::kInputWindow);
  // Without 簡拼 too, a whole syllable goes into the sentence as it is spelled, so the cursor moves
  // and Down opens the candidates without a tone; letters that are no syllable yet stand for those
  // they begin, so the sentence keeps a word for them.
  int abbreviatedBefore = settings.get(Setting::kAbbreviated);
  settings.set(Setting::kAbbreviated, 0);
  Type(controller, "nihao");
  assert(client.marked == "ni hao" && client.panel.pendingReading.empty() && Joined(client.panel.segments).size() == nihao.size());
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)) && client.caret == 2);
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && !controller.candidates().empty());
  EscapeAll(controller, client);
  Type(controller, "nizh");
  assert(client.marked == "ni zh" && client.panel.pendingReading.empty());
  EscapeAll(controller, client);
  settings.set(Setting::kAbbreviated, abbreviatedBefore);
  // Typed without tones, as pinyin mostly is, +, Shift+arrows and Delete write the word's whole reading,
  // as its lines need: the likeliest the dictionary has for it.
  std::filesystem::remove(env.userPhrasesPath);
  std::filesystem::remove(excludedPath);
  Type(controller, "nihao");
  std::string toneless = Joined(client.panel.segments);
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)) && controller.handleKey(Special(ProjectKey::Key::kLeft)));
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && controller.candidates()[0] == toneless);
  assert(controller.handleKey(Press("+")) && ReadFileText(env.userPhrasesPath) == toneless + " ㄋㄧˇ-ㄏㄠˇ\n");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);
  Type(controller, "nihao");
  assert(controller.handleKey(shiftLeft) && controller.handleKey(shiftLeft) && controller.handleKey(Special(ProjectKey::Key::kReturn)));
  assert(ReadFileText(env.userPhrasesPath) == toneless + " ㄋㄧˇ-ㄏㄠˇ\n");
  EscapeAll(controller, client);
  std::filesystem::remove(env.userPhrasesPath);
  Type(controller, "nihao");
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)) && controller.handleKey(Special(ProjectKey::Key::kLeft)));
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && controller.candidates()[0] == toneless);
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)) && controller.handleKey(Special(ProjectKey::Key::kForwardDelete)));
  assert(ReadFileText(excludedPath) == toneless + " ㄋㄧˇ-ㄏㄠˇ\n");
  EscapeAll(controller, client);
  Type(controller, "nihao");
  assert(controller.handleKey(Special(ProjectKey::Key::kLeft)) && controller.handleKey(Special(ProjectKey::Key::kLeft)));
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(std::find(controller.candidates().begin(), controller.candidates().end(), toneless) == controller.candidates().end());  // excluded
  EscapeAll(controller, client);
  std::filesystem::remove(excludedPath);
  // Backspace takes a letter off, a tone first, as the letters are what shows; a picked word goes whole.
  Type(controller, "ni3hao3");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)) && client.marked == "ni3 hao");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)) && client.marked == "ni3 ha");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)) && client.marked == "ni3 h");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)) && client.marked == "ni3");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)) && client.marked == "ni");
  Type(controller, "hao");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(client.marked == "你好");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)) && client.marked == "ni");  // the word is gone with 好
  EscapeAll(controller, client);
  // 國語羅馬字 spells the tone: nii for ㄋㄧˇ.
  settings.set(Setting::kKeyboardLayout, 4 + static_cast<int>(ProjectKey::Romanization::kGwoyeu));
  Type(controller, "niihao");
  assert(client.marked == "nii hao");
  EscapeAll(controller, client);
  settings.set(Setting::kKeyboardLayout, 5);
  TapShift(controller);
  for (std::string key : {"n", "i", "3", "h", "a", "o", "3"}) {
    assert(!controller.handleKey(Press(key)));
    client.committed += key;
  }
  assert(client.panelVisible && Joined(client.panel.segments) == nihao && client.panel.replacedText == "ni3hao3");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && Joined(client.panel.segments) == nihao);
  EscapeAll(controller, client);
  // Space commits the sentence; Return sends the letters as typed, one taken back with Backspace
  // included; Down opens the candidates, where Space picks as Return does.
  client.committed.clear();
  Type(controller, "ni3hao3");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && client.committed == nihao && client.marked.empty());
  client.committed.clear();
  Type(controller, "nihaoo");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)));
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.committed == "nihao" && client.marked.empty());
  // A layout's Shift for a digit or a mark is part of the character: AZERTY's digits take Shift, which a
  // tone keeps; German's ' is Shift too.
  auto typedAs = [](std::string typed, bool shift = false) {
    KeyEvent event = Press(std::move(typed));
    event.shift = shift;
    return event;
  };
  for (const KeyEvent& event : {typedAs("n"), typedAs("i"), typedAs("3", true), typedAs("h"),
                                typedAs("a"), typedAs("o"), typedAs("3", true)}) {
    assert(controller.handleKey(event));
  }
  assert(client.marked == "ni3 hao3");
  EscapeAll(controller, client);
  client.committed.clear();
  for (const KeyEvent& event : {typedAs("n"), typedAs("i"), typedAs("h"), typedAs("a"), typedAs("o")}) {
    assert(controller.handleKey(event));
  }
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.committed == "nihao");
  for (const KeyEvent& event : {typedAs("x"), typedAs("i"), typedAs("'", true), typedAs("a"), typedAs("n")}) {
    assert(controller.handleKey(event));
  }
  assert(client.marked == "xi an" && Joined(client.panel.segments).starts_with("西"));  // ' ended xi
  EscapeAll(controller, client);
  // A character outside ASCII, as German's ü, goes into the composition as itself, where Backspace takes it
  // back; with nothing open the app types it. A Mac function key's private-use character does neither.
  KeyEvent umlaut = typedAs("ü");
  assert(!controller.handleKey(umlaut));
  client.committed.clear();
  Type(controller, "ni3");
  std::string ni = Joined(client.panel.segments);
  assert(controller.handleKey(Press("\uF704")) && client.marked == "ni3");
  assert(controller.handleKey(umlaut) && client.marked == "ni3ü");
  assert(controller.handleKey(Special(ProjectKey::Key::kBackspace)) && client.marked == "ni3");
  assert(controller.handleKey(umlaut) && controller.handleKey(Special(ProjectKey::Key::kSpace)));
  assert(client.committed == ni + "ü" && client.marked.empty());
  client.committed.clear();
  Type(controller, "ni3hao3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)) && !controller.candidates().empty());
  assert(client.marked == "ni3 hao3" && client.activeLength > 0);  // chosen from, the letters stay
  // The word picked goes in as itself, the syllables before it still as letters.
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)) && client.committed.empty());
  assert(client.marked.starts_with("ni3") && !client.marked.ends_with("hao3"));
  std::string shown = client.marked;
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.committed == shown && client.marked.empty());
  client.committed.clear();
  EscapeAll(controller, client);
  // An ü key types 全拼's v within a syllable: lü4 as lv4.
  Type(controller, "lv4");
  std::string lv = client.marked;
  EscapeAll(controller, client);
  for (const KeyEvent& event : {typedAs("l"), typedAs("ü"), typedAs("4")}) assert(controller.handleKey(event));
  assert(client.marked == lv);
  EscapeAll(controller, client);
  // A dead key (German ^, where US ` is) goes to the app, which joins it to the next key, instead of opening
  // the punctuation list; typed within a composition, the composition goes first.
  KeyEvent dead = typedAs("");
  dead.dead = true;
  client.committed.clear();
  assert(!controller.handleKey(dead) && !client.panelVisible && client.marked.empty());
  Type(controller, "ni3");
  assert(!controller.handleKey(dead) && client.committed == ni && client.marked.empty());
  // 微軟雙拼's ; spells ing after an initial (j; for jing) and is punctuation with nothing open.
  settings.set(Setting::kKeyboardLayout, 4 + static_cast<int>(ProjectKey::Romanization::kMicrosoft));
  // Its composition spells 漢語拼音, which reads better than the keys.
  Type(controller, "bzj;bz");
  assert(client.marked.starts_with("bei jing ") && Joined(client.panel.segments).starts_with("北京"));
  EscapeAll(controller, client);
  client.committed.clear();
  Type(controller, "bzj;;");
  assert(client.committed == "北京；" && client.marked.empty());
  client.committed.clear();
  // German's ; is Shift with a key, which ; keeps.
  Type(controller, "bzj;");
  std::string jing = client.marked;
  EscapeAll(controller, client);
  for (const KeyEvent& event : {typedAs("b"), typedAs("z"), typedAs("j"), typedAs(";", true)}) {
    assert(controller.handleKey(event));
  }
  assert(client.marked == jing);
  EscapeAll(controller, client);
  settings.remove(Setting::kKeyboardLayout);
  // In Zhuyin too, where it is on a Zhuyin key (大千's - is ㄦ).
  KeyEvent deadZhuyin = Press("-");
  deadZhuyin.dead = true;
  assert(!controller.handleKey(deadZhuyin) && client.marked.empty() && !client.panelVisible);
  // 簡體中文's own layout, by default (-1) 繁體中文's, is the one typed with while Simplified is written.
  // Switching 繁/簡 switches the layout too, and what was typed in one goes to the app first; with the
  // same layout the composition stays and only its script changes.
  assert(settings.get(Setting::kSimplifiedKeyboardLayout) == -1);
  settings.set(Setting::kSimplified, 1);
  settings.set(Setting::kSimplifiedKeyboardLayout, 5);
  controller.showMode();
  assert(client.indicator == "拼半簡");
  client.committed.clear();
  Type(controller, "ni3hao3");
  std::string simplifiedNihao = ToSimplified(*env.simplified, nihao);
  assert(client.marked == "ni3 hao3" && Joined(client.panel.segments) == simplifiedNihao);
  controller.toggleSimplified();
  assert(client.committed == simplifiedNihao && client.marked.empty() && client.indicator == "ㄅ半繁");
  Type(controller, "su3cl3");
  assert(client.marked == nihao);
  controller.toggleSimplified();
  assert(client.committed == simplifiedNihao + nihao && client.marked.empty() && client.indicator == "拼半簡");
  settings.set(Setting::kSimplifiedKeyboardLayout, 0);
  Type(controller, "su3cl3");
  controller.toggleSimplified();
  assert(client.marked == nihao && client.indicator == "ㄅ半繁");
  EscapeAll(controller, client);
  settings.remove(Setting::kSimplifiedKeyboardLayout);
  settings.remove(Setting::kTraditional);
  settings.set(Setting::kSimplified, 0);

  // ` opens the list of symbols: a digit picks one, Escape takes the list out again, and a capital
  // letter swaps it for that letter's list.
  Type(controller, "`");
  assert(controller.candidates().size() > 100 && controller.panel() && controller.panel()->expanded);  // the whole list
  assert(controller.panel()->segments[0] == "符號");
  assert(controller.handleKey(Press("2")) && client.marked == "，");
  EscapeAll(controller, client);
  Type(controller, "`");
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && client.marked.empty());
  Type(controller, "`");
  assert(controller.handleKey(Shifted("A")));
  assert(std::find(controller.candidates().begin(), controller.candidates().end(), "Ａ") != controller.candidates().end());
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && client.marked.empty());

  // Emoji: a word's reading offers its emoji after the words, and ~ opens the groups after ～, a group its emoji,
  // once 表情符號表 is on (off by default).
  settings.set(Setting::kEmojiList, 1);
  std::string emojiPath = (std::filesystem::path(env.userPhrasesPath).parent_path() / "ControllerTest-emoji.txt").string();
  std::ofstream(emojiPath) << "G\t表情\t😀 😃\nG\t動物\t🐶 🐱\nK\tㄨㄛˇ\t😀\n";
  env.lm->loadEmoji(emojiPath);
  Type(controller, "ji3");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  assert(std::find(controller.candidates().begin(), controller.candidates().end(), "😀") != controller.candidates().end());
  EscapeAll(controller, client);
  Type(controller, "~");
  assert((controller.candidates() == std::vector<std::string>{"～", "表情", "動物"}));
  assert(controller.panel()->segments[0] == "Emoji");
  assert(controller.handleKey(Press("3")));  // the group
  assert(controller.panel()->segments[0] == "動物");
  assert((controller.candidates() == std::vector<std::string>{"🐶", "🐱"}));
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));  // back to the groups, on the second
  assert((controller.candidates() == std::vector<std::string>{"～", "表情", "動物"}) && controller.panel()->selection == 2);
  assert(controller.handleKey(Press("3")));
  assert(controller.handleKey(Press("2")) && client.marked == "🐱");
  EscapeAll(controller, client);
  Type(controller, "~");
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && client.marked.empty());
  Type(controller, "~");  // ～, the list's first, as the key typed it before the list
  assert(controller.handleKey(Press("1")) && client.marked == "～");
  EscapeAll(controller, client);
  settings.set(Setting::kEmojiList, 0);  // off, ~ types ～ and goes on typing
  Type(controller, "~~");
  assert(client.marked == "～～" && (!controller.panel() || controller.panel()->segments.empty() || controller.panel()->segments[0] != "Emoji"));
  KeyEvent emojiKey = Press(";");
  emojiKey.control = emojiKey.emojiList = true;  // a key of the platform's own for them, Ctrl+;: the groups alone, typing nothing
  assert(controller.handleKey(emojiKey) && controller.panel()->segments[0] == "Emoji" && client.marked == "～～");
  assert((controller.candidates() == std::vector<std::string>{"表情", "動物"}));
  assert(controller.handleKey(Press("2")) && controller.handleKey(Special(ProjectKey::Key::kEscape)));  // back to them
  assert((controller.candidates() == std::vector<std::string>{"表情", "動物"}) && controller.panel()->selection == 1);
  assert(controller.handleKey(Press("2")) && controller.handleKey(Press("1")) && client.marked == "～～🐶");
  EscapeAll(controller, client);
  settings.set(Setting::kEmojiList, 1);
  env.lm->loadEmoji("");
  std::filesystem::remove(emojiPath);

  // A list never picked from is taken out, not sent: when the app is left, and by Up past its first
  // row; Tab and Delete do nothing inside it.
  std::ofstream(emojiPath) << "G\t表情\t😀 😃\nG\t動物\t🐶 🐱\n";
  env.lm->loadEmoji(emojiPath);
  size_t sentBefore = client.committed.size();
  Type(controller, "~");
  controller.deactivate();
  assert(client.committed.size() == sentBefore && client.marked.empty());
  Type(controller, "ji3~");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && controller.panel()->segments[0] == "Emoji");
  assert(controller.handleKey(Special(ProjectKey::Key::kForwardDelete)) && !controller.panel()->excluding);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)));  // the list first, then
  Type(controller, "~");
  controller.handleKey(Special(ProjectKey::Key::kUp));
  controller.handleKey(Special(ProjectKey::Key::kUp));
  assert(client.marked == "我");
  EscapeAll(controller, client);
  env.lm->loadEmoji("");
  std::filesystem::remove(emojiPath);
  settings.remove(Setting::kEmojiList);

  // 聯想詞, off by default: Enter commits 輸入 and nothing follows.
  Type(controller, "gj bj4");
  assert(client.marked == "輸入");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && !client.panelVisible);
  // On, a row without digit labels offers what follows the word committed; Shift with a digit commits
  // one, as do a click and, when they pick, the keypad's digits.
  settings.set(Setting::kAssociatedPhrases, 1);
  before = client.committed.size();
  Type(controller, "gj bj4");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)));
  assert(client.committed.substr(before) == "輸入" && client.panelVisible && client.panel.selectedRow == -1);
  const std::vector<std::string> following = client.panel.rows[0];
  assert(following.size() > 2 && following[0] == "法");
  // Shift with the digit key 1 picks the first, whatever the layout types with it (German's Shift+2 is ").
  KeyEvent shiftedOne = Shifted("!");
  shiftedOne.digitKey = '1';
  assert(controller.handleKey(shiftedOne) && !client.panelVisible && client.marked.empty());
  assert(client.committed.substr(before) == "輸入法");
  before = client.committed.size();
  Type(controller, "gj bj4");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.panelVisible);
  controller.clickCandidate(0, 1);
  assert(client.committed.substr(before) == "輸入" + following[1] && !client.panelVisible);
  before = client.committed.size();
  Type(controller, "gj bj4");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && client.panelVisible);  // Tab sends it too
  KeyEvent keypadThree = Press("3");
  keypadThree.numpad = true;
  settings.set(Setting::kKeypadPicks, 1);
  assert(controller.handleKey(keypadThree));
  settings.set(Setting::kKeypadPicks, 0);
  assert(client.committed.substr(before) == "輸入" + following[2] && !client.panelVisible);
  // Escape closes the row; any other key closes it and goes on: Enter to the app, Zhuyin into a new composition.
  before = client.committed.size();
  Type(controller, "gj bj4");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.panelVisible);
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && !client.panelVisible);
  Type(controller, "gj bj4");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.panelVisible);
  assert(!controller.handleKey(Special(ProjectKey::Key::kReturn)) && !client.panelVisible);
  Type(controller, "gj bj4");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.panelVisible);
  Type(controller, "j");
  assert(client.marked == "ㄨ" && client.committed.substr(before) == "輸入輸入輸入");
  EscapeAll(controller, client);
  // A word typed without tones (ㄨㄛㄇㄣ) has the phrases of its first character that start with it.
  Type(controller, "jiap");
  assert(controller.handleKey(Special(ProjectKey::Key::kTab)) && HasSuffix(client.committed, "我們"));
  assert(client.panelVisible && client.panel.rows[0][0] == "的");
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && !client.panelVisible);
  // A touch screen's pick, as on iOS (candidates for the word before the cursor), sends the
  // sentence with the word picked, and the row follows it.
  settings.set(Setting::kCandidatePosition, 1);
  before = client.committed.size();
  Type(controller, "gj bj4");
  assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
  const auto pickedAt = std::find(controller.candidates().begin(), controller.candidates().end(), "輸入");
  assert(pickedAt != controller.candidates().end());
  controller.chooseAndCommit(static_cast<int>(pickedAt - controller.candidates().begin()));
  assert(client.committed.substr(before) == "輸入" && client.marked.empty());
  assert(client.panelVisible && client.panel.rows[0] == following);
  controller.clickCandidate(0, 0);
  assert(client.committed.substr(before) == "輸入法" && !client.panelVisible);
  // Duplicate suffixes from multiple readings of the same phrase (e.g. 電腦輔助教學) appear only once.
  Type(controller, "2u04sl3");
  assert(controller.handleKey(Special(ProjectKey::Key::kReturn)) && client.panelVisible);
  {
    std::vector<std::string> unique = client.panel.rows[0];
    std::sort(unique.begin(), unique.end());
    assert(std::adjacent_find(unique.begin(), unique.end()) == unique.end());
  }
  assert(controller.handleKey(Special(ProjectKey::Key::kEscape)) && !client.panelVisible);
  settings.remove(Setting::kCandidatePosition);
  settings.remove(Setting::kAssociatedPhrases);

  // A click from anywhere, the server's pipe on Windows included, picks nothing it should not.
  Type(controller, "rup ");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  std::string unclicked = client.marked;
  controller.clickCandidate(0, INT_MAX);
  controller.clickCandidate(INT_MAX, 0);
  controller.toggleGrid();
  controller.clickCandidate(INT_MAX, INT_MAX);
  assert(client.marked == unclicked);
  EscapeAll(controller, client);

  // The controller keeps its composer, yet each composition looks a date up anew: after
  // midnight, ㄐㄧㄣ ㄊㄧㄢ offers the new day's.
  {
    std::string date = "day one";
    env.lm->setMacroConverter([&date](const std::string& value) { return value == "MACRO@DATE_TODAY_MEDIUM" ? date : value; });
    auto offers = [&](const std::string& value) {
      Type(controller, "rupwu0");
      assert(controller.handleKey(Special(ProjectKey::Key::kDown)));
      const std::vector<std::string>& values = controller.candidates();
      bool found = std::find(values.begin(), values.end(), value) != values.end();
      EscapeAll(controller, client);
      return found;
    };
    assert(offers("day one"));
    date = "day two";
    assert(offers("day two"));
    env.lm->setMacroConverter(nullptr);
  }

  // A click picks what it lands on, in the row, in the unfolded grid and in the row shown while
  // typing. Last, as what it picks is remembered.
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  std::string clicked = client.panel.rows[0][1];
  controller.clickCandidate(0, 1);
  assert(Contains(client.marked, clicked));
  EscapeAll(controller, client);
  Type(controller, "rup wu0 ");
  assert(controller.handleKey(Special(ProjectKey::Key::kSpace)));
  controller.toggleGrid();
  assert(client.panel.expanded && client.panel.rows.size() > 1);
  controller.toggleGrid();
  assert(!client.panel.expanded);
  // The wheel turns the rows and stops at either end.
  {
    std::vector<std::string> first = client.panel.rows[0];
    settings.set(Setting::kWheelScroll, 0);
    assert(!controller.scrollCandidates(1) && client.panel.rows[0] == first);
    settings.set(Setting::kWheelScroll, 1);  // off by default on Windows
    assert(controller.scrollCandidates(1));
    assert(client.panel.rows[0] != first);
    assert(controller.scrollCandidates(-1));
    assert(client.panel.rows[0] == first);
    assert(!controller.scrollCandidates(-1));
    assert(client.panel.rows[0] == first);
    controller.scrollCandidates(INT_MAX / 2);
    std::vector<std::string> last = client.panel.rows[0];
    controller.scrollCandidates(1);
    assert(client.panel.rows[0] == last && last != first);
    controller.scrollCandidates(-INT_MAX / 2);
    assert(client.panel.rows[0] == first);
    settings.remove(Setting::kWheelScroll);
  }
  controller.toggleGrid();
  clicked = client.panel.rows.back().back();
  controller.clickCandidate(static_cast<int>(client.panel.rows.size()) - 1, static_cast<int>(client.panel.rows.back().size()) - 1);
  assert(Contains(client.marked, clicked));
  EscapeAll(controller, client);
  Type(controller, "rup ");
  assert(client.panel.selectedRow == -1 && client.panel.rows[0].size() > 1);
  clicked = client.panel.rows[0][1];
  controller.clickCandidate(0, 1);
  assert(Contains(client.marked, clicked));
  controller.clickCandidate(5, 0);  // nothing there
  EscapeAll(controller, client);
  // Likewise before anything was ever chosen, and out of the row picks nothing.
  {
    FakeClient fresh;
    Controller first(env, fresh);
    Type(first, "rup ");
    assert(fresh.panel.selectedRow == -1 && fresh.panel.rows[0].size() > 1);
    std::string typed = fresh.marked;
    first.clickCandidate(0, INT_MAX);
    assert(fresh.marked == typed);
    clicked = fresh.panel.rows[0][1];
    first.clickCandidate(0, 1);
    assert(Contains(fresh.marked, clicked));
  }

  // An app that reports text before the caret other than what was typed (Electron's editors on
  // Wayland send "\n\n"): Tab cannot replace the English, so no Tab hint promises it.
  {
    struct StaleClient : FakeClient {
      std::string textBeforeCaret() override { return "\n\n"; }
    };
    Environment staleEnv = env;
    StaleClient stale;
    Controller english(staleEnv, stale);
    if (!english.englishMode()) TapShift(english);
    assert(english.englishMode());
    for (std::string key : {"j", "i", "3", "c", "l", "3"}) assert(!english.handleKey(Press(key)));
    assert(!stale.panelVisible || stale.panel.keyHint.empty());
    assert(!english.handleKey(Special(ProjectKey::Key::kTab)));
  }

  // When an app cannot report textBeforeCaret() (e.g. a terminal or Wayland app without
  // surrounding text), the controller supplies recently committed Han text until reset or navigation.
  {
    std::string path = (std::filesystem::temp_directory_path() / "ControllerTest-recent-bigram.bin").string();
    {
      struct BlindClient : FakeClient {
        std::string textBeforeCaret() override { return ""; }
        bool knowsTextBeforeCaret() const override { return false; }
      };
      assert(ProjectKey::Bigram::save(path, {"第一", "列"}, {{0ull << 32 | 1, -0.5f}}));
      auto recentBigram = std::make_shared<ProjectKey::Bigram>();
      assert(recentBigram->load(path));
      Environment recentEnv = env;
      recentEnv.bigram = recentBigram;
      recentEnv.models++;
      BlindClient blind;
      Controller recent(recentEnv, blind);
      Type(recent, "2u4u ");
      assert(recent.handleKey(Special(ProjectKey::Key::kReturn)));
      assert(HasSuffix(blind.committed, "第一"));
      Type(recent, "xu,4g6");
      assert(blind.marked.rfind("列", 0) == 0);
      EscapeAll(recent, blind);
      recent.reset();
      Type(recent, "xu,4g6");
      assert(blind.marked == "獵食");
      EscapeAll(recent, blind);
    }
    std::remove(path.c_str());
  }

  // The update check: a newer tag only, number by number, and never a tag that is no version.
  assert(ProjectKey::NewerRelease(R"({"url": "x", "tag_name": "v0.10.1", "name": "Project Key 0.10.1"})", "0.10.0") == "0.10.1");
  assert(ProjectKey::NewerRelease(R"({"tag_name":"v0.10.0"})", "0.9.3") == "0.10.0");
  assert(!ProjectKey::NewerRelease(R"({"tag_name": "v0.9.3"})", "0.10.0"));
  assert(!ProjectKey::NewerRelease(R"({"tag_name": "v0.10.0"})", "0.10.0"));
  assert(!ProjectKey::NewerRelease(R"({"tag_name": "v0.11.0-beta"})", "0.10.0"));
  assert(!ProjectKey::NewerRelease(R"({"message": "API rate limit exceeded"})", "0.10.0"));

  // 主題色: the presets as they are; a system's or the user's own color made readable on both windows.
  {
    using namespace Metrics::Colors;
    assert(ThemeOf(kTeal) == (Theme{kAccent, kAccentSoft, Light::kAccentSoft}));
    assert(ThemeOf(kBlue).accent == 0x1f6fd1 && ThemeOf(99) == ThemeOf(kTeal));
    assert(ThemeOf(kSystemTheme) == ThemeOf(kTeal) && ThemeOf(kCustomTheme, 0x123456) == ThemeOf(kTeal));
    assert(ThemeOf(kSystemTheme, 0x0a6fe0).accent == 0x0a6fe0);  // dark enough already
    for (uint32_t own : {0xffffffu, 0xd4a017u, 0x007affu, 0x000000u, 0xff2d55u}) {
      Theme theme = ThemeOf(kCustomTheme, kNoColor, own);
      assert(ContrastRatio(theme.accent, 0xffffff) >= 4.5 && ContrastRatio(theme.accent, Light::kBackground) >= 4.5);
      assert(ContrastRatio(theme.accentSoft, kBackground) >= 4.5 && theme.lightAccentSoft == theme.accent);
    }
    assert(ThemeOf(kCustomTheme, kNoColor, 0xff123456) == ThemeOf(kCustomTheme, kNoColor, 0x123456));
  }

  // Panel tail metrics: reserve width for the current total page count's digits, and end the grid
  // flush with the last column (no trailing cell gap) so the page label sits tightly beside it.
  {
    assert(Metrics::kPageLeft == 6.0f);
    assert(Metrics::ReservedPageLabel("1/6") == "9/9");
    assert(Metrics::ReservedPageLabel("1/26") == "99/99");
    assert(Metrics::ReservedPageLabel("26/26") == "99/99");
    assert(Metrics::ReservedPageLabel("1/120") == "999/999");
    assert(Metrics::ReservedPageLabel("") == "9/9");
    assert(Metrics::ReservedPageLabel("1/") == "9/9");

    constexpr float kColumnWidth = 75.0f;
    constexpr int kColumns = 6;
    float rightEdge = Metrics::GridRight(kColumnWidth, kColumns);
    assert(rightEdge == Metrics::kRowLeft + kColumns * kColumnWidth + (kColumns - 1) * Metrics::kCellGap);
    assert(Metrics::GridRight(kColumnWidth, 0) == Metrics::kRowLeft);

    std::vector<std::vector<Metrics::CellBox>> grid = {Metrics::RowCells({2, 1, 1, 1, 1}, {}, kColumnWidth, true)};
    assert(Metrics::CellsRight(grid, true, true, kColumnWidth, kColumns) == rightEdge);
    float rowMidY = Metrics::kRowTop + 10.0f;
    Metrics::PanelHit lastCell = Metrics::HitCandidates(grid, true, rightEdge, rightEdge - 0.5f, rowMidY);
    assert(lastCell.kind == Metrics::PanelHit::kCandidate && lastCell.row == 0 && lastCell.index == 4);
    Metrics::PanelHit chevron = Metrics::HitCandidates(grid, true, rightEdge, rightEdge, rowMidY);
    assert(chevron.kind == Metrics::PanelHit::kChevron);

    // Folded, cells pack at their own widths, so the row ends where its last cell does.
    std::vector<std::vector<Metrics::CellBox>> packed = {Metrics::RowCells({2, 1}, {100.0f, 60.0f}, kColumnWidth, false)};
    assert(packed[0][0].left == Metrics::kRowLeft && packed[0][0].width == 100.0f);
    assert(packed[0][1].left == Metrics::kRowLeft + 100.0f + Metrics::kCellGap);
    float packedRight = Metrics::CellsRight(packed, true, false, kColumnWidth, kColumns);
    assert(packedRight == packed[0][1].left + 60.0f && packedRight < rightEdge);

    // The window's side latches while it stays up: near the screen's edge a height that grows
    // and shrinks with each keystroke crosses the text at most once, not back and forth.
    assert(!Metrics::PanelAboveText(80, 200, 500, false, false));  // new: below when it fits there
    assert(Metrics::PanelAboveText(80, 50, 500, false, false));    // new: above when below has no room
    assert(!Metrics::PanelAboveText(80, 200, 500, true, false));   // showing below: below still fits, stays
    assert(Metrics::PanelAboveText(120, 100, 500, true, false));   // showing below: grown past the edge, crosses once
    assert(Metrics::PanelAboveText(80, 200, 500, true, true));     // showing above: above still fits, stays above
    assert(!Metrics::PanelAboveText(120, 500, 100, true, true));   // showing above: grown past the top, crosses once
    assert(Metrics::PanelAboveText(300, 100, 200, true, true));    // neither fits: a showing window stays
    assert(!Metrics::PanelAboveText(300, 200, 100, true, false));
    assert(Metrics::PanelAboveText(300, 100, 200, false, false));  // neither fits: a new window takes the roomier side
    assert(!Metrics::PanelAboveText(300, 200, 100, false, true));
  }

  // Plain English typing and Backspace in English mode must not query textBeforeCaret() unless
  // the run ends with a Zhuyin tone key; deactivate() and reset() must clear stale transient state.
  {
    TapShift(controller);
    assert(controller.englishMode());
    client.textBeforeCaretCalls = 0;
    for (std::string key : {"m", "a", "s", "d", "f"}) {
      assert(!controller.handleKey(Press(key)));
      client.committed += key;
    }
    assert(!controller.handleKey(Special(ProjectKey::Key::kBackspace)));
    assert(client.textBeforeCaretCalls == 0);
    // Shift down followed by deactivate() must not leave shiftAlone_ armed for a later Shift up.
    controller.handleShift(true);
    controller.deactivate();
    controller.handleShift(false);
    assert(controller.englishMode());
    // reset() clears englishRun_ so an old run cannot trigger Tab conversion later.
    for (std::string key : {"j", "i", "3"}) {
      assert(!controller.handleKey(Press(key)));
      client.committed += key;
    }
    assert(client.textBeforeCaretCalls > 0);
    controller.reset();
    assert(!controller.willHandleTab(false));
    TapShift(controller);
    assert(!controller.englishMode());
  }

  std::printf("ControllerTest passed\n");
  return 0;
}
