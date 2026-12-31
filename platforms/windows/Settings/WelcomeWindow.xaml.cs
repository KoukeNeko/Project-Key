using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.Win32;

namespace ProjectKey.Settings;

// Two-step welcome window: lets users pick their starting direction before enabling and trying Project Key.
public sealed partial class WelcomeWindow : Window {
  internal const string Tip = "0404:{A11BBC41-85CF-449F-96B0-F1C5DBDB2213}{570A6239-8C24-43D1-A2E9-C7C45C7512DA}";
  internal const string AddFailed = "無法加入，請到「設定 > 時間與語言 > 語言與地區」新增鍵盤";
  private const string SettingsKey = @"Software\ProjectKey";
  private static readonly Guid Clsid = new("A11BBC41-85CF-449F-96B0-F1C5DBDB2213");
  private static readonly Guid KeyboardCategory = new("34745C63-B2F0-4784-8B67-5E12C8701A31");
  private readonly DispatcherTimer poll = new() { Interval = TimeSpan.FromMilliseconds(500) };
  private readonly IProfileManager profiles = (IProfileManager)new ProfileManager();

  private static readonly (int First, string[] Layouts)[] Families = [
    (0, ["大千", "倚天", "許氏", "倚天 26 鍵", "IBM"]),
    (5, ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
    (16, ["微軟雙拼", "搜狗雙拼", "小鶴雙拼", "自然碼雙拼", "紫光雙拼", "智能 ABC 雙拼", "拼音加加雙拼", "國標雙拼"]),
  ];

  private int step = -1;
  private int page = 1;
  private bool syncing;
  private bool dirty;

  private bool traditional = true;
  private bool simplified;
  private int japanese;
  private int keyboardLayout;
  private bool boBan;
  private bool digitPicks;
  private bool mixedInput = true;
  private int switchMode;
  private bool vertical;

  public WelcomeWindow() {
    InitializeComponent();
    LoadDirection();
    InterfaceLanguage.Bind(this, InterfacePicker, tr => {
      DirHeading.Text = tr("先選一個最接近的使用方向");
      DirNote.Text = tr("之後隨時可在設定微調");
      P0Title.Text = tr("繁體注音（整句）"); P0Desc.Text = tr("大千鍵盤、上下文選字");
      P1Title.Text = tr("傳統注音（ㄅ半）"); P1Desc.Text = tr("打完聲調逐字選字");
      P2Title.Text = tr("拼音／雙拼"); P2Desc.Text = tr("漢語拼音、數字鍵選字");
      P3Title.Text = tr("中・英・日多語"); P3Desc.Text = tr("繁中整句加日文羅馬字");
      FineTuneHeading.Text = tr("微調選項");
      LangHeading.Text = tr("輸入語言");
      LangTrad.Content = tr("繁體中文");
      LangSimp.Content = tr("簡體中文");
      LangJa.Content = tr("日文");
      MethodCard.Header = tr("中文輸入方式");
      BtnSentence.Content = tr("整句選字");
      BtnBoBan.Content = tr("ㄅ半逐字");
      ChkDigit.Content = tr("數字鍵選字");
      ChkMixed.Content = tr("中英混打");
      SwitchOptCard.Header = tr("切換與候選列");
      BtnHoriz.Content = tr("橫式");
      BtnVert.Content = tr("直式");
      SettingsLink1.Content = tr("設定…");
      ApplyNext.Content = tr("套用並繼續");
      BackBtn.Content = "← " + tr("調整方向");
      AddCard.Header = tr("加入鍵盤");
      Add.Content = tr("加入");
      Added.Text = tr("已加入");
      SwitchCard.Header = tr("切換到 Project Key");
      SwitchCard.Description = tr("按快捷鍵或從選單列切換");
      InUse.Text = tr("使用中");
      Localized5.Text = tr("試打");
      Models.Header = tr("選字模型");
      Localized10.Content = tr("設定…");
      SyncDirectionUI();
      UpdateStepCrumb();
    });
    AppWindow.SetIcon(System.IO.Path.Combine(AppContext.BaseDirectory, "ProjectKey.ico"));
    ExtendsContentIntoTitleBar = true;
    SetTitleBar(TitleBar);
    if (AppWindow.Presenter is OverlappedPresenter presenter) {
      presenter.IsResizable = false;
      presenter.IsMaximizable = false;
    }
    WindowFit.Follow(this, Root, 580);
    poll.Tick += (_, _) => Refresh();
    poll.Start();
    Closed += (_, _) => {
      poll.Stop();
      WhatsNewWindow.RecordCurrentVersion();
    };
    SyncDirectionUI();
    Refresh();
    MainWindow.Start(() => MainWindow.CheckForReleases(MainWindow.ModelsReleases(Models), download: true));
  }

  private static int ReadReg(string name, int fallback) {
    using RegistryKey? key = Registry.CurrentUser.OpenSubKey(SettingsKey);
    return key?.GetValue(name) is int value ? value : fallback;
  }

  private static void WriteReg(string name, int value) {
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(SettingsKey);
    key.SetValue(name, value, RegistryValueKind.DWord);
  }

  private void LoadDirection() {
    traditional = ReadReg("TraditionalChinese", 1) != 0;
    simplified = ReadReg("Simplified", 0) != 0;
    japanese = ReadReg("Japanese", 0);
    if (!traditional && !simplified && japanese == 0) traditional = true;
    keyboardLayout = ReadReg("KeyboardLayout", 0);
    boBan = ReadReg("BoBan", 0) != 0;
    digitPicks = ReadReg("DigitPicks", 0) != 0;
    mixedInput = ReadReg("MixedInput", 1) != 0;
    bool shift = ReadReg("ShiftToggle", 1) != 0;
    bool caps = ReadReg("CapsLockToggle", 0) != 0;
    switchMode = shift && caps ? 2 : (caps && !shift ? 1 : 0);
    vertical = ReadReg("Vertical", 0) != 0;
  }

  private void SaveDirection() {
    if (!dirty) return;
    WriteReg("TraditionalChinese", traditional ? 1 : 0);
    WriteReg("Simplified", simplified ? 1 : 0);
    WriteReg("Japanese", japanese);
    WriteReg("KeyboardLayout", keyboardLayout);
    if (simplified && !traditional) WriteReg("SimplifiedKeyboardLayout", -1);
    bool isZh = keyboardLayout < 5;
    WriteReg("BoBan", isZh && boBan ? 1 : 0);
    WriteReg("DigitPicks", !isZh && digitPicks ? 1 : 0);
    WriteReg("MixedInput", mixedInput ? 1 : 0);
    WriteReg("ShiftToggle", switchMode != 1 ? 1 : 0);
    WriteReg("CapsLockToggle", switchMode != 0 ? 1 : 0);
    WriteReg("Vertical", vertical ? 1 : 0);
    dirty = false;
  }

  private int MatchPreset() {
    if (traditional && !simplified && japanese == 0 && keyboardLayout == 0 && !boBan && mixedInput) return 0;
    if (traditional && !simplified && japanese == 0 && keyboardLayout == 0 && boBan) return 1;
    if (!traditional && simplified && japanese == 0 && keyboardLayout == 5 && !boBan && digitPicks && mixedInput) return 2;
    if (traditional && !simplified && japanese == 1 && keyboardLayout == 0 && !boBan && mixedInput) return 3;
    return -1;
  }

  private int FamilyIndex() => keyboardLayout < 5 ? 0 : (keyboardLayout < 16 ? 1 : 2);

  private void UpdateStepCrumb() {
    StepCrumb.Text = page == 1
      ? $"1 {InterfaceLanguage.Text("使用方向")}  ›  2 {InterfaceLanguage.Text("啟用與試打")}"
      : $"✓ {InterfaceLanguage.Text("使用方向")}  ›  2 {InterfaceLanguage.Text("啟用與試打")}";
  }

  private void SyncDirectionUI() {
    syncing = true;
    int preset = MatchPreset();
    Preset0.IsChecked = preset == 0;
    Preset1.IsChecked = preset == 1;
    Preset2.IsChecked = preset == 2;
    Preset3.IsChecked = preset == 3;

    LangTrad.IsChecked = traditional;
    LangSimp.IsChecked = simplified;
    LangJa.IsChecked = japanese > 0;
    JaMode.Visibility = japanese > 0 ? Visibility.Visible : Visibility.Collapsed;
    if (japanese > 0) JaMode.SelectedIndex = Math.Clamp(japanese - 1, 0, 2);

    bool hasCh = traditional || simplified;
    MethodCard.Visibility = hasCh ? Visibility.Visible : Visibility.Collapsed;
    StyleCard.Visibility = hasCh ? Visibility.Visible : Visibility.Collapsed;
    if (hasCh) {
      int fam = FamilyIndex();
      FamilyCombo.SelectedIndex = fam;
      string[] layouts = Families[fam].Layouts;
      LayoutCombo.Items.Clear();
      foreach (string name in layouts) LayoutCombo.Items.Add(InterfaceLanguage.Text(name));
      LayoutCombo.SelectedIndex = Math.Clamp(keyboardLayout - Families[fam].First, 0, layouts.Length - 1);

      bool isZh = fam == 0;
      StyleCard.Header = InterfaceLanguage.Text(isZh ? "注音手感" : "拼音手感");
      ZhuyinModeBox.Visibility = isZh ? Visibility.Visible : Visibility.Collapsed;
      ChkDigit.Visibility = isZh ? Visibility.Collapsed : Visibility.Visible;
      BtnSentence.IsChecked = !boBan;
      BtnBoBan.IsChecked = boBan;
      ChkDigit.IsChecked = digitPicks;
      bool mixedDisabled = isZh && boBan;
      StyleCard.Description = mixedDisabled ? "" : InterfaceLanguage.Text("習慣手動切換中英時，可關閉「中英混打」");
      ChkMixed.IsEnabled = !mixedDisabled;
      ChkMixed.IsChecked = !mixedDisabled && mixedInput;
    }

    SwitchKeyCombo.SelectedIndex = switchMode;
    BtnHoriz.IsChecked = !vertical;
    BtnVert.IsChecked = vertical;
    RebuildHints();
    syncing = false;
  }

  private void RebuildHints() {
    Hints.Children.Clear();
    bool hasCh = traditional || simplified;
    bool isZh = keyboardLayout < 5;
    string switchKey = switchMode == 1 ? "Caps Lock" : "Shift";
    string switchLabel = (hasCh && japanese > 0) ? InterfaceLanguage.Text("切換 中／英／日") : InterfaceLanguage.Text("切換語言");
    var list = new List<(string Key, string Label)>();
    if (!hasCh && japanese > 0) {
      list.Add(("Space", InterfaceLanguage.Text("轉換／選字")));
      list.Add(("Enter", InterfaceLanguage.Text("送出")));
      list.Add((switchKey, switchLabel));
    } else if (isZh && boBan) {
      list.Add(("↑↓", InterfaceLanguage.Text("選字")));
      list.Add(("Space", InterfaceLanguage.Text("翻頁")));
      list.Add(("Enter", InterfaceLanguage.Text("送出")));
      list.Add((switchKey, switchLabel));
    } else if (!isZh) {
      if (digitPicks) {
        list.Add(("1–9", InterfaceLanguage.Text("選字")));
        list.Add(("Space", InterfaceLanguage.Text("確認詞彙")));
        list.Add(("Enter", InterfaceLanguage.Text("送出")));
        list.Add((switchKey, switchLabel));
      } else {
        list.Add(("↓", InterfaceLanguage.Text("選字")));
        list.Add(("Space", InterfaceLanguage.Text("送出整句")));
        list.Add((switchKey, switchLabel));
      }
    } else {
      list.Add(("Space", InterfaceLanguage.Text("選字")));
      list.Add(("Enter", InterfaceLanguage.Text("送出")));
      list.Add((switchKey, switchLabel));
    }
    foreach (var (key, label) in list) {
      var item = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
      item.Children.Add(new Border {
        Style = (Style)Application.Current.Resources["Keycap"],
        Child = new TextBlock { FontSize = 12, Text = key },
      });
      item.Children.Add(new TextBlock {
        VerticalAlignment = VerticalAlignment.Center,
        FontSize = 12,
        Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        Text = label,
      });
      Hints.Children.Add(item);
    }

    var langs = new List<string>();
    if (traditional) langs.Add(InterfaceLanguage.Text("繁體中文"));
    if (simplified) langs.Add(InterfaceLanguage.Text("簡體中文"));
    if (japanese > 0) {
      string mode = japanese == 2 ? InterfaceLanguage.Text("注音") : (japanese == 3 ? "JIS かな" : InterfaceLanguage.Text("羅馬字"));
      langs.Add($"{InterfaceLanguage.Text("日文")} ({mode})");
    }
    var parts = new List<string> { string.Join(" + ", langs) };
    if (hasCh) {
      int fam = FamilyIndex();
      string layoutName = Families[fam].Layouts[Math.Clamp(keyboardLayout - Families[fam].First, 0, Families[fam].Layouts.Length - 1)];
      parts.Add(InterfaceLanguage.Text(layoutName));
      if (isZh) parts.Add(InterfaceLanguage.Text(boBan ? "ㄅ半逐字" : "整句選字"));
      else if (digitPicks) parts.Add(InterfaceLanguage.Text("數字鍵選字"));
    }
    parts.Add(InterfaceLanguage.Text(vertical ? "直式" : "橫式"));
    SummaryText.Text = string.Join(" · ", parts);
  }

  private void OnPresetClick(object sender, RoutedEventArgs e) {
    if (syncing || sender is not ToggleButton btn) return;
    int id = int.Parse((string)btn.Tag);
    GuardText.Text = "";
    switch (id) {
      case 0: traditional = true; simplified = false; japanese = 0; keyboardLayout = 0; boBan = false; digitPicks = false; mixedInput = true; break;
      case 1: traditional = true; simplified = false; japanese = 0; keyboardLayout = 0; boBan = true; digitPicks = false; mixedInput = false; break;
      case 2: traditional = false; simplified = true; japanese = 0; keyboardLayout = 5; boBan = false; digitPicks = true; mixedInput = true; break;
      case 3: traditional = true; simplified = false; japanese = 1; keyboardLayout = 0; boBan = false; digitPicks = false; mixedInput = true; break;
    }
    dirty = true;
    SyncDirectionUI();
  }

  private void OnLangClick(object sender, RoutedEventArgs e) {
    if (syncing) return;
    bool nextTrad = LangTrad.IsChecked == true;
    bool nextSimp = LangSimp.IsChecked == true;
    bool nextJa = LangJa.IsChecked == true;
    if (!nextTrad && !nextSimp && !nextJa) {
      GuardText.Text = InterfaceLanguage.Text("至少保留一種輸入語言");
      SyncDirectionUI();
      return;
    }
    GuardText.Text = "";
    traditional = nextTrad;
    simplified = nextSimp;
    if (nextJa && japanese == 0) japanese = 1;
    if (!nextJa) japanese = 0;
    dirty = true;
    SyncDirectionUI();
  }

  private void OnFamilyChanged(object sender, SelectionChangedEventArgs e) {
    if (syncing || FamilyCombo.SelectedIndex < 0) return;
    keyboardLayout = Families[FamilyCombo.SelectedIndex].First;
    if (FamilyCombo.SelectedIndex != 0) boBan = false;
    dirty = true;
    SyncDirectionUI();
  }

  private void OnDirectionChanged(object sender, SelectionChangedEventArgs e) {
    if (syncing) return;
    if (sender == JaMode && japanese > 0 && JaMode.SelectedIndex >= 0) japanese = JaMode.SelectedIndex + 1;
    if (sender == LayoutCombo && LayoutCombo.SelectedIndex >= 0) keyboardLayout = Families[FamilyIndex()].First + LayoutCombo.SelectedIndex;
    if (sender == SwitchKeyCombo && SwitchKeyCombo.SelectedIndex >= 0) switchMode = SwitchKeyCombo.SelectedIndex;
    dirty = true;
    SyncDirectionUI();
  }

  private void OnBoBanClick(object sender, RoutedEventArgs e) {
    if (syncing || sender is not ToggleButton btn) return;
    boBan = (string)btn.Tag == "1";
    dirty = true;
    SyncDirectionUI();
  }

  private void OnDirectionCheck(object sender, RoutedEventArgs e) {
    if (syncing) return;
    digitPicks = ChkDigit.IsChecked == true;
    mixedInput = ChkMixed.IsChecked == true;
    dirty = true;
    SyncDirectionUI();
  }

  private void OnOriClick(object sender, RoutedEventArgs e) {
    if (syncing || sender is not ToggleButton btn) return;
    vertical = (string)btn.Tag == "1";
    dirty = true;
    SyncDirectionUI();
  }

  private void OnNext(object sender, RoutedEventArgs e) {
    SaveDirection();
    page = 2;
    Step1Panel.Visibility = Visibility.Collapsed;
    Step2Panel.Visibility = Visibility.Visible;
    UpdateStepCrumb();
    RebuildHints();
    if (step == 2) Try.Focus(FocusState.Programmatic);
  }

  private void OnBack(object sender, RoutedEventArgs e) {
    page = 1;
    Step2Panel.Visibility = Visibility.Collapsed;
    Step1Panel.Visibility = Visibility.Visible;
    UpdateStepCrumb();
  }

  public static bool IsAdded() {
    using RegistryKey? languages = Registry.CurrentUser.OpenSubKey(@"Control Panel\International\User Profile");
    if (languages == null) return false;
    foreach (string language in languages.GetSubKeyNames()) {
      using RegistryKey? keyboards = languages.OpenSubKey(language);
      if (keyboards?.GetValueNames().Any(name => string.Equals(name, Tip, StringComparison.OrdinalIgnoreCase)) == true) return true;
    }
    return false;
  }

  private bool IsInUse() {
    Guid keyboard = KeyboardCategory;
    return profiles.GetActiveProfile(ref keyboard, out Profile profile) == 0 && profile.Clsid == Clsid;
  }

  private void Refresh() {
    bool added = IsAdded(), tried = Try.Text.Length > 0;
    int now = !added ? 0 : !tried && !IsInUse() ? 1 : !tried ? 2 : 3;
    if (now == step) return;
    step = now;
    Add.Visibility = step == 0 ? Visibility.Visible : Visibility.Collapsed;
    Added.Visibility = step == 0 ? Visibility.Collapsed : Visibility.Visible;
    Shortcut.Visibility = step <= 1 ? Visibility.Visible : Visibility.Collapsed;
    InUse.Visibility = step <= 1 ? Visibility.Collapsed : Visibility.Visible;
    SwitchCard.IsEnabled = step >= 1;
    AddCard.HeaderIcon = Mark(0);
    SwitchCard.HeaderIcon = Mark(1);
    FontIcon mark = Mark(2);
    TryMark.Glyph = mark.Glyph;
    TryMark.Foreground = mark.Foreground;
    Hints.Opacity = Try.Opacity = step >= 2 ? 1 : (step == 1 ? 0.8 : 0.5);
    Try.IsEnabled = step >= 1;
    Done.Content = InterfaceLanguage.Text(step >= 2 ? "完成" : "稍後再試");
    Done.Style = step >= 2 ? (Style)Application.Current.Resources["AccentButtonStyle"] : null;
    if (step == 2 && page == 2) Try.Focus(FocusState.Programmatic);
  }

  private FontIcon Mark(int row) {
    string brush = step > row ? "SystemFillColorSuccessBrush" : step == row ? "AccentFillColorDefaultBrush" : "TextFillColorTertiaryBrush";
    return new FontIcon {
      Glyph = step > row ? "\uEC61" : step == row ? "\uECCB" : "\uECCA",
      Foreground = (Brush)Application.Current.Resources[brush],
    };
  }

  private void OnAdd(object sender, RoutedEventArgs e) {
    if (!InstallLayoutOrTip(Tip, 0)) AddCard.Description = InterfaceLanguage.Text(AddFailed);
    Refresh();
  }

  private void OnTyped(object sender, TextChangedEventArgs e) => Refresh();
  private void OnSettings(object sender, RoutedEventArgs e) => new MainWindow().Activate();
  private void OnDone(object sender, RoutedEventArgs e) => Close();

  [DllImport("input.dll", CharSet = CharSet.Unicode)]
  internal static extern bool InstallLayoutOrTip(string profile, uint flags);

  [StructLayout(LayoutKind.Sequential)]
  private struct Profile {
    public uint ProfileType;
    public ushort LangId;
    public Guid Clsid;
    public Guid GuidProfile;
    public Guid CategoryId;
    public IntPtr HklSubstitute;
    public uint Caps;
    public IntPtr Hkl;
    public uint Flags;
  }

  [ComImport, Guid("33C53A50-F456-4884-B049-85FD643ECFED")]
  private class ProfileManager { }

  [ComImport, Guid("71C6E74C-0F28-11D8-A82A-00065B84435C"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  private interface IProfileManager {
    void ActivateProfile();
    void DeactivateProfile();
    void GetProfile();
    void EnumProfiles();
    void ReleaseInputProcessor();
    void RegisterProfile();
    void UnregisterProfile();
    [PreserveSig] int GetActiveProfile(ref Guid category, out Profile profile);
  }
}
