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

  // Use only fixed labels and typed values. Registry strings may contain personal data.
  private string DiagnosticsReport() {
    var lines = new List<string> {
      "Project Key Diagnostics v1", $"Version: {Version.Text}",
      $"Platform: Windows {Environment.OSVersion.Version} {RuntimeInformation.OSArchitecture}",
      "Framework: TSF", "", "[Settings]"
    };
    void Choice(string key, int fallback, string[] options) {
      int index = Read(key, fallback);
      lines.Add(key + ": " + ((uint)index < options.Length ? options[index] : "unknown"));
    }
    var layouts = InputMethods.SelectMany(method => method.Layouts.Select(
        layout => method.First == 16 ? layout + "雙拼" : layout)).ToArray();
    Choice("KeyboardLayout", 0, layouts);
    if (Read("SimplifiedKeyboardLayout", -1) == -1) lines.Add("SimplifiedKeyboardLayout: 與繁體相同");
    else Choice("SimplifiedKeyboardLayout", -1, layouts);
    lines.Add("CompositionLimit: " + Read("CompositionLimit", 0));
    lines.Add("InputWindowScale: " + Read("InputWindowScale", 100));
    (string Key, int Default)[] flags = [
      ("TraditionalChinese", 1),
      ("Simplified", 0),
      ("EnglishMode", 1),
      ("BoBan", 0),
      ("OmitTones", 0),
      ("DigitPicks", 0),
      ("ShuangpinKeys", 1),
      ("Abbreviated", 0),
      ("FuzzySounds", 0),
      ("MixedInput", 1),
      ("ZhuyinKeys", 0),
      ("CjkSpacing", 0),
      ("ZhuyinReconversion", 0),
      ("CapsLockToggle", 0),
      ("EnglishPhraseFirst", 0),
      ("JapanesePrivate", 0),
      ("JapaneseTraditional", 0),
      ("ModePerApp", 0),
      ("GameMode", 0),
      ("ShowModeOnFocus", 1),
      ("Juche", 0),
      ("ShiftToggle", 1),
      ("SimplifiedToggle", 0),
      ("FullWidthToggle", 0),
      ("BackslashKey", 0),
      ("SymbolKeyboard", 0),
      ("EmojiList", 0),
      ("EnglishToZhuyin", 1),
      ("ZhuyinToEnglish", 1),
      ("TabSwitchesMode", 1),
      ("Dictation", 0),
      ("NextDoubtful", 1),
      ("KeypadPicks", 0),
      ("TypingCandidates", 1),
      ("ShowModeBadge", 1),
      ("ShowWidthFill", 0),
      ("InputWindow", 0),
      ("RememberChoices", 1),
      ("TextSnippets", 1),
      ("TextSnippetsInEnglish", 1),
    ];
    foreach (var (key, fallback) in flags) lines.Add(key + ": " + (Read(key, fallback) != 0 ? "true" : "false"));
    Choice("Cangjie", 0, ["關閉", "倉頡", "速成"]);
    Choice("Japanese", 0, ["關閉", "羅馬字", "注音", "かな"]);
    Choice("ShiftSide", 0, ["左右皆可", "左 Shift", "右 Shift"]);
    Choice("ControlPunctuation", 1, ["Shift", "Ctrl"]);
    Choice("HalfWidthPunctuation", 0, ["全形", "半形", "自訂"]);
    int legacySpeech = Math.Clamp(Read("SpeechModel", 2), 0, 2);
    Choice("AutomaticSpeech", legacySpeech == 2 ? 1 : 0, ["關閉", "開啟"]);
    Choice("SpeechChinese", legacySpeech == 2 ? 0 : legacySpeech, ["台灣黑熊", "Qwen3-ASR"]);
    Choice("SpeechEnglish", legacySpeech == 2 ? 1 : legacySpeech, ["台灣黑熊", "Qwen3-ASR"]);
    Choice("SpeechJapanese", legacySpeech == 2 ? 1 : legacySpeech, ["台灣黑熊", "Qwen3-ASR"]);
    Choice("CandidatePosition", 0, ["游標後", "游標前"]);
    Choice("SelectionKeys", 0, ["123456789", "asdfghjkl", "asdfgzxcvb", "自訂"]);
    Choice("SpaceAction", 0, ["選字", "輸入空白", "送出整句", "無動作"]);
    Choice("ReturnAction", 0, ["原樣送出", "送出整句"]);
    Choice("AddWordCursor", 0, ["移到選取尾端", "移到句尾", "停在原地"]);
    Choice("Vertical", 0, ["橫式", "直式"]);
    Choice("GridColumns", 0, ["6", "7", "8", "9"]);
    Choice("RowWidth", 0, ["自動", "固定"]);
    Choice("ProofPreview", 2, ["永遠", "有可疑字時", "關閉"]);
    Choice("ChoosingProof", 2, ["永遠", "有可疑字時", "關閉"]);
    Choice("Appearance", 5, ["深色", "Acrylic", "Mica", "MicaAlt", "淺色", "自動"]);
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
    var preview = new TextBox { Text = report, IsReadOnly = true, MaxHeight = 340, AcceptsReturn = true,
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
