using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using CommunityToolkit.WinUI.Controls;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.Win32;
using Microsoft.Windows.Storage.Pickers;
using Windows.System;

namespace ProjectKey.Settings;

// 遊戲模式, and the apps it knows, which the engine server lists as they are played (core/engine/common/GameApps.h).
public sealed partial class MainWindow {
  private void BindGameMode() {
    Bind(GameMode, "GameMode", false);
    showDefaults.Add(ShowGames);
    languageRefresh.Add(ShowGames);
    Activated += (_, args) => {  // one may have been played since
      if (args.WindowActivationState != WindowActivationState.Deactivated) ShowGames();
    };
    ShowGames();
  }

  // One app a line: name, on, off or auto, its chat keys and, when there are any, those not to guess again, with tabs
  // between and commas between keys.
  private static List<string[]> ReadGames() {
    using RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key);
    return (key?.GetValue("GameApps") as string ?? "").Split('\n', StringSplitOptions.RemoveEmptyEntries)
      .Select(line => line.Split('\t')).Where(fields => fields.Length >= 3).ToList();
  }

  private static void WriteGames(IEnumerable<string[]> games) {
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
    key.SetValue("GameApps", string.Concat(games.Select(fields => string.Join('\t', fields) + "\n")), RegistryValueKind.String);
  }

  // Changes the app's line as it is now: the server may have written the list since it was shown.
  private static void ChangeGame(string name, Func<string[], string[]?> change) =>
    WriteGames(ReadGames().Select(fields => fields[0] == name ? change(fields) : fields).OfType<string[]>().ToList());

  private static IEnumerable<string> GameKeys(string[] game, int field) =>
    game.Length > field ? game[field].Split(',', StringSplitOptions.RemoveEmptyEntries) : [];

  private static void SetChatKey(string name, string key, bool on) {
    using RegistryKey registry = Registry.CurrentUser.CreateSubKey(Key);
    if (SetGameChatKey(registry.GetValue("GameApps") as string ?? "", name, key, on) is { } changed) {
      registry.SetValue("GameApps", changed, RegistryValueKind.String);
    }
  }

  // The stored list with the key set to open the app's chats or not, null when it is empty: the engine's rule
  // (Settings/GameApps.cpp).
  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? SetGameChatKey([MarshalAs(UnmanagedType.LPUTF8Str)] string stored,
                                               [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
                                               [MarshalAs(UnmanagedType.LPUTF8Str)] string key, bool opens);

  // Last on the page, in its spacing: no panel of their own, which would take a gap when empty.
  private readonly List<SettingsExpander> gameCards = new();
  private string? shownGames;

  private static string GamesShown(List<string[]> games) =>
    string.Join('\n', games.Select(fields => string.Join('\t', fields))) + InterfaceLanguage.Text("移除");

  private void ShowGames() {
    List<string[]> games = ReadGames();
    if (GamesShown(games) == shownGames) return;  // the focus stays where it is
    shownGames = GamesShown(games);
    var open = gameCards.Where(card => card.IsExpanded).Select(card => (string)card.Header).ToHashSet();
    foreach (SettingsExpander card in gameCards) GamesPage.Children.Remove(card);
    gameCards.Clear();
    NoGames.Visibility = games.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    foreach (string[] game in games) {
      SettingsExpander card = GameCard(game);
      card.IsExpanded = open.Contains(game[0]);
      gameCards.Add(card);
      GamesPage.Children.Add(card);
    }
  }

  private SettingsExpander GameCard(string[] game) {
    string name = game[0];
    var on = new ToggleSwitch {
      IsOn = game[1] != "off", OffContent = InterfaceLanguage.Text("關閉"), OnContent = InterfaceLanguage.Text("開啟"),
    };
    AutomationProperties.SetName(on, name);
    var card = new SettingsExpander { Header = name, Content = on };
    void ShowKeys() {
      string keys = string.Join(", ", ReadGames().Where(fields => fields[0] == name).SelectMany(fields => GameKeys(fields, 2)));
      card.Description = keys == "" ? InterfaceLanguage.Text("尚未設定聊天鍵") : InterfaceLanguage.Text("聊天鍵：%s").Replace("%s", keys);
      shownGames = GamesShown(ReadGames());
    }
    ShowKeys();
    var keysCard = new SettingsCard {
      Header = InterfaceLanguage.Text("聊天鍵"), Description = InterfaceLanguage.Text("在遊戲中按下任一聊天鍵即啟用輸入法"),
      Content = ChatKeyButtons(name, GameKeys(game, 2).ToList(), ShowKeys), IsEnabled = on.IsOn,
    };
    on.Toggled += (_, _) => {
      ChangeGame(name, fields => [fields[0], on.IsOn ? "on" : "off", .. fields[2..]]);
      keysCard.IsEnabled = on.IsOn;
      ShowKeys();
    };
    var remove = new Button { Content = InterfaceLanguage.Text("移除") };
    remove.Click += (_, _) => {
      ChangeGame(name, _ => null);
      ShowGames();
    };
    card.Items.Add(keysCard);
    card.Items.Add(new SettingsCard {
      Header = InterfaceLanguage.Text("從清單移除"), Description = InterfaceLanguage.Text("同時清除此遊戲的聊天鍵設定"), Content = remove,
    });
    return card;
  }

  // A button for each key many games use and each one set besides, pressed when it opens this game's chat, then one
  // that adds the next key pressed.
  private static StackPanel ChatKeyButtons(string name, List<string> set, Action changed) {
    var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
    ToggleButton KeyButton(string key) {
      var button = new ToggleButton { Content = key, IsChecked = set.Contains(key), MinWidth = 36 };
      void Change(bool isOn) {
        SetChatKey(name, key, isOn);
        changed();
      }
      button.Checked += (_, _) => Change(true);
      button.Unchecked += (_, _) => Change(false);
      return button;
    }
    foreach (string key in new[] { "Enter", "T", "Y", "/" }.Union(set)) row.Children.Add(KeyButton(key));

    var add = new ToggleButton { Content = InterfaceLanguage.Text("其他按鍵…") };
    add.Checked += (_, _) => add.Content = InterfaceLanguage.Text("請按下按鍵（Esc 取消）");
    add.Unchecked += (_, _) => add.Content = InterfaceLanguage.Text("其他按鍵…");
    add.LostFocus += (_, _) => add.IsChecked = false;
    add.PreviewKeyDown += (_, args) => {
      if (add.IsChecked != true || args.Key == VirtualKey.Tab) return;
      args.Handled = true;  // Enter and Space would click the button
      if (args.KeyStatus.WasKeyDown) return;
      if (args.Key == VirtualKey.Escape) {
        add.IsChecked = false;
        return;
      }
      string key = FormatKeyName((int)args.Key);
      // As the engine names them (GameMode.cpp's KeyName).
      if (key != "Enter" && !(key.Length == 1 && key[0] is > ' ' and < '\x7F' and not ',')) {
        add.Content = InterfaceLanguage.Text("不支援此按鍵，請改用其他按鍵");
        return;
      }
      ToggleButton? button = row.Children.OfType<ToggleButton>().FirstOrDefault(other => other != add && (string)other.Content == key);
      if (button == null) {
        button = KeyButton(key);
        row.Children.Insert(row.Children.Count - 1, button);
      }
      add.IsChecked = false;
      button.IsChecked = true;
    };
    row.Children.Add(add);
    return row;
  }

  private async void OnAddGame(object sender, RoutedEventArgs args) {
    var picker = new FileOpenPicker(AppWindow.Id);
    picker.FileTypeFilter.Add(".exe");
    PickFileResult? picked = await picker.PickSingleFileAsync();
    if (picked == null) return;
    string name = Path.GetFileName(picked.Path).ToLowerInvariant();  // as the server names it
    if (ReadGames().Any(game => game[0] == name)) ChangeGame(name, game => [game[0], "on", .. game[2..]]);
    else WriteGames([.. ReadGames(), [name, "on", ""]]);
    ShowGames();
    SettingsExpander card = gameCards.First(shown => (string)shown.Header == name);
    card.IsExpanded = true;
    // Once its rows are laid out.
    DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () => card.StartBringIntoView());
  }
}
