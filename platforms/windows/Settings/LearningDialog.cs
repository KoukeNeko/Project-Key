using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Threading.Tasks;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace ProjectKey.Settings;

// 學習紀錄: what the engine learned, listed from its files and deleted from them by the engine's
// own code (LearningReport.cpp); the engine reads a changed file again on its own.
internal sealed class LearningDialog {
  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? LearningReport(string folder);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ForgetChoices(string folder, [MarshalAs(UnmanagedType.LPUTF8Str)] string lines);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ForgetTyped(string folder, [MarshalAs(UnmanagedType.LPUTF8Str)] string lines);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ClearLearning(string folder);

  private record LearnedChoice(string Word, string Reading, bool Pinyin, bool NewWord);
  private record LearnedTyped(string Triple, string Text, bool Start, bool End, int Count);

  // Of the most typed, only so many are listed; the search finds the rest.
  private const int TypedListed = 200;

  private readonly string folder;
  private List<LearnedChoice> choices = [];
  private List<LearnedTyped> typed = [];
  private readonly SelectorBar tabs = new();
  private readonly TextBox search = new() { PlaceholderText = InterfaceLanguage.Text("搜尋") };
  private readonly StackPanel list = new() { Spacing = 2 };
  private readonly ScrollViewer scroll;
  private readonly TextBlock message = new() { HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 24, 0, 24) };
  private readonly InfoBar warning = new() {
    Severity = InfoBarSeverity.Warning, IsClosable = false, Title = InterfaceLanguage.Text("無法讀取紀錄")
  };
  private readonly Button deleteMatches = new() { Content = InterfaceLanguage.Text("刪除符合項目…") };
  private readonly Button clear = new() { Content = InterfaceLanguage.Text("全部清除…"), HorizontalAlignment = HorizontalAlignment.Right };
  private readonly Brush secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];

  internal LearningDialog(string folder) {
    this.folder = folder;
    scroll = new ScrollViewer { Content = list, Height = 380 };
    tabs.Items.Add(new SelectorBarItem { Text = InterfaceLanguage.Text("選字紀錄"), IsSelected = true });
    tabs.Items.Add(new SelectorBarItem { Text = InterfaceLanguage.Text("常用字串") });
    var retry = new Button { Content = InterfaceLanguage.Text("重試") };
    retry.Click += (_, _) => { Reload(); Fill(); };
    warning.ActionButton = retry;
    deleteMatches.Click += (_, _) => DeleteMatches();
    clear.Click += (_, _) => ClearAll();
    search.TextChanged += (_, _) => Fill();
    tabs.SelectionChanged += (_, _) => Fill();
  }

  internal async Task Show(XamlRoot root) {
    var actions = new Grid();
    actions.Children.Add(deleteMatches);
    actions.Children.Add(clear);
    var content = new StackPanel { Spacing = 12, Width = 480 };
    foreach (UIElement part in new UIElement[] { warning, tabs, search, scroll, message, actions }) content.Children.Add(part);
    Reload();
    Fill();
    var dialog = new ContentDialog {
      XamlRoot = root, Title = InterfaceLanguage.Text("學習紀錄"), Content = content,
      CloseButtonText = InterfaceLanguage.Text("完成"), DefaultButton = ContentDialogButton.Close
    };
    await dialog.ShowAsync();
  }

  private bool ShowingTyped() => tabs.SelectedItem == tabs.Items[1];
  private static string ReadingText(string reading) => reading.Replace('-', ' ');
  private static bool ChoiceMatches(LearnedChoice choice, string query) => choice.Word.Contains(query) || ReadingText(choice.Reading).Contains(query);
  private static bool TypedMatches(LearnedTyped item, string query) => item.Text.Contains(query);

  private void ShowMessage(string text) {
    message.Text = text;
    bool rows = list.Children.Count > 0;
    scroll.Visibility = rows ? Visibility.Visible : Visibility.Collapsed;
    message.Visibility = rows ? Visibility.Collapsed : Visibility.Visible;
  }

  private void Reload() {
    warning.IsOpen = false;
    try {
      using var json = JsonDocument.Parse(LearningReport(folder) ?? throw new InvalidDataException());
      choices = json.RootElement.GetProperty("choices").EnumerateArray().Select(c => new LearnedChoice(
          c.GetProperty("word").GetString()!, c.GetProperty("reading").GetString()!, c.GetProperty("pinyin").GetBoolean(), c.GetProperty("newWord").GetBoolean())).ToList();
      typed = json.RootElement.GetProperty("typed").EnumerateArray().Select(t => new LearnedTyped(
          t.GetProperty("triple").GetString()!, t.GetProperty("text").GetString()!, t.GetProperty("start").GetBoolean(),
          t.GetProperty("end").GetBoolean(), t.GetProperty("count").GetInt32())).ToList();
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or JsonException or InvalidDataException
                                 or InvalidOperationException or KeyNotFoundException) {
      warning.Message = MainWindow.StorageMessage("無法讀取紀錄");
      warning.IsOpen = true;
      choices = [];
      typed = [];
    }
  }

  // Deletions go through the engine's code; false, with the message shown, when a file could not be written.
  private bool Forget(List<LearnedChoice> forgotten, List<LearnedTyped> forgottenTyped) {
    string choiceLines = string.Join("\n", forgotten.Select(c => $"{(c.Pinyin ? 1 : 0)}\t{c.Reading}\t{c.Word}"));
    string typedLines = string.Join("\n", forgottenTyped.Select(t => t.Triple));
    bool done;
    try {
      done = (choiceLines.Length == 0 || ForgetChoices(folder, choiceLines) != 0) && (typedLines.Length == 0 || ForgetTyped(folder, typedLines) != 0);
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      done = false;
    }
    Reload();
    return done;
  }

  private UIElement Row(string title, string subtitle, string? tag, Func<bool> forgetRow) {
    var grid = new Grid {
      Padding = new Thickness(12, 6, 4, 6), CornerRadius = new CornerRadius(4),
      Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"]
    };
    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
    var text = new StackPanel();
    text.Children.Add(new TextBlock { Text = title });
    text.Children.Add(new TextBlock { Text = subtitle, Foreground = secondary, Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"] });
    grid.Children.Add(text);
    if (tag != null) {
      var label = new TextBlock { Text = tag, Foreground = secondary, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 8, 0) };
      Grid.SetColumn(label, 1);
      grid.Children.Add(label);
    }
    var remove = new Button { Content = new SymbolIcon(Symbol.Delete), Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent), BorderThickness = new Thickness(0) };
    ToolTipService.SetToolTip(remove, InterfaceLanguage.Text("刪除"));
    AutomationProperties.SetName(remove, InterfaceLanguage.Text("刪除"));
    // Only the row goes, so the list keeps its scroll position.
    remove.Click += (_, _) => {
      if (!forgetRow()) {
        ShowMessage(InterfaceLanguage.Text("無法刪除"));
        message.Visibility = Visibility.Visible;
        return;
      }
      list.Children.Remove(grid);
      ShowMessage(InterfaceLanguage.Text("沒有紀錄"));
    };
    Grid.SetColumn(remove, 2);
    grid.Children.Add(remove);
    return grid;
  }

  private void Fill() {
    string query = search.Text;
    list.Children.Clear();
    search.IsEnabled = tabs.IsEnabled = clear.IsEnabled = !warning.IsOpen;
    if (warning.IsOpen) {
      deleteMatches.IsEnabled = false;
      scroll.Visibility = message.Visibility = Visibility.Collapsed;
      return;
    }
    int matches = 0;
    if (!ShowingTyped()) {
      foreach (var choice in choices.Where(c => ChoiceMatches(c, query))) {
        matches++;
        list.Children.Add(Row(choice.Word, ReadingText(choice.Reading), choice.NewWord ? InterfaceLanguage.Text("新詞") : null, () => Forget([choice], [])));
      }
    } else {
      foreach (var item in typed.Where(t => TypedMatches(t, query))) {
        if (matches++ >= TypedListed) continue;
        string? tag = item.Start ? InterfaceLanguage.Text("句首") : item.End ? InterfaceLanguage.Text("句尾") : null;
        list.Children.Add(Row(item.Text, InterfaceLanguage.Text("%s 次").Replace("%s", item.Count.ToString()), tag, () => Forget([], [item])));
      }
    }
    ShowMessage(InterfaceLanguage.Text("沒有紀錄"));
    deleteMatches.IsEnabled = query.Length > 0 && matches > 0;
  }

  // A dialog cannot open over this one, so the confirmations are flyouts on their buttons.
  private void Confirm(Button button, string title, string action, Action confirmed) {
    var flyout = new Flyout();
    var panel = new StackPanel { Spacing = 12, MaxWidth = 280 };
    panel.Children.Add(new TextBlock { Text = title, TextWrapping = TextWrapping.Wrap, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] });
    panel.Children.Add(new TextBlock { Text = InterfaceLanguage.Text("此操作無法復原。"), TextWrapping = TextWrapping.Wrap });
    var go = new Button { Content = action };
    go.Click += (_, _) => {
      flyout.Hide();
      confirmed();
    };
    panel.Children.Add(go);
    flyout.Content = panel;
    flyout.ShowAt(button);
  }

  private void DeleteMatches() {
    string query = search.Text;
    List<LearnedChoice> matchedChoices = ShowingTyped() ? [] : choices.Where(c => ChoiceMatches(c, query)).ToList();
    List<LearnedTyped> matchedTyped = ShowingTyped() ? typed.Where(t => TypedMatches(t, query)).ToList() : [];
    string title = InterfaceLanguage.Text("刪除 %s 筆項目？").Replace("%s", (matchedChoices.Count + matchedTyped.Count).ToString());
    Confirm(deleteMatches, title, InterfaceLanguage.Text("刪除"), () => {
      bool done = Forget(matchedChoices, matchedTyped);
      Fill();
      if (!done) ShowMessage(InterfaceLanguage.Text("無法刪除"));
    });
  }

  private void ClearAll() {
    Confirm(clear, InterfaceLanguage.Text("清除所有學習紀錄？"), InterfaceLanguage.Text("清除"), () => {
      bool done;
      try {
        done = ClearLearning(folder) != 0;
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        done = false;
      }
      Reload();
      Fill();
      if (!done) ShowMessage(InterfaceLanguage.Text("無法刪除"));
    });
  }
}
