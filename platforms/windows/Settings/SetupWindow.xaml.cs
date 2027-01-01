using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace ProjectKey.Settings;

// The installer and uninstaller (installer-preview.html). ProjectKeySetup.exe opens it with the release it
// unpacked (--setup), Apps & Features with --uninstall. install.ps1 and uninstall.ps1 -Setup do the work
// and report through their exit codes; after installing, this window adds the keyboard to the user's list.
public sealed partial class SetupWindow : Window {
  private static readonly string Installed = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Project Key");  // install.ps1's $Dest
  private const int Declined = 1223;  // the scripts' exit code when the administrator prompt is declined (ERROR_CANCELLED)
  private const string Stale = "these apps load the new text service when they restart: ";  // install.ps1 prints it before their names
  private readonly string? package;
  private string[] steps = [];
  private bool busy;
  private Action? onLeft, onSecond, onMain;

  public SetupWindow(string? package) {
    this.package = package;
    InitializeComponent();
    AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "ProjectKey.ico"));
    ExtendsContentIntoTitleBar = true;
    SetTitleBar(TitleBar);
    if (AppWindow.Presenter is OverlappedPresenter presenter) {
      presenter.IsResizable = false;
      presenter.IsMaximizable = false;
    }
    WindowFit.Follow(this, Root, 660);
    // Closing would leave the script running unseen, with its result unreported.
    AppWindow.Closing += (_, e) => e.Cancel = busy;
    LeftButton.Click += (_, _) => onLeft?.Invoke();
    SecondButton.Click += (_, _) => onSecond?.Invoke();
    MainButton.Click += (_, _) => onMain?.Invoke();
    // Apps & Features has already asked whether to remove it.
    if (package == null) DispatcherQueue.TryEnqueue(Remove);
    else Start();
  }

  private void Start() {
    if (Environment.OSVersion.Version.Build < 22000) {
      Problem("無法安裝", "Project Key 需要 Windows 11。", null, null);
      return;
    }
    // An x64 setup also runs on ARM64, emulated, but would install a text service ARM64 apps cannot load.
    if (RuntimeInformation.ProcessArchitecture != RuntimeInformation.OSArchitecture) {
      Problem("無法安裝", $"這台電腦需要 {(RuntimeInformation.OSArchitecture == Architecture.Arm64 ? "ARM64" : "x64")} 版的安裝程式。", null, null);
      return;
    }
    Version? installed = VersionOf(Path.Combine(Installed, "ProjectKey.dll"));
    Version offered = VersionOf(Path.Combine(package!, "ProjectKey.dll"))!;
    if (installed == null) {
      Show("安裝 Project Key", "用注音或拼音輸入整句話，依上下文選字。", ("安裝", () => Install(null)), ("取消", Close));
      ShowNote("安裝需要系統管理員權限。");
    } else if (installed < offered) {
      Show("更新 Project Key", $"目前版本 v{installed}", ($"更新到 v{offered}", () => Install(offered)), ("取消", Close));
      ShowNote("安裝需要系統管理員權限。");
    } else {
      Show("已安裝 Project Key", $"目前版本 v{installed}", ("重新安裝", () => Install(null)), ("取消", Close), ("移除", ConfirmRemove));
    }
  }

  // update: the version an update brings, which the finished page shows.
  private async void Install(Version? update) {
    Busy(update != null ? "正在更新 Project Key" : "正在安裝 Project Key", update != null ? "更新中…" : "安裝中…", ["註冊輸入法", "加入鍵盤清單"]);
    string zipPath = Path.Combine(package!, "package.zip");
    string installedScript = Path.Combine(Installed, "install.ps1");
    string scriptPath = File.Exists(installedScript) ? installedScript : Path.Combine(package!, "install.ps1");
    (int code, string output) result;
    if (File.Exists(zipPath)) {
      string digest;
      try {
        byte[] hash = await Task.Run(() => {
          using var stream = File.OpenRead(zipPath);
          return System.Security.Cryptography.SHA256.HashData(stream);
        });
        digest = "sha256:" + Convert.ToHexString(hash).ToLowerInvariant();
      } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
        busy = false;
        Problem("無法安裝", null, ex.Message, () => Install(update));
        return;
      }
      result = await RunScript(scriptPath, "-Zip", zipPath, "-Digest", digest, "-Setup");
    } else {
      result = await RunScript(scriptPath, "-Source", package!, "-Setup");
    }
    var (code, output) = result;
    if (code != 0) {
      busy = false;
      if (code == Declined) Problem("無法安裝", "未取得系統管理員權限，電腦沒有任何變更。", null, () => Install(update));
      else Problem("無法安裝", null, output, () => Install(update));
      return;
    }
    ShowSteps(1);
    bool added = WelcomeWindow.IsAdded() || WelcomeWindow.InstallLayoutOrTip(WelcomeWindow.Tip, 0);
    // This window may have loaded the old text service too; it is about to close.
    string[] stale = output.Split('\n').Where(line => line.StartsWith(Stale))
      .SelectMany(line => line[Stale.Length..].Trim().Split(", ")).Where(name => name != "ProjectKeySettings").ToArray();
    busy = false;
    if (!added) {
      Show(update != null ? "更新完成" : "安裝完成", null, ("開啟設定", OpenLanguageSettings), ("完成", Close));
      ShowBadge("", "SystemFillColorCautionBrush");  // Important
      Warning.Message = WelcomeWindow.AddFailed;
      Warning.IsOpen = true;
      return;
    }
    if (update != null) {
      Show("更新完成", $"目前版本 v{update}", ("完成", Close), ("更新摘要", () => { new WhatsNewWindow().Activate(); Close(); }));
    } else {
      Show("安裝完成", "Project Key 已加入鍵盤清單。", ("完成", Close), ("使用方向設定", () => { new WelcomeWindow().Activate(); Close(); }));
    }
    ShowBadge("", "SystemFillColorSuccessBrush");  // CheckMark
    if (update == null) {
      Shortcut.Visibility = Models.Visibility = Visibility.Visible;
      MainWindow.Start(() => MainWindow.CheckForReleases(MainWindow.ModelsReleases(Models), download: true));
    }
    if (stale.Length > 0) ShowNote($"以下程式重新開啟後才會使用新版：\n{string.Join("、", stale)}");
  }

  private void ConfirmRemove() {
    Show("移除 Project Key？", "將從鍵盤清單移除 Project Key，並刪除程式檔案。", ("移除", Remove), ("取消", Close));
    ShowNote("設定會保留，重新安裝後沿用。");
  }

  private async void Remove() {
    Busy("正在移除 Project Key", "移除中…", []);
    // The unpacked release has its own; Apps & Features runs this app from Program Files, beside the installed one.
    string scripts = package ?? Path.Combine(AppContext.BaseDirectory, "..");
    var (code, output) = await RunScript(Path.GetFullPath(Path.Combine(scripts, "uninstall.ps1")), "-Setup");
    busy = false;
    if (code == Declined) Problem("無法移除", "未取得系統管理員權限，程式檔案沒有刪除。", null, Remove);
    else if (code != 0) Problem("無法移除", null, output, Remove);
    else Show("已移除 Project Key", null, ("完成", Close));
  }

  // Resets the page to a heading, a body and up to three buttons; the Show* methods below add the rest.
  private void Show(string heading, string? body, (string Label, Action? Do) main, (string Label, Action Do)? second = null,
                    (string Label, Action Do)? left = null) {
    Heading.Text = heading;
    Body.Text = body ?? "";
    Body.Visibility = body != null ? Visibility.Visible : Visibility.Collapsed;
    Steps.Children.Clear();
    Progress.Visibility = Shortcut.Visibility = Models.Visibility = Note.Visibility = Details.Visibility = Badge.Visibility = Visibility.Collapsed;
    Warning.IsOpen = false;
    MainButton.Content = main.Label;
    MainButton.IsEnabled = main.Do != null;
    onMain = main.Do;
    SecondButton.Content = second?.Label;
    SecondButton.Visibility = second != null ? Visibility.Visible : Visibility.Collapsed;
    onSecond = second?.Do;
    LeftButton.Content = left?.Label;
    LeftButton.Visibility = left != null ? Visibility.Visible : Visibility.Collapsed;
    onLeft = left?.Do;
  }

  private void Busy(string heading, string label, string[] steps) {
    busy = true;
    Show(heading, null, (label, null));
    Progress.Visibility = Visibility.Visible;
    this.steps = steps;
    ShowSteps(0);
  }

  // Done, in progress, or not yet, as the welcome window marks its steps.
  private void ShowSteps(int current) {
    Steps.Children.Clear();
    for (int i = 0; i < steps.Length; i++) {
      var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
      if (i == current) {
        row.Children.Add(new ProgressRing { Width = 16, Height = 16, IsActive = true });
      } else {
        row.Children.Add(new FontIcon {
          FontSize = 16,
          Glyph = i < current ? "" : "",  // CompletedSolid, RadioBtnOff
          Foreground = (Brush)Application.Current.Resources[i < current ? "AccentFillColorDefaultBrush" : "TextFillColorTertiaryBrush"],
        });
      }
      row.Children.Add(new TextBlock { Text = steps[i], FontWeight = i == current ? Microsoft.UI.Text.FontWeights.SemiBold : Microsoft.UI.Text.FontWeights.Normal });
      Steps.Children.Add(row);
    }
  }

  private void ShowNote(string text) {
    Note.Text = text;
    Note.Visibility = Visibility.Visible;
  }

  private void ShowBadge(string glyph, string brush) {
    BadgeGlyph.Glyph = glyph;
    BadgeFill.Fill = (Brush)Application.Current.Resources[brush];
    Badge.Visibility = Visibility.Visible;
  }

  // details: what the script printed, under 詳細資料; retry: the action 重試 runs again, if any.
  private void Problem(string heading, string? body, string? details, Action? retry) {
    if (retry != null) Show(heading, body, ("重試", retry), ("取消", Close));
    else Show(heading, body, ("關閉", Close));
    ShowBadge("", "SystemFillColorCriticalBrush");  // Cancel
    if (!string.IsNullOrEmpty(details)) {
      DetailsText.Text = details;
      Details.Visibility = Visibility.Visible;
    }
  }

  private void OpenLanguageSettings() {
    Process.Start(new ProcessStartInfo("ms-settings:regionlanguage") { UseShellExecute = true });
    Close();
  }

  private static Version? VersionOf(string dll) {
    if (!File.Exists(dll)) return null;
    FileVersionInfo info = FileVersionInfo.GetVersionInfo(dll);
    return new Version(info.FileMajorPart, info.FileMinorPart, info.FileBuildPart);
  }

  // Runs a script with Windows PowerShell, as the settings window's updater does, and returns its exit code
  // and everything it printed.
  private static async Task<(int Code, string Output)> RunScript(string script, params string[] arguments) {
    // Windows PowerShell writes redirected output in the console's code page, CP950 on Taiwanese Windows.
    Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
    Encoding console = Encoding.GetEncoding(CultureInfo.CurrentCulture.TextInfo.OEMCodePage);
    var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe")) {
      UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
      StandardOutputEncoding = console, StandardErrorEncoding = console,
    };
    foreach (string argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script }.Concat(arguments)) {
      start.ArgumentList.Add(argument);
    }
    try {
      using Process process = Process.Start(start)!;
      Task<string> output = process.StandardOutput.ReadToEndAsync(), errors = process.StandardError.ReadToEndAsync();
      await process.WaitForExitAsync();
      return (process.ExitCode, (await output + await errors).Trim());
    } catch (Win32Exception ex) {
      return (-1, ex.Message);
    }
  }
}
