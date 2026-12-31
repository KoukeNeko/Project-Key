using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  // 自訂標點寬度, which 標點寬度's 自訂 shows: a button for each mark, filled for full-width and on the left half only
  // for half-width, as the mode badge draws 全半形. HalfWidthMarks has a bit per mark.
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
    TextBlock control = AddNote("標點組合鍵是 Ctrl，注音模式下 Shift+標點鍵打出 < > ? : ! \"，全形或半形依此設定。");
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
    // （） are a button each, which switch together.
    for (int i = 0; i < mark[0].Length; i++) {
      int at = i;
      const double inside = 42;  // the button's 44 without its border
      var filled = new TranslateTransform();
      var place = new TranslateTransform();
      var fill = new Border { Style = (Style)Application.Current.Resources["MarkFill"],
                              Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, inside, inside), Transform = filled } };
      var text = new TextBlock { Style = (Style)Application.Current.Resources["MarkOnFill"], RenderTransform = place };
      var button = new Button { Width = 44, Height = 44, Padding = new Thickness(0), Content = new Grid { Children = { fill, text } },
                                HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top,
                                HorizontalContentAlignment = HorizontalAlignment.Stretch, VerticalContentAlignment = VerticalAlignment.Stretch };
      button.Click += (_, _) => toggle();
      // The fill covers the button's own shades; these are those of the system's accent button.
      void Shade() => fill.Opacity = !button.IsEnabled ? 0.4 : button.IsPressed ? 0.8 : button.IsPointerOver ? 0.9 : 1;
      button.IsEnabledChanged += (_, _) => Shade();
      button.RegisterPropertyChangedCallback(ButtonBase.IsPressedProperty, (_, _) => Shade());
      button.RegisterPropertyChangedCallback(ButtonBase.IsPointerOverProperty, (_, _) => Shade());
      show.Add(() => {
        bool half = isHalf();
        text.Text = mark[half ? 1 : 0][at].ToString();
        Slide(filled, half ? -inside / 2 : 0, button.IsLoaded);
        Slide(place, half ? -inside / 4 : 0, button.IsLoaded);
        string name = InterfaceLanguage.Text(half ? "%s：半形" : "%s：全形").Replace("%s", InterfaceLanguage.Text(mark[2]));
        ToolTipService.SetToolTip(button, name);
        AutomationProperties.SetName(button, name);
      });
      boxes.Children.Add(button);
    }
  }

  private static void Slide(TranslateTransform what, double to, bool animated) {
    animated &= new Windows.UI.ViewManagement.UISettings().AnimationsEnabled;
    var slide = new DoubleAnimation { To = to, Duration = TimeSpan.FromMilliseconds(animated ? 167 : 0), EnableDependentAnimation = true,
                                      EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut } };
    Storyboard.SetTarget(slide, what);
    Storyboard.SetTargetProperty(slide, "X");
    new Storyboard { Children = { slide } }.Begin();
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
