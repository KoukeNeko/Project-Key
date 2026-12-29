// 文字範本 (#275) manager, editor dialog, and RFC 4180 CSV import/export for Linux Qt5/Qt6.
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/LearningFile.h"
#include "common/TextSnippets.h"
#include "Qt.h"

namespace {

using namespace ProjectKey;

QString TrArgs(const char* source, std::initializer_list<QString> args) {
  QString text = QString::fromUtf8(Interface::Tr(source));
  for (const auto& arg : args) {
    int pos = text.indexOf("%s");
    if (pos < 0) break;
    text.replace(pos, 2, arg);
  }
  return text;
}

QLabel* UserLabel(const QString& text) {
  auto* label = new QLabel(text);
  label->setTextFormat(Qt::PlainText);
  label->setProperty("noTranslate", true);
  return label;
}

struct QtSnippetsState {
  std::filesystem::path file = UserData() / kTextSnippetsFile;
  std::vector<TextSnippet> snippets;
  std::string rawOriginal;
  bool loaded = false;

  QWidget* host = nullptr;
  QLabel* errorLabel = nullptr;
  QLineEdit* search = nullptr;
  QPushButton* addBtn = nullptr;
  QPushButton* importBtn = nullptr;
  QPushButton* exportBtn = nullptr;
  QPushButton* clearBtn = nullptr;
  QListWidget* list = nullptr;
  QLabel* emptyLabel = nullptr;
  QLabel* countLabel = nullptr;
  QLabel* encryptedLabel = nullptr;
};

void RenderSnippets(const std::shared_ptr<QtSnippetsState>& s);
bool SaveSnippets(const std::shared_ptr<QtSnippetsState>& s, std::vector<TextSnippet> updated);
void OpenSnippetEditor(const std::shared_ptr<QtSnippetsState>& s, std::optional<TextSnippet> existing);
void OpenCsvImportPreview(const std::shared_ptr<QtSnippetsState>& s, const QString& fileName, std::string csvBytes);

void SetError(const std::shared_ptr<QtSnippetsState>& s, const char* key) {
  if (!key || !*key) {
    s->errorLabel->clear();
    s->errorLabel->setVisible(false);
    return;
  }
  s->errorLabel->setText(QString::fromUtf8(Interface::Tr(key)));
  s->errorLabel->setVisible(true);
}

void ReloadSnippets(const std::shared_ptr<QtSnippetsState>& s) {
  SetError(s, nullptr);
  if (ReadSnippetsFile(s->file.string(), s->snippets, s->rawOriginal)) {
    s->loaded = true;
  } else {
    s->loaded = false;
    s->snippets.clear();
    s->rawOriginal.clear();
    SetError(s, LearningFile::lastFailure ? LearningFile::lastFailure : "無法讀取文字範本");
  }
  RenderSnippets(s);
}

bool SaveSnippets(const std::shared_ptr<QtSnippetsState>& s, std::vector<TextSnippet> updated) {
  if (!s->loaded) {
    ReloadSnippets(s);
    if (s->loaded) SetError(s, LearningFile::kConflict);
    return false;
  }
  std::string savedRaw;
  if (SaveSnippetsFile(s->file.string(), s->rawOriginal, updated, &savedRaw)) {
    s->snippets = std::move(updated);
    s->rawOriginal = std::move(savedRaw);
    SetError(s, nullptr);
    RenderSnippets(s);
    return true;
  }
  const char* err = LearningFile::lastFailure ? LearningFile::lastFailure : "無法儲存文字範本";
  ReloadSnippets(s);
  SetError(s, err);
  return false;
}

void RenderSnippets(const std::shared_ptr<QtSnippetsState>& s) {
  s->list->clear();
  s->addBtn->setEnabled(s->loaded);
  s->importBtn->setEnabled(s->loaded);
  s->exportBtn->setEnabled(s->loaded && !s->snippets.empty());
  s->clearBtn->setEnabled(s->loaded && !s->snippets.empty());
  s->search->setPlaceholderText(QString::fromUtf8(Interface::Tr("搜尋代碼或內容…")));

  const QString query = s->search->text().trimmed();
  size_t matched = 0;
  QFont mono("monospace");
  mono.setStyleHint(QFont::Monospace);
  mono.setBold(true);

  for (const auto& item : s->snippets) {
    QString qCode = QString::fromStdString(item.code);
    QString qText = QString::fromStdString(item.text);
    if (!query.isEmpty() && !qCode.contains(query, Qt::CaseInsensitive) && !qText.contains(query, Qt::CaseInsensitive)) {
      continue;
    }
    ++matched;

    auto* row = new QWidget;
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(8, 6, 8, 6);
    line->setSpacing(10);

    auto* codeLabel = UserLabel(qCode);
    codeLabel->setFont(mono);
    codeLabel->setMinimumWidth(84);
    codeLabel->setMaximumWidth(120);
    codeLabel->setToolTip(qCode);
    line->addWidget(codeLabel);

    QStringList parts = qText.split('\n');
    QString previewText = parts.isEmpty() ? qText : parts.first();
    if (parts.size() > 1) previewText += " (" + TrArgs("%s 行", {QString::number(parts.size())}) + ")";
    auto* bodyLabel = UserLabel(previewText);
    line->addWidget(bodyLabel, 1);

    auto* editBtn = new QToolButton;
    editBtn->setProperty("noTranslate", true);
    QIcon editIcon = QIcon::fromTheme("document-edit");
    if (editIcon.isNull()) editBtn->setText(Interface::Tr("編輯"));
    else editBtn->setIcon(editIcon);
    editBtn->setAutoRaise(true);
    editBtn->setToolTip(Interface::Tr("編輯"));
    editBtn->setAccessibleName(Interface::Tr("編輯"));
    QObject::connect(editBtn, &QToolButton::clicked, s->host, [s, item] { OpenSnippetEditor(s, item); });
    line->addWidget(editBtn);

    auto* delBtn = new QToolButton;
    delBtn->setProperty("noTranslate", true);
    QIcon delIcon = QIcon::fromTheme("edit-delete");
    if (delIcon.isNull()) delBtn->setText(Interface::Tr("刪除"));
    else delBtn->setIcon(delIcon);
    delBtn->setAutoRaise(true);
    delBtn->setToolTip(Interface::Tr("刪除"));
    delBtn->setAccessibleName(Interface::Tr("刪除"));
    QObject::connect(delBtn, &QToolButton::clicked, s->host, [s, code = item.code] {
      std::vector<TextSnippet> updated;
      for (const auto& entry : s->snippets) {
        if (entry.code != code) updated.push_back(entry);
      }
      SaveSnippets(s, std::move(updated));
    });
    line->addWidget(delBtn);

    auto* listItem = new QListWidgetItem(s->list);
    listItem->setSizeHint(row->sizeHint());
    s->list->setItemWidget(listItem, row);
  }

  s->list->setVisible(matched > 0);
  s->emptyLabel->setVisible(s->loaded && matched == 0);
  if (s->loaded && matched == 0) {
    s->emptyLabel->setText(QString::fromUtf8(
        Interface::Tr(s->snippets.empty() ? "尚未建立文字範本" : "沒有符合的文字範本")));
  }
  s->countLabel->setText(query.isEmpty()
                             ? TrArgs("共 %s 筆範本", {QString::number(s->snippets.size())})
                             : TrArgs("顯示 %s / %s 筆", {QString::number(matched), QString::number(s->snippets.size())}));
  s->encryptedLabel->setText(QString::fromUtf8(Interface::Tr("本機加密儲存")));
}

void OpenSnippetEditor(const std::shared_ptr<QtSnippetsState>& s, std::optional<TextSnippet> existing) {
  QDialog dialog;
  dialog.setWindowModality(Qt::ApplicationModal);
  dialog.setWindowTitle(QString::fromUtf8(Interface::Tr(existing ? "編輯文字範本" : "新增文字範本")));
  dialog.resize(480, 340);

  auto* layout = new QVBoxLayout(&dialog);
  layout->addWidget(new QLabel(QString::fromUtf8(Interface::Tr("代碼"))));
  auto* codeEdit = new QLineEdit;
  QFont mono("monospace");
  mono.setStyleHint(QFont::Monospace);
  codeEdit->setFont(mono);
  codeEdit->setPlaceholderText(QString::fromUtf8(Interface::Tr("例如 ad、mail、;addr")));
  if (existing) codeEdit->setText(QString::fromStdString(existing->code));
  layout->addWidget(codeEdit);

  auto* codeErr = new QLabel;
  codeErr->setStyleSheet("color: #d93025;");
  codeErr->setWordWrap(true);
  codeErr->setVisible(false);
  layout->addWidget(codeErr);

  layout->addWidget(new QLabel(QString::fromUtf8(Interface::Tr("範本內容"))));
  auto* textEdit = new QPlainTextEdit;
  if (existing) textEdit->setPlainText(QString::fromStdString(existing->text));
  layout->addWidget(textEdit, 1);

  auto* textErr = new QLabel;
  textErr->setStyleSheet("color: #d93025;");
  textErr->setWordWrap(true);
  textErr->setVisible(false);
  layout->addWidget(textErr);

  auto* buttons = new QHBoxLayout;
  auto* retryBtn = new QPushButton(QString::fromUtf8(Interface::Tr("重試")));
  retryBtn->setVisible(false);
  buttons->addWidget(retryBtn);
  buttons->addStretch();
  auto* cancel = new QPushButton(QString::fromUtf8(Interface::Tr("取消")));
  auto* save = new QPushButton(QString::fromUtf8(Interface::Tr("儲存")));
  save->setDefault(true);
  buttons->addWidget(cancel);
  buttons->addWidget(save);
  layout->addLayout(buttons);

  auto validate = [&]() -> bool {
    std::string rawCode = codeEdit->text().toStdString();
    std::string norm = NormalizeSnippetCode(rawCode);
    const bool atLimit = !existing && s->snippets.size() >= kMaxSnippetCount;
    const char* cErr = ValidateSnippetCode(rawCode);
    QString cMsg;
    if (atLimit) {
      cMsg = QString::fromUtf8(Interface::Tr("已達範本數量上限（5,000 筆）"));
    } else if (cErr) {
      cMsg = QString::fromUtf8(Interface::Tr(cErr));
    } else if ((!existing || norm != existing->code) &&
               std::any_of(s->snippets.begin(), s->snippets.end(), [&](const TextSnippet& item) { return item.code == norm; })) {
      cMsg = TrArgs("代碼「%s」已存在", {QString::fromStdString(norm)});
    }
    std::string body = NormalizeSnippetText(textEdit->toPlainText().toStdString());
    const char* tErr = ValidateSnippetText(body);

    codeErr->setText(cMsg);
    codeErr->setVisible((atLimit || !rawCode.empty()) && !cMsg.isEmpty());
    textErr->setText(tErr ? QString::fromUtf8(Interface::Tr(tErr)) : QString());
    textErr->setVisible(!body.empty() && tErr != nullptr);
    retryBtn->setVisible(!s->loaded);
    bool ok = s->loaded && cMsg.isEmpty() && tErr == nullptr;
    save->setEnabled(ok);
    return ok;
  };
  QObject::connect(retryBtn, &QPushButton::clicked, &dialog, [&] {
    ReloadSnippets(s);
    validate();
    if (!s->loaded) {
      QString err = s->errorLabel->text();
      textErr->setText(err.isEmpty() ? QString::fromUtf8(Interface::Tr("無法讀取文字範本")) : err);
      textErr->setVisible(true);
    }
  });
  QObject::connect(codeEdit, &QLineEdit::textChanged, &dialog, validate);
  QObject::connect(textEdit, &QPlainTextEdit::textChanged, &dialog, validate);
  QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  QObject::connect(save, &QPushButton::clicked, &dialog, [&] {
    if (!validate()) return;
    std::string norm = NormalizeSnippetCode(codeEdit->text().toStdString());
    std::string body = NormalizeSnippetText(textEdit->toPlainText().toStdString());
    auto updated = s->snippets;
    if (existing) {
      auto it = std::find_if(updated.begin(), updated.end(), [&](const TextSnippet& item) { return item.code == existing->code; });
      if (it != updated.end()) *it = {norm, body};
      else updated.push_back({norm, body});
    } else {
      updated.push_back({norm, body});
    }
    if (SaveSnippets(s, std::move(updated))) {
      dialog.accept();
    } else {
      QString err = s->errorLabel->text();
      textErr->setText(err.isEmpty() ? QString::fromUtf8(Interface::Tr("無法儲存文字範本")) : err);
      textErr->setVisible(true);
    }
  });
  validate();
  dialog.exec();
}

void OpenCsvImportPreview(const std::shared_ptr<QtSnippetsState>& s, const QString& fileName, std::string csvBytes) {
  bool detectedHeader = DetectSnippetCsvHeader(csvBytes);
  auto initial = PreviewSnippetsCsv(csvBytes, s->snippets, detectedHeader);
  if (initial.status != SnippetCsvStatus::kOk) {
    SetError(s, initial.error.empty() ? "無法讀取文字範本" : initial.error.c_str());
    return;
  }

  QDialog dialog;
  dialog.setWindowModality(Qt::ApplicationModal);
  dialog.setWindowTitle(QString::fromUtf8(Interface::Tr("匯入 CSV 預覽")) + " — " + fileName);
  dialog.resize(560, 520);

  auto* layout = new QVBoxLayout(&dialog);
  auto* summary = new QLabel;
  QFont bold = summary->font();
  bold.setBold(true);
  summary->setFont(bold);
  layout->addWidget(summary);

  auto* headerCheck = new QCheckBox(QString::fromUtf8(Interface::Tr("略過首列標題")));
  headerCheck->setChecked(detectedHeader);
  layout->addWidget(headerCheck);

  auto* policyRow = new QHBoxLayout;
  policyRow->addWidget(new QLabel(QString::fromUtf8(Interface::Tr("遇到重複代碼時的處理方式"))));
  auto* policyBox = new QComboBox;
  policyBox->addItems({QString::fromUtf8(Interface::Tr("略過重複（保留現有）")),
                       QString::fromUtf8(Interface::Tr("覆蓋現有項目")),
                       QString::fromUtf8(Interface::Tr("取代全部現有範本"))});
  policyRow->addWidget(policyBox, 1);
  layout->addLayout(policyRow);

  auto* replaceWarn = new QLabel(TrArgs("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。",
                                        {QString::number(s->snippets.size())}));
  replaceWarn->setStyleSheet("color: #c27803;");
  replaceWarn->setWordWrap(true);
  replaceWarn->setVisible(false);
  layout->addWidget(replaceWarn);

  auto* list = new QListWidget;
  list->setSelectionMode(QAbstractItemView::NoSelection);
  layout->addWidget(list, 1);

  auto* buttons = new QHBoxLayout;
  auto* retryImportBtn = new QPushButton(QString::fromUtf8(Interface::Tr("重試")));
  retryImportBtn->setVisible(false);
  buttons->addWidget(retryImportBtn);
  buttons->addStretch();
  auto* cancel = new QPushButton(QString::fromUtf8(Interface::Tr("取消")));
  auto* importBtn = new QPushButton(QString::fromUtf8(Interface::Tr("儲存")));
  importBtn->setDefault(true);
  buttons->addWidget(cancel);
  buttons->addWidget(importBtn);
  layout->addLayout(buttons);

  auto refresh = [&] {
    if (!s->loaded) {
      list->clear();
      QString err = s->errorLabel->text();
      replaceWarn->setStyleSheet("color: #d93025;");
      replaceWarn->setText(err.isEmpty() ? QString::fromUtf8(Interface::Tr("無法讀取文字範本")) : err);
      replaceWarn->setVisible(true);
      retryImportBtn->setVisible(true);
      importBtn->setEnabled(false);
      return;
    }
    retryImportBtn->setVisible(false);
    bool skip = headerCheck->isChecked();
    int policy = std::max(0, policyBox->currentIndex());
    replaceWarn->setVisible(policy == 2 && !s->snippets.empty());
    list->clear();
    auto preview = PreviewSnippetsCsv(csvBytes, s->snippets, skip);
    if (preview.status != SnippetCsvStatus::kOk) {
      summary->setText(QString::fromUtf8(Interface::Tr(preview.error.empty() ? "無法讀取文字範本" : preview.error.c_str())));
      importBtn->setEnabled(false);
      return;
    }
    QStringList parts = {TrArgs("可新增 %s 筆", {QString::number(preview.addCount)})};
    if (preview.duplicateCount > 0) parts << TrArgs("代碼重複 %s 筆", {QString::number(preview.duplicateCount)});
    if (preview.errorCount > 0) parts << TrArgs("格式略過 %s 筆", {QString::number(preview.errorCount)});
    summary->setText(parts.join(" · "));

    size_t writeCount = policy == 0 ? preview.addCount : preview.addCount + preview.duplicateCount;
    size_t resultingCount = policy == 2 ? (preview.addCount + preview.duplicateCount)
                                        : (s->snippets.size() + preview.addCount);
    const bool exceedsLimit = resultingCount > kMaxSnippetCount;
    if (exceedsLimit) {
      replaceWarn->setStyleSheet("color: #d93025;");
      replaceWarn->setText(QString::fromUtf8(Interface::Tr("已達範本數量上限（5,000 筆）")));
      replaceWarn->setVisible(true);
    } else {
      replaceWarn->setStyleSheet("color: #c27803;");
      replaceWarn->setText(TrArgs("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。",
                                  {QString::number(s->snippets.size())}));
      replaceWarn->setVisible(policy == 2 && !s->snippets.empty());
    }
    importBtn->setText(TrArgs(policy == 2 ? "取代並匯入 %s 筆範本" : "匯入 %s 筆範本", {QString::number(writeCount)}));
    importBtn->setEnabled(writeCount > 0 && !exceedsLimit);

    const size_t shown = std::min(preview.rows.size(), kMaxSnippetPreviewDisplayRows);
    for (size_t i = 0; i < shown; ++i) {
      const auto& r = preview.rows[i];
      const char* tagKey = r.kind == SnippetImportRowKind::kAdd ? "新增"
                         : r.kind == SnippetImportRowKind::kDuplicate ? (policy == 0 ? "略過" : policy == 1 ? "覆蓋" : "取代")
                         : "錯誤";
      QString detail = r.kind == SnippetImportRowKind::kError
                           ? TrArgs("第 %s 行：%s", {QString::number(r.lineNumber), QString::fromUtf8(Interface::Tr(r.error.c_str()))})
                           : QString::fromStdString(FormatSnippetPreview(r.text, 64));
      QString line = QString("[%1] %2 — %3")
                         .arg(QString::fromUtf8(Interface::Tr(tagKey)),
                              r.code.empty() ? QString("—") : QString::fromStdString(r.code),
                              detail);
      list->addItem(line);
    }
    const size_t totalRows = preview.addCount + preview.duplicateCount + preview.errorCount;
    if (totalRows > shown) {
      list->addItem(TrArgs("尚有 %s 筆未顯示", {QString::number(totalRows - shown)}));
    }
  };
  QObject::connect(retryImportBtn, &QPushButton::clicked, &dialog, [&] {
    ReloadSnippets(s);
    refresh();
  });
  QObject::connect(headerCheck, &QCheckBox::toggled, &dialog, refresh);
  QObject::connect(policyBox, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refresh);
  QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  QObject::connect(importBtn, &QPushButton::clicked, &dialog, [&] {
    if (!s->loaded) return;
    bool skip = headerCheck->isChecked();
    int policy = std::max(0, policyBox->currentIndex());
    auto preview = PreviewSnippetsCsv(csvBytes, s->snippets, skip);
    if (preview.status != SnippetCsvStatus::kOk) return;
    auto applied = ApplySnippetsImport(s->snippets, preview, static_cast<SnippetConflictPolicy>(policy));
    if (applied.limitReached) {
      replaceWarn->setStyleSheet("color: #d93025;");
      replaceWarn->setText(QString::fromUtf8(Interface::Tr("已達範本數量上限（5,000 筆）")));
      replaceWarn->setVisible(true);
      return;
    }
    if (SaveSnippets(s, std::move(applied.snippets))) {
      dialog.accept();
    } else {
      QString err = s->errorLabel->text();
      refresh();
      replaceWarn->setStyleSheet("color: #d93025;");
      replaceWarn->setText(err.isEmpty() ? QString::fromUtf8(Interface::Tr("無法儲存文字範本")) : err);
      replaceWarn->setVisible(true);
    }
  });
  refresh();
  dialog.exec();
}

}  // namespace

QWidget* BuildSnippetsWidget(QWidget* parent) {
  auto state = std::make_shared<QtSnippetsState>();
  auto* container = new QWidget(parent);
  state->host = container;
  auto* layout = new QVBoxLayout(container);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);

  state->errorLabel = new QLabel;
  state->errorLabel->setProperty("noTranslate", true);
  state->errorLabel->setStyleSheet("color: #d93025;");
  state->errorLabel->setWordWrap(true);
  state->errorLabel->setVisible(false);
  layout->addWidget(state->errorLabel);

  auto* toolbar = new QHBoxLayout;
  state->search = new QLineEdit;
  state->search->setClearButtonEnabled(true);
  state->search->setPlaceholderText(QString::fromUtf8(Interface::Tr("搜尋代碼或內容…")));
  state->addBtn = new QPushButton("新增");
  state->importBtn = new QPushButton("匯入 CSV…");
  state->exportBtn = new QPushButton("匯出 CSV…");
  state->clearBtn = new QPushButton("全部清除…");
  toolbar->addWidget(state->search, 1);
  toolbar->addWidget(state->addBtn);
  toolbar->addWidget(state->importBtn);
  toolbar->addWidget(state->exportBtn);
  toolbar->addWidget(state->clearBtn);
  layout->addLayout(toolbar);

  state->list = new QListWidget;
  state->list->setProperty("noTranslate", true);
  state->list->setSelectionMode(QAbstractItemView::NoSelection);
  state->list->setMinimumHeight(220);
  layout->addWidget(state->list);

  state->emptyLabel = DimLabel(QString::fromUtf8(Interface::Tr("尚未建立文字範本")));
  state->emptyLabel->setProperty("noTranslate", true);
  state->emptyLabel->setAlignment(Qt::AlignCenter);
  state->emptyLabel->setContentsMargins(0, 20, 0, 20);
  layout->addWidget(state->emptyLabel);

  auto* footer = new QHBoxLayout;
  state->countLabel = DimLabel(QString());
  state->countLabel->setProperty("noTranslate", true);
  state->encryptedLabel = DimLabel(QString::fromUtf8(Interface::Tr("本機加密儲存")));
  state->encryptedLabel->setProperty("noTranslate", true);
  footer->addWidget(state->countLabel);
  footer->addStretch();
  footer->addWidget(state->encryptedLabel);
  layout->addLayout(footer);

  container->setProperty("languageRefresh", QVariant::fromValue(std::function<void()>([state] { RenderSnippets(state); })));
  container->setProperty("reloadSnippets", QVariant::fromValue(std::function<void()>([state] { ReloadSnippets(state); })));

  QObject::connect(state->search, &QLineEdit::textChanged, container, [state] { RenderSnippets(state); });
  QObject::connect(state->addBtn, &QPushButton::clicked, container, [state] { OpenSnippetEditor(state, std::nullopt); });
  QObject::connect(state->importBtn, &QPushButton::clicked, container, [state] {
    QString filter = QString("%1 (*.csv)").arg(QString::fromUtf8(Interface::Tr("CSV 檔案")));
    QString path = QFileDialog::getOpenFileName(state->host, QString::fromUtf8(Interface::Tr("匯入 CSV…")), QString(), filter);
    if (path.isEmpty()) return;
    std::string bytes;
    const char* errKey = nullptr;
    if (!ReadCsvImportFile(path.toStdString(), bytes, errKey)) {
      SetError(state, errKey ? errKey : "無法讀取文字範本");
      return;
    }
    OpenCsvImportPreview(state, QFileInfo(path).fileName(), std::move(bytes));
  });
  QObject::connect(state->exportBtn, &QPushButton::clicked, container, [state] {
    QString filter = QString("%1 (*.csv)").arg(QString::fromUtf8(Interface::Tr("CSV 檔案")));
    QString path = QFileDialog::getSaveFileName(state->host, QString::fromUtf8(Interface::Tr("匯出 CSV…")), "snippets.csv", filter);
    if (path.isEmpty()) return;
    bool ok = WriteCsvExportFile(path.toStdString(), FormatSnippetsCsv(state->snippets));
    SetError(state, ok ? nullptr : "匯出失敗，請確認寫入權限後重試。");
  });
  QObject::connect(state->clearBtn, &QPushButton::clicked, container, [state] {
    QMessageBox question(QMessageBox::Warning, QString::fromUtf8(Interface::Tr("文字範本")),
                         QString::fromUtf8(Interface::Tr("清除所有文字範本？")), QMessageBox::NoButton, state->host);
    question.setInformativeText(QString::fromUtf8(Interface::Tr("此操作無法復原。")));
    QPushButton* confirm = question.addButton(QString::fromUtf8(Interface::Tr("清除")), QMessageBox::DestructiveRole);
    question.setDefaultButton(question.addButton(QString::fromUtf8(Interface::Tr("取消")), QMessageBox::RejectRole));
    question.exec();
    if (question.clickedButton() == confirm) SaveSnippets(state, {});
  });

  ReloadSnippets(state);
  return container;
}

void ReloadSnippetsWidget(QWidget* widget) {
  if (!widget) return;
  QVariant fn = widget->property("reloadSnippets");
  if (fn.canConvert<std::function<void()>>()) {
    fn.value<std::function<void()>>()();
  }
}
