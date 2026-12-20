#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engines/pinyin/Reading.h"
#include "model/LatticeDecoder.h"

namespace ProjectKey {

// UTF-8 byte offsets differ when CJK spacing inserts spaces in the sent text.
struct ReviewTarget {
  size_t rawStart, sentStart;
  size_t length;  // Same byte count in both texts: no inserted spaces inside the span.
  std::string reading;
};

// Pick the last unambiguous segment that can be replaced as a single span in
// both texts. Validate the entire commit, including everything after that span.
inline std::optional<ReviewTarget> FindReviewTarget(std::string_view original, std::string_view sent,
                                                    const std::vector<Segment>& segments) {
  std::optional<ReviewTarget> target;
  size_t raw = 0, cursor = 0;
  for (const auto& segment : segments) {
    const auto& text = segment.text;
    if (original.substr(raw, text.size()) != text) return std::nullopt;
    size_t start = cursor;
    for (size_t i = 0; i < text.size(); ++i) {
      // Allow one inserted ASCII space, including at the left boundary.
      if (text[i] != ' ' && cursor < sent.size() && sent[cursor] == ' ') ++cursor;
      if (i == 0) start = cursor;
      if (cursor == sent.size() || sent[cursor] != text[i]) return std::nullopt;
      ++cursor;
    }
    const auto& reading = segment.reading;
    if (!text.empty() && static_cast<unsigned char>(text.front()) >= 0x80 && cursor - start == text.size() &&
        !reading.empty() && reading.front() != '_' && reading.find(LatticeDecoder::kAnyTone) == std::string::npos &&
        reading.find(Reading::kOr) == std::string::npos) {
      target = ReviewTarget{raw, start, text.size(), reading};
    }
    raw += text.size();
  }
  if (raw != original.size() || cursor != sent.size()) return std::nullopt;
  return target;
}

}  // namespace ProjectKey
