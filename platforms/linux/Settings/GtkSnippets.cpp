// 文字範本 (#275) manager, editor dialog, and RFC 4180 CSV import/export for Linux GTK4/Libadwaita.
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/LearningFile.h"
#include "common/TextSnippets.h"
#include "Gtk.h"

namespace {

using namespace ProjectKey;

std::string TrArgs(const char* source, std::initializer_list<std::string> args) {
  std::string text = Interface::Tr(source);
  for (const auto& arg : args) {
    size_t pos = text.find("%s");
    if (pos == std::string::npos) break;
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

struct SnippetsUI {
  std::filesystem::path file = UserData() / kTextSnippetsFile;
  std::vector<TextSnippet> snippets;
  std::string rawOriginal;
  bool loaded = false;

  GtkWidget* root = nullptr;
  GtkWidget* errorLabel = nullptr;
  GtkEditable* search = nullptr;
  GtkWidget* addBtn = nullptr;
  GtkWidget* importBtn = nullptr;
  GtkWidget* exportBtn = nullptr;
  GtkWidget* clearBtn = nullptr;
  GtkListBox* list = nullptr;
  GtkWidget* emptyBox = nullptr;
  GtkLabel* countLabel = nullptr;
  GtkLabel* encryptedLabel = nullptr;
};

void ReloadSnippets(SnippetsUI* ui);
void RenderSnippets(SnippetsUI* ui);
bool SaveSnippets(SnippetsUI* ui, std::vector<TextSnippet> updated);
void OpenSnippetEditor(SnippetsUI* ui, std::optional<TextSnippet> existing);
void OpenCsvImportPreview(SnippetsUI* ui, const std::string& fileName, std::string csvBytes);

void SetError(SnippetsUI* ui, const char* key) {
  if (!key || !*key) {
    gtk_widget_set_visible(ui->errorLabel, false);
    return;
  }
  gtk_label_set_text(GTK_LABEL(ui->errorLabel), Interface::Tr(key));
  gtk_widget_set_visible(ui->errorLabel, true);
}

void ReloadSnippets(SnippetsUI* ui) {
  SetError(ui, nullptr);
  if (ReadSnippetsFile(ui->file.string(), ui->snippets, ui->rawOriginal)) {
    ui->loaded = true;
  } else {
    ui->loaded = false;
    ui->snippets.clear();
    ui->rawOriginal.clear();
    SetError(ui, LearningFile::lastFailure ? LearningFile::lastFailure : "無法讀取文字範本");
  }
  RenderSnippets(ui);
}

bool SaveSnippets(SnippetsUI* ui, std::vector<TextSnippet> updated) {
  if (!ui->loaded) {
    ReloadSnippets(ui);
    if (ui->loaded) SetError(ui, LearningFile::kConflict);
    return false;
  }
  std::string savedRaw;
  if (SaveSnippetsFile(ui->file.string(), ui->rawOriginal, updated, &savedRaw)) {
    ui->snippets = std::move(updated);
    ui->rawOriginal = std::move(savedRaw);
    SetError(ui, nullptr);
    RenderSnippets(ui);
    return true;
  }
  const char* err = LearningFile::lastFailure ? LearningFile::lastFailure : "無法儲存文字範本";
  ReloadSnippets(ui);
  SetError(ui, err);
  return false;
}

GtkWidget* SnippetRow(SnippetsUI* ui, const TextSnippet& item) {
  GtkWidget* row = adw_action_row_new();
  g_object_set_data(G_OBJECT(row), "no-translate", GINT_TO_POINTER(1));
  g_object_set_data(G_OBJECT(row), "not-setting", GINT_TO_POINTER(1));
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), false);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), item.code.c_str());

  size_t nl = item.text.find('\n');
  size_t lines = static_cast<size_t>(std::count(item.text.begin(), item.text.end(), '\n')) + 1;
  std::string subtitle = nl == std::string::npos ? item.text : item.text.substr(0, nl);
  if (lines > 1) subtitle += " (" + TrArgs("%s 行", {std::to_string(lines)}) + ")";
  adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle.c_str());

  GtkWidget* edit = gtk_button_new_from_icon_name("document-edit-symbolic");
  gtk_widget_add_css_class(edit, "flat");
  gtk_widget_set_valign(edit, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(edit, Interface::Tr("編輯"));
  gtk_accessible_update_property(GTK_ACCESSIBLE(edit), GTK_ACCESSIBLE_PROPERTY_LABEL, Interface::Tr("編輯"), -1);
  auto* editAction = new std::function<void()>([ui, item] { OpenSnippetEditor(ui, item); });
  g_object_set_data_full(G_OBJECT(edit), "action", editAction, +[](gpointer p) { delete static_cast<std::function<void()>*>(p); });
  g_signal_connect(edit, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer) {
    (*static_cast<std::function<void()>*>(g_object_get_data(G_OBJECT(b), "action")))();
  }), nullptr);
  adw_action_row_add_suffix(ADW_ACTION_ROW(row), edit);

  GtkWidget* remove = gtk_button_new_from_icon_name("user-trash-symbolic");
  gtk_widget_add_css_class(remove, "flat");
  gtk_widget_set_valign(remove, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(remove, Interface::Tr("刪除"));
  gtk_accessible_update_property(GTK_ACCESSIBLE(remove), GTK_ACCESSIBLE_PROPERTY_LABEL, Interface::Tr("刪除"), -1);
  auto* delAction = new std::function<void()>([ui, code = item.code] {
    std::vector<TextSnippet> updated;
    for (const auto& s : ui->snippets) {
      if (s.code != code) updated.push_back(s);
    }
    SaveSnippets(ui, std::move(updated));
  });
  g_object_set_data_full(G_OBJECT(remove), "action", delAction, +[](gpointer p) { delete static_cast<std::function<void()>*>(p); });
  g_signal_connect(remove, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer) {
    (*static_cast<std::function<void()>*>(g_object_get_data(G_OBJECT(b), "action")))();
  }), nullptr);
  adw_action_row_add_suffix(ADW_ACTION_ROW(row), remove);
  return row;
}

void RenderSnippets(SnippetsUI* ui) {
  gtk_list_box_remove_all(ui->list);
  gtk_widget_set_sensitive(ui->addBtn, ui->loaded);
  gtk_widget_set_sensitive(ui->importBtn, ui->loaded);
  gtk_widget_set_sensitive(ui->exportBtn, ui->loaded && !ui->snippets.empty());
  gtk_widget_set_sensitive(ui->clearBtn, ui->loaded && !ui->snippets.empty());

  std::string query = gtk_editable_get_text(ui->search);
  size_t matched = 0;
  for (const auto& item : ui->snippets) {
    if (!ContainsInsensitive(item.code, query) && !ContainsInsensitive(item.text, query)) continue;
    ++matched;
    gtk_list_box_append(ui->list, SnippetRow(ui, item));
  }
  gtk_widget_set_visible(GTK_WIDGET(ui->list), matched > 0);
  gtk_widget_set_visible(ui->emptyBox, ui->loaded && matched == 0);
  if (ui->loaded && matched == 0) {
    adw_status_page_set_title(ADW_STATUS_PAGE(ui->emptyBox),
                              Interface::Tr(ui->snippets.empty() ? "尚未建立文字範本" : "沒有符合的文字範本"));
    adw_status_page_set_description(
        ADW_STATUS_PAGE(ui->emptyBox),
        ui->snippets.empty() ? Interface::Tr("建立代碼與常用文字的對應，例如輸入 ad 按 Tab 即展開為完整住址。") : "");
  }
  std::string countText = query.empty()
                              ? TrArgs("共 %s 筆範本", {std::to_string(ui->snippets.size())})
                              : TrArgs("顯示 %s / %s 筆", {std::to_string(matched), std::to_string(ui->snippets.size())});
  gtk_label_set_text(ui->countLabel, countText.c_str());
  gtk_label_set_text(ui->encryptedLabel, Interface::Tr("本機加密儲存"));
}

void OpenSnippetEditor(SnippetsUI* ui, std::optional<TextSnippet> existing) {
  struct EditorState {
    SnippetsUI* ui;
    std::optional<TextSnippet> existing;
    AdwDialog* dialog;
    GtkEditable* codeEntry;
    GtkTextBuffer* textBuffer;
    GtkLabel* codeErr;
    GtkLabel* textErr;
    GtkWidget* retryBtn;
    GtkWidget* saveBtn;
    bool (*validate)(EditorState*) = nullptr;
  };
  AdwDialog* dialog = adw_dialog_new();
  adw_dialog_set_title(dialog, Interface::Tr(existing ? "編輯文字範本" : "新增文字範本"));
  adw_dialog_set_content_width(dialog, 480);
  adw_dialog_set_content_height(dialog, 360);

  GtkWidget* header = adw_header_bar_new();
  adw_header_bar_set_show_start_title_buttons(ADW_HEADER_BAR(header), false);
  adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(header), false);
  GtkWidget* cancel = gtk_button_new_with_label(Interface::Tr("取消"));
  GtkWidget* save = gtk_button_new_with_label(Interface::Tr("儲存"));
  gtk_widget_add_css_class(save, "suggested-action");
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), cancel);
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), save);

  GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  for (auto m : {gtk_widget_set_margin_start, gtk_widget_set_margin_end, gtk_widget_set_margin_top, gtk_widget_set_margin_bottom}) {
    m(box, 16);
  }
  GtkWidget* codeLbl = gtk_label_new(Interface::Tr("代碼"));
  gtk_widget_set_halign(codeLbl, GTK_ALIGN_START);
  GtkWidget* codeEntry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(codeEntry), Interface::Tr("例如 ad、mail、;addr"));
  if (existing) gtk_editable_set_text(GTK_EDITABLE(codeEntry), existing->code.c_str());
  GtkWidget* codeErr = gtk_label_new(nullptr);
  gtk_widget_set_halign(codeErr, GTK_ALIGN_START);
  gtk_widget_add_css_class(codeErr, "error");
  gtk_widget_set_visible(codeErr, false);

  GtkWidget* textLbl = gtk_label_new(Interface::Tr("範本內容"));
  gtk_widget_set_halign(textLbl, GTK_ALIGN_START);
  GtkWidget* textView = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(textView), GTK_WRAP_WORD_CHAR);
  GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textView));
  if (existing) gtk_text_buffer_set_text(buffer, existing->text.c_str(), static_cast<int>(existing->text.size()));
  GtkWidget* scroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(scroll, true);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 120);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), textView);
  GtkWidget* textErr = gtk_label_new(nullptr);
  gtk_widget_set_halign(textErr, GTK_ALIGN_START);
  gtk_widget_add_css_class(textErr, "error");
  gtk_widget_set_visible(textErr, false);

  GtkWidget* retryBtn = gtk_button_new_with_label(Interface::Tr("重試"));
  gtk_widget_set_halign(retryBtn, GTK_ALIGN_START);
  gtk_widget_set_visible(retryBtn, false);

  for (GtkWidget* w : {codeLbl, codeEntry, codeErr, textLbl, scroll, textErr, retryBtn}) gtk_box_append(GTK_BOX(box), w);

  GtkWidget* toolbar = adw_toolbar_view_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), box);
  adw_dialog_set_child(dialog, toolbar);

  auto* state = new EditorState{ui, std::move(existing), dialog, GTK_EDITABLE(codeEntry), buffer,
                                GTK_LABEL(codeErr), GTK_LABEL(textErr), retryBtn, save};
  g_object_set_data_full(G_OBJECT(dialog), "state", state, +[](gpointer p) { delete static_cast<EditorState*>(p); });

  auto validate = +[](EditorState* s) -> bool {
    std::string rawCode = gtk_editable_get_text(s->codeEntry);
    std::string norm = NormalizeSnippetCode(rawCode);
    const bool atLimit = !s->existing && s->ui->snippets.size() >= kMaxSnippetCount;
    const char* cErr = ValidateSnippetCode(rawCode);
    std::string cMsg;
    if (atLimit) {
      cMsg = Interface::Tr("已達範本數量上限（5,000 筆）");
    } else if (cErr) {
      cMsg = Interface::Tr(cErr);
    } else if ((!s->existing || norm != s->existing->code) &&
               std::any_of(s->ui->snippets.begin(), s->ui->snippets.end(), [&](const TextSnippet& item) { return item.code == norm; })) {
      cMsg = TrArgs("代碼「%s」已存在", {norm});
    }
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(s->textBuffer, &start, &end);
    char* rawText = gtk_text_buffer_get_text(s->textBuffer, &start, &end, true);
    std::string body = NormalizeSnippetText(rawText ? rawText : "");
    g_free(rawText);
    const char* tErr = ValidateSnippetText(body);

    gtk_label_set_text(s->codeErr, cMsg.c_str());
    gtk_widget_set_visible(GTK_WIDGET(s->codeErr), (atLimit || !rawCode.empty()) && !cMsg.empty());
    gtk_label_set_text(s->textErr, tErr ? Interface::Tr(tErr) : "");
    gtk_widget_set_visible(GTK_WIDGET(s->textErr), !body.empty() && tErr != nullptr);
    gtk_widget_set_visible(s->retryBtn, !s->ui->loaded);
    bool ok = s->ui->loaded && cMsg.empty() && tErr == nullptr;
    gtk_widget_set_sensitive(s->saveBtn, ok);
    return ok;
  };
  state->validate = validate;
  auto onRetry = +[](GtkButton*, gpointer data) {
    auto* s = static_cast<EditorState*>(data);
    ReloadSnippets(s->ui);
    s->validate(s);
    if (!s->ui->loaded) {
      const char* err = gtk_label_get_text(GTK_LABEL(s->ui->errorLabel));
      gtk_label_set_text(s->textErr, err && *err ? err : Interface::Tr("無法讀取文字範本"));
      gtk_widget_set_visible(GTK_WIDGET(s->textErr), true);
    }
  };
  g_signal_connect(retryBtn, "clicked", G_CALLBACK(onRetry), state);
  g_signal_connect_swapped(codeEntry, "changed", G_CALLBACK(validate), state);
  g_signal_connect_swapped(buffer, "changed", G_CALLBACK(validate), state);
  g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(adw_dialog_close), dialog);
  auto onSave = +[](GtkButton*, gpointer data) {
    auto* s = static_cast<EditorState*>(data);
    if (!s->validate(s)) return;
    std::string norm = NormalizeSnippetCode(gtk_editable_get_text(s->codeEntry));
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(s->textBuffer, &start, &end);
    char* rawText = gtk_text_buffer_get_text(s->textBuffer, &start, &end, true);
    std::string body = NormalizeSnippetText(rawText ? rawText : "");
    g_free(rawText);
    auto updated = s->ui->snippets;
    if (s->existing) {
      auto it = std::find_if(updated.begin(), updated.end(), [&](const TextSnippet& item) { return item.code == s->existing->code; });
      if (it != updated.end()) *it = {norm, body};
      else updated.push_back({norm, body});
    } else {
      updated.push_back({norm, body});
    }
    if (SaveSnippets(s->ui, std::move(updated))) {
      adw_dialog_close(s->dialog);
    } else {
      const char* rawErr = gtk_label_get_text(GTK_LABEL(s->ui->errorLabel));
      std::string err = rawErr && *rawErr ? rawErr : Interface::Tr("無法儲存文字範本");
      s->validate(s);
      gtk_label_set_text(s->textErr, err.c_str());
      gtk_widget_set_visible(GTK_WIDGET(s->textErr), true);
    }
  };
  g_signal_connect(save, "clicked", G_CALLBACK(onSave), state);

  validate(state);
  adw_dialog_present(dialog, ui->root);
}

void OpenCsvImportPreview(SnippetsUI* ui, const std::string& fileName, std::string csvBytes) {
  bool detectedHeader = DetectSnippetCsvHeader(csvBytes);
  auto initial = PreviewSnippetsCsv(csvBytes, ui->snippets, detectedHeader);
  if (initial.status != SnippetCsvStatus::kOk) {
    SetError(ui, initial.error.empty() ? "無法讀取文字範本" : initial.error.c_str());
    return;
  }
  struct PreviewState {
    SnippetsUI* ui;
    std::string csvBytes;
    AdwDialog* dialog;
    GtkLabel* summary;
    GtkCheckButton* headerCheck;
    GtkDropDown* policyDrop;
    GtkLabel* replaceWarn;
    GtkWidget* retryBtn;
    GtkListBox* rowsList;
    GtkWidget* importBtn;
    void (*refresh)(PreviewState*) = nullptr;
  };
  AdwDialog* dialog = adw_dialog_new();
  std::string title = std::string(Interface::Tr("匯入 CSV 預覽")) + " — " + fileName;
  adw_dialog_set_title(dialog, title.c_str());
  adw_dialog_set_content_width(dialog, 560);
  adw_dialog_set_content_height(dialog, 520);

  GtkWidget* header = adw_header_bar_new();
  adw_header_bar_set_show_start_title_buttons(ADW_HEADER_BAR(header), false);
  adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(header), false);
  GtkWidget* cancel = gtk_button_new_with_label(Interface::Tr("取消"));
  GtkWidget* importBtn = gtk_button_new_with_label(Interface::Tr("儲存"));
  gtk_widget_add_css_class(importBtn, "suggested-action");
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), cancel);
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), importBtn);

  GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  for (auto m : {gtk_widget_set_margin_start, gtk_widget_set_margin_end, gtk_widget_set_margin_top, gtk_widget_set_margin_bottom}) {
    m(box, 16);
  }
  GtkWidget* summary = gtk_label_new(nullptr);
  gtk_widget_set_halign(summary, GTK_ALIGN_START);
  gtk_widget_add_css_class(summary, "heading");

  GtkWidget* headerCheck = gtk_check_button_new_with_label(Interface::Tr("略過首列標題"));
  gtk_check_button_set_active(GTK_CHECK_BUTTON(headerCheck), detectedHeader);

  const char* policies[] = {Interface::Tr("略過重複（保留現有）"), Interface::Tr("覆蓋現有項目"),
                            Interface::Tr("取代全部現有範本"), nullptr};
  GtkWidget* policyDrop = gtk_drop_down_new_from_strings(policies);

  GtkWidget* replaceWarn = gtk_label_new(TrArgs("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。",
                                                {std::to_string(ui->snippets.size())}).c_str());
  gtk_label_set_wrap(GTK_LABEL(replaceWarn), true);
  gtk_widget_set_halign(replaceWarn, GTK_ALIGN_START);
  gtk_widget_add_css_class(replaceWarn, "warning");
  gtk_widget_set_visible(replaceWarn, false);

  GtkWidget* retryImportBtn = gtk_button_new_with_label(Interface::Tr("重試"));
  gtk_widget_set_halign(retryImportBtn, GTK_ALIGN_START);
  gtk_widget_set_visible(retryImportBtn, false);

  GtkWidget* rowsList = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(rowsList), GTK_SELECTION_NONE);
  gtk_widget_add_css_class(rowsList, "boxed-list");
  GtkWidget* scroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(scroll, true);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), rowsList);

  for (GtkWidget* w : {summary, headerCheck, policyDrop, replaceWarn, retryImportBtn, scroll}) gtk_box_append(GTK_BOX(box), w);

  GtkWidget* toolbar = adw_toolbar_view_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), box);
  adw_dialog_set_child(dialog, toolbar);

  auto* state = new PreviewState{ui, std::move(csvBytes), dialog, GTK_LABEL(summary), GTK_CHECK_BUTTON(headerCheck),
                                 GTK_DROP_DOWN(policyDrop), GTK_LABEL(replaceWarn), retryImportBtn, GTK_LIST_BOX(rowsList), importBtn};
  g_object_set_data_full(G_OBJECT(dialog), "preview", state, +[](gpointer p) { delete static_cast<PreviewState*>(p); });

  auto refresh = +[](PreviewState* s) {
    if (!s->ui->loaded) {
      gtk_list_box_remove_all(s->rowsList);
      const char* err = gtk_label_get_text(GTK_LABEL(s->ui->errorLabel));
      gtk_label_set_text(s->replaceWarn, err && *err ? err : Interface::Tr("無法讀取文字範本"));
      gtk_widget_set_visible(GTK_WIDGET(s->replaceWarn), true);
      gtk_widget_set_visible(s->retryBtn, true);
      gtk_widget_set_sensitive(s->importBtn, false);
      return;
    }
    gtk_widget_set_visible(s->retryBtn, false);
    bool skip = gtk_check_button_get_active(s->headerCheck);
    guint policy = gtk_drop_down_get_selected(s->policyDrop);
    if (policy > 2) policy = 0;
    gtk_widget_set_visible(GTK_WIDGET(s->replaceWarn), policy == 2 && !s->ui->snippets.empty());
    gtk_list_box_remove_all(s->rowsList);
    auto preview = PreviewSnippetsCsv(s->csvBytes, s->ui->snippets, skip);
    if (preview.status != SnippetCsvStatus::kOk) {
      gtk_label_set_text(s->summary, Interface::Tr(preview.error.empty() ? "無法讀取文字範本" : preview.error.c_str()));
      gtk_widget_set_sensitive(s->importBtn, false);
      return;
    }
    std::string sum = TrArgs("可新增 %s 筆", {std::to_string(preview.addCount)});
    if (preview.duplicateCount > 0) sum += " · " + TrArgs("代碼重複 %s 筆", {std::to_string(preview.duplicateCount)});
    if (preview.errorCount > 0) sum += " · " + TrArgs("格式略過 %s 筆", {std::to_string(preview.errorCount)});
    gtk_label_set_text(s->summary, sum.c_str());

    size_t writeCount = policy == 0 ? preview.addCount : preview.addCount + preview.duplicateCount;
    size_t resultingCount = policy == 2 ? (preview.addCount + preview.duplicateCount)
                                        : (s->ui->snippets.size() + preview.addCount);
    const bool exceedsLimit = resultingCount > kMaxSnippetCount;
    if (exceedsLimit) {
      gtk_label_set_text(s->replaceWarn, Interface::Tr("已達範本數量上限（5,000 筆）"));
      gtk_widget_set_visible(GTK_WIDGET(s->replaceWarn), true);
    } else {
      gtk_label_set_text(s->replaceWarn, TrArgs("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。",
                                                {std::to_string(s->ui->snippets.size())}).c_str());
      gtk_widget_set_visible(GTK_WIDGET(s->replaceWarn), policy == 2 && !s->ui->snippets.empty());
    }
    std::string btnLabel = TrArgs(policy == 2 ? "取代並匯入 %s 筆範本" : "匯入 %s 筆範本", {std::to_string(writeCount)});
    gtk_button_set_label(GTK_BUTTON(s->importBtn), btnLabel.c_str());
    gtk_widget_set_sensitive(s->importBtn, writeCount > 0 && !exceedsLimit);

    const size_t shown = std::min(preview.rows.size(), kMaxSnippetPreviewDisplayRows);
    for (size_t i = 0; i < shown; ++i) {
      const auto& r = preview.rows[i];
      GtkWidget* row = adw_action_row_new();
      adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), false);
      adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), r.code.empty() ? "—" : r.code.c_str());
      std::string detail = r.kind == SnippetImportRowKind::kError
                               ? TrArgs("第 %s 行：%s", {std::to_string(r.lineNumber), Interface::Tr(r.error.c_str())})
                               : FormatSnippetPreview(r.text, 64);
      adw_action_row_set_subtitle(ADW_ACTION_ROW(row), detail.c_str());
      const char* tagKey = r.kind == SnippetImportRowKind::kAdd ? "新增"
                         : r.kind == SnippetImportRowKind::kDuplicate ? (policy == 0 ? "略過" : policy == 1 ? "覆蓋" : "取代")
                         : "錯誤";
      GtkWidget* tag = gtk_label_new(Interface::Tr(tagKey));
      gtk_widget_add_css_class(tag, "caption");
      adw_action_row_add_suffix(ADW_ACTION_ROW(row), tag);
      gtk_list_box_append(s->rowsList, row);
    }
    const size_t totalRows = preview.addCount + preview.duplicateCount + preview.errorCount;
    if (totalRows > shown) {
      GtkWidget* more = adw_action_row_new();
      adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(more), false);
      adw_preferences_row_set_title(ADW_PREFERENCES_ROW(more), TrArgs("尚有 %s 筆未顯示", {std::to_string(totalRows - shown)}).c_str());
      gtk_list_box_append(s->rowsList, more);
    }
  };
  state->refresh = refresh;
  auto onRetryImport = +[](GtkButton*, gpointer data) {
    auto* s = static_cast<PreviewState*>(data);
    ReloadSnippets(s->ui);
    s->refresh(s);
  };
  g_signal_connect(retryImportBtn, "clicked", G_CALLBACK(onRetryImport), state);
  g_signal_connect_swapped(headerCheck, "toggled", G_CALLBACK(refresh), state);
  g_signal_connect_swapped(policyDrop, "notify::selected", G_CALLBACK(refresh), state);
  g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(adw_dialog_close), dialog);
  auto onImport = +[](GtkButton*, gpointer data) {
    auto* s = static_cast<PreviewState*>(data);
    if (!s->ui->loaded) return;
    bool skip = gtk_check_button_get_active(s->headerCheck);
    guint policy = gtk_drop_down_get_selected(s->policyDrop);
    auto preview = PreviewSnippetsCsv(s->csvBytes, s->ui->snippets, skip);
    if (preview.status != SnippetCsvStatus::kOk) return;
    auto applied = ApplySnippetsImport(s->ui->snippets, preview, static_cast<SnippetConflictPolicy>(policy));
    if (applied.limitReached) {
      gtk_label_set_text(s->replaceWarn, Interface::Tr("已達範本數量上限（5,000 筆）"));
      gtk_widget_set_visible(GTK_WIDGET(s->replaceWarn), true);
      return;
    }
    if (SaveSnippets(s->ui, std::move(applied.snippets))) {
      adw_dialog_close(s->dialog);
    } else {
      const char* rawErr = gtk_label_get_text(GTK_LABEL(s->ui->errorLabel));
      std::string err = rawErr && *rawErr ? rawErr : Interface::Tr("無法儲存文字範本");
      s->refresh(s);
      gtk_label_set_text(s->replaceWarn, err.c_str());
      gtk_widget_set_visible(GTK_WIDGET(s->replaceWarn), true);
    }
  };
  g_signal_connect(importBtn, "clicked", G_CALLBACK(onImport), state);

  refresh(state);
  adw_dialog_present(dialog, ui->root);
}

void PickCsvForImport(SnippetsUI* ui) {
  GtkWindow* parent = GTK_WINDOW(gtk_widget_get_root(ui->root));
  GtkFileDialog* picker = gtk_file_dialog_new();
  GtkFileFilter* filter = gtk_file_filter_new();
  gtk_file_filter_set_name(filter, Interface::Tr("CSV 檔案"));
  gtk_file_filter_add_pattern(filter, "*.csv");
  GListStore* filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  g_list_store_append(filters, filter);
  gtk_file_dialog_set_filters(picker, G_LIST_MODEL(filters));
  g_object_unref(filter);
  g_object_unref(filters);
  GtkWidget* rootRef = GTK_WIDGET(g_object_ref(ui->root));
  auto onPicked = +[](GObject* src, GAsyncResult* res, gpointer data) {
    struct Guard {
      GtkWidget* w;
      ~Guard() { if (w) g_object_unref(w); }
    } guard{static_cast<GtkWidget*>(data)};
    GFile* file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
    g_object_unref(src);
    if (!file) return;
    if (!gtk_widget_get_root(guard.w)) {
      g_object_unref(file);
      return;
    }
    auto* ui = static_cast<SnippetsUI*>(g_object_get_data(G_OBJECT(guard.w), "snippets-ui"));
    char* path = g_file_get_path(file);
    g_object_unref(file);
    if (!ui || !path) {
      g_free(path);
      return;
    }
    std::string fsPath(path);
    g_free(path);
    std::string bytes;
    const char* errKey = nullptr;
    if (!ReadCsvImportFile(fsPath, bytes, errKey)) {
      SetError(ui, errKey ? errKey : "無法讀取文字範本");
      return;
    }
    OpenCsvImportPreview(ui, std::filesystem::path(fsPath).filename().string(), std::move(bytes));
  };
  gtk_file_dialog_open(picker, parent, nullptr, onPicked, rootRef);
}

void PickCsvForExport(SnippetsUI* ui) {
  GtkWindow* parent = GTK_WINDOW(gtk_widget_get_root(ui->root));
  GtkFileDialog* picker = gtk_file_dialog_new();
  gtk_file_dialog_set_initial_name(picker, "snippets.csv");
  GtkWidget* rootRef = GTK_WIDGET(g_object_ref(ui->root));
  auto onSaved = +[](GObject* src, GAsyncResult* res, gpointer data) {
    struct Guard {
      GtkWidget* w;
      ~Guard() { if (w) g_object_unref(w); }
    } guard{static_cast<GtkWidget*>(data)};
    GFile* file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, nullptr);
    g_object_unref(src);
    if (!file) return;
    if (!gtk_widget_get_root(guard.w)) {
      g_object_unref(file);
      return;
    }
    auto* ui = static_cast<SnippetsUI*>(g_object_get_data(G_OBJECT(guard.w), "snippets-ui"));
    char* path = g_file_get_path(file);
    g_object_unref(file);
    if (!ui || !path) {
      g_free(path);
      return;
    }
    bool ok = WriteCsvExportFile(path, FormatSnippetsCsv(ui->snippets));
    g_free(path);
    SetError(ui, ok ? nullptr : "匯出失敗，請確認寫入權限後重試。");
  };
  gtk_file_dialog_save(picker, parent, nullptr, onSaved, rootRef);
}

void AskClearSnippets(SnippetsUI* ui, GtkWidget* parent) {
  AdwDialog* dialog = adw_alert_dialog_new(Interface::Tr("清除所有文字範本？"), Interface::Tr("此操作無法復原。"));
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", Interface::Tr("取消"), "clear", Interface::Tr("清除"), nullptr);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "clear", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
  g_signal_connect(dialog, "response", G_CALLBACK(+[](AdwAlertDialog*, const char* response, gpointer data) {
    if (g_str_equal(response, "clear")) SaveSnippets(static_cast<SnippetsUI*>(data), {});
  }), ui);
  adw_dialog_present(dialog, parent);
}

}  // namespace

GtkWidget* BuildSnippetsView() {
  auto* ui = new SnippetsUI;
  GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  ui->root = box;
  g_object_set_data_full(G_OBJECT(box), "snippets-ui", ui, +[](gpointer p) { delete static_cast<SnippetsUI*>(p); });
  g_object_set_data(G_OBJECT(box), "language-refresh", reinterpret_cast<gpointer>(+[](GtkWidget* w) {
    auto* s = static_cast<SnippetsUI*>(g_object_get_data(G_OBJECT(w), "snippets-ui"));
    if (!s) return;
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(s->search), Interface::Tr("搜尋代碼或內容…"));
    RenderSnippets(s);
  }));

  ui->errorLabel = gtk_label_new(nullptr);
  g_object_set_data(G_OBJECT(ui->errorLabel), "no-translate", GINT_TO_POINTER(1));
  gtk_label_set_wrap(GTK_LABEL(ui->errorLabel), true);
  gtk_widget_set_halign(ui->errorLabel, GTK_ALIGN_START);
  gtk_widget_add_css_class(ui->errorLabel, "error");
  gtk_widget_set_visible(ui->errorLabel, false);

  GtkWidget* toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget* search = gtk_search_entry_new();
  gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), Interface::Tr("搜尋代碼或內容…"));
  gtk_widget_set_hexpand(search, true);
  ui->search = GTK_EDITABLE(search);

  ui->addBtn = gtk_button_new_with_label("新增");
  gtk_widget_add_css_class(ui->addBtn, "suggested-action");
  ui->importBtn = gtk_button_new_with_label("匯入 CSV…");
  ui->exportBtn = gtk_button_new_with_label("匯出 CSV…");
  ui->clearBtn = gtk_button_new_with_label("全部清除…");
  gtk_widget_add_css_class(ui->clearBtn, "destructive-action");

  for (GtkWidget* w : {search, ui->addBtn, ui->importBtn, ui->exportBtn, ui->clearBtn}) {
    gtk_box_append(GTK_BOX(toolbar), w);
  }

  GtkWidget* list = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
  gtk_widget_add_css_class(list, "boxed-list");
  ui->list = GTK_LIST_BOX(list);

  ui->emptyBox = adw_status_page_new();
  g_object_set_data(G_OBJECT(ui->emptyBox), "no-translate", GINT_TO_POINTER(1));
  gtk_widget_add_css_class(ui->emptyBox, "compact");

  GtkWidget* footer = gtk_center_box_new();
  GtkWidget* countLbl = gtk_label_new(nullptr);
  g_object_set_data(G_OBJECT(countLbl), "no-translate", GINT_TO_POINTER(1));
  gtk_widget_add_css_class(countLbl, "caption");
  gtk_widget_add_css_class(countLbl, "dim-label");
  ui->countLabel = GTK_LABEL(countLbl);

  GtkWidget* encLbl = gtk_label_new(Interface::Tr("本機加密儲存"));
  g_object_set_data(G_OBJECT(encLbl), "no-translate", GINT_TO_POINTER(1));
  gtk_widget_add_css_class(encLbl, "caption");
  gtk_widget_add_css_class(encLbl, "dim-label");
  ui->encryptedLabel = GTK_LABEL(encLbl);
  gtk_center_box_set_start_widget(GTK_CENTER_BOX(footer), countLbl);
  gtk_center_box_set_end_widget(GTK_CENTER_BOX(footer), encLbl);

  for (GtkWidget* w : {ui->errorLabel, toolbar, list, ui->emptyBox, footer}) {
    gtk_box_append(GTK_BOX(box), w);
  }

  g_signal_connect_swapped(search, "search-changed", G_CALLBACK(RenderSnippets), ui);
  g_signal_connect(ui->addBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    OpenSnippetEditor(static_cast<SnippetsUI*>(data), std::nullopt);
  }), ui);
  g_signal_connect(ui->importBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    PickCsvForImport(static_cast<SnippetsUI*>(data));
  }), ui);
  g_signal_connect(ui->exportBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
    PickCsvForExport(static_cast<SnippetsUI*>(data));
  }), ui);
  g_signal_connect(ui->clearBtn, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer data) {
    AskClearSnippets(static_cast<SnippetsUI*>(data), GTK_WIDGET(btn));
  }), ui);

  ReloadSnippets(ui);
  return box;
}
