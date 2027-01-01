// 更新 and 關於's lists: the newest release from GitHub and its notes, the release history (the bundled
// changelog.json until GitHub answers), the update itself through install.ps1, and the contributors.
#include "Main.h"

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>

#include <fstream>
#include <regex>
#include <sstream>

namespace ProjectKey::Settings10 {

namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;

namespace {

constexpr wchar_t kReleasesPage[] = L"https://github.com/KoukeNeko/Project-Key/releases";

struct ChangelogSection {
  std::wstring title;
  std::vector<std::wstring> items;
};
struct ChangelogRelease {
  std::wstring version, date, summary, url;
  std::vector<ChangelogSection> sections;
};

std::string ReadBytes(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream bytes;
  bytes << in.rdbuf();
  return bytes.str();
}

// X.Y or X.Y.Z, as the tags after their v and ProjectKey.rc's version are.
std::optional<Version> ParseVersion(std::wstring_view text) {
  Version version{};
  size_t part = 0, start = 0;
  while (true) {
    size_t end = std::min(text.find(L'.', start), text.size());
    std::wstring_view digits = text.substr(start, end - start);
    if (part == version.size() || digits.empty() || digits.size() > 5 ||
        !std::all_of(digits.begin(), digits.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
      return std::nullopt;
    }
    version[part++] = static_cast<WORD>(std::stoul(std::wstring(digits)));
    if (end == text.size()) break;
    start = end + 1;
  }
  if (part < 2) return std::nullopt;
  return version;
}

bool IsScoopInstalled() {
  wchar_t profile[MAX_PATH];
  DWORD length = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
  std::error_code error;
  return length > 0 && length < MAX_PATH && fs::is_directory(fs::path(profile) / L"scoop" / L"apps" / L"project-key", error);
}

std::wstring Trim(const std::wstring& text) {
  size_t start = text.find_first_not_of(L" \t\r\n"), end = text.find_last_not_of(L" \t\r\n");
  return start == std::wstring::npos ? L"" : text.substr(start, end - start + 1);
}

std::wstring CleanMarkdownInline(const std::wstring& input) {
  static const std::wregex commit(LR"(\[`[0-9a-f]{7,40}`\]\([^)]+\))"), link(LR"(\[([^\]]+)\]\([^)]+\))"), dots(LR"((\s*·\s*)+$)");
  std::wstring text = std::regex_replace(input, commit, L"");
  text = std::regex_replace(text, link, L"$1");
  std::wstring plain;
  for (size_t i = 0; i < text.size(); i++) {
    if (text[i] == L'`') continue;
    if (text.compare(i, 2, L"**") == 0) {
      i++;
      continue;
    }
    plain += text[i];
  }
  return Trim(std::regex_replace(plain, dots, L""));
}

std::wstring TrimHashes(const std::wstring& line) { return line.substr(std::min(line.find_first_not_of(L'#'), line.size())); }

// The 繁體中文 part of a GitHub release's notes, as the history lists it.
std::optional<ChangelogRelease> ParseZhHantReleaseBody(const std::wstring& body, const std::wstring& version, const std::wstring& date,
                                                       const std::wstring& url) {
  std::vector<std::wstring> lines;
  std::wistringstream in(body);
  for (std::wstring line; std::getline(in, line);) lines.push_back(Trim(line));
  auto start = std::find(lines.begin(), lines.end(), L"## 繁體中文");
  if (start == lines.end()) return std::nullopt;
  const std::wstring updates = Tr("更新內容").c_str();
  std::wstring intro, subHeading, currentTitle = updates;
  std::vector<ChangelogSection> sections;
  auto addItem = [&](const std::wstring& item) {
    if (!sections.empty() && sections.back().title == currentTitle) sections.back().items.push_back(item);
    else sections.push_back({currentTitle, {item}});
  };
  for (auto it = start + 1; it != lines.end(); ++it) {
    const std::wstring& s = *it;
    if (s.empty()) continue;
    if (s == L"---" || s.starts_with(L"## English") || s.starts_with(L"## 貢獻者") || s.starts_with(L"## ❤️") || s.starts_with(L"## Files")) break;
    if (s.starts_with(L'|') || s.starts_with(L'>') || s.starts_with(L"**完整變更紀錄**") || s.starts_with(L"完整變更紀錄")) continue;
    if (s.starts_with(L"####")) {
      subHeading = CleanMarkdownInline(TrimHashes(s));
      continue;
    }
    if (s.starts_with(L"##")) {
      std::wstring title = CleanMarkdownInline(TrimHashes(s));
      if (!title.empty()) currentTitle = title;
      subHeading.clear();
      continue;
    }
    if (s.starts_with(L"- ") || s.starts_with(L"* ")) {
      std::wstring text = CleanMarkdownInline(s.substr(2));
      if (text.empty()) continue;
      if (!subHeading.empty() && !text.starts_with(subHeading)) text = subHeading + L"：" + text;
      addItem(text);
      continue;
    }
    std::wstring plain = CleanMarkdownInline(s);
    if (plain.empty()) continue;
    if (sections.empty() && currentTitle == updates) {
      if (intro.empty()) intro = plain;
    } else {
      if (!subHeading.empty()) {
        plain = subHeading + L" — " + plain;
        subHeading.clear();
      }
      addItem(plain);
    }
  }
  if (sections.empty() && !intro.empty()) sections.push_back({updates, {intro}});
  if (sections.empty()) return std::nullopt;
  return ChangelogRelease{version, date, intro.empty() ? sections[0].items[0] : intro, url, sections};
}

HyperlinkButton Link(const hstring& text, std::wstring url) {
  HyperlinkButton button;
  button.Content(Text(text));  // text, not a string, which the button would underline unlike Windows 10's Settings
  button.Click([url](auto&&, auto&&) { Open(url); });
  return button;
}

StackPanel ReleaseBody(const ChangelogRelease& release) {
  StackPanel panel;
  panel.Spacing(6);
  for (const ChangelogSection& section : release.sections) {
    if (!section.title.empty()) {
      TextBlock title = Text(hstring(section.title));
      title.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
      title.Margin({0, 4, 0, 0});
      panel.Children().Append(title);
    }
    for (const std::wstring& item : section.items) {
      TextBlock line = Text(hstring(L"• " + item));
      line.Opacity(0.82);
      panel.Children().Append(line);
    }
  }
  if (release.url.starts_with(L"https://")) {
    HyperlinkButton more = Link(Tr("在 GitHub 查看完整發行說明"), release.url);
    more.Padding({0, 4, 0, 0});
    panel.Children().Append(more);
  }
  return panel;
}

// A release as an expander of the Settings app: its row, and its notes under it once opened.
void AddRelease(StackPanel history, const ChangelogRelease& release, const std::wstring& current, Style card, Style caption, Style panel) {
  Grid row;
  row.Style(card);
  for (GridLength width : {GridLength{1, GridUnitType::Star}, GridLengthHelper::Auto()}) {
    ColumnDefinition column;
    column.Width(width);
    row.ColumnDefinitions().Append(column);
  }
  std::wstring header = L"v" + release.version;
  if (release.version == current) header += Tr("（目前版本）");
  if (!release.date.empty()) header += L"  ·  " + release.date;
  StackPanel text;
  text.VerticalAlignment(VerticalAlignment::Center);
  text.Children().Append(Text(hstring(header)));
  if (!release.summary.empty()) text.Children().Append(Text(hstring(release.summary), caption));
  row.Children().Append(text);
  Button chevron;
  FontIcon glyph;
  glyph.Glyph(L"");
  glyph.FontSize(12);
  chevron.Content(glyph);
  chevron.Background(Media::SolidColorBrush(Windows::UI::Colors::Transparent()));
  chevron.BorderThickness({0, 0, 0, 0});
  chevron.VerticalAlignment(VerticalAlignment::Center);
  Automation::AutomationProperties::SetName(chevron, header);
  Grid::SetColumn(chevron, 1);
  row.Children().Append(chevron);
  StackPanel body = ReleaseBody(release);
  body.Style(panel);
  body.Padding({16, 10, 16, 14});
  body.Margin({0, -4, 0, 0});
  body.Visibility(Visibility::Collapsed);
  auto toggle = [body, glyph] {
    bool open = body.Visibility() == Visibility::Collapsed;
    body.Visibility(open ? Visibility::Visible : Visibility::Collapsed);
    glyph.Glyph(open ? L"" : L"");
  };
  chevron.Click([toggle](auto&&, auto&&) { toggle(); });
  chevron.Tapped([](auto&&, const Input::TappedRoutedEventArgs& args) { args.Handled(true); });  // the row's would toggle it back
  row.Tapped([toggle](auto&&, auto&&) { toggle(); });
  history.Children().Append(row);
  history.Children().Append(body);
}

std::vector<ChangelogRelease> ParseChangelogReleases(const JsonObject& root) {
  std::vector<ChangelogRelease> list;
  for (const IJsonValue& value : root.GetNamedArray(L"releases", JsonArray())) {
    if (value.ValueType() != JsonValueType::Object) continue;
    JsonObject release = value.GetObject();
    ChangelogRelease parsed{release.GetNamedString(L"version", L"").c_str(), release.GetNamedString(L"date", L"").c_str(),
                            release.GetNamedString(L"summary", L"").c_str(), release.GetNamedString(L"url", L"").c_str()};
    if (parsed.version.empty()) continue;
    for (const IJsonValue& sectionValue : release.GetNamedArray(L"sections", JsonArray())) {
      if (sectionValue.ValueType() != JsonValueType::Object) continue;
      JsonObject section = sectionValue.GetObject();
      ChangelogSection items{section.GetNamedString(L"title", L"").c_str()};
      for (const IJsonValue& item : section.GetNamedArray(L"items", JsonArray())) {
        if (item.ValueType() == JsonValueType::String && !item.GetString().empty()) items.items.push_back(item.GetString().c_str());
      }
      if (!items.items.empty()) parsed.sections.push_back(items);
    }
    list.push_back(parsed);
  }
  return list;
}

fire_and_forget LoadPicture(Border picture, fs::path file) {
  try {
    auto stored = co_await Windows::Storage::StorageFile::GetFileFromPathAsync(file.wstring());
    auto stream = co_await stored.OpenReadAsync();
    Media::Imaging::BitmapImage image;
    co_await image.SetSourceAsync(stream);
    Media::ImageBrush brush;
    brush.ImageSource(image);
    picture.Background(brush);
    picture.Child(nullptr);
  } catch (const hresult_error&) {
    // The initial stays.
  }
}

}  // namespace

USHORT NativeMachine() {
  USHORT process = 0, native = 0;
  if (IsWow64Process2(GetCurrentProcess(), &process, &native)) return native;
#ifdef _M_ARM64
  return IMAGE_FILE_MACHINE_ARM64;
#else
  return IMAGE_FILE_MACHINE_AMD64;
#endif
}

void SettingsWindow::LoadContributors() {
  fs::path folder = fs::path(AppFolder()) / L"contributors";
  std::istringstream list(ReadBytes(folder / L"people.tsv"));
  StackPanel page = Find<StackPanel>(L"AboutPage");
  Style caption = StyleNamed(L"Caption");
  // Groups in file order, each two to a row; a group shows once it has someone.
  std::map<std::string, Grid> grids;
  auto grid = [&](const std::string& role) {
    if (auto found = grids.find(role); found != grids.end()) return found->second;
    if (grids.empty()) Group(page, "貢獻者");
    StackPanel group;
    group.Spacing(6);
    TextBlock title = Text(L"", caption);
    title.Margin({0, grids.empty() ? 0.0 : 6.0, 0, 0});
    const char* name = role == "extra" ? "額外協助" : role == "issue" ? "問題回報與建議" : "程式碼貢獻";
    Localize([title, name] { title.Text(Tr(name)); });
    group.Children().Append(title);
    Grid people;
    people.ColumnSpacing(8);
    people.RowSpacing(8);
    for (int i = 0; i < 2; i++) people.ColumnDefinitions().Append(ColumnDefinition());
    group.Children().Append(people);
    page.Children().Append(group);
    return grids[role] = people;
  };
  for (std::string line; std::getline(list, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::vector<std::string> fields;
    std::istringstream split(line);
    for (std::string field; std::getline(split, field, '\t');) fields.push_back(field);
    if (fields.size() < 2) continue;
    std::string role = fields.size() >= 3 ? fields[2] : "code";
    std::wstring picture = to_hstring(fields[0]).c_str(), name = to_hstring(fields[1]).c_str();
    // Only a picture's own file name, from the bundled list.
    if (picture.find_first_of(L"\\/:") != std::wstring::npos) continue;
    StackPanel content;
    content.Orientation(Orientation::Horizontal);
    content.Spacing(10);
    // Not PersonPicture, which Windows 10 1809 gives only to packaged apps.
    Border person;
    person.Width(32);
    person.Height(32);
    person.CornerRadius({16, 16, 16, 16});
    person.Background(Media::SolidColorBrush(Windows::UI::Color{0x33, 0x80, 0x80, 0x80}));
    TextBlock initial = Text(hstring(name.substr(0, IS_HIGH_SURROGATE(name[0]) ? 2 : 1)));
    initial.HorizontalAlignment(HorizontalAlignment::Center);
    initial.VerticalAlignment(VerticalAlignment::Center);
    person.Child(initial);
    LoadPicture(person, folder / picture);
    content.Children().Append(person);
    TextBlock label = Text(hstring(name));
    label.VerticalAlignment(VerticalAlignment::Center);
    content.Children().Append(label);
    HyperlinkButton link;
    link.Content(content);
    std::wstring login = fs::path(picture).stem().wstring();
    link.Click([login](auto&&, auto&&) { Open(L"https://github.com/" + login); });
    Automation::AutomationProperties::SetName(link, name);
    Grid people = grid(role);
    uint32_t index = people.Children().Size();
    if (index % 2 == 0) {
      RowDefinition row;
      row.Height(GridLengthHelper::Auto());
      people.RowDefinitions().Append(row);
    }
    Grid::SetRow(link, index / 2);
    Grid::SetColumn(link, index % 2);
    people.Children().Append(link);
  }
}

void SettingsWindow::LoadBundledChangelog() {
  std::string text = ReadBytes(fs::path(AppFolder()) / L"changelog.json");
  JsonObject root;
  if (text.empty() || !JsonObject::TryParse(to_hstring(text), root)) return;
  std::vector<ChangelogRelease> releases;
  try {
    releases = ParseChangelogReleases(root);
  } catch (const hresult_error&) {
    return;  // a field of another type
  }
  releaseHistory_.Children().Clear();
  for (const auto& release : releases) {
    AddRelease(releaseHistory_, release, version_, Resource(L"Card"), StyleNamed(L"Caption"), Resource(L"Panel"));
  }
}

// GitHub's releases, for the newest and the notes of each; without Scoop, the update is install.ps1's.
fire_and_forget SettingsWindow::CheckForUpdate() {
  update_.header.Text(Tr("正在檢查更新…"));
  update_.description.Text(Tr("目前版本 v") + version_);
  update_.header.Visibility(Visibility::Visible);  // the card starts empty, so AddCard collapsed both
  update_.description.Visibility(Visibility::Visible);
  update_.slot.Content(Text(Tr("檢查中…")));
  updateWhatsNew_.Visibility(Visibility::Collapsed);
  updateWhatsNew_.Children().Clear();
  auto retry = [this](const hstring& text) {
    Button button;
    button.Content(box_value(text));
    button.Click([this](auto&&, auto&&) { CheckForUpdate(); });
    return button;
  };
  try {
    hstring payload = co_await FetchReleases(30);
    JsonObject newest{nullptr};
    std::wstring latest;
    std::vector<ChangelogRelease> history;
    for (const IJsonValue& value : JsonArray::Parse(payload)) {
      JsonObject release = value.GetObject();
      if (release.GetNamedBoolean(L"draft", false) || release.GetNamedBoolean(L"prerelease", false)) continue;
      std::wstring tag = release.GetNamedString(L"tag_name", L"").c_str();
      if (!tag.starts_with(L'v') || tag.find(L'-') != std::wstring::npos || !ParseVersion(tag.substr(1))) continue;
      std::wstring version = tag.substr(1);
      if (!newest) {
        newest = release;
        latest = version;
      }
      std::wstring published = release.GetNamedString(L"published_at", L"").c_str();
      auto parsed = ParseZhHantReleaseBody(release.GetNamedString(L"body", L"").c_str(), version,
                                           published.size() >= 10 ? published.substr(0, 10) : L"",
                                           release.GetNamedString(L"html_url", L"").c_str());
      if (parsed) history.push_back(*parsed);
    }
    if (!newest) throw hresult_error(E_FAIL);
    if (!history.empty()) {
      releaseHistory_.Children().Clear();
      for (const auto& release : history) {
        AddRelease(releaseHistory_, release, version_, Resource(L"Card"), StyleNamed(L"Caption"), Resource(L"Panel"));
      }
    }
    auto current = ParseVersion(version_);
    if (current && *ParseVersion(latest) <= *current) {
      update_.header.Text(Tr("已是最新版本 v") + version_);
      update_.description.Text(Tr("目前沒有可用的更新"));
      update_.slot.Content(retry(Tr("檢查更新")));
      co_return;
    }
    update_.header.Text(Tr("有新版本可更新 v") + latest);
    bool scoop = IsScoopInstalled();
    update_.description.Text(Tr("目前版本 v") + version_ + L" · " + Tr(scoop ? "由 Scoop 管理" : "直接安裝（install.ps1 自動升級）"));
    for (const auto& release : history) {
      if (release.version != latest) continue;
      TextBlock title = Text(L"v" + latest + L" " + Tr("新版有什麼"));
      title.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
      updateWhatsNew_.Children().Append(title);
      updateWhatsNew_.Children().Append(ReleaseBody(release));
      updateWhatsNew_.Visibility(Visibility::Visible);
    }
    // The machine's, not this process's: an x64 copy on ARM64 moves to the native build.
    std::wstring name = L"ProjectKey-" + latest + L"-windows-" + (NativeMachine() == IMAGE_FILE_MACHINE_ARM64 ? L"arm64" : L"x64") + L".zip";
    std::optional<ReleaseFile> zip;
    for (const IJsonValue& item : newest.GetNamedArray(L"assets", JsonArray())) {
      JsonObject asset = item.GetObject();
      if (asset.GetNamedString(L"name", L"") != name || !asset.HasKey(L"digest") ||
          asset.GetNamedValue(L"digest").ValueType() != JsonValueType::String) {
        continue;
      }
      std::string url = to_string(asset.GetNamedString(L"browser_download_url", L""));
      if (url.starts_with("https://")) {
        zip = ReleaseFile{to_string(name), to_string(asset.GetNamedString(L"digest")), url,
                          static_cast<uint64_t>(asset.GetNamedNumber(L"size", 0))};
      }
    }
    StackPanel actions;
    actions.Orientation(Orientation::Horizontal);
    actions.Spacing(8);
    if (scoop) {
      Button copyScoop;
      copyScoop.Content(box_value(Tr("複製 scoop 指令")));
      HWND owner = hwnd;
      copyScoop.Click([copyScoop, owner](auto&&, auto&&) {
        copyScoop.Content(box_value(Tr(CopyText(owner, L"scoop update project-key") ? "已複製" : "無法複製")));
      });
      actions.Children().Append(copyScoop);
    }
    if (!zip) {  // a release without the zip, or without GitHub's digest for it: the page to download from
      std::wstring page = newest.GetNamedString(L"html_url", L"").c_str();
      if (!page.starts_with(L"https://")) page = std::wstring(kReleasesPage) + L"/tag/v" + latest;
      actions.Children().Append(Link(Tr("下載") + L" " + latest, page));
    } else {
      Button install;
      install.Content(box_value(Tr("更新到 ") + latest));
      install.Click([this, file = *zip](auto&&, auto&&) { InstallUpdate(file); });
      actions.Children().Append(install);
    }
    update_.slot.Content(actions);
  } catch (const hresult_error&) {
    update_.header.Text(Tr("無法檢查更新"));
    update_.description.Text(Tr("無法連線至更新伺服器或達到查詢上限"));
    StackPanel actions;
    actions.Orientation(Orientation::Horizontal);
    actions.Spacing(8);
    actions.Children().Append(retry(Tr("重試")));
    actions.Children().Append(Link(Tr("下載頁"), kReleasesPage));
    update_.slot.Content(actions);
  }
}

// Downloads the release, then runs the installed install.ps1 on its zip: elevated, that copies the zip
// where only administrators can write, checks its SHA-256 again and installs from there, so nothing in
// the user's writable %TEMP% runs elevated. It stops this window and the engine server, installs, and
// starts both again; this window still running after it means it did not.
fire_and_forget SettingsWindow::InstallUpdate(ReleaseFile zip) {
  TextBlock status = Text(Tr("下載中 0%"));
  update_.header.Text(Tr("正在更新…"));
  update_.description.Text(Tr("正在下載更新檔案…"));
  update_.slot.Content(status);
  updateWhatsNew_.Visibility(Visibility::Collapsed);
  updateProgress_.IsIndeterminate(false);
  updateProgress_.Value(0);
  updateProgress_.Visibility(Visibility::Visible);
  wchar_t temp[MAX_PATH + 1];
  fs::path folder = fs::path(std::wstring(temp, GetTempPathW(MAX_PATH + 1, temp))) / L"ProjectKey-update";
  hstring failure = Tr("安裝已取消或失敗，請重試");
  try {
    std::error_code error;
    fs::remove_all(folder, error);
    co_await Download({zip}, folder, [this, status, size = zip.size](uint64_t done) {
      uint64_t percent = size ? std::min<uint64_t>(100, done * 100 / size) : 0;
      status.Text(Tr("下載中 ") + to_hstring(percent) + L"%");
      updateProgress_.Value(static_cast<double>(percent));
    });
    status.Text(Tr("安裝中…"));
    update_.description.Text(Tr("正在驗證 SHA-256 並安裝更新（可能需要系統管理員權限）…"));
    updateProgress_.IsIndeterminate(true);
    // Program Files, which install.ps1 puts this app under; only administrators change it.
    ScriptResult result;
    co_await RunScript(fs::path(AppFolder()).parent_path().parent_path() / L"install.ps1",
                       {L"-Zip", (folder / to_hstring(zip.name).c_str()).wstring(), L"-Digest", std::wstring(to_hstring(zip.digest)), L"-Update"},
                       &result);
  } catch (const hresult_error&) {
    failure = Tr("下載或安裝失敗，請重試");
  } catch (const fs::filesystem_error&) {
    failure = Tr("下載或安裝失敗，請重試");
  }
  updateProgress_.Visibility(Visibility::Collapsed);
  update_.header.Text(Tr("無法完成更新"));
  update_.description.Text(failure);
  update_.slot.Content(Text(Tr("無法更新")));
}

}  // namespace ProjectKey::Settings10
