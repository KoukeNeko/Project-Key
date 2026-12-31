using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  private async void OnManageLearning(object sender, RoutedEventArgs e) => await new LearningDialog(UserDataFolder()).Show(Root.XamlRoot);

  private async void OnEditPhrases(object sender, RoutedEventArgs e) {
    await OpenUserFile(EditPhrases, "phrases.txt", "# 自訂詞彙\n# 每行寫一個詞，輸入法會自動推算讀音。若讀音不符，可在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 加 @nospeech 停用語音提示，或加 @ja=と-う-きょ-う 指定日文讀音。\n# 加 @key=tokyo 可自訂縮寫。按 Ctrl+Shift+; 後可用縮寫、倉頡或速成查詞。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n", "自訂詞");
  }

  // The same for the words that are never offered (exclude-phrases.txt).
  private async void OnEditExcluded(object sender, RoutedEventArgs e) {
    await OpenUserFile(EditExcluded, "exclude-phrases.txt", "# 排除詞\n# 每行寫一個不想在候選列表看到的詞，輸入法會自動推算讀音。\n# 若要指定讀音，請在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 選字時按 Delete 也能將候選詞加入排除詞清單。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n", "排除詞");
  }

  // English words for 中英混打 (core/engine EnglishPhrasesPath).
  private async void OnEditEnglishPhrases(object sender, RoutedEventArgs e) {
    await OpenUserFile(EditEnglishPhrases, "english-phrases.txt", "# 英文自訂詞\n# 每行寫一個英文詞，中英混打時會認成英文，並照這裡的大小寫輸入。\n# 使用範例時，請移除行首的 # 和空格。\n# Orca\n# Orca Slicer\n#\n# 只能用英文字母、數字、半形符號和空格，字母和數字合計至少兩個，其中要有字母。\n# 詞中的符號不必輸入，如 Node.js 輸入 nodejs 即可。\n# 按鍵同時能拼成完整注音時，以注音優先。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n", "英文自訂詞");
  }

  // 日's, with kana readings (core/engine JapanesePhrasesPath).
  private async void OnEditJapanesePhrases(object sender, RoutedEventArgs e) {
    await OpenUserFile(EditJapanesePhrases, "japanese-phrases.txt", "# 每行一個日文詞：詞、空白、平假名讀音\n# 讀音的假名以 - 連接，中間不留空白\n# 例：漢字 か-ん-じ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n", "日文自訂詞");
  }

  private async void OnEditJapaneseExcluded(object sender, RoutedEventArgs e) {
    await OpenUserFile(EditJapaneseExcluded, "japanese-exclude-phrases.txt", "# 每行一個不要出現的日文詞：詞、空白、讀音，格式同日文自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n", "日文排除詞");
  }

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? DefaultSymbolKeyboardTemplate();

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ReadSymbolKeyboardText(string file, out IntPtr text, out int existed);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int SaveSymbolKeyboardText(string file,
                                                   [MarshalAs(UnmanagedType.LPUTF8Str)] string expectedOriginal,
                                                   int expectedExisted,
                                                   [MarshalAs(UnmanagedType.LPUTF8Str)] string text);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ResetSymbolKeyboardText(string file);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? SymbolKeyboardFileError(int status);

  private static string SymbolFileError(int status, string fallback) {
    try {
      return InterfaceLanguage.Text(SymbolKeyboardFileError(status) ?? fallback);
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      return InterfaceLanguage.Text(fallback);
    }
  }

  private async void OnEditSymbolKeyboard(object sender, RoutedEventArgs e) {
    string file = Path.Combine(UserDataFolder(), "symbol-keyboard.txt");
    string template = DefaultSymbolKeyboardTemplate() ?? "";
    string original = "";
    int existed = 0;
    while (true) {
      int status;
      IntPtr ptr = IntPtr.Zero;
      try {
        status = ReadSymbolKeyboardText(file, out ptr, out existed);
        if (status == 0) {
          original = ptr != IntPtr.Zero ? (Marshal.PtrToStringUTF8(ptr) ?? "") : "";
          break;
        }
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        status = 1;
      } finally {
        if (ptr != IntPtr.Zero) Marshal.FreeCoTaskMem(ptr);
      }
      var error = new ContentDialog {
        XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text("自訂鍵盤符號表"),
        Content = SymbolFileError(status, "無法讀取檔案，已保留原始檔案以避免資料遺失。"),
        PrimaryButtonText = InterfaceLanguage.Text("重試"),
        CloseButtonText = InterfaceLanguage.Text("取消")
      };
      if (await error.ShowAsync() != ContentDialogResult.Primary) return;
    }
    var editor = new TextBox {
      AcceptsReturn = true, TextWrapping = TextWrapping.NoWrap, Height = 360,
      FontFamily = new Microsoft.UI.Xaml.Media.FontFamily("Consolas"),
      IsSpellCheckEnabled = false, IsTextPredictionEnabled = false,
      Text = original.Length == 0 ? template : original
    };
    var warning = new InfoBar { Severity = InfoBarSeverity.Error, IsClosable = false };
    var content = new StackPanel { Spacing = 8 };
    content.Children.Add(warning);
    content.Children.Add(editor);
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text("自訂鍵盤符號表"), Content = content,
      PrimaryButtonText = InterfaceLanguage.Text("儲存"), CloseButtonText = InterfaceLanguage.Text("取消")
    };
    dialog.PrimaryButtonClick += (_, args) => {
      string text = editor.Text.ReplaceLineEndings("\n");
      int status;
      try {
        status = text.Contains('\0') ? 2 : SaveSymbolKeyboardText(file, original, existed, text);
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        status = 5;
      }
      if (status == 0) return;
      warning.Message = SymbolFileError(status, "無法儲存");
      args.Cancel = true;
      warning.IsOpen = true;
      dialog.PrimaryButtonText = InterfaceLanguage.Text("重試");
    };
    await dialog.ShowAsync();
  }

  private async void OnResetSymbolKeyboard(object sender, RoutedEventArgs e) {
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot,
      Title = InterfaceLanguage.Text("還原預設鍵盤符號表？"),
      Content = InterfaceLanguage.Text("將刪除自訂的符號表設定，並恢復內建的「一般」、「數學」、「特殊」三頁。"),
      PrimaryButtonText = InterfaceLanguage.Text("還原預設"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Close
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    try {
      string file = Path.Combine(UserDataFolder(), "symbol-keyboard.txt");
      if (ResetSymbolKeyboardText(file) == 0) ResetSymbolKeyboard.Content = InterfaceLanguage.Text("無法刪除資料");
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      ResetSymbolKeyboard.Content = InterfaceLanguage.Text("無法刪除資料");
    }
  }

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? ReadPhraseText(string file);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int SavePhraseText(string file, [MarshalAs(UnmanagedType.LPUTF8Str)] string original,
                                          [MarshalAs(UnmanagedType.LPUTF8Str)] string text);

  private async Task OpenUserFile(Button button, string name, string header, string title) {
    string file = Path.Combine(UserDataFolder(), name);
    string? original;
    while (true) {
      try {
        original = ReadPhraseText(file);
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        original = null;
      }
      if (original != null) break;
      var error = new ContentDialog {
        XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text(title),
        Content = StorageMessage("無法開啟"), PrimaryButtonText = InterfaceLanguage.Text("重試"),
        CloseButtonText = InterfaceLanguage.Text("取消")
      };
      if (await error.ShowAsync() != ContentDialogResult.Primary) return;
    }
    var editor = new TextBox {
      AcceptsReturn = true, TextWrapping = TextWrapping.Wrap, Height = 340,
      IsSpellCheckEnabled = false, IsTextPredictionEnabled = false,
      Text = original.Length == 0 ? header : original
    };
    var warning = new InfoBar { Severity = InfoBarSeverity.Error, IsClosable = false };
    var content = new StackPanel { Spacing = 8 };
    content.Children.Add(warning);
    content.Children.Add(editor);
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text(title), Content = content,
      PrimaryButtonText = InterfaceLanguage.Text("儲存"), CloseButtonText = InterfaceLanguage.Text("取消")
    };
    dialog.PrimaryButtonClick += (_, e) => {
      string text = editor.Text.ReplaceLineEndings("\n");
      try {
        if (!text.Contains('\0') && SavePhraseText(file, original, text) != 0) return;
        warning.Message = StorageMessage("無法儲存");
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        warning.Message = InterfaceLanguage.Text("無法儲存");
      }
      e.Cancel = true;
      warning.IsOpen = true;
      dialog.PrimaryButtonText = InterfaceLanguage.Text("重試");
    };
    await dialog.ShowAsync();
  }

  // Shows the folder of the user's files (phrases.txt, exclude-phrases.txt, personal.txt) in Explorer.
  private void OnShowFolder(object sender, RoutedEventArgs e) {
    try {
      Directory.CreateDirectory(UserDataFolder());
      // The folder is this app's own, not input.
      Process.Start(new ProcessStartInfo(UserDataFolder()) { UseShellExecute = true });  // nosemgrep
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception) {
      ShowFolder.Content = InterfaceLanguage.Text("無法開啟");
    }
  }
}
