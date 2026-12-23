using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  // 自訂標點寬度, which 標點寬度's 自訂 shows: a button for each mark, on a character's box, filled for full-width and
  // on the left half only for half-width, as the mode badge draws 全半形. HalfWidthMarks has a bit per mark.
  private void BindWidthMarks() {
    void ShowCustom() => HalfWidthMarksCard.Visibility = HalfWidthPunctuation.SelectedIndex == 2 ? Visibility.Visible : Visibility.Collapsed;
    HalfWidthPunctuation.SelectionChanged += (_, _) => ShowCustom();
    ShowCustom();

    string[][][] groups = WidthMarks()!.Split("\n\n").Select(group => group.Split('\n').Select(mark => mark.Split('\t')).ToArray()).ToArray();
    int half = Read("HalfWidthMarks", DefaultHalfWidthMarks());
    var show = new List<Action>();
    void Show() {
      foreach (Action each in show) each();
    }
    // The other marks stay as saved, maybe by another window.
    void Save(int bits, bool toHalf) {
      int saved = Read("HalfWidthMarks", DefaultHalfWidthMarks());
      half = toHalf ? saved | bits : saved & ~bits;
      Write("HalfWidthMarks", half);
      Show();
    }
    TextBlock AddNote(string source) {
      var note = new TextBlock { TextWrapping = TextWrapping.Wrap, Style = (Style)Application.Current.Resources["MarkNote"] };
      show.Add(() => note.Text = InterfaceLanguage.Text(source));
      HalfWidthMarks.Children.Add(note);
      return note;
    }

    int bit = 1;
    foreach (var (group, title) in groups.Zip(["標點", "符號"])) {
      int bits = (bit << group.Length) - bit;
      var name = new TextBlock { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 8, 0),
                                 Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] };
      var line = new StackPanel { Orientation = Orientation.Horizontal, Children = { name } };
      show.Add(() => name.Text = InterfaceLanguage.Text(title));
      foreach (bool toHalf in new[] { false, true }) {
        var all = new HyperlinkButton();
        all.Click += (_, _) => Save(bits, toHalf);
        show.Add(() => {
          string label = InterfaceLanguage.Text(toHalf ? "全部半形" : "全部全形");
          all.Content = label;
          AutomationProperties.SetName(all, InterfaceLanguage.Text(title) + " " + label);
          all.IsEnabled = (half & bits) != (toHalf ? bits : 0);
        });
        line.Children.Add(all);
      }
      HalfWidthMarks.Children.Add(line);
      var boxes = new VariableSizedWrapGrid { Orientation = Orientation.Horizontal, ItemWidth = 52, ItemHeight = 52, Margin = new Thickness(0, 4, 0, 8) };
      foreach (string[] mark in group) {
        int own = bit;
        bit <<= 1;
        AddMark(boxes, mark, () => (half & own) != 0, () => Save(own, (half & own) == 0), show);
      }
      HalfWidthMarks.Children.Add(boxes);
    }
    AddNote("引號、書名號、頓號和刪節號沒有半形，一律是全形。");
    TextBlock control = AddNote("標點組合鍵是 Ctrl，所以 Shift+標點鍵仍直接打出半形的 < > ? : ! \"。");
    show.Add(() => control.Visibility = ControlPunctuation.SelectedIndex == 1 ? Visibility.Visible : Visibility.Collapsed);
    ControlPunctuation.SelectionChanged += (_, _) => Show();
    Show();
    languageRefresh.Add(Show);
    showDefaults.Add(() => {
      half = DefaultHalfWidthMarks();
      Show();
    });
  }

  private static void AddMark(VariableSizedWrapGrid boxes, string[] mark, Func<bool> isHalf, Action toggle, List<Action> show) {
    int cells = mark[0].Length;  // （） takes two boxes
    double width = 44 * cells, inside = width - 2;  // without the button's border
    var fill = new Border { Style = (Style)Application.Current.Resources["MarkFill"] };
    var text = new TextBlock { HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Center,
                               TextAlignment = TextAlignment.Center };
    var button = new Button { Width = width, Height = 44, Padding = new Thickness(0), HorizontalAlignment = HorizontalAlignment.Left,
                              VerticalAlignment = VerticalAlignment.Top, HorizontalContentAlignment = HorizontalAlignment.Stretch,
                              VerticalContentAlignment = VerticalAlignment.Stretch, Content = new Grid { Children = { fill, text } } };
    VariableSizedWrapGrid.SetColumnSpan(button, cells);
    button.Click += (_, _) => toggle();
    show.Add(() => {
      bool half = isHalf();
      fill.Width = text.Width = half ? inside / 2 : inside;
      fill.CornerRadius = half ? new CornerRadius(3, 0, 0, 3) : new CornerRadius(3);
      text.Text = mark[half ? 1 : 0];
      text.FontSize = half ? 22 : 26;
      string name = InterfaceLanguage.Text(half ? "%s：半形" : "%s：全形").Replace("%s", InterfaceLanguage.Text(mark[2]));
      ToolTipService.SetToolTip(button, name);
      AutomationProperties.SetName(button, name);
    });
    boxes.Children.Add(button);
  }

  // The engine's marks (Settings/SelectionKeys.cpp): a line each, 標點 and 符號 separated by an empty one.
  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? WidthMarks();

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int DefaultHalfWidthMarks();
}
