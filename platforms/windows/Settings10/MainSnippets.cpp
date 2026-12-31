// 文字範本 (#275) page, editor dialog, and RFC 4180 CSV import/export for Windows 10 Settings.
#include "Main.h"

#include <shobjidl.h>

#include <algorithm>

#include "common/LearningFile.h"
#include "common/TextSnippets.h"

namespace ProjectKey::Settings10 {

namespace fs = std::filesystem;
using Media::FontFamily;
using Media::SolidColorBrush;

namespace {

std::wstring ReplaceArgs(std::wstring text, std::initializer_list<std::wstring> args) {
  for (const auto& arg : args) {
    size_t pos = text.find(L"%s");
    if (pos == std::wstring::npos) break;
    text.replace(pos, 2, arg);
  }
  return text;
}

std::string LowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char ch : s) {
    out.push_back(ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : static_cast<char>(ch));
  }
  return out;
}

bool ContainsInsensitive(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) return true;
  return LowerAscii(haystack).find(LowerAscii(needle)) != std::string::npos;
}

struct CsvPickResult {
  std::optional<std::wstring> path;
  bool failed = false;
};

CsvPickResult PickCsvFile(HWND owner, bool save) {
  com_ptr<IFileDialog> dialog;
  HRESULT hr = CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                save ? IID_IFileSaveDialog : IID_IFileOpenDialog, dialog.put_void());
  if (FAILED(hr) || !dialog) return {std::nullopt, true};
  std::wstring csvLabel(Tr("CSV 檔案"));
  COMDLG_FILTERSPEC filter{csvLabel.c_str(), L"*.csv"};
  dialog->SetFileTypes(1, &filter);
  dialog->SetDefaultExtension(L"csv");
  if (save) dialog->SetFileName(L"snippets.csv");
  hr = dialog->Show(owner);
  if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {std::nullopt, false};
  if (FAILED(hr)) return {std::nullopt, true};
  com_ptr<IShellItem> item;
  if (FAILED(dialog->GetResult(item.put())) || !item) return {std::nullopt, true};
  PWSTR path = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return {std::nullopt, true};
  std::wstring result(path);
  CoTaskMemFree(path);
  return {std::move(result), false};
}

}  // namespace

void SettingsWindow::BuildSnippets() {
  StackPanel page = BeginPage(L"SnippetsItem");
  Group(page, "一般");
  auto textSnippets = Toggle();
  AddCard(page, "啟用文字範本", "輸入自訂代碼後，按 Tab 展開為完整文字（如住址、信箱或常用句）", textSnippets);
  Bind(textSnippets, L"TextSnippets", true);
  auto textSnippetsInEnglish = Toggle();
  cards_[L"TextSnippetsInEnglish"] = AddCard(page, "英文模式也啟用", "在英文模式下輸入代碼時也能按 Tab 展開文字範本", textSnippetsInEnglish);
  Bind(textSnippetsInEnglish, L"TextSnippetsInEnglish", true);

  Group(page, "範本清單");
  snippetsStatus_ = Text(L"", StyleNamed(L"Error"));
  snippetsStatus_.Visibility(Visibility::Collapsed);
  page.Children().Append(snippetsStatus_);

  Grid toolbar;
  toolbar.ColumnSpacing(8);
  for (GridLength w : {GridLength{1, GridUnitType::Star}, GridLengthHelper::Auto(), GridLengthHelper::Auto(),
                       GridLengthHelper::Auto(), GridLengthHelper::Auto()}) {
    ColumnDefinition col;
    col.Width(w);
    toolbar.ColumnDefinitions().Append(col);
  }
  snippetsSearch_ = TextBox();
  TypeNatively(snippetsSearch_);
  snippetsSearch_.TextChanged([this](auto&&, auto&&) { RenderSnippets(); });
  Grid::SetColumn(snippetsSearch_, 0);
  toolbar.Children().Append(snippetsSearch_);

  addSnippet_ = TextButton("新增");
  addSnippet_.Click([this](auto&&, auto&&) { OpenSnippetEditor(std::nullopt); });
  Grid::SetColumn(addSnippet_, 1);
  toolbar.Children().Append(addSnippet_);

  importSnippets_ = TextButton("匯入 CSV…");
  importSnippets_.Click([this](auto&&, auto&&) { ImportSnippetsCsv(); });
  Grid::SetColumn(importSnippets_, 2);
  toolbar.Children().Append(importSnippets_);

  exportSnippets_ = TextButton("匯出 CSV…");
  exportSnippets_.Click([this](auto&&, auto&&) { ExportSnippetsCsv(); });
  Grid::SetColumn(exportSnippets_, 3);
  toolbar.Children().Append(exportSnippets_);

  clearSnippets_ = TextButton("全部清除…");
  clearSnippets_.Click([this](auto&&, auto&&) { ClearSnippets(); });
  Grid::SetColumn(clearSnippets_, 4);
  toolbar.Children().Append(clearSnippets_);
  page.Children().Append(toolbar);

  snippetsList_ = StackPanel();
  snippetsList_.Spacing(4);
  page.Children().Append(snippetsList_);

  snippetsEmpty_ = StackPanel();
  snippetsEmpty_.Spacing(6);
  snippetsEmpty_.Padding({12, 20, 12, 20});
  TextBlock emptyTitle = Text(L"");
  emptyTitle.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
  emptyTitle.HorizontalAlignment(HorizontalAlignment::Center);
  TextBlock emptyDesc = Text(L"", StyleNamed(L"Secondary"));
  emptyDesc.HorizontalAlignment(HorizontalAlignment::Center);
  snippetsEmpty_.Children().Append(emptyTitle);
  snippetsEmpty_.Children().Append(emptyDesc);
  page.Children().Append(snippetsEmpty_);

  Grid footer;
  snippetsCount_ = Text(L"", StyleNamed(L"Caption"));
  TextBlock encrypted = Text(L"", StyleNamed(L"Caption"));
  encrypted.HorizontalAlignment(HorizontalAlignment::Right);
  footer.Children().Append(snippetsCount_);
  footer.Children().Append(encrypted);
  page.Children().Append(footer);

  Localize([this, emptyTitle, emptyDesc, encrypted] {
    snippetsSearch_.PlaceholderText(Tr("搜尋代碼或內容…"));
    emptyTitle.Text(Tr("尚未建立文字範本"));
    emptyDesc.Text(Tr("建立代碼與常用文字的對應，例如輸入 ad 按 Tab 即展開為完整住址。"));
    encrypted.Text(Tr("本機加密儲存"));
    RenderSnippets();
  });
  showDefaults_.push_back([this] { ReloadSnippets(); });
  ReloadSnippets();
}

void SettingsWindow::ReloadSnippets() {
  snippetsStatus_.Visibility(Visibility::Collapsed);
  const std::string path = Utf8(UserData() / kTextSnippetsFile);
  if (ReadSnippetsFile(path, snippets_, snippetsRaw_)) {
    snippetsLoaded_ = true;
  } else {
    snippetsLoaded_ = false;
    snippets_.clear();
    snippetsRaw_.clear();
    snippetsStatus_.Text(Tr(LearningFile::lastFailure ? LearningFile::lastFailure : "無法讀取文字範本"));
    snippetsStatus_.Visibility(Visibility::Visible);
  }
  RenderSnippets();
}

bool SettingsWindow::SaveSnippets(std::vector<TextSnippet> updated) {
  if (!snippetsLoaded_) {
    ReloadSnippets();
    if (snippetsLoaded_) {
      snippetsStatus_.Text(Tr(LearningFile::kConflict));
      snippetsStatus_.Visibility(Visibility::Visible);
    }
    return false;
  }
  const std::string path = Utf8(UserData() / kTextSnippetsFile);
  std::string savedRaw;
  if (SaveSnippetsFile(path, snippetsRaw_, updated, &savedRaw)) {
    snippets_ = std::move(updated);
    snippetsRaw_ = std::move(savedRaw);
    snippetsStatus_.Visibility(Visibility::Collapsed);
    RenderSnippets();
    return true;
  }
  const char* err = LearningFile::lastFailure ? LearningFile::lastFailure : "無法儲存文字範本";
  ReloadSnippets();
  snippetsStatus_.Text(Tr(err));
  snippetsStatus_.Visibility(Visibility::Visible);
  return false;
}

void SettingsWindow::RenderSnippets() {
  if (!snippetsList_) return;
  snippetsList_.Children().Clear();
  addSnippet_.IsEnabled(snippetsLoaded_);
  importSnippets_.IsEnabled(snippetsLoaded_);
  exportSnippets_.IsEnabled(snippetsLoaded_ && !snippets_.empty());
  clearSnippets_.IsEnabled(snippetsLoaded_ && !snippets_.empty());

  const std::string query = to_string(snippetsSearch_.Text());
  std::vector<TextSnippet> matched;
  for (const auto& item : snippets_) {
    if (query.empty() || ContainsInsensitive(item.code, query) || ContainsInsensitive(item.text, query)) {
      matched.push_back(item);
    }
  }

  snippetsEmpty_.Visibility(snippetsLoaded_ && snippets_.empty() ? Visibility::Visible : Visibility::Collapsed);
  if (snippetsLoaded_ && !snippets_.empty() && matched.empty()) {
    TextBlock none = Text(Tr("沒有符合的文字範本"), StyleNamed(L"Secondary"));
    none.HorizontalAlignment(HorizontalAlignment::Center);
    none.Margin({0, 16, 0, 16});
    snippetsList_.Children().Append(none);
  } else {
    Style card = Resource(L"Card");
    Style caption = StyleNamed(L"Caption");
    for (const auto& item : matched) {
      Grid row;
      row.Style(card);
      row.Padding({12, 8, 8, 8});
      row.MinHeight(0);
      row.ColumnSpacing(10);
      for (GridLength w : {GridLength{96, GridUnitType::Pixel}, GridLength{1, GridUnitType::Star},
                           GridLengthHelper::Auto(), GridLengthHelper::Auto()}) {
        ColumnDefinition col;
        col.Width(w);
        row.ColumnDefinitions().Append(col);
      }
      TextBlock codeLabel = Text(to_hstring(item.code));
      codeLabel.FontFamily(FontFamily(L"Consolas"));
      codeLabel.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
      codeLabel.VerticalAlignment(VerticalAlignment::Center);
      Grid::SetColumn(codeLabel, 0);
      row.Children().Append(codeLabel);

      size_t nl = item.text.find('\n');
      size_t lines = static_cast<size_t>(std::count(item.text.begin(), item.text.end(), '\n')) + 1;
      std::string firstLine = nl == std::string::npos ? item.text : item.text.substr(0, nl);
      Grid preview;
      preview.ColumnSpacing(6);
      preview.VerticalAlignment(VerticalAlignment::Center);
      ColumnDefinition bodyCol;
      bodyCol.Width(GridLength{1, GridUnitType::Star});
      ColumnDefinition tagCol;
      tagCol.Width(GridLengthHelper::Auto());
      preview.ColumnDefinitions().Append(bodyCol);
      preview.ColumnDefinitions().Append(tagCol);
      TextBlock body = Text(to_hstring(firstLine));
      body.TextTrimming(TextTrimming::CharacterEllipsis);
      body.MaxLines(1);
      body.VerticalAlignment(VerticalAlignment::Center);
      Grid::SetColumn(body, 0);
      preview.Children().Append(body);
      if (lines > 1) {
        TextBlock lineTag = Text(Tr("%s 行", std::to_wstring(lines)), caption);
        lineTag.VerticalAlignment(VerticalAlignment::Center);
        Grid::SetColumn(lineTag, 1);
        preview.Children().Append(lineTag);
      }
      Grid::SetColumn(preview, 1);
      row.Children().Append(preview);

      Button edit;
      edit.Content(SymbolIcon(Symbol::Edit));
      edit.Background(SolidColorBrush(Windows::UI::Colors::Transparent()));
      edit.BorderThickness({0, 0, 0, 0});
      ToolTipService::SetToolTip(edit, box_value(Tr("編輯")));
      Automation::AutomationProperties::SetName(edit, Tr("編輯"));
      edit.Click([this, item](auto&&, auto&&) { OpenSnippetEditor(item); });
      Grid::SetColumn(edit, 2);
      row.Children().Append(edit);

      Button remove;
      remove.Content(SymbolIcon(Symbol::Delete));
      remove.Background(SolidColorBrush(Windows::UI::Colors::Transparent()));
      remove.BorderThickness({0, 0, 0, 0});
      ToolTipService::SetToolTip(remove, box_value(Tr("刪除")));
      Automation::AutomationProperties::SetName(remove, Tr("刪除"));
      remove.Click([this, code = item.code](auto&&, auto&&) {
        std::vector<TextSnippet> updated;
        for (const auto& s : snippets_) {
          if (s.code != code) updated.push_back(s);
        }
        SaveSnippets(std::move(updated));
      });
      Grid::SetColumn(remove, 3);
      row.Children().Append(remove);
      snippetsList_.Children().Append(row);
    }
  }

  if (query.empty()) {
    snippetsCount_.Text(Tr("共 %s 筆範本", std::to_wstring(snippets_.size())));
  } else {
    snippetsCount_.Text(hstring(ReplaceArgs(std::wstring(Tr("顯示 %s / %s 筆")),
                                            {std::to_wstring(matched.size()), std::to_wstring(snippets_.size())})));
  }
}

fire_and_forget SettingsWindow::OpenSnippetEditor(std::optional<TextSnippet> existing) {
  TextBox codeBox;
  codeBox.Header(box_value(Tr("代碼")));
  codeBox.PlaceholderText(Tr("例如 ad、mail、;addr"));
  codeBox.FontFamily(FontFamily(L"Consolas"));
  if (existing) codeBox.Text(to_hstring(existing->code));
  TypeNatively(codeBox);

  TextBlock codeErr = Text(L"", StyleNamed(L"Error"));
  codeErr.Visibility(Visibility::Collapsed);

  TextBox textBox;
  textBox.Header(box_value(Tr("範本內容")));
  textBox.AcceptsReturn(true);
  textBox.TextWrapping(TextWrapping::Wrap);
  textBox.Height(140);
  if (existing) textBox.Text(to_hstring(existing->text));
  TypeNatively(textBox);

  TextBlock textErr = Text(L"", StyleNamed(L"Error"));
  textErr.Visibility(Visibility::Collapsed);

  Button retryBtn = TextButton("重試");
  retryBtn.Visibility(Visibility::Collapsed);

  StackPanel panel;
  panel.Spacing(8);
  panel.Width(440);
  panel.Children().Append(codeBox);
  panel.Children().Append(codeErr);
  panel.Children().Append(textBox);
  panel.Children().Append(textErr);
  panel.Children().Append(retryBtn);

  ContentDialog dialog;
  dialog.Title(box_value(Tr(existing ? "編輯文字範本" : "新增文字範本")));
  dialog.Content(panel);
  dialog.PrimaryButtonText(Tr("儲存"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Primary);

  auto validate = [this, existing, codeBox, textBox, codeErr, textErr, retryBtn, dialog]() -> bool {
    std::string rawCode = to_string(codeBox.Text());
    std::string normCode = NormalizeSnippetCode(rawCode);
    const bool atLimit = !existing && snippets_.size() >= kMaxSnippetCount;
    const char* cErr = ValidateSnippetCode(rawCode);
    hstring cMsg;
    if (atLimit) {
      cMsg = Tr("已達範本數量上限（5,000 筆）");
    } else if (cErr) {
      cMsg = Tr(cErr);
    } else if ((!existing || normCode != existing->code) &&
               std::any_of(snippets_.begin(), snippets_.end(), [&](const TextSnippet& s) { return s.code == normCode; })) {
      cMsg = Tr("代碼「%s」已存在", std::wstring(to_hstring(normCode)));
    }
    std::string body = NormalizeSnippetText(to_string(textBox.Text()));
    const char* tErr = ValidateSnippetText(body);
    codeErr.Text(cMsg);
    codeErr.Visibility((atLimit || !rawCode.empty()) && !cMsg.empty() ? Visibility::Visible : Visibility::Collapsed);
    textErr.Text(tErr ? Tr(tErr) : hstring());
    textErr.Visibility(!body.empty() && tErr ? Visibility::Visible : Visibility::Collapsed);
    retryBtn.Visibility(snippetsLoaded_ ? Visibility::Collapsed : Visibility::Visible);
    bool ok = snippetsLoaded_ && cMsg.empty() && !tErr;
    dialog.IsPrimaryButtonEnabled(ok);
    return ok;
  };
  auto retryClick = retryBtn.Click(winrt::auto_revoke, [this, textErr, validate](auto&&, auto&&) {
    ReloadSnippets();
    validate();
    if (!snippetsLoaded_) {
      textErr.Text(snippetsStatus_.Text());
      textErr.Visibility(Visibility::Visible);
    }
  });
  auto codeChanged = codeBox.TextChanged(winrt::auto_revoke, [validate](auto&&, auto&&) { validate(); });
  auto textChanged = textBox.TextChanged(winrt::auto_revoke, [validate](auto&&, auto&&) { validate(); });
  validate();

  auto primaryClick = dialog.PrimaryButtonClick(
      winrt::auto_revoke,
      [this, existing, codeBox, textBox, textErr, validate](auto&&, ContentDialogButtonClickEventArgs const& args) {
        if (!validate()) {
          args.Cancel(true);
          return;
        }
        std::string normCode = NormalizeSnippetCode(to_string(codeBox.Text()));
        std::string body = NormalizeSnippetText(to_string(textBox.Text()));
        auto updated = snippets_;
        if (existing) {
          auto it = std::find_if(updated.begin(), updated.end(), [&](const TextSnippet& s) { return s.code == existing->code; });
          if (it != updated.end()) *it = {normCode, body};
          else updated.push_back({normCode, body});
        } else {
          updated.push_back({normCode, body});
        }
        if (!SaveSnippets(std::move(updated))) {
          hstring err = snippetsStatus_.Text();
          validate();
          textErr.Text(err);
          textErr.Visibility(Visibility::Visible);
          args.Cancel(true);
        }
      });

  co_await ShowDialog(dialog, root);
}

fire_and_forget SettingsWindow::ImportSnippetsCsv() {
  auto picked = PickCsvFile(hwnd, /*save=*/false);
  if (picked.failed) {
    snippetsStatus_.Text(Tr("無法讀取文字範本"));
    snippetsStatus_.Visibility(Visibility::Visible);
    co_return;
  }
  if (!picked.path) co_return;
  std::string bytes;
  const char* errKey = nullptr;
  if (!ReadCsvImportFile(Utf8(*picked.path), bytes, errKey)) {
    snippetsStatus_.Text(Tr(errKey ? errKey : "無法讀取文字範本"));
    snippetsStatus_.Visibility(Visibility::Visible);
    co_return;
  }
  bool detectedHeader = DetectSnippetCsvHeader(bytes);
  auto initial = PreviewSnippetsCsv(bytes, snippets_, detectedHeader);
  if (initial.status != SnippetCsvStatus::kOk) {
    snippetsStatus_.Text(Tr(initial.error.empty() ? "無法讀取文字範本" : initial.error.c_str()));
    snippetsStatus_.Visibility(Visibility::Visible);
    co_return;
  }

  TextBlock summary = Text(L"");
  summary.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
  CheckBox headerCheck;
  headerCheck.Content(box_value(Tr("略過首列標題")));
  headerCheck.IsChecked(detectedHeader);
  ComboBox policyBox = Combo({"略過重複（保留現有）", "覆蓋現有項目", "取代全部現有範本"}, 280);
  policyBox.Header(box_value(Tr("遇到重複代碼時的處理方式")));
  policyBox.SelectedIndex(0);
  TextBlock replaceWarn = Text(Tr("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。", std::to_wstring(snippets_.size())),
                               StyleNamed(L"Error"));
  replaceWarn.Visibility(Visibility::Collapsed);
  Button retryImportBtn = TextButton("重試");
  retryImportBtn.Visibility(Visibility::Collapsed);
  StackPanel rowsPanel;
  rowsPanel.Spacing(4);
  ScrollViewer scroll;
  scroll.Content(rowsPanel);
  scroll.Height(240);

  StackPanel panel;
  panel.Spacing(10);
  panel.Width(500);
  for (const UIElement& child : {UIElement(summary), UIElement(headerCheck), UIElement(policyBox), UIElement(replaceWarn), UIElement(retryImportBtn), UIElement(scroll)}) {
    panel.Children().Append(child);
  }

  ContentDialog dialog;
  std::wstring title = std::wstring(Tr("匯入 CSV 預覽")) + L" — " + fs::path(*picked.path).filename().wstring();
  dialog.Title(box_value(hstring(title)));
  dialog.Content(panel);
  dialog.PrimaryButtonText(Tr("儲存"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Primary);

  auto refresh = [this, bytes, summary, headerCheck, policyBox, replaceWarn, retryImportBtn, rowsPanel, dialog] {
    if (!snippetsLoaded_) {
      rowsPanel.Children().Clear();
      replaceWarn.Text(snippetsStatus_.Text());
      replaceWarn.Visibility(Visibility::Visible);
      retryImportBtn.Visibility(Visibility::Visible);
      dialog.IsPrimaryButtonEnabled(false);
      return;
    }
    retryImportBtn.Visibility(Visibility::Collapsed);
    bool skip = headerCheck.IsChecked() && headerCheck.IsChecked().Value();
    int policy = std::max(0, policyBox.SelectedIndex());
    replaceWarn.Visibility(policy == 2 && !snippets_.empty() ? Visibility::Visible : Visibility::Collapsed);
    auto preview = PreviewSnippetsCsv(bytes, snippets_, skip);
    rowsPanel.Children().Clear();
    if (preview.status != SnippetCsvStatus::kOk) {
      summary.Text(Tr(preview.error.empty() ? "無法讀取文字範本" : preview.error.c_str()));
      dialog.IsPrimaryButtonEnabled(false);
      return;
    }
    std::wstring parts = std::wstring(Tr("可新增 %s 筆", std::to_wstring(preview.addCount)));
    if (preview.duplicateCount > 0) parts += L" · " + std::wstring(Tr("代碼重複 %s 筆", std::to_wstring(preview.duplicateCount)));
    if (preview.errorCount > 0) parts += L" · " + std::wstring(Tr("格式略過 %s 筆", std::to_wstring(preview.errorCount)));
    summary.Text(hstring(parts));
    size_t writeCount = policy == 0 ? preview.addCount : preview.addCount + preview.duplicateCount;
    size_t resultingCount = policy == 2 ? (preview.addCount + preview.duplicateCount)
                                        : (snippets_.size() + preview.addCount);
    const bool exceedsLimit = resultingCount > kMaxSnippetCount;
    if (exceedsLimit) {
      replaceWarn.Text(Tr("已達範本數量上限（5,000 筆）"));
      replaceWarn.Visibility(Visibility::Visible);
    } else {
      replaceWarn.Text(Tr("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。", std::to_wstring(snippets_.size())));
      replaceWarn.Visibility(policy == 2 && !snippets_.empty() ? Visibility::Visible : Visibility::Collapsed);
    }
    dialog.PrimaryButtonText(Tr(policy == 2 ? "取代並匯入 %s 筆範本" : "匯入 %s 筆範本", std::to_wstring(writeCount)));
    dialog.IsPrimaryButtonEnabled(writeCount > 0 && !exceedsLimit);
    const size_t shown = std::min(preview.rows.size(), kMaxSnippetPreviewDisplayRows);
    for (size_t i = 0; i < shown; ++i) {
      const auto& r = preview.rows[i];
      Grid row;
      row.ColumnSpacing(8);
      for (GridLength w : {GridLength{56, GridUnitType::Pixel}, GridLength{88, GridUnitType::Pixel}, GridLength{1, GridUnitType::Star}}) {
        ColumnDefinition col;
        col.Width(w);
        row.ColumnDefinitions().Append(col);
      }
      const char* statusKey = r.kind == SnippetImportRowKind::kAdd ? "新增"
                            : r.kind == SnippetImportRowKind::kDuplicate ? (policy == 0 ? "略過" : policy == 1 ? "覆蓋" : "取代")
                            : "錯誤";
      TextBlock st = Text(Tr(statusKey));
      st.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
      TextBlock cd = Text(to_hstring(r.code.empty() ? "—" : r.code));
      cd.FontFamily(FontFamily(L"Consolas"));
      hstring detail = r.kind == SnippetImportRowKind::kError
                           ? hstring(ReplaceArgs(std::wstring(Tr("第 %s 行：%s")),
                                                 {std::to_wstring(r.lineNumber), std::wstring(Tr(r.error.c_str()))}))
                           : to_hstring(FormatSnippetPreview(r.text, 64));
      TextBlock dt = Text(detail);
      dt.TextTrimming(TextTrimming::CharacterEllipsis);
      dt.MaxLines(1);
      Grid::SetColumn(st, 0);
      Grid::SetColumn(cd, 1);
      Grid::SetColumn(dt, 2);
      row.Children().Append(st);
      row.Children().Append(cd);
      row.Children().Append(dt);
      rowsPanel.Children().Append(row);
    }
    const size_t totalRows = preview.addCount + preview.duplicateCount + preview.errorCount;
    if (totalRows > shown) {
      TextBlock more = Text(Tr("尚有 %s 筆未顯示", std::to_wstring(totalRows - shown)), StyleNamed(L"Caption"));
      more.HorizontalAlignment(HorizontalAlignment::Center);
      more.Margin({0, 6, 0, 2});
      rowsPanel.Children().Append(more);
    }
  };
  auto retryImportClick = retryImportBtn.Click(winrt::auto_revoke, [this, refresh](auto&&, auto&&) {
    ReloadSnippets();
    refresh();
  });
  auto headerChecked = headerCheck.Checked(winrt::auto_revoke, [refresh](auto&&, auto&&) { refresh(); });
  auto headerUnchecked = headerCheck.Unchecked(winrt::auto_revoke, [refresh](auto&&, auto&&) { refresh(); });
  auto policyChanged = policyBox.SelectionChanged(winrt::auto_revoke, [refresh](auto&&, auto&&) { refresh(); });
  refresh();

  auto primaryClick = dialog.PrimaryButtonClick(
      winrt::auto_revoke,
      [this, bytes, headerCheck, policyBox, replaceWarn, refresh](auto&&, ContentDialogButtonClickEventArgs const& args) {
        if (!snippetsLoaded_) {
          replaceWarn.Text(snippetsStatus_.Text());
          replaceWarn.Visibility(Visibility::Visible);
          args.Cancel(true);
          return;
        }
        bool skip = headerCheck.IsChecked() && headerCheck.IsChecked().Value();
        int policy = std::max(0, policyBox.SelectedIndex());
        auto preview = PreviewSnippetsCsv(bytes, snippets_, skip);
        if (preview.status != SnippetCsvStatus::kOk) {
          args.Cancel(true);
          return;
        }
        auto applied = ApplySnippetsImport(snippets_, preview, static_cast<SnippetConflictPolicy>(policy));
        if (applied.limitReached) {
          replaceWarn.Text(Tr("已達範本數量上限（5,000 筆）"));
          replaceWarn.Visibility(Visibility::Visible);
          args.Cancel(true);
          return;
        }
        if (!SaveSnippets(std::move(applied.snippets))) {
          hstring err = snippetsStatus_.Text();
          refresh();
          replaceWarn.Text(err);
          replaceWarn.Visibility(Visibility::Visible);
          args.Cancel(true);
        }
      });

  co_await ShowDialog(dialog, root);
}

void SettingsWindow::ExportSnippetsCsv() {
  auto picked = PickCsvFile(hwnd, /*save=*/true);
  if (picked.failed) {
    snippetsStatus_.Text(Tr("匯出失敗，請確認寫入權限後重試。"));
    snippetsStatus_.Visibility(Visibility::Visible);
    return;
  }
  if (!picked.path) return;
  if (!WriteCsvExportFile(Utf8(*picked.path), FormatSnippetsCsv(snippets_))) {
    snippetsStatus_.Text(Tr("匯出失敗，請確認寫入權限後重試。"));
    snippetsStatus_.Visibility(Visibility::Visible);
  }
}

fire_and_forget SettingsWindow::ClearSnippets() {
  ContentDialog dialog;
  dialog.Title(box_value(Tr("清除所有文字範本？")));
  dialog.Content(box_value(Tr("此操作無法復原。")));
  dialog.PrimaryButtonText(Tr("清除"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Close);
  if (co_await ShowDialog(dialog, root) == ContentDialogResult::Primary) {
    SaveSnippets({});
  }
}

}  // namespace ProjectKey::Settings10
