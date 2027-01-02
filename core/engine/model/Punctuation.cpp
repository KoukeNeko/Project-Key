#include "model/Punctuation.h"

#include <array>
#include <vector>

#include "common/Utf8.h"
#include "model/Lexicon.h"

namespace ProjectKey::Punctuation {

namespace {

// Romanization / Shuangpin punctuation rules (all 18 schemes share the HanyuPinyin layout name).
// Sentence-ending marks (, . ; : ? !) stay single-candidate so they commit immediately without
// blocking Enter; ambiguous or bracket marks (/ < > " _ -) offer candidates selectable via Down.
constexpr std::array<std::string_view, 1> kHanyuPeriod = {"。"};
constexpr std::array<std::string_view, 4> kHanyuSlash = {"、", "/", "／", "÷"};
constexpr std::array<std::string_view, 8> kHanyuLess = {"《", "〈", "「", "『", "【", "〔", "＜", "<"};
constexpr std::array<std::string_view, 8> kHanyuGreater = {"》", "〉", "」", "』", "】", "〕", "＞", ">"};
constexpr std::array<std::string_view, 7> kHanyuQuote = {"「", "」", "『", "』", "“", "”", "\""};
constexpr std::array<std::string_view, 7> kHanyuQuoteClose = {"」", "「", "』", "『", "”", "“", "\""};
constexpr std::array<std::string_view, 7> kHanyuUnderscore = {"＿", "——", "……", "—", "…", "－", "─"};
constexpr std::array<std::string_view, 3> kHanyuHyphen = {"─", "—", "－"};

// Zhuyin Ctrl punctuation and bracket candidates selectable via Down (#324, #325).
constexpr std::array<std::string_view, 6> kZhuyinComma = {"，", "、", "　", "《", "〈", "＜"};
constexpr std::array<std::string_view, 9> kZhuyinPeriod = {"。", "⋯⋯", "　", "・", "·", "．", "》", "〉", "＞"};
constexpr std::array<std::string_view, 2> kZhuyinSemicolon = {"；", "："};
constexpr std::array<std::string_view, 2> kZhuyinColon = {"：", "；"};
constexpr std::array<std::string_view, 6> kZhuyinPause = {"、", "‘", "’", "'", "＼", "｜"};
constexpr std::array<std::string_view, 4> kZhuyinQuestion = {"？", "/", "／", "÷"};
constexpr std::array<std::string_view, 3> kZhuyinExclamation = {"！", "‼", "⁉"};
constexpr std::array<std::string_view, 9> kZhuyinOpenCorner = {"「", "『", "【", "〖", "〔", "［", "｛", "《", "〈"};
constexpr std::array<std::string_view, 9> kZhuyinCloseCorner = {"」", "』", "】", "〗", "〕", "］", "｝", "》", "〉"};
constexpr std::array<std::string_view, 9> kMsOpenBracket = {"【", "「", "『", "〖", "〔", "［", "｛", "《", "〈"};
constexpr std::array<std::string_view, 9> kMsCloseBracket = {"】", "」", "』", "〗", "〕", "］", "｝", "》", "〉"};
constexpr std::array<std::string_view, 9> kZhuyinOpenDoubleCorner = {"『", "「", "【", "〖", "〔", "［", "｛", "《", "〈"};
constexpr std::array<std::string_view, 9> kZhuyinCloseDoubleCorner = {"』", "」", "】", "〗", "〕", "］", "｝", "》", "〉"};
constexpr std::array<std::string_view, 7> kZhuyinOpenParen = {"（", "〔", "【", "［", "｛", "「", "『"};
constexpr std::array<std::string_view, 7> kZhuyinCloseParen = {"）", "〕", "】", "］", "｝", "」", "』"};
constexpr std::array<std::string_view, 6> kZhuyinOpenBook = {"《", "〈", "＜", "「", "『", "【"};
constexpr std::array<std::string_view, 6> kZhuyinCloseBook = {"》", "〉", "＞", "」", "』", "】"};
constexpr std::array<std::string_view, 7> kZhuyinDoubleQuote = {"“", "”", "「", "」", "『", "』", "＂"};

struct MarkEntry {
  std::string_view reading;
  std::span<const std::string_view> marks;
  const std::string* userReading;
};

const std::vector<MarkEntry>& Entries() {
  static const std::string kQuote = "_punctuation_HanyuPinyin_\"";
  static const std::string kCtrlComma = "_ctrl_punctuation_,";
  static const std::string kCtrlPeriod = "_ctrl_punctuation_.";
  static const std::string kCtrlSemicolon = "_ctrl_punctuation_;";
  static const std::string kCtrlPause = "_ctrl_punctuation_'";
  static const std::string kCtrlQuestion = "_ctrl_punctuation_/";
  static const std::string kOpenBracket = "_punctuation_[";
  static const std::string kCloseBracket = "_punctuation_]";
  static const std::string kOpenBrace = "_punctuation_{";
  static const std::string kCloseBrace = "_punctuation_}";
  static const std::string kOpenParen = "_punctuation_(";
  static const std::string kCloseParen = "_punctuation_)";
  static const std::string kLess = "_punctuation_<";
  static const std::string kGreater = "_punctuation_>";
  static const std::string kDoubleQuote = "_punctuation_\"";
  static const std::string kQuestion = "_punctuation_?";
  static const std::string kColon = "_punctuation_:";
  static const std::string kExclamation = "_punctuation_!";
  static const std::vector<MarkEntry> kTable = {
      {"_punctuation_HanyuPinyin_.", kHanyuPeriod, nullptr},
      {"_punctuation_HanyuPinyin_/", kHanyuSlash, nullptr},
      {"_punctuation_HanyuPinyin_<", kHanyuLess, nullptr},
      {"_punctuation_HanyuPinyin_>", kHanyuGreater, nullptr},
      {"_punctuation_HanyuPinyin_\"", kHanyuQuote, nullptr},
      {"_punctuation_HanyuPinyin_\"_close", kHanyuQuoteClose, &kQuote},
      {"_punctuation_HanyuPinyin__", kHanyuUnderscore, nullptr},
      {"_punctuation_HanyuPinyin_-", kHanyuHyphen, nullptr},
      {"_ctrl_punctuation_Zhuyin_,", kZhuyinComma, &kCtrlComma},
      {"_ctrl_punctuation_Zhuyin_.", kZhuyinPeriod, &kCtrlPeriod},
      {"_ctrl_punctuation_Zhuyin_;", kZhuyinSemicolon, &kCtrlSemicolon},
      {"_ctrl_punctuation_Zhuyin_'", kZhuyinPause, &kCtrlPause},
      {"_ctrl_punctuation_Zhuyin_/", kZhuyinQuestion, &kCtrlQuestion},
      {"_punctuation_Zhuyin_[", kZhuyinOpenCorner, &kOpenBracket},
      {"_punctuation_Zhuyin_]", kZhuyinCloseCorner, &kCloseBracket},
      {"_punctuation_Zhuyin_(", kZhuyinOpenParen, &kOpenParen},
      {"_punctuation_Zhuyin_)", kZhuyinCloseParen, &kCloseParen},
      {"_punctuation_Zhuyin_<", kZhuyinComma, &kLess},
      {"_punctuation_Zhuyin_>", kZhuyinPeriod, &kGreater},
      {"_punctuation_Zhuyin_?", kZhuyinQuestion, &kQuestion},
      {"_punctuation_ETen_<", kZhuyinComma, nullptr},
      {"_punctuation_ETen_>", kZhuyinPeriod, nullptr},
      {"_ms_ctrl_punctuation_[", kMsOpenBracket, &kOpenBracket},
      {"_ms_ctrl_punctuation_]", kMsCloseBracket, &kCloseBracket},
      {"_ms_ctrl_punctuation_{", kZhuyinOpenDoubleCorner, &kOpenBrace},
      {"_ms_ctrl_punctuation_}", kZhuyinCloseDoubleCorner, &kCloseBrace},
      {"_ms_ctrl_punctuation_(", kZhuyinOpenParen, &kOpenParen},
      {"_ms_ctrl_punctuation_)", kZhuyinCloseParen, &kCloseParen},
      {"_ms_ctrl_punctuation_<", kZhuyinOpenBook, &kLess},
      {"_ms_ctrl_punctuation_>", kZhuyinCloseBook, &kGreater},
      {"_ms_ctrl_punctuation_\"", kZhuyinDoubleQuote, &kDoubleQuote},
      {"_ms_ctrl_punctuation_?", kZhuyinQuestion, &kQuestion},
      {"_ms_ctrl_punctuation_:", kZhuyinColon, &kColon},
      {"_ms_ctrl_punctuation_!", kZhuyinExclamation, &kExclamation},
  };
  return kTable;
}

}  // namespace

std::span<const std::string_view> Marks(std::string_view reading) {
  for (const MarkEntry& entry : Entries()) {
    if (entry.reading == reading) return entry.marks;
  }
  return {};
}

const std::string& UserReading(const std::string& reading) {
  for (const MarkEntry& entry : Entries()) {
    if (entry.reading == reading && entry.userReading) return *entry.userReading;
  }
  return reading;
}

std::string Reading(Lexicon& lm, std::string_view layoutName, char key, bool control) {
  const bool zhuyin = layoutName != "HanyuPinyin";
  if (control && key != '?' && key != ':') {
    if (zhuyin) {
      std::string zh = "_ctrl_punctuation_Zhuyin_" + std::string(1, key);
      if (lm.hasUnigrams(zh)) return zh;
    }
    std::string reading = "_ctrl_punctuation_" + std::string(1, key);
    return lm.hasUnigrams(reading) ? reading : "";
  }
  std::string specific = "_punctuation_";
  specific.append(layoutName);
  specific.push_back('_');
  specific.push_back(key);
  if (lm.hasUnigrams(specific)) return specific;
  if (zhuyin) {
    std::string zh = "_punctuation_Zhuyin_" + std::string(1, key);
    if (lm.hasUnigrams(zh)) return zh;
  }
  std::string generic = "_punctuation_";
  generic.push_back(key);
  return lm.hasUnigrams(generic) ? generic : "";
}

std::string MicrosoftControlReading(Lexicon& lm, char key) {
  std::string reading = "_ms_ctrl_punctuation_" + std::string(1, key);
  return lm.hasUnigrams(reading) ? reading : "";
}

bool LeavesQuoteOpen(std::string_view text) {
  bool open = false;
  for (size_t i = 0; i < text.size();) {
    char32_t cp = NextCodePoint(text, i);
    if (cp == U'\n' || cp == U'\r') open = false;
    else if (cp == U'「') open = true;
    else if (cp == U'」') open = false;
  }
  return open;
}

namespace {

struct StringPair {
  std::string_view open;
  std::string_view close;
};

constexpr std::array<StringPair, 14> kBracketPairs = {{
    {"「", "」"},
    {"『", "』"},
    {"【", "】"},
    {"〖", "〗"},
    {"〔", "〕"},
    {"［", "］"},
    {"｛", "｝"},
    {"《", "》"},
    {"〈", "〉"},
    {"（", "）"},
    {"＜", "＞"},
    {"“", "”"},
    {"‘", "’"},
    {"<", ">"},
}};

constexpr std::array<StringPair, 8> kMirrorReadings = {{
    {"_ms_ctrl_punctuation_[", "_ms_ctrl_punctuation_]"},
    {"_ms_ctrl_punctuation_{", "_ms_ctrl_punctuation_}"},
    {"_ms_ctrl_punctuation_(", "_ms_ctrl_punctuation_)"},
    {"_ms_ctrl_punctuation_<", "_ms_ctrl_punctuation_>"},
    {"_punctuation_Zhuyin_[", "_punctuation_Zhuyin_]"},
    {"_punctuation_Zhuyin_(", "_punctuation_Zhuyin_)"},
    {"_punctuation_{", "_punctuation_}"},
    {"_punctuation_HanyuPinyin_<", "_punctuation_HanyuPinyin_>"},
}};

}  // namespace

std::string_view ClosingPair(std::string_view open) {
  for (const StringPair& pair : kBracketPairs) {
    if (pair.open == open) return pair.close;
  }
  return {};
}

std::string_view OpeningPair(std::string_view close) {
  for (const StringPair& pair : kBracketPairs) {
    if (pair.close == close) return pair.open;
  }
  return {};
}

std::string_view MirrorOpenReading(std::string_view closeReading) {
  for (const StringPair& pair : kMirrorReadings) {
    if (pair.close == closeReading) return pair.open;
  }
  return {};
}

}  // namespace ProjectKey::Punctuation
