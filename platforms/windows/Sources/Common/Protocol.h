// Messages between the text service DLL (in every app) and the engine server,
// over a message-mode named pipe: one request, one response. Little-endian
// fields, length-prefixed UTF-8 strings.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "common/Client.h"
#include "common/GameApps.h"
#include "common/Settings.h"

namespace ProjectKey::Protocol {

// 2: kShowHint, kHideHint. 3: PanelContent::expanded, KeyEvent::numpad. 4: kDictation. 5: the server draws the
// windows (kPlace, kHideWindows), and each reply operation carries its length. 6: keyboard-style symbol table
// (PanelContent::symbolKeyboard, Request::kClickSymbol, KeyEvent::repeat).
//
// From 5 on, versions only add: a message or reply gets new fields at its end and new operations, which
// a reader of an older version skips by their length, so an app that keeps an older text service loaded
// after an update goes on typing with the new server. A reply is written in the version the text service
// wrote its message in: version 4 text services refuse any other, and read operations without lengths.
constexpr uint32_t kVersion = 6;
constexpr uint32_t kOldestVersion = 4;
constexpr uint32_t kFirstFramed = 5;
constexpr uint32_t kFirstSymbolKeyboard = 6;

enum class Request : uint8_t {
  kKeyDown = 1,       // KeyEvent
  kShift = 2,         // bool down; KeyEvent::physicalKey says which Shift (ShiftSide)
  kCapsLock = 3,
  kOtherModifier = 4,
  kDeactivate = 5,    // focus left: commit
  kReset = 6,         // the app ended the composition
  kClearChoices = 7,  // from the settings app
  kState = 8,         // nothing to do; returns the mode and appearance
  kToggleMode = 9,    // the language bar button
  kShowSettings = 10, // the server starts the settings window, outside any app container
  kReloadModels = 11, // from the settings app, after it downloaded newer models
  kClickCandidate = 12,  // row, index
  kToggleGrid = 13,      // a click on the chevron
  // a field took focus: show the current mode; down: the app has itself taken the input method away between its
  // fields (Controller::showMode)
  kShowMode = 14,
  // The advanced model (core/engine/AdvancedModel.h), which takes a few hundred milliseconds: once the
  // typing pauses the server starts it and answers at once, handled when it has started; then each
  // kRanked brings its choice once it has one, and is handled while it is still choosing. A server
  // without them answers neither as handled, so a text service stops asking.
  kPause = 15,
  kRanked = 16,
  // Dictation (Controller::dictationKey): the right Alt pressed or released (down), handled while
  // dictation is on, so the app never sees it. While a reply's kDictation shows it, each kDictated
  // (about 30 a second) brings the microphone's level to the bars and, once transcribed, what was
  // said; it is handled while this text service is still dictating. Down asks as well for what was said so
  // far, as a composition (Controller::previewDictation): the document has the focus, and the text service takes
  // the preview out of it when the app ends the composition, which one from before previews would leave
  // there and so never asks for. A server without them answers neither as handled: the key stays an Alt.
  kDictationKey = 17,
  kDictated = 18,
  // 繁/簡 switched (Controller::toggleSimplified): down from Ctrl+Shift+F, handled only while 簡體中文 and its
  // shortcut are on (Setting::kSimplified, kSimplifiedToggle); else from the language bar's menu. A server without it leaves the key to the app.
  kToggleSimplified = 19,
  kToggleFullWidth = 20,  // the language bar's menu
  // Version 5: the server draws the windows. After a reply with window operations (kShowPanel to
  // kDictation) the text service applies it to the document and sends where they go: Message::place.
  // A layout change sends it again, to move them. Its reply carries no operations.
  kPlace = 21,
  kHideWindows = 22,  // the app lost the focus
  // Deferred reranking (Controller::refine): a text service whose messages say Message::refines gets
  // its keys answered before the sentence model reads the composition, with Reply::refine set; once
  // it has applied such a reply it asks kRefine, and that reply sets the composition again if the
  // model changed it. A server without it never sets Reply::refine, so it is never asked.
  kRefine = 23,
  kScrollCandidates = 24,  // the wheel over the candidates: Message::row rows on, back when negative
  kToggleKeyboard = 25,
  kReview = 26, kFinishReview = 27,
  kOpen = 28,  // the system opened (down) or closed the input method: Controller::setOpen
  kReloadSpeech = 29,  // from the settings app: dictation, its model or its downloads changed, and the other models did not
  kToggleGame = 30,    // the language bar's menu: 遊戲模式 on or off in this app (Controller::toggleGameMode)
  kTriggerOcr = 31,    // the language bar's menu or text service: start Shottr-style screen OCR capture
  kReloadOcr = 32,     // from the settings app: OCR setting, shortcut, engine, or downloaded model changed
  kPollOcr = 33,       // text service polls for pending OCR text to insert into its focused field
  kClickSymbol = 34,   // click on the keyboard-style symbol table: row = PanelHit::Kind, index = tab or slot
};

// Where the windows go (Request::kPlace), in physical screen pixels.
struct Place {
  bool anchored = false;   // false: the document gave no position; the windows stay or hide
  int32_t left = 0, top = 0, right = 0, bottom = 0;  // the composition's first line, or the caret
  uint64_t window = 0;     // the app's window for the field; the server uses its root, for its monitor's DPI
  bool appDraws = false;   // the app draws the candidates itself (CandidateList): the window stays hidden
  uint64_t clicks = 0;     // the text service's window that takes clicks on the candidates (kClickMessage)
  bool scrolls = false;    // it takes the wheel too (kScrolled); absent from text services from before it
  uint32_t reviewPanel = 0;  // Nonzero only for clicks on a specific review preview.
  bool verticalText = false;  // vertical writing: left and right are the column's sides
};

// The server's window classes: the candidates (the name the IME requirements ask for), the mode badge and 螢幕鍵盤.
// The text service mirrors the first two in apps whose windows sit above the desktop's (TextService/Mirror.h).
constexpr const wchar_t* kCandidateClass = L"IME_Candidate_Window";
constexpr const wchar_t* kBadgeClass = L"ProjectKeyModeBadge";
constexpr const wchar_t* kKeyboardClass = L"ProjectKey.Keyboard";
// INPUT's dwExtraInfo on the keys of 螢幕鍵盤 that Message::onScreen is for.
constexpr uint32_t kOnScreenKeyTag = 0x504B4F53;  // PKOS
// The tag on the keys of its 注音 and 拼音 pages (KeyEvent::chinesePage).
constexpr uint32_t kOnScreenChineseKeyTag = 0x504B4F43;  // PKOC

// Posted to Place::clicks: wParam the PanelHit kind in the low byte and reviewPanel above it, lParam its row (high word) and index (low word).
constexpr const wchar_t* kClickMessage = L"ProjectKeyCandidateClick";
// kClickMessage's wParam for the wheel, with the rows in lParam; any other is a Metrics::PanelHit::Kind.
constexpr unsigned kScrolled = 100;
constexpr uint32_t NextReviewPanel(uint32_t current) {
  return current >= 0xffffff ? 1 : current + 1;
}
constexpr uint32_t ClickParam(uint32_t kind, uint32_t panel) {
  return (panel << 8) | kind;
}

// What the text service does with the document and windows, in order.
enum class Op : uint8_t {
  kInsertText = 1,
  kSetComposition = 2,
  kShowPanel = 3,
  kHidePanel = 4,
  kIndicator = 5,
  kBeep = 6,
  kShowHint = 7,  // the Tab hint's own window, beside the candidate window
  kHideHint = 8,
  kDictation = 9,  // DictationView, in the badge's place
};

class Writer {
 public:
  void u8(uint8_t v) { bytes_.push_back(static_cast<char>(v)); }
  void u32(uint32_t v) {
    for (int i = 0; i < 4; i++) u8(static_cast<uint8_t>(v >> (8 * i)));
  }
  void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
  void boolean(bool v) { u8(v ? 1 : 0); }
  void str(const std::string& s) {
    u32(static_cast<uint32_t>(s.size()));
    bytes_ += s;
  }
  void strings(const std::vector<std::string>& v) {
    u32(static_cast<uint32_t>(v.size()));
    for (const std::string& s : v) str(s);
  }
  void raw(const std::string& s) { bytes_ += s; }
  const std::string& bytes() const { return bytes_; }

 private:
  std::string bytes_;
};

// Reads what Writer wrote; a short or malformed message sets ok() false and reads zeros.
class Reader {
 public:
  Reader(const char* data, size_t size) : data_(data), size_(size) {}
  uint8_t u8() {
    if (pos_ + 1 > size_) return fail(), 0;
    return static_cast<uint8_t>(data_[pos_++]);
  }
  uint32_t u32() {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(u8()) << (8 * i);
    return v;
  }
  int32_t i32() { return static_cast<int32_t>(u32()); }
  bool boolean() { return u8() != 0; }
  std::string str() {
    uint32_t n = u32();
    if (n > size_ - pos_) return fail(), std::string();
    std::string s(data_ + pos_, n);
    pos_ += n;
    return s;
  }
  std::vector<std::string> strings() {
    uint32_t n = u32();
    std::vector<std::string> v;
    for (uint32_t i = 0; i < n && ok_; i++) v.push_back(str());
    return v;
  }
  bool ok() const { return ok_; }
  bool more() const { return pos_ < size_; }

 private:
  void fail() { ok_ = false; pos_ = size_; }
  const char* data_;
  size_t size_;
  size_t pos_ = 0;
  bool ok_ = true;
};

inline void WriteKey(Writer& w, const KeyEvent& e) {
  w.u8(static_cast<uint8_t>(e.key));
  w.str(e.characters);
  w.u8(static_cast<uint8_t>(int{e.shift} | int{e.control} << 1 | int{e.alt} << 2 | int{e.win} << 3 | int{e.capsLock} << 4 |
                            int{e.isP} << 5 | int{e.numpad} << 6 | int{e.dead} << 7));
}

inline KeyEvent ReadKey(Reader& r) {
  KeyEvent e;
  e.key = static_cast<Key>(r.u8());
  e.characters = r.str();
  uint8_t flags = r.u8();
  e.shift = flags & 1;
  e.control = flags & 2;
  e.alt = flags & 4;
  e.win = flags & 8;
  e.capsLock = flags & 16;
  e.isP = flags & 32;
  e.numpad = flags & 64;
  e.dead = flags & 128;
  return e;
}

inline void WriteComposition(Writer& w, const Composition& c) {
  w.str(c.text);
  w.u32(c.caret);
  w.u32(c.activeStart);
  w.u32(c.activeLength);
  w.u32(c.replaceBefore);
}

// After the composition's fields, in framed replies only, whose older readers skip what follows them.
inline void WritePreedit(Writer& w, const Composition& c) {
  if (c.typed.empty() && c.sentence.empty() && !c.pendingZhuyin) return;
  w.str(c.typed);
  w.u32(c.typedCaret);
  w.str(c.sentence);
  if (c.pendingZhuyin) w.u32(c.pendingZhuyin);
}

inline Composition ReadComposition(Reader& r) {
  Composition c;
  c.text = r.str();
  c.caret = r.u32();
  c.activeStart = r.u32();
  c.activeLength = r.u32();
  c.replaceBefore = r.u32();
  if (r.more()) {  // absent from a server from before the preedit compartment, and without a composition
    c.typed = r.str();
    c.typedCaret = r.u32();
    c.sentence = r.str();
    if (r.more()) c.pendingZhuyin = r.u32();
  }
  return c;
}

inline void WriteDictation(Writer& w, const DictationView& d) {
  w.u8(static_cast<uint8_t>(d.state));
  w.u32(static_cast<uint32_t>(d.bars.size()));
  for (float bar : d.bars) w.u32(static_cast<uint32_t>(std::lround(std::clamp(bar, 0.f, 1.f) * 1000)));
  w.str(d.label);
}

inline DictationView ReadDictation(Reader& r) {
  DictationView d;
  d.state = static_cast<DictationView::State>(std::min<uint8_t>(r.u8(), DictationView::kTranscribing));
  uint32_t n = std::min<uint32_t>(r.u32(), 64);
  for (uint32_t i = 0; i < n && r.ok(); i++) d.bars.push_back(std::min(r.u32(), 1000u) / 1000.f);
  d.label = r.str();
  return d;
}

inline void WritePanel(Writer& w, const PanelContent& p) {
  w.strings(p.segments);
  w.u32(static_cast<uint32_t>(p.doubtful.size()));
  for (bool d : p.doubtful) w.boolean(d);
  w.i32(p.activeSegment);
  w.str(p.pendingReading);
  w.u32(p.caret);
  w.boolean(p.showsProof);
  w.str(p.keyHint);
  w.str(p.replacedText);
  w.u32(static_cast<uint32_t>(p.rows.size()));
  for (const auto& row : p.rows) w.strings(row);
  w.i32(p.selectedRow);
  w.i32(p.selection);
  w.str(p.pageLabel);
  w.boolean(p.expanded);
}

inline void WriteSymbolKeyboard(Writer& w, const SymbolKeyboardView& s) {
  w.strings(s.tabs);
  w.i32(s.activeTab);
  w.u32(static_cast<uint32_t>(kSymbolSlotCount));
  for (const std::string& sym : s.symbols) w.str(sym);
  w.i32(s.selectedSlot);
  w.boolean(s.pinned);
}

inline std::optional<SymbolKeyboardView> ReadSymbolKeyboard(Reader& r) {
  SymbolKeyboardView s;
  s.tabs = r.strings();
  if (s.tabs.size() > kMaxSymbolPages) s.tabs.resize(kMaxSymbolPages);
  s.activeTab = r.i32();
  uint32_t count = r.u32();
  if (count != static_cast<uint32_t>(kSymbolSlotCount)) return std::nullopt;
  for (int i = 0; i < kSymbolSlotCount && r.ok(); ++i) s.symbols[i] = r.str();
  s.selectedSlot = std::clamp(r.i32(), 0, kSymbolSlotCount - 1);
  s.pinned = r.boolean();
  if (!r.ok() || s.tabs.empty()) return std::nullopt;
  s.activeTab = std::clamp(s.activeTab, 0, static_cast<int>(s.tabs.size()) - 1);
  return s;
}

inline PanelContent ReadPanel(Reader& r) {
  PanelContent p;
  p.segments = r.strings();
  uint32_t n = r.u32();
  for (uint32_t i = 0; i < n && r.ok(); i++) p.doubtful.push_back(r.boolean());
  p.doubtful.resize(p.segments.size());
  p.activeSegment = r.i32();
  p.pendingReading = r.str();
  p.caret = r.u32();
  p.showsProof = r.boolean();
  p.keyHint = r.str();
  p.replacedText = r.str();
  uint32_t rows = r.u32();
  for (uint32_t i = 0; i < rows && r.ok(); i++) p.rows.push_back(r.strings());
  p.selectedRow = r.i32();
  p.selection = r.i32();
  p.pageLabel = r.str();
  p.expanded = r.boolean();
  if (r.more()) {
    if (auto sk = ReadSymbolKeyboard(r)) p.symbolKeyboard = std::make_shared<SymbolKeyboardView>(std::move(*sk));
  }
  return p;
}

// The Shift a kShift is from, by the Linux input codes the text service gives KeyEvent::physicalKey.
constexpr uint8_t kLeftShiftCode = 42, kRightShiftCode = 54;
inline ShiftKey ShiftSide(const KeyEvent& key) {
  return key.physicalKey == kRightShiftCode ? ShiftKey::kRight : key.physicalKey == kLeftShiftCode ? ShiftKey::kLeft : ShiftKey::kEither;
}

struct Message {
  Request type = Request::kState;
  KeyEvent key;         // kKeyDown
  bool down = false;    // kShift, kDictationKey, kDictated, kToggleSimplified, kOpen, kShowMode
  std::string context;  // kKeyDown: text before the caret, for Tab in 英 and for a composition the key may start in 中
  int row = 0, index = 0;  // kClickCandidate; row: kScrollCandidates
  Place place;             // kPlace
  bool refines = false;    // as read: the text service asks kRefine after a reply with Reply::refine
  bool reviewable = false;
  bool pollsRefine = false;
  bool contextUnknown = false;  // kKeyDown: the app shows no text before the caret, so an empty context says nothing (Client::knowsTextBeforeCaret)
  FieldKind fieldKind = FieldKind::kNormal;  // kShowMode: semantic kind of the focused field
  bool onScreen = false;  // kKeyDown: 螢幕鍵盤 sent it (kOnScreenKeyTag): its 送出, or text for the app as it is
  uint32_t version = kVersion;  // as read: the version the text service wrote it in
};

inline std::string WriteMessage(const Message& m) {
  Writer w;
  w.u32(kVersion);
  w.u8(static_cast<uint8_t>(m.type));
  WriteKey(w, m.key);
  w.boolean(m.down);
  w.str(m.context);
  w.i32(m.row);
  w.i32(m.index);
  w.u8(static_cast<uint8_t>(m.key.digitKey));
  w.boolean(m.place.anchored);
  w.i32(m.place.left);
  w.i32(m.place.top);
  w.i32(m.place.right);
  w.i32(m.place.bottom);
  w.u32(static_cast<uint32_t>(m.place.window));
  w.u32(static_cast<uint32_t>(m.place.window >> 32));
  w.boolean(m.place.appDraws);
  w.u32(static_cast<uint32_t>(m.place.clicks));
  w.u32(static_cast<uint32_t>(m.place.clicks >> 32));
  w.boolean(true);  // refines
  w.boolean(m.place.scrolls);
  w.boolean(m.key.emojiList);
  const bool hasFieldKind = m.fieldKind != FieldKind::kNormal;
  const bool hasUnlocked = !m.key.unlocked.empty();
  const bool hasChinesePage = m.key.chinesePage || hasUnlocked;
  const bool hasOnScreen = m.onScreen || hasChinesePage;
  const bool hasVerticalText = m.place.verticalText || hasOnScreen;
  const bool hasRepeat = m.key.repeat || hasVerticalText;
  if (m.key.physicalKey || m.reviewable || m.place.reviewPanel || m.pollsRefine || m.contextUnknown || hasFieldKind || hasRepeat) w.u8(m.key.physicalKey);
  if (m.reviewable || m.place.reviewPanel || m.pollsRefine || m.contextUnknown || hasFieldKind || hasRepeat) w.boolean(m.reviewable);
  if (m.place.reviewPanel || m.pollsRefine || m.contextUnknown || hasFieldKind || hasRepeat) w.u32(m.place.reviewPanel);
  if (m.pollsRefine || m.contextUnknown || hasFieldKind || hasRepeat) w.boolean(m.pollsRefine);
  if (m.contextUnknown || hasFieldKind || hasRepeat) w.boolean(m.contextUnknown);
  if (hasFieldKind || hasRepeat) w.u8(static_cast<uint8_t>(m.fieldKind));
  if (hasRepeat) w.boolean(m.key.repeat);
  if (hasVerticalText) w.boolean(m.place.verticalText);
  if (hasOnScreen) w.boolean(m.onScreen);
  if (hasChinesePage) w.boolean(m.key.chinesePage);
  if (hasUnlocked) w.str(m.key.unlocked);
  return w.bytes();
}

inline bool ReadMessage(const std::string& bytes, Message& m) {
  Reader r(bytes.data(), bytes.size());
  m.version = r.u32();
  if (m.version < kOldestVersion) return false;
  m.type = static_cast<Request>(r.u8());
  m.key = ReadKey(r);
  m.down = r.boolean();
  m.context = r.str();
  // Absent from apps still running a text service from before clicks, which kVersion must not turn away.
  if (r.more()) {
    m.row = r.i32();
    m.index = r.i32();
  }
  // Absent as well from those before the digit key, which pick nothing with Shift and a digit.
  if (r.more()) m.key.digitKey = static_cast<char>(r.u8());
  if (r.more()) {
    m.place.anchored = r.boolean();
    m.place.left = r.i32();
    m.place.top = r.i32();
    m.place.right = r.i32();
    m.place.bottom = r.i32();
    m.place.window = r.u32();
    m.place.window |= static_cast<uint64_t>(r.u32()) << 32;
    m.place.appDraws = r.boolean();
    m.place.clicks = r.u32();
    m.place.clicks |= static_cast<uint64_t>(r.u32()) << 32;
  }
  if (r.more()) m.refines = r.boolean();  // absent from a text service from before deferred reranking
  if (r.more()) m.place.scrolls = r.boolean();
  if (r.more()) m.key.emojiList = r.boolean();
  if (r.more()) m.key.physicalKey = r.u8();
  if (r.more()) m.reviewable = r.boolean();
  m.place.reviewPanel = r.more() ? r.u32() : 0;
  if (r.more()) m.pollsRefine = r.boolean();
  if (r.more()) m.contextUnknown = r.boolean();  // absent from a text service from before it: the context counts as known
  if (r.more()) m.fieldKind = static_cast<FieldKind>(std::min<uint8_t>(r.u8(), static_cast<uint8_t>(FieldKind::kLatin)));
  if (r.more()) m.key.repeat = r.boolean();
  if (r.more()) m.place.verticalText = r.boolean();  // absent from a text service from before vertical writing
  if (r.more()) m.onScreen = r.boolean();
  if (r.more()) m.key.chinesePage = r.boolean();
  if (r.more()) m.key.unlocked = r.str();  // absent as well when Caps Lock does not change the key
  return r.ok();
}

struct Operation {
  Op op = Op::kBeep;
  std::string text;          // kInsertText, kIndicator
  Composition composition;   // kSetComposition
  PanelContent panel;        // kShowPanel, kShowHint
  DictationView dictation;   // kDictation
};

// Whether the key was taken, the state the text service shows, and what to do.
struct Reply {
  bool handled = false;
  bool englishMode = false;
  int appearance = 0;  // Setting::kAppearance
  int columns = kGridColumns;  // PanelContent::columns of every panel here; sent after the operations, so a text service without it still reads the reply
  bool widthOffered = true;  // older servers always offered the menu item
  bool fullWidth = false;      // sent last, likewise
  bool simplified = false;     // what goes to the app is Simplified (WritesSimplified), after the excluding flag; absent from older servers
  std::string update;          // a newer release for the language bar's menu (Setting::kCheckForUpdates), empty for none; likewise
  bool simplifiedOffered = true;  // Setting::kSimplified: the menu offers 繁/簡; absent from older servers, which always offered it
  bool romanized = false;         // the layout in use (KeyboardLayoutInUse) is a romanization, so the icon shows 拼 for ㄅ; likewise
  int themeColor = 0;                  // Setting::kThemeColor, resolved by the text service (ThemeOf); last, likewise
  uint32_t customThemeColor = 0x14806f;  // Setting::kCustomThemeColor, with it
  bool capsLockSwitch = false;  // Caps Lock switches 中/英 (SwitchesMode), so its light shows 英; last, likewise
  bool refine = false;          // the sentence model has yet to read the composition: ask kRefine; likewise
  bool japanese = false;        // 日 mode (JapaneseModeActive), so the button shows あ; last, likewise
  std::vector<Operation> operations;
  std::string reviewText, replacement;
  // 遊戲模式 in this app; absent from older servers. Suspended, the reply says 英 whatever the mode is.
  GameState game = GameState::kNotOffered;
  int cangjie = 0;  // in 倉 mode, Setting::kCangjie (1 倉, 2 速), 0 otherwise; last, likewise
};

// In `version`, the one the text service wrote its message in, or kVersion if newer.
inline std::string WriteReply(const Reply& reply, uint32_t version = kVersion) {
  version = std::min(version, kVersion);
  Writer w;
  w.u32(version);
  w.boolean(reply.handled);
  w.boolean(reply.englishMode);
  w.i32(reply.appearance);
  w.u32(static_cast<uint32_t>(reply.operations.size()));
  for (const Operation& o : reply.operations) {
    w.u8(static_cast<uint8_t>(o.op));
    Writer payload;
    switch (o.op) {
      case Op::kInsertText:
      case Op::kIndicator: payload.str(o.text); break;
      case Op::kSetComposition:
        WriteComposition(payload, o.composition);
        if (version >= kFirstFramed) WritePreedit(payload, o.composition);
        break;
      case Op::kShowPanel:
        WritePanel(payload, o.panel);
        if (version >= kFirstSymbolKeyboard && o.panel.symbolKeyboard) WriteSymbolKeyboard(payload, *o.panel.symbolKeyboard);
        break;
      case Op::kShowHint: WritePanel(payload, o.panel); break;
      case Op::kDictation: WriteDictation(payload, o.dictation); break;
      default: break;
    }
    if (version >= kFirstFramed) {
      w.str(payload.bytes());
    } else {
      w.raw(payload.bytes());
    }
  }
  w.i32(reply.columns);
  w.boolean(reply.fullWidth);
  // Not in each panel, so the panels' layout, which kVersion covers, stays as it was.
  w.boolean(std::any_of(reply.operations.begin(), reply.operations.end(), [](const Operation& o) { return o.panel.excluding; }));
  w.boolean(reply.simplified);
  w.str(reply.update);
  w.boolean(reply.simplifiedOffered);
  w.boolean(reply.romanized);
  w.i32(reply.themeColor);
  w.u32(reply.customThemeColor);
  w.boolean(reply.capsLockSwitch);
  w.boolean(reply.refine);
  w.boolean(reply.japanese);
  w.boolean(reply.widthOffered);
  w.str(reply.reviewText);
  w.str(reply.replacement);
  w.u8(static_cast<uint8_t>(reply.game));
  w.i32(reply.cangjie);
  return w.bytes();
}

inline bool ReadReply(const std::string& bytes, Reply& reply) {
  Reader r(bytes.data(), bytes.size());
  uint32_t version = r.u32();
  if (version < kFirstFramed) return false;  // a server from before 5, which draws the windows itself
  reply.handled = r.boolean();
  reply.englishMode = r.boolean();
  reply.appearance = r.i32();
  uint32_t n = r.u32();
  for (uint32_t i = 0; i < n && r.ok(); i++) {
    Operation o;
    o.op = static_cast<Op>(r.u8());
    std::string payload = r.str();
    Reader p(payload.data(), payload.size());
    switch (o.op) {
      case Op::kInsertText:
      case Op::kIndicator: o.text = p.str(); break;
      case Op::kSetComposition: o.composition = ReadComposition(p); break;
      case Op::kShowPanel:
      case Op::kShowHint: o.panel = ReadPanel(p); break;
      case Op::kDictation: o.dictation = ReadDictation(p); break;
      case Op::kHidePanel:
      case Op::kBeep:
      case Op::kHideHint: break;
      default: continue;  // from a newer server: skipped
    }
    if (!p.ok()) return false;
    reply.operations.push_back(std::move(o));
  }
  if (r.more()) reply.columns = r.i32();  // absent from a server from before 9 columns
  if (r.more()) reply.fullWidth = r.boolean();  // and from one from before full-width
  bool excluding = r.more() && r.boolean();  // and the one before the question of excluding a word
  for (Operation& o : reply.operations) o.panel.excluding = excluding;
  if (r.more()) reply.simplified = r.boolean();
  if (r.more()) reply.update = r.str();
  if (r.more()) reply.simplifiedOffered = r.boolean();
  if (r.more()) reply.romanized = r.boolean();
  if (r.more()) {
    reply.themeColor = r.i32();
    reply.customThemeColor = r.u32();
  }
  if (r.more()) reply.capsLockSwitch = r.boolean();
  if (r.more()) reply.refine = r.boolean();
  if (r.more()) reply.japanese = r.boolean();
  if (r.more()) reply.widthOffered = r.boolean();
  if (r.more()) { reply.reviewText = r.str(); reply.replacement = r.str(); }
  if (r.more()) reply.game = static_cast<GameState>(std::min<uint8_t>(r.u8(), static_cast<uint8_t>(GameState::kChatting)));
  if (r.more()) reply.cangjie = r.i32();
  for (Operation& o : reply.operations) o.panel.columns = reply.columns;
  return r.ok();
}

}  // namespace ProjectKey::Protocol
