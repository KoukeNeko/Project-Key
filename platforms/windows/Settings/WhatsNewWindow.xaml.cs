using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.Win32;

namespace ProjectKey.Settings;

public sealed partial class WhatsNewWindow : Window {
  private const string SettingsKey = @"Software\ProjectKey";
  private const string LastSeenKey = "LastSeenVersion";
  private const string AutoShowKey = "ShowWhatsNewOnUpdate";

  private record Entry(string Title, string Detail, bool Local, bool IsFix);
  private record Section(string Title, List<Entry> Items);

  private readonly List<Section> sections = [];
  private bool localOnly = true;

  public WhatsNewWindow() {
    InitializeComponent();
    AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "ProjectKey.ico"));
    ExtendsContentIntoTitleBar = true;
    SetTitleBar(TitleBar);
    if (AppWindow.Presenter is OverlappedPresenter presenter) {
      presenter.IsResizable = false;
      presenter.IsMaximizable = false;
    }
    WindowFit.Follow(this, Root, 564);

    string current = CurrentVersion();
    string lastSeen = ReadText(LastSeenKey);
    AutoShowCheck.IsChecked = ReadInt(AutoShowKey, 1) != 0;

    Heading.Text = InterfaceLanguage.Text("已更新至 Project Key");
    DetailsHeading.Text = InterfaceLanguage.Text("查看完整修正與改進");
    GitHubLink.Content = InterfaceLanguage.Text("在 GitHub 查看完整發行說明");
    AutoShowCheck.Content = InterfaceLanguage.Text("更新後自動顯示");
    PrefsLink.Content = InterfaceLanguage.Text("偏好設定…");
    OkButton.Content = InterfaceLanguage.Text("知道了");

    LoadDigest(lastSeen, current);

    Closed += (_, _) => {
      WriteInt(AutoShowKey, AutoShowCheck.IsChecked == true ? 1 : 0);
      RecordCurrentVersion();
    };
  }

  public static string CurrentVersion() {
    string dll = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "ProjectKey.dll"));
    if (!File.Exists(dll)) dll = Environment.ProcessPath ?? "";
    if (string.IsNullOrEmpty(dll) || !File.Exists(dll)) return "";
    FileVersionInfo info = FileVersionInfo.GetVersionInfo(dll);
    return $"{info.FileMajorPart}.{info.FileMinorPart}.{info.FileBuildPart}";
  }

  public static void RecordCurrentVersion() {
    string current = CurrentVersion();
    if (string.IsNullOrEmpty(current)) return;
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(SettingsKey);
    key.SetValue(LastSeenKey, current, RegistryValueKind.String);
  }

  public static bool ShouldShowAuto() {
    if (ReadInt(AutoShowKey, 1) == 0) return false;
    string current = CurrentVersion();
    if (string.IsNullOrEmpty(current)) return false;
    string lastSeen = ReadText(LastSeenKey);
    if (string.IsNullOrEmpty(lastSeen)) return true;
    return IsNewer(current, lastSeen);
  }

  private static int ReadInt(string name, int fallback) {
    using RegistryKey? key = Registry.CurrentUser.OpenSubKey(SettingsKey);
    return key?.GetValue(name) is int value ? value : fallback;
  }

  private static void WriteInt(string name, int value) {
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(SettingsKey);
    key.SetValue(name, value, RegistryValueKind.DWord);
  }

  private static string ReadText(string name) {
    using RegistryKey? key = Registry.CurrentUser.OpenSubKey(SettingsKey);
    return key?.GetValue(name) as string ?? "";
  }

  private static int[] ParseNumbers(string v) {
    string s = v.StartsWith('v') ? v[1..] : v;
    string[] parts = s.Split('.');
    var nums = new int[parts.Length];
    for (int i = 0; i < parts.Length; i++) {
      if (!int.TryParse(parts[i], out nums[i])) return [];
    }
    return nums;
  }

  private static bool IsNewer(string a, string b) {
    int[] na = ParseNumbers(a), nb = ParseNumbers(b);
    if (na.Length == 0) return false;
    if (nb.Length == 0) return true;
    for (int i = 0; i < Math.Max(na.Length, nb.Length); i++) {
      int va = i < na.Length ? na[i] : 0, vb = i < nb.Length ? nb[i] : 0;
      if (va != vb) return va > vb;
    }
    return false;
  }

  private static bool IsIssueLine(string text) {
    string t = text.Trim();
    return t.StartsWith('#') && t.All(c => c is '#' or ' ' or ',' or '·' || char.IsDigit(c));
  }

  private static bool IsWindowsLocal(string text) {
    foreach (string tag in new[] { "macOS", "Windows", "Linux", "iOS" }) {
      if (text.StartsWith(tag + "｜", StringComparison.Ordinal)) return tag == "Windows";
    }
    return true;
  }

  private static Entry SplitEntry(string raw, bool local, bool isFix) {
    foreach (string sep in new[] { " — ", "：", ": " }) {
      int idx = raw.IndexOf(sep, StringComparison.Ordinal);
      if (idx > 0 && idx < 45) return new Entry(raw[..idx].Trim(), raw[(idx + sep.Length)..].Trim(), local, isFix);
    }
    return new Entry(raw, "", local, isFix);
  }

  // The releases since the version last seen, at most five; without one, the current release.
  private static List<ChangelogRelease> ReleasesSince(string lastSeen, string current) {
    List<ChangelogRelease> releases = Changelog.Bundled();
    var included = new List<ChangelogRelease>();
    int limit = string.IsNullOrEmpty(lastSeen) ? 1 : 5;
    foreach (ChangelogRelease release in releases) {
      if (!string.IsNullOrEmpty(current) && IsNewer(release.Version, current)) continue;
      if (!string.IsNullOrEmpty(lastSeen) && !IsNewer(release.Version, lastSeen)) break;
      included.Add(release);
      if (included.Count >= limit) break;
    }
    if (included.Count == 0 && releases.Count > 0) included.Add(releases[0]);
    return included;
  }

  private void LoadDigest(string lastSeen, string current) {
    List<ChangelogRelease> included = ReleasesSince(lastSeen, current);
    if (included.Count == 0) {
      VersionBadge.Text = string.IsNullOrEmpty(current) ? "" : $"v{current}";
      Summary.Visibility = Visibility.Collapsed;
      HighlightsList.Children.Add(new TextBlock { Margin = new Thickness(14), Text = InterfaceLanguage.Text("本次更新沒有可顯示的摘要。") });
      DetailsExpander.Visibility = Visibility.Collapsed;
      return;
    }

    ShowHeading(included, lastSeen);
    ShowHighlights(CollectSections(included));
    ShowDetails(included[0].Url);
  }

  private void ShowHeading(List<ChangelogRelease> included, string lastSeen) {
    ChangelogRelease newest = included[0];
    string fromVer = !string.IsNullOrEmpty(lastSeen) && IsNewer(newest.Version, lastSeen) ? $"v{lastSeen}" : "";
    VersionBadge.Text = included.Count > 1 && !string.IsNullOrEmpty(fromVer) ? $"{fromVer} → v{newest.Version}" : $"v{newest.Version}";
    var subParts = new List<string>();
    if (included.Count > 1) subParts.Add(InterfaceLanguage.Text("涵蓋 %s 個版本更新").Replace("%s", included.Count.ToString()));
    else if (!string.IsNullOrEmpty(fromVer)) subParts.Add(InterfaceLanguage.Text("從 %s 升級").Replace("%s", fromVer));
    if (!string.IsNullOrEmpty(newest.Date)) subParts.Add(newest.Date);
    SubHeading.Text = string.Join(" · ", subParts);
    SubHeading.Visibility = subParts.Count > 0 ? Visibility.Visible : Visibility.Collapsed;

    Summary.Text = newest.Summary;
    Summary.Visibility = string.IsNullOrEmpty(newest.Summary) ? Visibility.Collapsed : Visibility.Visible;
  }

  // Fills sections with every entry, and returns the ones for this platform that lead: features, then fixes.
  private IEnumerable<Entry> CollectSections(List<ChangelogRelease> included) {
    var features = new List<Entry>();
    var fixes = new List<Entry>();
    foreach (var rel in included) {
      foreach (ChangelogSection section in rel.Sections) {
        bool isFix = section.Title.Contains("修正") || section.Title.Contains("安全");
        bool isMaint = section.Title.Contains("維護") || section.Title.Contains("測試");
        var entries = new List<Entry>();
        foreach (string raw in section.Items) {
          if (IsIssueLine(raw)) continue;
          bool isHeadline = raw.Contains(" — ") || raw.Contains("：") || raw.Contains("｜");
          bool local = IsWindowsLocal(raw);
          Entry entry = SplitEntry(raw, local, isFix);
          if (isHeadline || entries.Count == 0) {
            entries.Add(entry);
            if (local && !isMaint && !string.IsNullOrEmpty(entry.Title)) {
              if (!isFix) features.Add(entry); else fixes.Add(entry);
            }
          }
        }
        if (entries.Count > 0) sections.Add(new Section(included.Count > 1 ? $"v{rel.Version} · {section.Title}" : section.Title, entries));
      }
    }
    return features.Concat(fixes);
  }

  private void ShowHighlights(IEnumerable<Entry> entries) {
    var highlights = entries.Take(3).ToList();
    for (int i = 0; i < highlights.Count; i++) {
      Entry h = highlights[i];
      var row = new StackPanel {
        Padding = new Thickness(14, 12, 14, 12),
        Spacing = 3,
        BorderThickness = new Thickness(0, i > 0 ? 1 : 0, 0, 0),
        BorderBrush = (Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
      };
      row.Children.Add(new TextBlock { Text = h.Title, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, TextWrapping = TextWrapping.Wrap });
      if (!string.IsNullOrEmpty(h.Detail)) {
        row.Children.Add(new TextBlock {
          Text = h.Detail,
          FontSize = 13,
          Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
          TextWrapping = TextWrapping.Wrap,
        });
      }
      HighlightsList.Children.Add(row);
    }
  }

  private void ShowDetails(string url) {
    int totalCount = sections.Sum(section => section.Items.Count);
    int localCount = sections.Sum(section => section.Items.Count(entry => entry.Local));
    if (totalCount == 0) {
      DetailsExpander.Visibility = Visibility.Collapsed;
      return;
    }
    DetailsCount.Text = localCount < totalCount
      ? ReplacePair(InterfaceLanguage.Text("本機 %s 項 · 共 %s 項"), localCount.ToString(), totalCount.ToString())
      : InterfaceLanguage.Text("%s 項").Replace("%s", totalCount.ToString());
    FilterLocal.Content = $"{InterfaceLanguage.Text("共通與本機")} {localCount}";
    FilterAll.Content = $"{InterfaceLanguage.Text("全部平台")} {totalCount}";
    if (Uri.TryCreate(url, UriKind.Absolute, out Uri? uri) && uri.Scheme == Uri.UriSchemeHttps) {
      GitHubLink.NavigateUri = uri;
      GitHubLink.Visibility = Visibility.Visible;
    }
    PopulateDetails();
  }

  private static string ReplacePair(string template, string a, string b) {
    int p = template.IndexOf("%s", StringComparison.Ordinal);
    if (p >= 0) template = template[..p] + a + template[(p + 2)..];
    p = template.IndexOf("%s", StringComparison.Ordinal);
    if (p >= 0) template = template[..p] + b + template[(p + 2)..];
    return template;
  }

  private void PopulateDetails() {
    DetailsList.Children.Clear();
    foreach (Section sec in sections) {
      var shown = localOnly ? sec.Items.Where(e => e.Local).ToList() : sec.Items;
      if (shown.Count == 0) continue;
      DetailsList.Children.Add(new TextBlock {
        Text = sec.Title,
        FontSize = 12,
        FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
        Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
      });
      foreach (Entry item in shown) {
        string text = string.IsNullOrEmpty(item.Detail) ? $"• {item.Title}" : $"• {item.Title}：{item.Detail}";
        DetailsList.Children.Add(new TextBlock {
          Text = text,
          FontSize = 12.5,
          Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
          TextWrapping = TextWrapping.Wrap,
        });
      }
    }
  }

  private void OnFilterClick(object sender, RoutedEventArgs e) {
    if (sender is not ToggleButton btn) return;
    localOnly = (string)btn.Tag == "local";
    FilterLocal.IsChecked = localOnly;
    FilterAll.IsChecked = !localOnly;
    PopulateDetails();
  }

  private void OnSettings(object sender, RoutedEventArgs e) => new MainWindow().Activate();
  private void OnOk(object sender, RoutedEventArgs e) => Close();
}
