// What the settings window reads back to the user: 打字統計, the user's word files and 自我診斷, each
// through the engine's own code (common/TypingStats.h, common/LearningFile.h).
#include "Main.h"

#include <algorithm>
#include <fstream>

#include "common/LearningFile.h"
#include "common/SymbolKeyboard.h"
#include "common/TypingStats.h"

namespace ProjectKey::Settings10 {

namespace fs = std::filesystem;
using Media::SolidColorBrush;

namespace {

SolidColorBrush StatsColor(int rgb) {
  return SolidColorBrush({255, static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb)});
}

TextBlock StatText(const hstring& text, double size = 13) {
  TextBlock block;
  block.Text(text);
  block.FontSize(size);
  block.TextWrapping(TextWrapping::Wrap);
  return block;
}

Grid StatsRow(Panel parent, double gap = 0) {
  Grid row;
  row.ColumnSpacing(gap);
  parent.Children().Append(row);
  return row;
}

void StatsCell(Grid row, const FrameworkElement& child, int weight = 1) {
  Grid::SetColumn(child, row.ColumnDefinitions().Size());
  ColumnDefinition column;
  column.Width({static_cast<double>(weight), GridUnitType::Star});
  row.ColumnDefinitions().Append(column);
  row.Children().Append(child);
}

void ShowStats(StackPanel report, const TypingStats::Dashboard& data) {
  Grid totals = StatsRow(report, 8);
  constexpr const char* titles[] = {"累計擊鍵", "送出字數", "退格率"};
  for (int i = 0; i < 3; i++) {
    StackPanel cell;
    cell.Spacing(2);
    cell.Children().Append(StatText(Tr(titles[i])));
    cell.Children().Append(StatText(to_hstring(data.totals[i]), 20));
    StatsCell(totals, cell);
  }
  constexpr int colors[] = {0x303b42, 0x294d50, 0x236561, 0x148575, 0x18a892, 0x65dfbd};
  constexpr int board = 0x151d21;
  Grid heading = StatsRow(report);
  StatsCell(heading, StatText(Tr("鍵盤熱力圖"), 15));
  StackPanel scale;
  scale.Orientation(Orientation::Horizontal);
  scale.Spacing(3);
  scale.HorizontalAlignment(HorizontalAlignment::Right);
  scale.Children().Append(StatText(Tr("少")));
  for (int color : colors) {
    Border step;
    step.Width(11);
    step.Height(8);
    step.VerticalAlignment(VerticalAlignment::Center);
    step.Background(StatsColor(color));
    step.CornerRadius({2, 2, 2, 2});
    scale.Children().Append(step);
  }
  scale.Children().Append(StatText(Tr("多")));
  StatsCell(heading, scale);

  StackPanel keyboard;
  keyboard.Background(StatsColor(board));
  keyboard.CornerRadius({9, 9, 9, 9});
  keyboard.Padding({5, 5, 5, 5});
  report.Children().Append(keyboard);
  TextBlock detail = StatText(Tr("點選按鍵查看次數"));
  auto selected = std::make_shared<Button>(nullptr);
  for (const auto& keys : data.rows) {
    Grid row = StatsRow(keyboard);
    for (const auto& key : keys) {
      Button cap;
      cap.Content(box_value(to_hstring(key.label)));
      cap.Padding({0, 0, 0, 0});
      cap.Margin({1, 1, 1, 1});
      cap.MinWidth(0);
      cap.MinHeight(0);
      cap.Height(28);
      cap.FontSize(key.width > 4 ? 9 : 11);
      cap.CornerRadius({4, 4, 4, 4});
      cap.HorizontalAlignment(HorizontalAlignment::Stretch);
      cap.Background(StatsColor(key.heat < 0 ? 0x20292f : colors[std::min(key.heat, 5)]));
      cap.Foreground(StatsColor(key.heat >= 4 ? 0x062f29 : 0xffffff));
      cap.BorderBrush(StatsColor(board));
      cap.IsEnabled(key.heat >= 0);
      if (key.join != 0) {  // ISO and JIS Return, across two rows
        cap.Margin({1, key.join > 0 ? 1.0 : 0.0, 1, key.join < 0 ? 1.0 : 0.0});
        cap.Height(29);
        cap.CornerRadius(key.join > 0 ? CornerRadius{4, 4, 0, 4} : CornerRadius{0, 0, 4, 4});
        cap.BorderThickness({1, key.join > 0 ? 1.0 : 0.0, 1, key.join < 0 ? 1.0 : 0.0});
      }
      hstring text = to_hstring(key.detail);
      auto select = [selected, cap, detail, text] {
        if (*selected) selected->BorderBrush(StatsColor(board));
        *selected = cap;
        cap.BorderBrush(StatsColor(0xffffff));
        detail.Text(text);
      };
      if (key.selected) select();
      cap.Click([select](auto&&, auto&&) { select(); });
      ToolTipService::SetToolTip(cap, box_value(text));
      StatsCell(row, cap, key.width);
    }
  }
  report.Children().Append(detail);
  if (!data.other.empty()) report.Children().Append(StatText(L"其他按鍵　" + to_hstring(data.other), 12));

  report.Children().Append(StatText(Tr("手指負荷估算（主鍵區，不含空白鍵）"), 15));
  StackPanel hands;
  hands.Spacing(6);
  report.Children().Append(hands);
  for (const auto& hand : data.hands) {
    Grid pair = StatsRow(hands, 24);
    const std::string& finger = hand[0];
    for (int i = 1; i <= 2; i++) {
      Grid group;
      StatsCell(group, StatText(finger.empty() ? Tr(i == 1 ? "左手" : "右手") : to_hstring(finger)));
      TextBlock value = StatText(to_hstring(hand[i]));
      value.HorizontalAlignment(HorizontalAlignment::Right);
      StatsCell(group, value);
      StatsCell(pair, group);
    }
    if (finger.empty() && data.left >= 0) {
      Grid bar = StatsRow(hands);
      Border left, right;
      left.Height(7);
      left.Background(StatsColor(0x189987));
      right.Height(7);
      right.Background(StatsColor(0x8597ab));
      StatsCell(bar, left, data.left);
      StatsCell(bar, right, 1000 - data.left);
    }
  }

  report.Children().Append(StatText(Tr("最近 7 個使用日 · 擊鍵數"), 15));
  Grid chart = StatsRow(report, 4);
  for (const auto& day : data.days) {
    StackPanel column;
    column.Spacing(4);
    column.VerticalAlignment(VerticalAlignment::Bottom);
    TextBlock count = StatText(to_hstring(day.count), 11), date = StatText(to_hstring(day.date), 11);
    count.TextAlignment(TextAlignment::Center);
    date.TextAlignment(TextAlignment::Center);
    Border bar;
    bar.Height(std::max(1, day.height));
    bar.Background(StatsColor(0x189987));
    bar.Margin({4, 0, 4, 0});
    bar.CornerRadius({3, 3, 3, 3});
    column.Children().Append(count);
    column.Children().Append(bar);
    column.Children().Append(date);
    ToolTipService::SetToolTip(column, box_value(to_hstring(day.detail)));
    StatsCell(chart, column);
  }
}

}  // namespace

void SettingsWindow::LoadStats() {
  statsReport_.Children().Clear();
  fs::path path = UserData() / L"typing-stats.txt";
  std::error_code error;
  bool saved = fs::exists(path, error);
  clearStats_.IsEnabled(saved);
  if (!saved && !error) {
    statsReport_.Children().Append(StatText(Tr("尚無統計資料。啟用統計並輸入文字後，返回此頁查看更新。")));
    return;
  }
  try {
    LearningFile::lastFailure = nullptr;
    TypingStats stats(Utf8(path));
    if (!stats.saved()) throw std::runtime_error("unreadable");
    ShowStats(statsReport_, stats.dashboard(statsShape_.SelectedIndex(), statsLegends_.SelectedIndex()));
  } catch (const std::exception&) {
    statsReport_.Children().Clear();
    statsReport_.Children().Append(StatText(Tr(LearningFile::lastFailure ? LearningFile::lastFailure : "無法讀取統計")));
    Button retry = TextButton("重試");
    retry.Click([this](auto&&, auto&&) { LoadStats(); });
    statsReport_.Children().Append(retry);
  }
}

fire_and_forget SettingsWindow::ClearStats() {
  ContentDialog dialog;
  dialog.Title(box_value(Tr("清除所有打字統計？")));
  dialog.Content(box_value(Tr("此操作無法復原。")));
  dialog.PrimaryButtonText(Tr("清除"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Close);
  if (co_await ShowDialog(dialog, root) != ContentDialogResult::Primary) co_return;
  std::error_code error;
  fs::remove(UserData() / L"typing-stats.txt", error);
  if (error) {
    statsReport_.Children().Append(StatText(Tr("無法清除統計")));
    co_return;
  }
  LoadStats();
}

// Only fixed labels and typed values: registry strings may hold personal data.
std::wstring SettingsWindow::DiagnosticsReport() {
  std::vector<std::wstring> lines = {L"Project Key Diagnostics v1", L"Version: " + version_,
                                     L"Platform: Windows 10.0." + std::to_wstring(WindowsBuild()) + L".0 " +
                                         (NativeMachine() == IMAGE_FILE_MACHINE_ARM64 ? L"Arm64" : L"X64"),
                                     L"Framework: TSF", L"", L"[Settings]"};
  auto choice = [&lines](const wchar_t* key, int fallback, std::vector<std::wstring> options) {
    int index = Read(key, fallback);
    lines.push_back(key + std::wstring(L": ") + (index >= 0 && index < static_cast<int>(options.size()) ? options[index] : L"unknown"));
  };
  std::vector<std::wstring> layouts;
  for (const InputMethod& method : kInputMethods) {
    for (const char* layout : method.layouts) layouts.push_back(std::wstring(to_hstring(layout)) + (method.first == 16 ? L"雙拼" : L""));
  }
  choice(L"KeyboardLayout", 0, layouts);
  if (Read(L"SimplifiedKeyboardLayout", -1) == -1) lines.push_back(L"SimplifiedKeyboardLayout: 與繁體相同");
  else choice(L"SimplifiedKeyboardLayout", -1, layouts);
  lines.push_back(L"CompositionLimit: " + std::to_wstring(Read(L"CompositionLimit", 0)));
  lines.push_back(L"InputWindowScale: " + std::to_wstring(Read(L"InputWindowScale", 100)));
  constexpr std::pair<const wchar_t*, int> flags[] = {
      {L"TraditionalChinese", 1}, {L"Simplified", 0},       {L"EnglishMode", 1},        {L"BoBan", 0},
      {L"OmitTones", 0},          {L"DigitPicks", 0},       {L"ShuangpinKeys", 1},      {L"Abbreviated", 0},
      {L"FuzzySounds", 0},        {L"MixedInput", 1},       {L"ZhuyinKeys", 0},         {L"CapsLockToggle", 0},     {L"EnglishPhraseFirst", 0},
      {L"JapanesePrivate", 0},    {L"JapaneseTraditional", 0}, {L"ModePerApp", 0},     {L"ShowModeOnFocus", 1},
      {L"Juche", 0},              {L"ShiftToggle", 1},      {L"SimplifiedToggle", 0},   {L"FullWidthToggle", 0},
      {L"GameMode", 0},
      {L"EmojiList", 0},          {L"EnglishToZhuyin", 1},  {L"ZhuyinToEnglish", 1},    {L"TabSwitchesMode", 1},
      {L"Dictation", 0},          {L"NextDoubtful", 1},     {L"KeypadPicks", 0},
      {L"TypingCandidates", 1},   {L"ShowModeBadge", 1},    {L"ShowWidthFill", 0},      {L"InputWindow", 0},
      {L"RememberChoices", 1},    {L"TextSnippets", 1},      {L"TextSnippetsInEnglish", 1}, {L"CjkSpacing", 0},
      {L"BackslashKey", 0},       {L"SymbolKeyboard", 0},
  };
  for (auto [key, fallback] : flags) lines.push_back(key + std::wstring(L": ") + (Read(key, fallback) ? L"true" : L"false"));
  choice(L"Cangjie", 0, {L"關閉", L"倉頡", L"速成"});
  choice(L"Japanese", 0, {L"關閉", L"羅馬字", L"注音", L"かな"});
  choice(L"ShiftSide", 0, {L"左右皆可", L"左 Shift", L"右 Shift"});
  choice(L"ControlPunctuation", 1, {L"Shift", L"Ctrl"});
  choice(L"HalfWidthPunctuation", 0, {L"全形", L"半形", L"自訂"});
  int legacySpeech = std::clamp(Read(L"SpeechModel", 2), 0, 2);
  choice(L"AutomaticSpeech", legacySpeech == 2, {L"關閉", L"開啟"});
  choice(L"SpeechChinese", legacySpeech == 2 ? 0 : legacySpeech, {L"台灣黑熊", L"Qwen3-ASR"});
  choice(L"SpeechEnglish", legacySpeech == 2 ? 1 : legacySpeech, {L"台灣黑熊", L"Qwen3-ASR"});
  choice(L"SpeechJapanese", legacySpeech == 2 ? 1 : legacySpeech, {L"台灣黑熊", L"Qwen3-ASR"});
  choice(L"CandidatePosition", 0, {L"游標後", L"游標前"});
  choice(L"SelectionKeys", 0, {L"123456789", L"asdfghjkl", L"asdfgzxcvb", L"自訂"});
  choice(L"SpaceAction", 0, {L"選字", L"輸入空白", L"送出整句", L"無動作"});
  choice(L"ReturnAction", 0, {L"原樣送出", L"送出整句"});
  choice(L"AddWordCursor", 0, {L"移到選取尾端", L"移到句尾", L"停在原地"});
  choice(L"Vertical", 0, {L"橫式", L"直式"});
  choice(L"GridColumns", 0, {L"6", L"7", L"8", L"9"});
  choice(L"RowWidth", 0, {L"自動", L"固定"});
  choice(L"ProofPreview", 2, {L"永遠", L"有可疑字時", L"關閉"});
  choice(L"ChoosingProof", 2, {L"永遠", L"有可疑字時", L"關閉"});
  choice(L"Appearance", 5, {L"深色", L"Acrylic", L"Mica", L"MicaAlt", L"淺色", L"自動"});
  lines.push_back(L"");
  lines.push_back(L"[Speech]");
  auto installed = [](const AddOn& model) -> std::wstring {
    try {
      return AddOnVersion(model).empty() ? L"false" : L"true";
    } catch (const std::exception&) {
      return L"unknown";
    }
  };
  lines.push_back(L"BlackBearInstalled: " + installed(kBlackBear));
  lines.push_back(L"QwenInstalled: " + installed(kQwen));
  std::wstring report;
  for (const auto& line : lines) report += (report.empty() ? L"" : L"\r\n") + line;
  return report;
}

fire_and_forget SettingsWindow::ShowDiagnostics() {
  std::wstring report = DiagnosticsReport();
  TextBox preview;
  preview.AcceptsReturn(true);  // first: a single-line box keeps only the first line of its text
  preview.Text(report);
  preview.IsReadOnly(true);
  preview.MaxHeight(340);
  preview.TextWrapping(TextWrapping::Wrap);
  preview.FontFamily(Media::FontFamily(L"Consolas"));
  StackPanel content;
  content.Spacing(12);
  content.Children().Append(Text(Tr("僅在本機產生。分享前請確認內容。")));
  content.Children().Append(preview);
  ContentDialog dialog;
  dialog.Title(box_value(Tr("自我診斷")));
  dialog.Content(content);
  dialog.PrimaryButtonText(Tr("複製診斷資訊"));
  dialog.CloseButtonText(Tr("完成"));
  dialog.DefaultButton(ContentDialogButton::Close);
  HWND owner = hwnd;
  dialog.PrimaryButtonClick([dialog, owner, report](auto&&, ContentDialogButtonClickEventArgs args) {
    args.Cancel(true);
    dialog.PrimaryButtonText(Tr(CopyText(owner, report) ? "已複製" : "無法複製"));
  });
  co_await ShowDialog(dialog, root);
}

fire_and_forget SettingsWindow::OpenUserFile(Button button, const wchar_t* name, std::string_view header, const char* title) {
  auto path = ProjectKey::Utf8(UserData() / name);
  std::string original;
  while (!LearningFile::Read(path, original, true, LearningFile::Format::Phrases)) {
    ContentDialog error;
    error.Title(box_value(Tr(title)));
    error.Content(box_value(Tr(LearningFile::lastFailure ? LearningFile::lastFailure : "無法開啟")));
    error.PrimaryButtonText(Tr("重試"));
    error.CloseButtonText(Tr("取消"));
    if (co_await ShowDialog(error, button) != ContentDialogResult::Primary) co_return;
  }
  TextBox editor;
  editor.AcceptsReturn(true);
  editor.TextWrapping(TextWrapping::Wrap);
  editor.Height(340);
  editor.IsSpellCheckEnabled(false);
  editor.IsTextPredictionEnabled(false);
  editor.Text(to_hstring(original.empty() ? std::string(header) : original));
  TypeNatively(editor);
  ContentDialog dialog;
  dialog.Title(box_value(Tr(title)));
  TextBlock warning = StatText(L"");
  warning.Visibility(Visibility::Collapsed);
  StackPanel content;
  content.Spacing(8);
  content.Children().Append(warning);
  content.Children().Append(editor);
  dialog.Content(content);
  dialog.PrimaryButtonText(Tr("儲存"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.PrimaryButtonClick([path, original, editor, warning](ContentDialog const& sender, ContentDialogButtonClickEventArgs args) {
    std::string text = to_string(editor.Text());
    // XAML uses carriage returns for paragraph breaks.
    std::string normalized;
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
      normalized += text[i] == '\r' ? '\n' : text[i];
    }
    LearningFile::lastFailure = nullptr;
    if (normalized.find('\0') != std::string::npos || !LearningFile::UpdatePhrases(path, original, normalized)) {
      args.Cancel(true);
      warning.Text(Tr(LearningFile::lastFailure ? LearningFile::lastFailure : "無法儲存"));
      warning.Visibility(Visibility::Visible);
      sender.PrimaryButtonText(Tr("重試"));
    }
  });
  co_await ShowDialog(dialog, root);
}

fire_and_forget SettingsWindow::OpenSymbolKeyboardFile(Button button) {
  std::string path = Utf8(UserData() / L"symbol-keyboard.txt");
  std::string original;
  bool existed = false;
  while (true) {
    auto status = ProjectKey::ReadSymbolKeyboardFile(path, original, existed);
    if (status == ProjectKey::SymbolFileStatus::kOk) break;
    ContentDialog err;
    err.Title(box_value(Tr("自訂鍵盤符號表")));
    err.Content(box_value(Tr(ProjectKey::SymbolFileErrorMessage(status))));
    err.PrimaryButtonText(Tr("重試"));
    err.CloseButtonText(Tr("取消"));
    if (co_await ShowDialog(err, root) != ContentDialogResult::Primary) co_return;
  }
  TextBox editor;
  editor.AcceptsReturn(true);
  editor.TextWrapping(TextWrapping::NoWrap);
  editor.Height(360);
  editor.FontFamily(Media::FontFamily(L"Consolas"));
  editor.IsSpellCheckEnabled(false);
  editor.IsTextPredictionEnabled(false);
  editor.Text(to_hstring(original.empty() ? ProjectKey::DefaultSymbolTableTemplate() : original));
  TypeNatively(editor);
  ContentDialog dialog;
  dialog.Title(box_value(Tr("自訂鍵盤符號表")));
  TextBlock warning = StatText(L"");
  warning.Visibility(Visibility::Collapsed);
  StackPanel content;
  content.Spacing(8);
  content.Children().Append(warning);
  content.Children().Append(editor);
  dialog.Content(content);
  dialog.PrimaryButtonText(Tr("儲存"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.PrimaryButtonClick([path, original, existed, editor, warning](ContentDialog const& sender, ContentDialogButtonClickEventArgs args) {
    std::string text = to_string(editor.Text());
    std::string normalized;
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
      normalized += text[i] == '\r' ? '\n' : text[i];
    }
    auto status = ProjectKey::SaveSymbolKeyboardFile(path, original, existed, normalized);
    if (status == ProjectKey::SymbolFileStatus::kOk) return;
    args.Cancel(true);
    warning.Text(Tr(ProjectKey::SymbolFileErrorMessage(status)));
    warning.Visibility(Visibility::Visible);
    sender.PrimaryButtonText(Tr("重試"));
  });
  co_await ShowDialog(dialog, root);
}

fire_and_forget SettingsWindow::ResetSymbolKeyboardFile(Button button) {
  ContentDialog dialog;
  dialog.Title(box_value(Tr("還原預設鍵盤符號表？")));
  dialog.Content(box_value(Tr("將刪除自訂的符號表設定，並恢復內建的「一般」、「數學」、「特殊」三頁。")));
  dialog.PrimaryButtonText(Tr("還原預設"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Close);
  if (co_await ShowDialog(dialog, root) != ContentDialogResult::Primary) co_return;
  if (!ProjectKey::ResetSymbolKeyboardFile(Utf8(UserData() / L"symbol-keyboard.txt"))) {
    button.Content(box_value(Tr("無法刪除資料")));
  }
}

}  // namespace ProjectKey::Settings10
