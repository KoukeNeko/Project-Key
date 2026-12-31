// The apps 遊戲模式 knows, which the engine server lists as they are played (common/GameApps.h).
#include "Main.h"

#include <algorithm>
#include <cwctype>

#include "Common/DictationKey.h"

namespace ProjectKey::Settings10 {

using Controls::Primitives::ToggleButton;

namespace {

const hstring kGamesValue = to_hstring(kGameApps);

}  // namespace

// Changes the list as it is now: the server may have written it since it was shown.
void SettingsWindow::ChangeGames(const std::function<void(std::vector<GameApp>&)>& change) {
  const std::wstring stored = ReadText(kGamesValue.c_str());
  std::vector<GameApp> games = ReadGameApps(to_string(stored));
  change(games);
  const std::wstring changed(to_hstring(WriteGameApps(games)));
  WriteText(kGamesValue.c_str(), changed);
  if (shownGames_ == stored) shownGames_ = changed;  // the control that changed it shows it already
}

void SettingsWindow::ShowGames() {
  const std::wstring stored = ReadText(kGamesValue.c_str());
  if (shownGames_ == stored) return;  // the focus stays where it is
  shownGames_ = stored;
  const std::vector<GameApp> games = ReadGameApps(to_string(stored));
  games_.Children().Clear();
  for (const GameApp& game : games) games_.Children().Append(GameRow(game));
  noGames_.Visibility(games.empty() ? Visibility::Visible : Visibility::Collapsed);
}

Grid SettingsWindow::GameRow(const GameApp& game) {
  const hstring name = to_hstring(game.name);
  Grid row;
  row.Style(Resource(L"Card"));
  row.RowSpacing(4);
  for (GridLength width : {GridLength{1, GridUnitType::Star}, GridLengthHelper::Auto(), GridLengthHelper::Auto()}) {
    ColumnDefinition column;
    column.Width(width);
    row.ColumnDefinitions().Append(column);
  }
  for (int i = 0; i < 2; i++) {
    RowDefinition line;
    line.Height(GridLengthHelper::Auto());
    row.RowDefinitions().Append(line);
  }
  TextBlock title = Text(name);
  title.VerticalAlignment(VerticalAlignment::Center);
  row.Children().Append(title);

  ContentControl keys;
  keys.IsTabStop(false);
  keys.HorizontalContentAlignment(HorizontalAlignment::Stretch);
  keys.Content(ChatKeys(game));
  keys.IsEnabled(game.on != false);
  Grid::SetRow(keys, 1);
  Grid::SetColumnSpan(keys, 3);

  // Not Toggle and TextButton, whose translations would outlive the row; ShowGames draws it again in another language.
  ToggleSwitch on;
  on.OnContent(box_value(Tr("開啟")));
  on.OffContent(box_value(Tr("關閉")));
  on.IsOn(game.on != false);
  Automation::AutomationProperties::SetName(on, name);
  on.Toggled([this, keys, name = game.name](const IInspectable& sender, auto&&) {
    const bool isOn = sender.as<ToggleSwitch>().IsOn();
    ChangeGames([&](std::vector<GameApp>& games) {
      if (auto app = std::ranges::find(games, name, &GameApp::name); app != games.end()) app->on = isOn;
    });
    keys.IsEnabled(isOn);
  });
  Grid::SetColumn(on, 1);
  row.Children().Append(on);

  Button remove;
  remove.Content(box_value(Tr("移除")));
  Automation::AutomationProperties::SetName(remove, Tr("移除") + L" " + name);
  ToolTipService::SetToolTip(remove, box_value(Tr("同時清除此遊戲的聊天鍵設定")));
  remove.Click([this, name = game.name](auto&&, auto&&) {
    shownGames_.reset();
    ChangeGames([&](std::vector<GameApp>& games) { std::erase_if(games, [&](const GameApp& app) { return app.name == name; }); });
    ShowGames();
  });
  Grid::SetColumn(remove, 2);
  row.Children().Append(remove);
  row.Children().Append(keys);  // last, as Tab goes
  return row;
}

// A button for each key many games use and each one set besides, pressed when it opens this game's chat, then one
// that adds the next key pressed.
StackPanel SettingsWindow::ChatKeys(const GameApp& game) {
  VariableSizedWrapGrid keys;
  keys.Orientation(Orientation::Horizontal);
  keys.ItemWidth(64);
  keys.ItemHeight(36);
  auto addKey = [this, keys, name = game.name](const std::string& key, bool set) {
    ToggleButton button;
    button.Content(box_value(to_hstring(key)));
    button.IsChecked(set);
    button.HorizontalAlignment(HorizontalAlignment::Stretch);
    button.Margin({0, 0, 4, 4});
    Automation::AutomationProperties::SetName(button, Tr("聊天鍵：%s", std::wstring(to_hstring(key))));
    auto changed = [this, name, key](const IInspectable& sender, auto&&) {
      const bool on = sender.as<ToggleButton>().IsChecked().Value();
      ChangeGames([&](std::vector<GameApp>& games) {
        auto app = std::ranges::find(games, name, &GameApp::name);
        if (app == games.end()) return;
        std::erase(app->chatKeys, key);
        std::erase(app->otherKeys, key);
        (on ? app->chatKeys : app->otherKeys).push_back(key);  // turned off, it is not guessed again
      });
    };
    button.Checked(changed);
    button.Unchecked(changed);
    keys.Children().Append(button);
    return button;
  };
  std::vector<std::string> names = {"Enter", "T", "Y", "/"};
  for (const std::string& key : game.chatKeys) {
    if (std::ranges::find(names, key) == names.end()) names.push_back(key);
  }
  for (const std::string& key : names) addKey(key, std::ranges::find(game.chatKeys, key) != game.chatKeys.end());

  ToggleButton add;
  auto say = [](const IInspectable& button, const char* text) { button.as<ToggleButton>().Content(Text(Tr(text))); };  // which wraps
  say(add, "其他按鍵…");
  add.Checked([this, say](const IInspectable& sender, auto&&) {
    say(sender, "請按下按鍵（Esc 取消）");
    SetPropW(hwnd, kRecordingKeyProp, reinterpret_cast<HANDLE>(1));  // as BindHotkey's
    stopRecording_ = [button = sender.as<ToggleButton>()] { button.IsChecked(false); };
  });
  add.Unchecked([this, say](const IInspectable& sender, auto&&) {
    RemovePropW(hwnd, kRecordingKeyProp);
    say(sender, "其他按鍵…");
  });
  add.LostFocus([](const IInspectable& sender, auto&&) { sender.as<ToggleButton>().IsChecked(false); });
  add.PreviewKeyDown([keys, addKey, say](const IInspectable& sender, const Input::KeyRoutedEventArgs& args) {
    auto button = sender.as<ToggleButton>();
    const int vk = static_cast<int>(args.Key());
    if (!button.IsChecked().Value() || vk == VK_TAB) return;
    args.Handled(true);  // Enter and Space would click the button
    if (args.KeyStatus().WasKeyDown) return;
    if (vk == VK_ESCAPE) return button.IsChecked(false);
    const std::wstring key = FormatHotkey(vk, 0);
    // As the engine names them (GameMode.cpp's KeyName).
    if (key != L"Enter" && !(key.size() == 1 && key[0] > L' ' && key[0] < 0x7F && key[0] != L',')) {
      return say(sender, "不支援此按鍵，請改用其他按鍵");
    }
    ToggleButton chosen{nullptr};
    for (const UIElement& child : keys.Children()) {
      if (unbox_value<hstring>(child.as<ToggleButton>().Content()) == key) chosen = child.as<ToggleButton>();
    }
    if (!chosen) chosen = addKey(to_string(key), false);
    button.IsChecked(false);
    chosen.IsChecked(true);
  });

  StackPanel panel;
  panel.Spacing(4);
  panel.Children().Append(Text(Tr("聊天鍵"), StyleNamed(L"Caption")));
  panel.Children().Append(keys);
  panel.Children().Append(add);
  return panel;
}

void SettingsWindow::AddGame(Button from) {
  const PickedFile picked = PickFile(hwnd, L"*.exe", L"*.exe");
  from.Content(box_value(Tr(picked.failed ? "無法開啟" : "加入遊戲…")));
  if (!picked.path) return;
  std::wstring file = std::filesystem::path(*picked.path).filename().wstring();
  std::transform(file.begin(), file.end(), file.begin(), towlower);  // as the server names it
  uint32_t index = 0;
  shownGames_.reset();
  ChangeGames([&](std::vector<GameApp>& games) {
    auto game = std::ranges::find(games, to_string(file), &GameApp::name);
    if (game == games.end()) game = games.insert(game, GameApp{to_string(file), {}, {}, {}});
    game->on = true;
    index = static_cast<uint32_t>(game - games.begin());
  });
  ShowGames();
  // Once it is laid out.
  Windows::System::DispatcherQueue::GetForCurrentThread().TryEnqueue(
      Windows::System::DispatcherQueuePriority::Low, [row = games_.Children().GetAt(index)] { row.StartBringIntoView(); });
}

}  // namespace ProjectKey::Settings10
