// Controller: the unfolded grid's tabs. 詞頻 is the list as ranked, 部首 its characters by radical and 表情 its emoji;
// 拆字 has the characters whose parts the syllables read: ㄖˋ ㄩㄝˋ, 日 and 月, for 明.
#include "controller/Controller.h"

#include <algorithm>
#include <iterator>
#include <tuple>
#include <unordered_set>

#include "common/PanelMetrics.h"
#include "model/Big5.h"

namespace ProjectKey {

namespace {

enum Tab { kRanked, kRadical, kEmoji, kComponents };
const std::vector<std::string> kTabs = {"詞頻", "部首", "表情", "拆字"};

// A character's Kangxi radical, 1 to 214, and its strokes besides it.
struct Radical {
  uint32_t number, strokes;
  auto operator<=>(const Radical&) const = default;
};

std::optional<Radical> RadicalOf(const std::string& word) {
  // The code point, 8 bits of radical and 6 of strokes.
  static constexpr uint32_t table[] = {
#include "../../data/radicals.inc"
  };
  size_t end = 0;
  char32_t c = word.empty() ? 0 : NextCodePoint(word, end);
  if (end != word.size() || c >= 1 << 18) return std::nullopt;
  auto it = std::lower_bound(std::begin(table), std::end(table), static_cast<uint32_t>(c) << 14);
  if (it == std::end(table) || *it >> 14 != c) return std::nullopt;
  return Radical{*it >> 6 & 0xff, *it & 0x3f};
}

constexpr std::u32string_view kRadicals =
    U"一丨丶丿乙亅二亠人儿入八冂冖冫几凵刀力勹匕匚匸十卜卩厂厶又口囗土士夂夊夕大女子宀寸小尢尸屮山巛工己巾"
    U"干幺广廴廾弋弓彐彡彳心戈戶手支攴文斗斤方无日曰月木欠止歹殳毋比毛氏气水火爪父爻爿片牙牛犬玄玉瓜瓦甘生"
    U"用田疋疒癶白皮皿目矛矢石示禸禾穴立竹米糸缶网羊羽老而耒耳聿肉臣自至臼舌舛舟艮色艸虍虫血行衣襾見角言谷"
    U"豆豕豸貝赤走足身車辛辰辵邑酉釆里金長門阜隶隹雨青非面革韋韭音頁風飛食首香馬骨高髟鬥鬯鬲鬼魚鳥鹵鹿麥麻"
    U"黃黍黑黹黽鼎鼓鼠鼻齊齒龍龜龠";
static_assert(kRadicals.size() == 214);

constexpr size_t kMostParts = 10;  // of a character in components.inc

}  // namespace

bool Controller::hasTabs() const {
  if (!choosing_ || !expanded_ || env_.settings->flag(Setting::kVertical) || japanese_ || !symbolReading_.empty() || !corrections_.empty()) return false;
  std::optional<Segment> segment = activeSegment();
  return segment && !segment->reading.starts_with('_');  // punctuation
}

void Controller::fillTabs(PanelContent& content) const {
  if (!hasTabs()) return;
  content.tabs = kTabs;
  content.tab = tab_;
  if (content.pageLabel.empty()) content.pageLabel = "1/1";  // keeps the chevron, and the window as wide as the other tabs'
}

bool Controller::openTab(int tab) {
  openListAt(activeStart_, /*render=*/false, "", activeEnd_);
  expanded_ = true;
  std::vector<std::string> words;
  if (tab == kRadical) {
    std::vector<std::pair<Radical, std::string>> characters;
    for (const std::string& word : candidates_) {
      if (auto radical = RadicalOf(word)) characters.emplace_back(*radical, word);
    }
    // As ranked among those of the same strokes.
    std::stable_sort(characters.begin(), characters.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& character : characters) words.push_back(std::move(character.second));
  } else if (tab == kEmoji) {
    std::copy_if(candidates_.begin(), candidates_.end(), std::back_inserter(words),
                 [](const std::string& word) { return Metrics::IsSingleEmoji(word); });
  } else if (tab == kComponents) {
    words = composedCharacters();
  }
  if (words.empty()) return tab == kRanked;
  tab_ = tab;
  candidates_ = std::move(words);
  readingIndex_ = -1;
  selection_ = 0;
  pack(candidates_, &rowStarts_, &columns_);
  return true;
}

void Controller::turnTab(bool backwards) {
  const int from = tab_, place = selection_, count = static_cast<int>(kTabs.size());
  for (int i = 1; i < count && !openTab((from + (backwards ? count - i : i)) % count); i++) {
  }
  if (tab_ == from) {  // the others are empty
    selection_ = place;
    client_.beep();
  }
  refresh();
}

void Controller::clickTab(int tab) {
  if (!hasTabs() || tab < 0 || tab >= static_cast<int>(kTabs.size()) || tab == tab_) return;
  excludeConfirm_ = false;
  if (!openTab(tab)) notice_ = "「" + kTabs[tab] + "」沒有候選字";
  refresh();
}

void Controller::foldGrid() {
  if (tab_ != kRanked) openTab(kRanked);
  expanded_ = false;
}

std::string Controller::tabNote() const {
  if (tab_ != kRadical) return "";
  std::optional<Radical> radical = RadicalOf(candidates_[selection_]);
  if (!radical) return "";
  return EncodeUtf8(kRadicals[radical->number - 1]) + "部" +
         (radical->strokes ? "　部首外 " + std::to_string(radical->strokes) + " 畫" : "");
}

std::vector<std::string> Controller::composedCharacters() {
  static constexpr char32_t table[] = {  // a character, its parts and 0, over and over
#include "../../data/components.inc"
  };
  std::optional<Segment> segment = activeSegment();
  if (!segment) return {};
  // The syllables the parts may be read by: on from the segment's start, or back from its end, as its other words are.
  const bool fromEnd = choosesFromEnd(segment->start);
  const size_t end = segment->start + segment->length;
  const size_t count = std::min(kMostParts, fromEnd ? end : composer_->readingCount() - segment->start);
  const size_t first = fromEnd ? end - count : segment->start;
  std::vector<std::unordered_set<char32_t>> sounds(count);
  for (size_t i = 0; i < count; i++) {
    std::optional<Segment> syllable = composer_->segmentFrom(first + i);
    if (!syllable || syllable->reading.starts_with('_')) continue;
    *syllable = Segment{"", syllable->reading.substr(0, syllable->reading.find('-')), first + i, 1, false};
    for (const std::string& word : composer_->syllableWords(*syllable)) {
      size_t at = 0;
      char32_t c = NextCodePoint(word, at);
      if (at == word.size()) sounds[i].insert(c);
    }
  }
  struct Match {
    std::string character;
    size_t start, length;
  };
  std::vector<Match> matches;
  for (const char32_t* at = std::begin(table); at != std::end(table);) {
    const char32_t character = *at++;
    const char32_t* parts = at;
    while (*at) at++;
    const size_t length = at++ - parts;
    if (length > count) continue;
    const size_t skipped = fromEnd ? count - length : 0;
    bool read = true;
    for (size_t i = 0; read && i < length; i++) read = sounds[skipped + i].contains(parts[i]);
    if (read) matches.push_back({EncodeUtf8(character), first + skipped, length});
  }
  // Those of the most syllables first, and those Big5 lacks last.
  std::stable_sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) {
    return std::tuple(b.length, IsOutsideBig5Character(a.character)) < std::tuple(a.length, IsOutsideBig5Character(b.character));
  });
  std::vector<std::string> words;
  std::unordered_set<std::string> seen;
  for (const Match& match : matches) {
    if (IsSimplifiedCharacter(match.character) || !seen.insert(match.character).second) continue;
    words.push_back(match.character);
    composedSpans_.emplace_back(match.start, match.length);
  }
  return words;
}

}  // namespace ProjectKey
