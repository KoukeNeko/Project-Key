using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;

namespace ProjectKey.Settings;

internal record LicenseRun(string Text, string? Url = null, bool Bold = false);
internal record LicenseFact(string Label, List<LicenseRun> Value);
internal record LicenseText(string Title, string Id, bool Open);
internal record LicenseNote(bool Bullet, List<LicenseRun> Value);
internal record LicenseRecord(string Group, string Name, List<List<LicenseRun>> Lines);
internal record LicenseItem(string Name, string Use, string License, List<LicenseFact> Facts, List<LicenseText> Texts,
                            List<LicenseNote> Notes, List<LicenseRecord> Records);
internal record LicenseGroup(string Title, List<LicenseItem> Items);

// The licenses.json built with this app (tools/licenses.py).
internal record Licenses(List<LicenseGroup> Groups, Dictionary<string, string> Texts, string Trademarks) {
  private static readonly JsonSerializerOptions Options = new(JsonSerializerDefaults.Web) {
    RespectNullableAnnotations = true, RespectRequiredConstructorParameters = true,
  };

  // Null when it cannot be read.
  internal static Licenses? Bundled() {
    try {
      return JsonSerializer.Deserialize<Licenses>(File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "licenses.json")), Options);
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException) {
      return null;
    }
  }
}
