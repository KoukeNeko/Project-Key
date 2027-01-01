using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ProjectKey.Settings;

internal record ChangelogSection(string Title, List<string> Items);
internal record ChangelogRelease(string Version, string Date, string Summary, string Url, List<ChangelogSection> Sections);

internal static class Changelog {
  // The releases of the changelog.json built with this app, newest first; none when it cannot be read.
  internal static List<ChangelogRelease> Bundled() {
    try {
      string path = Path.Combine(AppContext.BaseDirectory, "changelog.json");
      if (!File.Exists(path)) return [];
      using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(path));
      return ParseReleases(doc.RootElement);
    } catch (Exception ex) when (ex is IOException or JsonException) {
      return [];
    }
  }

  private static List<ChangelogRelease> ParseReleases(JsonElement root) {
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

  private static readonly TimeSpan MatchTimeout = TimeSpan.FromSeconds(1);

  private static string CleanMarkdownInline(string input) {
    string text = Regex.Replace(input, @"\[`[0-9a-f]{7,40}`\]\([^)]+\)", "", RegexOptions.None, MatchTimeout);
    text = Regex.Replace(text, @"\[([^\]]+)\]\([^)]+\)", "$1", RegexOptions.None, MatchTimeout);
    text = text.Replace("**", "").Replace("`", "").Trim();
    while (text.EndsWith('·')) text = text[..^1].TrimEnd();  // left where commit links were
    return text;
  }

  // A GitHub release's 繁體中文 notes; null without them.
  internal static ChangelogRelease? ParseReleaseBody(string body, string version, string date, string url) {
    string[] lines = body.Replace("\r\n", "\n").Split('\n');
    int start = Array.FindIndex(lines, l => l.Trim() == "## 繁體中文");
    if (start < 0) return null;
    string intro = "", subHeading = "", currentTitle = InterfaceLanguage.Text("更新內容");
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
}
