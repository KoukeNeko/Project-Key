using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Linq;
using System.Net.Http;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.Win32;
using Windows.Foundation;
using Windows.Graphics;
using Ellipse = Microsoft.UI.Xaml.Shapes.Ellipse;  // the Shapes namespace has a Path of its own, which System.IO.Path would clash with
using Rectangle = Microsoft.UI.Xaml.Shapes.Rectangle;

namespace ProjectKey.Settings;

// Edits the settings the engine server reads: DWORDs under
// HKCU\Software\ProjectKey, named and defaulted as in core/engine/common/Settings.cpp (tools/settings-rules.py --check).
// Changes are written at once, as on macOS; there is no Apply button.
public sealed partial class MainWindow : Window {
  private const string Key = @"Software\ProjectKey";
  private const double Width = 700;  // macOS's: the pane's 190 and the page's 510

  private void LoadContributors() {
    string list = Path.Combine(AppContext.BaseDirectory, "contributors", "people.tsv");
    if (!File.Exists(list)) return;
    foreach (string line in File.ReadLines(list)) {
      string[] fields = line.Split('\t');
      if (fields.Length != 2) continue;
      string login = Path.GetFileNameWithoutExtension(fields[0]);
      var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
      content.Children.Add(new PersonPicture {
        Width = 32, Height = 32, DisplayName = fields[1],
        ProfilePicture = new Microsoft.UI.Xaml.Media.Imaging.BitmapImage(new Uri($"ms-appx:///contributors/{fields[0]}"))
      });
      content.Children.Add(new TextBlock { Text = fields[1], VerticalAlignment = VerticalAlignment.Center });
      var link = new HyperlinkButton { Content = content, NavigateUri = new Uri($"https://github.com/{login}") };
      AutomationProperties.SetName(link, fields[1]);
      int index = ContributorGrid.Children.Count;
      if (index % 2 == 0) ContributorGrid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
      Grid.SetRow(link, index / 2);
      Grid.SetColumn(link, index % 2);
      ContributorGrid.Children.Add(link);
      ContributorSection.Visibility = Visibility.Visible;
    }
  }

  public MainWindow() {
    InitializeComponent();
    LoadContributors();
    AppWindow.SetIcon(System.IO.Path.Combine(AppContext.BaseDirectory, "ProjectKey.ico"));
    ExtendsContentIntoTitleBar = true;
    SetTitleBar(TitleBar);
    if (AppWindow.Presenter is OverlappedPresenter presenter) {
      presenter.IsResizable = false;
      presenter.IsMaximizable = false;
    }

    Bind(NextDoubtful, "NextDoubtful");
    Bind(StatsShape, "StatsShape", 0);
    Bind(StatsLegends, "StatsLegends", 0);
    StatsShape.SelectionChanged += (_, _) => LoadStats();
    StatsLegends.SelectionChanged += (_, _) => LoadStats();
    Bind(TypingStats, "TypingStats", false);
    Bind(SwitchLife, "SwitchLife", 50000000, [0, 10000000, 20000000, 50000000, 80000000, 100000000]);
    SwitchLifeCard.IsEnabled = TypingStats.IsOn;
    TypingStats.Toggled += (_, _) => SwitchLifeCard.IsEnabled = TypingStats.IsOn;
    Bind(DigitPicks, "DigitPicks", false);
    Bind(Juche, "Juche", false);
    // Keep custom limits set in the registry before the picker was available.
    int[] limits = [0, 2, 4, 8, 16, 32];
    int savedLimit = Read("CompositionLimit", 0);
    if (savedLimit > 0 && !limits.Contains(savedLimit)) limits = [.. limits.Append(savedLimit).OrderBy(n => n)];
    foreach (int limit in limits) CompositionLimit.Items.Add(limit == 0 ? "不限" : $"{limit} 個音節");
    Bind(CompositionLimit, "CompositionLimit", 0, limits);
    Bind(ShuangpinKeys, "ShuangpinKeys", false);
    Bind(BoBan, "BoBan", false);
    Bind(OmitTones, "OmitTones", false);
    Bind(Abbreviated, "Abbreviated", false);
    Bind(FuzzySounds, "FuzzySounds", false);
    Bind(EmojiList, "EmojiList", false);
    void UpdateEmojiUi() {
      EmojiKeyCard.IsEnabled = EmojiList.IsOn;
      int emojiVk = Read("EmojiKey", DefaultEmojiVk);
      if (emojiVk == 0) emojiVk = DefaultEmojiVk;
      int emojiMods = Read("EmojiModifiers", DefaultEmojiMods) & (ModControl | ModAlt | ModShift);
      EmojiListCard.Description = (emojiVk == DefaultEmojiVk && emojiMods == DefaultEmojiMods)
          ? "按 ~ 開啟；關閉時直接打出～"
          : $"按 {FormatHotkey(emojiVk, emojiMods)} 開啟；~ 直接打出～";
    }
    EmojiList.Toggled += (_, _) => UpdateEmojiUi();
    BindHotkey(EmojiKeyButton, "EmojiKey", "EmojiModifiers", DefaultEmojiVk, DefaultEmojiMods,
               allowLoneModifier: false, onChanged: UpdateEmojiUi);
    UpdateEmojiUi();
    Bind(AssociatedPhrases, "AssociatedPhrases", false);
    Bind(SelectionKeys, "SelectionKeys", 0);
    void ShowCustomKeys() => CustomSelectionKeysCard.Visibility = SelectionKeys.SelectedIndex == 3 ? Visibility.Visible : Visibility.Collapsed;
    SelectionKeys.SelectionChanged += (_, _) => ShowCustomKeys();
    ShowCustomKeys();
    using (RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key)) CustomSelectionKeys.Text = key?.GetValue("CustomSelectionKeys") as string ?? "";
    // Saved once they can pick; until then the card says what is wrong.
    CustomSelectionKeys.TextChanged += (_, _) => {
      string keys = CustomSelectionKeys.Text;
      string? error = keys.Length == 0 ? null : SelectionKeysError(keys);
      CustomSelectionKeysCard.Description = error is null ? null
          : new TextBlock { Text = error, Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"] };
      if (keys.Length == 0 || error is not null) return;
      using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
      key.SetValue("CustomSelectionKeys", keys, RegistryValueKind.String);
    };
    showDefaults.Add(() => CustomSelectionKeys.Text = "");
    Bind(KeypadPicks, "KeypadPicks");
    Bind(SpaceAction, "SpaceAction", 0);
    Bind(ReturnAction, "ReturnAction", 0);
    Bind(AddWordCursor, "AddWordCursor", 0);
    Bind(RememberChoices, "RememberChoices");
    Bind(EnglishMode, "EnglishMode");
    Bind(CapsLockToggle, "CapsLockToggle", false);
    Bind(ShiftToggle, "ShiftToggle");
    Bind(FullWidthToggle, "FullWidthToggle");
    Bind(ControlPunctuation, "ControlPunctuation", 1);
    Bind(ModePerApp, "ModePerApp", false);
    Bind(ShowModeOnFocus, "ShowModeOnFocus", true);
    Bind(ShowWidthFill, "ShowWidthFill", true);
    Bind(ShowModeBadge, "ShowModeBadge", true);
    Bind(Japanese, "Japanese", 0);
    Bind(EnglishToZhuyin, "EnglishToZhuyin");
    Bind(ZhuyinToEnglish, "ZhuyinToEnglish");
    Bind(EnglishPhraseFirst, "EnglishPhraseFirst", false);
    Bind(TabSwitchesMode, "TabSwitchesMode");
    Bind(Dictation, "Dictation", false);
    Bind(TraditionalChinese, "TraditionalChinese");
    Bind(Simplified, "Simplified", false);
    Bind(SimplifiedToggle, "SimplifiedToggle", false);
    BindHotkey(SimplifiedKeyButton, "SimplifiedKey", "SimplifiedModifiers", DefaultSimplifiedVk, DefaultSimplifiedMods,
               allowLoneModifier: false);
    Bind(CheckForUpdates, "CheckForUpdates");
    // 自動, 淺色, 深色, Acrylic, Mica, Mica Alt: 淺色 and 自動 came after the others, which keep their values.
    Bind(Appearance, "Appearance", 5, [5, 4, 0, 1, 2, 3]);
    BindThemeColor();
    BindBadgeColor();
    Bind(ProofPreview, "ProofPreview", 1);
    Bind(ChoosingProof, "ChoosingProof", 1);
    Bind(InputWindow, "InputWindow", false);
    Bind(CandidatePosition, "CandidatePosition", 0);
    Bind(TypingCandidates, "TypingCandidates", true);
    Bind(Vertical, "Vertical", 0);
    Bind(GridColumns, "GridColumns", 0);
    Bind(RowWidth, "RowWidth", 0);
    BindLayout(InputMethod, KeyboardLayoutCard, KeyboardLayout, "KeyboardLayout", 0, InputMethods);
    BindLayout(SimplifiedInputMethod, SimplifiedKeyboardLayoutCard, SimplifiedKeyboardLayout, "SimplifiedKeyboardLayout", -1,
               [new("與繁體相同", "", -1, ["與繁體相同"]), .. InputMethods]);
    void UpdateAvailability() {
      bool traditionalZhuyin = InputMethod.SelectedIndex == 0;
      bool simplifiedZhuyin = SimplifiedInputMethod.SelectedIndex == 0 ? traditionalZhuyin : SimplifiedInputMethod.SelectedIndex == 1;
      bool japaneseOn = Japanese.SelectedIndex > 0;
      bool traditional = TraditionalChinese.IsOn, simplified = Simplified.IsOn;
      bool englishMode = EnglishMode.IsOn, fullWidthToggle = FullWidthToggle.IsOn;
      bool boBan = BoBan.IsOn, abbreviated = Abbreviated.IsOn;
      bool typingCandidates = TypingCandidates.IsOn, associatedPhrases = AssociatedPhrases.IsOn;
      // Generated by tools/settings-rules.py
      bool chinese = traditional || simplified;
      bool onlyTraditional = traditional && !simplified && !japaneseOn;
      bool onlySimplified = simplified && !traditional && !japaneseOn;
      bool canSwitchScript = traditional && simplified;
      bool canShift = englishMode || (chinese && japaneseOn);
      bool canRemember = canShift || fullWidthToggle || canSwitchScript;
      bool hasZhuyin = (traditional && traditionalZhuyin) || (simplified && simplifiedZhuyin);
      bool hasPinyin = (traditional && !traditionalZhuyin) || (simplified && !simplifiedZhuyin);
      bool zhuyinSentence = hasZhuyin && !boBan;
      bool canOmitTones = zhuyinSentence && !abbreviated;
      bool chineseSentence = hasPinyin || zhuyinSentence;
      bool doubtfulInput = zhuyinSentence || japaneseOn;
      bool sentenceInput = chineseSentence || japaneseOn;
      bool canPickByKeypad = (sentenceInput && typingCandidates) || (chineseSentence && associatedPhrases);
      // End generated rules
      TraditionalChinese.IsEnabled = !onlyTraditional;
      Simplified.IsEnabled = !onlySimplified;
      // Keep the last language on, but allow switching between Japanese layouts.
      if (Japanese.Items.Count > 0 && Japanese.ContainerFromIndex(0) is ComboBoxItem off) off.IsEnabled = chinese;
      ShiftToggleCard.IsEnabled = canShift;
      CapsLockToggleCard.IsEnabled = EnglishToZhuyinCard.IsEnabled = EnglishMode.IsOn;
      SimplifiedInputMethodCard.IsEnabled = SimplifiedKeyboardLayoutCard.IsEnabled = Simplified.IsOn;
      SimplifiedToggleCard.IsEnabled = canSwitchScript;
      SimplifiedKeyCard.IsEnabled = SimplifiedToggleCard.IsEnabled && SimplifiedToggle.IsOn;
      ModePerAppCard.IsEnabled = canRemember;
      ShowWidthFillCard.IsEnabled = fullWidthToggle && ShowModeBadge.IsOn;
      BadgeColorCard.IsEnabled = ShowModeOnFocusCard.IsEnabled = ShowModeBadge.IsOn;
      DictationKeyCard.IsEnabled = Dictation.IsOn;
      FuzzySoundsCard.IsEnabled = chinese;
      EnglishPhraseFirstCard.IsEnabled = ZhuyinToEnglish.IsOn;
      TabSwitchesModeCard.IsEnabled = EnglishMode.IsOn && (ZhuyinToEnglish.IsOn || EnglishToZhuyin.IsOn);
      DigitPicksCard.IsEnabled = hasPinyin && typingCandidates;
      CompositionLimitCard.IsEnabled = ShuangpinKeysCard.IsEnabled = hasPinyin;
      BoBanCard.IsEnabled = hasZhuyin;
      OmitTonesCard.IsEnabled = canOmitTones;
      AbbreviatedCard.IsEnabled = AssociatedPhrasesCard.IsEnabled = chineseSentence;
      SpaceActionCard.IsEnabled = zhuyinSentence;
      CandidatePositionCard.IsEnabled = ReturnActionCard.IsEnabled = AddWordCursorCard.IsEnabled = TypingCandidatesCard.IsEnabled = sentenceInput;
      KeypadPicksCard.IsEnabled = canPickByKeypad;
      NextDoubtfulCard.IsEnabled = doubtfulInput;
      ProofPreviewCard.IsEnabled = ChoosingProofCard.IsEnabled = doubtfulInput && !InputWindow.IsOn;
      RowWidthCard.IsEnabled = Vertical.SelectedIndex == 0;
    }
    foreach (var toggle in new[] { TraditionalChinese, Simplified, SimplifiedToggle, EnglishMode, BoBan, Abbreviated, FullWidthToggle,
                                 Dictation, TypingCandidates, AssociatedPhrases, InputWindow, ZhuyinToEnglish, EnglishToZhuyin, ShowModeBadge })
      toggle.Toggled += (_, _) => UpdateAvailability();
    foreach (var box in new[] { Japanese, InputMethod, SimplifiedInputMethod, Vertical })
      box.SelectionChanged += (_, _) => UpdateAvailability();
    Japanese.DropDownOpened += (_, _) => UpdateAvailability();
    UpdateAvailability();
    // The text service's version (ProjectKey.rc); build.ps1 puts this app in Settings\ beside it.
    Version.Text = FileVersionInfo.GetVersionInfo(Path.Combine(AppContext.BaseDirectory, "..", "ProjectKey.dll")).ProductVersion ?? "";
    CheckForReleases(ModelsReleases(Models));
#if ADVANCED_MODEL
    VoiceItem.Visibility = Visibility.Visible;
    Dictation.Toggled += (_, _) => {
      if (!restoring) SendToServer(11);  // Protocol.h: Request::kReloadModels syncs dictation on/off
    };
    BindHotkey(DictationKeyButton, "DictationKey", "DictationModifiers", DefaultDictationVk, 0,
               allowLoneModifier: true);
    Bind(SpeechModelChoice, "SpeechModel", 0);
    SpeechModelChoice.SelectionChanged += (_, _) => SendToServer(11);  // Protocol.h: Request::kReloadModels loads the one chosen
    CheckForReleases(AddOnReleases(BlackBearSpeech, BlackBearModel));
    CheckForReleases(AddOnReleases(QwenSpeech, QwenModel));
#endif
    LoadBundledChangelog();
    CheckForUpdate();

    Activated += (_, args) => {
      if (args.WindowActivationState == WindowActivationState.Deactivated) StopKeyRecording();
    };
    Closed += (_, _) => StopKeyRecording();
    WindowFit.Follow(this, Root, Width);
  }

  private void StopKeyRecording() {
    stopRecording?.Invoke();
  }

  private StackPanel[] AllPages => [MethodPage, ModePage, TypingPage, VoicePage, WindowPage, ChoosePage, WordsPage, StatsPage, AdvancedPage, UpdatesPage, AboutPage];

  // Shows the page the pane's item names by its Tag, under the item's name.
  private void OnPage(NavigationView sender, NavigationViewSelectionChangedEventArgs args) {
    StopKeyRecording();
    if (args.SelectedItem is not NavigationViewItem item) return;
    foreach (StackPanel page in AllPages) page.Visibility = page.Name == (string)item.Tag ? Visibility.Visible : Visibility.Collapsed;
    sender.Header = item.Content;
    if (StatsPage.Visibility == Visibility.Visible) LoadStats();
  }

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
      cell.Children.Add(StatText(titles[i]));
      cell.Children.Add(StatText(data.GetProperty("totals")[i].ToString(), 20));
      StatsCell(totals, cell);
    }
    int[] colors = [0x303b42, 0x294d50, 0x236561, 0x148575, 0x18a892, 0x65dfbd];
    var heading = StatsRow(StatsReport);
    StatsCell(heading, StatText("鍵盤熱力圖", 15));
    var scale = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 3, HorizontalAlignment = HorizontalAlignment.Right };
    scale.Children.Add(StatText("少"));
    foreach (int color in colors) scale.Children.Add(new Border { Width = 11, Height = 8, Background = StatsColor(color), CornerRadius = new CornerRadius(2) });
    scale.Children.Add(StatText("多"));
    StatsCell(heading, scale);
    var board = new StackPanel { Background = StatsColor(0x151d21), CornerRadius = new CornerRadius(9), Padding = new Thickness(5) };
    StatsReport.Children.Add(board);
    var detail = StatText("點選按鍵查看次數");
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
    StatsReport.Children.Add(StatText("手指負荷估算（主鍵區，不含空白鍵）", 15));
    var hands = new StackPanel { Spacing = 6 };
    StatsReport.Children.Add(hands);
    foreach (var hand in data.GetProperty("hands").EnumerateArray()) {
      var pair = StatsRow(hands, 24);
      string finger = hand[0].ToString();
      for (int i = 1; i <= 2; i++) {
        var group = new Grid();
        StatsCell(group, StatText(finger.Length == 0 ? (i == 1 ? "左手" : "右手") : finger));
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
    StatsReport.Children.Add(StatText("最近 7 個使用日 · 擊鍵數", 15));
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

  // What is wrong with 自訂選字鍵, null when they can pick: the engine's check (Settings/SelectionKeys.cpp).
  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? SelectionKeysError([MarshalAs(UnmanagedType.LPUTF8Str)] string keys);

  private void LoadStats() {
    StatsReport.Children.Clear();
    string path = UserFolder("typing-stats.txt");
    ClearStatsButton.IsEnabled = File.Exists(path);
    if (!ClearStatsButton.IsEnabled) {
      StatsReport.Children.Add(StatText("尚無統計。開啟後打字，再切回這裡更新。"));
      return;
    }
    try {
      var body = TypingReport(path, StatsShape.SelectedIndex, StatsLegends.SelectedIndex);
      using var json = JsonDocument.Parse(body ?? throw new InvalidDataException());
      ShowStats(json.RootElement);
    } catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or JsonException or InvalidDataException
                                or InvalidOperationException or KeyNotFoundException or IndexOutOfRangeException or FormatException or ArgumentException) {
      StatsReport.Children.Clear();
      StatsReport.Children.Add(StatText("無法讀取統計"));
    }
  }

  private async void ClearStats(object sender, RoutedEventArgs args) {
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = "清除所有打字統計？", Content = "此操作無法復原。",
      PrimaryButtonText = "清除", CloseButtonText = "取消", DefaultButton = ContentDialogButton.Close
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    try {
      File.Delete(UserFolder("typing-stats.txt"));
      LoadStats();
    } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
      StatsReport.Children.Add(StatText("無法清除統計"));
    }
  }

  private static int Read(string name, int fallback) {
    using RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key);
    return key?.GetValue(name) is int value ? value : fallback;
  }

  private static void Write(string name, int value) {
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
    key.SetValue(name, value, RegistryValueKind.DWord);
  }

  // The models build.ps1 installed beside the text service, and newer releases this window downloads
  // beside personal.txt; the engine uses the newest, as core/engine/model/Models.h chooses.
  private static readonly string InstalledModels = Path.Combine(AppContext.BaseDirectory, "..");
  private static readonly string DownloadedModels = Path.Combine(UserDataFolder(), "models");

  // models-version.txt, from fetch-models.sh or train.sh; empty without it.
  private static string ModelsVersion(string dir) {
    string file = Path.Combine(dir, "models-version.txt");
    return File.Exists(file) ? File.ReadAllText(file).Trim() : "";
  }

  // ModelsDirectory in Models.h: a downloaded folder counts once it is named after its version.
  private static string ModelsInUse() {
    string newest = InstalledModels;
    foreach (string dir in Directory.Exists(DownloadedModels) ? Directory.GetDirectories(DownloadedModels) : []) {
      string version = ModelsVersion(dir);
      if (version != "" && version == Path.GetFileName(dir) && string.CompareOrdinal(version, ModelsVersion(newest)) > 0) newest = dir;
    }
    return newest;
  }

  private static TextBlock InstalledModelsText() {
    string dir = ModelsInUse();
    string version = ModelsVersion(dir);
    bool installed = File.Exists(Path.Combine(dir, "bigram.bin")) && File.Exists(Path.Combine(dir, "chars.bin"));
    return new TextBlock { Text = !installed ? "未安裝" : version != "" ? version : "已安裝" };
  }

  // A model downloaded apart from the models that nothing installs: a speech model
  // (core/engine/speech/SpeechModel.h), in a folder of its own, from <Prefix>YYYY-MM-DD releases with all its files.
  internal sealed record AddOn(string Folder, string Prefix, string[] Files, string RemoveTitle, string RemoveBody);

  private static string UserFolder(string name) => Path.Combine(UserDataFolder(), name);

  // The speech models Setting::kSpeechModel chooses between, in SpeechFolder's folders (core/engine/controller/Controller.h).
  internal static readonly AddOn BlackBearModel =
      new(UserFolder("blackbear"), "blackbear-", ["speech.gguf", "speech-encoder.gguf"], "移除台灣黑熊？", "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。");
  internal static readonly AddOn QwenModel =
      new(UserFolder("speech"), "speech-", ["speech.gguf", "speech-encoder.gguf"], "移除 Qwen3-ASR？", "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。");

  private const int ModControl = 1;
  private const int ModAlt = 2;
  private const int ModShift = 4;
  private const int DefaultDictationVk = 0xA5;
  private const int DefaultSimplifiedVk = 'F';
  private const int DefaultSimplifiedMods = ModControl | ModShift;
  private const int DefaultEmojiVk = 0xC0;
  private const int DefaultEmojiMods = ModShift;
  private const string RecordingKeyProp = "ProjectKeyRecordingKey";
  private delegate IntPtr HookProc(int code, IntPtr wParam, IntPtr lParam);
  private HookProc? keyHookProc;
  private IntPtr keyHook;
  private Action? stopRecording;

  private void BindHotkey(ToggleButton button, string keyValue, string modsValue, int defaultVk, int defaultMods,
                          bool allowLoneModifier, Action? onChanged = null) {
    int savedVk = Read(keyValue, defaultVk);
    if (savedVk == 0) savedVk = defaultVk;
    int savedMods = Read(modsValue, defaultMods) & (ModControl | ModAlt | ModShift);
    bool recording = false;
    bool updatingButton = false;
    IntPtr recordedHwnd = IntPtr.Zero;
    var heldModVks = new HashSet<int>();
    int pendingModifierVk = 0;
    Action? stopAction = null;

    void SetButton(bool isChecked, string text) {
      updatingButton = true;
      button.IsChecked = isChecked;
      button.Content = text;
      updatingButton = false;
    }

    void Unhook() {
      if (keyHook != IntPtr.Zero) {
        UnhookWindowsHookEx(keyHook);
        keyHook = IntPtr.Zero;
      }
      keyHookProc = null;
      if (recordedHwnd != IntPtr.Zero) {
        RemovePropW(recordedHwnd, RecordingKeyProp);
        recordedHwnd = IntPtr.Zero;
      }
      if (ReferenceEquals(stopRecording, stopAction)) stopRecording = null;
      recording = false;
      heldModVks.Clear();
      pendingModifierVk = 0;
    }

    void StopRecording() {
      if (!recording && keyHook == IntPtr.Zero) return;
      Unhook();
      SetButton(false, FormatHotkey(savedVk, savedMods));
    }
    stopAction = StopRecording;

    void FinishCapture(int vk, int mods) {
      Unhook();
      Write(keyValue, vk);
      Write(modsValue, mods);
      savedVk = vk;
      savedMods = mods;
      DispatcherQueue.TryEnqueue(() => {
        SetButton(false, FormatHotkey(savedVk, savedMods));
        onChanged?.Invoke();
      });
    }

    void CancelCapture() {
      Unhook();
      DispatcherQueue.TryEnqueue(() => SetButton(false, FormatHotkey(savedVk, savedMods)));
    }

    IntPtr OnRecordHook(int code, IntPtr wParam, IntPtr lParam) {
      if (code != 0) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);  // HC_ACTION = 0
      int rawVk = wParam.ToInt32();
      if (rawVk == 0xFF) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);
      if (rawVk is 0x5B or 0x5C) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);  // let OS handle Win key

      long lp = lParam.ToInt64();
      bool up = (lp & (1L << 31)) != 0;
      bool repeat = !up && (lp & (1L << 30)) != 0;
      bool extended = (lp & (1L << 24)) != 0;
      uint scan = (uint)((lp >> 16) & 0xFF);
      int vk = ResolveRecordedVk(rawVk, scan, extended);

      if (!up) {
        if (repeat) return (IntPtr)1;
        if (vk is >= 0xA0 and <= 0xA5) {
          heldModVks.Add(vk);
          if (allowLoneModifier && heldModVks.Count == 1) {
            pendingModifierVk = vk;
            string preview = FormatKeyName(vk) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
          } else {
            pendingModifierVk = 0;
            string preview = FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
          }
          return (IntPtr)1;
        }
        pendingModifierVk = 0;
        int mods = ModifiersFrom(heldModVks) | CurrentModifiers();
        if (vk == 0x1B && mods == 0) {
          CancelCapture();
          return (IntPtr)1;
        }
        if (IsAcceptableHotkey(vk, mods, allowLoneModifier)) {
          FinishCapture(vk, mods);
        } else {
          string msg = allowLoneModifier ? "請改用功能鍵、修飾鍵或組合鍵" : "請改用功能鍵或組合鍵";
          DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = msg; });
        }
        return (IntPtr)1;
      }

      if (vk is >= 0xA0 and <= 0xA5) {
        heldModVks.Remove(vk);
        if (allowLoneModifier && pendingModifierVk == vk && heldModVks.Count == 0) {
          FinishCapture(vk, 0);
        } else {
          string preview = heldModVks.Count > 0 ? FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…" : "請按壓組合鍵";
          DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
        }
        return (IntPtr)1;
      }
      return (IntPtr)1;
    }

    SetButton(false, FormatHotkey(savedVk, savedMods));

    button.Checked += (_, _) => {
      if (updatingButton) return;
      stopRecording?.Invoke();
      recordedHwnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(AppWindow.Id);
      if (recordedHwnd != IntPtr.Zero) SetPropW(recordedHwnd, RecordingKeyProp, (IntPtr)1);
      heldModVks.Clear();
      pendingModifierVk = 0;
      recording = true;
      stopRecording = stopAction;
      keyHookProc = OnRecordHook;
      keyHook = SetWindowsHookExW(2, keyHookProc, IntPtr.Zero, GetCurrentThreadId());  // WH_KEYBOARD = 2
      if (keyHook == IntPtr.Zero) {
        Unhook();
        SetButton(false, FormatHotkey(savedVk, savedMods));
        return;
      }
      button.Content = "請按壓組合鍵";
    };

    button.Unchecked += (_, _) => {
      if (updatingButton) return;
      StopRecording();
    };

    showDefaults.Add(() => {
      StopRecording();
      savedVk = defaultVk;
      savedMods = defaultMods;
      SetButton(false, FormatHotkey(savedVk, savedMods));
      onChanged?.Invoke();
    });
  }

  private static int ResolveRecordedVk(int vk, uint scan, bool extended) => vk switch {
    0x12 => extended ? 0xA5 : 0xA4,
    0x11 => extended ? 0xA3 : 0xA2,
    0x10 => MapVirtualKeyW(scan, 3) is uint mapped and (0xA0 or 0xA1) ? (int)mapped : (scan == 0x36 ? 0xA1 : 0xA0),
    _ => vk,
  };

  private static int ModifiersFrom(HashSet<int> heldModVks) {
    int mods = 0;
    if (heldModVks.Contains(0xA2) || heldModVks.Contains(0xA3)) mods |= ModControl;
    if (heldModVks.Contains(0xA4) || heldModVks.Contains(0xA5)) mods |= ModAlt;
    if (heldModVks.Contains(0xA0) || heldModVks.Contains(0xA1)) mods |= ModShift;
    return mods;
  }

  private static int CurrentModifiers() {
    int mods = 0;
    if ((GetKeyState(0x11) & 0x8000) != 0) mods |= ModControl;
    if ((GetKeyState(0x12) & 0x8000) != 0) mods |= ModAlt;
    if ((GetKeyState(0x10) & 0x8000) != 0) mods |= ModShift;
    return mods;
  }

  private static bool IsAcceptableHotkey(int vk, int mods, bool allowLoneModifier) {
    if (vk is 0x00 or 0x2C or 0xE7 or 0xFF) return false;
    if (vk is >= 0x10 and <= 0x12 or 0x5B or 0x5C or (>= 0xA0 and <= 0xA5)) return false;
    if (mods == ModAlt && vk is 0x73 or 0x09 or 0x1B) return false;  // Alt+F4, Alt+Tab, Alt+Esc
    if ((mods & (ModControl | ModAlt)) != 0) return true;
    if (!allowLoneModifier && mods == ModShift && vk is (>= 0xBA and <= 0xC0) or (>= 0xDB and <= 0xDF) or 0xE2) return true;
    return vk is (>= 0x70 and <= 0x87) or 0x5D or 0x2D or 0x2E or 0x24 or 0x23 or 0x21 or 0x22 or 0x91 or 0x13 or 0x90 or 0x14
        or (>= 0xA6 and <= 0xB7);
  }

  private static string FormatModifiersPrefix(int mods) {
    var parts = new List<string>();
    if ((mods & ModControl) != 0) parts.Add("Ctrl");
    if ((mods & ModAlt) != 0) parts.Add("Alt");
    if ((mods & ModShift) != 0) parts.Add("Shift");
    return parts.Count > 0 ? string.Join("+", parts) + "+" : "";
  }

  private static string FormatHotkey(int vk, int mods) =>
      (vk == 0xC0 && mods == ModShift) ? "~" :
      (mods == 0 ? FormatKeyName(vk) : FormatModifiersPrefix(mods) + FormatKeyName(vk));

  private static string FormatKeyName(int vk) {
    switch (vk) {
      case 0xA5: return "右 Alt";
      case 0xA4: return "左 Alt";
      case 0x12: return "Alt";
      case 0xA3: return "右 Ctrl";
      case 0xA2: return "左 Ctrl";
      case 0x11: return "Ctrl";
      case 0xA1: return "右 Shift";
      case 0xA0: return "左 Shift";
      case 0x10: return "Shift";
      case 0x5D: return "選單鍵";
      case 0x2D: return "Insert";
      case 0x2E: return "Delete";
      case 0x24: return "Home";
      case 0x23: return "End";
      case 0x21: return "Page Up";
      case 0x22: return "Page Down";
      case 0x91: return "Scroll Lock";
      case 0x13: return "Pause";
      case 0x14: return "Caps Lock";
      case 0x90: return "Num Lock";
      case 0x20: return "Space";
      case 0x09: return "Tab";
      case 0x0D: return "Enter";
      case 0x08: return "Backspace";
      case 0x1B: return "Esc";
      case 0x25: return "←";
      case 0x26: return "↑";
      case 0x27: return "→";
      case 0x28: return "↓";
      case >= 0x70 and <= 0x87: return $"F{vk - 0x6F}";
      case >= 0x30 and <= 0x39: return ((char)vk).ToString();
      case >= 0x41 and <= 0x5A: return ((char)vk).ToString();
      case >= 0x60 and <= 0x69: return $"Num {vk - 0x60}";
      case 0x6A: return "Num *";
      case 0x6B: return "Num +";
      case 0x6D: return "Num -";
      case 0x6E: return "Num .";
      case 0x6F: return "Num /";
    }
    uint ch = MapVirtualKeyW((uint)vk, 2);  // MAPVK_VK_TO_CHAR
    char c = (char)(ch & 0x7FFF);
    if (ch > 0 && !char.IsControl(c) && !char.IsWhiteSpace(c)) return c.ToString();
    uint scan = MapVirtualKeyW((uint)vk, 0);
    if (scan != 0) {
      int lParam = (int)(scan << 16);
      if (vk is >= 0x21 and <= 0x2E or 0x5D or 0x6F or 0x90 or 0xA3 or 0xA5 or (>= 0xA6 and <= 0xB7)) lParam |= 1 << 24;
      var buf = new StringBuilder(64);
      if (GetKeyNameTextW(lParam, buf, buf.Capacity) > 0) return buf.ToString();
    }
    return $"0x{vk:X2}";
  }

  [DllImport("user32.dll", SetLastError = true)]
  private static extern IntPtr SetWindowsHookExW(int idHook, HookProc lpfn, IntPtr hMod, uint dwThreadId);

  [DllImport("user32.dll", SetLastError = true)]
  private static extern bool UnhookWindowsHookEx(IntPtr hhk);

  [DllImport("user32.dll")]
  private static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);

  [DllImport("kernel32.dll")]
  private static extern uint GetCurrentThreadId();

  [DllImport("user32.dll")]
  private static extern short GetKeyState(int nVirtKey);

  [DllImport("user32.dll")]
  private static extern uint MapVirtualKeyW(uint uCode, uint uMapType);

  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  private static extern int GetKeyNameTextW(int lParam, StringBuilder lpString, int cchSize);

  [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
  private static extern bool SetPropW(IntPtr hWnd, string lpString, IntPtr hData);

  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  private static extern IntPtr RemovePropW(IntPtr hWnd, string lpString);

  // The newest release of it this window downloaded, chosen as for the models; empty when there is none.
  private static string AddOnVersion(AddOn addOn) {
    string newest = "";
    foreach (string dir in Directory.Exists(addOn.Folder) ? Directory.GetDirectories(addOn.Folder) : []) {
      string version = ModelsVersion(dir);
      if (version != "" && version == Path.GetFileName(dir) && string.CompareOrdinal(version, newest) > 0) newest = version;
    }
    return newest;
  }

  private static bool IsModelPartial(string dir) =>
      System.Text.RegularExpressions.Regex.IsMatch(Path.GetFileName(dir), @"^\d{4}-\d{2}-\d{2}\.partial$");

  private static bool HasPartialDownload(string folder) {
    try {
      return Directory.Exists(folder) && Directory.EnumerateDirectories(folder, "*.partial").Any(IsModelPartial);
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
  }

  private static string AddOnStatus(AddOn addOn) {
    string version = AddOnVersion(addOn);
    if (version != "") return "已下載 " + version;
    return HasPartialDownload(addOn.Folder) ? "下載未完成" : "未下載";
  }

  private record ModelsFile(string Name, long Size, string Digest, string Url);

  // A card offering downloads from GitHub releases named <prefix>YYYY-MM-DD with all the required files:
  // the models, or the advanced model, in this window or the welcome window. Around puts what the
  // card shows beside the rest of it.
  internal sealed record Releases(CommunityToolkit.WinUI.Controls.SettingsCard Card, string Prefix, string[] Required, string Folder, Func<string> InUse,
                                 Func<UIElement> Installed, Func<UIElement, UIElement> Around);

  internal static Releases ModelsReleases(CommunityToolkit.WinUI.Controls.SettingsCard card) =>
      new(card, "models-", ["data.txt", "bigram.bin", "chars.bin"], DownloadedModels, () => ModelsVersion(ModelsInUse()),
          InstalledModelsText, shown => shown);

  // Its version or the newer one offered, and 移除 once one is downloaded.
  internal static Releases AddOnReleases(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn) =>
      new(card, addOn.Prefix, addOn.Files, addOn.Folder, () => AddOnVersion(addOn),
          () => new TextBlock { Text = AddOnStatus(addOn) }, shown => WithRemove(card, addOn, shown));

  private static UIElement WithRemove(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn, UIElement shown) {
    if (AddOnVersion(addOn) == "" && !HasPartialDownload(addOn.Folder)) return shown;
    var remove = new Button { Content = "移除" };
    remove.Click += (_, _) => RemoveAddOn(card, addOn);
    var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12 };
    row.Children.Add(shown);
    row.Children.Add(remove);
    return row;
  }

  // Removes every one of it downloaded and has the server drop it, then offers the newest again.
  private static async void RemoveAddOn(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn) {
    var dialog = new ContentDialog {
      XamlRoot = card.XamlRoot,
      Title = addOn.RemoveTitle,
      Content = addOn.RemoveBody,
      PrimaryButtonText = "移除",
      CloseButtonText = "取消",
      DefaultButton = ContentDialogButton.Close,
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    try {
      // The server keeps the model's file open. Without its version file a folder is no longer one to
      // load (core/engine/model/Models.h), so the server lets go of it on Request::kReloadModels, and then it can go.
      using var lease = LockModels(addOn.Folder);
      foreach (string dir in Directory.Exists(addOn.Folder) ? Directory.GetDirectories(addOn.Folder) : []) {
        File.Delete(Path.Combine(dir, "models-version.txt"));
      }
      SendToServer(11);  // Protocol.h: Request::kReloadModels, which reloads the advanced and speech models too
      for (int attempt = 0; ; attempt++) {
        try {
          if (Directory.Exists(addOn.Folder)) Directory.Delete(addOn.Folder, true);
          break;
        } catch (Exception ex) when ((ex is IOException or UnauthorizedAccessException) && attempt < 20) {
          await Task.Delay(250);  // the server unloads it on a thread of its own
        }
      }
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      card.Content = WithRemove(card, addOn, new TextBlock { Text = "無法移除" });
      return;
    }
    CheckForReleases(AddOnReleases(card, addOn));
  }

  private static void ShowRetry(Releases release, bool checking) {
    if (checking && (release.Prefix == "models-" || release.InUse() != "")) return;
    var panel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
    if (checking) panel.Children.Add(release.Installed());
    var retry = new Button { Content = checking ? "檢查失敗，重試" : "下載失敗，重試" };
    retry.Click += (_, _) => CheckForReleases(release);
    panel.Children.Add(retry);
    release.Card.Content = release.Around(panel);
  }

  // The newest such release, offered when newer than the one in use, or with download downloaded at
  // once. GitHub gives each file's SHA-256.
  internal static async void CheckForReleases(Releases releasesOf, bool download = false) {
    releasesOf.Card.Content = releasesOf.Around(releasesOf.Installed());
    try {
      using var client = new HttpClient();
      client.DefaultRequestHeaders.UserAgent.ParseAdd("ProjectKey");
      using JsonDocument releases = JsonDocument.Parse(
          await client.GetStringAsync("https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30"));
      string newestTag = "";
      List<ModelsFile> newestFiles = [];
      foreach (JsonElement release in releases.RootElement.EnumerateArray()) {
        string tag = release.GetProperty("tag_name").GetString()!;
        if (!tag.StartsWith(releasesOf.Prefix) || release.GetProperty("draft").GetBoolean() || string.CompareOrdinal(tag, newestTag) <= 0) continue;
        // The metadata is fetched: the date and file names become paths, so they must stay inside the folder.
        if (!System.Text.RegularExpressions.Regex.IsMatch(tag[releasesOf.Prefix.Length..], @"^\d{4}-\d{2}-\d{2}$")) continue;
        var files = new List<ModelsFile>();
        foreach (JsonElement asset in release.GetProperty("assets").EnumerateArray()) {
          if (asset.TryGetProperty("digest", out JsonElement digest) && digest.ValueKind == JsonValueKind.String) {
            string name = asset.GetProperty("name").GetString()!, url = asset.GetProperty("browser_download_url").GetString()!;
            if (name.IndexOfAny(['/', '\\', ':']) >= 0 || name.Contains("..") || !url.StartsWith("https://")) continue;
            files.Add(new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, url));
          }
        }
        if (releasesOf.Required.Concat(Signing).All(name => files.Any(file => file.Name == name))) {
          newestTag = tag;
          newestFiles = files;
        }
      }
      string date = newestTag.Length > 0 ? newestTag[releasesOf.Prefix.Length..] : "";
      if (date == "") { ShowRetry(releasesOf, true); return; }
      if (string.CompareOrdinal(date, releasesOf.InUse()) <= 0) return;
      if (download) {
        DownloadRelease(releasesOf, date, newestFiles);
        return;
      }
      string action = HasPartialDownload(releasesOf.Folder) ? "重新下載" : "下載";
      var button = new Button { Content = $"{action} {date}（{newestFiles.Sum(file => file.Size) / 1_000_000} MB）" };
      button.Click += (_, _) => DownloadRelease(releasesOf, date, newestFiles);
      releasesOf.Card.Content = releasesOf.Around(button);
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                    or KeyNotFoundException or InvalidOperationException) {
      ShowRetry(releasesOf, true);
    }
  }

  private static FileStream LockModels(string root) {
    Directory.CreateDirectory(Path.GetDirectoryName(root)!);
    return new FileStream(root + ".lock", FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
  }

  private static async void DownloadRelease(Releases releasesOf, string date, List<ModelsFile> files) {
    var status = new TextBlock { Text = "下載中 0%" };
    releasesOf.Card.Content = status;
    long total = Math.Max(1, files.Sum(file => file.Size));  // a file without a size must not divide by zero
    var progress = new Progress<long>(done => status.Text = $"下載中 {done * 100 / total}%");
    string partial = Path.Combine(releasesOf.Folder, date + ".partial");
    FileStream? lease = null;
    try {
      lease = LockModels(releasesOf.Folder);
      Directory.CreateDirectory(releasesOf.Folder);
      string folder = Path.Combine(releasesOf.Folder, date);
      string previous = folder + ".previous";
      if (Directory.Exists(previous)) {
        if (!Directory.Exists(folder)) Directory.Move(previous, folder);
        else Directory.Delete(previous, true);
      }
      foreach (string left in Directory.GetDirectories(releasesOf.Folder, "*.partial")) {
        if (IsModelPartial(left)) Directory.Delete(left, true);
      }
      // Off the UI thread: a continuation there for every read slows the download to a crawl.
      await Task.Run(() => Download(files, partial, progress));
      if (!IsSigned(releasesOf.Prefix + date, files, partial)) throw new InvalidDataException("SHA256SUMS");
      // Written last: a folder with it is complete.
      File.WriteAllText(Path.Combine(partial, "models-version.txt"), date + "\n");
      if (Directory.Exists(folder)) Directory.Move(folder, previous);
      try {
        Directory.Move(partial, folder);
      } catch {
        if (Directory.Exists(previous)) Directory.Move(previous, folder);
        throw;
      }
      if (Directory.Exists(previous)) Directory.Delete(previous, true);
      SendToServer(11);  // Protocol.h: Request::kReloadModels
      releasesOf.Card.Content = releasesOf.Around(releasesOf.Installed());
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException
                                    or UnauthorizedAccessException or InvalidDataException) {
      try { if (lease != null) Directory.Delete(partial, true); } catch (Exception cleanup) when (cleanup is IOException or UnauthorizedAccessException) { }
      ShowRetry(releasesOf, false);
    } finally { lease?.Dispose(); }
  }

  // A release is taken only with SHA256SUMS, each of its other files' SHA-256, and SHA256SUMS.sig, the
  // models key's signature (ECDSA P-256, SHA-256) over the tag's line and SHA256SUMS, as
  // tools/sign-models.sh writes them: GitHub's digests say what GitHub serves, not who put it there.
  // The key's public half, X.509 in base64, as in Rows.h and SettingsForm.swift.
  private const string ModelsKey =
      "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEH8FghTaUHxtEnw3GrD09VWO4NqosGp0WpElXpnPLyxsv0CQYpOhfJGfLLSli8h2EvgW1hOXW/NXbFRT0qoH8zQ==";
  private static readonly string[] Signing = ["SHA256SUMS", "SHA256SUMS.sig"];

  // Whether the files downloaded into folder are a release the models key signed: the signature holds,
  // and SHA256SUMS gives every other file the SHA-256 its download was checked against.
  private static bool IsSigned(string tag, List<ModelsFile> files, string folder) {
    byte[] sums = File.ReadAllBytes(Path.Combine(folder, "SHA256SUMS"));
    using var key = ECDsa.Create();
    key.ImportSubjectPublicKeyInfo(Convert.FromBase64String(ModelsKey), out _);
    byte[] signed = [.. Encoding.UTF8.GetBytes(tag + "\n"), .. sums];
    byte[] signature = File.ReadAllBytes(Path.Combine(folder, "SHA256SUMS.sig"));
    if (!key.VerifyData(signed, signature, HashAlgorithmName.SHA256, DSASignatureFormat.Rfc3279DerSequence)) return false;
    var listed = new Dictionary<string, string>();  // a file's name to its sha256:<hex>
    foreach (string line in Encoding.UTF8.GetString(sums).Split('\n')) {
      string[] parts = line.Split("  ", 2);
      if (parts.Length == 2) listed[parts[1]] = "sha256:" + parts[0];
    }
    return files.All(file => Signing.Contains(file.Name) || (listed.TryGetValue(file.Name, out string? sum) && sum == file.Digest));
  }

  // Each file into partial, checked against GitHub's SHA-256, reporting the bytes so far at each whole percent.
  private static async Task Download(List<ModelsFile> files, string partial, IProgress<long> progress) {
    Directory.CreateDirectory(partial);
    using var client = new HttpClient { Timeout = Timeout.InfiniteTimeSpan };
    long total = Math.Max(1, files.Sum(file => file.Size)), done = 0;
    var buffer = new byte[1 << 20];
    foreach (ModelsFile file in files) {
      using HttpResponseMessage response = await client.GetAsync(file.Url, HttpCompletionOption.ResponseHeadersRead);
      response.EnsureSuccessStatusCode();
      using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
      await using (Stream source = await response.Content.ReadAsStreamAsync())
      await using (FileStream target = File.Create(Path.Combine(partial, file.Name))) {
        int read;
        while ((read = await source.ReadAsync(buffer)) > 0) {
          await target.WriteAsync(buffer.AsMemory(0, read));
          hash.AppendData(buffer, 0, read);
          long before = done * 100 / total;
          done += read;
          if (done * 100 / total != before) progress.Report(done);
        }
      }
      if ("sha256:" + Convert.ToHexStringLower(hash.GetHashAndReset()) != file.Digest) throw new InvalidDataException(file.Name);
    }
  }

  // Puts each bound control back to its default once the settings are gone, without writing it.
  private readonly List<Action> showDefaults = [];
  private bool restoring;

  private void Bind(ToggleSwitch toggle, string name, bool fallback = true) {
    toggle.IsOn = Read(name, fallback ? 1 : 0) != 0;
    toggle.Toggled += (_, _) => {
      if (!restoring) Write(name, toggle.IsOn ? 1 : 0);
    };
    showDefaults.Add(() => toggle.IsOn = fallback);
  }

  // values: what each item stores, in the list's order; without them, its index. A value the
  // list does not have shows as its first item.
  private void Bind(ComboBox box, string name, int fallback, int[]? values = null) {
    int IndexOf(int value) => values is null ? Math.Clamp(value, 0, box.Items.Count - 1) : Math.Max(0, Array.IndexOf(values, value));
    box.SelectedIndex = IndexOf(Read(name, fallback));
    box.SelectionChanged += (_, e) => {
      if (!restoring && box == Japanese && box.SelectedIndex == 0 && !TraditionalChinese.IsOn && !Simplified.IsOn) {
        box.SelectedItem = e.RemovedItems[0];
        return;
      }
      if (!restoring) Write(name, values is null ? box.SelectedIndex : values[box.SelectedIndex]);
    };
    showDefaults.Add(() => box.SelectedIndex = IndexOf(fallback));
  }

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
    if (choice == 7) return MakeSpectrumBrush();
    if (choice == 8) return new SolidColorBrush(ColorOf(Read("CustomThemeColor", 0x14806f)));
    int index = Array.FindIndex(ThemeColorChoices, c => c.Value == choice) is int found and >= 0 ? found : 1;
    return new SolidColorBrush(ColorOf(ThemeColorChoices[index].Color));
  }

  private void BindThemeColor() {
    const int fallback = 0, custom = 8, customFallback = 0x14806f;
    int current = Read("ThemeColor", fallback);
    int customColor = Read("CustomThemeColor", customFallback);
    bool customSet = Read("CustomThemeColor", -1) != -1;  // until then 自訂 is a + that opens the picker
    var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
    var swatches = new List<(ToggleButton Button, Ellipse Ring, Ellipse Fill)>();
    var plus = MakePlusIcon(secondary);
    void Show() {
      // A value the list does not have draws as 青綠, as ThemeOf does.
      int index = Array.FindIndex(ThemeColorChoices, c => c.Value == current) is int found and >= 0 ? found : 1;
      var (_, customRing, customFill) = swatches[^1];
      customFill.Fill = customSet ? new SolidColorBrush(ColorOf(customColor)) : null;
      customFill.Stroke = customSet ? null : secondary;
      customRing.Stroke = customSet ? customFill.Fill : secondary;
      plus.Visibility = customSet ? Visibility.Collapsed : Visibility.Visible;
      for (int i = 0; i < swatches.Count; i++) {
        swatches[i].Button.IsChecked = i == index;
        swatches[i].Ring.Opacity = i == index ? 1 : 0;
      }
      ThemeColorName.Text = current == custom ? $"自訂 #{customColor:X6}" : ThemeColorChoices[index].Name;
      themeColorChanged?.Invoke();
    }
    void Choose(int value) {
      current = value;
      Write("ThemeColor", value);
      Show();
    }
    var picker = new ColorPicker { IsAlphaEnabled = false, Color = ColorOf(customColor) };
    picker.ColorChanged += (_, args) => {
      if (restoring) return;
      customColor = args.NewColor.R << 16 | args.NewColor.G << 8 | args.NewColor.B;
      customSet = true;
      Write("CustomThemeColor", customColor);
      Choose(custom);
    };
    var flyout = new Flyout { Content = picker };
    foreach (var choice in ThemeColorChoices) {
      // Multiples of 8 (24/16/8) keep concentric rings centered at every Windows DPI (100/125/150/175/200%).
      var ring = new Ellipse { Width = 24, Height = 24, StrokeThickness = 1.5, Opacity = 0,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      var fill = new Ellipse { Width = 16, Height = 16, StrokeThickness = 1.5,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      if (choice.Value == 7) {
        // Many colors, for whichever 輔色 Windows has.
        fill.Fill = MakeSpectrumBrush();
        ring.Stroke = secondary;
      } else if (choice.Value != custom) {
        fill.Fill = ring.Stroke = new SolidColorBrush(ColorOf(choice.Color));
      }
      var swatch = new Grid { Width = 24, Height = 24 };
      swatch.Children.Add(ring);
      swatch.Children.Add(fill);
      if (choice.Value == custom) swatch.Children.Add(plus);
      var button = new ToggleButton { Content = swatch };
      ToolTipService.SetToolTip(button, choice.Name);
      AutomationProperties.SetName(button, choice.Name);
      int value = choice.Value;
      button.Click += (_, _) => {
        if (value != custom) {
          Choose(value);
          return;
        }
        if (customSet) Choose(custom);
        Show();  // the click toggled the button itself
        flyout.ShowAt(button);
      };
      ThemeColors.Children.Add(button);
      swatches.Add((button, ring, fill));
    }
    Show();
    showDefaults.Add(() => {
      current = fallback;
      customColor = customFallback;
      customSet = false;
      picker.Color = ColorOf(customFallback);
      Show();
    });
  }

  // 切換提示色 (BadgeColor), in Metrics::Colors::BadgeColor's values: 0..6 presets (青綠..石墨), 7 跟隨系統,
  // 8 自訂 (CustomBadgeColor), 9 跟隨主題色 (default), 10 白. Without BadgeColorV2, written with it, a stored
  // value is in Windows' earlier numbering (CandidateWindow.cpp, BadgeColorRgb).
  private static readonly (string Name, int Value, int Color)[] BadgeColorChoices = [
    ("跟隨主題色", 9, 0), ("白", 10, 0xe8ecee), ("跟隨系統", 7, 0),
    ("青綠", 0, 0x14806f), ("藍", 1, 0x1f6fd1), ("紫", 2, 0x7a4fc9), ("粉", 3, 0xb8336f),
    ("橘", 4, 0xb35509), ("綠", 5, 0x2e7d32), ("石墨", 6, 0x5b6670), ("自訂", 8, 0),
  ];

  private void BindBadgeColor() {
    const int fallback = 9, followTheme = 9, white = 10, system = 7, custom = 8, customFallback = 0x14806f;
    int stored = Read("BadgeColor", -1);
    int current = stored == -1 ? fallback : Read("BadgeColorV2", 0) != 0 ? stored
        : stored switch { 0 => followTheme, 1 => white, <= 8 => stored - 2, 9 => system, _ => custom };
    int customColor = Read("CustomBadgeColor", customFallback);
    bool customSet = Read("CustomBadgeColor", -1) != -1;
    var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
    var swatches = new List<(ToggleButton Button, Ellipse Ring, Ellipse Fill)>();
    var followDot = new Ellipse { Width = 8, Height = 8, HorizontalAlignment = HorizontalAlignment.Center,
                                  VerticalAlignment = VerticalAlignment.Center };
    var plus = MakePlusIcon(secondary);
    void Show() {
      int index = Array.FindIndex(BadgeColorChoices, c => c.Value == current) is int found and >= 0 ? found : 0;
      Brush themeBrush = CurrentThemeSwatchBrush();
      var (_, followRing, followFill) = swatches[0];
      followFill.Stroke = themeBrush;
      followDot.Fill = themeBrush;
      followRing.Stroke = secondary;
      var (_, customRing, customFill) = swatches[^1];
      customFill.Fill = customSet ? new SolidColorBrush(ColorOf(customColor)) : null;
      customFill.Stroke = customSet ? null : secondary;
      customRing.Stroke = customSet ? customFill.Fill : secondary;
      plus.Visibility = customSet ? Visibility.Collapsed : Visibility.Visible;
      for (int i = 0; i < swatches.Count; i++) {
        swatches[i].Button.IsChecked = i == index;
        swatches[i].Ring.Opacity = i == index ? 1 : 0;
      }
      BadgeColorName.Text = current == custom ? $"自訂 #{customColor:X6}" : BadgeColorChoices[index].Name;
    }
    void Choose(int value) {
      current = value;
      Write("BadgeColor", value);
      Write("BadgeColorV2", 1);
      Show();
    }
    var picker = new ColorPicker { IsAlphaEnabled = false, Color = ColorOf(customColor) };
    picker.ColorChanged += (_, args) => {
      if (restoring) return;
      customColor = args.NewColor.R << 16 | args.NewColor.G << 8 | args.NewColor.B;
      customSet = true;
      Write("CustomBadgeColor", customColor);
      Choose(custom);
    };
    var flyout = new Flyout { Content = picker };
    foreach (var choice in BadgeColorChoices) {
      var ring = new Ellipse { Width = 24, Height = 24, StrokeThickness = 1.5, Opacity = 0,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      var fill = new Ellipse { Width = 16, Height = 16, StrokeThickness = 1.5,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      if (choice.Value == followTheme) {
        fill.Fill = null;
      } else if (choice.Value == white) {
        fill.Fill = new SolidColorBrush(ColorOf(choice.Color));
        fill.Stroke = secondary;
        fill.StrokeThickness = 0.75;
        ring.Stroke = secondary;
      } else if (choice.Value == system) {
        fill.Fill = MakeSpectrumBrush();
        ring.Stroke = secondary;
      } else if (choice.Value != custom) {
        fill.Fill = ring.Stroke = new SolidColorBrush(ColorOf(choice.Color));
      }
      var swatch = new Grid { Width = 24, Height = 24 };
      swatch.Children.Add(ring);
      swatch.Children.Add(fill);
      if (choice.Value == followTheme) swatch.Children.Add(followDot);
      if (choice.Value == custom) swatch.Children.Add(plus);
      var button = new ToggleButton { Content = swatch };
      ToolTipService.SetToolTip(button, choice.Name);
      AutomationProperties.SetName(button, choice.Name);
      int value = choice.Value;
      button.Click += (_, _) => {
        if (value != custom) {
          Choose(value);
          return;
        }
        if (customSet) Choose(custom);
        Show();
        flyout.ShowAt(button);
      };
      BadgeColors.Children.Add(button);
      swatches.Add((button, ring, fill));
    }
    themeColorChanged = Show;
    Show();
    showDefaults.Add(() => {
      current = fallback;
      customColor = customFallback;
      customSet = false;
      picker.Color = ColorOf(customFallback);
      Show();
    });
  }

  // 按鍵's 輸入方式 and the 鍵盤排列 or 方案 under it, which make up KeyboardLayout's one value (#12):
  // a method's layouts are the values from its first on.
  private sealed record InputMethodChoice(string Name, string LayoutsTitle, int First, string[] Layouts);
  private static readonly InputMethodChoice[] InputMethods = [
    new("注音", "鍵盤排列", 0, ["大千", "倚天", "許氏", "倚天 26 鍵", "IBM"]),
    new("拼音（Beta）", "方案", 5, ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
    new("雙拼", "方案", 16, ["微軟", "搜狗", "小鶴", "自然碼", "紫光", "智能 ABC", "拼音加加", "國標"]),
  ];

  // The setting as a method and its layout; another method saves its first layout. A method with one
  // layout, as 與繁體相同, collapses the card under it.
  private void BindLayout(ComboBox method, CommunityToolkit.WinUI.Controls.SettingsCard layoutCard, ComboBox layout, string name,
                          int fallback, InputMethodChoice[] methods) {
    bool showing = false;
    void Show(int value) {
      InputMethodChoice chosen = methods.LastOrDefault(m => m.First <= value) ?? methods[0];
      showing = true;
      method.SelectedIndex = Array.IndexOf(methods, chosen);
      layout.ItemsSource = chosen.Layouts;
      layout.SelectedIndex = Math.Clamp(value - chosen.First, 0, chosen.Layouts.Length - 1);
      showing = false;
      layoutCard.Header = chosen.LayoutsTitle;
      layoutCard.Visibility = chosen.Layouts.Length > 1 ? Visibility.Visible : Visibility.Collapsed;
    }
    foreach (InputMethodChoice choice in methods) method.Items.Add(choice.Name);
    Show(Read(name, fallback));
    method.SelectionChanged += (_, _) => {
      if (showing || method.SelectedIndex < 0) return;
      int value = methods[method.SelectedIndex].First;
      Show(value);
      Write(name, value);
    };
    layout.SelectionChanged += (_, _) => {
      if (!showing && layout.SelectedIndex >= 0) Write(name, methods[method.SelectedIndex].First + layout.SelectedIndex);
    };
    showDefaults.Add(() => Show(fallback));
  }

  // 恢復原廠設定: the settings go, so the engine server reads its defaults at the next composition;
  // 一併刪除資料 also removes the user's files and the choices the server holds. The downloaded
  // models stay.
  private async void OnRestore(object sender, RoutedEventArgs e) {
    StopKeyRecording();
    var dialog = new ContentDialog {
      XamlRoot = Content.XamlRoot,
      Title = "恢復原廠設定？",
      Content = "設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、選字紀錄與打字統計，無法復原；下載的選字模型保留。",
      PrimaryButtonText = "恢復設定",
      SecondaryButtonText = "一併刪除資料",
      CloseButtonText = "取消",
      DefaultButton = ContentDialogButton.Close,
    };
    ContentDialogResult result = await dialog.ShowAsync();
    if (result == ContentDialogResult.None) return;
    Registry.CurrentUser.DeleteSubKeyTree(Key, throwOnMissingSubKey: false);
    restoring = true;
    foreach (Action showDefault in showDefaults) showDefault();
    restoring = false;
    await SendToServer(11);  // Protocol.h: Request::kReloadModels drops/reloads dictation on default reset
    if (result != ContentDialogResult.Secondary) return;
    try {
      foreach (string name in new[] { "phrases.txt", "exclude-phrases.txt", "japanese-phrases.txt", "japanese-exclude-phrases.txt", "personal.txt", "choices.txt", "typing-stats.txt" }) {
        // File.Delete does nothing for a file that is not there, but throws for a folder that is not.
        if (Directory.Exists(UserDataFolder())) File.Delete(Path.Combine(UserDataFolder(), name));
      }
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      Restore.Content = "無法刪除資料";
    }
    await SendToServer(7);  // Protocol.h: Request::kClearChoices
    ClearChoices.IsEnabled = false;
  }

  private record ChangelogSection(string Title, List<string> Items);
  private record ChangelogRelease(string Version, string Date, string Summary, string Url, List<ChangelogSection> Sections);

  private static bool IsScoopInstalled() {
    string scoopDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "scoop", "apps", "project-key");
    return Directory.Exists(scoopDir);
  }

  private static List<ChangelogRelease> ParseChangelogReleases(JsonElement root) {
    var list = new List<ChangelogRelease>();
    if (!root.TryGetProperty("releases", out JsonElement rels) || rels.ValueKind != JsonValueKind.Array) return list;
    foreach (JsonElement r in rels.EnumerateArray()) {
      string version = r.TryGetProperty("version", out JsonElement ve) ? ve.GetString() ?? "" : "";
      if (string.IsNullOrEmpty(version)) continue;
      string date = r.TryGetProperty("date", out JsonElement de) ? de.GetString() ?? "" : "";
      string summary = r.TryGetProperty("summary", out JsonElement se) ? se.GetString() ?? "" : "";
      string url = r.TryGetProperty("url", out JsonElement ue) ? ue.GetString() ?? "" : "";
      var sections = new List<ChangelogSection>();
      if (r.TryGetProperty("sections", out JsonElement secArr) && secArr.ValueKind == JsonValueKind.Array) {
        foreach (JsonElement s in secArr.EnumerateArray()) {
          string title = s.TryGetProperty("title", out JsonElement te) ? te.GetString() ?? "" : "";
          var items = new List<string>();
          if (s.TryGetProperty("items", out JsonElement itemArr) && itemArr.ValueKind == JsonValueKind.Array) {
            foreach (JsonElement it in itemArr.EnumerateArray()) {
              string? text = it.GetString();
              if (!string.IsNullOrEmpty(text)) items.Add(text);
            }
          }
          if (items.Count > 0) sections.Add(new ChangelogSection(title, items));
        }
      }
      list.Add(new ChangelogRelease(version, date, summary, url, sections));
    }
    return list;
  }

  private void LoadBundledChangelog() {
    try {
      string path = Path.Combine(AppContext.BaseDirectory, "changelog.json");
      if (!File.Exists(path)) return;
      using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(path));
      PopulateReleaseHistory(ParseChangelogReleases(doc.RootElement));
    } catch (Exception ex) when (ex is IOException or JsonException) {
    }
  }

  private static StackPanel BuildReleaseBody(ChangelogRelease rel) {
    var panel = new StackPanel { Spacing = 6 };
    foreach (ChangelogSection sec in rel.Sections) {
      if (!string.IsNullOrEmpty(sec.Title)) {
        panel.Children.Add(new TextBlock {
          Text = sec.Title,
          FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
          Margin = new Thickness(0, 4, 0, 0),
        });
      }
      foreach (string item in sec.Items) {
        panel.Children.Add(new TextBlock {
          Text = "• " + item,
          TextWrapping = TextWrapping.Wrap,
          Opacity = 0.82,
        });
      }
    }
    if (Uri.TryCreate(rel.Url, UriKind.Absolute, out Uri? uri) && uri.Scheme == Uri.UriSchemeHttps) {
      panel.Children.Add(new HyperlinkButton {
        Content = "在 GitHub 查看完整發行說明",
        NavigateUri = uri,
        Padding = new Thickness(0, 4, 0, 0),
      });
    }
    return panel;
  }

  private void PopulateReleaseHistory(List<ChangelogRelease> releases) {
    if (releases.Count == 0) return;
    ReleaseHistory.Children.Clear();
    foreach (ChangelogRelease rel in releases) {
      string header = $"v{rel.Version}";
      if (rel.Version == Version.Text) header += "（目前版本）";
      if (!string.IsNullOrEmpty(rel.Date)) header += $"  ·  {rel.Date}";
      var expander = new CommunityToolkit.WinUI.Controls.SettingsExpander {
        Header = header,
        Description = rel.Summary,
      };
      expander.Items.Add(new CommunityToolkit.WinUI.Controls.SettingsCard {
        Content = BuildReleaseBody(rel),
        // Left gives Content the card's full width; the default right slot sizes to content, so text never wraps.
        ContentAlignment = CommunityToolkit.WinUI.Controls.ContentAlignment.Left,
        HorizontalContentAlignment = HorizontalAlignment.Stretch,
      });
      ReleaseHistory.Children.Add(expander);
    }
  }

  private static string CleanMarkdownInline(string input) {
    string text = System.Text.RegularExpressions.Regex.Replace(input, @"\[`[0-9a-f]{7,40}`\]\([^)]+\)", "");
    text = System.Text.RegularExpressions.Regex.Replace(text, @"\[([^\]]+)\]\([^)]+\)", "$1");
    text = text.Replace("**", "").Replace("`", "");
    text = System.Text.RegularExpressions.Regex.Replace(text, @"(\s*·\s*)+$", "");
    return text.Trim();
  }

  private static ChangelogRelease? ParseZhHantReleaseBody(string body, string version, string date, string url) {
    string[] lines = body.Replace("\r\n", "\n").Split('\n');
    int start = Array.FindIndex(lines, l => l.Trim() == "## 繁體中文");
    if (start < 0) return null;
    string intro = "", subHeading = "", currentTitle = "更新內容";
    var sections = new List<ChangelogSection>();
    void AddItem(string item) {
      if (sections.Count > 0 && sections[^1].Title == currentTitle) sections[^1].Items.Add(item);
      else sections.Add(new ChangelogSection(currentTitle, [item]));
    }
    for (int i = start + 1; i < lines.Length; i++) {
      string s = lines[i].Trim();
      if (s.Length == 0) continue;
      if (s == "---" || s.StartsWith("## English") || s.StartsWith("## 貢獻者") || s.StartsWith("## ❤️") || s.StartsWith("## Files")) break;
      if (s.StartsWith('|') || s.StartsWith('>') || s.StartsWith("**完整變更紀錄**") || s.StartsWith("完整變更紀錄")) continue;
      if (s.StartsWith("####")) { subHeading = CleanMarkdownInline(s.TrimStart('#')); continue; }
      if (s.StartsWith("##")) {
        string t = CleanMarkdownInline(s.TrimStart('#'));
        if (t.Length > 0) currentTitle = t;
        subHeading = "";
        continue;
      }
      if (s.StartsWith("- ") || s.StartsWith("* ")) {
        string text = CleanMarkdownInline(s[2..]);
        if (text.Length == 0) continue;
        if (subHeading.Length > 0 && !text.StartsWith(subHeading)) text = $"{subHeading}：{text}";
        AddItem(text);
        continue;
      }
      string plain = CleanMarkdownInline(s);
      if (plain.Length == 0) continue;
      if (sections.Count == 0 && currentTitle == "更新內容") {
        if (intro.Length == 0) intro = plain;
      } else {
        if (subHeading.Length > 0) { plain = $"{subHeading} — {plain}"; subHeading = ""; }
        AddItem(plain);
      }
    }
    if (sections.Count == 0 && intro.Length > 0) sections.Add(new ChangelogSection("更新內容", [intro]));
    if (sections.Count == 0) return null;
    return new ChangelogRelease(version, date, intro.Length > 0 ? intro : sections[0].Items[0], url, sections);
  }

  // Checks GitHub releases directly (with User-Agent: ProjectKey) for both the latest release
  // and Traditional Chinese release notes. Non-Scoop users update via install.ps1 -Zip -Digest -Update.
  private async void CheckForUpdate() {
    Update.Header = "正在檢查更新…";
    Update.Description = $"目前版本 v{Version.Text}";
    Update.Content = new TextBlock { Text = "檢查中…" };
    UpdateWhatsNew.Visibility = Visibility.Collapsed;
    UpdateWhatsNew.Children.Clear();
    try {
      using var client = new HttpClient();
      client.DefaultRequestHeaders.UserAgent.ParseAdd("ProjectKey");  // GitHub rejects requests without one
      string payload = await client.GetStringAsync("https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30");
      using JsonDocument doc = JsonDocument.Parse(payload);
      JsonElement? newestEl = null;
      string latest = "";
      var history = new List<ChangelogRelease>();
      foreach (JsonElement r in doc.RootElement.EnumerateArray()) {
        if (r.TryGetProperty("draft", out JsonElement dr) && dr.GetBoolean()) continue;
        if (r.TryGetProperty("prerelease", out JsonElement pr) && pr.GetBoolean()) continue;
        string tag = r.TryGetProperty("tag_name", out JsonElement tg) ? tg.GetString() ?? "" : "";
        if (!tag.StartsWith('v') || tag.Contains('-')) continue;
        string ver = tag[1..];
        if (!System.Version.TryParse(ver, out _)) continue;
        if (newestEl is null) { newestEl = r; latest = ver; }
        string date = r.TryGetProperty("published_at", out JsonElement pe) && pe.GetString() is string ps && ps.Length >= 10 ? ps[..10] : "";
        string url = r.TryGetProperty("html_url", out JsonElement ue) ? ue.GetString() ?? "" : "";
        string body = r.TryGetProperty("body", out JsonElement be) ? be.GetString() ?? "" : "";
        ChangelogRelease? parsed = ParseZhHantReleaseBody(body, ver, date, url);
        if (parsed is not null) history.Add(parsed);
      }
      if (newestEl is null || string.IsNullOrEmpty(latest)) throw new FormatException("No release found");
      PopulateReleaseHistory(history);
      if (System.Version.Parse(latest) <= System.Version.Parse(Version.Text)) {
        Update.Header = $"已是最新版本 v{Version.Text}";
        Update.Description = "目前沒有可用的更新";
        var recheck = new Button { Content = "檢查更新" };
        recheck.Click += (_, _) => CheckForUpdate();
        Update.Content = recheck;
        return;
      }
      Update.Header = $"有新版本可更新 v{latest}";
      bool scoop = IsScoopInstalled();
      Update.Description = $"目前版本 v{Version.Text} · {(scoop ? "由 Scoop 管理" : "直接安裝（install.ps1 自動升級）")}";
      ChangelogRelease? newer = history.Find(r => r.Version == latest);
      if (newer is not null) {
        UpdateWhatsNew.Children.Add(new TextBlock {
          Text = $"v{newer.Version} 新版有什麼",
          Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
        });
        UpdateWhatsNew.Children.Add(BuildReleaseBody(newer));
        UpdateWhatsNew.Visibility = Visibility.Visible;
      }
      // The machine's, not this process's: an x64 copy on ARM64 moves to the native build.
      string arch = RuntimeInformation.OSArchitecture == Architecture.Arm64 ? "arm64" : "x64";
      string name = $"ProjectKey-{latest}-windows-{arch}.zip";
      ModelsFile? zip = null;
      if (newestEl.Value.TryGetProperty("assets", out JsonElement assetsEl) && assetsEl.ValueKind == JsonValueKind.Array) {
        foreach (JsonElement asset in assetsEl.EnumerateArray()) {
          if (asset.GetProperty("name").GetString() == name && asset.TryGetProperty("digest", out JsonElement digest) &&
              digest.ValueKind == JsonValueKind.String) {
            string dlUrl = asset.GetProperty("browser_download_url").GetString()!;
            if (dlUrl.StartsWith("https://")) {
              zip = new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, dlUrl);
            }
          }
        }
      }
      var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
      if (scoop) {
        var copyScoop = new Button { Content = "複製 scoop 指令" };
        copyScoop.Click += (_, _) => {
          var pkg = new Windows.ApplicationModel.DataTransfer.DataPackage();
          pkg.SetText("scoop update project-key");
          Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(pkg);
          copyScoop.Content = "已複製";
        };
        actions.Children.Add(copyScoop);
      }
      if (zip is null) {  // a release without the zip, or without GitHub's digest for it: the page to download from
        string htmlUrl = newestEl.Value.TryGetProperty("html_url", out JsonElement urlEl) && urlEl.ValueKind == JsonValueKind.String
            ? urlEl.GetString()!
            : $"https://github.com/KoukeNeko/Project-Key/releases/tag/v{latest}";
        if (!Uri.TryCreate(htmlUrl, UriKind.Absolute, out Uri? safeHtml) || safeHtml.Scheme != Uri.UriSchemeHttps) {
          safeHtml = new Uri($"https://github.com/KoukeNeko/Project-Key/releases/tag/v{latest}");
        }
        actions.Children.Add(new HyperlinkButton {
          Content = $"下載 {latest}",
          NavigateUri = safeHtml,
        });
      } else {
        var button = new Button { Content = $"更新到 {latest}" };
        button.Click += (_, _) => InstallUpdate(zip);
        actions.Children.Add(button);
      }
      Update.Content = actions;
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                    or KeyNotFoundException or ArgumentException or FormatException) {
      Update.Header = "無法檢查更新";
      Update.Description = "無法連線至更新伺服器或達到查詢上限";
      var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
      var retry = new Button { Content = "重試" };
      retry.Click += (_, _) => CheckForUpdate();
      actions.Children.Add(retry);
      actions.Children.Add(new HyperlinkButton {
        Content = "下載頁",
        NavigateUri = new Uri("https://github.com/KoukeNeko/Project-Key/releases"),
      });
      Update.Content = actions;
    }
  }

  private static readonly string UpdateFolder = Path.Combine(Path.GetTempPath(), "ProjectKey-update");

  // Downloads the release, then runs the installed install.ps1 on its zip: elevated, that copies the
  // zip where only administrators can write, checks its SHA-256 again and installs from there, so
  // nothing in the user's writable %TEMP% runs elevated. It stops this window and the engine server,
  // installs, and starts both again.
  private async void InstallUpdate(ModelsFile zip) {
    var status = new TextBlock { Text = "下載中 0%" };
    Update.Header = "正在更新…";
    Update.Description = "正在下載更新檔案…";
    Update.Content = status;
    UpdateWhatsNew.Visibility = Visibility.Collapsed;
    UpdateProgress.IsIndeterminate = false;
    UpdateProgress.Value = 0;
    UpdateProgress.Visibility = Visibility.Visible;
    var progress = new Progress<long>(done => {
      long pct = zip.Size > 0 ? Math.Min(100, done * 100 / zip.Size) : 0;
      status.Text = $"下載中 {pct}%";
      UpdateProgress.Value = pct;
    });
    try {
      if (Directory.Exists(UpdateFolder)) Directory.Delete(UpdateFolder, true);
      await Task.Run(() => Download([zip], UpdateFolder, progress));
      status.Text = "安裝中…";
      Update.Description = "正在驗證 SHA-256 並安裝更新（可能需要系統管理員權限）…";
      UpdateProgress.IsIndeterminate = true;
      // Program Files, which build.ps1 and install.ps1 put this app under; only administrators change it.
      string installer = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "install.ps1"));
      var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe")) {
        UseShellExecute = false, CreateNoWindow = true,
      };
      foreach (string argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", installer,
                                          "-Zip", Path.Combine(UpdateFolder, zip.Name), "-Digest", zip.Digest, "-Update" }) {
        start.ArgumentList.Add(argument);
      }
      using Process install = Process.Start(start)!;
      await install.WaitForExitAsync();
      // Still running: install.ps1 stopped before it replaced anything, as when the administrator prompt is declined.
      UpdateProgress.Visibility = Visibility.Collapsed;
      Update.Header = "無法完成更新";
      Update.Description = "安裝已取消或失敗，請重試";
      Update.Content = new TextBlock { Text = "無法更新" };
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException or UnauthorizedAccessException
                                    or InvalidDataException or System.ComponentModel.Win32Exception) {
      UpdateProgress.Visibility = Visibility.Collapsed;
      Update.Header = "無法完成更新";
      Update.Description = "下載或安裝失敗，請重試";
      Update.Content = new TextBlock { Text = "無法更新" };
    }
  }

  // Asks the engine server to forget the choices; it keeps them in memory only.
  private async void OnClearChoices(object sender, RoutedEventArgs e) {
    ClearChoices.IsEnabled = false;
    await SendToServer(7);  // Protocol.h: Request::kClearChoices
  }

  // Opens the user's words (core/engine Lexicon::loadUserPhrases) in their text editor, made first
  // when missing, beside personal.txt; the engine reads them again on the next composition after a save.
  private void OnEditPhrases(object sender, RoutedEventArgs e) {
    OpenUserFile(EditPhrases, "phrases.txt", "# 自訂詞彙\n# 每行寫一個詞，輸入法會自動推算讀音。若讀音不符，可在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 拼音依目前選用的方案書寫，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
  }

  // The same for the words that are never offered (exclude-phrases.txt).
  private void OnEditExcluded(object sender, RoutedEventArgs e) {
    OpenUserFile(EditExcluded, "exclude-phrases.txt", "# 排除詞\n# 每行寫一個不想在候選列表看到的詞，輸入法會自動推算讀音。\n# 若要指定讀音，請在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 拼音依目前選用的方案書寫，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 選字時按 Delete 也能將候選詞加入排除詞清單。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
  }

  // 日's, with kana readings (core/engine JapanesePhrasesPath).
  private void OnEditJapanesePhrases(object sender, RoutedEventArgs e) {
    OpenUserFile(EditJapanesePhrases, "japanese-phrases.txt", "# 每行一個日文詞：詞、空白、平假名讀音\n# 讀音的假名以 - 連接，中間不留空白\n# 例：漢字 か-ん-じ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
  }

  private void OnEditJapaneseExcluded(object sender, RoutedEventArgs e) {
    OpenUserFile(EditJapaneseExcluded, "japanese-exclude-phrases.txt", "# 每行一個不要出現的日文詞：詞、空白、讀音，格式同日文自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
  }

  // PROJECTKEY_DATA_DIR overrides it, as for the engine server (Server.cpp UserData).
  private static string UserDataFolder() =>
      Environment.GetEnvironmentVariable("PROJECTKEY_DATA_DIR") is { Length: > 0 } dir ? dir
          : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Project Key");

  // Match the native editor's shipped headers only. Never re-encode the user's entries.
  private static void MigratePhraseHeader(string file, string name, string header) {
    if (name != "phrases.txt" && name != "exclude-phrases.txt") return;
    var info = new FileInfo(file);
    if (info.LinkTarget != null || info.Length > 16 * 1024 * 1024) return;
    byte[] data = File.ReadAllBytes(file);
    if (Array.IndexOf(data, (byte)0) >= 0) return;
    int start = data.AsSpan().StartsWith(Encoding.UTF8.Preamble) ? 3 : 0;
    int lf = Array.IndexOf(data, (byte)'\n');
    byte[] Lines(string text) => Encoding.UTF8.GetBytes(lf > 0 && data[lf - 1] == '\r' ? text.Replace("\n", "\r\n") : text);
    int count = 0;
    if (start < data.Length && data[start] == '#') {
      string[] legacy = {
        "# 每行一個詞：詞、空白、注音\n# 注音的音節以 - 連接，中間不留空白\n# 一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個不要出現的詞：詞、空白、注音，格式同自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個不要出現的詞：詞、空白、注音，格式同自訂詞\n# 選字時按 ⌦ 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個詞：詞、空白、注音或拼音\n# 音節以 - 連接，中間不留空白\n# 注音一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 拼音依目前選用的方案；聲調寫成音節後的 1 到 5（輕聲寫 5），不寫則不限聲調\n# 例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ，或 小鍵 xiao3-jian4\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個不要出現的詞：詞、空白、注音或拼音，格式同自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個不要出現的詞：詞、空白、注音或拼音，格式同自訂詞\n# 選字時按 ⌦ 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個詞：可只寫詞（自動補讀音），或寫 詞、空白、注音或拼音（指定破音字讀音）\n# 音節以 - 連接，中間不留空白\n# 注音一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 拼音依目前選用的方案；聲調寫成音節後的 1 到 5（輕聲寫 5），不寫則不限聲調\n# 例：林曉楓，或 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ，或 小鍵 xiao3-jian4\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個不要出現的詞：可只寫詞，或寫 詞、空白、注音或拼音，格式同自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
        "# 每行一個不要出現的詞：可只寫詞，或寫 詞、空白、注音或拼音，格式同自訂詞\n# 選字時按 ⌦ 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n",
      };
      foreach (string old in legacy) {
        if ((name == "exclude-phrases.txt") != old.StartsWith("# 每行一個不要出現的詞", StringComparison.Ordinal)) continue;
        byte[] prefix = Lines(old);
        if (!data.AsSpan(start).StartsWith(prefix)) continue;
        count = prefix.Length;
        break;
      }
      if (count == 0) return;
    }
    string temp = file + ".tmp-" + Guid.NewGuid().ToString("N");
    try {
      using (var output = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None)) {
        output.Write(data.AsSpan(0, start));
        output.Write(Lines(header));
        output.Write(data.AsSpan(start + count));
      }
      if (File.ReadAllBytes(file).AsSpan().SequenceEqual(data)) File.Replace(temp, file, null);
    } finally {
      File.Delete(temp);
    }
  }

  private static void OpenUserFile(Button button, string name, string header) {
    string file = Path.Combine(UserDataFolder(), name);
    try {
      if (!File.Exists(file)) {
        Directory.CreateDirectory(UserDataFolder());
        File.WriteAllText(file, header);  // UTF-8 without a BOM, as the engine reads it
      } else {
        try {
          MigratePhraseHeader(file, name, header);
        } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
          // A read-only file can still be opened.
        }
      }
      Process.Start(new ProcessStartInfo(file) { UseShellExecute = true });
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception) {
      button.Content = "無法開啟";
    }
  }

  // Shows the folder of the user's files (phrases.txt, exclude-phrases.txt, personal.txt) in Explorer.
  private void OnShowFolder(object sender, RoutedEventArgs e) {
    try {
      Directory.CreateDirectory(UserDataFolder());
      Process.Start(new ProcessStartInfo(UserDataFolder()) { UseShellExecute = true });
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception) {
      ShowFolder.Content = "無法開啟";
    }
  }

  // One request to the engine server, run off the UI thread with bounded timeout so a stalled
  // server never freezes the settings window.
  private static Task SendToServer(byte request) {
    return Task.Run(async () => {
      try {
        string sid = WindowsIdentity.GetCurrent().User!.Value;
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(2));
        using var pipe = new NamedPipeClientStream(".", "ProjectKey-" + sid, PipeDirection.InOut, PipeOptions.Asynchronous);
        await pipe.ConnectAsync(1000, cts.Token);
        pipe.ReadMode = PipeTransmissionMode.Message;
        // Protocol.h: kVersion (4), the request, an empty key event, no context. A server of another
        // version drops the message, so this follows kVersion.
        var message = new MemoryStream();
        var writer = new BinaryWriter(message);
        writer.Write(4u);
        writer.Write(request);
        writer.Write((byte)0);
        writer.Write(0u);
        writer.Write((byte)0);
        writer.Write((byte)0);
        writer.Write(0u);
        byte[] bytes = message.ToArray();
        await pipe.WriteAsync(bytes, cts.Token);
        // The reply carries nothing the window needs; read it to complete the request.
        var reply = new byte[4096];
        while (await pipe.ReadAsync(reply, cts.Token) > 0 && !pipe.IsMessageComplete) {
        }
      } catch (Exception ex) when (ex is IOException or TimeoutException or UnauthorizedAccessException or OperationCanceledException) {
      }
    });
  }
}
