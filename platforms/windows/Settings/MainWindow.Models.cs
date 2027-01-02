using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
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
      if (IsReleaseDate(version) && version == Path.GetFileName(dir) && string.CompareOrdinal(version, ModelsVersion(newest)) > 0) newest = dir;
    }
    return newest;
  }

  private static TextBlock InstalledModelsText() {
    string dir = ModelsInUse();
    string version = ModelsVersion(dir);
    bool installed = File.Exists(Path.Combine(dir, "bigram.bin")) && File.Exists(Path.Combine(dir, "chars.bin"));
    return new TextBlock { Text = !installed ? InterfaceLanguage.Text("未安裝") : version != "" ? version : InterfaceLanguage.Text("已安裝") };
  }

  // A model downloaded apart from the models that nothing installs: a speech model
  // (core/engine/speech/SpeechModel.h), in a folder of its own, from <Prefix>YYYY-MM-DD releases with all its files.
  internal sealed record AddOn(string Folder, string Prefix, string[] Files, string RemoveTitle, string RemoveBody);

  // The speech models Setting::kSpeechModel chooses between, in SpeechFolder's folders (core/engine/controller/Controller.h).
  internal static readonly AddOn BlackBearModel =
      new(UserFolder("blackbear"), "blackbear-", ["speech.gguf", "speech-encoder.gguf"], "移除台灣黑熊？", "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。");
  internal static readonly AddOn QwenModel =
      new(UserFolder("speech"), "speech-", ["speech.gguf", "speech-encoder.gguf"], "移除 Qwen3-ASR？", "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。");
  [System.Runtime.InteropServices.DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [System.Runtime.InteropServices.DefaultDllImportSearchPaths(System.Runtime.InteropServices.DllImportSearchPath.AssemblyDirectory)]
  [return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPUTF8Str)]
  private static extern string? OcrModelManifest();

  [System.Runtime.InteropServices.DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [System.Runtime.InteropServices.DefaultDllImportSearchPaths(System.Runtime.InteropServices.DllImportSearchPath.AssemblyDirectory)]
  [return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPUTF8Str)]
  private static extern string? ModelsReleasePrefix();

  [System.Runtime.InteropServices.DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [System.Runtime.InteropServices.DefaultDllImportSearchPaths(System.Runtime.InteropServices.DllImportSearchPath.AssemblyDirectory)]
  [return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPUTF8Str)]
  private static extern string? ModelsRequiredFiles();

  [System.Runtime.InteropServices.DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [System.Runtime.InteropServices.DefaultDllImportSearchPaths(System.Runtime.InteropServices.DllImportSearchPath.AssemblyDirectory)]
  [return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPUTF8Str)]
  private static extern string? ShanjieModelManifest();

  [System.Runtime.InteropServices.DllImport("ProjectKeyStats.dll", ExactSpelling = true, CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
  [System.Runtime.InteropServices.DefaultDllImportSearchPaths(System.Runtime.InteropServices.DllImportSearchPath.AssemblyDirectory)]
  [return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPUTF8Str)]
  private static extern string? InstalledShanjieModelVersion(string userDataDir);

  [System.Runtime.InteropServices.DllImport("ProjectKeyStats.dll", ExactSpelling = true, CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
  [System.Runtime.InteropServices.DefaultDllImportSearchPaths(System.Runtime.InteropServices.DllImportSearchPath.AssemblyDirectory)]
  [return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPUTF8Str)]
  private static extern string? ImportShanjieModelDir(string srcDir, string userDataDir);

  private static AddOn LoadOcrModel() {
    string[] parts = (OcrModelManifest() ?? throw new InvalidOperationException("OcrModelManifest")).Split('\t');
    return new(UserFolder(parts[0]), parts[1], parts[2..], "移除本機 OCR 模型？",
               "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。");
  }

  internal static readonly AddOn OcrModel = LoadOcrModel();

  // The newest release of it this window downloaded, chosen as for the models; empty when there is none.
  private static string AddOnVersion(AddOn addOn) {
    string newest = "";
    foreach (string dir in Directory.Exists(addOn.Folder) ? Directory.GetDirectories(addOn.Folder) : []) {
      string version = ModelsVersion(dir);
      if (version != "" && version == Path.GetFileName(dir) && string.CompareOrdinal(version, newest) > 0) newest = version;
    }
    return newest;
  }

  // What a release is named after its prefix, and its folder: YYYY-MM-DD.
  private static bool IsReleaseDate(string name) =>
      DateOnly.TryParseExact(name, "yyyy-MM-dd", CultureInfo.InvariantCulture, DateTimeStyles.None, out _);

  private static bool IsModelPartial(string dir) =>
      Path.GetExtension(dir) == ".partial" && IsReleaseDate(Path.GetFileNameWithoutExtension(dir));

  private static bool HasPartialDownload(string folder) {
    try {
      return Directory.Exists(folder) && Directory.EnumerateDirectories(folder, "*.partial").Any(IsModelPartial);
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
  }

  private static string AddOnStatus(AddOn addOn) {
    string version = AddOnVersion(addOn);
    if (version != "") return InterfaceLanguage.Text("已下載 ") + version;
    return InterfaceLanguage.Text(HasPartialDownload(addOn.Folder) ? "下載未完成" : "未下載");
  }

  private record ModelsFile(string Name, long Size, string Digest, string Url);

  // A card offering downloads from GitHub releases named <prefix>YYYY-MM-DD with all the required files:
  // the models, or the advanced model, in this window or the welcome window. Around puts what the
  // card shows beside the rest of it.
  internal sealed record Releases(CommunityToolkit.WinUI.Controls.SettingsCard Card, string Prefix, string[] Required, string Folder, Func<string> InUse,
                                 Func<UIElement> Installed, Func<UIElement, UIElement> Around);

  // Loaded from core/engine/model/Models.h via ProjectKeyStats.dll.
  private static readonly string ModelsPrefix =
      ModelsReleasePrefix() ?? throw new InvalidOperationException("ModelsReleasePrefix");
  private static readonly string[] ModelsRequired =
      (ModelsRequiredFiles() ?? throw new InvalidOperationException("ModelsRequiredFiles")).Split('\t');

  internal static Releases ModelsReleases(CommunityToolkit.WinUI.Controls.SettingsCard card) =>
      new(card, ModelsPrefix, ModelsRequired, DownloadedModels, () => ModelsVersion(ModelsInUse()),
          InstalledModelsText, shown => shown);

  // Its version or the newer one offered, and 移除 once one is downloaded.
  internal static Releases AddOnReleases(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn) =>
      new(card, addOn.Prefix, addOn.Files, addOn.Folder, () => AddOnVersion(addOn),
          () => new TextBlock { Text = AddOnStatus(addOn) }, shown => WithRemove(card, addOn, shown));

  // Told each time an add-on's card shows its state, which a download or removal may have changed.
  private static Action? AddOnShown;

  private static bool HasResidualFiles(string folder) {
    try {
      return Directory.Exists(folder) && Directory.EnumerateFileSystemEntries(folder).Any();
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
  }

  private static UIElement WithRemove(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn, UIElement shown) {
    AddOnShown?.Invoke();
    if (AddOnVersion(addOn) == "" && !HasPartialDownload(addOn.Folder) && !HasResidualFiles(addOn.Folder)) return shown;
    var remove = new Button { Content = InterfaceLanguage.Text("移除") };
    remove.Click += async (_, _) => await RemoveAddOn(card, addOn);
    var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12 };
    row.Children.Add(shown);
    row.Children.Add(remove);
    return row;
  }

  // Removes every one of it downloaded and has the server drop it, then offers the newest again.
  private static async Task RemoveAddOn(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn) {
    var dialog = new ContentDialog {
      XamlRoot = card.XamlRoot,
      Title = InterfaceLanguage.Text(addOn.RemoveTitle),
      Content = InterfaceLanguage.Text(addOn.RemoveBody),
      PrimaryButtonText = InterfaceLanguage.Text("移除"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Close,
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    try {
      // The server keeps the model's file open. Without its version file a folder is no longer one to
      // load (core/engine/model/Models.h), so the server lets go of it on Request::kReloadSpeech, and then it can go.
      using var lease = LockModels(addOn.Folder);
      foreach (string dir in Directory.Exists(addOn.Folder) ? Directory.GetDirectories(addOn.Folder) : []) {
        File.Delete(Path.Combine(dir, "models-version.txt"));
      }
      await SendToServer((byte)(addOn.Prefix == OcrModel.Prefix ? 32 : 29));  // Protocol.h: Request::kReloadOcr, kReloadSpeech
      for (int attempt = 0; ; attempt++) {
        try {
          if (Directory.Exists(addOn.Folder)) Directory.Delete(addOn.Folder, true);
          break;
        } catch (Exception ex) when ((ex is IOException or UnauthorizedAccessException) && attempt < 20) {
          await Task.Delay(250);  // the server unloads it on a thread of its own
        }
      }
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      card.Content = WithRemove(card, addOn, new TextBlock { Text = InterfaceLanguage.Text("無法移除") });
      return;
    }
    await CheckForReleases(AddOnReleases(card, addOn));
  }

  private static void ShowRetry(Releases release, bool checking) {
    if (checking && (release.Prefix == ModelsPrefix || release.InUse() != "")) return;
    var panel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
    if (checking) panel.Children.Add(release.Installed());
    var retry = new Button { Content = InterfaceLanguage.Text(checking ? "檢查失敗，重試" : "下載失敗，重試") };
    retry.Click += async (_, _) => await CheckForReleases(release);
    panel.Children.Add(retry);
    release.Card.Content = release.Around(panel);
  }

  // Starts what nothing waits for. A failure it does not handle surfaces as an event handler's would.
  internal static void Start(Func<Task> work) {
    Action run = async () => await work();
    run();
  }

  // The newest such release, offered when newer than the one in use, or with download downloaded at
  // once. GitHub gives each file's SHA-256.
  internal static async Task CheckForReleases(Releases releasesOf, bool download = false) {
    releasesOf.Card.Content = releasesOf.Around(releasesOf.Installed());
      // shortcut: add-on releases are found only within the newest 100, GitHub's page limit; page through once one falls further back.
    try {
      using var client = new HttpClient();
      client.DefaultRequestHeaders.UserAgent.ParseAdd("ProjectKey");
      using JsonDocument releases = JsonDocument.Parse(
          await client.GetStringAsync("https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=100"));
      string newestTag = "";
      List<ModelsFile> newestFiles = [];
      foreach (JsonElement release in releases.RootElement.EnumerateArray()) {
        string tag = release.GetProperty("tag_name").GetString()!;
        if (!tag.StartsWith(releasesOf.Prefix) || release.GetProperty("draft").GetBoolean() || string.CompareOrdinal(tag, newestTag) <= 0) continue;
        // The metadata is fetched: the date and file names become paths, so they must stay inside the folder.
        if (!IsReleaseDate(tag[releasesOf.Prefix.Length..])) continue;
        var files = new List<ModelsFile>();
        foreach (JsonElement asset in release.GetProperty("assets").EnumerateArray()) {
          if (asset.TryGetProperty("digest", out JsonElement digest) && digest.ValueKind == JsonValueKind.String) {
            string name = asset.GetProperty("name").GetString()!, url = asset.GetProperty("browser_download_url").GetString()!;
            if (name.IndexOfAny(['/', '\\', ':']) >= 0 || name.Contains("..") || !url.StartsWith("https://")) continue;
            files.Add(new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, url));
          }
        }
        if (releasesOf.Required.All(name => files.Any(file => file.Name == name))) {
          newestTag = tag;
          newestFiles = files;
        }
      }
      string date = newestTag.Length > 0 ? newestTag[releasesOf.Prefix.Length..] : "";
      if (date == "") {
        if (releasesOf.Prefix != ModelsPrefix && releasesOf.InUse() == "") {
          releasesOf.Card.Content = releasesOf.Around(new TextBlock { Text = InterfaceLanguage.Text("尚未發布") });
        }
        return;
      }
      if (string.CompareOrdinal(date, releasesOf.InUse()) <= 0) return;
      if (download) {
        await DownloadRelease(releasesOf, date, newestFiles);
        return;
      }
      string action = InterfaceLanguage.Text(HasPartialDownload(releasesOf.Folder) ? "重新下載" : "下載");
      var button = new Button { Content = $"{action} {date}（{newestFiles.Sum(file => file.Size) / 1_000_000} MB）" };
      button.Click += async (_, _) => await DownloadRelease(releasesOf, date, newestFiles);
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

  private static async Task DownloadRelease(Releases releasesOf, string date, List<ModelsFile> files) {
    var status = new TextBlock { Text = InterfaceLanguage.Text("下載中 0%") };
    releasesOf.Card.Content = status;
    long total = Math.Max(1, files.Sum(file => file.Size));  // a file without a size must not divide by zero
    var progress = new Progress<long>(done => status.Text = InterfaceLanguage.Text("下載中 ") + $"{done * 100 / total}%");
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
      await SendToServer((byte)(releasesOf.Prefix == ModelsPrefix ? 11 : releasesOf.Prefix == OcrModel.Prefix ? 32 : 29));  // Protocol.h: Request::kReloadModels, kReloadOcr, kReloadSpeech
      releasesOf.Card.Content = releasesOf.Around(releasesOf.Installed());
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException
                                    or UnauthorizedAccessException or InvalidDataException) {
      try { if (lease != null) Directory.Delete(partial, true); } catch (Exception cleanup) when (cleanup is IOException or UnauthorizedAccessException) { }
      ShowRetry(releasesOf, false);
    } finally { lease?.Dispose(); }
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

  private sealed record ThirdPartyPack(string Folder, string Version, List<ModelsFile> Assets);

  private static ThirdPartyPack LoadShanjiePack() {
    string[] lines = (ShanjieModelManifest() ?? throw new InvalidOperationException("ShanjieModelManifest"))
        .Split('\n', StringSplitOptions.RemoveEmptyEntries);
    string[] header = lines[0].Split('\t');
    var assets = new List<ModelsFile>();
    for (int i = 1; i < lines.Length; i++) {
      string[] parts = lines[i].Split('\t');
      assets.Add(new ModelsFile(parts[0], long.Parse(parts[3], CultureInfo.InvariantCulture), "sha256:" + parts[2], parts[1]));
    }
    return new(Path.Combine(UserDataFolder(), header[0], header[1]), header[2], assets);
  }

  private static readonly ThirdPartyPack ShanjiePack = LoadShanjiePack();

  private void InitThirdPartyModels() {
    RefreshShanjieCard();
  }

  private void RefreshShanjieCard(string? errorMessage = null) {
    string version = InstalledShanjieModelVersion(UserDataFolder()) ?? "";
    bool installed = version != "";
    SelectionModelShanjie.IsEnabled = installed;
    if (!installed && SelectionModel.SelectedIndex == 1) SelectionModel.SelectedIndex = 0;

    var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
    string statusText = !string.IsNullOrEmpty(errorMessage)
        ? errorMessage
        : version == "imported" ? InterfaceLanguage.Text("已匯入")
        : installed ? InterfaceLanguage.Text("已下載 ") + version
        : InterfaceLanguage.Text("未下載");
    row.Children.Add(new TextBlock {
      Text = statusText,
      VerticalAlignment = VerticalAlignment.Center,
    });

    if (version != ShanjiePack.Version) {
      long mb = ShanjiePack.Assets.Sum(f => f.Size) / 1_000_000;
      var downloadBtn = new Button {
        Content = $"{InterfaceLanguage.Text("下載")} {ShanjiePack.Version}（{mb} MB）",
      };
      downloadBtn.Click += async (_, _) => await DownloadShanjiePack();
      row.Children.Add(downloadBtn);
    }

    var importBtn = new Button { Content = InterfaceLanguage.Text("匯入…") };
    importBtn.Click += async (_, _) => await ImportShanjiePack();
    row.Children.Add(importBtn);

    if (installed || HasResidualFiles(ShanjiePack.Folder)) {
      var removeBtn = new Button { Content = InterfaceLanguage.Text("移除") };
      removeBtn.Click += async (_, _) => await RemoveShanjiePack();
      row.Children.Add(removeBtn);
    }
    ShanjieModelCard.Content = row;
  }

  private async Task DownloadShanjiePack() {
    var status = new TextBlock { Text = InterfaceLanguage.Text("下載中 0%") };
    ShanjieModelCard.Content = status;
    long total = Math.Max(1, ShanjiePack.Assets.Sum(f => f.Size));
    var progress = new Progress<long>(done => status.Text = InterfaceLanguage.Text("下載中 ") + $"{done * 100 / total}%");
    string partial = Path.Combine(ShanjiePack.Folder, ShanjiePack.Version + ".partial");
    FileStream? lease = null;
    try {
      lease = LockModels(ShanjiePack.Folder);
      Directory.CreateDirectory(ShanjiePack.Folder);
      if (Directory.Exists(partial)) Directory.Delete(partial, true);
      string target = Path.Combine(ShanjiePack.Folder, ShanjiePack.Version);
      string previous = target + ".previous";
      if (Directory.Exists(previous)) {
        if (!Directory.Exists(target)) Directory.Move(previous, target);
        else Directory.Delete(previous, true);
      }
      await Task.Run(() => Download(ShanjiePack.Assets, partial, progress));
      File.WriteAllText(Path.Combine(partial, "models-version.txt"), ShanjiePack.Version + "\n");
      if (Directory.Exists(target)) Directory.Move(target, previous);
      try {
        Directory.Move(partial, target);
      } catch {
        if (Directory.Exists(previous)) Directory.Move(previous, target);
        throw;
      }
      if (Directory.Exists(previous)) Directory.Delete(previous, true);
      // Deactivate and best-effort remove any older imported folders so the official release activates cleanly
      // even when an imported folder is still memory-mapped by the server.
      foreach (string sub in Directory.GetDirectories(ShanjiePack.Folder)) {
        string name = Path.GetFileName(sub);
        if (name == "imported" || name.StartsWith("imported-", StringComparison.Ordinal)) {
          try {
            string verFile = Path.Combine(sub, "models-version.txt");
            if (File.Exists(verFile)) File.Delete(verFile);
            Directory.Delete(sub, true);
          } catch (Exception cleanupEx) when (cleanupEx is IOException or UnauthorizedAccessException) {
            // Best-effort cleanup: the old imported folder may still be memory-mapped by the server;
            // models-version.txt was already removed so it is inactive and will be cleaned on a later pass.
          }
        }
      }
      await SendToServer(11);  // Protocol.h: Request::kReloadModels
      RefreshShanjieCard();
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException
                                    or UnauthorizedAccessException or InvalidDataException) {
      try { if (lease != null && Directory.Exists(partial)) Directory.Delete(partial, true); }
      catch (Exception cleanupEx) when (cleanupEx is IOException or UnauthorizedAccessException) {
        // Best-effort cleanup of the partial staging folder on download failure.
      }
      RefreshShanjieCard(InterfaceLanguage.Text("下載失敗"));
    } finally { lease?.Dispose(); }
  }

  private async Task ImportShanjiePack() {
    var picker = new Windows.Storage.Pickers.FolderPicker();
    picker.FileTypeFilter.Add("*");
    WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
    Windows.Storage.StorageFolder? folder = await picker.PickSingleFolderAsync();
    if (folder == null) return;
    ShanjieModelCard.Content = new TextBlock { Text = InterfaceLanguage.Text("匯入中…") };
    string err;
    try {
      using var lease = LockModels(ShanjiePack.Folder);
      err = await Task.Run(() => ImportShanjieModelDir(folder.Path, UserDataFolder()) ?? "匯入失敗");
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      err = "匯入失敗";
    }
    if (err != "") {
      RefreshShanjieCard(InterfaceLanguage.Text(err));
      return;
    }
    await SendToServer(11);  // Protocol.h: Request::kReloadModels
    RefreshShanjieCard();
  }

  private async Task RemoveShanjiePack() {
    var dialog = new ContentDialog {
      XamlRoot = ShanjieModelCard.XamlRoot,
      Title = InterfaceLanguage.Text("移除善解輸入法模型？"),
      Content = InterfaceLanguage.Text("將刪除此第三方模型的所有版本與未完成的下載，並切回內建選字模型。"),
      PrimaryButtonText = InterfaceLanguage.Text("移除"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Close,
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    if (SelectionModel.SelectedIndex == 1) SelectionModel.SelectedIndex = 0;
    try {
      using var lease = LockModels(ShanjiePack.Folder);
      foreach (string dir in Directory.Exists(ShanjiePack.Folder) ? Directory.GetDirectories(ShanjiePack.Folder) : []) {
        string ver = Path.Combine(dir, "models-version.txt");
        if (File.Exists(ver)) File.Delete(ver);
      }
      await SendToServer(11);  // Protocol.h: Request::kReloadModels
      for (int attempt = 0; ; attempt++) {
        try {
          if (Directory.Exists(ShanjiePack.Folder)) Directory.Delete(ShanjiePack.Folder, true);
          break;
        } catch (Exception ex) when ((ex is IOException or UnauthorizedAccessException) && attempt < 20) {
          await Task.Delay(250);
        }
      }
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      RefreshShanjieCard(InterfaceLanguage.Text("無法移除"));
      return;
    }
    RefreshShanjieCard();
  }
}
