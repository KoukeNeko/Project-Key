// Project Key's settings window for KDE (Qt 5 or 6, whichever KDE's look is
// installed for; see CMakeLists.txt): the rows in Rows.h, applied as they
// change, as on macOS and Windows. The values go through Fcitx5's controller on
// D-Bus to the addon (Sources/ProjectKey.cpp), which saves them, so this window,
// the GTK one (Gtk.cpp) and Fcitx5's own configuration page edit the same settings.
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDBusArgument>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QDBusVariant>
#include <QFile>
#include <QFormLayout>
#include <QKeyEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QStackedWidget>
#include <QListWidget>
#include <QScrollBar>
#include <QSettings>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QProcess>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QVersionNumber>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

#include <fcitx-utils/key.h>

#include "Rows.h"

// One input method in a Fcitx5 group, as its controller sends it: (ss), the name and layout.
struct GroupEntry {
  QString inputMethod, layout;
};
Q_DECLARE_METATYPE(GroupEntry)

QDBusArgument& operator<<(QDBusArgument& argument, const GroupEntry& entry) {
  argument.beginStructure();
  argument << entry.inputMethod << entry.layout;
  argument.endStructure();
  return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, GroupEntry& entry) {
  argument.beginStructure();
  argument >> entry.inputMethod >> entry.layout;
  argument.endStructure();
  return argument;
}

using namespace ProjectKey::SettingsRows;

namespace {

// A config value as text; Fcitx5 sends each as a string inside a variant.
QString Text(const QVariant& value) {
  return value.canConvert<QDBusVariant>() ? value.value<QDBusVariant>().variant().toString() : value.toString();
}

// The addon's settings, keyed by their names in Config (Sources/ProjectKey.cpp);
// empty when Fcitx5 is not running or has no Project Key.
QVariantMap ReadConfig(QDBusInterface& controller) {
  QDBusMessage reply = controller.call("GetConfig", QString(kConfig));
  if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) return {};
  QVariant value = reply.arguments().first().value<QDBusVariant>().variant();
  return qdbus_cast<QVariantMap>(value.value<QDBusArgument>());
}

// Whether Fcitx5 took the value: it may have stopped since the window opened.
bool WriteConfig(QDBusInterface& controller, const QString& key, const QString& value) {
  // The addon merges what it is given, so one key at a time leaves the others as they are.
  QDBusMessage reply = controller.call("SetConfig", QString(kConfig), QVariant::fromValue(QDBusVariant(QVariantMap{{key, value}})));
  return reply.type() == QDBusMessage::ReplyMessage;
}

// The control has gone back to what is saved.
void Unsaved(QWidget* control) {
  QMessageBox::warning(control->window(), "Project Key 設定", "無法儲存：Fcitx5 沒有回應，設定沒有改變。");
}

// A kKey or kShortcut row's button: once clicked, the first key pressed or released that the row
// takes (RecordedKey) becomes its key; Escape gives up.
class KeyButton : public QPushButton {
 public:
  KeyButton(QDBusInterface& controller, QString key, bool shortcut) : controller_(controller), key_(std::move(key)), shortcut_(shortcut) {
    connect(this, &QPushButton::clicked, this, [this] {
      recording_ = true;
      setText(QString::fromStdString(RecordingLabel(false, false, false, false)));
      grabKeyboard();
    });
  }
  void show(const QString& name) {
    name_ = name;
    setText(QString::fromStdString(KeyLabel(name.toStdString())));
  }

 protected:
  void keyPressEvent(QKeyEvent* event) override {
    if (!recording_) return QPushButton::keyPressEvent(event);
    record(event, false);
  }
  void keyReleaseEvent(QKeyEvent* event) override {
    if (!recording_) return QPushButton::keyReleaseEvent(event);
    if (event->key() != Qt::Key_Escape) record(event, true);
  }

 private:
  void record(QKeyEvent* event, bool released) {
    QString name;
    if (event->key() != Qt::Key_Escape) {
      // Qt gives the X keysym as the native key, on Wayland too.
      std::string keysym = fcitx::Key::keySymToString(static_cast<fcitx::KeySym>(event->nativeVirtualKey()));
      static const std::set<int> kModifiers = {Qt::Key_Shift, Qt::Key_Control, Qt::Key_Alt, Qt::Key_Meta, Qt::Key_AltGr,
                                               Qt::Key_Super_L, Qt::Key_Super_R, Qt::Key_Hyper_L, Qt::Key_Hyper_R};
      Qt::KeyboardModifiers held = event->modifiers();
      bool types = !event->text().isEmpty() && event->text()[0].isPrint();
      name = QString::fromStdString(RecordedKey(shortcut_, keysym, kModifiers.count(event->key()) > 0, released, types,
                                                held & Qt::ControlModifier, held & Qt::AltModifier, held & Qt::MetaModifier,
                                                held & Qt::ShiftModifier));
      if (name.isEmpty()) {
        // The modifiers held once this event is through: whether the platform counts the key's own varies.
        auto holds = [&](Qt::KeyboardModifier modifier, std::initializer_list<int> keys) {
          bool own = std::find(keys.begin(), keys.end(), event->key()) != keys.end();
          return own ? !released : bool(held & modifier);
        };
        return setText(QString::fromStdString(RecordingLabel(holds(Qt::ControlModifier, {Qt::Key_Control}), holds(Qt::AltModifier, {Qt::Key_Alt}),
                                                             holds(Qt::MetaModifier, {Qt::Key_Meta, Qt::Key_Super_L, Qt::Key_Super_R}),
                                                             holds(Qt::ShiftModifier, {Qt::Key_Shift}))));
      }
    }
    recording_ = false;
    releaseKeyboard();
    if (name.isEmpty()) return show(name_);
    if (WriteConfig(controller_, key_, name)) return show(name);
    show(name_);
    Unsaved(this);
  }

  QDBusInterface& controller_;
  QString key_, name_;
  bool shortcut_;
  bool recording_ = false;
};

// Runs the update (UpdateCommand in Rows.h); once it is done, restarts Fcitx5, which then loads
// the new addon, and opens the new version's settings window in place of this one.
void StartUpdate(QLabel* label) {
  std::filesystem::path prefix = HomebrewPrefix();
  if (prefix.empty()) return label->setText("無法更新");
  label->setText("更新中…（Homebrew 從原始碼建置，約需幾分鐘）");  // no link left to follow again
  auto* update = new QProcess(label);
  QString settings = QString::fromStdString(UpdatedSettings(prefix));
  // Qt 5 also has a deprecated finished(int).
  QObject::connect(update, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), label,
                   [update, label, settings](int code, QProcess::ExitStatus status) {
    update->deleteLater();
    if (status != QProcess::NormalExit || code != 0) return label->setText("無法更新（記錄在 ~/.cache/projectkey-update.log）");
    // Waited for: the application quits next, which would drop a call still being sent.
    QDBusInterface(kFcitx, "/controller", "org.fcitx.Fcitx.Controller1").call("Restart");
    if (!QProcess::startDetached(settings, {})) return label->setText("已更新，請重新開啟設定");
    QApplication::quit();
  });
  QObject::connect(update, &QProcess::errorOccurred, label, [update, label](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      update->deleteLater();
      label->setText("無法更新");
    }
  });
  update->start("/bin/sh", {"-c", QString::fromStdString(UpdateCommand(prefix))});
}

// The newest GitHub release, which the other platforms' package managers install from, offered
// as an update when newer: with Homebrew run here, otherwise kInstallCommand copied for a terminal.
void CheckForUpdate(QNetworkAccessManager& network, QLabel* label) {
  QNetworkRequest request{QUrl(kReleases)};
  request.setHeader(QNetworkRequest::UserAgentHeader, "ProjectKey");  // GitHub rejects requests without one
  QNetworkReply* reply = network.get(request);
  QObject::connect(reply, &QNetworkReply::finished, label, [reply, label] {
    reply->deleteLater();
    QJsonObject release = QJsonDocument::fromJson(reply->readAll()).object();
    QString latest = release.value("tag_name").toString();
    if (latest.startsWith('v')) latest.remove(0, 1);
    if (reply->error() != QNetworkReply::NoError || latest.isEmpty()) {
      label->setText("無法檢查");
    } else if (QVersionNumber::fromString(latest) > QVersionNumber::fromString(PROJECTKEY_VERSION)) {
      label->setOpenExternalLinks(false);
      label->setText(QString("<a href=\"#\">更新到 %1</a>").arg(latest));
      if (HomebrewPrefix().empty()) {
        QObject::connect(label, &QLabel::linkActivated, label, [label] {
          QGuiApplication::clipboard()->setText(kInstallCommand);
          label->setText("已複製更新指令，請貼到終端機執行");
        });
      } else {
        QObject::connect(label, &QLabel::linkActivated, label, [label] { StartUpdate(label); });
      }
    } else {
      label->setText("已是最新版本");
    }
  });
}

// A models or, on an add-on's row (Rows.h), add-on download in progress, one file after another;
// it lives as long as the label. done runs when it is complete.
struct ModelsDownload : QObject {
  ModelsDownload(QNetworkAccessManager& network, QLabel* label, NewerModels models, std::filesystem::path partial, const AddOn* addOn,
                 std::function<void()> finished)
      : QObject(label), network(network), label(label), models(std::move(models)), partial(std::move(partial)), addOn(addOn),
        finished(std::move(finished)) {}
  std::filesystem::path folder() const { return addOn ? addOn->downloaded() : DownloadedModels(); }

  void fail() {
    AbandonModels(models.date, folder());
    label->setText("無法下載");
    deleteLater();
  }

  void next() {
    if (index == models.files.size()) {
      if (!FinishModels(models.date, folder())) return fail();
      QDBusInterface(kFcitx, "/projectkey", "org.projectkey.Engine").call("ReloadModels");
      label->setText(QString::fromStdString(addOn ? InstalledAddOnText(*addOn) : InstalledModelsText()));
      if (finished) finished();
      deleteLater();
      return;
    }
    ModelsFile file = models.files[index];
    auto* out = new QFile(QString::fromStdString((partial / file.name).string()), this);
    if (!out->open(QIODevice::WriteOnly)) return fail();
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    QNetworkRequest request{QUrl(QString::fromStdString(file.url))};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, "ProjectKey");
    QNetworkReply* reply = network.get(request);
    auto save = [reply, out, hash] {
      QByteArray data = reply->readAll();
      out->write(data);
      hash->addData(data);
    };
    QObject::connect(reply, &QNetworkReply::readyRead, this, save);
    QObject::connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) {
      label->setText(QString("下載中 %1%").arg((done + received) * 100 / std::max(1LL, models.bytes())));
    });
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, out, hash, save, file] {
      reply->deleteLater();
      save();
      bool written = out->error() == QFileDevice::NoError;
      out->close();
      if (reply->error() != QNetworkReply::NoError || !written || "sha256:" + hash->result().toHex().toStdString() != file.digest) {
        return fail();
      }
      done += file.size;
      index++;
      next();
    });
  }

  QNetworkAccessManager& network;
  QLabel* label;
  NewerModels models;
  std::filesystem::path partial;
  const AddOn* addOn;  // null for the 選字模型
  std::function<void()> finished;
  size_t index = 0;
  long long done = 0;
};

// Offers the newest models release, or with addOn that add-on's (Rows.h), as a link that
// downloads it, or with automatic downloads it at once; finished runs once it is downloaded.
void CheckForModels(QNetworkAccessManager& network, QLabel* label, const AddOn* addOn = nullptr, std::function<void()> finished = nullptr,
                    bool automatic = false) {
  QNetworkRequest request{QUrl(kAllReleases)};
  request.setHeader(QNetworkRequest::UserAgentHeader, "ProjectKey");
  QNetworkReply* reply = network.get(request);
  QObject::connect(reply, &QNetworkReply::finished, label, [&network, reply, label, addOn, finished, automatic] {
    reply->deleteLater();
    std::vector<ModelsRelease> releases;
    for (const QJsonValue& value : QJsonDocument::fromJson(reply->readAll()).array()) {
      QJsonObject release = value.toObject();
      ModelsRelease parsed{release.value("tag_name").toString().toStdString(), release.value("draft").toBool(), {}};
      for (const QJsonValue& asset : release.value("assets").toArray()) {
        QJsonObject file = asset.toObject();
        if (!file.value("digest").isString()) continue;
        parsed.files.push_back({file.value("name").toString().toStdString(), file.value("digest").toString().toStdString(),
                                file.value("browser_download_url").toString().toStdString(),
                                static_cast<long long>(file.value("size").toDouble())});
      }
      releases.push_back(std::move(parsed));
    }
    NewerModels newer = addOn ? FindNewerAddOn(releases, *addOn) : FindNewerModels(releases);
    if (newer.date.empty()) return;  // the 更新 row already says when GitHub cannot be reached
    auto start = [&network, label, newer, addOn, finished] {
      std::filesystem::path partial = StartModels(newer.date, addOn ? addOn->downloaded() : DownloadedModels());
      if (partial.empty()) return label->setText("無法下載");
      label->setText("下載中 0%");
      (new ModelsDownload(network, label, newer, partial, addOn, finished))->next();
    };
    if (automatic) return start();
    label->setText(QString("<a href=\"#\">下載 %1（%2 MB）</a>").arg(QString::fromStdString(newer.date)).arg(newer.bytes() / 1000000));
    QObject::connect(label, &QLabel::linkActivated, label, [label, start] {
      QObject::disconnect(label, &QLabel::linkActivated, nullptr, nullptr);
      start();
    });
  });
}

#ifdef PROJECTKEY_ADVANCED_MODEL
// 進階模型 or 語音模型: its version or a link that downloads a newer one, and 移除 once one is downloaded.
QWidget* AddOnRow(QNetworkAccessManager& network, const AddOn& addOn) {
  auto* advanced = new QWidget;
  auto* advancedLayout = new QHBoxLayout(advanced);
  advancedLayout->setContentsMargins(0, 0, 0, 0);
  auto* advancedText = new QLabel(QString::fromStdString(InstalledAddOnText(addOn)));
  auto* remove = new QPushButton("移除");
  remove->setVisible(!AddOnVersion(addOn).empty());
  advancedLayout->addWidget(advancedText);
  advancedLayout->addWidget(remove);
  advancedLayout->addStretch();
  auto offerAdvanced = [&network, &addOn, advancedText, remove] {
    QObject::disconnect(advancedText, &QLabel::linkActivated, nullptr, nullptr);  // an offer from before a removal
    CheckForModels(network, advancedText, &addOn, [remove] { remove->setVisible(true); });
  };
  offerAdvanced();
  QObject::connect(remove, &QPushButton::clicked, [&addOn, remove, advancedText, offerAdvanced] {
    QMessageBox question(QMessageBox::Question, remove->window()->windowTitle(), addOn.removeTitle, QMessageBox::NoButton, remove->window());
    question.setInformativeText(addOn.removeBody);
    QPushButton* removeButton = question.addButton("移除", QMessageBox::DestructiveRole);
    question.setDefaultButton(question.addButton("取消", QMessageBox::RejectRole));
    question.exec();
    if (question.clickedButton() != removeButton) return;
    bool removed = RemoveAddOn(addOn);
    QDBusInterface(kFcitx, "/projectkey", "org.projectkey.Engine").call("ReloadModels");
    if (!removed) return advancedText->setText("無法移除");
    remove->setVisible(false);
    advancedText->setText(QString::fromStdString(InstalledAddOnText(addOn)));
    offerAdvanced();
  });
  return advanced;
}
#endif

// Whether the desktop asks apps for dark colors (the freedesktop portal's
// color-scheme: 1 is dark), which KDE and GNOME both set.
bool PrefersDark() {
  QDBusMessage reply = QDBusInterface("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                      "org.freedesktop.portal.Settings")
                           .call("Read", QString("org.freedesktop.appearance"), QString("color-scheme"));
  if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) return false;
  QVariant value = reply.arguments().first();
  while (value.canConvert<QDBusVariant>()) value = value.value<QDBusVariant>().variant();  // a variant in a variant
  return value.toUInt() == 1;
}

// Dark colors when the desktop is dark. Qt 6 follows the desktop through its
// platform theme, but Plasma 5 (Ubuntu 24.04) has that theme only for Qt 5 and
// GNOME has none, so here the window takes KDE's colors from kdeglobals on KDE,
// or GNOME's (Adwaita's) dark colors elsewhere. Read at startup only.
void ApplyDarkPalette() {
  if (!PrefersDark()) return;
  // kdeglobals can be left over from KDE on a machine now running GNOME.
  bool kdeDesktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(':').contains("KDE");
  QSettings kde(QStandardPaths::locate(QStandardPaths::GenericConfigLocation, "kdeglobals"), QSettings::IniFormat);
  // A KDE color is "r,g,b", which QSettings reads as a list.
  auto color = [&kde, kdeDesktop](const QString& key, QColor fallback) {
    QStringList rgb = kdeDesktop ? kde.value(key).toStringList() : QStringList();
    return rgb.size() == 3 ? QColor(rgb[0].toInt(), rgb[1].toInt(), rgb[2].toInt()) : fallback;
  };
  QColor window = color("Colors:Window/BackgroundNormal", QColor(0x242424));
  QColor button = color("Colors:Button/BackgroundNormal", QColor(0x353535));
  QPalette palette(button, window);  // derives the bevel shades
  palette.setColor(QPalette::WindowText, color("Colors:Window/ForegroundNormal", QColor(0xffffff)));
  palette.setColor(QPalette::Base, color("Colors:View/BackgroundNormal", QColor(0x1e1e1e)));
  palette.setColor(QPalette::AlternateBase, color("Colors:View/BackgroundAlternate", QColor(0x2a2a2a)));
  palette.setColor(QPalette::Text, color("Colors:View/ForegroundNormal", QColor(0xffffff)));
  palette.setColor(QPalette::ButtonText, color("Colors:Button/ForegroundNormal", QColor(0xffffff)));
  palette.setColor(QPalette::Highlight, color("Colors:Selection/BackgroundNormal", QColor(0x3584e4)));
  palette.setColor(QPalette::HighlightedText, color("Colors:Selection/ForegroundNormal", QColor(0xffffff)));
  palette.setColor(QPalette::Link, color("Colors:View/ForegroundLink", QColor(0x78aeed)));
  QColor inactive = color("Colors:View/ForegroundInactive", QColor(0x9a9996));
  palette.setColor(QPalette::PlaceholderText, inactive);
  for (QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
    palette.setColor(QPalette::Disabled, role, inactive);
  }
  QApplication::setPalette(palette);
}

// A label in the dimmed (placeholder) color, set as its text color: with setForegroundRole(PlaceholderText),
// Qt 5.15.3 (Ubuntu 22.04) draws no text at all.
QLabel* DimLabel(const QString& text) {
  auto* label = new QLabel(text);
  QPalette palette = label->palette();
  palette.setColor(QPalette::WindowText, palette.color(QPalette::PlaceholderText));
  label->setPalette(palette);
  return label;
}

// A kThemeColor row: a round button for each swatch (ThemeSwatches), and the chosen one's name
// under them. The last opens a color dialog for 自訂.
class ThemeColorField : public QWidget {
 public:
  ThemeColorField(QDBusInterface& controller, const Row& row) : controller_(controller), row_(row), order_(ThemeSwatches(row)) {
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(4);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(6);
    for (int swatch : order_) {
      auto* button = new QToolButton;
      button->setCheckable(true);
      button->setFixedSize(22, 22);
      button->setToolTip(row.values[swatch]);
      button->setAccessibleName(row.values[swatch]);
      connect(button, &QToolButton::clicked, this, [this, swatch] {
        if (swatch == ProjectKey::Metrics::Colors::kCustomTheme) return pickCustom();
        choose(swatch);
      });
      buttons->addWidget(button);
      swatches_.push_back(button);
    }
    buttons->addStretch();
    column->addLayout(buttons);
    name_ = DimLabel(QString());
    column->addWidget(name_);
  }

  void show(const QVariantMap& config) {
    QString choice = Text(config.value(row_.key));
    choice_ = 0;
    for (size_t i = 0; i < row_.values.size(); i++) {
      if (choice == row_.values[i]) choice_ = static_cast<int>(i);
    }
    custom_ = CustomThemeColor(Text(config.value(QString::fromStdString(CustomColorKey(row_)))).toStdString());
    refresh();
  }

 private:
  void choose(int choice) {
    if (WriteConfig(controller_, row_.key, row_.values[choice])) {
      choice_ = choice;
    } else {
      Unsaved(this);
    }
    refresh();
  }

  void pickCustom() {
    refresh();  // the click checked it before any color is picked
    QColor color = QColorDialog::getColor(QColor::fromRgb(custom_), window());
    if (!color.isValid()) return;
    if (!WriteConfig(controller_, QString::fromStdString(CustomColorKey(row_)), color.name())) return Unsaved(this);
    custom_ = color.rgb() & 0xffffff;
    choose(ProjectKey::Metrics::Colors::kCustomTheme);
  }

  // A filled circle, ringed when chosen; 自訂 shows its color once one is picked (the default,
  // teal, is not), and a + until then.
  void refresh() {
    using namespace ProjectKey::Metrics::Colors;
    auto rgb = [](uint32_t color) { return QColor::fromRgb(color).name(); };
    auto filled = [](const QString& fill, const QString& ring) {
      return QString("QToolButton { border: 2px solid transparent; border-radius: 11px; padding: 2px; background: %1; background-clip: content; }"
                     "QToolButton:checked { border-color: %2; }").arg(fill, ring);
    };
    bool picked = choice_ == kCustomTheme || custom_ != kAccent;
    for (size_t i = 0; i < order_.size(); i++) {
      int swatch = order_[i];
      QToolButton* button = swatches_[i];
      if (swatch == kSystemTheme) {
        button->setStyleSheet(filled("qconicalgradient(cx: 0.5, cy: 0.5, angle: 90, stop: 0 #ff5f57, stop: 0.2 #febc2e, "
                                     "stop: 0.4 #28c840, stop: 0.6 #0a84ff, stop: 0.8 #bf5af2, stop: 1 #ff5f57)",
                                     "#8a8a8e"));
      } else if (swatch == kFollowTheme) {
        button->setText(QString());
        button->setStyleSheet("QToolButton { border: 1px solid palette(mid); border-radius: 11px; "
                              "background: qradialgradient(cx: 0.5, cy: 0.5, radius: 0.5, fx: 0.5, fy: 0.5, "
                              "stop: 0 palette(mid), stop: 0.3 palette(mid), stop: 0.35 transparent); }"
                              "QToolButton:checked { border-width: 2px; }");
      } else if (swatch == kMonochrome) {
        button->setText(QString());
        button->setStyleSheet(filled("#e8ecee", "#8a8a8e"));
      } else if (swatch == kCustomTheme && !picked) {
        button->setText("+");
        button->setStyleSheet("QToolButton { border: 1px solid palette(mid); border-radius: 11px; color: palette(mid); }"
                              "QToolButton:checked { border-width: 2px; }");
      } else {
        QString color = rgb(swatch == kCustomTheme ? custom_ : ThemeOf(swatch).accent);
        button->setText(QString());
        button->setStyleSheet(filled(color, color));
      }
      button->setChecked(swatch == choice_);
    }
    name_->setText(QString::fromStdString(ThemeColorName(row_.values[choice_], choice_, custom_)));
  }

  QDBusInterface& controller_;
  const Row& row_;
  std::vector<int> order_;  // ThemeSwatches
  std::vector<QToolButton*> swatches_;
  QLabel* name_;
  int choice_ = 0;
  uint32_t custom_ = 0;
};

// The input method group in use: its name, default layout and input methods; no name when
// Fcitx5 is not running.
struct InputMethodGroup {
  QString name, layout;
  QList<GroupEntry> entries;
  bool has(const char* inputMethod) const {
    return std::any_of(entries.begin(), entries.end(), [inputMethod](const GroupEntry& entry) { return entry.inputMethod == inputMethod; });
  }
};

InputMethodGroup CurrentGroup(QDBusInterface& controller) {
  QDBusReply<QString> name = controller.call("CurrentInputMethodGroup");
  if (!name.isValid()) return {};
  QDBusMessage info = controller.call("InputMethodGroupInfo", name.value());
  if (info.type() != QDBusMessage::ReplyMessage || info.arguments().size() < 2) return {};
  return {name.value(), info.arguments()[0].toString(), qdbus_cast<QList<GroupEntry>>(info.arguments()[1])};
}

// The window after installing (--welcome); see kInputMethod in Rows.h.
int Welcome(QApplication& app, QDBusInterface& controller) {
  qDBusRegisterMetaType<GroupEntry>();
  qDBusRegisterMetaType<QList<GroupEntry>>();
  QWidget window;
  window.setWindowTitle("Project Key");
  auto* layout = new QVBoxLayout(&window);
  layout->setContentsMargins(24, 20, 24, 20);
  layout->setSpacing(16);

  auto* header = new QHBoxLayout;
  auto* icon = new QLabel;
  icon->setPixmap(QIcon::fromTheme("fcitx-projectkey").pixmap(48, 48));  // the input method's own icon
  header->addWidget(icon);
  auto* title = new QLabel("Project Key");
  QFont titleFont = title->font();
  titleFont.setPointSizeF(titleFont.pointSizeF() * 1.6);
  titleFont.setBold(true);
  title->setFont(titleFont);
  header->addWidget(title);
  header->addStretch();
  layout->addLayout(header);

  auto* steps = new QFrame;
  steps->setFrameShape(QFrame::StyledPanel);
  auto* grid = new QGridLayout(steps);
  grid->setHorizontalSpacing(12);
  grid->setVerticalSpacing(14);
  grid->setColumnStretch(2, 1);
  QLabel* marks[3];
  const char* titles[] = {"加入輸入法", "切換到 Project Key", "試打"};
  for (int row = 0; row < 3; row++) {
    marks[row] = new QLabel;
    marks[row]->setFixedWidth(20);
    marks[row]->setAlignment(Qt::AlignCenter);
    grid->addWidget(marks[row], row, 0);
    grid->addWidget(new QLabel(titles[row]), row, 1);
  }
  auto dim = DimLabel;
  auto* add = new QPushButton("加入");
  add->setDefault(true);
  QLabel* added = dim("已加入");
  auto* addCell = new QHBoxLayout;
  addCell->addWidget(add);
  addCell->addWidget(added);
  grid->addLayout(addCell, 0, 3, Qt::AlignRight);
  auto* shortcut = new QLabel("<kbd>Ctrl</kbd> + <kbd>Space</kbd>");  // Fcitx5's default trigger key
  QLabel* inUse = dim("使用中");
  auto* switchCell = new QHBoxLayout;
  switchCell->addWidget(shortcut);
  switchCell->addWidget(inUse);
  grid->addLayout(switchCell, 1, 3, Qt::AlignRight);
  QLabel* hints = dim("Space 選字　　Enter 送出　　單按 Shift 切換中英");
  grid->addWidget(hints, 3, 1, 1, 3);
  auto* text = new QPlainTextEdit;
  text->setFixedHeight(76);
  QFont textFont = text->font();
  textFont.setPointSizeF(textFont.pointSizeF() * 1.15);
  text->setFont(textFont);
  grid->addWidget(text, 4, 1, 1, 3);
  layout->addWidget(steps);

  // The newest 選字模型 is downloaded.
  QNetworkAccessManager network;
  auto* modelsFrame = new QFrame;
  modelsFrame->setFrameShape(QFrame::StyledPanel);
  auto* modelsForm = new QFormLayout(modelsFrame);
  auto* models = new QLabel(QString::fromStdString(InstalledModelsText()));
  modelsForm->addRow("選字模型：", models);
  CheckForModels(network, models, nullptr, nullptr, true);
  layout->addWidget(modelsFrame);

  auto* footer = new QHBoxLayout;
  auto* settings = new QPushButton("設定…");
  settings->setFlat(true);
  footer->addWidget(settings);
  footer->addStretch();
  auto* done = new QPushButton("完成");
  footer->addWidget(done);
  layout->addLayout(footer);

  int step = -1;
  bool addFailed = false;
  auto refresh = [&] {
    InputMethodGroup group = CurrentGroup(controller);
    bool isAdded = group.has(kInputMethod), tried = !text->toPlainText().isEmpty();
    QDBusReply<QString> current = controller.call("CurrentInputMethod");
    int now = WelcomeStep(isAdded, isAdded && current.isValid() && current.value() == kInputMethod, tried);
    // Fcitx5 not running, or running without the addon it would add.
    added->setText(isAdded ? "已加入" : group.name.isEmpty() ? "Fcitx5 沒有執行" : "請重新啟動 Fcitx5");
    added->setVisible(now > 0 || group.name.isEmpty() || addFailed);
    add->setVisible(now == 0 && !group.name.isEmpty() && !addFailed);
    if (now == step) return;
    step = now;
    for (int row = 0; row < 3; row++) {
      // Done, the step to do now, or not yet.
      QColor color = step > row ? QColor(39, 174, 96) : step == row ? window.palette().color(QPalette::Highlight)
                                                                  : window.palette().color(QPalette::PlaceholderText);
      marks[row]->setText(QString("<span style=\"color:%1\">%2</span>").arg(color.name(), step > row ? "✓" : step == row ? "●" : "○"));
    }
    shortcut->setVisible(step <= 1);
    inUse->setVisible(step > 1);
    shortcut->setEnabled(step == 1);
    hints->setEnabled(step >= 2);
    text->setEnabled(step >= 1);
    done->setDefault(step == 3);
    if (step == 2) text->setFocus();  // the switch landed: type here next
  };
  QObject::connect(add, &QPushButton::clicked, [&] {
    InputMethodGroup group = CurrentGroup(controller);
    if (!group.name.isEmpty()) {
      // Fcitx5 drops an input method whose addon it has not loaded.
      group.entries.append(GroupEntry{kInputMethod, ""});
      controller.call("SetInputMethodGroupInfo", group.name, group.layout, QVariant::fromValue(group.entries));
    }
    addFailed = !CurrentGroup(controller).has(kInputMethod);
    refresh();
  });
  QObject::connect(text, &QPlainTextEdit::textChanged, refresh);
  // The settings window is this program without --welcome.
  QObject::connect(settings, &QPushButton::clicked, [&app] { QProcess::startDetached(app.applicationFilePath(), {}); });
  QObject::connect(done, &QPushButton::clicked, &window, &QWidget::close);
  // Neither Fcitx5's input methods nor the one in use say when they change.
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, refresh);
  poll.start(500);
  refresh();
  window.setFixedWidth(520);
  window.show();
  return app.exec();
}

}  // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  ApplyDarkPalette();
  // Also the class in the window's WM_CLASS, by which GNOME on X11 matches it to projectkey-settings.desktop
  // (its name and icon); that property is Latin-1, so a Han name showed garbled there.
  QApplication::setApplicationName("projectkey-settings");
  QApplication::setDesktopFileName("projectkey-settings");
  QApplication::setWindowIcon(QIcon::fromTheme("fcitx-projectkey"));

  QDBusInterface controller(kFcitx, "/controller", "org.fcitx.Fcitx.Controller1");
  if (app.arguments().contains("--welcome")) return Welcome(app, controller);
  const QVariantMap config = ReadConfig(controller);
  const bool available = !config.isEmpty();

  // A page for each section, listed in a sidebar as the other platforms' windows list them.
  QWidget window;
  window.setWindowTitle("Project Key 設定");
  auto* layout = new QVBoxLayout(&window);
  if (!available) {
    auto* message = new QLabel("讀不到設定：Fcitx5 沒有在執行，或沒有安裝 Project Key。");
    message->setWordWrap(true);
    layout->addWidget(message);
  }
  auto* split = new QHBoxLayout;
  layout->addLayout(split);
  auto* sidebar = new QListWidget;
  sidebar->setFixedWidth(180);
  sidebar->setIconSize(QSize(16, 16));
  split->addWidget(sidebar);
  auto* stack = new QStackedWidget;
  split->addWidget(stack);
  std::vector<QScrollArea*> pages;
  auto page = [sidebar, stack, &pages](const char* title, const char* icon, bool startsRun) {
    if (startsRun) {
      // A gap above each run but the first, as on the other platforms.
      auto* gap = new QListWidgetItem(sidebar);
      gap->setFlags(Qt::NoItemFlags);
      gap->setSizeHint(QSize(0, 10));
    }
    auto* item = new QListWidgetItem(QIcon::fromTheme(icon), title, sidebar);
    item->setData(Qt::UserRole, stack->count());
    auto* scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget;
    auto* column = new QVBoxLayout(content);
    column->setAlignment(Qt::AlignTop);
    scroll->setWidget(content);
    stack->addWidget(scroll);
    pages.push_back(scroll);
    return column;
  };
  QObject::connect(sidebar, &QListWidget::currentItemChanged, [stack](QListWidgetItem* item) {
    if (item) stack->setCurrentIndex(item->data(Qt::UserRole).toInt());
  });
  // A form on each page, as KDE's own settings pages lay theirs out: labels ending in 「：」 to
  // the left of their controls and check boxes in the controls' column.
  auto newForm = [](QVBoxLayout* column) {
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    form->setFormAlignment(Qt::AlignHCenter | Qt::AlignTop);
    column->addLayout(form);
    return form;
  };
  auto label = [](const char* title) { return QString(title) + "："; };
  auto bold = [](const char* title) {
    auto* heading = new QLabel(title);
    QFont font = heading->font();
    font.setBold(true);
    heading->setFont(font);
    return heading;
  };
  auto note = DimLabel;
  // Each setting's control shows the config again, after 恢復原廠設定.
  std::vector<std::function<void(const QVariantMap&)>> showConfig;
  QPushButton* clearChoices = nullptr;
  QNetworkAccessManager network;
  QFormLayout* form = nullptr;
  QFormLayout* about = nullptr;
  std::map<QString, QCheckBox*> toggles;  // by key, for the rows enabled with them (Row::enabledWith)
  auto addToggle = [&](QFormLayout* target, const Row& row) {
    QString key = row.key;
    auto* box = new QCheckBox(row.title);
    box->setChecked(Text(config.value(key)) == "True");
    box->setEnabled(available);
    QObject::connect(box, &QCheckBox::toggled, [&controller, key, box](bool on) {
      if (WriteConfig(controller, key, on ? "True" : "False")) return;
      QSignalBlocker quiet(box);
      box->setChecked(!on);
      Unsaved(box);
    });
    showConfig.push_back([box, key](const QVariantMap& config) {
      QSignalBlocker quiet(box);
      box->setChecked(Text(config.value(key)) == "True");
    });
    target->addRow(QString(), box);
    toggles[key] = box;
  };
  // A row enabled only while the toggle it is enabled with is on: its field and label alike.
  auto enableWith = [&](QFormLayout* target, const Row& row, QWidget* field) {
    if (!row.enabledWith) return;
    QCheckBox* toggle = toggles.at(row.enabledWith);
    auto enable = [target, field, available](bool on) {
      field->setEnabled(available && on);
      if (QWidget* label = target->labelForField(field)) label->setEnabled(on);
    };
    enable(toggle->isChecked());
    QObject::connect(toggle, &QCheckBox::toggled, field, enable);
  };
  for (const Group& section : Groups()) {
    if (section.rows.front().kind == Row::kRestore) {
      // 重設 goes under 關於, below a line and a bold heading.
      QVBoxLayout* column = page("關於", section.icon, section.startsRun);
      about = newForm(column);
      auto* line = new QFrame;
      line->setFrameShape(QFrame::HLine);
      line->setFrameShadow(QFrame::Sunken);
      column->addWidget(line);
      form = newForm(column);
      form->addRow(bold(section.title));
    } else {
      form = newForm(page(section.title, section.icon, section.startsRun));
    }
    for (const Row& row : section.rows) {
      QString key = row.key;
      if (row.kind == Row::kHeading) {
        // One form keeps the page's controls in one column: the heading is a row of it, a line's
        // height below the rows before it.
        QLabel* heading = bold(row.title);
        if (form->rowCount() > 0) heading->setContentsMargins(0, heading->fontMetrics().height(), 0, 0);
        form->addRow(heading);
      } else if (row.kind == Row::kToggle) {
        addToggle(form, row);
        enableWith(form, row, toggles.at(key));
      } else if (row.kind == Row::kChoice) {
        QStringList values, shown;
        for (const char* value : row.values) values << value;
        for (const char* text : row.shown.empty() ? row.values : row.shown) shown << text;
        auto* combo = new QComboBox;
        combo->addItems(shown);
        // The index last saved, which a refused change goes back to.
        auto show = [combo, key, values](const QVariantMap& config) {
          int index = std::max(0, static_cast<int>(values.indexOf(Text(config.value(key)))));
          QSignalBlocker quiet(combo);
          combo->setCurrentIndex(index);
          combo->setProperty("saved", index);
        };
        show(config);
        showConfig.push_back(show);
        combo->setEnabled(available);
        // qOverload: Qt 5 also has a QString overload of the signal.
        QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), [&controller, key, values, combo](int index) {
          if (index < 0) return;
          if (WriteConfig(controller, key, values[index])) {
            combo->setProperty("saved", index);
            return;
          }
          QSignalBlocker quiet(combo);
          combo->setCurrentIndex(combo->property("saved").toInt());
          Unsaved(combo);
        });
        form->addRow(label(row.title), combo);
        enableWith(form, row, combo);
      } else if (row.kind == Row::kInputMethod) {
        const std::vector<InputMethod>& methods = *row.methods;  // Groups()'s, which outlive the window
        auto* method = new QComboBox;
        for (const InputMethod& choice : methods) method->addItem(choice.name);
        auto* layout = new QComboBox;
        form->addRow(label(row.title), method);
        auto* layoutLabel = new QLabel;
        form->addRow(layoutLabel, layout);
        // The method and its layout, as saved; no layout row when the method has only one.
        auto show = [&methods, method, layout, layoutLabel, label](size_t chosen, size_t selected) {
          const InputMethod& shown = methods[chosen];
          QSignalBlocker quietMethod(method), quietLayout(layout);
          method->setCurrentIndex(static_cast<int>(chosen));
          method->setProperty("saved", static_cast<int>(chosen));
          layout->clear();
          for (const char* name : shown.shown.empty() ? shown.values : shown.shown) layout->addItem(name);
          layout->setCurrentIndex(static_cast<int>(selected));
          layout->setProperty("saved", static_cast<int>(selected));
          layoutLabel->setText(label(shown.layoutsTitle));
          layoutLabel->setVisible(shown.values.size() > 1);
          layout->setVisible(shown.values.size() > 1);
        };
        auto showSaved = [&methods, key, show](const QVariantMap& config) {
          auto [chosen, selected] = FindLayout(methods, Text(config.value(key)).toStdString());
          show(chosen, selected);
        };
        showSaved(config);
        showConfig.push_back(showSaved);
        method->setEnabled(available);
        layout->setEnabled(available);
        // Another method saves its first layout.
        QObject::connect(method, qOverload<int>(&QComboBox::currentIndexChanged), [&controller, key, &methods, method, show](int index) {
          if (index < 0) return;
          if (WriteConfig(controller, key, methods[index].values.front())) return show(index, 0);
          QSignalBlocker quiet(method);
          method->setCurrentIndex(method->property("saved").toInt());
          Unsaved(method);
        });
        QObject::connect(layout, qOverload<int>(&QComboBox::currentIndexChanged), [&controller, key, &methods, method, layout](int index) {
          if (index < 0) return;
          if (WriteConfig(controller, key, methods[method->currentIndex()].values[index])) {
            layout->setProperty("saved", index);
            return;
          }
          QSignalBlocker quiet(layout);
          layout->setCurrentIndex(layout->property("saved").toInt());
          Unsaved(layout);
        });
        enableWith(form, row, method);
        enableWith(form, row, layout);
      } else if (row.kind == Row::kThemeColor) {
        auto* field = new ThemeColorField(controller, row);
        field->show(config);
        field->setEnabled(available);
        showConfig.push_back([field](const QVariantMap& config) { field->show(config); });
        form->addRow(label(row.title), field);
      } else if (row.kind == Row::kKey || row.kind == Row::kShortcut) {
        auto* button = new KeyButton(controller, key, row.kind == Row::kShortcut);
        button->show(Text(config.value(key)));
        button->setEnabled(available);
        showConfig.push_back([button, key](const QVariantMap& config) { button->show(Text(config.value(key))); });
        form->addRow(label(row.title), button);
        enableWith(form, row, button);
      } else if (row.kind == Row::kEditPhrases) {
        auto* edit = new QPushButton("編輯…");
        QObject::connect(edit, &QPushButton::clicked, [edit, name = std::string(row.key)] {
          std::filesystem::path file = MadeUserFile(name);
          if (file.empty() || !QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(file.string())))) {
            edit->setText("無法開啟");
          }
        });
        form->addRow(label(row.title), edit);
#ifdef PROJECTKEY_ADVANCED_MODEL
      } else if (row.kind == Row::kSpeechModel) {
        form->addRow(label(row.title), AddOnRow(network, SpeechAddOn(row.key)));
#endif
      } else if (row.kind == Row::kShowFolder) {
        auto* show = new QPushButton("顯示");
        QObject::connect(show, &QPushButton::clicked, [show] {
          std::filesystem::path folder = MadeUserFolder();
          if (folder.empty() || !QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(folder.string())))) {
            show->setText("無法開啟");
          }
        });
        form->addRow(label(row.title), show);
      } else if (row.kind == Row::kRestore) {
        auto* restore = new QPushButton("恢復…");
        restore->setEnabled(available);
        QObject::connect(restore, &QPushButton::clicked, [&controller, &showConfig, &clearChoices, restore] {
          QMessageBox question(QMessageBox::Question, "Project Key 設定", kRestoreTitle, QMessageBox::NoButton, restore->window());
          question.setInformativeText(kRestoreBody);
          QPushButton* settings = question.addButton("恢復設定", QMessageBox::AcceptRole);
          QPushButton* data = question.addButton("一併刪除資料", QMessageBox::DestructiveRole);
          question.setDefaultButton(question.addButton("取消", QMessageBox::RejectRole));
          question.exec();
          if (question.clickedButton() != settings && question.clickedButton() != data) return;
          QDBusInterface engine(kFcitx, "/projectkey", "org.projectkey.Engine");
          if (engine.call("ResetSettings").type() != QDBusMessage::ReplyMessage) return Unsaved(restore);
          QVariantMap config = ReadConfig(controller);
          for (const auto& show : showConfig) show(config);
          if (question.clickedButton() != data) return;
          if (!RemoveUserData()) restore->setText("無法刪除資料");
          engine.call("ClearChoices");
          if (clearChoices) clearChoices->setEnabled(false);
        });
        form->addRow(label(row.title), restore);
      } else {
        auto* clear = new QPushButton("清除");
        clearChoices = clear;
        clear->setEnabled(available);
        QObject::connect(clear, &QPushButton::clicked, [clear] {
          // The choices live only in the addon; when it is not loaded there are none to clear.
          QDBusInterface(kFcitx, "/projectkey", "org.projectkey.Engine").call("ClearChoices");
          clear->setEnabled(false);
        });
        form->addRow(label(row.title), clear);
      }
      if (row.detail) form->addRow(QString(), note(row.detail));
    }
  }
  auto* version = new QLabel(PROJECTKEY_VERSION);
  version->setTextInteractionFlags(Qt::TextSelectableByMouse);
  about->addRow("版本：", version);
  auto* update = new QLabel("檢查中…");
  update->setOpenExternalLinks(true);
  about->addRow("更新：", update);
  addToggle(about, kCheckForUpdatesRow);
  auto* models = new QLabel(QString::fromStdString(InstalledModelsText()));
  about->addRow("選字模型：", models);
  about->addRow("授權：", new QLabel("MIT"));
  auto* engine = new QLabel(QString("<a href=\"%1\">McBopomofo</a>").arg(kEngineUrl));
  engine->setOpenExternalLinks(true);
  about->addRow("引擎與詞庫：", engine);

  CheckForUpdate(network, update);
  CheckForModels(network, models);
  // Each tab as tall as its rows, but no taller than the screen leaves (a 768-pixel laptop with
  // GNOME's larger font): then it scrolls.
  int room = window.screen()->availableGeometry().height() - 120;  // the title bar and the margins
  for (QScrollArea* scroll : pages) {
    scroll->widget()->setMinimumWidth(460);
    QSize size = scroll->widget()->sizeHint();
    int bar = size.height() > room ? scroll->verticalScrollBar()->sizeHint().width() : 0;
    scroll->setMinimumSize(size.width() + bar, std::min(size.height(), room));
  }
  sidebar->setCurrentRow(0);
  window.adjustSize();
  window.show();
  return QApplication::exec();
}
