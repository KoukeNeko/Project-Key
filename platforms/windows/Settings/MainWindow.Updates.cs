using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  private static bool IsScoopInstalled() {
    string scoopDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "scoop", "apps", "project-key");
    return Directory.Exists(scoopDir);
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
        Content = InterfaceLanguage.Text("在 GitHub 查看完整發行說明"),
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
      if (rel.Version == Version.Text) header += InterfaceLanguage.Text("（目前版本）");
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

  // Checks GitHub releases directly (with User-Agent: ProjectKey) for both the latest release
  // and Traditional Chinese release notes. Non-Scoop users update via install.ps1 -Zip -Digest -Update.
  private async Task CheckForUpdate() {
    Update.Header = InterfaceLanguage.Text("正在檢查更新…");
    Update.Description = InterfaceLanguage.Text("目前版本 v") + $"{Version.Text}";
    Update.Content = new TextBlock { Text = InterfaceLanguage.Text("檢查中…") };
    UpdateWhatsNew.Visibility = Visibility.Collapsed;
    UpdateWhatsNew.Children.Clear();
    try {
      using var client = new HttpClient();
      client.DefaultRequestHeaders.UserAgent.ParseAdd("ProjectKey");  // GitHub rejects requests without one
      string payload = await client.GetStringAsync("https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30");
      using JsonDocument doc = JsonDocument.Parse(payload);
      var (newest, latest, history) = ParseReleases(doc.RootElement);
      PopulateReleaseHistory(history);
      if (System.Version.Parse(latest) <= System.Version.Parse(Version.Text)) {
        Update.Header = InterfaceLanguage.Text("已是最新版本 v") + $"{Version.Text}";
        Update.Description = InterfaceLanguage.Text("目前沒有可用的更新");
        var recheck = new Button { Content = InterfaceLanguage.Text("檢查更新") };
        recheck.Click += async (_, _) => await CheckForUpdate();
        Update.Content = recheck;
        return;
      }
      OfferUpdate(newest, latest, history);
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                    or KeyNotFoundException or ArgumentException or FormatException or RegexMatchTimeoutException) {
      Update.Header = InterfaceLanguage.Text("無法檢查更新");
      Update.Description = InterfaceLanguage.Text("無法連線至更新伺服器或達到查詢上限");
      var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
      var retry = new Button { Content = InterfaceLanguage.Text("重試") };
      retry.Click += async (_, _) => await CheckForUpdate();
      actions.Children.Add(retry);
      actions.Children.Add(new HyperlinkButton {
        Content = InterfaceLanguage.Text("下載頁"),
        NavigateUri = new Uri("https://github.com/KoukeNeko/Project-Key/releases"),
      });
      Update.Content = actions;
    }
  }

  // The newest version's release, its number, and the notes of every release listed.
  private static (JsonElement Newest, string Latest, List<ChangelogRelease> History) ParseReleases(JsonElement releases) {
    JsonElement? newestEl = null;
    string latest = "";
    var history = new List<ChangelogRelease>();
    foreach (JsonElement r in releases.EnumerateArray()) {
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
      ChangelogRelease? parsed = Changelog.ParseReleaseBody(body, ver, date, url);
      if (parsed is not null) history.Add(parsed);
    }
    if (newestEl is null || string.IsNullOrEmpty(latest)) throw new FormatException("No release found");
    return (newestEl.Value, latest, history);
  }

  private void OfferUpdate(JsonElement newest, string latest, List<ChangelogRelease> history) {
    Update.Header = InterfaceLanguage.Text("有新版本可更新 v") + $"{latest}";
    bool scoop = IsScoopInstalled();
    Update.Description = InterfaceLanguage.Text("目前版本 v") + $"{Version.Text} · {(InterfaceLanguage.Text(scoop ? "由 Scoop 管理" : "直接安裝（install.ps1 自動升級）"))}";
    ChangelogRelease? newer = history.Find(r => r.Version == latest);
    if (newer is not null) {
      UpdateWhatsNew.Children.Add(new TextBlock {
        Text = $"v{newer.Version} " + InterfaceLanguage.Text("新版有什麼"),
        Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
      });
      UpdateWhatsNew.Children.Add(BuildReleaseBody(newer));
      UpdateWhatsNew.Visibility = Visibility.Visible;
    }
    ModelsFile? zip = UpdateZip(newest, latest);
    var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
    if (scoop) {
      var copyScoop = new Button { Content = InterfaceLanguage.Text("複製 scoop 指令") };
      copyScoop.Click += (_, _) => {
        var pkg = new Windows.ApplicationModel.DataTransfer.DataPackage();
        pkg.SetText("scoop update project-key");
        Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(pkg);
        copyScoop.Content = InterfaceLanguage.Text("已複製");
      };
      actions.Children.Add(copyScoop);
    }
    if (zip is null) {  // a release without the zip, or without GitHub's digest for it: the page to download from
      string htmlUrl = newest.TryGetProperty("html_url", out JsonElement urlEl) && urlEl.ValueKind == JsonValueKind.String
          ? urlEl.GetString()!
          : $"https://github.com/KoukeNeko/Project-Key/releases/tag/v{latest}";
      if (!Uri.TryCreate(htmlUrl, UriKind.Absolute, out Uri? safeHtml) || safeHtml.Scheme != Uri.UriSchemeHttps) {
        safeHtml = new Uri($"https://github.com/KoukeNeko/Project-Key/releases/tag/v{latest}");
      }
      actions.Children.Add(new HyperlinkButton {
        Content = InterfaceLanguage.Text("下載") + " " + latest,
        NavigateUri = safeHtml,
      });
    } else {
      var button = new Button { Content = InterfaceLanguage.Text("更新到 ") + latest };
      button.Click += async (_, _) => await InstallUpdate(zip);
      actions.Children.Add(button);
    }
    Update.Content = actions;
  }

  // The release's zip for this machine; null without it, or without GitHub's digest for it.
  private static ModelsFile? UpdateZip(JsonElement release, string latest) {
    // The machine's, not this process's: an x64 copy on ARM64 moves to the native build.
    string arch = RuntimeInformation.OSArchitecture == Architecture.Arm64 ? "arm64" : "x64";
    string name = $"ProjectKey-{latest}-windows-{arch}.zip";
    if (release.TryGetProperty("assets", out JsonElement assetsEl) && assetsEl.ValueKind == JsonValueKind.Array) {
      foreach (JsonElement asset in assetsEl.EnumerateArray()) {
        if (asset.GetProperty("name").GetString() == name && asset.TryGetProperty("digest", out JsonElement digest) &&
            digest.ValueKind == JsonValueKind.String) {
          string dlUrl = asset.GetProperty("browser_download_url").GetString()!;
          if (dlUrl.StartsWith("https://")) {
            return new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, dlUrl);
          }
        }
      }
    }
    return null;
  }

  private static readonly string UpdateFolder = Path.Combine(Path.GetTempPath(), "ProjectKey-update");

  // Downloads the release, then runs the installed install.ps1 on its zip: elevated, that copies the
  // zip where only administrators can write, checks its SHA-256 again and installs from there, so
  // nothing in the user's writable %TEMP% runs elevated. It stops this window and the engine server,
  // installs, and starts both again.
  private async Task InstallUpdate(ModelsFile zip) {
    var status = new TextBlock { Text = InterfaceLanguage.Text("下載中 0%") };
    Update.Header = InterfaceLanguage.Text("正在更新…");
    Update.Description = InterfaceLanguage.Text("正在下載更新檔案…");
    Update.Content = status;
    UpdateWhatsNew.Visibility = Visibility.Collapsed;
    UpdateProgress.IsIndeterminate = false;
    UpdateProgress.Value = 0;
    UpdateProgress.Visibility = Visibility.Visible;
    var progress = new Progress<long>(done => {
      long pct = zip.Size > 0 ? Math.Min(100, done * 100 / zip.Size) : 0;
      status.Text = InterfaceLanguage.Text("下載中 ") + $"{pct}%";
      UpdateProgress.Value = pct;
    });
    try {
      if (Directory.Exists(UpdateFolder)) Directory.Delete(UpdateFolder, true);
      await Task.Run(() => Download([zip], UpdateFolder, progress));
      status.Text = InterfaceLanguage.Text("安裝中…");
      Update.Description = InterfaceLanguage.Text("正在驗證 SHA-256 並安裝更新（可能需要系統管理員權限）…");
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
      // No shell: each argument is passed on its own, to the installed script.
      using Process install = Process.Start(start)!;  // nosemgrep
      await install.WaitForExitAsync();
      // Still running: install.ps1 stopped before it replaced anything, as when the administrator prompt is declined.
      UpdateProgress.Visibility = Visibility.Collapsed;
      Update.Header = InterfaceLanguage.Text("無法完成更新");
      Update.Description = InterfaceLanguage.Text("安裝已取消或失敗，請重試");
      Update.Content = new TextBlock { Text = InterfaceLanguage.Text("無法更新") };
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException or UnauthorizedAccessException
                                    or InvalidDataException or System.ComponentModel.Win32Exception) {
      UpdateProgress.Visibility = Visibility.Collapsed;
      Update.Header = InterfaceLanguage.Text("無法完成更新");
      Update.Description = InterfaceLanguage.Text("下載或安裝失敗，請重試");
      Update.Content = new TextBlock { Text = InterfaceLanguage.Text("無法更新") };
    }
  }
}
