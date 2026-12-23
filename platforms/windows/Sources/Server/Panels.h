// The windows the server draws for the text services of version 5 and later (Protocol::kPlace):
// the candidate window, the Tab hint and the 中／英 badge with dictation in its place. They live on
// a thread of their own with a message loop; the connections' threads hand them work.
#pragma once

#include <cstdint>
#include <vector>

#include "Common/Protocol.h"

namespace ProjectKey::Panels {

// Starts the windows' thread; once, before the first connection.
bool Start();  // false when no window of its thread can be shown
// Static UI labels only, no paths or user data.
void NotifyStorageFailure(const char* category, const char* reason);
// What a reply showed or hid (its kShowPanel to kDictation operations), placed where `place` says,
// for `connection`. Without operations, the windows `connection` shows move to the place, as the
// document laid out again.
void ToggleKeyboard(bool romanized);
void Place(uint64_t connection, std::vector<Protocol::Operation> operations, const Protocol::Place& place, int appearance,
           int themeColor, uint32_t customThemeColor);
// Hides the windows if `connection` shows them: its app lost the focus or went away.
void Hide(uint64_t connection);

// Whether a reply operation is one of the windows'.
inline bool IsWindowOperation(Protocol::Op op) {
  return op == Protocol::Op::kShowPanel || op == Protocol::Op::kHidePanel || op == Protocol::Op::kShowHint ||
         op == Protocol::Op::kHideHint || op == Protocol::Op::kIndicator || op == Protocol::Op::kDictation;
}

}  // namespace ProjectKey::Panels
