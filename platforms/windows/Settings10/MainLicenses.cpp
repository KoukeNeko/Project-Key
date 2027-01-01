// 關於's 授權, and a page for each item of it, from the bundled licenses.json (tools/licenses.py):
// LicensesPage, filled again for each, under a title with a button back.
#include "Main.h"

#include <winrt/Windows.UI.Xaml.Documents.h>

#include <fstream>
#include <sstream>

namespace ProjectKey::Settings10 {

using namespace winrt::Windows::Data::Json;

namespace {

constexpr wchar_t kNoticesPage[] = L"https://github.com/KoukeNeko/Project-Key/blob/main/THIRD_PARTY_NOTICES.md";

hstring TrText(const hstring& source) { return Tr(to_string(source).c_str()); }

// {"text"} runs, with a "url" for a link or "bold".
TextBlock RunsText(const JsonArray& runs, const Style& style = nullptr) {
  TextBlock block = Text(L"", style);
  block.IsTextSelectionEnabled(true);
  for (const IJsonValue& value : runs) {
    JsonObject run = value.GetObject();
    Documents::Run text;
    text.Text(run.GetNamedString(L"text"));
    if (run.GetNamedBoolean(L"bold", false)) text.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
    std::wstring url = run.GetNamedString(L"url", L"").c_str();
    if (url.empty()) {
      block.Inlines().Append(text);
      continue;
    }
    Documents::Hyperlink link;
    link.UnderlineStyle(Documents::UnderlineStyle::None);
    link.Inlines().Append(text);
    link.Click([url](auto&&, auto&&) { Open(url); });
    block.Inlines().Append(link);
  }
  return block;
}

// The first column as wide as it needs, the second the rest; or the other way round.
Grid TwoColumns(bool restFirst) {
  Grid grid;
  for (bool rest : {restFirst, !restFirst}) {
    ColumnDefinition column;
    column.Width(rest ? GridLengthHelper::FromValueAndType(1, GridUnitType::Star) : GridLengthHelper::Auto());
    grid.ColumnDefinitions().Append(column);
  }
  grid.ColumnSpacing(16);
  return grid;
}

FontIcon Glyph(const wchar_t* glyph) {
  FontIcon icon;
  icon.Glyph(glyph);
  icon.FontSize(12);
  icon.VerticalAlignment(VerticalAlignment::Center);
  return icon;
}

constexpr wchar_t kOpens[] = L"\xE76C", kExpands[] = L"\xE70D", kCollapses[] = L"\xE70E", kBack[] = L"\xE72B";

}  // namespace

// Empties the page and titles it; back leads to where it was opened.
StackPanel SettingsWindow::BeginSubpage(const hstring& title, std::function<void()> back) {
  for (const UIElement& child : Find<Grid>(L"PageHost").Children()) child.Visibility(Visibility::Collapsed);
  StackPanel page = Find<StackPanel>(L"LicensesPage");
  page.Children().Clear();
  page.Visibility(Visibility::Visible);
  Button button;
  button.Content(Glyph(kBack));
  button.Background(Media::SolidColorBrush(Windows::UI::Colors::Transparent()));
  button.VerticalAlignment(VerticalAlignment::Center);
  button.Click([back](auto&&, auto&&) { back(); });
  Automation::AutomationProperties::SetName(button, Tr("返回"));
  StackPanel header;
  header.Orientation(Orientation::Horizontal);
  header.Spacing(8);
  header.Children().Append(button);
  TextBlock text;  // in the header's own type
  text.Text(title);
  header.Children().Append(text);
  Find<NavigationView>(L"Pages").Header(header);
  // Else the focus of what was clicked, now gone, goes to the search box.
  button.Loaded([](const IInspectable& sender, auto&&) { sender.as<Button>().Focus(FocusState::Programmatic); });
  return page;
}

// Once the page is laid out: where it was left, with the focus on what opened the page left.
void SettingsWindow::ReturnTo(double offset, Control from) {
  Windows::System::DispatcherQueue::GetForCurrentThread().TryEnqueue(Windows::System::DispatcherQueuePriority::Low, [this, offset, from] {
    if (closed()) return;
    from.Focus(FocusState::Programmatic);
    auto scroll = Find<ScrollViewer>(L"PageScroll");
    scroll.UpdateLayout();
    scroll.ChangeView(nullptr, Windows::Foundation::IReference<double>(offset), nullptr, true);
  });
}

void SettingsWindow::OpenLicenses(Control from) {
  aboutOffset_ = Find<ScrollViewer>(L"PageScroll").VerticalOffset();
  openedLicenses_ = from;
  if (!licenses_) {
    std::ifstream in(std::filesystem::path(AppFolder()) / L"licenses.json", std::ios::binary);
    std::ostringstream bytes;
    bytes << in.rdbuf();
    JsonObject::TryParse(to_hstring(bytes.str()), licenses_);  // null when it cannot be read
  }
  ShowLicenses();
}

// from: the item whose page is left for the list.
void SettingsWindow::ShowLicenses(const hstring& from) {
  showSubpage_ = [this] { ShowLicenses(); };
  StackPanel page = BeginSubpage(Tr("授權"), [this] {
    ShowPage(Find<NavigationViewItem>(L"AboutItem"));
    ReturnTo(aboutOffset_, openedLicenses_);
  });
  HyperlinkButton source;
  source.Content(Text(Tr("在 GitHub 查看原始檔案")));
  source.Click([](auto&&, auto&&) { Open(kNoticesPage); });
  if (!licenses_) {
    page.Children().Append(Text(Tr("無法讀取授權內容")));
    page.Children().Append(Text(Tr("檔案可能已損壞，請重新安裝 Project Key"), StyleNamed(L"Secondary")));
    page.Children().Append(source);
    return;
  }
  Button left{nullptr};
  for (const IJsonValue& groupValue : licenses_.GetNamedArray(L"groups")) {
    JsonObject group = groupValue.GetObject();
    if (hstring title = group.GetNamedString(L"title"); !title.empty()) page.Children().Append(SubpageHeading(TrText(title)));
    StackPanel rows;
    rows.Spacing(4);
    for (const IJsonValue& itemValue : group.GetNamedArray(L"items")) {
      JsonObject item = itemValue.GetObject();
      hstring name = item.GetNamedString(L"name");
      Grid content = TwoColumns(true);
      StackPanel text;
      text.Children().Append(Text(name));
      text.Children().Append(Text(TrText(item.GetNamedString(L"use")), StyleNamed(L"Caption")));
      content.Children().Append(text);
      StackPanel value;
      value.Orientation(Orientation::Horizontal);
      value.Spacing(12);
      TextBlock license = Text(item.GetNamedString(L"license"), StyleNamed(L"Secondary"));
      license.VerticalAlignment(VerticalAlignment::Center);
      value.Children().Append(license);
      value.Children().Append(Glyph(kOpens));
      Grid::SetColumn(value, 1);
      content.Children().Append(value);
      Button row;
      row.Style(Resource(L"RowButton"));
      row.Content(content);
      Automation::AutomationProperties::SetName(row, name);
      row.Click([this, item](auto&&, auto&&) {
        licensesOffset_ = Find<ScrollViewer>(L"PageScroll").VerticalOffset();
        ShowLicense(item);
      });
      rows.Children().Append(row);
      if (name == from) left = row;
    }
    page.Children().Append(rows);
  }
  TextBlock trademarks = Text(licenses_.GetNamedString(L"trademarks"), StyleNamed(L"Caption"));
  trademarks.Margin({0, 24, 0, 0});
  page.Children().Append(trademarks);
  page.Children().Append(source);
  if (left) ReturnTo(licensesOffset_, left);
  else Find<ScrollViewer>(L"PageScroll").ChangeView(nullptr, Windows::Foundation::IReference<double>(0.0), nullptr, true);
}

void SettingsWindow::ShowLicense(const JsonObject& item) {
  showSubpage_ = [this, item] { ShowLicense(item); };
  hstring name = item.GetNamedString(L"name");
  StackPanel page = BeginSubpage(name, [this, name] { ShowLicenses(name); });
  Find<ScrollViewer>(L"PageScroll").ChangeView(nullptr, Windows::Foundation::IReference<double>(0.0), nullptr, true);
  Style secondary = StyleNamed(L"Secondary"), caption = StyleNamed(L"Caption");
  page.Children().Append(Text(TrText(item.GetNamedString(L"use")), secondary));

  Grid facts = TwoColumns(false);
  facts.RowSpacing(8);
  for (const IJsonValue& value : item.GetNamedArray(L"facts")) {
    JsonObject fact = value.GetObject();
    TextBlock label = Text(TrText(fact.GetNamedString(L"label")), secondary), text = RunsText(fact.GetNamedArray(L"value"));
    label.MinWidth(72);
    int row = static_cast<int>(facts.RowDefinitions().Size());
    RowDefinition definition;
    definition.Height(GridLengthHelper::Auto());
    facts.RowDefinitions().Append(definition);
    Grid::SetRow(label, row);
    Grid::SetRow(text, row);
    Grid::SetColumn(text, 1);
    facts.Children().Append(label);
    facts.Children().Append(text);
  }
  page.Children().Append(facts);

  JsonArray texts = item.GetNamedArray(L"texts");
  if (texts.Size() > 0) page.Children().Append(SubpageHeading(Tr("授權條文")));
  for (const IJsonValue& value : texts) AddLicenseText(page, value.GetObject());

  JsonArray notes = item.GetNamedArray(L"notes");
  if (notes.Size() > 0) page.Children().Append(SubpageHeading(Tr("說明")));
  for (const IJsonValue& value : notes) {
    JsonObject note = value.GetObject();
    TextBlock text = RunsText(note.GetNamedArray(L"value"));
    if (!note.GetNamedBoolean(L"bullet")) {
      page.Children().Append(text);
      continue;
    }
    Grid bullet = TwoColumns(false);
    bullet.ColumnSpacing(8);
    bullet.Children().Append(Text(L"•"));
    Grid::SetColumn(text, 1);
    bullet.Children().Append(text);
    page.Children().Append(bullet);
  }

  JsonArray records = item.GetNamedArray(L"records");
  if (records.Size() > 0) page.Children().Append(SubpageHeading(Tr(texts.Size() > 0 ? "來源" : "項目")));
  hstring group;
  for (const IJsonValue& value : records) {
    JsonObject record = value.GetObject();
    if (hstring next = record.GetNamedString(L"group"); next != group) page.Children().Append(Text(group = next, caption));
    StackPanel lines;
    TextBlock title = Text(record.GetNamedString(L"name"));
    title.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
    title.IsTextSelectionEnabled(true);
    lines.Children().Append(title);
    for (const IJsonValue& line : record.GetNamedArray(L"lines")) lines.Children().Append(RunsText(line.GetArray(), caption));
    page.Children().Append(lines);
  }
}

TextBlock SettingsWindow::SubpageHeading(const hstring& text) {
  TextBlock heading = Text(text, StyleNamed(L"Group"));
  heading.Margin({0, 24, 0, 0});
  return heading;
}

// A license's text, as the file has it line for line, under a row that opens and closes it.
void SettingsWindow::AddLicenseText(const StackPanel& page, const JsonObject& text) {
  hstring title = text.GetNamedString(L"title"), body = licenses_.GetNamedObject(L"texts").GetNamedString(text.GetNamedString(L"id"));
  Grid content = TwoColumns(true);
  content.Children().Append(Text(title));
  FontIcon glyph = Glyph(kExpands);
  Grid::SetColumn(glyph, 1);
  content.Children().Append(glyph);
  Button row;
  row.Style(Resource(L"RowButton"));
  row.Content(content);

  Grid panel = TwoColumns(true);
  panel.Padding({16, 12, 16, 16});
  TextBlock legal = Text(body, StyleNamed(L"Caption"));
  legal.FontFamily(Media::FontFamily(L"Consolas"));
  legal.IsTextSelectionEnabled(true);
  panel.Children().Append(legal);
  Button copy;
  copy.Content(box_value(Tr("複製")));
  copy.VerticalAlignment(VerticalAlignment::Top);
  Automation::AutomationProperties::SetHelpText(copy, title);
  copy.Click([copy, body, owner = hwnd](auto&&, auto&&) {
    std::wstring lines;
    for (wchar_t c : body) lines += c == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, c);
    copy.Content(box_value(Tr(CopyText(owner, lines) ? "已複製" : "無法複製")));
  });
  Grid::SetColumn(copy, 1);
  panel.Children().Append(copy);
  StackPanel shown;
  shown.Style(Resource(L"Panel"));
  shown.Children().Append(panel);

  auto open = [shown, glyph, row, title](bool on) {
    shown.Visibility(on ? Visibility::Visible : Visibility::Collapsed);
    glyph.Glyph(on ? kCollapses : kExpands);
    Automation::AutomationProperties::SetName(row, title + L" " + Tr(on ? "已展開" : "已收合"));
  };
  open(text.GetNamedBoolean(L"open"));
  row.Click([open, shown](auto&&, auto&&) { open(shown.Visibility() == Visibility::Collapsed); });
  StackPanel both;
  both.Children().Append(row);
  both.Children().Append(shown);
  page.Children().Append(both);
}

}  // namespace ProjectKey::Settings10
