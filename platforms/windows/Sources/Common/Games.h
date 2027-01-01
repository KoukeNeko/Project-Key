// Which programs are games, for 遊戲模式 (GameMode): by where the game stores install them, and by those Windows has noted.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace ProjectKey {

namespace Games {

inline std::wstring Lower(std::wstring path) {
  std::transform(path.begin(), path.end(), path.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return path;
}

// The strings of a JSON field that is one or a list of them; none where it is missing or something else.
// shortcut: \u escapes are not read; the launcher writes UTF-8, so read them once it does otherwise.
inline std::vector<std::string> Strings(const std::string& json, const std::string& field) {
  std::vector<std::string> found;
  size_t at = json.find('"' + field + '"');
  if (at == std::string::npos) return found;
  at = json.find_first_not_of(" \t\r\n:", at + field.size() + 2);
  const bool list = at != std::string::npos && json[at] == '[';
  if (list) at++;
  while ((at = json.find_first_not_of(" \t\r\n,", at)) != std::string::npos && json[at] == '"') {
    std::string text;
    for (at++; at < json.size() && json[at] != '"'; at++) {
      if (json[at] == '\\' && at + 1 < json.size()) at++;
      text += json[at];
    }
    found.push_back(std::move(text));
    if (!list) break;
    at++;
  }
  return found;
}

}  // namespace Games

// The folders of the games the Epic Games Launcher installed, by its manifests (*.item, JSON); it installs Unreal
// Engine and its plugins too, which are none.
inline std::vector<std::wstring> EpicGames(const std::filesystem::path& manifests) {
  std::vector<std::wstring> folders;
  std::error_code error;
  for (std::filesystem::directory_iterator at(manifests, error), end; !error && at != end; at.increment(error)) {
    if (at->path().extension() != ".item") continue;
    std::ifstream file(at->path(), std::ios::binary);
    const std::string json{std::istreambuf_iterator<char>(file), {}};
    const auto categories = Games::Strings(json, "AppCategories"), location = Games::Strings(json, "InstallLocation");
    if (std::ranges::count(categories, "games") && !location.empty() && !location[0].empty()) {
      folders.push_back(std::filesystem::path(std::u8string(location[0].begin(), location[0].end())).make_preferred().wstring());
    }
  }
  return folders;
}

// Whether Windows has taken the program at this full path for a game: it notes those it sees played, from any launcher,
// for the Game Bar. Undocumented, so only ever one more sign of a game.
// shortcut: by the program alone, so what else runs in the same java.exe as a Minecraft counts too; compare its
// Arguments value once that comes up.
inline bool WindowsKnowsGame(const std::wstring& program) {
  HKEY games = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"System\\GameConfigStore\\Children", 0, KEY_READ, &games) != ERROR_SUCCESS) return false;
  bool found = false;
  wchar_t name[256];
  for (DWORD i = 0, length = 256; !found && RegEnumKeyExW(games, i, name, &length, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
       i++, length = 256) {
    wchar_t path[1024];
    DWORD size = sizeof(path);
    found = RegGetValueW(games, name, L"MatchedExeFullPath", RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS &&
            _wcsicmp(path, program.c_str()) == 0;
  }
  RegCloseKey(games);
  return found;
}

// Whether the program at this full path is an installed game: in a Steam library, the Xbox app's folder or one of epic.
// Other games Windows does not know either, and programs Steam sells that are none, are for the user to say in the input menu.
inline bool InstalledAsGame(const std::wstring& program, const std::vector<std::wstring>& epic) {
  const std::wstring path = Games::Lower(program);
  if (path.find(L"\\steamapps\\common\\") != std::wstring::npos) return true;
  if (path.size() > 1 && std::wstring_view(path).substr(1).starts_with(L":\\xboxgames\\")) return true;
  return std::ranges::any_of(epic, [&](const std::wstring& folder) {
    std::wstring inside = Games::Lower(folder);
    if (inside.back() != L'\\') inside += L'\\';
    return path.starts_with(inside);
  });
}

}  // namespace ProjectKey