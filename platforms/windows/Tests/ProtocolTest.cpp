// The pipe protocol between the text service and the engine server: a reply
// survives the round trip, and every truncation of it, as a misbehaving peer
// might send, is rejected without reading past the end.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "Common/AltGr.h"
#include "Common/DictationKey.h"
#include "Common/Games.h"
#include "Common/Protocol.h"
#include "Common/ReviewRange.h"

using namespace ProjectKey;

int main() {
  {
    Protocol::Message poll{Protocol::Request::kRefine}, decoded;
    poll.pollsRefine = true;
    auto bytes = Protocol::WriteMessage(poll);
    assert(Protocol::ReadMessage(bytes, decoded) && decoded.pollsRefine && !decoded.reviewable && !decoded.key.physicalKey &&
           !decoded.place.reviewPanel);
    bytes.pop_back();
    Protocol::Message legacy;
    assert(Protocol::ReadMessage(bytes, legacy) && !legacy.pollsRefine && !legacy.place.reviewPanel);
  }
  {
    Protocol::Message key{Protocol::Request::kKeyDown}, decoded;
    key.contextUnknown = true;
    auto bytes = Protocol::WriteMessage(key);
    assert(Protocol::ReadMessage(bytes, decoded) && decoded.contextUnknown && !decoded.pollsRefine && !decoded.reviewable);
    bytes.pop_back();  // from a text service before it: the context counts as known
    Protocol::Message legacy;
    assert(Protocol::ReadMessage(bytes, legacy) && !legacy.contextUnknown);
    key.contextUnknown = false;
    Protocol::Message known;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(key), known) && !known.contextUnknown);
  }
  {
    Protocol::Message show{Protocol::Request::kShowMode}, decoded;
    show.fieldKind = FieldKind::kLatin;
    auto bytes = Protocol::WriteMessage(show);
    assert(Protocol::ReadMessage(bytes, decoded) && decoded.fieldKind == FieldKind::kLatin && !decoded.contextUnknown && !decoded.pollsRefine);
    bytes.pop_back();  // older text service without fieldKind: defaults to kNormal
    Protocol::Message legacy;
    assert(Protocol::ReadMessage(bytes, legacy) && legacy.fieldKind == FieldKind::kNormal);
    show.fieldKind = FieldKind::kNormal;
    Protocol::Message normal;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(show), normal) && normal.fieldKind == FieldKind::kNormal);
  }
  {
    Protocol::Message text{Protocol::Request::kKeyDown}, decoded;
    text.onScreen = true;
    auto bytes = Protocol::WriteMessage(text);
    assert(Protocol::ReadMessage(bytes, decoded) && decoded.onScreen && !decoded.key.repeat && !decoded.contextUnknown);
    bytes.pop_back();  // from a text service before it: a key
    Protocol::Message legacy;
    assert(Protocol::ReadMessage(bytes, legacy) && !legacy.onScreen);
  }
  {
    // 螢幕鍵盤's fields come after vertical writing's: a text service from before the keyboard ends there.
    Protocol::Message vertical{Protocol::Request::kKeyDown}, decoded;
    vertical.place.verticalText = true;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(vertical), decoded) && decoded.place.verticalText && !decoded.onScreen);
  }
  {
    Protocol::Message page{Protocol::Request::kKeyDown}, decoded;
    page.key.chinesePage = true;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(page), decoded) && decoded.key.chinesePage && !decoded.onScreen);
  }
  {
    // Use explicit UTF-16 units even when running this test on Linux.
    std::wstring emoji{0xd83d, 0xde00};
    std::wstring prefix = emoji + L"城市與 GitHub ";
    auto edit = ChangedRange(prefix + L"城市。", prefix + L"程式。");
    assert(edit.prefix == prefix.size() && edit.suffix == 1);
    edit = ChangedRange(L"城市", L"程式");
    assert(!edit.prefix && !edit.suffix);
    edit = ChangedRange(L"前文後", L"前文字後");
    assert(edit.prefix == 2 && edit.suffix == 1);
    edit = ChangedRange(emoji, std::wstring{0xd83d, 0xde01});
    assert(!edit.prefix && !edit.suffix);
    edit = ChangedRange(emoji, std::wstring{0xd840, 0xde00});
    assert(!edit.prefix && !edit.suffix);
  }
  {
    Protocol::Message commit{Protocol::Request::kKeyDown}, decoded;
    commit.reviewable = true;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(commit), decoded) && decoded.reviewable);
    assert(!decoded.key.physicalKey);
    Protocol::Reply review, read;
    review.reviewText = "😀我用 GitHub 開發這個城市";
    review.replacement = "😀我用 GitHub 開發這個程式";
    auto packet = Protocol::WriteReply(review);
    assert(Protocol::ReadReply(packet, read));
    assert(read.reviewText == review.reviewText && read.replacement == review.replacement);
    packet.resize(packet.size() - 5);  // a server from before 遊戲模式, and 倉頡 after it
    read = {};
    assert(Protocol::ReadReply(packet, read) && read.replacement == review.replacement && read.game == GameState::kNotOffered);
    packet.pop_back();
    assert(!Protocol::ReadReply(packet, read));
    // In its place without a review too.
    Protocol::Reply playing;
    playing.game = GameState::kSuspended;
    read = {};
    assert(Protocol::ReadReply(Protocol::WriteReply(playing), read) && read.game == GameState::kSuspended && read.reviewText.empty());
  }
  Protocol::Reply reply;
  reply.handled = true;
  reply.englishMode = true;
  reply.appearance = 2;
  Protocol::Operation show;
  show.op = Protocol::Op::kShowPanel;
  show.panel.segments = {"我們", "好"};
  show.panel.doubtful = {false, true};
  show.panel.rows = {{"好", "號"}, {"耗"}};
  show.panel.pageLabel = "1/2";
  show.panel.expanded = true;
  reply.columns = 9;
  reply.simplified = true;
  reply.update = "0.10.1";
  reply.simplifiedOffered = false;
  reply.romanized = true;
  reply.themeColor = 8;
  reply.customThemeColor = 0xd4a017;
  reply.capsLockSwitch = true;
  reply.refine = true;
  reply.japanese = true;
  reply.widthOffered = false;
  Protocol::Operation compose;
  compose.op = Protocol::Op::kSetComposition;
  compose.composition.text = "我們好";
  compose.composition.caret = 3;
  Protocol::Operation hint;
  hint.op = Protocol::Op::kShowHint;
  hint.panel.segments = {"ja"};
  hint.panel.replacedText = "我ㄇ";
  hint.panel.keyHint = "Tab";
  reply.operations = {{Protocol::Op::kInsertText, "ㄅ"}, compose, show, hint, {Protocol::Op::kHideHint}};
  std::string bytes = Protocol::WriteReply(reply);
  // As a server from before 遊戲模式: without the review's two empty texts, the game's state and 倉頡.
  bytes.resize(bytes.size() - 13);
  Protocol::Reply read;
  assert(Protocol::ReadReply(bytes, read) && read.handled && read.englishMode && read.appearance == 2);
  assert(read.operations.size() == 5 && read.operations[0].text == "ㄅ");
  assert(read.operations[1].composition.text == "我們好" && read.operations[1].composition.caret == 3);
  assert(read.operations[2].panel.rows == show.panel.rows && read.operations[2].panel.doubtful == show.panel.doubtful);
  assert(read.operations[2].panel.expanded && read.operations[2].panel.columns == 9);
  assert(read.operations[3].op == Protocol::Op::kShowHint && read.operations[3].panel.replacedText == "我ㄇ");
  assert(read.operations[4].op == Protocol::Op::kHideHint && read.simplified && read.update == "0.10.1" &&
         !read.simplifiedOffered && read.romanized && read.themeColor == 8 && read.customThemeColor == 0xd4a017 &&
         read.capsLockSwitch && read.refine && read.japanese && !read.widthOffered);
  assert(read.cangjie == 0);
  // 倉 comes after the review's texts, which are written empty then: a text service from before it reads those and stops.
  for (std::string review : {"", "我們"}) {
    Protocol::Reply cangjie = reply;
    cangjie.cangjie = 2;
    cangjie.reviewText = review;
    Protocol::Reply readCangjie, older;
    std::string tail = Protocol::WriteReply(cangjie);
    assert(Protocol::ReadReply(tail, readCangjie) && readCangjie.cangjie == 2 && readCangjie.reviewText == review && readCangjie.replacement.empty());
    assert(Protocol::ReadReply(tail.substr(0, tail.size() - 4), older) && older.cangjie == 0 && older.reviewText == review);
  }
  bytes.pop_back();
  Protocol::Reply withoutWidthFlag;
  assert(Protocol::ReadReply(bytes, withoutWidthFlag) && withoutWidthFlag.japanese && withoutWidthFlag.widthOffered);
  // A server from before 日 mode (1 byte less) is never in it.
  bytes.pop_back();
  Protocol::Reply withoutJapanese;
  assert(Protocol::ReadReply(bytes, withoutJapanese) && withoutJapanese.refine && !withoutJapanese.japanese);
  // A server from before deferred reranking (1 byte less) never asks to be asked kRefine; the lengths below are its.
  bytes.pop_back();
  Protocol::Reply withoutRefine;
  assert(Protocol::ReadReply(bytes, withoutRefine) && withoutRefine.capsLockSwitch && !withoutRefine.refine);
  // As a server from before the columns (28 bytes less), before full-width (24 less), before the
  // question of excluding (23 less), before 簡體中文 (22 less), before the update check (21 less:
  // the version and its length), before 簡體中文 became a switch of its own (11 less), before the
  // romanizations (10 less), before 主題色 (9 less) or before the Caps Lock light (1 less) replies,
  // and otherwise cut short.
  Protocol::Reply withoutColumns;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 28), withoutColumns) && withoutColumns.columns == ProjectKey::kGridColumns &&
         withoutColumns.operations[2].panel.columns == ProjectKey::kGridColumns);
  Protocol::Reply withoutFullWidth;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 24), withoutFullWidth) && withoutFullWidth.columns == 9 && !withoutFullWidth.fullWidth);
  Protocol::Reply withoutExcluding;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 23), withoutExcluding) && !withoutExcluding.operations[2].panel.excluding);
  Protocol::Reply withoutSimplified;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 22), withoutSimplified) && !withoutSimplified.simplified);
  Protocol::Reply withoutUpdate;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 21), withoutUpdate) && withoutUpdate.simplified && withoutUpdate.update.empty());
  Protocol::Reply withoutOffered;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 11), withoutOffered) && withoutOffered.update == "0.10.1" &&
         withoutOffered.simplifiedOffered);
  Protocol::Reply withoutRomanized;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 10), withoutRomanized) && !withoutRomanized.simplifiedOffered &&
         !withoutRomanized.romanized);
  Protocol::Reply withoutTheme;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 9), withoutTheme) && withoutTheme.romanized && withoutTheme.themeColor == 0 &&
         withoutTheme.customThemeColor == 0x14806f);
  Protocol::Reply withoutCapsLock;
  assert(Protocol::ReadReply(bytes.substr(0, bytes.size() - 1), withoutCapsLock) && withoutCapsLock.customThemeColor == 0xd4a017 &&
         !withoutCapsLock.capsLockSwitch);
  for (size_t length = 0; length < bytes.size(); length++) {
    Protocol::Reply partial;
    bool whole = length == bytes.size() - 28 || length == bytes.size() - 24 || length == bytes.size() - 23 || length == bytes.size() - 22 ||
                 length == bytes.size() - 21 || length == bytes.size() - 11 || length == bytes.size() - 10 ||
                 length == bytes.size() - 9 || length == bytes.size() - 1;
    if (!whole) assert(!Protocol::ReadReply(bytes.substr(0, length), partial));
  }
  // A text service of version 4 reads operations without lengths, and refuses any other version; one of
  // version 5 on refuses a server that draws nothing for it, from before 5.
  std::string old = Protocol::WriteReply(reply, 4);
  assert(old.size() + 4 * reply.operations.size() == bytes.size() + 3 + 13 && old[0] == 4);
  assert(!Protocol::ReadReply(old, read));
  // A newer server: its version, and an operation this one does not know, skipped by its length.
  Protocol::Reply newer = reply;
  Protocol::Operation unknown;
  unknown.op = static_cast<Protocol::Op>(99);
  newer.operations.insert(newer.operations.begin() + 1, unknown);
  std::string newerBytes = Protocol::WriteReply(newer);
  newerBytes[0] = static_cast<char>(Protocol::kVersion + 1);
  Protocol::Reply readNewer;
  assert(Protocol::ReadReply(newerBytes, readNewer) && readNewer.operations.size() == 5 &&
         readNewer.operations[1].composition.text == "我們好");

  // What is being composed travels after the composition, which version 4 text services never get.
  Protocol::Operation preedit;
  preedit.op = Protocol::Op::kSetComposition;
  preedit.composition = {"\u3000", 0, 0, 0, 0, "ce shi", 6, "測試"};
  Protocol::Reply composing;
  composing.operations = {preedit};
  Protocol::Reply readComposing;
  assert(Protocol::ReadReply(Protocol::WriteReply(composing), readComposing) && readComposing.operations.size() == 1);
  const Composition& sent = readComposing.operations[0].composition;
  assert(sent.typed == "ce shi" && sent.typedCaret == 6 && sent.sentence == "測試");
  assert(Protocol::WriteReply(composing, 4).find("ce shi") == std::string::npos);

  assert(sent.panelCaret() == 0 && sent.pendingZhuyin == 0);
  composing.operations[0].composition = {"你ㄏㄠ", 3, 0, 0, 0, "你ㄏㄠ", 3, "你ㄏㄠ", 2};
  readComposing = {};
  assert(Protocol::ReadReply(Protocol::WriteReply(composing), readComposing));
  const auto& inlineText = readComposing.operations[0].composition;
  assert(inlineText.caret == 3 && inlineText.panelCaret() == 1 && inlineText.typedCaret == 3);

  // Dictation's bars and label.
  Protocol::Reply dictating;
  Protocol::Operation dictation;
  dictation.op = Protocol::Op::kDictation;
  dictation.dictation = {DictationView::kRecording, {0, 0.5f, 1, 2}, "0:09"};
  dictating.operations = {dictation};
  Protocol::Reply readDictating;
  assert(Protocol::ReadReply(Protocol::WriteReply(dictating), readDictating) && readDictating.operations.size() == 1);
  const DictationView& view = readDictating.operations[0].dictation;
  assert(view.state == DictationView::kRecording && view.label == "0:09");
  assert((view.bars == std::vector<float>{0, 0.5f, 1, 1}));  // within 0 to 1

  Protocol::Message message{Protocol::Request::kShift, {}, true, "abc"};
  bytes = Protocol::WriteMessage(message);
  Protocol::Message readMessage;
  assert(Protocol::ReadMessage(bytes, readMessage) && readMessage.type == Protocol::Request::kShift && readMessage.context == "abc");
  // A text service from before the wheel (1 byte less) gets no kScrolled.
  assert(readMessage.refines && !readMessage.place.scrolls);
  // #73: a kShift says which Shift it is from; one without (an older text service's) may be either.
  assert(Protocol::ShiftSide(readMessage.key) == ShiftKey::kEither);
  Protocol::Message rightShift{Protocol::Request::kShift, {}, true};
  rightShift.key.physicalKey = Protocol::kRightShiftCode;
  Protocol::Message readRightShift;
  assert(Protocol::ReadMessage(Protocol::WriteMessage(rightShift), readRightShift) && Protocol::ShiftSide(readRightShift.key) == ShiftKey::kRight);
  Protocol::Message preview{Protocol::Request::kPlace}, decoded;
  preview.place.reviewPanel = Protocol::NextReviewPanel(0);
  assert(Protocol::ReadMessage(Protocol::WriteMessage(preview), decoded));
  auto previewClick = Protocol::ClickParam(1, decoded.place.reviewPanel);
  assert((previewClick & 0xff) == 1 && (previewClick >> 8) == preview.place.reviewPanel);
  assert((previewClick >> 8) != Protocol::NextReviewPanel(preview.place.reviewPanel));
  assert(Protocol::NextReviewPanel(0xffffff) == 1 && Protocol::ClickParam(1, 0) == 1);

  Protocol::Message scrolls{Protocol::Request::kPlace};
  scrolls.place.scrolls = true;
  Protocol::Message readScrolls;
  assert(Protocol::ReadMessage(Protocol::WriteMessage(scrolls), readScrolls) && readScrolls.place.scrolls);
  bytes.pop_back();
  Protocol::Message withoutEmoji;
  assert(Protocol::ReadMessage(bytes, withoutEmoji) && withoutEmoji.refines && !withoutEmoji.place.scrolls &&
         !withoutEmoji.key.emojiList);
  bytes.pop_back();
  Protocol::Message withoutScrolls;
  assert(Protocol::ReadMessage(bytes, withoutScrolls) && withoutScrolls.refines && !withoutScrolls.place.scrolls);
  // One from before deferred reranking (1 byte less again) gets its keys reranked as they are typed; the lengths below are its.
  bytes.pop_back();
  Protocol::Message withoutRefines;
  assert(Protocol::ReadMessage(bytes, withoutRefines) && !withoutRefines.refines);
  // Without the place, the digit key, or the click's row and index too, as text services from before them send
  // it, and otherwise cut short.
  size_t withoutPlace = bytes.size() - 34, withoutDigit = withoutPlace - 1, withoutClick = withoutDigit - 8;
  assert(Protocol::ReadMessage(bytes.substr(0, withoutPlace), readMessage) && readMessage.context == "abc" && !readMessage.place.anchored);
  assert(Protocol::ReadMessage(bytes.substr(0, withoutDigit), readMessage) && readMessage.context == "abc");
  assert(Protocol::ReadMessage(bytes.substr(0, withoutClick), readMessage) && readMessage.context == "abc");
  for (size_t length = 0; length < bytes.size(); length++) {
    if (length != withoutPlace && length != withoutDigit && length != withoutClick) {
      assert(!Protocol::ReadMessage(bytes.substr(0, length), readMessage));
    }
  }
  // The version it was written in: 4 from text services that draw the windows themselves, newer ones
  // read as far as this one knows; none before 4.
  assert(readMessage.version == Protocol::kVersion);
  std::string versioned = bytes;
  versioned[0] = 4;
  assert(Protocol::ReadMessage(versioned, readMessage) && readMessage.version == 4);
  versioned[0] = 9;
  assert(Protocol::ReadMessage(versioned + "later", readMessage) && readMessage.version == 9 && readMessage.context == "abc");
  versioned[0] = 3;
  assert(!Protocol::ReadMessage(versioned, readMessage));
  Protocol::Message place{Protocol::Request::kPlace};
  place.place = {true, -10, 20, 30, 44, 0x1234567890abcdefull, true, 0xfedcba0987654321ull};
  assert(Protocol::ReadMessage(Protocol::WriteMessage(place), readMessage) && readMessage.type == Protocol::Request::kPlace);
  assert(readMessage.place.anchored && readMessage.place.left == -10 && readMessage.place.top == 20 && readMessage.place.right == 30 &&
         readMessage.place.bottom == 44 && readMessage.place.window == 0x1234567890abcdefull && readMessage.place.appDraws &&
         readMessage.place.clicks == 0xfedcba0987654321ull);
  Protocol::Message click{Protocol::Request::kClickCandidate};
  click.row = 2;
  click.index = 3;
  assert(Protocol::ReadMessage(Protocol::WriteMessage(click), readMessage) && readMessage.row == 2 && readMessage.index == 3);
  Protocol::Message scroll{Protocol::Request::kScrollCandidates};
  scroll.row = -2;
  assert(Protocol::ReadMessage(Protocol::WriteMessage(scroll), readMessage) && readMessage.type == Protocol::Request::kScrollCandidates &&
         readMessage.row == -2);
  Protocol::Message keypad{Protocol::Request::kKeyDown, {}, false, ""};
  keypad.key.characters = "1";
  keypad.key.numpad = true;
  keypad.key.physicalKey = 79;
  assert(Protocol::ReadMessage(Protocol::WriteMessage(keypad), readMessage) && readMessage.key.numpad && readMessage.key.characters == "1");
  assert(readMessage.key.physicalKey == 79);
  Protocol::Message german{Protocol::Request::kKeyDown, {}, false, ""};  // Shift+2, and a dead key's flag
  german.key.characters = "\"";
  german.key.digitKey = '2';
  german.key.dead = true;
  assert(Protocol::ReadMessage(Protocol::WriteMessage(german), readMessage) && readMessage.key.characters == "\"" &&
         readMessage.key.digitKey == '2' && readMessage.key.dead);

  // Dictation key resolution and matching (lone modifiers, AltGr rejection, function keys, and combos).
  assert(ResolveVirtualKey(0x12, 0x38, true) == 0xA5u);   // extended VK_MENU -> VK_RMENU
  assert(ResolveVirtualKey(0x12, 0x38, false) == 0xA4u);  // non-extended VK_MENU -> VK_LMENU
  assert(ResolveVirtualKey(0x11, 0x1D, true) == 0xA3u);   // extended VK_CONTROL -> VK_RCONTROL
  assert(ResolveVirtualKey(0x11, 0x1D, false) == 0xA2u);  // non-extended VK_CONTROL -> VK_LCONTROL
  assert(ResolveVirtualKey(0x10, 0x2A, false) == 0xA0u);  // left shift scan code
  assert(ResolveVirtualKey(0x10, 0x36, false) == 0xA1u);  // right shift scan code
  assert(ResolveVirtualKey(0x10, 0, false, true, false) == 0xA1u);
  assert(ResolveVirtualKey(0x10, 0, false, false, true) == 0xA0u);
  assert(ResolveVirtualKey('V', 0x2F, false) == 'V');

  DictationBinding rightAlt{0xA5, 0};
  ModifierKeys none{};
  ModifierKeys rightAltHeld{};
  rightAltHeld.ralt = true;
  assert(MatchesDictationDown(rightAlt, 0xA5, none));
  assert(MatchesDictationDown(rightAlt, 0xA5, rightAltHeld));
  assert(!MatchesDictationDown(rightAlt, 0xA4, none));  // Left Alt must not match Right Alt
  ModifierKeys altGr{};
  altGr.lctrl = true;
  altGr.ralt = true;
  assert(!MatchesDictationDown(rightAlt, 0xA5, altGr));  // AltGr sends LCtrl + RAlt
  ModifierKeys shiftAlt{};
  shiftAlt.lshift = true;
  assert(!MatchesDictationDown(rightAlt, 0xA5, shiftAlt));
  ModifierKeys winAlt{};
  winAlt.win = true;
  assert(!MatchesDictationDown(rightAlt, 0xA5, winAlt));

  assert(MatchesDictationDown({0xA4, 0}, 0xA4, none));   // Left Alt
  assert(!MatchesDictationDown({0xA4, 0}, 0xA5, none));
  assert(MatchesDictationDown({0xA3, 0}, 0xA3, none));   // Right Ctrl
  assert(!MatchesDictationDown({0xA3, 0}, 0xA2, none));
  assert(MatchesDictationDown({0xA2, 0}, 0xA2, none));   // Left Ctrl
  assert(!MatchesDictationDown({0xA2, 0}, 0xA3, none));
  assert(MatchesDictationDown({0xA1, 0}, 0xA1, none));   // Right Shift
  assert(!MatchesDictationDown({0xA1, 0}, 0xA0, none));
  assert(MatchesDictationDown({0xA0, 0}, 0xA0, none));   // Left Shift
  assert(!MatchesDictationDown({0xA0, 0}, 0xA1, none));

  // Lone function/special keys.
  assert(MatchesDictationDown({0x77, 0}, 0x77, none));   // F8
  assert(!MatchesDictationDown({0x77, 0}, 0x77, shiftAlt));
  assert(MatchesDictationDown({0x7C, 0}, 0x7C, none));   // F13
  assert(MatchesDictationDown({0x5D, 0}, 0x5D, none));   // Apps / Menu key
  assert(MatchesDictationDown({0x2D, 0}, 0x2D, none));   // Insert

  // Modifier combinations.
  DictationBinding ctrlAltV{'V', kModControl | kModAlt};
  ModifierKeys ctrlAlt{};
  ctrlAlt.lctrl = true;
  ctrlAlt.lalt = true;
  assert(MatchesDictationDown(ctrlAltV, 'V', ctrlAlt));
  assert(!MatchesDictationDown(ctrlAltV, 'V', none));
  ModifierKeys ctrlAltShift = ctrlAlt;
  ctrlAltShift.lshift = true;
  assert(!MatchesDictationDown(ctrlAltV, 'V', ctrlAltShift));  // extra modifier rejected
  ctrlAltShift.win = true;
  assert(!MatchesDictationDown({'V', kModControl | kModAlt | kModShift}, 'V', ctrlAltShift));  // Win rejected

  ModifierKeys altOnly{};
  altOnly.lalt = true;
  assert(MatchesDictationDown({0x20, kModAlt}, 0x20, altOnly));  // Alt+Space

  ModifierKeys ctrlShift{};
  ctrlShift.rctrl = true;
  ctrlShift.lshift = true;
  assert(MatchesDictationDown({0x20, kModControl | kModShift}, 0x20, ctrlShift));  // Ctrl+Shift+Space

  assert(MatchesDictationDown({0x70, kModShift}, 0x70, shiftAlt));  // Shift+F1

  // Key-up matches the held VK without re-checking modifiers.
  assert(MatchesDictationUp('V', 'V'));
  assert(!MatchesDictationUp('V', 0xA4));
  assert(!MatchesDictationUp(0, 'V'));

  // Shortcut matching (SimplifiedKey / EmojiKey) and emojiList serialization.
  assert(IsDefaultEmojiHotkey({kDefaultEmojiVk, kDefaultEmojiMods}));
  assert(!IsDefaultEmojiHotkey({'E', kModControl}));
  assert(MatchesShortcut({kDefaultSimplifiedVk, kDefaultSimplifiedMods}, 'F', ctrlShift));
  assert(!MatchesShortcut({kDefaultSimplifiedVk, kDefaultSimplifiedMods}, 'F', none));
  assert(!MatchesShortcut({0xA5, 0}, 0xA5, none));  // lone modifier rejected for shortcuts

  Protocol::Message emojiMsg;
  emojiMsg.type = Protocol::Request::kKeyDown;
  emojiMsg.key.emojiList = true;
  Protocol::Message emojiDecoded;
  assert(Protocol::ReadMessage(Protocol::WriteMessage(emojiMsg), emojiDecoded));
  assert(emojiDecoded.key.emojiList);

  // #240: Windows AltGr (Ctrl+Alt) yielding printable layout text clears control & alt so the engine
  // treats \ [ ] { } ~ | @ € ² ³ µ as typed characters (matching Linux ISO_Level3_Shift), while real
  // Ctrl+Alt shortcuts, control bytes, non-character keys, dead keys, and Win chords stay untouched.
  for (const char* text : {"\\", "[", "]", "{", "}", "~", "|", "@", "€", "²", "³", "µ"}) {
    KeyEvent altGrKey;
    altGrKey.key = Key::kCharacter;
    altGrKey.characters = text;
    altGrKey.control = true;
    altGrKey.alt = true;
    NormalizeWindowsAltGr(altGrKey);
    assert(!altGrKey.control && !altGrKey.alt && altGrKey.characters == text);
  }
  // Dead-key spacing characters (` ^ ~ ´) survive the pipe round-trip alongside key.dead.
  for (const char* deadChar : {"`", "^", "~", "\xc2\xb4"}) {
    Protocol::Message deadMsg{Protocol::Request::kKeyDown};
    deadMsg.key.key = Key::kCharacter;
    deadMsg.key.characters = deadChar;
    deadMsg.key.dead = true;
    Protocol::Message deadDecoded;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(deadMsg), deadDecoded));
    assert(deadDecoded.key.dead && deadDecoded.key.characters == deadChar);
  }
  {
    KeyEvent altGrShift;
    altGrShift.key = Key::kCharacter;
    altGrShift.characters = "\\";
    altGrShift.control = altGrShift.alt = altGrShift.shift = true;
    NormalizeWindowsAltGr(altGrShift);
    assert(!altGrShift.control && !altGrShift.alt && altGrShift.shift);
  }
  {
    KeyEvent deadAltGr;
    deadAltGr.key = Key::kCharacter;
    deadAltGr.characters = "~";
    deadAltGr.control = deadAltGr.alt = deadAltGr.dead = true;
    NormalizeWindowsAltGr(deadAltGr);
    assert(deadAltGr.control && deadAltGr.alt && deadAltGr.dead);
  }
  for (KeyEvent untouched : {
           KeyEvent{Key::kCharacter, "", false, true, true, false},            // Ctrl+Alt+S (no layout char)
           KeyEvent{Key::kCharacter, "\x1b", false, true, true, false},        // US Ctrl+Alt+[ (ESC control byte)
           KeyEvent{Key::kCharacter, "\x7f", false, true, true, false},        // DEL control byte
           KeyEvent{Key::kCharacter, "\xc2\x85", false, true, true, false},    // C1 control U+0085
           KeyEvent{Key::kCharacter, "[", false, true, true, true},            // Win+Ctrl+Alt
           KeyEvent{Key::kForwardDelete, "", false, true, true, false},        // Ctrl+Alt+Delete
           KeyEvent{Key::kCharacter, ",", false, true, false, false},          // Ctrl+, (not AltGr)
           KeyEvent{Key::kBackspace, "", false, false, true, false},           // Alt+Backspace
       }) {
    const bool hadCtrl = untouched.control, hadAlt = untouched.alt;
    NormalizeWindowsAltGr(untouched);
    assert(untouched.control == hadCtrl && untouched.alt == hadAlt);
  }

  // Installed games: Steam's, the Xbox app's, and Epic's by its manifests, which list Unreal Engine as well.
  const std::filesystem::path manifests = std::filesystem::temp_directory_path() / "ProjectKeyProtocolTest";
  std::filesystem::remove_all(manifests);
  assert(EpicGames(manifests).empty());
  std::filesystem::create_directories(manifests);
  std::ofstream(manifests / "game.item", std::ios::binary) << R"({
  "InstallLocation": "D:\\Epic Games/遊戲",
  "AppCategories": [ "public", "games" ] })";
  std::ofstream(manifests / "engine.item", std::ios::binary) << R"({ "AppCategories": ["engines/ue5", "engines"], "InstallLocation": "C:\\UE_5" })";
  std::ofstream(manifests / "none.item", std::ios::binary) << R"({ "AppCategories": [], "InstallLocation": "C:\\Other" })";
  std::ofstream(manifests / "cut.item", std::ios::binary) << R"({ "AppCategories": ["games"], "InstallLocation": )";
  const std::vector<std::wstring> epic = EpicGames(manifests);
  assert(epic == std::vector<std::wstring>{L"D:\\Epic Games\\遊戲"});
  assert(InstalledAsGame(L"d:\\epic games\\遊戲\\Bin\\Game.exe", epic) && !InstalledAsGame(L"D:\\Epic Games\\遊戲盒\\Other.exe", epic));
  assert(!InstalledAsGame(L"C:\\UE_5\\Engine\\UnrealEditor.exe", epic) && !InstalledAsGame(L"", epic));
  assert(InstalledAsGame(L"E:\\SteamLibrary\\SteamApps\\common\\A\\a.exe", {}) && !InstalledAsGame(L"C:\\Program Files (x86)\\Steam\\steam.exe", {}));
  assert(!InstalledAsGame(L"D:\\steamapps-backup\\common\\a.exe", {}) && InstalledAsGame(L"C:\\XboxGames\\A\\Content\\a.exe", {}));
  std::filesystem::remove_all(manifests);

  // #257: Keyboard-style symbol table round-trip, framed trailing payload, and kClickSymbol.
  {
    Protocol::Reply symReply;
    Protocol::Operation op;
    op.op = Protocol::Op::kShowPanel;
    SymbolKeyboardView view;
    view.tabs = {"一般", "數學", "特殊"};
    view.activeTab = 1;
    view.symbols = DefaultSymbolTable().pages[1].symbols;
    view.selectedSlot = 15;
    view.pinned = true;
    op.panel.symbolKeyboard = std::make_shared<SymbolKeyboardView>(view);
    symReply.operations = {op};

    std::string encoded = Protocol::WriteReply(symReply);
    Protocol::Reply decodedReply;
    assert(Protocol::ReadReply(encoded, decodedReply) && decodedReply.operations.size() == 1);
    assert(decodedReply.operations[0].panel.symbolKeyboard);
    assert(*decodedReply.operations[0].panel.symbolKeyboard == view);

    // Version 4 and 5 clients never receive the trailing symbol keyboard payload.
    std::string v4 = Protocol::WriteReply(symReply, 4);
    assert(v4.find("數學") == std::string::npos);
    std::string v5 = Protocol::WriteReply(symReply, 5);
    assert(v5.find("數學") == std::string::npos);
    Protocol::Reply decodedV5;
    assert(Protocol::ReadReply(v5, decodedV5) && decodedV5.operations.size() == 1 && !decodedV5.operations[0].panel.symbolKeyboard);

    // KeyEvent::repeat round-trips while defaulting to false when omitted.
    Protocol::Message repMsg{Protocol::Request::kKeyDown};
    repMsg.key.characters = "z";
    repMsg.key.physicalKey = 21;
    repMsg.key.repeat = true;
    Protocol::Message decodedRep;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(repMsg), decodedRep));
    assert(decodedRep.key.physicalKey == 21 && decodedRep.key.repeat);

    // Vertical writing goes after the repeat flag, which it must not turn on; absent, it is false.
    Protocol::Message vertical{Protocol::Request::kPlace};
    vertical.place.verticalText = true;
    Protocol::Message placed;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(vertical), placed));
    assert(placed.place.verticalText && !placed.key.repeat);
    Protocol::Message horizontal;
    assert(Protocol::ReadMessage(Protocol::WriteMessage({Protocol::Request::kPlace}), horizontal));
    assert(!horizontal.place.verticalText);

    // What the key types without Caps Lock goes last, turning on nothing before it; absent, it is empty.
    Protocol::Message locked{Protocol::Request::kKeyDown};
    locked.key.characters = "§";
    locked.key.unlocked = "3";
    locked.key.capsLock = true;
    Protocol::Message decodedLocked;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(locked), decodedLocked));
    assert(decodedLocked.key.characters == "§" && decodedLocked.key.unlocked == "3" && decodedLocked.key.capsLock);
    assert(!decodedLocked.key.repeat && !decodedLocked.place.verticalText && !decodedLocked.onScreen && !decodedLocked.key.chinesePage);
    assert(decodedRep.key.unlocked.empty() && placed.key.unlocked.empty());

    Protocol::Message symClick{Protocol::Request::kClickSymbol};
    symClick.row = static_cast<int>(Metrics::PanelHit::kSymbolKey);
    symClick.index = 44;
    Protocol::Message decodedClick;
    assert(Protocol::ReadMessage(Protocol::WriteMessage(symClick), decodedClick));
    assert(decodedClick.type == Protocol::Request::kClickSymbol &&
           decodedClick.row == static_cast<int>(Metrics::PanelHit::kSymbolKey) &&
           decodedClick.index == 44);
  }

  std::printf("ProtocolTest passed\n");
  return 0;
}
