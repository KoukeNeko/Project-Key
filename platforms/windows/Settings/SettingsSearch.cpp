// The search for the settings window: the engine's own (common/SettingsSearch.h).
#include "Returned.h"
#include "common/SettingsSearch.h"

// The found settings' line numbers, best first and separated by commas; null for none.
extern "C" __declspec(dllexport) char* FindSettings(const char* query, const char* settings) noexcept {
  std::string lines;
  for (size_t line : ProjectKey::FindSettings(query, settings)) lines += (lines.empty() ? "" : ",") + std::to_string(line);
  return Returned(lines);
}
