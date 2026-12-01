#include "MixedWords.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "Utf8.h"

namespace ProjectKey {

namespace {

struct MixedEntry {
  const char* latin;
  const char* reading;
  const char* display;
};

struct CaseEntry {
  const char* latin;
  const char* display;
};

constexpr MixedEntry kDefaultMixed[] = {
    {"cp", "ㄓˊ", "CP值"},
    {"pr", "ㄓˊ", "PR值"},
    {"t", "ㄒㄩˋ", "T恤"},
    {"k", "ㄕㄨ", "K書"},
    {"k", "ㄍㄜ", "K歌"},
    {"ok", "ㄅㄥ", "OK繃"},
    {"qr", "ㄇㄚˇ", "QR碼"},
    {"sim", "ㄎㄚˇ", "SIM卡"},
    {"sd", "ㄎㄚˇ", "SD卡"},
    {"ai", "ㄇㄛˊ-ㄒㄧㄥˊ", "AI模型"},
    {"ai", "ㄍㄨㄥ-ㄐㄩˋ", "AI工具"},
    {"gpt", "ㄇㄛˊ-ㄒㄧㄥˊ", "GPT模型"},
    {"po", "ㄨㄣˊ", "PO文"},
    {"ig", "ㄓㄤˋ-ㄏㄠˋ", "IG帳號"},
    {"yt", "ㄆㄧㄣˊ-ㄉㄠˋ", "YT頻道"},
    {"pdf", "ㄉㄤˇ", "PDF檔"},
    {"ui", "ㄕㄜˋ-ㄐㄧˋ", "UI設計"},
    {"ux", "ㄕㄜˋ-ㄐㄧˋ", "UX設計"},
    {"api", "ㄐㄧㄝˋ-ㄇㄧㄢˋ", "API介面"},
    {"ng", "ㄆㄧㄢˋ-ㄉㄨㄢˋ", "NG片段"},
    {"uv", "ㄉㄥ", "UV燈"},
    {"a", "ㄑㄧㄢˊ", "A錢"},
    {"n", "ㄘˋ", "N次"},
    {"c", "ㄩˇ-ㄧㄢˊ", "C語言"},
    {"hold", "ㄓㄨˋ", "hold住"},
    {"get", "ㄅㄨˊ-ㄉㄠˋ", "get不到"},
    {"line", "ㄑㄩㄣˊ-ㄗㄨˇ", "LINE群組"},
    {"app", "ㄔㄥˊ-ㄕˋ", "App程式"},
    {"wifi", "ㄇㄧˋ-ㄇㄚˇ", "Wi-Fi密碼"},
    {"usb", "ㄒㄧㄢˋ", "USB線"},
    {"iq", "ㄘㄜˋ-ㄧㄢˋ", "IQ測驗"},
    {"vip", "ㄏㄨㄟˋ-ㄩㄢˊ", "VIP會員"},
    {"diy", "ㄐㄧㄠˋ-ㄒㄩㄝˊ", "DIY教學"},
    {"fyi", "ㄊㄨㄥ-ㄓ", "FYI通知"},
};

constexpr CaseEntry kDefaultCases[] = {
    {"chatgpt", "ChatGPT"},
    {"macos", "macOS"},
    {"ios", "iOS"},
    {"ipados", "iPadOS"},
    {"github", "GitHub"},
    {"gitlab", "GitLab"},
    {"typescript", "TypeScript"},
    {"javascript", "JavaScript"},
    {"openai", "OpenAI"},
    {"claude", "Claude"},
    {"gemini", "Gemini"},
    {"youtube", "YouTube"},
    {"postgresql", "PostgreSQL"},
    {"mysql", "MySQL"},
    {"sqlite", "SQLite"},
    {"iphone", "iPhone"},
    {"ipad", "iPad"},
    {"macbook", "MacBook"},
    {"xcode", "Xcode"},
    {"graphql", "GraphQL"},
    {"kubernetes", "Kubernetes"},
    {"pytorch", "PyTorch"},
    {"numpy", "NumPy"},
    {"nextjs", "Next.js"},
    {"vscode", "VS Code"},
    {"line", "LINE"},
    {"wifi", "Wi-Fi"},
};

}  // namespace

MixedWords::MixedWords() {
  seedDefaults();
}

std::string MixedWords::NormalizeLatin(const std::string& latin) {
  std::string out;
  out.reserve(latin.size());
  for (char c : latin) {
    if (c >= 'A' && c <= 'Z') {
      out += static_cast<char>(c - 'A' + 'a');
    } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      out += c;
    }
  }
  return out;
}

void MixedWords::seedDefaults() {
  for (const MixedEntry& entry : kDefaultMixed) {
    std::string prefix = NormalizeLatin(entry.latin);
    prefixes_.insert(prefix);
    byPrefixAndReading_[prefix + '\t' + entry.reading].push_back(entry.display);
  }
  for (const CaseEntry& entry : kDefaultCases) {
    officialCases_[NormalizeLatin(entry.latin)] = entry.display;
  }
}

bool MixedWords::load(const std::string& path) {
  std::ifstream file(Path(path));
  if (!file) return false;
  std::string line;
  while (std::getline(file, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    std::istringstream stream(line);
    std::string kind, f1, f2, f3;
    if (!std::getline(stream, kind, '\t') || !std::getline(stream, f1, '\t') || !std::getline(stream, f2, '\t')) {
      continue;
    }
    if (kind == "C") {
      officialCases_[NormalizeLatin(f1)] = f2;
    } else if (kind == "M" && std::getline(stream, f3, '\t')) {
      std::string prefix = NormalizeLatin(f1);
      prefixes_.insert(prefix);
      auto& list = byPrefixAndReading_[prefix + '\t' + f2];
      if (std::find(list.begin(), list.end(), f3) == list.end()) list.push_back(f3);
    }
  }
  return true;
}

std::optional<std::string> MixedWords::officialCase(const std::string& latin) const {
  std::string key = NormalizeLatin(latin);
  if (key.empty()) return std::nullopt;
  auto it = officialCases_.find(key);
  if (it == officialCases_.end()) return std::nullopt;
  return it->second;
}

std::vector<std::string> MixedWords::matches(const std::string& latinPrefix, const std::string& zhuyinReading) const {
  std::string key = NormalizeLatin(latinPrefix);
  if (key.empty() || zhuyinReading.empty()) return {};
  auto it = byPrefixAndReading_.find(key + '\t' + zhuyinReading);
  return it != byPrefixAndReading_.end() ? it->second : std::vector<std::string>{};
}

bool MixedWords::hasPrefix(const std::string& latinPrefix) const {
  std::string key = NormalizeLatin(latinPrefix);
  return !key.empty() && prefixes_.count(key) > 0;
}

}  // namespace ProjectKey
