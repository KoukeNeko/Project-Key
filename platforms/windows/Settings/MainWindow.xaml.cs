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
// HKCU\Software\ProjectKey, named and defaulted as in core/engine/Controller.cpp.
// Changes are written at once, as on macOS; there is no Apply button.
public sealed partial class MainWindow : Window {
  private const string Key = @"Software\ProjectKey";
  private const double Width = 760;  // the pane's 200 and the page's 560

  public MainWindow() {
    InitializeComponent();
    AppWindow.SetIcon(System.IO.Path.Combine(AppContext.BaseDirectory, "ProjectKey.ico"));
    ExtendsContentIntoTitleBar = true;
    SetTitleBar(TitleBar);
    if (AppWindow.Presenter is OverlappedPresenter presenter) {
      presenter.IsResizable = false;
      presenter.IsMaximizable = false;
    }

    Bind(NextDoubtful, "NextDoubtful");
    Bind(OmitTones, "OmitTones", false);
    Bind(Abbreviated, "Abbreviated", false);
    Bind(FuzzySounds, "FuzzySounds", false);
    Bind(EmojiList, "EmojiList", false);
    Bind(AssociatedPhrases, "AssociatedPhrases", false);
    Bind(KeypadPicks, "KeypadPicks");
    Bind(SpaceAction, "SpaceAction", 0);
    Bind(ReturnAction, "ReturnAction", 0);
    Bind(RememberChoices, "RememberChoices");
    Bind(EnglishMode, "EnglishMode");
    Bind(CapsLockToggle, "CapsLockToggle", false);
    Bind(ShiftToggle, "ShiftToggle");
    Bind(FullWidthToggle, "FullWidthToggle");
    Bind(ModePerApp, "ModePerApp", false);
    Bind(Japanese, "Japanese", 0);
    Bind(EnglishToZhuyin, "EnglishToZhuyin");
    void EnableEnglish() =>
        CapsLockToggleCard.IsEnabled = ShiftToggleCard.IsEnabled = EnglishToZhuyinCard.IsEnabled = EnglishMode.IsOn;
    EnglishMode.Toggled += (_, _) => EnableEnglish();
    EnableEnglish();
    Bind(ZhuyinToEnglish, "ZhuyinToEnglish");
    Bind(Dictation, "Dictation", false);
    Bind(Simplified, "Simplified", false);
    Bind(SimplifiedToggle, "SimplifiedToggle", false);
    // 簡體中文's layout and switching 繁/簡 are offered only while 簡體中文 is on.
    void EnableSimplified() =>
        SimplifiedInputMethodCard.IsEnabled = SimplifiedKeyboardLayoutCard.IsEnabled = SimplifiedToggleCard.IsEnabled = Simplified.IsOn;
    Simplified.Toggled += (_, _) => EnableSimplified();
    EnableSimplified();
    Bind(CheckForUpdates, "CheckForUpdates");
    // 自動, 淺色, 深色, Acrylic, Mica, Mica Alt: 淺色 and 自動 came after the others, which keep their values.
    Bind(Appearance, "Appearance", 5, [5, 4, 0, 1, 2, 3]);
    BindThemeColor();
    BindBadgeColor();
    Bind(ProofPreview, "ProofPreview", 1);
    Bind(ChoosingProof, "ChoosingProof", 1);
    Bind(InputWindow, "InputWindow", false);
    Bind(CandidatePosition, "CandidatePosition", 0);
    Bind(Vertical, "Vertical", 0);
    Bind(GridColumns, "GridColumns", 0);
    Bind(RowWidth, "RowWidth", 0);
    BindLayout(InputMethod, KeyboardLayoutCard, KeyboardLayout, "KeyboardLayout", 0, InputMethods);
    BindLayout(SimplifiedInputMethod, SimplifiedKeyboardLayoutCard, SimplifiedKeyboardLayout, "SimplifiedKeyboardLayout", -1,
               [new("與繁體相同", "", -1, ["與繁體相同"]), .. InputMethods]);
    // The text service's version (ProjectKey.rc); build.ps1 puts this app in Settings\ beside it.
    Version.Text = FileVersionInfo.GetVersionInfo(Path.Combine(AppContext.BaseDirectory, "..", "ProjectKey.dll")).ProductVersion ?? "";
    CheckForReleases(ModelsReleases(Models));
#if ADVANCED_MODEL
    VoiceItem.Visibility = Visibility.Visible;
    Dictation.Toggled += (_, _) => {
      if (!restoring) SendToServer(11);  // Protocol.h: Request::kReloadModels syncs dictation on/off
    };
    BindDictationKey();
    Bind(SpeechModelChoice, "SpeechModel", 0);
    SpeechModelChoice.SelectionChanged += (_, _) => SendToServer(11);  // Protocol.h: Request::kReloadModels loads the one chosen
    CheckForReleases(AddOnReleases(BlackBearSpeech, BlackBearModel));
    CheckForReleases(AddOnReleases(QwenSpeech, QwenModel));
#endif
    CheckForUpdate();

    Activated += (_, args) => {
      if (args.WindowActivationState == WindowActivationState.Deactivated) StopKeyRecording();
    };
    Closed += (_, _) => StopKeyRecording();
    Root.Loaded += (_, _) => PinPageHeight();
    WindowFit.Follow(this, Root, Width);
  }

  private void StopKeyRecording() {
#if ADVANCED_MODEL
    stopRecording?.Invoke();
#endif
  }

  private StackPanel[] AllPages => [MethodPage, ModePage, TypingPage, VoicePage, WindowPage, ChoosePage, WordsPage, AboutPage];

  // Shows the page the pane's item names by its Tag, under the item's name.
  private void OnPage(NavigationView sender, NavigationViewSelectionChangedEventArgs args) {
    StopKeyRecording();
    if (args.SelectedItem is not NavigationViewItem item) return;
    foreach (StackPanel page in AllPages) page.Visibility = page.Name == (string)item.Tag ? Visibility.Visible : Visibility.Collapsed;
    sender.Header = item.Content;
  }

  // Measures every page at the window's fixed width and holds the page area at the tallest, so the
  // window keeps one height whichever page is open. Not at the width it has: at Loaded the window has
  // not yet narrowed to Width, and its wider lines would measure the pages short.
  private void PinPageHeight() {
    StackPanel[] pages = AllPages;
    Visibility[] before = pages.Select(p => p.Visibility).ToArray();
    var available = new Size(Width - Pages.OpenPaneLength - PageHost.Padding.Left - PageHost.Padding.Right, double.PositiveInfinity);
    double tallest = 0;
    foreach (StackPanel page in pages) {
      page.Visibility = Visibility.Visible;
      page.Measure(available);
      tallest = Math.Max(tallest, page.DesiredSize.Height);
    }
    for (int i = 0; i < pages.Length; i++) pages[i].Visibility = before[i];
    PageHost.MinHeight = tallest + PageHost.Padding.Top + PageHost.Padding.Bottom;
  }

  private static int Read(string name, int fallback) =>
      Registry.CurrentUser.OpenSubKey(Key)?.GetValue(name) is int value ? value : fallback;

  private static void Write(string name, int value) {
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
    key.SetValue(name, value, RegistryValueKind.DWord);
  }

  // The models build.ps1 installed beside the text service, and newer releases this window downloads
  // beside personal.txt; the engine uses the newest, as core/engine/Models.h chooses.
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
  // (core/engine/SpeechModel.h), in a folder of its own, from <Prefix>YYYY-MM-DD releases with all its files.
  internal sealed record AddOn(string Folder, string Prefix, string[] Files, string RemoveTitle, string RemoveBody);

  private static string UserFolder(string name) => Path.Combine(UserDataFolder(), name);

  // The speech models Setting::kSpeechModel chooses between, in SpeechFolder's folders (core/engine/Controller.h).
  internal static readonly AddOn BlackBearModel =
      new(UserFolder("blackbear"), "blackbear-", ["speech.gguf", "speech-encoder.gguf"], "移除台灣黑熊？", "選用它時，按住語音輸入鍵不再錄音輸入。");
  internal static readonly AddOn QwenModel =
      new(UserFolder("speech"), "speech-", ["speech.gguf", "speech-encoder.gguf"], "移除 Qwen3-ASR？", "選用它時，按住語音輸入鍵不再錄音輸入。");

#if ADVANCED_MODEL
  private const int ModControl = 1;
  private const int ModAlt = 2;
  private const int ModShift = 4;
  private const int DefaultDictationVk = 0xA5;
  private const string RecordingKeyProp = "ProjectKeyRecordingKey";
  private delegate IntPtr HookProc(int code, IntPtr wParam, IntPtr lParam);
  private HookProc? keyHookProc;
  private IntPtr keyHook;
  private Action? stopRecording;

  private void BindDictationKey() {
    int savedVk = Read("DictationKey", DefaultDictationVk);
    if (savedVk == 0) savedVk = DefaultDictationVk;
    int savedMods = Read("DictationModifiers", 0) & (ModControl | ModAlt | ModShift);
    bool recording = false;
    bool updatingButton = false;
    IntPtr recordedHwnd = IntPtr.Zero;
    var heldModVks = new HashSet<int>();
    int pendingModifierVk = 0;

    void SetButton(bool isChecked, string text) {
      updatingButton = true;
      DictationKeyButton.IsChecked = isChecked;
      DictationKeyButton.Content = text;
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
      recording = false;
      heldModVks.Clear();
      pendingModifierVk = 0;
    }

    void StopRecording() {
      if (!recording && keyHook == IntPtr.Zero) return;
      Unhook();
      SetButton(false, FormatHotkey(savedVk, savedMods));
    }

    void FinishCapture(int vk, int mods) {
      Unhook();
      Write("DictationKey", vk);
      Write("DictationModifiers", mods);
      savedVk = vk;
      savedMods = mods;
      DispatcherQueue.TryEnqueue(() => SetButton(false, FormatHotkey(savedVk, savedMods)));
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
          if (heldModVks.Count == 1) {
            pendingModifierVk = vk;
            string preview = FormatKeyName(vk) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) DictationKeyButton.Content = preview; });
          } else {
            pendingModifierVk = 0;
            string preview = FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) DictationKeyButton.Content = preview; });
          }
          return (IntPtr)1;
        }
        pendingModifierVk = 0;
        int mods = ModifiersFrom(heldModVks) | CurrentModifiers();
        if (vk == 0x1B && mods == 0) {
          CancelCapture();
          return (IntPtr)1;
        }
        if (IsAcceptableHotkey(vk, mods)) {
          FinishCapture(vk, mods);
        } else {
          DispatcherQueue.TryEnqueue(() => { if (recording) DictationKeyButton.Content = "請改用功能鍵、修飾鍵或組合鍵"; });
        }
        return (IntPtr)1;
      }

      if (vk is >= 0xA0 and <= 0xA5) {
        heldModVks.Remove(vk);
        if (pendingModifierVk == vk && heldModVks.Count == 0) {
          FinishCapture(vk, 0);
        } else {
          string preview = heldModVks.Count > 0 ? FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…" : "請按壓組合鍵";
          DispatcherQueue.TryEnqueue(() => { if (recording) DictationKeyButton.Content = preview; });
        }
        return (IntPtr)1;
      }
      return (IntPtr)1;
    }

    stopRecording = StopRecording;
    SetButton(false, FormatHotkey(savedVk, savedMods));

    DictationKeyButton.Checked += (_, _) => {
      if (updatingButton) return;
      recordedHwnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(AppWindow.Id);
      if (recordedHwnd != IntPtr.Zero) SetPropW(recordedHwnd, RecordingKeyProp, (IntPtr)1);
      heldModVks.Clear();
      pendingModifierVk = 0;
      recording = true;
      keyHookProc = OnRecordHook;
      keyHook = SetWindowsHookExW(2, keyHookProc, IntPtr.Zero, GetCurrentThreadId());  // WH_KEYBOARD = 2
      if (keyHook == IntPtr.Zero) {
        Unhook();
        SetButton(false, FormatHotkey(savedVk, savedMods));
        return;
      }
      DictationKeyButton.Content = "請按壓組合鍵";
    };

    DictationKeyButton.Unchecked += (_, _) => {
      if (updatingButton) return;
      StopRecording();
    };

    showDefaults.Add(() => {
      StopRecording();
      savedVk = DefaultDictationVk;
      savedMods = 0;
      SetButton(false, FormatHotkey(savedVk, savedMods));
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

  private static bool IsAcceptableHotkey(int vk, int mods) {
    if (vk is 0x00 or 0x2C or 0xE7 or 0xFF) return false;
    if (vk is >= 0x10 and <= 0x12 or 0x5B or 0x5C or (>= 0xA0 and <= 0xA5)) return false;
    if (mods == ModAlt && vk is 0x73 or 0x09 or 0x1B) return false;  // Alt+F4, Alt+Tab, Alt+Esc
    if ((mods & (ModControl | ModAlt)) != 0) return true;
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
      mods == 0 ? FormatKeyName(vk) : FormatModifiersPrefix(mods) + FormatKeyName(vk);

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
#endif

  // The newest release of it this window downloaded, chosen as for the models; empty when there is none.
  private static string AddOnVersion(AddOn addOn) {
    string newest = "";
    foreach (string dir in Directory.Exists(addOn.Folder) ? Directory.GetDirectories(addOn.Folder) : []) {
      string version = ModelsVersion(dir);
      if (version != "" && version == Path.GetFileName(dir) && string.CompareOrdinal(version, newest) > 0) newest = version;
    }
    return newest;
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
          () => new TextBlock { Text = AddOnVersion(addOn) is "" ? "未安裝" : AddOnVersion(addOn) }, shown => WithRemove(card, addOn, shown));

  private static UIElement WithRemove(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn, UIElement shown) {
    if (AddOnVersion(addOn) == "") return shown;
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
      // load (core/engine/Models.h), so the server lets go of it on Request::kReloadModels, and then it can go.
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
      card.Content = new TextBlock { Text = "無法移除" };
      return;
    }
    CheckForReleases(AddOnReleases(card, addOn));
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
            if (name.IndexOfAny(['/', '\\']) >= 0 || name.Contains("..") || !url.StartsWith("https://")) continue;
            files.Add(new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, url));
          }
        }
        if (releasesOf.Required.All(name => files.Any(file => file.Name == name))) {
          newestTag = tag;
          newestFiles = files;
        }
      }
      string date = newestTag.Length > 0 ? newestTag[releasesOf.Prefix.Length..] : "";
      if (string.CompareOrdinal(date, releasesOf.InUse()) <= 0) return;
      if (download) {
        DownloadRelease(releasesOf, date, newestFiles);
        return;
      }
      var button = new Button { Content = $"下載 {date}（{newestFiles.Sum(file => file.Size) / 1_000_000} MB）" };
      button.Click += (_, _) => DownloadRelease(releasesOf, date, newestFiles);
      releasesOf.Card.Content = releasesOf.Around(button);
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                    or KeyNotFoundException or InvalidOperationException) {
      // The 更新 row already says when GitHub cannot be reached.
    }
  }

  private static async void DownloadRelease(Releases releasesOf, string date, List<ModelsFile> files) {
    var status = new TextBlock { Text = "下載中 0%" };
    releasesOf.Card.Content = status;
    long total = Math.Max(1, files.Sum(file => file.Size));  // a file without a size must not divide by zero
    var progress = new Progress<long>(done => status.Text = $"下載中 {done * 100 / total}%");
    string partial = Path.Combine(releasesOf.Folder, date + ".partial");
    try {
      Directory.CreateDirectory(releasesOf.Folder);
      foreach (string left in Directory.GetDirectories(releasesOf.Folder, "*.partial")) Directory.Delete(left, true);  // cut short before
      // Off the UI thread: a continuation there for every read slows the download to a crawl.
      await Task.Run(() => Download(files, partial, progress));
      // Written last: a folder with it is complete.
      File.WriteAllText(Path.Combine(partial, "models-version.txt"), date + "\n");
      string folder = Path.Combine(releasesOf.Folder, date);
      if (Directory.Exists(folder)) Directory.Delete(folder, true);
      Directory.Move(partial, folder);
      SendToServer(11);  // Protocol.h: Request::kReloadModels
      releasesOf.Card.Content = releasesOf.Around(releasesOf.Installed());
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException
                                    or UnauthorizedAccessException or InvalidDataException) {
      try { Directory.Delete(partial, true); } catch (Exception cleanup) when (cleanup is IOException or UnauthorizedAccessException) { }
      releasesOf.Card.Content = new TextBlock { Text = "無法下載" };
    }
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
    box.SelectionChanged += (_, _) => {
      if (!restoring) Write(name, values is null ? box.SelectedIndex : values[box.SelectedIndex]);
    };
    showDefaults.Add(() => box.SelectedIndex = IndexOf(fallback));
  }

  // 主題色 (ThemeColor): the presets of Metrics::Colors::ThemeOf in core/engine/PanelMetrics.h, shown in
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

  // 切換提示色 (BadgeColor): 0 跟隨主題色 (default), 1 白 (monochrome), 9 跟隨系統,
  // 2..8 presets (青綠..石墨), 10 自訂 (CustomBadgeColor).
  private static readonly (string Name, int Value, int Color)[] BadgeColorChoices = [
    ("跟隨主題色", 0, 0), ("白", 1, 0xe8ecee), ("跟隨系統", 9, 0),
    ("青綠", 2, 0x14806f), ("藍", 3, 0x1f6fd1), ("紫", 4, 0x7a4fc9), ("粉", 5, 0xb8336f),
    ("橘", 6, 0xb35509), ("綠", 7, 0x2e7d32), ("石墨", 8, 0x5b6670), ("自訂", 10, 0),
  ];

  private void BindBadgeColor() {
    const int fallback = 0, followTheme = 0, white = 1, system = 9, custom = 10, customFallback = 0x14806f;
    int current = Read("BadgeColor", fallback);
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
    new("拼音", "方案", 5, ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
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
      Content = "設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞與選字紀錄，無法復原；下載的選字模型保留。",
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
    SendToServer(11);  // Protocol.h: Request::kReloadModels drops/reloads dictation on default reset
    if (result != ContentDialogResult.Secondary) return;
    try {
      foreach (string name in new[] { "phrases.txt", "exclude-phrases.txt", "personal.txt", "choices.txt" }) {
        // File.Delete does nothing for a file that is not there, but throws for a folder that is not.
        if (Directory.Exists(UserDataFolder())) File.Delete(Path.Combine(UserDataFolder(), name));
      }
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      Restore.Content = "無法刪除資料";
    }
    SendToServer(7);  // Protocol.h: Request::kClearChoices
    ClearChoices.IsEnabled = false;
  }

  // The newest GitHub release, which brew and scoop install from. A newer one is offered as an
  // update: its Windows zip, checked against the SHA-256 GitHub lists, installed by its own install.ps1.
  private async void CheckForUpdate() {
    try {
      using var client = new HttpClient();
      client.DefaultRequestHeaders.UserAgent.ParseAdd("ProjectKey");  // GitHub rejects requests without one
      using JsonDocument release = JsonDocument.Parse(
          await client.GetStringAsync("https://api.github.com/repos/KoukeNeko/Project-Key/releases/latest"));
      string latest = release.RootElement.GetProperty("tag_name").GetString()!.TrimStart('v');
      // Version is the TextBlock here, hence System.Version.
      if (System.Version.Parse(latest) <= System.Version.Parse(Version.Text)) {
        Update.Content = new TextBlock { Text = "已是最新版本" };
        return;
      }
      // The machine's, not this process's: an x64 copy on ARM64 moves to the native build.
      string arch = RuntimeInformation.OSArchitecture == Architecture.Arm64 ? "arm64" : "x64";
      string name = $"ProjectKey-{latest}-windows-{arch}.zip";
      ModelsFile? zip = null;
      foreach (JsonElement asset in release.RootElement.GetProperty("assets").EnumerateArray()) {
        if (asset.GetProperty("name").GetString() == name && asset.TryGetProperty("digest", out JsonElement digest) &&
            digest.ValueKind == JsonValueKind.String) {
          zip = new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, asset.GetProperty("browser_download_url").GetString()!);
        }
      }
      if (zip is null) {  // a release without the zip, or without GitHub's digest for it: the page to download from
        Update.Content = new HyperlinkButton {
          Content = $"下載 {latest}",
          NavigateUri = new Uri(release.RootElement.GetProperty("html_url").GetString()!),
        };
        return;
      }
      var button = new Button { Content = $"更新到 {latest}" };
      button.Click += (_, _) => InstallUpdate(zip);
      Update.Content = button;
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                    or KeyNotFoundException or ArgumentException or FormatException) {
      Update.Content = new TextBlock { Text = "無法檢查" };
    }
  }

  private static readonly string UpdateFolder = Path.Combine(Path.GetTempPath(), "ProjectKey-update");

  // Downloads the release, then runs the installed install.ps1 on its zip: elevated, that copies the
  // zip where only administrators can write, checks its SHA-256 again and installs from there, so
  // nothing in the user's writable %TEMP% runs elevated. It stops this window and the engine server,
  // installs, and starts both again.
  private async void InstallUpdate(ModelsFile zip) {
    var status = new TextBlock { Text = "下載中 0%" };
    Update.Content = status;
    var progress = new Progress<long>(done => status.Text = $"下載中 {done * 100 / zip.Size}%");
    try {
      if (Directory.Exists(UpdateFolder)) Directory.Delete(UpdateFolder, true);
      await Task.Run(() => Download([zip], UpdateFolder, progress));
      status.Text = "安裝中…";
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
      Update.Content = new TextBlock { Text = "無法更新" };
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException or UnauthorizedAccessException
                                    or InvalidDataException or System.ComponentModel.Win32Exception) {
      Update.Content = new TextBlock { Text = "無法更新" };
    }
  }

  // Asks the engine server to forget the choices; it keeps them in memory only.
  private void OnClearChoices(object sender, RoutedEventArgs e) {
    SendToServer(7);  // Protocol.h: Request::kClearChoices
    ClearChoices.IsEnabled = false;
  }

  // Opens the user's words (core/engine Lexicon::loadUserPhrases) in their text editor, made first
  // when missing, beside personal.txt; the engine reads them again on the next composition after a save.
  private void OnEditPhrases(object sender, RoutedEventArgs e) {
    OpenUserFile(EditPhrases, "phrases.txt", "# 每行一個詞：詞、空白、注音或拼音\n# 音節以 - 連接，中間不留空白\n# 注音一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 拼音依目前選用的方案；聲調寫成音節後的 1 到 5（輕聲寫 5），不寫則不限聲調\n# 例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ，或 小鍵 xiao3-jian4\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
  }

  // The same for the words that are never offered (exclude-phrases.txt).
  private void OnEditExcluded(object sender, RoutedEventArgs e) {
    OpenUserFile(EditExcluded, "exclude-phrases.txt", "# 每行一個不要出現的詞：詞、空白、注音或拼音，格式同自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
  }

  // PROJECTKEY_DATA_DIR overrides it, as for the engine server (Server.cpp UserData).
  private static string UserDataFolder() =>
      Environment.GetEnvironmentVariable("PROJECTKEY_DATA_DIR") is { Length: > 0 } dir ? dir
          : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Project Key");

  private static void OpenUserFile(Button button, string name, string header) {
    string file = Path.Combine(UserDataFolder(), name);
    try {
      if (!File.Exists(file)) {
        Directory.CreateDirectory(UserDataFolder());
        File.WriteAllText(file, header);  // UTF-8 without a BOM, as the engine reads it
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

  // One request to the engine server. Without a server running there is nothing to tell it:
  // it starts with the choices cleared and the newest models.
  private static void SendToServer(byte request) {
    try {
      string sid = WindowsIdentity.GetCurrent().User!.Value;
      using var pipe = new NamedPipeClientStream(".", "ProjectKey-" + sid, PipeDirection.InOut);
      pipe.Connect(1000);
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
      pipe.Write(bytes, 0, bytes.Length);
      // The reply carries nothing the window needs; read it to complete the request.
      var reply = new byte[4096];
      while (pipe.Read(reply, 0, reply.Length) > 0 && !pipe.IsMessageComplete) {
      }
    } catch (Exception ex) when (ex is IOException or TimeoutException or UnauthorizedAccessException) {
    }
  }
}
