// The input method menu, the same on macOS (the input menu), Windows (the language bar's) and Linux
// (Fcitx5's): its items, their order and titles. Each platform shows the items as they come and
// does each command its own way.
#pragma once

#include <string>
#include <vector>

namespace ProjectKey {

// 0 for no command, as Windows' menus have it: the commands are the Windows menu ids.
enum class MenuCommand : unsigned { kSeparator, kSimplified, kFullWidth, kUpdate, kSettings, kEditPhrases, kEditExcluded };

struct MenuItem {
  MenuCommand command;
  std::string title;  // UTF-8; empty for kSeparator
  bool checkable = false;
  bool checked = false;
};

// simplifiedOffered: 簡體中文 is on in the settings, which offers the switch; release: a newer one to
// update to, or empty.
inline std::vector<MenuItem> InputMenu(bool simplifiedOffered, bool simplified, bool fullWidth, const std::string& release) {
  std::vector<MenuItem> items;
  if (simplifiedOffered) items.push_back({MenuCommand::kSimplified, "簡體中文", true, simplified});
  items.push_back({MenuCommand::kFullWidth, "全形", true, fullWidth});
  items.push_back({MenuCommand::kSeparator, ""});
  if (!release.empty()) items.push_back({MenuCommand::kUpdate, "更新到 " + release});
  items.push_back({MenuCommand::kSettings, "設定…"});
  items.push_back({MenuCommand::kEditPhrases, "編輯自訂詞…"});
  items.push_back({MenuCommand::kEditExcluded, "編輯排除詞…"});
  return items;
}

}  // namespace ProjectKey
