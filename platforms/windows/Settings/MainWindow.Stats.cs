using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  private void RefreshStats(object sender, RoutedEventArgs args) => LoadStats();

  private static Grid StatsRow(StackPanel parent, double gap = 0) {
    var row = new Grid { ColumnSpacing = gap };
    parent.Children.Add(row);
    return row;
  }

  private static void StatsCell(Grid row, FrameworkElement child, int weight = 1) {
    Grid.SetColumn(child, row.ColumnDefinitions.Count);
    row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(weight, GridUnitType.Star) });
    row.Children.Add(child);
  }

  private static TextBlock StatText(string text, double size = 13) =>
      new() { Text = text, FontSize = size, TextWrapping = TextWrapping.Wrap };

  private static SolidColorBrush StatsColor(int color) => new(ColorOf(color));

  private void ShowStats(JsonElement data) {
    var totals = StatsRow(StatsReport, 8);
    string[] titles = ["累計擊鍵", "送出字數", "退格率"];
    for (int i = 0; i < titles.Length; i++) {
      var cell = new StackPanel { Spacing = 2 };
      cell.Children.Add(StatText(InterfaceLanguage.Text(titles[i])));
      cell.Children.Add(StatText(data.GetProperty("totals")[i].ToString(), 20));
      StatsCell(totals, cell);
    }
    int[] colors = [0x303b42, 0x294d50, 0x236561, 0x148575, 0x18a892, 0x65dfbd];
    var heading = StatsRow(StatsReport);
    StatsCell(heading, StatText(InterfaceLanguage.Text("鍵盤熱力圖"), 15));
    var scale = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 3, HorizontalAlignment = HorizontalAlignment.Right };
    scale.Children.Add(StatText(InterfaceLanguage.Text("少")));
    foreach (int color in colors) scale.Children.Add(new Border { Width = 11, Height = 8, Background = StatsColor(color), CornerRadius = new CornerRadius(2) });
    scale.Children.Add(StatText(InterfaceLanguage.Text("多")));
    StatsCell(heading, scale);
    var board = new StackPanel { Background = StatsColor(0x151d21), CornerRadius = new CornerRadius(9), Padding = new Thickness(5) };
    StatsReport.Children.Add(board);
    var detail = StatText(InterfaceLanguage.Text("點選按鍵查看次數"));
    Button? selected = null;
    foreach (var keys in data.GetProperty("rows").EnumerateArray()) {
      var row = StatsRow(board);
      foreach (var key in keys.EnumerateArray()) {
        int heat = key.GetProperty("heat").GetInt32(), width = key.GetProperty("width").GetInt32();
        string label = key.GetProperty("label").ToString(), text = key.GetProperty("detail").ToString();
        var cap = new Button {
          Content = label, Padding = new Thickness(0), Margin = new Thickness(1), MinWidth = 0, MinHeight = 0, Height = 28,
          FontSize = width > 4 ? 9 : 11, CornerRadius = new CornerRadius(4), HorizontalAlignment = HorizontalAlignment.Stretch,
          Background = StatsColor(heat < 0 ? 0x20292f : colors[heat]), Foreground = StatsColor(heat >= 4 ? 0x062f29 : 0xffffff),
          IsEnabled = heat >= 0, BorderBrush = StatsColor(0x151d21)
        };
        int join = key.GetProperty("join").GetInt32();
        if (join != 0) {
          cap.Margin = new Thickness(1, join > 0 ? 1 : 0, 1, join < 0 ? 1 : 0);
          cap.Height = 29;
          cap.CornerRadius = join > 0 ? new CornerRadius(4, 4, 0, 4) : new CornerRadius(0, 0, 4, 4);
          cap.BorderThickness = new Thickness(1, join > 0 ? 1 : 0, 1, join < 0 ? 1 : 0);
        }
        void SelectKey() {
          if (selected != null) selected.BorderBrush = StatsColor(0x151d21);
          selected = cap;
          cap.BorderBrush = StatsColor(0xffffff);
          detail.Text = text;
        }
        if (key.GetProperty("selected").GetBoolean()) SelectKey();
        cap.Click += (_, _) => SelectKey();
        ToolTipService.SetToolTip(cap, text);
        StatsCell(row, cap, width);
      }
    }
    StatsReport.Children.Add(detail);
    string other = data.GetProperty("other").ToString();
    if (other.Length > 0) StatsReport.Children.Add(StatText("其他按鍵　" + other, 12));
    StatsReport.Children.Add(StatText(InterfaceLanguage.Text("手指負荷估算（主鍵區，不含空白鍵）"), 15));
    var hands = new StackPanel { Spacing = 6 };
    StatsReport.Children.Add(hands);
    foreach (var hand in data.GetProperty("hands").EnumerateArray()) {
      var pair = StatsRow(hands, 24);
      string finger = hand[0].ToString();
      for (int i = 1; i <= 2; i++) {
        var group = new Grid();
        StatsCell(group, StatText(finger.Length == 0 ? (i == 1 ? InterfaceLanguage.Text("左手") : InterfaceLanguage.Text("右手")) : finger));
        var value = StatText(hand[i].ToString());
        value.HorizontalAlignment = HorizontalAlignment.Right;
        StatsCell(group, value);
        StatsCell(pair, group);
      }
      int left = data.GetProperty("left").GetInt32();
      if (finger.Length == 0 && left >= 0) {
        var bar = StatsRow(hands);
        StatsCell(bar, new Border { Height = 7, Background = StatsColor(0x189987) }, left);
        StatsCell(bar, new Border { Height = 7, Background = StatsColor(0x8597ab) }, 1000 - left);
      }
    }
    StatsReport.Children.Add(StatText(InterfaceLanguage.Text("最近 7 個使用日 · 擊鍵數"), 15));
    var chart = StatsRow(StatsReport, 4);
    foreach (var day in data.GetProperty("days").EnumerateArray()) {
      var column = new StackPanel { Spacing = 4, VerticalAlignment = VerticalAlignment.Bottom };
      var count = StatText(day.GetProperty("count").ToString(), 11);
      var date = StatText(day.GetProperty("date").ToString(), 11);
      count.TextAlignment = date.TextAlignment = TextAlignment.Center;
      column.Children.Add(count);
      column.Children.Add(new Border { Height = Math.Max(1, day.GetProperty("height").GetInt32()),
          Background = StatsColor(0x189987), Margin = new Thickness(4, 0, 4, 0), CornerRadius = new CornerRadius(3) });
      column.Children.Add(date);
      ToolTipService.SetToolTip(column, day.GetProperty("detail").ToString());
      StatsCell(chart, column);
    }
  }

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? TypingReport(string path, int shape, int legends);

  private void LoadStats() {
    StatsReport.Children.Clear();
    string path = UserFolder("typing-stats.txt");
    ClearStatsButton.IsEnabled = false;
    void showFailure(string message) {
      StatsReport.Children.Clear();
      StatsReport.Children.Add(StatText(message));
      var retry = new Button { Content = InterfaceLanguage.Text("重試") };
      retry.Click += (_, _) => LoadStats();
      StatsReport.Children.Add(retry);
    }
    try {
      File.GetAttributes(path);
      ClearStatsButton.IsEnabled = true;
    } catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) {
      StatsReport.Children.Add(StatText(InterfaceLanguage.Text("尚無統計資料。啟用統計並輸入文字後，返回此頁查看更新。")));
      return;
    } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
      showFailure(InterfaceLanguage.Text("無法讀取檔案。請確認存取權限，關閉占用檔案的程式後重試。"));
      return;
    }
    try {
      var body = TypingReport(path, StatsShape.SelectedIndex, StatsLegends.SelectedIndex);
      using var json = JsonDocument.Parse(body ?? throw new InvalidDataException());
      ShowStats(json.RootElement);
    } catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or JsonException or InvalidDataException
                                or InvalidOperationException or KeyNotFoundException or IndexOutOfRangeException or FormatException or ArgumentException) {
      showFailure(StorageMessage("無法讀取統計"));
    }
  }

  private async void ClearStats(object sender, RoutedEventArgs args) {
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text("清除所有打字統計？"), Content = InterfaceLanguage.Text("此操作無法復原。"),
      PrimaryButtonText = InterfaceLanguage.Text("清除"), CloseButtonText = InterfaceLanguage.Text("取消"), DefaultButton = ContentDialogButton.Close
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    try {
      File.Delete(UserFolder("typing-stats.txt"));
      LoadStats();
    } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
      StatsReport.Children.Add(StatText(InterfaceLanguage.Text("無法清除統計")));
    }
  }
}
