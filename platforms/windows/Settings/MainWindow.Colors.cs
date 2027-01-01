using System;
using System.Collections.Generic;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;
using Ellipse = Microsoft.UI.Xaml.Shapes.Ellipse;  // the Shapes namespace has a Path of its own, which System.IO.Path would clash with
using Rectangle = Microsoft.UI.Xaml.Shapes.Rectangle;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  // 主題色 (ThemeColor): the presets of Metrics::Colors::ThemeOf in core/engine/common/PanelMetrics.h, shown in
  // their accents, after 跟隨系統 (7) as in the design, then 自訂 (8), the color picker's CustomThemeColor.
  private static readonly (string Name, int Value, int Color)[] ThemeColorChoices = [
    ("跟隨系統", 7, 0), ("青綠", 0, 0x14806f), ("藍", 1, 0x1f6fd1), ("紫", 2, 0x7a4fc9), ("粉", 3, 0xb8336f),
    ("橘", 4, 0xb35509), ("綠", 5, 0x2e7d32), ("石墨", 6, 0x5b6670), ("自訂", 8, 0),
  ];

  private static Windows.UI.Color ColorOf(int rgb) => Windows.UI.Color.FromArgb(255, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);

  // Vector + instead of a TextBlock, whose baseline sits below the circle's geometric center.
  private static Grid MakePlusIcon(Brush brush) {
    var plus = new Grid { Width = 8, Height = 8, HorizontalAlignment = HorizontalAlignment.Center,
                          VerticalAlignment = VerticalAlignment.Center };
    plus.Children.Add(new Rectangle { Width = 8, Height = 1.5, Fill = brush, RadiusX = 0.75, RadiusY = 0.75,
                                      HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center });
    plus.Children.Add(new Rectangle { Width = 1.5, Height = 8, Fill = brush, RadiusX = 0.75, RadiusY = 0.75,
                                      HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center });
    return plus;
  }

  private static LinearGradientBrush MakeSpectrumBrush() {
    var spectrum = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(1, 1) };
    int[] stops = [0xff5f57, 0xfebc2e, 0x28c840, 0x0a84ff, 0xbf5af2];
    for (int i = 0; i < stops.Length; i++) spectrum.GradientStops.Add(new GradientStop { Color = ColorOf(stops[i]), Offset = i / 4.0 });
    return spectrum;
  }

  private Action? themeColorChanged;

  private Brush CurrentThemeSwatchBrush() {
    int choice = Read("ThemeColor", 0);
    if (choice == SystemColorChoice) return MakeSpectrumBrush();
    if (choice == CustomColorChoice) return new SolidColorBrush(ColorOf(Read("CustomThemeColor", DefaultCustomColor)));
    int index = Array.FindIndex(ThemeColorChoices, c => c.Value == choice) is int found and >= 0 ? found : 1;
    return new SolidColorBrush(ColorOf(ThemeColorChoices[index].Color));
  }

  // 自訂, in both lists, is a + that opens the picker until a color is chosen.
  private const int SystemColorChoice = 7, CustomColorChoice = 8, DefaultCustomColor = 0x14806f;

  // One color setting: a round swatch per choice, 自訂 last with its color picker. A stored value the list
  // does not have draws as choices[unknown]; decorate draws the choices that are neither a preset, 跟隨系統
  // nor 自訂. Returns what draws the swatches again, telling shown.
  private Action BindSwatches((string Name, int Value, int Color)[] choices, Panel panel, TextBlock name, string customSetting,
                              int stored, int fallback, int unknown, Action<int> save,
                              Action<int, Grid, Ellipse, Ellipse>? decorate = null, Action? shown = null) {
    int current = stored;
    int customColor = Read(customSetting, DefaultCustomColor);
    bool customSet = Read(customSetting, -1) != -1;
    var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
    var swatches = new List<(ToggleButton Button, Ellipse Ring, Ellipse Fill)>();
    var plus = MakePlusIcon(secondary);
    void Show() {
      int index = Array.FindIndex(choices, c => c.Value == current) is int found and >= 0 ? found : unknown;
      var (_, customRing, customFill) = swatches[^1];
      customFill.Fill = customSet ? new SolidColorBrush(ColorOf(customColor)) : null;
      customFill.Stroke = customSet ? null : secondary;
      customRing.Stroke = customSet ? customFill.Fill : secondary;
      plus.Visibility = customSet ? Visibility.Collapsed : Visibility.Visible;
      for (int i = 0; i < swatches.Count; i++) {
        swatches[i].Button.IsChecked = i == index;
        swatches[i].Ring.Opacity = i == index ? 1 : 0;
      }
      name.Text = current == CustomColorChoice ? InterfaceLanguage.Text("自訂") + $" #{customColor:X6}" : InterfaceLanguage.Text(choices[index].Name);
      shown?.Invoke();
    }
    void Choose(int value) {
      current = value;
      save(value);
      Show();
    }
    var picker = new ColorPicker { IsAlphaEnabled = false, Color = ColorOf(customColor) };
    picker.ColorChanged += (_, args) => {
      if (restoring) return;
      customColor = args.NewColor.R << 16 | args.NewColor.G << 8 | args.NewColor.B;
      customSet = true;
      Write(customSetting, customColor);
      Choose(CustomColorChoice);
    };
    var flyout = new Flyout { Content = picker };
    foreach (var choice in choices) {
      // Multiples of 8 (24/16/8) keep concentric rings centered at every Windows DPI (100/125/150/175/200%).
      var ring = new Ellipse { Width = 24, Height = 24, StrokeThickness = 1.5, Opacity = 0,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      var fill = new Ellipse { Width = 16, Height = 16, StrokeThickness = 1.5,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      if (choice.Value == SystemColorChoice) {
        // Many colors, for whichever 輔色 Windows has.
        fill.Fill = MakeSpectrumBrush();
        ring.Stroke = secondary;
      } else if (choice.Value != CustomColorChoice) {
        fill.Fill = ring.Stroke = new SolidColorBrush(ColorOf(choice.Color));
      }
      var swatch = new Grid { Width = 24, Height = 24 };
      swatch.Children.Add(ring);
      swatch.Children.Add(fill);
      if (choice.Value == CustomColorChoice) swatch.Children.Add(plus);
      decorate?.Invoke(choice.Value, swatch, ring, fill);
      var button = new ToggleButton { Content = swatch };
      ToolTipService.SetToolTip(button, InterfaceLanguage.Text(choice.Name));
      AutomationProperties.SetName(button, InterfaceLanguage.Text(choice.Name));
      int value = choice.Value;
      button.Click += (_, _) => {
        if (value != CustomColorChoice) {
          Choose(value);
          return;
        }
        if (customSet) Choose(CustomColorChoice);
        Show();  // the click toggled the button itself
        flyout.ShowAt(button);
      };
      panel.Children.Add(button);
      swatches.Add((button, ring, fill));
    }
    Show();
    showDefaults.Add(() => {
      current = fallback;
      customColor = DefaultCustomColor;
      customSet = false;
      picker.Color = ColorOf(DefaultCustomColor);
      Show();
    });
    return Show;
  }

  // A value the list does not have draws as 青綠, as ThemeOf does.
  private void BindThemeColor() =>
      BindSwatches(ThemeColorChoices, ThemeColors, ThemeColorName, "CustomThemeColor", stored: Read("ThemeColor", 0), fallback: 0, unknown: 1,
                   save: value => Write("ThemeColor", value), shown: () => themeColorChanged?.Invoke());

  // 切換提示色 (BadgeColor), in Metrics::Colors::BadgeColor's values: 0..6 presets (青綠..石墨), 7 跟隨系統,
  // 8 自訂 (CustomBadgeColor), 9 跟隨主題色 (default), 10 白. Without BadgeColorV2, written with it, a stored
  // value is in Windows' earlier numbering (CandidateWindow.cpp, BadgeColorRgb).
  private static readonly (string Name, int Value, int Color)[] BadgeColorChoices = [
    ("跟隨主題色", 9, 0), ("白", 10, 0xe8ecee), ("跟隨系統", 7, 0),
    ("青綠", 0, 0x14806f), ("藍", 1, 0x1f6fd1), ("紫", 2, 0x7a4fc9), ("粉", 3, 0xb8336f),
    ("橘", 4, 0xb35509), ("綠", 5, 0x2e7d32), ("石墨", 6, 0x5b6670), ("自訂", 8, 0),
  ];

  private void BindBadgeColor() {
    const int followTheme = 9, white = 10;
    int stored = Read("BadgeColor", -1);
    int current = stored == -1 ? followTheme : Read("BadgeColorV2", 0) != 0 ? stored
        : stored switch { 0 => followTheme, 1 => white, <= 8 => stored - 2, 9 => SystemColorChoice, _ => CustomColorChoice };
    var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
    var followDot = new Ellipse { Width = 8, Height = 8, HorizontalAlignment = HorizontalAlignment.Center,
                                  VerticalAlignment = VerticalAlignment.Center };
    Ellipse? followFill = null;
    themeColorChanged = BindSwatches(BadgeColorChoices, BadgeColors, BadgeColorName, "CustomBadgeColor", current, followTheme, unknown: 0,
        save: value => {
          Write("BadgeColor", value);
          Write("BadgeColorV2", 1);
        },
        decorate: (value, swatch, ring, fill) => {
          if (value == followTheme) {
            followFill = fill;
            fill.Fill = null;
            ring.Stroke = secondary;
            swatch.Children.Add(followDot);
          } else if (value == white) {
            fill.Stroke = secondary;
            fill.StrokeThickness = 0.75;
            ring.Stroke = secondary;
          }
        },
        shown: () => followFill!.Stroke = followDot.Fill = CurrentThemeSwatchBrush());
  }
}
