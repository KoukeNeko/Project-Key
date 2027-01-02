using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.Win32;

namespace ProjectKey.Settings;

// Edits the settings the engine server reads: DWORDs under
// HKCU\Software\ProjectKey, named and defaulted as in core/engine/common/Settings.cpp (tools/settings-rules.py --check).
// Changes are written at once, as on macOS; there is no Apply button.
public sealed partial class MainWindow : Window {
  private const string Key = @"Software\ProjectKey";
  private readonly List<Action> languageRefresh = new();
  private const double Width = 940;

  public MainWindow() {
    InitializeComponent();
    ListSettings();
    OpenRequestedEditor();
    InterfaceLanguage.Bind(this, InterfacePicker, ShowLanguage);
    LoadContributors();
    AppWindow.SetIcon(System.IO.Path.Combine(AppContext.BaseDirectory, "ProjectKey.ico"));
    ExtendsContentIntoTitleBar = true;
    SetTitleBar(TitleBar);
    if (AppWindow.Presenter is OverlappedPresenter presenter) {
      presenter.IsResizable = false;
      presenter.IsMaximizable = false;
    }

    BindSettings();
    // The text service's version (ProjectKey.rc); build.ps1 puts this app in Settings\ beside it.
    Version.Text = FileVersionInfo.GetVersionInfo(Path.Combine(AppContext.BaseDirectory, "..", "ProjectKey.dll")).ProductVersion ?? "";
    Start(() => CheckForReleases(ModelsReleases(Models)));
    InitThirdPartyModels();
#if ADVANCED_MODEL
    BindSpeech();
#endif
    PopulateReleaseHistory(Changelog.Bundled());
    Start(CheckForUpdate);

    Activated += (_, args) => {
      if (args.WindowActivationState == WindowActivationState.Deactivated) StopKeyRecording();
    };
    Closed += (_, _) => StopKeyRecording();
    WindowFit.Follow(this, Root, Width, fitWorkArea: true);
  }

  // Started with --edit-phrases or --edit-excluded: that word list, once the window can hold its dialog.
  private void OpenRequestedEditor() {
    var command = Environment.GetCommandLineArgs();
    bool phrases = command.Contains("--edit-phrases");
    if (!phrases && !command.Contains("--edit-excluded")) return;
    void Open(object sender, RoutedEventArgs e) {
      Root.Loaded -= Open;
      Pages.SelectedItem = Localized12;
      if (phrases) OnEditPhrases(sender, e);
      else OnEditExcluded(sender, e);
    }
    Root.Loaded += Open;
  }

  // Each control to its setting.
  private void BindSettings() {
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
    BindCompositionLimit();
    Bind(ShuangpinKeys, "ShuangpinKeys");
    Bind(BoBan, "BoBan", false);
    Bind(OmitTones, "OmitTones", false);
    Bind(Abbreviated, "Abbreviated", false);
    Bind(FuzzySounds, "FuzzySounds", false);
    BindEmojiList();
    BindSelectionKeys();
    Bind(KeypadPicks, "KeypadPicks", false);
    Bind(SpaceAction, "SpaceAction", 0);
    Bind(ReturnAction, "ReturnAction", 0);
    Bind(AddWordCursor, "AddWordCursor", 0);
    Bind(RememberChoices, "RememberChoices");
    BindSnippets();
    Bind(EnglishMode, "EnglishMode");
    Bind(CapsLockToggle, "CapsLockToggle", false);
    Bind(ShiftToggle, "ShiftToggle");
    Bind(ShiftSide, "ShiftSide", 0);
    Bind(FullWidthToggle, "FullWidthToggle", false);
    Bind(ControlPunctuation, "ControlPunctuation", 1);
    Bind(HalfWidthPunctuation, "HalfWidthPunctuation", 0);
    BindWidthMarks();
    Bind(BackslashKey, "BackslashKey", false);
    Bind(SymbolKeyboard, "SymbolKeyboard", false);
    Bind(ModePerApp, "ModePerApp", false);
    BindGameMode();
    Bind(ShowModeOnFocus, "ShowModeOnFocus", true);
    Bind(ShowWidthFill, "ShowWidthFill", false);
    Bind(ShowModeBadge, "ShowModeBadge", true);
    Bind(Cangjie, "Cangjie", 0);
    Bind(Japanese, "Japanese", 0);
    Bind(JapanesePrivate, "JapanesePrivate", false);
    Bind(JapaneseTraditional, "JapaneseTraditional", false);
    Bind(EnglishToZhuyin, "EnglishToZhuyin");
    Bind(ZhuyinToEnglish, "ZhuyinToEnglish");
    Bind(EnglishPhraseFirst, "EnglishPhraseFirst", false);
    Bind(MixedInput, "MixedInput", true);
    Bind(ZhuyinKeys, "ZhuyinKeys", false);
    Bind(ZhuyinReconversion, "ZhuyinReconversion", false);
    Bind(CjkSpacing, "CjkSpacing", false);
    Bind(TabSwitchesMode, "TabSwitchesMode");
    Bind(Dictation, "Dictation", false);
    BindOcr();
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
    Bind(ProofPreview, "ProofPreview", 2);
    Bind(ChoosingProof, "ChoosingProof", 2);
    Bind(InputWindow, "InputWindow", false);
    Bind(InputWindowScale, "InputWindowScale", 100, [80, 100, 120, 150, 175, 200]);
    Bind(CandidatePosition, "CandidatePosition", 0);
    Bind(TypingCandidates, "TypingCandidates", true);
    Bind(Vertical, "Vertical", 0);
    Bind(GridColumns, "GridColumns", 0);
    Bind(RowWidth, "RowWidth", 0);
    BindLayout(InputMethod, KeyboardLayout, "KeyboardLayout", 0, InputMethods);
    BindLayout(SimplifiedInputMethod, SimplifiedKeyboardLayout, "SimplifiedKeyboardLayout", -1,
               [new("與繁體相同", "", -1, ["與繁體相同"]), .. InputMethods]);
    FollowAvailability();
  }

  private void BindCompositionLimit() {
    // Keep custom limits set in the registry before the picker was available.
    int[] limits = [0, 2, 4, 8, 16, 32];
    int savedLimit = Read("CompositionLimit", 0);
    if (savedLimit > 0 && !limits.Contains(savedLimit)) limits = [.. limits.Append(savedLimit).OrderBy(n => n)];
    foreach (int limit in limits) {
      string source = limit == 0 ? "不限" : $"{limit} 個音節";
      var item = new ComboBoxItem { Content = InterfaceLanguage.Text(source) };
      CompositionLimit.Items.Add(item);
      AddOptions(CompositionLimitCard, [source]);
      languageRefresh.Add(() => item.Content = InterfaceLanguage.Text(source));
    }
    Bind(CompositionLimit, "CompositionLimit", 0, limits);
  }

  private void BindEmojiList() {
    Bind(EmojiList, "EmojiList", false);
    void UpdateEmojiUi() {
      EmojiKeyCard.IsEnabled = EmojiList.IsOn;
      int emojiVk = Read("EmojiKey", DefaultEmojiVk);
      if (emojiVk == 0) emojiVk = DefaultEmojiVk;
      int emojiMods = Read("EmojiModifiers", DefaultEmojiMods) & (ModControl | ModAlt | ModShift);
      EmojiListCard.Description = (emojiVk == DefaultEmojiVk && emojiMods == DefaultEmojiMods)
          ? InterfaceLanguage.Text("按 ~ 開啟。停用此功能時，按 ~ 直接輸入～。")
          : InterfaceLanguage.Text("按 %s 開啟。按 ~ 直接輸入～。").Replace("%s", FormatHotkey(emojiVk, emojiMods));
    }
    EmojiList.Toggled += (_, _) => UpdateEmojiUi();
    BindHotkey(EmojiKeyButton, "EmojiKey", "EmojiModifiers", DefaultEmojiVk, DefaultEmojiMods,
               allowLoneModifier: false, onChanged: UpdateEmojiUi);
    UpdateEmojiUi();
  }

  private void BindSelectionKeys() {
    Bind(SelectionKeys, "SelectionKeys", 0);
    void ShowCustomKeys() => CustomSelectionKeysCard.Visibility = SelectionKeys.SelectedIndex == 3 ? Visibility.Visible : Visibility.Collapsed;
    SelectionKeys.SelectionChanged += (_, _) => ShowCustomKeys();
    ShowCustomKeys();
    using (RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key)) CustomSelectionKeys.Text = key?.GetValue("CustomSelectionKeys") as string ?? "";
    // Saved once they can pick; until then the card says what is wrong.
    CustomSelectionKeys.TextChanged += (_, _) => {
      string keys = CustomSelectionKeys.Text;
      string? error = keys.Length == 0 ? null : SelectionKeysError(keys);
      if (error is null) CustomSelectionKeysCard.ClearValue(CommunityToolkit.WinUI.Controls.SettingsCard.DescriptionProperty);
      else CustomSelectionKeysCard.Description = new TextBlock { Text = error, Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"] };
      if (keys.Length == 0 || error is not null) return;
      using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
      key.SetValue("CustomSelectionKeys", keys, RegistryValueKind.String);
    };
    showDefaults.Add(() => CustomSelectionKeys.Text = "");
  }

  // What is wrong with 自訂選字鍵, null when they can pick: the engine's check (Settings/SelectionKeys.cpp).
  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? SelectionKeysError([MarshalAs(UnmanagedType.LPUTF8Str)] string keys);

  // Which settings the others leave without effect.
  private void UpdateAvailability() {
    bool traditionalZhuyin = InputMethod.SelectedIndex == 0;
    bool simplifiedZhuyin = SimplifiedInputMethod.SelectedIndex == 0 ? traditionalZhuyin : SimplifiedInputMethod.SelectedIndex == 1;
    bool japaneseOn = Japanese.SelectedIndex > 0, cangjieOn = Cangjie.SelectedIndex > 0;
    bool traditional = TraditionalChinese.IsOn, simplified = Simplified.IsOn;
    bool englishMode = EnglishMode.IsOn, fullWidthToggle = FullWidthToggle.IsOn;
    bool boBan = BoBan.IsOn, abbreviated = Abbreviated.IsOn, omitTones = OmitTones.IsOn, mixedInput = MixedInput.IsOn;
    bool typingCandidates = TypingCandidates.IsOn;
    bool microsoftPunctuation = ControlPunctuation.SelectedIndex == 2;
    // Generated by tools/settings-rules.py
    bool chinese = traditional || simplified;
    bool onlyTraditional = traditional && !simplified && !japaneseOn;
    bool onlySimplified = simplified && !traditional && !japaneseOn;
    bool canSwitchScript = traditional && simplified;
    bool canShift = englishMode || (chinese && (japaneseOn || cangjieOn));
    bool canRemember = canShift || fullWidthToggle || canSwitchScript;
    bool hasZhuyin = (traditional && traditionalZhuyin) || (simplified && simplifiedZhuyin);
    bool hasPinyin = (traditional && !traditionalZhuyin) || (simplified && !simplifiedZhuyin);
    bool canSetPunctuationWidth = chinese && (!microsoftPunctuation || hasPinyin || cangjieOn);
    bool zhuyinSentence = hasZhuyin && !boBan;
    bool canOmitTones = zhuyinSentence && !abbreviated;
    bool chineseSentence = hasPinyin || zhuyinSentence;
    bool mixedInputActive = chineseSentence && mixedInput;
    bool canShowZhuyinKeys = zhuyinSentence && mixedInput && !abbreviated && !omitTones;
    bool canZhuyinToEnglish = !mixedInputActive;
    bool doubtfulInput = zhuyinSentence || japaneseOn;
    bool sentenceInput = chineseSentence || japaneseOn;
    bool canPickByKeypad = (sentenceInput && typingCandidates) || (chinese && cangjieOn);
    bool returnActs = sentenceInput || (chinese && cangjieOn);
    // End generated rules
    TraditionalChinese.IsEnabled = !onlyTraditional;
    Simplified.IsEnabled = !onlySimplified;
    // Keep the last language on, but allow switching between Japanese layouts.
    if (Japanese.Items.Count > 0 && Japanese.ContainerFromIndex(0) is ComboBoxItem off) off.IsEnabled = chinese;
    ShiftToggleCard.IsEnabled = canShift;
    ShiftSideCard.IsEnabled = canShift && ShiftToggle.IsOn;
    HalfWidthPunctuationCard.IsEnabled = HalfWidthMarksCard.IsEnabled = BackslashKeyCard.IsEnabled = canSetPunctuationWidth;
    CjkSpacingCard.IsEnabled = CangjieCard.IsEnabled = chinese;
    SymbolKeyboardEditCard.IsEnabled = SymbolKeyboard.IsOn;
    ZhuyinReconversionCard.IsEnabled = chinese;
    JapanesePrivateCard.Visibility = JapaneseTraditionalCard.Visibility = japaneseOn ? Visibility.Visible : Visibility.Collapsed;
    CapsLockToggleCard.Visibility = englishMode ? Visibility.Visible : Visibility.Collapsed;
    EnglishToZhuyinCard.IsEnabled = englishMode;
    Localized104.IsEnabled = canZhuyinToEnglish;
    Localized104.Description = InterfaceLanguage.Text(
        mixedInputActive ? "已開啟中英混打，中文模式會直接輸入英文；關閉後可調整此項目"
                         : "中文或日文（羅馬字）模式打的 hello 按 Tab 成英文，注音也列入候選");
    Selectors.Visibility = traditional ? Visibility.Visible : Visibility.Collapsed;
    SimplifiedSelectors.Visibility = simplified ? Visibility.Visible : Visibility.Collapsed;
    SimplifiedToggleCard.IsEnabled = canSwitchScript;
    SimplifiedKeyCard.IsEnabled = SimplifiedToggleCard.IsEnabled && SimplifiedToggle.IsOn;
    ModePerAppCard.IsEnabled = canRemember;
    ShowWidthFillCard.IsEnabled = fullWidthToggle && ShowModeBadge.IsOn;
    BadgeColorCard.IsEnabled = ShowModeOnFocusCard.IsEnabled = ShowModeBadge.IsOn;
    DictationKeyCard.IsEnabled = MicrophoneCard.IsEnabled = Dictation.IsOn;
    OcrActionCard.IsEnabled = OcrKeepLineBreaksCard.IsEnabled =
        OcrQrCodeCard.IsEnabled = OcrEngineCard.IsEnabled = Ocr.IsOn;
    TextSnippetsInEnglishCard.IsEnabled = TextSnippets.IsOn;
    FuzzySoundsCard.IsEnabled = chinese;
    EnglishPhraseFirstCard.Visibility = (ZhuyinToEnglish.IsOn || mixedInputActive) ? Visibility.Visible : Visibility.Collapsed;
    TabSwitchesModeCard.IsEnabled = EnglishMode.IsOn && (ZhuyinToEnglish.IsOn || mixedInputActive || EnglishToZhuyin.IsOn);
    DigitPicksCard.IsEnabled = hasPinyin && typingCandidates;
    CompositionLimitCard.IsEnabled = ShuangpinKeysCard.IsEnabled = hasPinyin;
    BoBanCard.IsEnabled = hasZhuyin;
    OmitTonesCard.IsEnabled = canOmitTones;
    AbbreviatedCard.IsEnabled = MixedInputCard.IsEnabled = chineseSentence;
    ZhuyinKeysCard.IsEnabled = canShowZhuyinKeys;
    SpaceActionCard.IsEnabled = zhuyinSentence;
    CandidatePositionCard.IsEnabled = AddWordCursorCard.IsEnabled = TypingCandidatesCard.IsEnabled = sentenceInput;
    KeypadPicksCard.IsEnabled = canPickByKeypad;
    ReturnActionCard.IsEnabled = returnActs;
    NextDoubtfulCard.IsEnabled = doubtfulInput;
    ProofPreviewCard.IsEnabled = ChoosingProofCard.IsEnabled = doubtfulInput && !InputWindow.IsOn;
    InputWindowScaleCard.IsEnabled = InputWindow.IsOn;
    RowWidthCard.IsEnabled = Vertical.SelectedIndex == 0;
  }

  private void FollowAvailability() {
    foreach (var toggle in new[] { TraditionalChinese, Simplified, SimplifiedToggle, ShiftToggle, EnglishMode, BoBan, Abbreviated, OmitTones, MixedInput, FullWidthToggle,
                                 SymbolKeyboard, Dictation, Ocr, TextSnippets, TypingCandidates, InputWindow, ZhuyinToEnglish, EnglishToZhuyin, ShowModeBadge })
      toggle.Toggled += (_, _) => UpdateAvailability();
    foreach (var box in new[] { Cangjie, Japanese, InputMethod, SimplifiedInputMethod, Vertical, ControlPunctuation })
      box.SelectionChanged += (_, _) => UpdateAvailability();
    Japanese.DropDownOpened += (_, _) => UpdateAvailability();
    languageRefresh.Add(UpdateAvailability);
    UpdateAvailability();
  }

  private void BindOcr() {
    Bind(Ocr, "Ocr", false);
    Bind(OcrAction, "OcrAction", 0);
    Bind(OcrKeepLineBreaks, "OcrKeepLineBreaks", true);
    Bind(OcrQrCode, "OcrQrCode", true);
    Bind(OcrEngine, "OcrEngine", 0);
    Bind(SelectionModel, "SelectionModel", 0);
    SelectionModel.SelectionChanged += (_, _) => {
      if (!restoring) _ = SendToServer(11);  // Protocol.h: Request::kReloadModels
    };
    Ocr.Toggled += (_, _) => {
      if (!restoring) SendToServer(32);  // Protocol.h: Request::kReloadOcr
    };
    OcrEngine.SelectionChanged += (_, _) => {
      if (!restoring) SendToServer(32);
    };
    Action resetOcrKey = BindHotkey(OcrKeyButton, "OcrKey", "OcrModifiers", DefaultOcrVk, DefaultOcrMods,
                                    allowLoneModifier: false, onChanged: () => { if (!restoring) SendToServer(32); },
                                    allowGlobalKeys: true);
    OcrKeyResetButton.Click += (_, _) => resetOcrKey();
    Start(() => CheckForReleases(AddOnReleases(OcrModelCard, OcrModel)));
  }

#if ADVANCED_MODEL
  private void BindSpeech() {
    VoiceItem.Visibility = Visibility.Visible;
    Dictation.Toggled += (_, _) => {
      if (!restoring) SendToServer(29);  // Protocol.h: Request::kReloadSpeech syncs dictation on/off
    };
    BindHotkey(DictationKeyButton, "DictationKey", "DictationModifiers", DefaultDictationVk, 0,
               allowLoneModifier: true);
    // An older fixed model remains the default for all three languages until reset.
    int legacy = Math.Clamp(Read("SpeechModel", 2), 0, 2);
    Bind(AutomaticSpeech, "AutomaticSpeech", legacy == 2);
    Bind(SpeechChinese, "SpeechChinese", legacy == 2 ? 0 : legacy);
    Bind(SpeechEnglish, "SpeechEnglish", legacy == 2 ? 1 : legacy);
    Bind(SpeechJapanese, "SpeechJapanese", legacy == 2 ? 1 : legacy);
    void UpdateSpeechChoices() {
      // With one downloaded every mode uses it (ResolveSpeechModel), so there is a choice only with both.
      var both = AddOnVersion(BlackBearModel) != "" && AddOnVersion(QwenModel) != "" ? Visibility.Visible : Visibility.Collapsed;
      AutomaticSpeechCard.Visibility = SpeechChineseCard.Visibility = SpeechEnglishCard.Visibility = SpeechJapaneseCard.Visibility = both;
      SpeechChineseCard.IsEnabled = SpeechEnglishCard.IsEnabled = SpeechJapaneseCard.IsEnabled = !AutomaticSpeech.IsOn;
    }
    UpdateSpeechChoices();
    AddOnShown = UpdateSpeechChoices;
    AutomaticSpeech.Toggled += (_, _) => {
      UpdateSpeechChoices();
      if (!restoring) SendToServer(29);
    };
    foreach (var box in new[] { SpeechChinese, SpeechEnglish, SpeechJapanese })
      box.SelectionChanged += (_, _) => { if (!restoring && !AutomaticSpeech.IsOn) SendToServer(29); };
    showDefaults.Add(() => {
      AutomaticSpeech.IsOn = true;
      SpeechChinese.SelectedIndex = 0;
      SpeechEnglish.SelectedIndex = SpeechJapanese.SelectedIndex = 1;
    });
    Start(() => CheckForReleases(AddOnReleases(BlackBearSpeech, BlackBearModel)));
    Start(() => CheckForReleases(AddOnReleases(QwenSpeech, QwenModel)));
    Start(ListMicrophones);
    showDefaults.Add(() => MicrophoneChoice.SelectedIndex = 0);
  }
#endif

  // 麥克風: 跟隨系統, saved as no value, then the microphones by the name the server opens them by
  // (their endpoints' friendly names, core/engine/speech/Microphone.h), and the saved one while it is
  // unplugged.
  private async Task ListMicrophones() {
    string saved;
    using (RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key)) saved = key?.GetValue("Microphone") as string ?? "";
    var names = new List<string>();
    try {
      var devices = await Windows.Devices.Enumeration.DeviceInformation.FindAllAsync(Windows.Media.Devices.MediaDevice.GetAudioCaptureSelector());
      names.AddRange(devices.Select(device => device.Name));
    } catch (COMException ex) {
      Debug.WriteLine($"cannot list the microphones: {ex.Message}");  // 跟隨系統 alone, which still records
    }
    if (saved != "" && !names.Contains(saved)) names.Add(saved);
    var system = new ComboBoxItem { Content = InterfaceLanguage.Text("跟隨系統") };
    languageRefresh.Add(() => system.Content = InterfaceLanguage.Text("跟隨系統"));
    MicrophoneChoice.Items.Add(system);
    foreach (string name in names) MicrophoneChoice.Items.Add(name);
    AddOptions(MicrophoneCard, names.Prepend("跟隨系統"));
    ShowFound();
    MicrophoneChoice.SelectedIndex = names.IndexOf(saved) + 1;  // 跟隨系統 when nothing is saved
    MicrophoneChoice.SelectionChanged += (_, _) => {
      if (restoring || MicrophoneChoice.SelectedIndex < 0) return;
      using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
      if (MicrophoneChoice.SelectedItem is string name) key.SetValue("Microphone", name, RegistryValueKind.String);
      else key.DeleteValue("Microphone", throwOnMissingValue: false);
    };
  }

  private void ArrangeInputGroups(object sender, SizeChangedEventArgs args) {
    bool narrow = args.NewSize.Width < 650;
    Grid.SetColumnSpan(ZhuyinSettings, narrow ? 2 : 1);
    Grid.SetColumnSpan(PinyinSettings, narrow ? 2 : 1);
    Grid.SetColumn(PinyinSettings, narrow ? 0 : 1);
    Grid.SetRow(PinyinSettings, narrow ? 1 : 0);
  }

  private void OnPage(NavigationView sender, NavigationViewSelectionChangedEventArgs args) {
    if (args.SelectedItem is NavigationViewItem item) ShowPage(item);
  }

  private void ShowPage(NavigationViewItem item) {
    string target = (string)item.Tag;
    showSubpage = null;
    StopKeyRecording();
    if (PageHost == null) return;
    foreach (StackPanel panel in PageHost.Children.OfType<StackPanel>())
      panel.Visibility = panel.Name == target ? Visibility.Visible : Visibility.Collapsed;
    Pages.Header = item.Content;
    PageScroll.ChangeView(null, 0, null, true);
    if (target == nameof(StatsPage)) LoadStats();
    if (target == nameof(SnippetsPage)) ReloadSnippets();
  }

  private void StopKeyRecording() {
    stopRecording?.Invoke();
  }

  private static int Read(string name, int fallback) {
    using RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key);
    return key?.GetValue(name) is int value ? value : fallback;
  }

  private static void Write(string name, int value) {
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
    key.SetValue(name, value, RegistryValueKind.DWord);
  }

  // Puts each bound control back to its default once the settings are gone, without writing it.
  private readonly List<Action> showDefaults = [];
  private bool restoring;

  // 自我診斷's [Settings]: every switch and picker bound, as what is stored now, else what its control shows.
  private readonly List<(string Name, Func<string> Value)> reported = [];

  private void Bind(ToggleSwitch toggle, string name, bool fallback = true) {
    toggle.IsOn = Read(name, fallback ? 1 : 0) != 0;
    toggle.Toggled += (_, _) => {
      if (!restoring) Write(name, toggle.IsOn ? 1 : 0);
    };
    showDefaults.Add(() => toggle.IsOn = fallback);
    reported.Add((name, () => Read(name, toggle.IsOn ? 1 : 0) != 0 ? "true" : "false"));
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
    var options = settings.First(setting => setting.Card.Content is ComboBox own && own == box).Options;  // now, not once 自我診斷 opens
    reported.Add((name, () => {
      int value = Read(name, values is null ? box.SelectedIndex : values[box.SelectedIndex]);
      int index = values is null ? value : Array.IndexOf(values, value);
      return (uint)index < options.Count ? options[index] : value.ToString();
    }));
  }

  // 按鍵's 輸入方式 and the 鍵盤排列 or 方案 under it, which make up KeyboardLayout's one value (#12):
  // a method's layouts are the values from its first on.
  private sealed record InputMethodChoice(string Name, string LayoutsTitle, int First, string[] Layouts);
  private static readonly InputMethodChoice[] InputMethods = [
    new("注音", "鍵盤排列", 0, ["大千", "倚天", "許氏", "倚天 26 鍵", "IBM"]),
    new("拼音（Beta）", "方案", 5, ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
    new("雙拼", "方案", 16, ["微軟", "搜狗", "國標", "自然碼", "紫光", "智能 ABC", "拼音加加"]),
  ];

  // The setting as a method and its layout; another method saves its first layout. A method with one
  // layout, as 與繁體相同, collapses the card under it.
  private void BindLayout(ComboBox method, ComboBox layout, string name,
                          int fallback, InputMethodChoice[] methods) {
    bool showing = false;
    void Show(int value) {
      InputMethodChoice chosen = methods.LastOrDefault(m => m.First <= value) ?? methods[0];
      showing = true;
      method.SelectedIndex = Array.IndexOf(methods, chosen);
      layout.ItemsSource = chosen.Layouts.Select(InterfaceLanguage.Text).ToArray();
      layout.SelectedIndex = Math.Clamp(value - chosen.First, 0, chosen.Layouts.Length - 1);
      showing = false;
      AutomationProperties.SetName(layout, InterfaceLanguage.Text(chosen.LayoutsTitle));
      layout.Visibility = chosen.Layouts.Length > 1 ? Visibility.Visible : Visibility.Collapsed;
    }
    foreach (InputMethodChoice choice in methods) {
      var item = new ComboBoxItem { Content = InterfaceLanguage.Text(choice.Name) };
      method.Items.Add(item);
      languageRefresh.Add(() => item.Content = InterfaceLanguage.Text(choice.Name));
    }
    languageRefresh.Add(() => Show(Read(name, fallback)));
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
    reported.Add((name, () => {
      int value = Read(name, methods[method.SelectedIndex].First + layout.SelectedIndex);
      InputMethodChoice? chosen = methods.LastOrDefault(m => m.First <= value);
      if (chosen is null || value - chosen.First >= chosen.Layouts.Length) return value.ToString();
      return chosen.Layouts[value - chosen.First] + (chosen.Name == "雙拼" ? chosen.Name : "");
    }));
  }

  // 恢復原廠設定: the settings go, so the engine server reads its defaults at the next composition;
  // 一併刪除資料 also removes the user's files and the choices the server holds. The downloaded
  // models stay.
  private async void OnRestore(object sender, RoutedEventArgs e) {
    StopKeyRecording();
    var dialog = new ContentDialog {
      XamlRoot = Content.XamlRoot,
      Title = InterfaceLanguage.Text("恢復原廠設定？"),
      Content = InterfaceLanguage.Text("設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、文字範本、選字紀錄與打字統計，無法復原；下載的選字模型保留。"),
      PrimaryButtonText = InterfaceLanguage.Text("恢復設定"),
      SecondaryButtonText = InterfaceLanguage.Text("一併刪除資料"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Close,
    };
    ContentDialogResult result = await dialog.ShowAsync();
    if (result == ContentDialogResult.None) return;
    Registry.CurrentUser.DeleteSubKeyTree(Key, throwOnMissingSubKey: false);
    restoring = true;
    foreach (Action showDefault in showDefaults) showDefault();
    restoring = false;
    await SendToServer(11);  // Protocol.h: Request::kReloadModels switches back to built-in model on default reset
    await SendToServer(29);  // Protocol.h: Request::kReloadSpeech drops/reloads dictation on default reset
    await SendToServer(32);  // Protocol.h: Request::kReloadOcr unregisters OCR hotkey on default reset
    if (result != ContentDialogResult.Secondary) return;
    try {
      if (RemoveUserDataFiles(UserDataFolder()) == 0) {
        Restore.Content = InterfaceLanguage.Text("無法刪除資料");
      }
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      Restore.Content = InterfaceLanguage.Text("無法刪除資料");
    }
    await SendToServer(7);  // Protocol.h: Request::kClearChoices
    ReloadSnippets();
  }

  // PROJECTKEY_DATA_DIR overrides it, as for the engine server (Server.cpp UserData).
  private static string UserDataFolder() =>
      Environment.GetEnvironmentVariable("PROJECTKEY_DATA_DIR") is { Length: > 0 } dir ? dir
          : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Project Key");

  private static string UserFolder(string name) => Path.Combine(UserDataFolder(), name);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr StorageFailure();

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int RemoveUserDataFiles(string folder);

  internal static string StorageMessage(string fallback) {
    try {
      return InterfaceLanguage.Text(Marshal.PtrToStringUTF8(StorageFailure()) ?? fallback);
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      return InterfaceLanguage.Text(fallback);
    }
  }

  // One request to the engine server, run off the UI thread with bounded timeout so a stalled
  // server never freezes the settings window.
  private static Task SendToServer(byte request) {
    return Task.Run(async () => {
      try {
        string sid = WindowsIdentity.GetCurrent().User!.Value;
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(2));
        using var pipe = new NamedPipeClientStream(".", $"ProjectKey-{sid}-{Process.GetCurrentProcess().SessionId}", PipeDirection.InOut, PipeOptions.Asynchronous);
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
