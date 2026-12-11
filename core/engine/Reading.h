// The syllable being typed: the keys of a Zhuyin layout, or the letters of a romanization.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "Mandarin/Mandarin.h"

namespace ProjectKey {

// The romanizations Setting::kKeyboardLayout offers after the Zhuyin layouts, from 5 on in this order.
enum class Romanization {
  kNone,
  kHanyu,
  kSecondary,
  kYale,
  kHualuo,
  kUniversal,
  kWadeGiles,
  kGwoyeu,     // 國語羅馬字: the spelling carries the tone
  kLatinxua,   // 拉丁化新文字
  kPostal,     // 郵政式: a spelling may stand for several syllables
  kEFEO,       // 法式
  kLessing,    // 德式 (Lessing-Othmer)
  kMicrosoft,  // 雙拼 from here on: two keys a syllable
  kSogou,
  kXiaohe,
  kZiranma,
  kZiguang,
  kZhinengABC,
  kPinyinJiajia,
  kGuobiao,
};
inline constexpr int kRomanizations = static_cast<int>(Romanization::kGuobiao);

// A romanization's syllable is its letters, then a tone: 1 or Space for the first (the composer's),
// 2 to 5 for the others; 國語羅馬字 spells tones 2 to 4 in its letters instead. The letters show
// as they are typed until the syllable ends. Any other layout is McBopomofo's reading buffer as it is.
class Reading : public Formosa::Mandarin::BopomofoReadingBuffer {
 public:
  // Between the syllables a spelling stands for in a grid reading (郵政式 king: ㄐㄧㄥ/ㄑㄧㄥ);
  // the tone or Composer::kAnyTone after the last is all of theirs.
  static constexpr char kOr = '/';

  explicit Reading(const Formosa::Mandarin::BopomofoKeyboardLayout* layout, Romanization romanization = Romanization::kNone);

  Romanization romanization() const { return romanization_; }
  bool romanized() const { return romanization_ != Romanization::kNone; }

  // Romanized: a letter that goes on spelling the open syllable or begins another, a tone digit
  // after the letters of a syllable or of an initial alone, or ' after letters (the composer's,
  // to end the syllable without a tone, unless it goes on spelling as 威妥瑪's ch' does).
  bool isValidKey(char key) const;
  bool combineKey(char key);
  void backspace();
  void clear();
  bool isEmpty() const;
  std::string composedString() const;

  // The open syllable as the grid takes it: the symbols of each syllable the spelling stands for,
  // split by kOr, then the tone.
  std::string symbols() const;
  // Romanized: whether `key` goes on spelling the open syllable (zh then a, ch then ' in 威妥瑪).
  bool continues(char key) const;
  // Romanized: whether the letters spell a whole syllable rather than an initial alone.
  bool isWhole() const;
  // Whether the tone is the spelling's (國語羅馬字's haur for ㄏㄠˊ), so no digit follows it.
  bool spelled() const { return spelled_; }

  // The syllables `letters` spell, toneless but for 國語羅馬字's, or else the initials whose spelling
  // they begin (簡拼: 漢語拼音's z for ㄗ and ㄓ); none for neither. `whole` tells which.
  static std::vector<Formosa::Mandarin::BopomofoSyllable> Parse(Romanization romanization, const std::string& letters,
                                                                bool* whole = nullptr);
  // The syllables whose spelling `letters` begin, toneless and split by kOr (tia: ㄊㄧㄠ/ㄊㄧㄢ), as Rime
  // completes them, so letters that spell no syllable yet still stand for some; empty for none.
  static std::string Completions(Romanization romanization, const std::string& letters);
  // The pairs of syllables the spellings of the toneless `symbols` also split into, toneless: yue
  // (ㄩㄝ) as yu and e (ㄩ, ㄜ), xian as xi and an. None for 雙拼 and 國語羅馬字.
  static std::vector<std::pair<std::string, std::string>> Splits(Romanization romanization, const std::string& symbols);
  // The syllable and the initials (split by kOr) the spellings of the toneless `symbols` also split into, as 簡拼
  // types them: bang (ㄅㄤ) as ban and g (ㄅㄢ, ㄍ), ren as re and n. None for 雙拼 and 國語羅馬字.
  static std::vector<std::pair<std::string, std::string>> InitialSplits(Romanization romanization, const std::string& symbols);
  // The letters that spell a grid syllable (symbols split by kOr, then a tone mark or the composer's
  // kAnyTone '*'), with the digit of a typed tone 2 to 5; 雙拼 shows 漢語拼音's. Empty for none.
  static std::string Spell(Romanization romanization, const std::string& syllable);
  // The tone a digit types after the letters: 2 to 5; 0 for any other key.
  static int ToneOf(char key) { return key >= '2' && key <= '5' ? key - '0' : 0; }
  // The mark of tone 2 to 5 (ˊ, ˇ, ˋ, ˙); empty for the first.
  static const char* ToneMark(int tone);

 private:
  void parse();

  Romanization romanization_;
  std::string letters_;
  std::vector<std::string> others_;  // the symbols of the other syllables the letters stand for, toneless
  bool spelled_ = false;
};

}  // namespace ProjectKey
