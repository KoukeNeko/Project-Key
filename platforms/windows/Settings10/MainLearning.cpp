// 學習紀錄: what the engine learned, listed from its files and deleted from them by the engine's own
// code; the engine reads a changed file again on its own.
#include "Main.h"

#include <algorithm>
#include <memory>

#include "common/LearningFile.h"
#include "model/LearningRecords.h"

namespace ProjectKey::Settings10 {

namespace fs = std::filesystem;
namespace LearningRecords = ProjectKey::LearningRecords;
using Media::SolidColorBrush;

namespace {

// Of the most typed, only so many are listed; the search finds the rest.
constexpr int kTypedListed = 200;

std::string ReadingText(std::string reading) {
  std::replace(reading.begin(), reading.end(), '-', ' ');
  return reading;
}

bool ChoiceMatches(const LearningRecords::Choice& choice, const std::string& query) {
  return choice.word.find(query) != std::string::npos || ReadingText(choice.reading).find(query) != std::string::npos;
}

bool TypedMatches(const LearningRecords::Typed& item, const std::string& query) { return item.text.find(query) != std::string::npos; }

// A dialog cannot open over the records' own, so the confirmations are flyouts on their buttons.
void Confirm(Button button, const hstring& title, const hstring& action, std::function<void()> confirmed) {
  Flyout flyout;
  StackPanel panel;
  panel.Spacing(12);
  panel.MaxWidth(280);
  TextBlock heading = Text(title);
  heading.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
  panel.Children().Append(heading);
  panel.Children().Append(Text(Tr("此操作無法復原。")));
  Button go;
  go.Content(box_value(action));
  go.Click([flyout, confirmed](auto&&, auto&&) {
    flyout.Hide();
    confirmed();
  });
  panel.Children().Append(go);
  flyout.Content(panel);
  flyout.ShowAt(button);
}

// The dialog's content. Its controls hold it weakly: an event may still come once the dialog is closed.
class LearningDialog : public std::enable_shared_from_this<LearningDialog> {
  auto Handler(void (LearningDialog::*action)()) {
    return [weak = weak_from_this(), action](auto&&, auto&&) {
      if (auto self = weak.lock()) (self.get()->*action)();
    };
  }

 public:
  LearningDialog(Style card, Style secondary) : card_(card), secondary_(secondary) {
    for (const char* title : {"選字紀錄", "常用字串"}) {
      PivotItem item;
      item.Header(box_value(Tr(title)));
      tabs_.Items().Append(item);
    }
    search_.PlaceholderText(Tr("搜尋"));
    list_.Spacing(2);
    scroll_.Content(list_);
    scroll_.Height(380);
    message_.HorizontalAlignment(HorizontalAlignment::Center);
    message_.Margin({0, 24, 0, 24});
    message_.TextWrapping(TextWrapping::Wrap);
    retry_.Content(box_value(Tr("重試")));
    deleteMatches_.Content(box_value(Tr("刪除符合項目…")));
    clear_.Content(box_value(Tr("全部清除…")));
    clear_.HorizontalAlignment(HorizontalAlignment::Right);
    Grid actions;
    actions.Children().Append(deleteMatches_);
    actions.Children().Append(clear_);
    content_.Spacing(12);
    content_.Width(480);
    for (const UIElement& child : {UIElement(tabs_), UIElement(search_), UIElement(scroll_), UIElement(message_), UIElement(retry_), UIElement(actions)}) {
      content_.Children().Append(child);
    }
  }

  // Wires the controls and lists the records.
  void Start() {
    deleteMatches_.Click(Handler(&LearningDialog::DeleteMatches));
    clear_.Click(Handler(&LearningDialog::ClearAll));
    search_.TextChanged(Handler(&LearningDialog::Fill));
    tabs_.SelectionChanged(Handler(&LearningDialog::Fill));
    retry_.Click(Handler(&LearningDialog::Refresh));
    Refresh();
  }

  StackPanel content() const { return content_; }
  TextBox search() const { return search_; }

 private:
  bool ShowingTyped() const { return tabs_.SelectedIndex() == 1; }

  void ShowMessage(const hstring& text) {
    message_.Text(text);
    bool rows = list_.Children().Size() > 0;
    scroll_.Visibility(rows ? Visibility::Visible : Visibility::Collapsed);
    message_.Visibility(rows ? Visibility::Collapsed : Visibility::Visible);
  }

  void Refresh() {
    Reload();
    Fill();
  }

  void Reload() {
    LearningFile::lastFailure = nullptr;
    bool ok = false;
    try {
      choices_ = LearningRecords::Choices(folder_);
      typed_ = LearningRecords::TypedText(folder_);
      ok = !LearningFile::lastFailure;
    } catch (const std::exception&) {
      ok = false;
    }
    retry_.Visibility(ok ? Visibility::Collapsed : Visibility::Visible);
    search_.IsEnabled(ok);
    tabs_.IsEnabled(ok);
    clear_.IsEnabled(ok);
    if (!ok) {
      choices_.clear();
      typed_.clear();
      message_.Text(Tr(LearningFile::lastFailure ? LearningFile::lastFailure : "無法讀取紀錄"));
    }
  }

  // false when a file could not be written.
  bool Forget(const std::vector<LearningRecords::Choice>& choices, const std::vector<LearningRecords::Typed>& typed) {
    std::vector<std::string> triples;
    for (const auto& item : typed) triples.push_back(item.triple);
    bool done;
    try {
      done = (choices.empty() || LearningRecords::ForgetChoices(folder_, choices)) &&
             (triples.empty() || LearningRecords::ForgetTyped(folder_, triples));
    } catch (const std::exception&) {
      done = false;
    }
    Reload();
    return done;
  }

  Grid Row(const hstring& title, const hstring& subtitle, const hstring& tag, std::function<bool(LearningDialog&)> forgetRow) {
    Grid grid;
    grid.Style(card_);
    grid.Padding({12, 6, 4, 6});
    grid.MinHeight(0);
    grid.ColumnSpacing(0);
    for (GridLength width : {GridLength{1, GridUnitType::Star}, GridLengthHelper::Auto(), GridLengthHelper::Auto()}) {
      ColumnDefinition column;
      column.Width(width);
      grid.ColumnDefinitions().Append(column);
    }
    StackPanel text;
    text.Children().Append(Text(title));
    text.Children().Append(Text(subtitle, secondary_));
    grid.Children().Append(text);
    if (!tag.empty()) {
      TextBlock label = Text(tag, secondary_);
      label.VerticalAlignment(VerticalAlignment::Center);
      label.Margin({8, 0, 8, 0});
      Grid::SetColumn(label, 1);
      grid.Children().Append(label);
    }
    Button remove;
    remove.Content(SymbolIcon(Symbol::Delete));
    remove.Background(SolidColorBrush(Windows::UI::Colors::Transparent()));
    remove.BorderThickness({0, 0, 0, 0});
    ToolTipService::SetToolTip(remove, box_value(Tr("刪除")));
    Automation::AutomationProperties::SetName(remove, Tr("刪除"));
    // Only the row goes, so the list keeps its scroll position.
    remove.Click([weak = weak_from_this(), grid, forgetRow](auto&&, auto&&) {
      auto self = weak.lock();
      if (!self) return;
      if (!forgetRow(*self)) {
        self->ShowMessage(Tr("無法刪除"));
        self->message_.Visibility(Visibility::Visible);
        return;
      }
      uint32_t index;
      if (self->list_.Children().IndexOf(grid, index)) self->list_.Children().RemoveAt(index);
      self->ShowMessage(Tr("沒有紀錄"));
    });
    Grid::SetColumn(remove, 2);
    grid.Children().Append(remove);
    return grid;
  }

  void Fill() {
    std::string query = to_string(search_.Text());
    list_.Children().Clear();
    if (retry_.Visibility() == Visibility::Visible) {
      deleteMatches_.IsEnabled(false);
      scroll_.Visibility(Visibility::Collapsed);
      message_.Visibility(Visibility::Visible);
      return;
    }
    int matches = 0;
    if (!ShowingTyped()) {
      for (const auto& choice : choices_) {
        if (!ChoiceMatches(choice, query)) continue;
        matches++;
        list_.Children().Append(Row(to_hstring(choice.word), to_hstring(ReadingText(choice.reading)), choice.newWord ? Tr("新詞") : hstring(),
                                   [choice](LearningDialog& self) { return self.Forget({choice}, {}); }));
      }
    } else {
      for (const auto& item : typed_) {
        if (!TypedMatches(item, query) || matches++ >= kTypedListed) continue;
        hstring tag = item.start ? Tr("句首") : item.end ? Tr("句尾") : hstring();
        list_.Children().Append(Row(to_hstring(item.text), Tr("%s 次", std::to_wstring(item.count)), tag,
                                   [item](LearningDialog& self) { return self.Forget({}, {item}); }));
      }
    }
    ShowMessage(Tr("沒有紀錄"));
    deleteMatches_.IsEnabled(!query.empty() && matches > 0);
  }

  // Lists what is left after a deletion, or says that it failed.
  void ShowOutcome(bool done) {
    Fill();
    if (!done) ShowMessage(Tr("無法刪除"));
  }

  void DeleteMatches() {
    std::string query = to_string(search_.Text());
    std::vector<LearningRecords::Choice> choices;
    std::vector<LearningRecords::Typed> typed;
    if (ShowingTyped()) {
      std::copy_if(typed_.begin(), typed_.end(), std::back_inserter(typed), [&](const auto& item) { return TypedMatches(item, query); });
    } else {
      std::copy_if(choices_.begin(), choices_.end(), std::back_inserter(choices), [&](const auto& choice) { return ChoiceMatches(choice, query); });
    }
    Confirm(deleteMatches_, Tr("刪除 %s 筆項目？", std::to_wstring(choices.size() + typed.size())), Tr("刪除"),
            [weak = weak_from_this(), choices, typed] {
              if (auto self = weak.lock()) self->ShowOutcome(self->Forget(choices, typed));
            });
  }

  void ClearAll() {
    Confirm(clear_, Tr("清除所有學習紀錄？"), Tr("清除"), [weak = weak_from_this()] {
      auto self = weak.lock();
      if (!self) return;
      bool done;
      try {
        done = LearningRecords::Clear(self->folder_);
      } catch (const std::exception&) {
        done = false;
      }
      self->Reload();
      self->ShowOutcome(done);
    });
  }

  const fs::path folder_ = UserData();
  std::vector<LearningRecords::Choice> choices_;
  std::vector<LearningRecords::Typed> typed_;
  Style card_, secondary_;
  StackPanel content_, list_;
  Pivot tabs_;
  TextBox search_;
  ScrollViewer scroll_;
  TextBlock message_;
  Button retry_, deleteMatches_, clear_;
};

}  // namespace

fire_and_forget SettingsWindow::ManageLearning() {
  auto records = std::make_shared<LearningDialog>(Resource(L"Card"), StyleNamed(L"Caption"));
  records->Start();
  TypeNatively(records->search());
  ContentDialog dialog;
  dialog.Title(box_value(Tr("學習紀錄")));
  dialog.Content(records->content());
  dialog.CloseButtonText(Tr("完成"));
  dialog.DefaultButton(ContentDialogButton::Close);
  co_await ShowDialog(dialog, root);
}

}  // namespace ProjectKey::Settings10
