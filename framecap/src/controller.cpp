#include "liquidcontrols.h"
#include "shortcuts.h"
#include "controller.h"
#include "capturestudy.h"
#include "launchertabs.h"
#include "dialog_origin.h"
#include "lensrail.h"
#include "hdr.h"
#include <dwmapi.h>
#include <QAbstractFileIconProvider>
#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFrame>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QButtonGroup>
#include <QPainter>
#include <QCheckBox>
#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <cmath>
#include <algorithm>
#include <QPushButton>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace {
class SaveDialogIcons final : public QAbstractFileIconProvider {
  public:
    SaveDialogIcons()
        : folder_(QApplication::style()->standardIcon(QStyle::SP_DirIcon)),
          file_(QApplication::style()->standardIcon(QStyle::SP_FileIcon)),
          drive_(QApplication::style()->standardIcon(QStyle::SP_DriveHDIcon)) {}

    QIcon icon(IconType type) const override {
        if (type == File) {
            return file_;
        }
        if (type == Drive || type == Computer || type == Network) {
            return drive_;
        }
        return folder_;
    }

    QIcon icon(const QFileInfo &info) const override {
        if (info.isRoot()) {
            return drive_;
        }
        return info.isDir() ? folder_ : file_;
    }

    QString type(const QFileInfo &info) const override {
        if (info.isDir()) {
            return QStringLiteral("文件夹");
        }
        const auto extension = info.suffix();
        return extension.isEmpty() ? QStringLiteral("文件") : extension.toUpper();
    }

  private:
    const QIcon folder_, file_, drive_;
};
int level(const QSettings &settings, QString key, QString legacy) {
    return std::clamp(settings.value(key, settings.value(legacy, false).toBool() ? 0 : 100).toInt(),
                      0, 100);
}
void applyLevels(const QSettings &settings) {
    Appearance::setOptions({false, false, false,
                            level(settings, "glass/motion", "glass/still") * .01,
                            level(settings, "glass/transparency", "glass/solid") * .01});
}

// Leave two pixels on each side. During a validation shake, the edit can
// move without changing the size of the row or shifting the adjacent label.
QWidget *bindingSlot(QKeySequenceEdit *field) {
    auto *slot = new QWidget;
    auto *layout = new QHBoxLayout(slot);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    layout->setContentsMargins(2, 0, 2, 0);
    layout->addWidget(field);
    return slot;
}

void showBindingHint(QKeySequenceEdit *field, QScrollArea *scroll = nullptr) {
    if (!field || !field->isVisible()) {
        return;
    }
    auto *surface = field->window();
    if (auto *old = surface->findChild<QLabel *>("bindingHint", Qt::FindDirectChildrenOnly)) {
        delete old;
    }
    auto *hint = new QLabel(QStringLiteral("请更换按键组合"), surface);
    hint->setObjectName("bindingHint");
    hint->setAttribute(Qt::WA_TransparentForMouseEvents);
    hint->setStyleSheet("background:#ffe1e7;color:#871229;font-size:12px;font-weight:600;"
                        "border-radius:15px;padding:0 13px;");
    hint->setFixedHeight(30);
    hint->adjustSize();
    auto *slot = field->parentWidget();
    auto *layout = slot->layout();
    auto position = [surface, slot, hint](int rise) {
        const auto start = slot->mapTo(surface, QPoint());
        const int x = start.x() + (slot->width() - hint->width()) / 2;
        hint->move(std::clamp(x, 12, std::max(12, surface->width() - hint->width() - 12)),
                   std::max(10, start.y() - hint->height() - rise));
    };
    position(6);
    hint->show();
    hint->raise();
    QObject::connect(field, &QKeySequenceEdit::keySequenceChanged, hint, &QObject::deleteLater);
    QObject::connect(field, &QObject::destroyed, hint, &QObject::deleteLater);
    if (scroll) {
        QObject::connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, hint,
                         &QObject::deleteLater);
    }
    QTimer::singleShot(2200, hint, &QObject::deleteLater);
    const auto options = Appearance::options();
    if (options.reducedMotion) {
        return;
    }
    auto *feedback = new QVariantAnimation(hint);
    feedback->setStartValue(0.);
    feedback->setEndValue(1.);
    feedback->setDuration(290);
    QObject::connect(hint, &QObject::destroyed, layout,
                     [layout] { layout->setContentsMargins(2, 0, 2, 0); });
    QObject::connect(feedback, &QVariantAnimation::valueChanged, field,
                     [layout, position, amount = options.motion](const QVariant &value) {
                         const double t = value.toDouble();
                         const int dx = qRound(2. * amount * std::sin(t * 15.708) * (1. - t * t));
                         layout->setContentsMargins(2 + dx, 0, 2 - dx, 0);
                         position(6 - qRound(6. * amount * (1. - t) * (1. - t)));
                     });
    feedback->start();
}
} // namespace

Controller::Controller(QString path, QObject *p)
    : QObject(p), settings_(path, QSettings::IniFormat),
      history_(QFileInfo(path).absolutePath() + "/history", this), historyWindow_(&history_) {
    applyLevels(settings_);
    Shortcuts::instance().load(settings_);
    previousForeground_ = externalForeground();
    buildPanel();
    tray_.setIcon(applicationIcon());
    menu_.setObjectName("trayMenu");
    Appearance::polish(&panel_);
    Appearance::polish(&menu_);
    Appearance::roundWindow(&menu_);
    captureAction_ = menu_.addAction(Appearance::icon("capture"), QStringLiteral("开始截图"), this,
                                     &Controller::capture);
    recordAction_ = menu_.addAction(Appearance::icon("record"), QStringLiteral("选区录屏…"), this,
                                    &Controller::selectRecording);
    recordAction_->setObjectName("recordRegion");
    connect(&recorder_, &Recorder::stateChanged, this, [this] {
        const bool active = recorder_.state() != Recorder::Idle;
        recordAction_->setText(active ? QStringLiteral("停止录屏并保存")
                                      : QStringLiteral("选区录屏…"));
        if (automaticAction_) {
            automaticAction_->setEnabled(!active);
        }
        if (hdrAction_) {
            hdrAction_->setEnabled(!active);
        }
    });
    connect(&recorder_, &Recorder::saved, this, [this](QString path) {
        if (recordingWindow_) {
            recordingWindow_->deleteLater();
        }
        setStatus(QStringLiteral("录屏已保存：%1").arg(QFileInfo(path).fileName()));
        tray_.showMessage(QStringLiteral("录屏已保存"), path, QSystemTrayIcon::Information, 4000);
        if (quitAfterRecording_) {
            QTimer::singleShot(0, this, &Controller::quit);
        }
    });
    connect(&recorder_, &Recorder::failed, this, [this](QString error) {
        if (recordingWindow_) {
            recordingWindow_->deleteLater();
        }
        setStatus(error, true);
        tray_.showMessage(QStringLiteral("录屏未完成"), error, QSystemTrayIcon::Warning, 6000);
        quitAfterRecording_ = false;
        showPanel();
    });
    auto *paste = menu_.addAction(Appearance::icon("paste"), QStringLiteral("从剪贴板贴图"), this,
                                  &Controller::pastePin);
    paste->setObjectName("pastePin");
    recoverAction_ = menu_.addAction(Appearance::icon("pin"), QStringLiteral("恢复所有贴图操作"),
                                     this, &Controller::recoverPins);
    recoverAction_->setObjectName("recoverPins");
    closePinsAction_ = menu_.addAction(Appearance::icon("close"), QStringLiteral("关闭所有贴图"),
                                       &pins_, &PinManager::closeAll);
    recoverAction_->setEnabled(false);
    closePinsAction_->setEnabled(false);
    connect(&pins_, &PinManager::changed, this, [this] {
        const int count = pins_.windows().size();
        recoverAction_->setText(QStringLiteral("恢复所有贴图操作 (%1)").arg(count));
        recoverAction_->setEnabled(count > 0);
        closePinsAction_->setEnabled(count > 0);
        if (!restoring_ && !quitting_) {
            pinSaveTimer_.start();
        }
    });
    pinSaveTimer_.setSingleShot(true);
    pinSaveTimer_.setInterval(300);
    connect(&pinSaveTimer_, &QTimer::timeout, this, &Controller::persistPins);
    connect(&pins_, &PinManager::added, this, [this](PinWindow *pin) {
        pin->setProperty("historyId", history_.remember(pin->document()));
    });
    connect(&history_, &HistoryStore::loaded, this, [this] {
        restoreQueue_ = history_.index().pins;
        if (quitting_) {
            persistPins();
        } else {
            restoreNextPin();
        }
    });
    connect(&history_, &HistoryStore::errorOccurred, this, [this](const QString &error) {
        setStatus(error, true);
        tray_.showMessage(QStringLiteral("历史与恢复"), error, QSystemTrayIcon::Warning);
    });
    connect(&historyWindow_, &HistoryWindow::pinRequested, this, &Controller::openHistoryPin);
    connect(&history_, &HistoryStore::committed, this, [this] {
        if (quitting_ || restoring_) {
            return;
        }
        for (auto *pin : pins_.windows()) {
            if (pin->property("historyId").toString().isEmpty()) {
                pinSaveTimer_.start();
                break;
            }
        }
    });
    connect(&pins_, &PinManager::errorOccurred, this, [this](const QString &error) {
        setStatus(error, true);
        tray_.showMessage(QStringLiteral("贴图"), error, QSystemTrayIcon::Warning);
    });
    menu_.addSeparator();
    historyAction_ = menu_.addAction(
        Appearance::icon("history"), QStringLiteral("历史与分组…"), this, &Controller::showHistory);
    historyAction_->setObjectName("showHistory");
    menu_.addAction(applicationIcon(), QStringLiteral("打开 Cropo…"), this, &Controller::showPanel)
        ->setProperty("brandIcon", true);
    menu_.addAction(Appearance::icon("keyboard"), QStringLiteral("自定义快捷键…"), this,
                    &Controller::showShortcuts);
    auto *enhanced = new SurfaceMenu(&menu_);
    enhanced->setIcon(Appearance::icon("settings"));
    enhanced->setTitle(QStringLiteral("截图增强"));
    menu_.addMenu(enhanced);
    automaticAction_ = enhanced->addAction(QStringLiteral("自动选区 · 窗口与控件"));
    automaticAction_->setCheckable(true);
    automaticAction_->setChecked(settings_.value("enhancements/automaticSelection", true).toBool());
    connect(automaticAction_, &QAction::toggled, this, [this](bool enabled) {
        settings_.setValue("enhancements/automaticSelection", enabled);
        settings_.sync();
    });
    hdrAction_ = enhanced->addAction(QStringLiteral("增强采集 · HDR 转 SDR（实验）"));
    hdrAction_->setCheckable(true);
    hdrAction_->setChecked(settings_.value("enhancements/advancedCapture", false).toBool());
    connect(hdrAction_, &QAction::toggled, this, [this](bool enabled) {
        settings_.setValue("enhancements/advancedCapture", enabled);
        settings_.sync();
    });
    pinFrameAction_ = enhanced->addAction(QStringLiteral("置顶贴图描边与阴影"));
    pinFrameAction_->setObjectName("pinFrame");
    pinFrameAction_->setCheckable(true);
    // Keep the existing preference when upgrading from the outline-only toggle.
    pins_.setFrameEnabled(settings_.value("pins/outline", false).toBool());
    pinFrameAction_->setChecked(pins_.frameEnabled());
    connect(pinFrameAction_, &QAction::toggled, this, [this](bool enabled) {
        pins_.setFrameEnabled(enabled);
        settings_.setValue("pins/outline", enabled);
        settings_.sync();
    });
    enhanced->addSeparator();
    enhanced->addAction(QStringLiteral("增强功能与录屏说明…"), this, &Controller::showEnhancements);
    menu_.addSeparator();
    menu_.addAction(Appearance::icon("close"), QStringLiteral("退出 Cropo"), this,
                    &Controller::quit);
    tray_.setContextMenu(&menu_);
    connect(&tray_, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger) {
                    capture();
                }
            });
    connect(&hotkey_, &HotkeyService::activated, this, &Controller::capture);
    connect(&historyHotkey_, &HotkeyService::activated, this, &Controller::showHistory);
    restoreGlobalShortcuts();
    tray_.show();
    const auto watchScreen = [this](QScreen *screen) {
        connect(screen, &QScreen::geometryChanged, this, [this] { monitorChanged(); });
        connect(screen, &QScreen::logicalDotsPerInchChanged, this, [this] { monitorChanged(); });
    };
    for (auto *screen : QGuiApplication::screens()) {
        watchScreen(screen);
    }
    connect(qApp, &QGuiApplication::screenAdded, this, [this, watchScreen](QScreen *s) {
        watchScreen(s);
        monitorChanged();
    });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this] { monitorChanged(); });
}
Controller::~Controller() {
    if (keyEdit_) {
        keyEdit_->removeEventFilter(this);
        keyEdit_->disconnect(this);
    }
    delete preferencesWindow_.data();
    if (shortcutWindow_) {
        delete shortcutWindow_;
    }
    if (recordingWindow_) {
        delete recordingWindow_;
    }
    if (ocrWindow_) {
        delete ocrWindow_;
    }
    if (!quitting_) {
        quitting_ = true;
        persistPins();
        history_.flush();
    }
    history_.disconnect(this);
}
void Controller::persistPins() {
    if (!history_.ready()) {
        return;
    }
    // Keep the not-yet-restored windows if exit occurs during startup.
    QList<SavedPin> saved = restoring_ ? restoreQueue_ : QList<SavedPin>();
    for (auto *pin : pins_.windows()) {
        auto id = pin->property("historyId").toString();
        if (id.isEmpty()) {
            id = history_.remember(pin->document());
            pin->setProperty("historyId", id);
        }
        if (!id.isEmpty() && saved.size() < 16) {
            saved.append({id, pin->physicalGeometry().topLeft(), pin->zoom(), pin->topmost(),
                          pin->opacity()});
        }
    }
    history_.setPins(std::move(saved));
}
void Controller::restoreNextPin() {
    if (quitting_) {
        return;
    }
    if (restoreQueue_.isEmpty()) {
        restoring_ = false;
        persistPins();
        return;
    }
    const auto saved = restoreQueue_.first();
    history_.openDocument(saved.documentId, [this, saved](DocumentPtr doc, QString error) {
        if (quitting_) {
            return;
        }
        restoreQueue_.removeFirst();
        if (doc) {
            if (auto *pin = pins_.addDocument(doc, saved.position, &error, false)) {
                QString zoomError;
                if (!pin->setZoom(saved.zoom, saved.position, &zoomError) &&
                    !pin->setZoom(1, saved.position, &zoomError)) {
                    error = zoomError;
                }
                pin->setOpacity(saved.opacity, &error);
                pin->setTopmost(saved.topmost);
                pin->recover();
            }
        }
        if (!error.isEmpty()) {
            setStatus(QStringLiteral("部分贴图未恢复：%1").arg(error), true);
        }
        QTimer::singleShot(0, this, &Controller::restoreNextPin);
    });
}
void Controller::showHistory() {
    if (state_ != Idle || quitting_) {
        return;
    }
    tabs_->select(LauncherTabs::History);
    historyWindow_.setProperty("growthSource", Appearance::growthSource(sender()));
    historyWindow_.show();
    historyWindow_.raise();
    historyWindow_.activateWindow();
}
void Controller::openHistoryPin(QString id) {
    if (state_ != Idle || quitting_ || restoring_) {
        return;
    }
    history_.openDocument(id, [this](DocumentPtr doc, QString error) {
        if (quitting_) {
            return;
        }
        if (doc && pins_.addDocument(doc, physicalCursor() + QPoint(16, 16), &error)) {
            historyWindow_.hide();
        }
        if (!error.isEmpty()) {
            setStatus(error, true);
            tray_.showMessage(QStringLiteral("恢复贴图"), error, QSystemTrayIcon::Warning);
        }
    });
}
void Controller::buildPanel() {
    panel_.setWindowTitle(QStringLiteral("Cropo"));
    panel_.setWindowIcon(applicationIcon());
    panel_.setObjectName("alpinePanel");
    panel_.setProperty("smokedGlass", settings_.value("glass/darkPanel", false).toBool());
    panel_.setFixedSize(CaptureStudy::W, CaptureStudy::H);
    Appearance::polish(&panel_);
    auto *scene = new CaptureStudy(&panel_);
    connect(scene, &CaptureStudy::activated, this, &Controller::capture);
    auto *brand = new ActionButton("Cropo", scene);
    brand->setObjectName("brand");
    brand->setCheckable(true);
    brand->setAutoDefault(false);
    brand->setProperty("inline", true);
    brand->setGeometry(14, 14, 132, 56);
    brand->setIcon(applicationIcon());
    brand->setIconSize({36, 36});
    brand->setAccessibleName(QStringLiteral("关于 Cropo"));
    brand->setToolTip(QStringLiteral("关于 Cropo"));
    connect(brand, &QPushButton::toggled, scene, &CaptureStudy::setAbout);

    tabs_ = scene->tabs();
    connect(tabs_->button(LauncherTabs::Capture), &QPushButton::clicked, this, &Controller::capture);
    connect(tabs_->button(LauncherTabs::Record), &QPushButton::clicked, this, &Controller::selectRecording);
    connect(tabs_->button(LauncherTabs::Paste), &QPushButton::clicked, this, &Controller::pastePin);
    connect(tabs_->button(LauncherTabs::History), &QPushButton::clicked, this, &Controller::showHistory);
    auto tool = [scene](int x, QString name, QString label) {
        auto *b = new ActionToolButton(scene);
        b->setObjectName(name);
        b->setGeometry(x, 21, 42, 42);
        b->setProperty("inline", true);
        b->setIconSize({21, 21});
        b->setToolTip(label);
        b->setAccessibleName(label);
        b->setCursor(Qt::PointingHandCursor);
        return b;
    };
    auto *theme = tool(464, "togglePanelTheme", {});
    auto *prefs = tool(508, "capturePreferences", QStringLiteral("截图与录屏设置"));
    connect(prefs, &QToolButton::clicked, this, &Controller::showEnhancements);
    auto *close = tool(552, "dismissPanel", QStringLiteral("关闭到托盘"));
    connect(close, &QToolButton::clicked, &panel_, &QWidget::hide);

    auto *footer = new QWidget(scene);
    footer->setGeometry(37, 378, CaptureStudy::W - 74, 36);
    auto *keys = new QHBoxLayout(footer);
    keys->setContentsMargins(0, 0, 0, 0);
    keys->setSpacing(9);
    auto *label = new QLabel(QStringLiteral("截图快捷键"));
    keys->addWidget(label);
    keyEdit_ = new QKeySequenceEdit(Shortcuts::instance().key("capture"));
    keyEdit_->setMaximumSequenceLength(1);
    keyEdit_->installEventFilter(this);
    connect(keyEdit_, &QObject::destroyed, this, [this] { setQuickKeyEditing(false); });
    keyEdit_->setAccessibleName(QStringLiteral("全局截图快捷键"));
    keyEdit_->setToolTip(QStringLiteral("点按后输入新的截图快捷键"));
    label->setBuddy(keyEdit_);
    keys->addWidget(bindingSlot(keyEdit_));
    if (auto *field = keyEdit_->findChild<QLineEdit *>()) {
        field->setFixedHeight(28);
        field->setAlignment(Qt::AlignCenter);
        auto resizeField = [this, field]() {
            const int w = field->fontMetrics().horizontalAdvance(field->text()) + 30;
            keyEdit_->setFixedSize(std::clamp(w, 52, 215), 28);
        };
        connect(field, &QLineEdit::textChanged, keyEdit_, resizeField);
        resizeField();
    }
    auto *apply = new ActionButton(QStringLiteral("应用"));
    apply->setObjectName("applyCaptureKey");
    apply->setAutoDefault(false);
    apply->setFixedSize(68, 36);
    apply->setProperty("inline", true);
    apply->hide();
    keys->addWidget(apply);
    connect(keyEdit_, &QKeySequenceEdit::keySequenceChanged, apply,
            [this, apply](const QKeySequence &key) {
                apply->setVisible(key != Shortcuts::instance().key("capture"));
            });
    connect(keyEdit_, &QObject::destroyed, apply, &QWidget::hide);
    connect(apply, &QPushButton::clicked, keyEdit_, [this, apply] {
        keyEdit_->clearFocus();
        updateHotkey(keyEdit_->keySequence());
        apply->hide();
    });
    keys->addStretch();
    auto *bindings = new ActionButton(QStringLiteral("全部快捷键"));
    bindings->setProperty("inline", true);
    bindings->setObjectName("customizeShortcuts");
    bindings->setIconSize({21, 21});
    bindings->setFixedSize(112, 36);
    bindings->setAutoDefault(false);
    keys->addWidget(bindings);
    connect(bindings, &QPushButton::clicked, this, &Controller::showShortcuts);
    const auto applyTheme = [this, theme, prefs, close, label, bindings] {
        const bool dark = panel_.property("smokedGlass").toBool();
        const QColor ink(dark ? "#f5f5f7" : Appearance::Design::ink);
        const auto hint = dark ? QStringLiteral("切换到亮色") : QStringLiteral("切换到深色");
        theme->setIcon(Appearance::icon(dark ? "sun" : "moon", ink));
        theme->setToolTip(hint);
        theme->setAccessibleName(hint);
        prefs->setIcon(Appearance::icon("settings", ink));
        close->setIcon(Appearance::icon("close", ink));
        bindings->setIcon(Appearance::icon("keyboard", ink));
        label->setStyleSheet(QStringLiteral("color:%1;font-size:13px;").arg(ink.name()));
        // Refresh the existing editor without losing a pending shortcut.
        if (auto *field = keyEdit_ ? keyEdit_->findChild<QLineEdit *>() : nullptr) {
            field->style()->unpolish(field);
            field->style()->polish(field);
            field->update();
        }
        panel_.update();
    };
    applyTheme();
    connect(theme, &QToolButton::clicked, this, [this, applyTheme] {
        const bool dark = !panel_.property("smokedGlass").toBool();
        panel_.setProperty("smokedGlass", dark);
        applyTheme();
        settings_.setValue("glass/darkPanel", dark);
    });
    status_ = new QLabel(scene);
    status_->setWordWrap(true);
    status_->setAlignment(Qt::AlignCenter);
    status_->setTextFormat(Qt::PlainText);
    status_->setAttribute(Qt::WA_TransparentForMouseEvents);
    status_->hide();
}
void Controller::setStatus(QString message, bool error) {
    status_->setText(message);
    if (message == QStringLiteral("就绪 · 快捷键已注册")) {
        status_->hide();
        return;
    }
    status_->setStyleSheet(
        error
            ? "background:#ffd7df;color:#861028;font-size:13px;border-radius:15px;padding:8px 16px;"
            : "background:rgba(211,232,255,246);color:#1d1d1f;font-size:13px;border-radius:15px;"
              "padding:8px 16px;");
    const int width = std::clamp(status_->fontMetrics().horizontalAdvance(message) + 46, 154, 554);
    const int height = std::max(36, status_->heightForWidth(width) + 3);
    // Leave room for the lifted tab lens, including its elastic overshoot.
    status_->setGeometry((panel_.width() - width) / 2, 270 - height, width, height);
    status_->show();
    const int serial = status_->property("serial").toInt() + 1;
    status_->setProperty("serial", serial);
    QTimer::singleShot(error ? 7500 : 3200, status_, [this, serial] {
        if (serial == status_->property("serial").toInt()) {
            status_->hide();
        }
    });
}
void Controller::refreshShortcutHints() {
    const auto hint = [](const HotkeyService &key) {
        return key.registered() ? key.sequence().toString(QKeySequence::NativeText) : QString();
    };
    const auto capture = hint(hotkey_);
    const auto history = hint(historyHotkey_);
    captureAction_->setText(capture.isEmpty() ? QStringLiteral("开始截图")
                                              : QStringLiteral("开始截图\t%1").arg(capture));
    historyAction_->setText(history.isEmpty() ? QStringLiteral("历史与分组…")
                                              : QStringLiteral("历史与分组…\t%1").arg(history));
    if (auto *button = panel_.findChild<QWidget *>("panelHistory")) {
        button->setToolTip(history.isEmpty() ? QStringLiteral("截图历史")
                                              : QStringLiteral("截图历史  %1").arg(history));
    }
    auto tip = capture.isEmpty() ? QStringLiteral("Cropo · 单击托盘截图")
                                 : QStringLiteral("Cropo · 截图 %1").arg(capture);
    if (!history.isEmpty()) {
        tip += QStringLiteral(" · 历史 %1").arg(history);
    }
    tray_.setToolTip(tip);
}
bool Controller::eventFilter(QObject *object, QEvent *event) {
    if (object == keyEdit_.data() && !quitting_) {
        switch (event->type()) {
        case QEvent::FocusIn:
        case QEvent::WindowActivate:
        case QEvent::Show:
            setQuickKeyEditing(keyEdit_->isVisible() && keyEdit_->isActiveWindow() &&
                               keyEdit_->hasFocus());
            break;
        case QEvent::FocusOut:
        case QEvent::WindowDeactivate:
        case QEvent::Hide:
            setQuickKeyEditing(false);
            break;
        default:
            break;
        }
    }
    return false;
}
void Controller::setQuickKeyEditing(bool editing) {
    if (quitting_ || quickKeyEditing_ == editing) {
        return;
    }
    quickKeyEditing_ = editing;
    if (shortcutWindow_) {
        return; // The full editor keeps both keys paused until its own close.
    }
    if (editing) {
        hotkey_.release();
        historyHotkey_.release();
        refreshShortcutHints();
    } else {
        restoreGlobalShortcuts();
    }
}
void Controller::restoreGlobalShortcuts() {
    if (quickKeyEditing_) {
        return;
    }
    const auto &shortcuts = Shortcuts::instance();
    const auto capture = shortcuts.key("capture");
    const auto history = shortcuts.key("history");
    // Only restore applied bindings. A pending edit must survive loss of focus.
    QString captureError, historyError;
    if (!shortcuts.validate({}, &captureError)) {
        refreshShortcutHints();
        setStatus(captureError, true);
        return;
    }
    // An unavailable global key must not prevent the other one from working.
    hotkey_.replace(capture, &captureError);
    if (history.isEmpty()) {
        historyHotkey_.release();
    } else {
        historyHotkey_.replace(history, &historyError);
    }
    refreshShortcutHints();
    if (!captureError.isEmpty()) {
        setStatus(captureError, true);
    } else if (!historyError.isEmpty()) {
        setStatus(QStringLiteral("截图历史 · %1").arg(historyError), true);
    }
}
void Controller::updateHotkey(const QKeySequence &sequence) {
    if (shortcutWindow_) {
        keyEdit_->setKeySequence(Shortcuts::instance().key("capture"));
        showShortcuts();
        return;
    }
    QString error;
    auto keys = QMap<QString, QKeySequence>();
    for (const auto &a : Shortcuts::actions()) {
        keys[a.id] = Shortcuts::instance().key(a.id);
    }
    keys["capture"] = sequence;
    if (!Shortcuts::instance().validate(keys, &error)) {
        setStatus(error, true);
        keyEdit_->setKeySequence(Shortcuts::instance().key("capture"));
        showBindingHint(keyEdit_);
        return;
    }
    if (!hotkey_.replace(sequence, &error)) {
        setStatus(error, true);
        keyEdit_->setKeySequence(Shortcuts::instance().key("capture"));
        showBindingHint(keyEdit_);
        return;
    }
    settings_.setValue("hotkey", sequence.toString(QKeySequence::PortableText));
    settings_.sync();
    Shortcuts::instance().load(settings_);
    setStatus(QStringLiteral("就绪 · 快捷键已注册"));
    restoreGlobalShortcuts();
    if (settings_.status() != QSettings::NoError) {
        setStatus(QStringLiteral("快捷键已生效，但配置目录无法写入，下次启动不会保留。"), true);
    }
}
void Controller::showShortcuts() {
    if (shortcutWindow_) {
        shortcutWindow_->setProperty("growthSource", Appearance::growthSource(sender()));
        shortcutWindow_->show();
        shortcutWindow_->raise();
        shortcutWindow_->activateWindow();
        return;
    }
    auto *dialog = new RoundedDialog;
    shortcutWindow_ = dialog;
    dialog->setObjectName("shortcutSettings");
    dialog->setProperty("growthSource", Appearance::growthSource(sender()));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Cropo · 自定义快捷键"));
    dialog->setMinimumSize(545, 399);
    dialog->resize(680, 586);
    if (dialog->screen()) {
        dialog->resize(
            680, std::min(586, std::max(399, dialog->screen()->availableGeometry().height() - 24)));
    }
    // The editor must receive both current global keys, even when swapping them.
    hotkey_.release();
    historyHotkey_.release();
    refreshShortcutHints();
    connect(dialog, &QObject::destroyed, this, [this] {
        // Apply already registered both bindings. Only cancel needs to restore.
        if (!quitting_ && !hotkey_.registered()) {
            restoreGlobalShortcuts();
        }
    });
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(24, 22, 24, 19);
    layout->setSpacing(13);
    auto *header = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("快捷键"));
    title->setProperty("look", "title");
    header->addWidget(title, 1);
    auto *close = new ActionToolButton;
    close->setFixedSize(32, 32);
    close->setIcon(Appearance::icon("close"));
    close->setAccessibleName(QStringLiteral("关闭快捷键设置"));
    header->addWidget(close);
    connect(close, &QToolButton::clicked, dialog, &QDialog::close);
    layout->addLayout(header);
    auto *note = new QLabel(QStringLiteral("点按右侧按键输入新组合。编辑时暂停全局快捷键。"
                                          "清空「打开截图历史」可停用该键。"));
    note->setWordWrap(true);
    note->setProperty("look", "secondaryText");
    layout->addWidget(note);

    auto *workbench = new QHBoxLayout;
    workbench->setSpacing(14);
    auto *rail = new LensRail(Qt::Vertical);
    auto *categories = new QVBoxLayout(rail);
    categories->setContentsMargins(0, 0, 0, 0);
    categories->setSpacing(3);
    auto *sections = rail->buttons();
    QList<QLabel *> headings;
    const QStringList glyphs = {"keyboard", "rectangle", "capture", "pen", "text", "pin"};
    auto *jumpMotion = new QPropertyAnimation(dialog);
    jumpMotion->setDuration(260);
    jumpMotion->setEasingCurve(QEasingCurve::OutCubic);
    workbench->addWidget(rail);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    jumpMotion->setTargetObject(scroll->verticalScrollBar());
    jumpMotion->setPropertyName("value");
    connect(scroll->verticalScrollBar(), &QScrollBar::sliderPressed, jumpMotion,
            &QPropertyAnimation::stop);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setObjectName("bindingScroll");
    auto *content = new QWidget;
    content->setObjectName("bindingContent");
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(16, 11, 14, 13);
    rows->setSpacing(8);
    QMap<QString, QKeySequenceEdit *> fields;
    QMap<QString, QAbstractButton *> fieldSections;
    QString previous;
    for (const auto &action : Shortcuts::actions()) {
        if (action.group != previous) {
            auto *heading = new QLabel(action.group);
            heading->setProperty("look", "section");
            heading->setContentsMargins(0, 6, 0, 4);
            rows->addWidget(heading);
            auto *jump = new ActionButton(action.group);
            jump->setFixedSize(125, 43);
            jump->setProperty("sidebar", true);
            jump->setIcon(Appearance::icon(glyphs.value(headings.size())));
            jump->setIconSize({19, 19});
            jump->setAutoDefault(false);
            rail->attach(jump, headings.size());
            if (headings.isEmpty()) {
                jump->setChecked(true);
            }
            headings.append(heading);
            categories->addWidget(jump);
            connect(jump, &QPushButton::clicked, scroll, [scroll, heading, jumpMotion] {
                auto *bar = scroll->verticalScrollBar();
                const int dest = std::clamp(heading->y() - 11, 0, bar->maximum());
                jumpMotion->stop();
                if (Appearance::options().reducedMotion) {
                    bar->setValue(dest);
                    return;
                }
                jumpMotion->setStartValue(bar->value());
                jumpMotion->setEndValue(dest);
                jumpMotion->start();
            });
            previous = action.group;
        }
        auto *rowFrame = new QFrame;
        rowFrame->setProperty("look", "bindingRow");
        auto *row = new QHBoxLayout(rowFrame);
        row->setContentsMargins(0, 0, 0, 0);
        auto *label = new QLabel(action.label);
        row->addWidget(label, 1);
        auto *field = new QKeySequenceEdit(Shortcuts::instance().key(action.id));
        field->setObjectName("binding_" + action.id);
        field->setMaximumSequenceLength(1);
        field->setClearButtonEnabled(action.id == "history");
        field->setFinishingKeyCombinations({});
        field->setFixedSize(150, 32);
        field->setAccessibleName(action.label);
        if (auto *line = field->findChild<QLineEdit *>()) {
            line->setFixedHeight(32);
            line->setAlignment(Qt::AlignCenter);
        }
        label->setBuddy(field);
        fields[action.id] = field;
        fieldSections[action.id] = sections->button(headings.size() - 1);
        row->addWidget(bindingSlot(field));
        rows->addWidget(rowFrame);
    }
    categories->addStretch();
    connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, scroll, [=](int value) {
        if (jumpMotion->state() == QAbstractAnimation::Running) {
            return;
        }
        int i = 0;
        while (i + 1 < headings.size() && headings[i + 1]->y() <= value + 21) {
            ++i;
        }
        if (value > 0 && value == scroll->verticalScrollBar()->maximum()) {
            i = headings.size() - 1;
        }
        if (auto *b = sections->button(i)) {
            b->setChecked(true);
        }
    });
    scroll->setWidget(content);
    workbench->addWidget(scroll, 1);
    layout->addLayout(workbench, 1);
    auto *status = new QLabel;
    status->setWordWrap(true);

    status->setStyleSheet(QStringLiteral("color:%1;font-size:11px;")
                              .arg(QLatin1StringView(Appearance::Design::warning)));
    layout->addWidget(status);
    auto *buttons = new QHBoxLayout;
    auto *reset = new ActionButton(QStringLiteral("恢复默认"));
    reset->setObjectName("resetShortcuts");
    auto *cancel = new ActionButton(QStringLiteral("取消"));
    auto *apply = new ActionButton(QStringLiteral("应用"));
    apply->setObjectName("capture");
    for (auto *b : {reset, cancel, apply}) {
        b->setAutoDefault(false);
        b->setFixedHeight(43);
        b->setMinimumWidth(88);
    }
    reset->setIcon(Appearance::icon("undo"));
    buttons->addWidget(reset);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(apply);
    layout->addLayout(buttons);
    connect(reset, &QPushButton::clicked, dialog, [fields, status] {
        for (const auto &a : Shortcuts::actions()) {
            fields[a.id]->setKeySequence(QKeySequence(a.fallback, QKeySequence::PortableText));
        }
        status->setText(QStringLiteral("默认值已填入，点击应用后生效。"));
    });
    connect(cancel, &QPushButton::clicked, dialog, &QDialog::close);
    auto reject = [scroll, fields, fieldSections, status, jumpMotion](const QString &id,
                                                                     const QString &error) {
        jumpMotion->stop();
        status->setText(error);
        if (auto *field = fields.value(id)) {
            field->setFocus(Qt::OtherFocusReason);
            scroll->ensureWidgetVisible(field, 0, 48);
            if (auto *section = fieldSections.value(id)) {
                section->setChecked(true);
            }
            showBindingHint(field, scroll);
        }
    };
    connect(apply, &QPushButton::clicked, dialog, [this, dialog, fields, status, reject] {
        QMap<QString, QKeySequence> keys;
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            keys[it.key()] = it.value()->keySequence();
        }
        QString error;
        QString badId;
        if (!Shortcuts::instance().validate(keys, &error, &badId)) {
            reject(badId, error);
            return;
        }
        if (!hotkey_.replace(keys["capture"], &error)) {
            reject("capture", error);
            return;
        }
        if (!keys["history"].isEmpty() && !historyHotkey_.replace(keys["history"], &error)) {
            hotkey_.release();
            reject("history", error);
            return;
        }
        settings_.setValue("hotkey", keys["capture"].toString(QKeySequence::PortableText));
        Shortcuts::instance().apply(keys, settings_);
        if (keyEdit_) {
            keyEdit_->setKeySequence(keys["capture"]);
        }
        if (settings_.status() != QSettings::NoError) {
            hotkey_.release();
            historyHotkey_.release();
            status->setText(QStringLiteral("配置写入失败，关闭后仅本次生效。请检查文件夹权限。"));
            return;
        }
        refreshShortcutHints();
        setStatus(QStringLiteral("全部快捷键已更新并保存。"));
        dialog->close();
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
void Controller::showPanel() {
    if (recorder_.state() != Recorder::Idle) {
        if (recordingWindow_) {
            recordingWindow_->show();
            recordingWindow_->raise();
        }
        return;
    }
    if (state_ != Idle) {
        return;
    }
    if (HWND w = externalForeground()) {
        previousForeground_ = w;
    }
    disableWindowTransitions(reinterpret_cast<HWND>(panel_.winId()));
    panel_.setProperty("growthSource", Appearance::growthSource(sender()));
    panel_.show();
    panel_.raise();
    panel_.activateWindow();
}
void Controller::capture() {
    if (recorder_.state() != Recorder::Idle) {
        recorder_.stop();
        return;
    }
    beginCapture(false);
}
void Controller::selectRecording() {
    if (recorder_.state() != Recorder::Idle) {
        recorder_.stop();
        return;
    }
    if (recordingBackendPath().isEmpty()) {
        setStatus(QStringLiteral("缺少录制组件，请使用完整 Cropo 文件夹。"), true);
        showPanel();
        return;
    }
    beginCapture(true);
}
void Controller::startSelectedRecording() {
    if (state_ != Selecting || !session_ || session_->selection().isEmpty()) {
        return;
    }
    const auto area = session_->selection();
    const auto generation = geometryGeneration_;
    if (area.width() < 2 || area.height() < 2 || area.width() > 7680 || area.height() > 4320) {
        tray_.showMessage(QStringLiteral("调整录制范围"),
                          QStringLiteral("请选择 2×2 至 7680×4320 像素的范围。"),
                          QSystemTrayIcon::Warning);
        return;
    }
    const auto folder =
        QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).filePath("Cropo");
    const auto path = QDir(folder).filePath(
        QStringLiteral("Cropo_%1.mp4")
            .arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz")));
    endCapture();
    state_ = Preparing;
    // Exclude the selection overlay and its disappearance from the first video frame.
    QTimer::singleShot(150, this, [this, area, generation, path] {
        if (quitting_ || state_ != Preparing) {
            return;
        }
        state_ = Idle;
        if (generation != geometryGeneration_) {
            setStatus(QStringLiteral("显示器布局已改变，请重新选择录制范围。"), true);
            return;
        }
        DwmFlush();
        QString error;
        if (!recorder_.start(area, path, &error)) {
            setStatus(error, true);
            showPanel();
            return;
        }
        auto *window = new RecordingWindow(&recorder_);
        recordingWindow_ = window;
        bool outside = false;
        for (auto *screen : QGuiApplication::screens()) {
            auto logical = screen->availableGeometry();
            window->adjustSize();
            QPoint point = logical.topRight() - QPoint(window->width() + 16, -16);
            window->move(point);
            RECT native{};
            GetWindowRect(reinterpret_cast<HWND>(window->winId()), &native);
            if (!area.intersects(QRect(native.left, native.top, native.right - native.left,
                                       native.bottom - native.top))) {
                outside = true;
                break;
            }
        }
        if (outside || window->property("captureExcluded").toBool()) {
            window->show();
            window->raise();
        } else {
            tray_.showMessage(
                QStringLiteral("录屏已开始"),
                QStringLiteral("已隐藏控制条以免进入画面，再按截图快捷键或从托盘停止。"),
                QSystemTrayIcon::Information, 3000);
        }
        setStatus(QStringLiteral("正在录制选定范围，再按截图快捷键停止并保存。"));
    });
}
void Controller::recognizeSelection(bool translate) {
    if (state_ != Selecting || !session_ || session_->selection().isEmpty() || ocrWindow_) {
        return;
    }
    auto *view = session_->activeView();
    if (!view) {
        return;
    }
    session_->inspecting(true);
    auto *window = translate ? new OcrWindow(session_->document(), view)
                             : new OcrWindow(session_->selectedImage(), view, true);
    ocrWindow_ = window;
    window->setWindowModality(Qt::ApplicationModal);
    window->setWindowFlag(Qt::WindowStaysOnTopHint);
    connect(window, &OcrWindow::scanning, session_, &SelectionSession::scanning);
    connect(window, &OcrWindow::succeeded, session_, &SelectionSession::scanSucceeded);
    connect(window, &QObject::destroyed, this, [this, owner = session_] {
        if (state_ == Selecting && owner && owner == session_ && !quitting_) {
            owner->inspecting(false);
        }
    });
    // Keep the selected pixels visible, even on a monitor with a different scale.
    const QRect screen = view->monitor().logical.adjusted(12, 12, -12, -12);
    const QRect area = view->canvas()->geometry().translated(view->mapToGlobal(QPoint())).intersected(screen);
    window->ensurePolished();
    window->layout()->activate();
    window->resize(window->size().boundedTo(screen.size()));
    const int w = window->width(), h = window->height(), gap = 14;
    QPoint pos(area.center().x() - w / 2, area.bottom() + gap);
    if (pos.y() + h > screen.bottom()) {
        if (area.top() - gap - h >= screen.top()) {
            pos.setY(area.top() - gap - h);
        } else {
            const bool left = area.left() - screen.left() > screen.right() - area.right();
            pos = {left ? area.left() - gap - w : area.right() + gap, area.center().y() - h / 2};
        }
    }
    pos.setX(std::clamp(pos.x(), screen.left(), std::max(screen.left(), screen.right() - w + 1)));
    pos.setY(std::clamp(pos.y(), screen.top(), std::max(screen.top(), screen.bottom() - h + 1)));
    window->move(pos);
    window->show();
    window->raise();
    window->activateWindow();
}
void Controller::showEnhancements() {
    if (state_ != Idle || quitting_) {
        return;
    }
    if (preferencesWindow_) {
        preferencesWindow_->setProperty("growthSource", Appearance::growthSource(sender()));
        preferencesWindow_->show();
        preferencesWindow_->raise();
        preferencesWindow_->activateWindow();
        return;
    }
    auto *dialog = new RoundedDialog;
    preferencesWindow_ = dialog;
    dialog->setObjectName("preferences");
    dialog->setProperty("growthSource", Appearance::growthSource(sender()));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Cropo · 截图与录屏"));
    dialog->setFixedWidth(495);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(22, 19, 22, 17);
    layout->setSpacing(12);
    auto *header = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("截图与录屏"));
    title->setProperty("look", "title");
    header->addWidget(title);
    header->addStretch();
    auto *close = new ActionToolButton;
    close->setIcon(Appearance::icon("close"));
    close->setFixedSize(34, 34);
    close->setAccessibleName(QStringLiteral("关闭设置"));
    connect(close, &QToolButton::clicked, dialog, &QDialog::close);
    header->addWidget(close);
    layout->addLayout(header);
    auto *group = new QFrame;
    group->setObjectName("optionsGroup");
    auto *rows = new QVBoxLayout(group);
    rows->setSpacing(0);
    rows->setContentsMargins(17, 6, 13, 6);
    auto row = [rows](QString title, QString description, QString icon, QAction *source = nullptr) {
        auto *line = new QHBoxLayout;
        line->setContentsMargins(0, 10, 0, 10);
        line->setSpacing(12);
        auto *mark = new QLabel;
        mark->setPixmap(Appearance::icon(icon, QColor(Appearance::Design::accent)).pixmap(23, 23));
        line->addWidget(mark);
        auto *copy = new QVBoxLayout;
        copy->setSpacing(4);
        auto *name = new QLabel(title);
        name->setProperty("look", "section");
        copy->addWidget(name);
        auto *hint = new QLabel(description);
        hint->setWordWrap(true);
        hint->setProperty("look", "secondaryText");
        copy->addWidget(hint);
        line->addLayout(copy, 1);
        if (source) {
            auto *toggle = new LiquidSwitch(title);
            toggle->setObjectName(source->objectName());
            toggle->setChecked(source->isChecked());
            toggle->setEnabled(source->isEnabled());
            QObject::connect(toggle, &QCheckBox::toggled, source, &QAction::setChecked);
            QObject::connect(source, &QAction::toggled, toggle, &QCheckBox::setChecked);
            QObject::connect(source, &QAction::enabledChanged, toggle, &QCheckBox::setEnabled);
            line->addWidget(toggle);
        }
        rows->addLayout(line);
    };
    const auto &keys = Shortcuts::instance();
    row(QStringLiteral("自动选区"),
        QStringLiteral("单击选窗口，%1 切换层级，Shift 跳过吸附。").arg(keys.hint("next")),
        "capture", automaticAction_);
    QStringList displays;
    for (const auto &display : hdrCapabilities().outputs) {
        displays.append(display.active ? "HDR" : "SDR");
    }
    row(QStringLiteral("HDR 转 SDR（实验）"),
        QStringLiteral("将画面映射为标准色彩。当前显示器为 %1。")
            .arg(displays.isEmpty() ? QStringLiteral("未知") : displays.join(" / ")),
        "rectangle", hdrAction_);
    row(pinFrameAction_->text(), QStringLiteral("在置顶贴图外侧显示细线和柔和阴影。"),
        "pin", pinFrameAction_);
    row(QStringLiteral("文字识别与翻译"),
        QStringLiteral("按 %1 选择识别语言，点工具栏的翻译图标可原位替换英文。").arg(keys.hint("ocr")), "translate");
    row(QStringLiteral("选区录屏"),
        QStringLiteral("选区后按 %1 开始，按截图快捷键停止。MP4 每秒 30 帧，无音频，最长 4 小时。")
            .arg(keys.hint("confirm")),
        "record");
    layout->addWidget(group);
    auto *access = new QFrame;
    access->setObjectName("optionsGroup");
    auto *preferences = new QVBoxLayout(access);
    preferences->setContentsMargins(16, 12, 16, 8);
    preferences->setSpacing(5);
    const auto slider = [this, preferences](QString key, QString legacy, QString title) {
        auto *control = new LiquidSlider(title);
        control->setObjectName(key);
        control->setValue(level(settings_, key, legacy));
        preferences->addWidget(control);
        // Drag reports can outpace painting by an order of magnitude. Preview
        // the latest value once per frame and persist only the final choice.
        auto *preview = new QTimer(control);
        preview->setTimerType(Qt::PreciseTimer);
        preview->setSingleShot(true);
        connect(preview, &QTimer::timeout, this, [this, key, control] {
            const auto levelFor = [&](QString name, QString old) {
                return .01 * (key == name ? control->value() : level(settings_, name, old));
            };
            Appearance::setOptions({false, false, false, levelFor("glass/motion", "glass/still"),
                                    levelFor("glass/transparency", "glass/solid")});
        });
        const auto commit = [this, key, control, preview] {
            preview->stop();
            settings_.setValue(key, control->value());
            applyLevels(settings_);
        };
        connect(control, &QSlider::valueChanged, this, [control, preview, commit] {
            if (!control->isSliderDown()) commit();
            else if (!preview->isActive()) preview->start(16);
        });
        connect(control, &QSlider::sliderReleased, this, commit);
    };
    slider("glass/motion", "glass/still", QStringLiteral("动效强度"));
    slider("glass/transparency", "glass/solid", QStringLiteral("玻璃透明度"));
    layout->addWidget(access);
    auto *bottom = new QHBoxLayout;
    auto *folder = new ActionButton(QStringLiteral("打开录屏文件夹"));
    folder->setFixedHeight(44);
    connect(folder, &QPushButton::clicked, dialog, [] {
        const auto path = QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation))
                              .filePath("Cropo");
        QDir().mkpath(path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    });
    bottom->addWidget(folder);
    bottom->addStretch();
    auto *done = new ActionButton(QStringLiteral("完成"));
    done->setObjectName("capture");
    done->setFixedSize(92, 44);
    bottom->addWidget(done);
    connect(done, &QPushButton::clicked, dialog, &QDialog::close);
    layout->addLayout(bottom);
    dialog->show();
}
void Controller::beginCapture(bool recording) {
    if (qEnvironmentVariableIsSet("FRAMECAP_TRACE")) {
        qInfo() << "capture entry" << state_ << quitting_ << captureWatcher_.isRunning()
                << geometryGeneration_;
    }
    if (state_ != Idle || quitting_) {
        return;
    }
    // Keep the actual click/hotkey position. The pointer may have crossed a
    // monitor boundary by the time the desktop capture worker returns.
    const QPoint origin = physicalCursor();
    tabs_->select(recording ? LauncherTabs::Record : LauncherTabs::Capture);
    recordingSelection_ = recording;
    if (HWND w = externalForeground()) {
        previousForeground_ = w;
    }
    state_ = Preparing;
    for (auto *pin : pins_.windows()) {
        pin->finishEditing();
    }
    disableWindowTransitions(reinterpret_cast<HWND>(panel_.winId()));
    disableWindowTransitions(reinterpret_cast<HWND>(menu_.winId()));
    panel_.hide();
    if (preferencesWindow_) {
        preferencesWindow_->close();
    }
    historyWindow_.hide();
    menu_.close();
    if (shortcutWindow_) {
        shortcutWindow_->close();
    }
    // Let window dismissal finish before the capture worker flushes DWM.
    QMetaObject::invokeMethod(
        this,
        [this, origin] {
            if (qEnvironmentVariableIsSet("FRAMECAP_TRACE")) {
                qInfo() << "capture queued" << state_ << geometryGeneration_;
            }
            if (state_ != Preparing || quitting_) {
                return;
            }
            QString error;
            auto monitors = enumerateMonitors(&error);
            if (!error.isEmpty()) {
                state_ = Idle;
                setStatus(error, true);
                showPanel();
                return;
            }
            const int generation = geometryGeneration_;
            captureWatcher_.disconnect(this);
            connect(&captureWatcher_, &QFutureWatcher<CaptureFrame>::finished, this,
                    [this, generation, origin] {
                        if (qEnvironmentVariableIsSet("FRAMECAP_TRACE")) {
                            qInfo() << "capture finished" << state_ << generation
                                    << geometryGeneration_;
                        }
                        CaptureFrame frame = captureWatcher_.result();
                        if (quitting_) {
                            return;
                        }
                        if (state_ != Preparing || generation != geometryGeneration_) {
                            state_ = Idle;
                            restoreForeground(previousForeground_);
                            return;
                        }
                        if (!frame.valid()) {
                            state_ = Idle;
                            setStatus(frame.error, true);
                            showPanel();
                            return;
                        }
                        session_ = new SelectionSession(std::move(frame), this);
                        state_ = Selecting;
                        session_->setAutomaticSelection(
                            settings_.value("enhancements/automaticSelection", true).toBool());
                        session_->setRecordingMode(recordingSelection_);
                        connect(session_, &SelectionSession::cancelled, this, [this] {
                            endCapture();
                            setStatus(QStringLiteral("已取消，快捷键随时可用。"));
                        });
                        connect(session_, &SelectionSession::outputRequested, this,
                                &Controller::output);
                        connect(session_, &SelectionSession::pinRequested, this,
                                &Controller::pinSelection);
                        connect(session_, &SelectionSession::ocrRequested, this,
                                [this] { recognizeSelection(false); });
                        connect(session_, &SelectionSession::translationRequested, this,
                                [this] { recognizeSelection(true); });
                        session_->show();
                        // Only the initial freeze plays the reveal. Returning
                        // from a cancelled Save dialog must not replay it.
                        if (session_ && !recordingSelection_) session_->reveal(origin);
                    });
            const bool advanced = settings_.value("enhancements/advancedCapture", false).toBool();
            captureWatcher_.setFuture(QtConcurrent::run([monitors, advanced] {
                auto frame = advanced ? captureAdvancedDesktop(monitors) : captureDesktop(monitors);
                if (frame.valid()) {
                    frame.targets = snapshotWindowTargets(frame.physicalDesktop);
                }
                return frame;
            }));
        },
        Qt::QueuedConnection);
}
void Controller::pinSelection() {
    if (recordingSelection_) {
        startSelectedRecording();
        return;
    }
    if (state_ != Selecting || !session_ || session_->selection().isEmpty()) {
        return;
    }
    QString error;
    if (!pins_.addDocument(session_->document(), session_->selection().topLeft(), &error)) {
        tray_.showMessage(QStringLiteral("贴图失败"), error, QSystemTrayIcon::Warning);
        return;
    }
    endCapture();
    setStatus(QStringLiteral("已贴图 · 拖动移动，滚轮缩放，右键更多操作。"));
}
void Controller::pastePin() {
    if (state_ != Idle || quitting_) {
        return;
    }
    QString error;
    tabs_->select(LauncherTabs::Paste);
    const auto image = clipboardPinImage(&error);
    if (!image.isNull() && pins_.add(image, physicalCursor() + QPoint(16, 16), &error)) {
        panel_.hide();
        if (preferencesWindow_) {
            preferencesWindow_->close();
        }
        menu_.close();
        setStatus(QStringLiteral("已从剪贴板贴图。"));
        return;
    }
    setStatus(error, true);
    tray_.showMessage(QStringLiteral("贴图失败"), error, QSystemTrayIcon::Warning);
}
void Controller::recoverPins() {
    pins_.recoverAll();
    setStatus(QStringLiteral("已关闭所有贴图的鼠标穿透，并移回可见区域。"));
}
void Controller::output(bool save) {
    if (recordingSelection_) {
        startSelectedRecording();
        return;
    }
    if (state_ != Selecting || !session_ || session_->selection().isEmpty() ||
        (saveDialog_ && saveDialog_->isVisible())) {
        return;
    }
    if (!save) {
        QString error;
        if (!copyImage(session_->selectedImage(), &error)) {
            tray_.showMessage(QStringLiteral("复制失败"), error, QSystemTrayIcon::Warning);
            return;
        }
        history_.remember(session_->document());
        endCapture();
        setStatus(QStringLiteral("已复制原始像素到剪贴板。"));
        return;
    }
    session_->hide();
    // Reuse the file model so closing the dialog cannot block the next capture
    // while Qt waits for a directory worker to shut down.
    if (!saveDialog_) {
        configureSaveDialog();
    }
    const QString fallback = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    saveDialog_->setDirectory(settings_.value("lastSaveDirectory", fallback).toString());
    saveDialog_->selectFile(QStringLiteral("截图_%1.png")
                                .arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss")));
    saveDialog_->open();
}
void Controller::configureSaveDialog() {
    saveDialog_ = std::make_unique<QFileDialog>();
    auto *dialog = saveDialog_.get();
    // The file model uses this provider from its gatherer thread. Cached
    // generic icons avoid shell icon lookups blocking dialog teardown.
    static SaveDialogIcons icons;
    dialog->setOptions(QFileDialog::DontUseNativeDialog | QFileDialog::DontUseCustomDirectoryIcons);
    dialog->setIconProvider(&icons);
    dialog->setWindowTitle(QStringLiteral("保存截图"));
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setFileMode(QFileDialog::AnyFile);
    dialog->setNameFilter(QStringLiteral("PNG 图像 (*.png)"));
    dialog->setDefaultSuffix("png");
    dialog->setLabelText(QFileDialog::LookIn, QStringLiteral("位置"));
    dialog->setLabelText(QFileDialog::FileName, QStringLiteral("文件名"));
    dialog->setLabelText(QFileDialog::FileType, QStringLiteral("文件类型"));
    dialog->setLabelText(QFileDialog::Accept, QStringLiteral("保存"));
    dialog->setLabelText(QFileDialog::Reject, QStringLiteral("取消"));
    connect(dialog, &QDialog::rejected, this, [this] {
        if (state_ == Selecting && session_) {
            session_->show();
        }
    });
    connect(dialog, &QFileDialog::fileSelected, this, [this](QString path) {
        if (state_ != Selecting || !session_) {
            return;
        }
        if (!path.endsWith(".png", Qt::CaseInsensitive)) {
            session_->show();
            tray_.showMessage(QStringLiteral("文件名需要以 .png 结尾"),
                              QStringLiteral("选区已保留，请重新选择 PNG 文件名。"),
                              QSystemTrayIcon::Warning);
            return;
        }
        const QImage image = session_->selectedImage();
        state_ = Saving;
        saveWatcher_.disconnect(this);
        connect(&saveWatcher_, &QFutureWatcher<QString>::finished, this, [this, path] {
            const QString error = saveWatcher_.result();
            if (!error.isEmpty() && session_ && !quitting_) {
                state_ = Selecting;
                session_->show();
                tray_.showMessage(QStringLiteral("保存失败"), error, QSystemTrayIcon::Warning);
                return;
            }
            if (error.isEmpty() && session_) {
                history_.remember(session_->document());
            }
            endCapture();
            if (error.isEmpty()) {
                settings_.setValue("lastSaveDirectory", QFileInfo(path).absolutePath());
                settings_.sync();
                setStatus(QStringLiteral("已保存：%1").arg(QFileInfo(path).fileName()));
                tray_.showMessage(QStringLiteral("截图已保存"), path, QSystemTrayIcon::Information,
                                  1800);
            }
        });
        saveWatcher_.setFuture(QtConcurrent::run([image, path] {
            QString error;
            savePngAtomic(image, path, &error);
            return error;
        }));
    });
    Appearance::polish(dialog);
    Appearance::roundWindow(dialog);
}
void Controller::endCapture(bool restore) {
    if (qEnvironmentVariableIsSet("FRAMECAP_TRACE")) {
        qInfo() << "end capture" << state_;
    }
    state_ = Idle;
    recordingSelection_ = false;
    if (ocrWindow_) {
        ocrWindow_->close();
    }
    if (session_) {
        session_->hide();
        session_->deleteLater();
        session_ = nullptr;
    }
    if (saveDialog_ && saveDialog_->isVisible()) {
        saveDialog_->reject();
    }
    if (restore) {
        restoreForeground(previousForeground_);
    }
}
void Controller::monitorChanged() {
    if (qEnvironmentVariableIsSet("FRAMECAP_TRACE")) {
        qInfo() << "monitor changed" << state_ << geometryGeneration_;
    }
    ++geometryGeneration_;
    if (recorder_.state() != Recorder::Idle) {
        recorder_.stop();
        setStatus(QStringLiteral("显示器布局变化，正在停止并保存录屏。"));
    }
    if (state_ == Selecting || state_ == Preparing) {
        // A pending capture keeps ownership of its watcher until it completes.
        if (captureWatcher_.isRunning()) {
            setStatus(QStringLiteral("显示器布局变化，截图已取消。"));
            return;
        }
        endCapture();
        setStatus(QStringLiteral("显示器布局变化，截图已取消，请重新截图。"));
    }
}
void Controller::quit() {
    if (recorder_.state() != Recorder::Idle) {
        quitAfterRecording_ = true;
        recorder_.stop();
        return;
    }
    quitting_ = true;
    tray_.hide();
    endCapture(false);
    panel_.hide();
    if (preferencesWindow_) {
        preferencesWindow_->close();
    }
    if (shortcutWindow_) {
        shortcutWindow_->close();
    }
    historyWindow_.hide();
    pinSaveTimer_.stop();
    for (auto *pin : pins_.windows()) {
        pin->finishEditing();
    }
    persistPins();
    if (!history_.flush()) {
        RoundedDialog warning;
        warning.setFixedWidth(360);
        warning.setWindowTitle(QStringLiteral("历史尚未保存"));
        auto *layout = new QVBoxLayout(&warning);
        layout->setContentsMargins(20, 18, 20, 18);
        layout->setSpacing(12);
        auto *message = new QLabel(
            QStringLiteral("历史保存未完成。上一次完整快照仍保留，当前未保存的修改可能丢失。"));
        message->setWordWrap(true);
        layout->addWidget(message);
        auto *buttons = new QHBoxLayout;
        auto *keep = new ActionButton(QStringLiteral("返回并保留贴图"));
        auto *leave = new ActionButton(QStringLiteral("仍然退出"));
        keep->setObjectName("capture");
        keep->setFixedHeight(36);
        leave->setFixedHeight(36);
        buttons->addWidget(keep);
        buttons->addWidget(leave);
        layout->addLayout(buttons);
        connect(keep, &QPushButton::clicked, &warning, &QDialog::reject);
        connect(leave, &QPushButton::clicked, &warning, &QDialog::accept);
        if (warning.exec() != QDialog::Accepted) {
            quitting_ = false;
            tray_.show();
            setStatus(QStringLiteral("历史尚未保存，贴图已保留。请重试保存。"), true);
            showHistory();
            return;
        }
    }
    pins_.closeAll();
    // These jobs are bounded by one desktop capture or PNG write; do not destroy live watchers.
    captureWatcher_.waitForFinished();
    saveWatcher_.waitForFinished();
    QCoreApplication::quit();
}
