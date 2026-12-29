using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.Windows.Storage.Pickers;

namespace ProjectKey.Settings;

// 文字範本 (#275): encrypted storage + RFC 4180 CSV import/export (core/engine/common/TextSnippets.h).
public sealed partial class MainWindow {
  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int MaxSnippetCount();

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int LoadSnippetsData(string file, out IntPtr jsonOut, out IntPtr rawOut);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int SaveSnippetsData(string file,
                                             [MarshalAs(UnmanagedType.LPUTF8Str)] string rawOriginal,
                                             IntPtr[] codes, IntPtr[] texts, int count,
                                             out IntPtr savedRawOut);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr ValidateSnippetCodeText([MarshalAs(UnmanagedType.LPUTF8Str)] string code);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr ValidateSnippetBodyText([MarshalAs(UnmanagedType.LPUTF8Str)] string text);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr NormalizeSnippetCodeText([MarshalAs(UnmanagedType.LPUTF8Str)] string code);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr ReadCsvImportBytes(string file, out IntPtr errorKeyOut);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int DetectSnippetCsvHeaderText([MarshalAs(UnmanagedType.LPUTF8Str)] string csvUtf8);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr PreviewSnippetsCsvJson([MarshalAs(UnmanagedType.LPUTF8Str)] string csvUtf8,
                                                      IntPtr[] existingCodes, IntPtr[] existingTexts,
                                                      int existingCount, int skipHeader);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr ApplySnippetsCsvJson([MarshalAs(UnmanagedType.LPUTF8Str)] string csvUtf8,
                                                    IntPtr[] existingCodes, IntPtr[] existingTexts,
                                                    int existingCount, int skipHeader, int policy);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr FormatSnippetsCsvText(IntPtr[] codes, IntPtr[] texts, int count);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int WriteCsvExportBytes(string file, [MarshalAs(UnmanagedType.LPUTF8Str)] string csvUtf8);

  private sealed record SnippetEntry(string Code, string Text);
  private sealed record CsvPreviewRowEntry(int Line, string Code, string Text, string ExistingText, int Kind, string Error);
  private sealed record CsvPreviewResult(int Status, string Error, bool DetectedHeader, int AddCount, int DuplicateCount,
                                         int ErrorCount, List<CsvPreviewRowEntry> Rows);

  private List<SnippetEntry> snippets = [];
  private string snippetsRaw = "";
  private bool snippetsLoaded;

  private static int SnippetCountLimit() {
    return MaxSnippetCount();
  }

  private static T WithSnippetArrays<T>(IReadOnlyList<SnippetEntry> list, Func<IntPtr[], IntPtr[], int, T> call) {
    int count = list.Count;
    var codes = new IntPtr[count];
    var texts = new IntPtr[count];
    try {
      for (int i = 0; i < count; i++) {
        codes[i] = Marshal.StringToCoTaskMemUTF8(list[i].Code);
        texts[i] = Marshal.StringToCoTaskMemUTF8(list[i].Text);
      }
      return call(codes, texts, count);
    } finally {
      for (int i = 0; i < count; i++) {
        if (codes[i] != IntPtr.Zero) Marshal.FreeCoTaskMem(codes[i]);
        if (texts[i] != IntPtr.Zero) Marshal.FreeCoTaskMem(texts[i]);
      }
    }
  }

  private void BindSnippets() {
    Bind(TextSnippets, "TextSnippets", true);
    Bind(TextSnippetsInEnglish, "TextSnippetsInEnglish", true);
    languageRefresh.Add(RenderSnippetsList);
    showDefaults.Add(ReloadSnippets);
    ReloadSnippets();
  }

  private string SnippetsFilePath() => Path.Combine(UserDataFolder(), "snippets.txt");

  private static string? TakeComUtf8(IntPtr ptr) {
    if (ptr == IntPtr.Zero) return null;
    try {
      return Marshal.PtrToStringUTF8(ptr);
    } finally {
      Marshal.FreeCoTaskMem(ptr);
    }
  }

  private static List<SnippetEntry> ParseSnippetsJson(string json) {
    using var doc = JsonDocument.Parse(json);
    var list = new List<SnippetEntry>();
    foreach (var el in doc.RootElement.EnumerateArray()) {
      list.Add(new SnippetEntry(el.GetProperty("code").GetString() ?? "", el.GetProperty("text").GetString() ?? ""));
    }
    return list;
  }

  private static CsvPreviewResult? ParseCsvPreviewJson(string? json) {
    if (string.IsNullOrEmpty(json)) return null;
    using var doc = JsonDocument.Parse(json);
    var root = doc.RootElement;
    var rows = new List<CsvPreviewRowEntry>();
    foreach (var r in root.GetProperty("rows").EnumerateArray()) {
      rows.Add(new CsvPreviewRowEntry(
          r.GetProperty("line").GetInt32(),
          r.GetProperty("code").GetString() ?? "",
          r.GetProperty("text").GetString() ?? "",
          r.GetProperty("existingText").GetString() ?? "",
          r.GetProperty("kind").GetInt32(),
          r.GetProperty("error").GetString() ?? ""));
    }
    return new CsvPreviewResult(
        root.GetProperty("status").GetInt32(),
        root.GetProperty("error").GetString() ?? "",
        root.GetProperty("detectedHeader").GetBoolean(),
        root.GetProperty("addCount").GetInt32(),
        root.GetProperty("duplicateCount").GetInt32(),
        root.GetProperty("errorCount").GetInt32(),
        rows);
  }

  private void ReloadSnippets() {
    SnippetsWarning.IsOpen = false;
    IntPtr jsonPtr = IntPtr.Zero, rawPtr = IntPtr.Zero;
    try {
      if (LoadSnippetsData(SnippetsFilePath(), out jsonPtr, out rawPtr) != 0) {
        string json = TakeComUtf8(jsonPtr) ?? "[]";
        jsonPtr = IntPtr.Zero;
        snippetsRaw = TakeComUtf8(rawPtr) ?? "";
        rawPtr = IntPtr.Zero;
        snippets = ParseSnippetsJson(json);
        snippetsLoaded = true;
      } else {
        snippetsLoaded = false;
        snippets = [];
        snippetsRaw = "";
        SnippetsWarning.Message = StorageMessage("無法讀取文字範本");
        SnippetsWarning.IsOpen = true;
      }
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or JsonException) {
      snippetsLoaded = false;
      snippets = [];
      snippetsRaw = "";
      SnippetsWarning.Message = InterfaceLanguage.Text("無法讀取文字範本");
      SnippetsWarning.IsOpen = true;
    } finally {
      if (jsonPtr != IntPtr.Zero) Marshal.FreeCoTaskMem(jsonPtr);
      if (rawPtr != IntPtr.Zero) Marshal.FreeCoTaskMem(rawPtr);
    }
    RenderSnippetsList();
  }

  private bool SaveSnippets(List<SnippetEntry> updated) {
    if (!snippetsLoaded) {
      ReloadSnippets();
      if (snippetsLoaded) {
        SnippetsWarning.Message = InterfaceLanguage.Text("詞庫已在其他視窗或輸入法中更新。請先複製變更，再重新開啟詞庫。");
        SnippetsWarning.IsOpen = true;
      }
      return false;
    }
    IntPtr savedPtr = IntPtr.Zero;
    string errorMessage;
    try {
      int ok = WithSnippetArrays(updated, (codes, texts, count) =>
          SaveSnippetsData(SnippetsFilePath(), snippetsRaw, codes, texts, count, out savedPtr));
      if (ok != 0) {
        string? savedRaw = TakeComUtf8(savedPtr);
        savedPtr = IntPtr.Zero;
        if (savedRaw == null) {
          ReloadSnippets();
          return true;
        }
        snippetsRaw = savedRaw;
        snippets = updated;
        SnippetsWarning.IsOpen = false;
        RenderSnippetsList();
        return true;
      }
      errorMessage = StorageMessage("無法儲存文字範本");
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      errorMessage = InterfaceLanguage.Text("無法儲存文字範本");
    } finally {
      if (savedPtr != IntPtr.Zero) Marshal.FreeCoTaskMem(savedPtr);
    }
    ReloadSnippets();
    SnippetsWarning.Message = errorMessage;
    SnippetsWarning.IsOpen = true;
    return false;
  }

  private void RenderSnippetsList() {
    if (SnippetsListHost == null) return;
    SnippetsListHost.Children.Clear();
    AddSnippetButton.IsEnabled = ImportSnippetsButton.IsEnabled = MoreSnippetsButton.IsEnabled = snippetsLoaded;
    ExportSnippetsMenuItem.IsEnabled = ClearSnippetsMenuItem.IsEnabled = snippetsLoaded && snippets.Count > 0;

    string q = SnippetsSearch.Text.Trim();
    var matched = string.IsNullOrEmpty(q)
        ? snippets
        : snippets.Where(s => s.Code.Contains(q, StringComparison.OrdinalIgnoreCase) ||
                              s.Text.Contains(q, StringComparison.OrdinalIgnoreCase)).ToList();

    SnippetsEmptyPanel.Visibility = snippetsLoaded && snippets.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    if (snippetsLoaded && snippets.Count > 0 && matched.Count == 0) {
      SnippetsListHost.Children.Add(new TextBlock {
        Text = InterfaceLanguage.Text("沒有符合的文字範本"),
        Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        HorizontalAlignment = HorizontalAlignment.Center,
        Margin = new Thickness(0, 16, 0, 16),
      });
    } else {
      foreach (var item in matched) {
        SnippetsListHost.Children.Add(BuildSnippetRow(item));
      }
    }

    SnippetsCountText.Text = string.IsNullOrEmpty(q)
        ? InterfaceLanguage.Text("共 %s 筆範本").Replace("%s", snippets.Count.ToString())
        : ReplaceArgs(InterfaceLanguage.Text("顯示 %s / %s 筆"), matched.Count.ToString(), snippets.Count.ToString());
  }

  private static string ReplaceArgs(string template, params string[] args) {
    foreach (string arg in args) {
      int at = template.IndexOf("%s", StringComparison.Ordinal);
      if (at < 0) break;
      template = template[..at] + arg + template[(at + 2)..];
    }
    return template;
  }

  private UIElement BuildSnippetRow(SnippetEntry item) {
    var grid = new Grid {
      Padding = new Thickness(12, 8, 8, 8),
      CornerRadius = new CornerRadius(4),
      Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"],
      ColumnSpacing = 10,
    };
    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(96) });
    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
    grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

    var pill = new Border {
      CornerRadius = new CornerRadius(4),
      Padding = new Thickness(8, 3, 8, 3),
      Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
      VerticalAlignment = VerticalAlignment.Center,
      Child = new TextBlock {
        Text = item.Code,
        FontFamily = new FontFamily("Consolas"),
        FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
        TextTrimming = TextTrimming.CharacterEllipsis,
        HorizontalAlignment = HorizontalAlignment.Center,
      }
    };
    ToolTipService.SetToolTip(pill, item.Code);
    Grid.SetColumn(pill, 0);
    grid.Children.Add(pill);

    string[] lines = item.Text.Split('\n');
    var previewPanel = new Grid { ColumnSpacing = 6, VerticalAlignment = VerticalAlignment.Center };
    previewPanel.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
    previewPanel.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
    var bodyText = new TextBlock {
      Text = lines[0],
      TextTrimming = TextTrimming.CharacterEllipsis,
      MaxLines = 1,
      VerticalAlignment = VerticalAlignment.Center,
    };
    Grid.SetColumn(bodyText, 0);
    previewPanel.Children.Add(bodyText);
    if (lines.Length > 1) {
      var badge = new Border {
        CornerRadius = new CornerRadius(4),
        Padding = new Thickness(6, 1, 6, 1),
        Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
        VerticalAlignment = VerticalAlignment.Center,
        Child = new TextBlock {
          Text = InterfaceLanguage.Text("%s 行").Replace("%s", lines.Length.ToString()),
          Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
          Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        }
      };
      Grid.SetColumn(badge, 1);
      previewPanel.Children.Add(badge);
    }
    Grid.SetColumn(previewPanel, 1);
    grid.Children.Add(previewPanel);

    var editBtn = new Button {
      Content = new SymbolIcon(Symbol.Edit),
      Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
      BorderThickness = new Thickness(0),
    };
    ToolTipService.SetToolTip(editBtn, InterfaceLanguage.Text("編輯"));
    AutomationProperties.SetName(editBtn, InterfaceLanguage.Text("編輯"));
    editBtn.Click += async (_, _) => await ShowSnippetEditorDialog(item);
    Grid.SetColumn(editBtn, 2);
    grid.Children.Add(editBtn);

    var delBtn = new Button {
      Content = new SymbolIcon(Symbol.Delete),
      Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
      BorderThickness = new Thickness(0),
    };
    ToolTipService.SetToolTip(delBtn, InterfaceLanguage.Text("刪除"));
    AutomationProperties.SetName(delBtn, InterfaceLanguage.Text("刪除"));
    delBtn.Click += (_, _) => SaveSnippets(snippets.Where(s => s.Code != item.Code).ToList());
    Grid.SetColumn(delBtn, 3);
    grid.Children.Add(delBtn);

    return grid;
  }

  private void OnSnippetsSearchChanged(object sender, TextChangedEventArgs e) => RenderSnippetsList();

  private async void OnAddSnippet(object sender, RoutedEventArgs e) => await ShowSnippetEditorDialog(null);

  private async Task ShowSnippetEditorDialog(SnippetEntry? existing) {
    var codeBox = new TextBox {
      Header = InterfaceLanguage.Text("代碼"),
      PlaceholderText = InterfaceLanguage.Text("例如 ad、mail、;addr"),
      FontFamily = new FontFamily("Consolas"),
      Text = existing?.Code ?? "",
    };
    var codeErr = new TextBlock {
      Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"],
      Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
      TextWrapping = TextWrapping.Wrap,
      Visibility = Visibility.Collapsed,
    };
    var textBox = new TextBox {
      Header = InterfaceLanguage.Text("範本內容"),
      AcceptsReturn = true,
      TextWrapping = TextWrapping.Wrap,
      Height = 140,
      Text = existing?.Text ?? "",
    };
    var textErr = new TextBlock {
      Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"],
      Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
      TextWrapping = TextWrapping.Wrap,
      Visibility = Visibility.Collapsed,
    };
    var retryBtn = new Button {
      Content = InterfaceLanguage.Text("重試"),
      Visibility = Visibility.Collapsed,
    };
    var content = new StackPanel { Spacing = 8, Width = 440 };
    content.Children.Add(codeBox);
    content.Children.Add(codeErr);
    content.Children.Add(textBox);
    content.Children.Add(textErr);
    content.Children.Add(retryBtn);

    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot,
      Title = InterfaceLanguage.Text(existing == null ? "新增文字範本" : "編輯文字範本"),
      Content = content,
      PrimaryButtonText = InterfaceLanguage.Text("儲存"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Primary,
    };

    string ValidateAndGetNormalized(out string? cErr, out string? tErr) {
      bool atLimit = existing == null && snippets.Count >= SnippetCountLimit();
      IntPtr errPtr = ValidateSnippetCodeText(codeBox.Text);
      cErr = atLimit
          ? InterfaceLanguage.Text("已達範本數量上限（5,000 筆）")
          : (errPtr != IntPtr.Zero ? InterfaceLanguage.Text(Marshal.PtrToStringUTF8(errPtr) ?? "") : null);
      string normalized = TakeComUtf8(NormalizeSnippetCodeText(codeBox.Text)) ?? codeBox.Text.Trim().ToLowerInvariant();
      if (cErr == null && normalized != existing?.Code && snippets.Any(s => s.Code == normalized)) {
        cErr = InterfaceLanguage.Text("代碼「%s」已存在").Replace("%s", normalized);
      }
      string body = textBox.Text.ReplaceLineEndings("\n");
      IntPtr tPtr = ValidateSnippetBodyText(body);
      tErr = tPtr != IntPtr.Zero ? InterfaceLanguage.Text(Marshal.PtrToStringUTF8(tPtr) ?? "") : null;
      return normalized;
    }

    void UpdateValidation() {
      bool atLimit = existing == null && snippets.Count >= SnippetCountLimit();
      ValidateAndGetNormalized(out string? cErr, out string? tErr);
      codeErr.Text = cErr ?? "";
      codeErr.Visibility = (atLimit || !string.IsNullOrEmpty(codeBox.Text)) && cErr != null ? Visibility.Visible : Visibility.Collapsed;
      textErr.Text = tErr ?? "";
      textErr.Visibility = !string.IsNullOrEmpty(textBox.Text) && tErr != null ? Visibility.Visible : Visibility.Collapsed;
      retryBtn.Visibility = snippetsLoaded ? Visibility.Collapsed : Visibility.Visible;
      dialog.IsPrimaryButtonEnabled = snippetsLoaded && cErr == null && tErr == null;
    }

    retryBtn.Click += (_, _) => {
      ReloadSnippets();
      UpdateValidation();
      if (!snippetsLoaded) {
        textErr.Text = SnippetsWarning.Message;
        textErr.Visibility = Visibility.Visible;
      }
    };
    codeBox.TextChanged += (_, _) => UpdateValidation();
    textBox.TextChanged += (_, _) => UpdateValidation();
    UpdateValidation();

    dialog.PrimaryButtonClick += (_, args) => {
      if (!snippetsLoaded) {
        args.Cancel = true;
        return;
      }
      string normalized = ValidateAndGetNormalized(out string? cErr, out string? tErr);
      if (cErr != null || tErr != null) {
        args.Cancel = true;
        return;
      }
      string body = textBox.Text.ReplaceLineEndings("\n");
      var updated = snippets.ToList();
      if (existing != null) {
        int idx = updated.FindIndex(s => s.Code == existing.Code);
        if (idx >= 0) updated[idx] = new SnippetEntry(normalized, body);
        else updated.Add(new SnippetEntry(normalized, body));
      } else {
        updated.Add(new SnippetEntry(normalized, body));
      }
      if (!SaveSnippets(updated)) {
        string err = SnippetsWarning.Message;
        UpdateValidation();
        textErr.Text = err;
        textErr.Visibility = Visibility.Visible;
        args.Cancel = true;
      }
    };

    await dialog.ShowAsync();
  }

  private async void OnImportSnippetsCsv(object sender, RoutedEventArgs e) {
    var picker = new FileOpenPicker(AppWindow.Id);
    picker.FileTypeFilter.Add(".csv");
    PickFileResult? picked = await picker.PickSingleFileAsync();
    if (picked == null) return;

    string? csvText;
    try {
      IntPtr bytesPtr = ReadCsvImportBytes(picked.Path, out IntPtr errKeyPtr);
      csvText = TakeComUtf8(bytesPtr);
      if (csvText == null) {
        string errKey = errKeyPtr != IntPtr.Zero ? (Marshal.PtrToStringUTF8(errKeyPtr) ?? "無法讀取文字範本") : "無法讀取文字範本";
        SnippetsWarning.Message = InterfaceLanguage.Text(errKey);
        SnippetsWarning.IsOpen = true;
        return;
      }
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      SnippetsWarning.Message = InterfaceLanguage.Text("無法讀取文字範本");
      SnippetsWarning.IsOpen = true;
      return;
    }

    bool skipHeader = DetectSnippetCsvHeaderText(csvText) != 0;
    CsvPreviewResult? initial = ParseCsvPreviewJson(TakeComUtf8(WithSnippetArrays(
        snippets, (codes, texts, count) => PreviewSnippetsCsvJson(csvText, codes, texts, count, skipHeader ? 1 : 0))));
    if (initial == null || initial.Status != 0) {
      SnippetsWarning.Message = InterfaceLanguage.Text(string.IsNullOrEmpty(initial?.Error) ? "無法讀取文字範本" : initial.Error);
      SnippetsWarning.IsOpen = true;
      return;
    }

    var summaryText = new TextBlock { TextWrapping = TextWrapping.Wrap, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] };
    var headerCheck = new CheckBox { Content = InterfaceLanguage.Text("略過首列標題"), IsChecked = skipHeader };
    var policyBox = new ComboBox {
      Header = InterfaceLanguage.Text("遇到重複代碼時的處理方式"),
      MinWidth = 260,
      SelectedIndex = 0,
    };
    policyBox.Items.Add(InterfaceLanguage.Text("略過重複（保留現有）"));
    policyBox.Items.Add(InterfaceLanguage.Text("覆蓋現有項目"));
    policyBox.Items.Add(InterfaceLanguage.Text("取代全部現有範本"));
    var replaceWarn = new InfoBar {
      Severity = InfoBarSeverity.Warning,
      IsClosable = false,
      Message = InterfaceLanguage.Text("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。").Replace("%s", snippets.Count.ToString()),
      IsOpen = false,
    };
    var retryImportBtn = new Button {
      Content = InterfaceLanguage.Text("重試"),
      Visibility = Visibility.Collapsed,
    };
    var rowsPanel = new StackPanel { Spacing = 4 };
    var scroll = new ScrollViewer { Content = rowsPanel, Height = 240 };

    var content = new StackPanel { Spacing = 10, Width = 500 };
    content.Children.Add(summaryText);
    content.Children.Add(headerCheck);
    content.Children.Add(policyBox);
    content.Children.Add(replaceWarn);
    content.Children.Add(retryImportBtn);
    content.Children.Add(scroll);

    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot,
      Title = InterfaceLanguage.Text("匯入 CSV 預覽") + " — " + Path.GetFileName(picked.Path),
      Content = content,
      PrimaryButtonText = InterfaceLanguage.Text("儲存"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Primary,
    };

    void RefreshPreview() {
      bool skip = headerCheck.IsChecked == true;
      int policy = Math.Max(0, policyBox.SelectedIndex);
      if (!snippetsLoaded) {
        rowsPanel.Children.Clear();
        replaceWarn.Severity = InfoBarSeverity.Error;
        replaceWarn.Message = SnippetsWarning.Message;
        replaceWarn.IsOpen = true;
        retryImportBtn.Visibility = Visibility.Visible;
        dialog.IsPrimaryButtonEnabled = false;
        return;
      }
      retryImportBtn.Visibility = Visibility.Collapsed;
      replaceWarn.IsOpen = policy == 2 && snippets.Count > 0;
      var preview = ParseCsvPreviewJson(TakeComUtf8(WithSnippetArrays(
          snippets, (codes, texts, count) => PreviewSnippetsCsvJson(csvText, codes, texts, count, skip ? 1 : 0))));
      rowsPanel.Children.Clear();
      if (preview == null || preview.Status != 0) {
        summaryText.Text = InterfaceLanguage.Text(string.IsNullOrEmpty(preview?.Error) ? "無法讀取文字範本" : preview.Error);
        dialog.IsPrimaryButtonEnabled = false;
        return;
      }
      var parts = new List<string> { InterfaceLanguage.Text("可新增 %s 筆").Replace("%s", preview.AddCount.ToString()) };
      if (preview.DuplicateCount > 0) parts.Add(InterfaceLanguage.Text("代碼重複 %s 筆").Replace("%s", preview.DuplicateCount.ToString()));
      if (preview.ErrorCount > 0) parts.Add(InterfaceLanguage.Text("格式略過 %s 筆").Replace("%s", preview.ErrorCount.ToString()));
      summaryText.Text = string.Join(" · ", parts);

      int writeCount = policy == 0 ? preview.AddCount : preview.AddCount + preview.DuplicateCount;
      int resultingCount = policy == 2 ? (preview.AddCount + preview.DuplicateCount)
                                       : (snippets.Count + preview.AddCount);
      bool exceedsLimit = resultingCount > SnippetCountLimit();
      if (exceedsLimit) {
        replaceWarn.Severity = InfoBarSeverity.Error;
        replaceWarn.Message = InterfaceLanguage.Text("已達範本數量上限（5,000 筆）");
        replaceWarn.IsOpen = true;
      } else {
        replaceWarn.Severity = InfoBarSeverity.Warning;
        replaceWarn.Message = InterfaceLanguage.Text("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。")
            .Replace("%s", snippets.Count.ToString());
        replaceWarn.IsOpen = policy == 2 && snippets.Count > 0;
      }
      dialog.PrimaryButtonText = InterfaceLanguage.Text(policy == 2 ? "取代並匯入 %s 筆範本" : "匯入 %s 筆範本")
          .Replace("%s", writeCount.ToString());
      dialog.IsPrimaryButtonEnabled = writeCount > 0 && !exceedsLimit;

      foreach (var r in preview.Rows) {
        string status = r.Kind switch {
          0 => InterfaceLanguage.Text("新增"),
          1 => InterfaceLanguage.Text(policy == 0 ? "略過" : policy == 1 ? "覆蓋" : "取代"),
          _ => InterfaceLanguage.Text("錯誤"),
        };
        string detail = r.Kind == 2
            ? ReplaceArgs(InterfaceLanguage.Text("第 %s 行：%s"), r.Line.ToString(), InterfaceLanguage.Text(r.Error))
            : r.Text.Replace("\n", " ↵ ");
        var rowGrid = new Grid { ColumnSpacing = 8 };
        rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(56) });
        rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(88) });
        rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        var st = new TextBlock { Text = status, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold };
        var cd = new TextBlock { Text = string.IsNullOrEmpty(r.Code) ? "—" : r.Code, FontFamily = new FontFamily("Consolas"), TextTrimming = TextTrimming.CharacterEllipsis };
        var dt = new TextBlock { Text = detail, TextTrimming = TextTrimming.CharacterEllipsis };
        Grid.SetColumn(st, 0);
        Grid.SetColumn(cd, 1);
        Grid.SetColumn(dt, 2);
        rowGrid.Children.Add(st);
        rowGrid.Children.Add(cd);
        rowGrid.Children.Add(dt);
        rowsPanel.Children.Add(rowGrid);
      }
      int totalRows = preview.AddCount + preview.DuplicateCount + preview.ErrorCount;
      if (totalRows > preview.Rows.Count) {
        rowsPanel.Children.Add(new TextBlock {
          Text = InterfaceLanguage.Text("尚有 %s 筆未顯示").Replace("%s", (totalRows - preview.Rows.Count).ToString()),
          Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
          Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
          HorizontalAlignment = HorizontalAlignment.Center,
          Margin = new Thickness(0, 6, 0, 2),
        });
      }
    }

    retryImportBtn.Click += (_, _) => {
      ReloadSnippets();
      RefreshPreview();
    };
    headerCheck.Checked += (_, _) => RefreshPreview();
    headerCheck.Unchecked += (_, _) => RefreshPreview();
    policyBox.SelectionChanged += (_, _) => RefreshPreview();
    RefreshPreview();

    dialog.PrimaryButtonClick += (_, args) => {
      if (!snippetsLoaded) {
        replaceWarn.Severity = InfoBarSeverity.Error;
        replaceWarn.Message = SnippetsWarning.Message;
        replaceWarn.IsOpen = true;
        args.Cancel = true;
        return;
      }
      bool skip = headerCheck.IsChecked == true;
      int policy = Math.Max(0, policyBox.SelectedIndex);
      string? mergedJson = TakeComUtf8(WithSnippetArrays(
          snippets, (codes, texts, count) => ApplySnippetsCsvJson(csvText, codes, texts, count, skip ? 1 : 0, policy)));
      if (mergedJson == null) {
        replaceWarn.Severity = InfoBarSeverity.Error;
        replaceWarn.Message = StorageMessage("無法儲存文字範本");
        replaceWarn.IsOpen = true;
        args.Cancel = true;
        return;
      }
      if (!SaveSnippets(ParseSnippetsJson(mergedJson))) {
        string err = SnippetsWarning.Message;
        RefreshPreview();
        replaceWarn.Severity = InfoBarSeverity.Error;
        replaceWarn.Message = err;
        replaceWarn.IsOpen = true;
        args.Cancel = true;
      }
    };

    await dialog.ShowAsync();
  }

  private async void OnExportSnippetsCsv(object sender, RoutedEventArgs e) {
    var picker = new FileSavePicker(AppWindow.Id) { SuggestedFileName = "snippets" };
    picker.FileTypeChoices.Add(InterfaceLanguage.Text("CSV 檔案"), new List<string> { ".csv" });
    var picked = await picker.PickSaveFileAsync();
    if (picked == null) return;
    try {
      string? csv = TakeComUtf8(WithSnippetArrays(snippets, (codes, texts, count) => FormatSnippetsCsvText(codes, texts, count)));
      if (csv == null || WriteCsvExportBytes(picked.Path, csv) == 0) {
        SnippetsWarning.Message = InterfaceLanguage.Text("匯出失敗，請確認寫入權限後重試。");
        SnippetsWarning.IsOpen = true;
      }
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      SnippetsWarning.Message = InterfaceLanguage.Text("匯出失敗，請確認寫入權限後重試。");
      SnippetsWarning.IsOpen = true;
    }
  }

  private async void OnClearSnippets(object sender, RoutedEventArgs e) {
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot,
      Title = InterfaceLanguage.Text("清除所有文字範本？"),
      Content = InterfaceLanguage.Text("此操作無法復原。"),
      PrimaryButtonText = InterfaceLanguage.Text("清除"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Close,
    };
    if (await dialog.ShowAsync() == ContentDialogResult.Primary) {
      SaveSnippets([]);
    }
  }
}
