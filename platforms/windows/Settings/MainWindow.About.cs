using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  private void LoadContributors() {
    string list = Path.Combine(AppContext.BaseDirectory, "contributors", "people.tsv");
    if (!File.Exists(list)) return;
    foreach (string line in File.ReadLines(list)) {
      string[] fields = line.Split('\t');
      if (fields.Length < 2) continue;
      string role = fields.Length >= 3 ? fields[2] : "code";
      string login = Path.GetFileNameWithoutExtension(fields[0]);
      var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
      content.Children.Add(new PersonPicture {
        Width = 32, Height = 32, DisplayName = fields[1],
        ProfilePicture = new Microsoft.UI.Xaml.Media.Imaging.BitmapImage(new Uri($"ms-appx:///contributors/{fields[0]}"))
      });
      content.Children.Add(new TextBlock { Text = fields[1], VerticalAlignment = VerticalAlignment.Center });
      var link = new HyperlinkButton { Content = content, NavigateUri = new Uri($"https://github.com/{login}") };
      AutomationProperties.SetName(link, fields[1]);
      var grid = role == "extra" ? ExtraHelpGrid : role == "issue" ? IssueReporterGrid : ContributorGrid;
      var group = role == "extra" ? ExtraHelpGroup : role == "issue" ? IssueReporterGroup : CodeContributorGroup;
      int index = grid.Children.Count;
      if (index % 2 == 0) grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
      Grid.SetRow(link, index / 2);
      Grid.SetColumn(link, index % 2);
      grid.Children.Add(link);
      group.Visibility = Visibility.Visible;
      ContributorSection.Visibility = Visibility.Visible;
    }
  }

  private void OnOpenWelcome(object sender, RoutedEventArgs e) => new WelcomeWindow().Activate();
  private void OnOpenWhatsNew(object sender, RoutedEventArgs e) => new WhatsNewWindow().Activate();

  // Only what Bind and BindLayout report, fixed labels and numbers. Registry strings may contain personal data.
  private string DiagnosticsReport() {
    var lines = new List<string> {
      "Project Key Diagnostics v1", $"Version: {Version.Text}",
      $"Platform: Windows {Environment.OSVersion.Version} {RuntimeInformation.OSArchitecture}",
      "Framework: TSF", "", "[Settings]"
    };
    string[] statistics = ["TypingStats", "SwitchLife", "StatsShape", "StatsLegends"];  // not about typing: left out
    foreach (var (name, value) in reported)
      if (!statistics.Contains(name)) lines.Add($"{name}: {value()}");
    lines.Add("");
    lines.Add("[Speech]");
    static string Installed(AddOn model) {
      try { return AddOnVersion(model) == "" ? "false" : "true"; }
      catch (IOException) { return "unknown"; }
      catch (UnauthorizedAccessException) { return "unknown"; }
    }
    lines.Add("BlackBearInstalled: " + Installed(BlackBearModel));
    lines.Add("QwenInstalled: " + Installed(QwenModel));
    return string.Join("\r\n", lines);
  }

  private async void ShowDiagnostics(object sender, RoutedEventArgs args) {
    string report = DiagnosticsReport();
    // AcceptsReturn first: a single-line box keeps only the first line of its text.
    var preview = new TextBox { AcceptsReturn = true, Text = report, IsReadOnly = true, MaxHeight = 340,
                                TextWrapping = TextWrapping.Wrap, FontFamily = new FontFamily("Consolas") };
    var content = new StackPanel { Spacing = 12 };
    content.Children.Add(new TextBlock { Text = InterfaceLanguage.Text("僅在本機產生。分享前請確認內容。"), TextWrapping = TextWrapping.Wrap });
    content.Children.Add(preview);
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text("自我診斷"), Content = content,
      PrimaryButtonText = InterfaceLanguage.Text("複製診斷資訊"), CloseButtonText = InterfaceLanguage.Text("完成"),
      DefaultButton = ContentDialogButton.Close
    };
    dialog.PrimaryButtonClick += (_, e) => {
      e.Cancel = true;
      try {
        var pkg = new Windows.ApplicationModel.DataTransfer.DataPackage();
        pkg.SetText(report);
        Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(pkg);
        dialog.PrimaryButtonText = InterfaceLanguage.Text("已複製");
      } catch (Exception) {
        dialog.PrimaryButtonText = InterfaceLanguage.Text("無法複製");
      }
    };
    await dialog.ShowAsync();
  }
}
