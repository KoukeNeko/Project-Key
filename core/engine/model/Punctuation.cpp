#include "model/Punctuation.h"

#include <array>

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
constexpr std::array<std::string_view, 9> kZhuyinOpenDoubleCorner = {"『", "「", "【", "〖", "〔", "［", "｛", "《", "〈"};
constexpr std::array<std::string_view, 9> kZhuyinCloseDoubleCorner = {"』", "」", "】", "〗", "〕", "］", "｝", "》", "〉"};
constexpr std::array<std::string_view, 7> kZhuyinOpenParen = {"（", "〔", "【", "［", "｛", "「", "『"};
constexpr std::array<std::string_view, 7> kZhuyinCloseParen = {"）", "〕", "】", "］", "｝", "」", "』"};
constexpr std::array<std::string_view, 6> kZhuyinOpenBook = {"《", "〈", "＜", "「", "『", "【"};
constexpr std::array<std::string_view, 6> kZhuyinCloseBook = {"》", "〉", "＞", "」", "』", "】"};
constexpr std::array<std::string_view, 7> kZhuyinDoubleQuote = {"“", "”", "「", "」", "『", "』", "＂"};

}  // namespace

std::span<const std::string_view> Marks(std::string_view reading) {
  if (reading == "_punctuation_HanyuPinyin_.") return kHanyuPeriod;
  if (reading == "_punctuation_HanyuPinyin_/") return kHanyuSlash;
  if (reading == "_punctuation_HanyuPinyin_<") return kHanyuLess;
  if (reading == "_punctuation_HanyuPinyin_>") return kHanyuGreater;
  if (reading == "_punctuation_HanyuPinyin_\"") return kHanyuQuote;
  if (reading == "_punctuation_HanyuPinyin_\"_close") return kHanyuQuoteClose;
  if (reading == "_punctuation_HanyuPinyin__") return kHanyuUnderscore;
  if (reading == "_punctuation_HanyuPinyin_-") return kHanyuHyphen;
  if (reading == "_ctrl_punctuation_Zhuyin_,") return kZhuyinComma;
  if (reading == "_ctrl_punctuation_Zhuyin_.") return kZhuyinPeriod;
  if (reading == "_ctrl_punctuation_Zhuyin_;") return kZhuyinSemicolon;
  if (reading == "_ctrl_punctuation_Zhuyin_'") return kZhuyinPause;
  if (reading == "_ctrl_punctuation_Zhuyin_/") return kZhuyinQuestion;
  if (reading == "_punctuation_Zhuyin_[") return kZhuyinOpenCorner;
  if (reading == "_punctuation_Zhuyin_]") return kZhuyinCloseCorner;
  if (reading == "_punctuation_Zhuyin_(") return kZhuyinOpenParen;
  if (reading == "_punctuation_Zhuyin_)") return kZhuyinCloseParen;
  if (reading == "_ms_ctrl_punctuation_[") return kZhuyinOpenCorner;
  if (reading == "_ms_ctrl_punctuation_]") return kZhuyinCloseCorner;
  if (reading == "_ms_ctrl_punctuation_{") return kZhuyinOpenDoubleCorner;
  if (reading == "_ms_ctrl_punctuation_}") return kZhuyinCloseDoubleCorner;
  if (reading == "_ms_ctrl_punctuation_(") return kZhuyinOpenParen;
  if (reading == "_ms_ctrl_punctuation_)") return kZhuyinCloseParen;
  if (reading == "_ms_ctrl_punctuation_<") return kZhuyinOpenBook;
  if (reading == "_ms_ctrl_punctuation_>") return kZhuyinCloseBook;
  if (reading == "_ms_ctrl_punctuation_\"") return kZhuyinDoubleQuote;
  if (reading == "_ms_ctrl_punctuation_?") return kZhuyinQuestion;
  if (reading == "_ms_ctrl_punctuation_:") return kZhuyinColon;
  if (reading == "_ms_ctrl_punctuation_!") return kZhuyinExclamation;
  return {};
}

const std::string& UserReading(const std::string& reading) {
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
  if (reading == "_punctuation_HanyuPinyin_\"_close") return kQuote;
  if (reading == "_ctrl_punctuation_Zhuyin_,") return kCtrlComma;
  if (reading == "_ctrl_punctuation_Zhuyin_.") return kCtrlPeriod;
  if (reading == "_ctrl_punctuation_Zhuyin_;") return kCtrlSemicolon;
  if (reading == "_ctrl_punctuation_Zhuyin_'") return kCtrlPause;
  if (reading == "_ctrl_punctuation_Zhuyin_/") return kCtrlQuestion;
  if (reading == "_punctuation_Zhuyin_[" || reading == "_ms_ctrl_punctuation_[") return kOpenBracket;
  if (reading == "_punctuation_Zhuyin_]" || reading == "_ms_ctrl_punctuation_]") return kCloseBracket;
  if (reading == "_ms_ctrl_punctuation_{") return kOpenBrace;
  if (reading == "_ms_ctrl_punctuation_}") return kCloseBrace;
  if (reading == "_punctuation_Zhuyin_(" || reading == "_ms_ctrl_punctuation_(") return kOpenParen;
  if (reading == "_punctuation_Zhuyin_)" || reading == "_ms_ctrl_punctuation_)") return kCloseParen;
  if (reading == "_ms_ctrl_punctuation_<") return kLess;
  if (reading == "_ms_ctrl_punctuation_>") return kGreater;
  if (reading == "_ms_ctrl_punctuation_\"") return kDoubleQuote;
  if (reading == "_ms_ctrl_punctuation_?") return kQuestion;
  if (reading == "_ms_ctrl_punctuation_:") return kColon;
  if (reading == "_ms_ctrl_punctuation_!") return kExclamation;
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

}  // namespace ProjectKey::Punctuation
