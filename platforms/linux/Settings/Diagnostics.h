#pragma once
#include "Rows.h"
#include <sys/utsname.h>
#include <cstdlib>
#include <initializer_list>
#include <sstream>
#include <string_view>

namespace ProjectKey::SettingsRows {
// Never print environment strings or config values directly, even for known keys.
inline const char* DiagnosticEnvironment(const char* name, std::initializer_list<const char*> choices) {
  if (auto value = std::getenv(name))
    for (auto choice : choices)
      if (std::string_view(value) == choice) return choice;
  return "unknown";
}

template <typename Lookup>
std::string Diagnostics(bool gtk, bool available, Lookup lookup) {
  std::ostringstream out;
  utsname os{};
  uname(&os);
  out << "Project Key Diagnostics v1\nVersion: " PROJECTKEY_VERSION "\nPlatform: Linux "
      << std::string(os.release).substr(0, std::string(os.release).find_first_not_of("0123456789."))
      << " " << os.machine << "\nFramework: Fcitx5 / " << (gtk ? "GTK" : "Qt")
      << "\nDesktop: " << DiagnosticEnvironment("XDG_CURRENT_DESKTOP", {"GNOME", "KDE", "sway", "niri", "Hyprland", "XFCE", "ubuntu:GNOME"})
      << "\nSession: " << DiagnosticEnvironment("XDG_SESSION_TYPE", {"wayland", "x11"})
      << "\n\n[Settings]\n";
  if (!available) out << "Fcitx5 config unavailable\n";
  // Every switch and picker of the window, a picker by its option's text: none can hold what the user typed.
  auto add = [&](const Row& row) {
    if (row.kind != Row::kToggle && row.kind != Row::kChoice && row.kind != Row::kInputMethod) return;
    const auto value = lookup(row.key);
    const char* safe = "unknown";
    if (row.kind == Row::kToggle) safe = value == "True" ? "true" : value == "False" ? "false" : "unknown";
    for (size_t i = 0; i < row.values.size(); i++)
      if (value == row.values[i]) safe = row.shown.empty() ? row.values[i] : row.shown[i];
    if (row.methods) for (const auto& method : *row.methods) for (auto layout : method.values) if (value == layout) safe = layout;
    out << row.key << ": " << safe << "\n";
  };
  if (available) {
    for (const auto& group : Groups())
      if (group.title != std::string_view(kStatistics)) for (const auto& row : group.rows) add(row);
    add(kCheckForUpdatesRow);
  }
  out << "\n[Speech]\n" << std::boolalpha
      << "BlackBearInstalled: " << !AddOnVersion(kSpeechModels[0]).empty()
      << "\nQwenInstalled: " << !AddOnVersion(kSpeechModels[1]).empty();
  return out.str();
}
}  // namespace ProjectKey::SettingsRows
