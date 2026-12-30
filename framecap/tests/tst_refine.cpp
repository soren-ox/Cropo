#include "controller.h"
#include "shortcuts.h"
#include <QtTest>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QPlainTextEdit>
#include <QDir>
#include <dwmapi.h>
#include <limits>

class RefineTests : public QObject {
    Q_OBJECT
    QMap<QString, QKeySequence> defaults() {
        QMap<QString, QKeySequence> keys;
        for (const auto &a : Shortcuts::actions()) {
            keys[a.id] = QKeySequence(a.fallback);
        }
        return keys;
    }
    QImage source() {
        QImage image(240, 180, QImage::Format_ARGB32);
        image.fill(QColor("#ed7a35"));
        image.setPixelColor(0, 0, Qt::transparent);
        return image;
    }
  private slots:
    void cleanup() {
        QTemporaryDir d;
        QSettings s(d.filePath("keys.ini"), QSettings::IniFormat);
        Shortcuts::instance().load(s);
        Appearance::setOptions({});
    }
    void allActionsRebindPersistAndRejectConflicts() {
        QTemporaryDir d;
        QSettings settings(d.filePath("settings.ini"), QSettings::IniFormat);
        auto keys = defaults();
        QString error;
        QVERIFY2(Shortcuts::instance().validate(keys, &error), qPrintable(error));
        keys["rectangle"] = QKeySequence("Ctrl+Alt+R");
        keys["cancel"] = QKeySequence("F8");
        QVERIFY(Shortcuts::instance().validate(keys, &error));
        Shortcuts::instance().apply(keys, settings);
        Shortcuts::instance().load(settings);
        for (const auto &a : Shortcuts::actions()) {
            if (a.id != "capture") {
                QCOMPARE(Shortcuts::instance().key(a.id), keys[a.id]);
            }
        }
        QKeyEvent old(QEvent::KeyPress, Qt::Key_R, Qt::NoModifier),
            now(QEvent::KeyPress, Qt::Key_R, Qt::ControlModifier | Qt::AltModifier);
        QVERIFY(!Shortcuts::instance().matches("rectangle", &old));
        QVERIFY(Shortcuts::instance().matches("rectangle", &now));
        keys["ellipse"] = keys["rectangle"];
        QVERIFY(!Shortcuts::instance().validate(keys, &error));
        QVERIFY(error.contains(QStringLiteral("冲突")));
        keys["ellipse"] = QKeySequence();
        QVERIFY(!Shortcuts::instance().validate(keys, &error));
    }
    void openToolbarAndCanvasUseNewKeysImmediately() {
        QTemporaryDir d;
        QSettings settings(d.filePath("settings.ini"), QSettings::IniFormat);
        AnnotationCanvas canvas;
        canvas.setDocument(std::make_shared<AnnotationDocument>(source()));
        EditorBar bar(&canvas);
        bar.resize(bar.sizeHint());
        auto *tool = bar.findChild<QToolButton *>("rectangle");
        QVERIFY(tool);
        auto keys = defaults();
        keys["rectangle"] = QKeySequence("F6");
        Shortcuts::instance().apply(keys, settings);
        QVERIFY(tool->toolTip().contains("F6"));
        QVERIFY(!tool->toolTip().endsWith(" R"));
        QKeyEvent previous(QEvent::KeyPress, Qt::Key_R, Qt::NoModifier),
            current(QEvent::KeyPress, Qt::Key_F6, Qt::NoModifier);
        QVERIFY(!canvas.handleKey(&previous));
        QVERIFY(canvas.handleKey(&current));
        QCOMPARE(canvas.tool(), MarkTool::Rectangle);
        keys["rectangle"] = QKeySequence("F7");
        Shortcuts::instance().apply(keys, settings);
        QVERIFY(!canvas.handleKey(&current));
        QVERIFY(tool->toolTip().contains("F7"));
    }
    void opacityPreservesGeometryDocumentAndFractionalWheel() {
        Appearance::setOptions({true, false, false});
        PinWindow pin(source());
        QString error;
        QVERIFY(pin.open({150, 150}, &error));
        const auto geometry = pin.physicalGeometry();
        const auto pixels = pin.document()->render();
        QSignalSpy changes(&pin, &PinWindow::changed);
        pin.adjustOpacity(-0.1);
        QCOMPARE(pin.opacity(), 1.0);
        pin.adjustOpacity(-0.1);
        QVERIFY(qAbs(pin.opacity() - 0.99) < 0.00001);
        for (int i = 0; i < 4; ++i) {
            pin.adjustOpacity(-0.2);
        }
        QVERIFY(qAbs(pin.opacity() - 0.95) < 0.00001);
        QCOMPARE(pin.physicalGeometry(), geometry);
        QCOMPARE(pin.zoom(), 1.0);
        QCOMPARE(pin.document()->render(), pixels);
        QCOMPARE(pin.original(), source());
        QVERIFY(changes.count() > 0);
        QVERIFY(pin.setOpacity(0, &error));
        QCOMPARE(pin.opacity(), 0.1);
        pin.adjustOpacity(-100);
        QCOMPARE(pin.opacity(), 0.1);
        pin.adjustOpacity(1);
        QVERIFY(qAbs(pin.opacity() - 0.15) < 0.00001);
        pin.adjustOpacity(100);
        QCOMPARE(pin.opacity(), 1.0);
        QVERIFY(!pin.setOpacity(std::numeric_limits<double>::quiet_NaN(), &error));
        QCOMPARE(pin.opacity(), 1.0);
        QWidget *hint = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == "pinOpacityHint") {
                hint = w;
            }
        }
        QVERIFY(hint);
        QVERIFY(hint->isVisible());
        QCOMPARE(hint->findChild<QLabel *>("opacityPercent")->text(),
                 QStringLiteral("不透明度  100%"));
        const auto style = GetWindowLongPtrW(reinterpret_cast<HWND>(hint->winId()), GWL_EXSTYLE);
        QVERIFY(style & WS_EX_TRANSPARENT);
        QVERIFY(style & WS_EX_NOACTIVATE);
        QTRY_VERIFY_WITH_TIMEOUT(!hint->isVisible(), 1500);
    }
    void nativeLayerActuallyBlendsAndHudClosesCleanly() {
        Appearance::setOptions({true, false, false});
        QWidget backdrop(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        backdrop.setAttribute(Qt::WA_ShowWithoutActivating);
        backdrop.setStyleSheet("background:#244766;");
        backdrop.setGeometry(100, 100, 500, 400);
        backdrop.show();
        QVERIFY(QTest::qWaitForWindowExposed(&backdrop));
        RECT r{};
        GetWindowRect(reinterpret_cast<HWND>(backdrop.winId()), &r);
        PinWindow pin(source());
        QString error;
        QVERIFY(pin.open({r.left + 50, r.top + 50}, &error));
        QTest::qWait(80);
        DwmFlush();
        const auto monitors = enumerateMonitors(nullptr);
        const auto area = pin.physicalGeometry();
        const auto full = cropFrame(captureDesktop(monitors), area);
        QVERIFY(pin.setOpacity(0.5, &error));
        QTest::qWait(40);
        DwmFlush();
        const auto half = cropFrame(captureDesktop(monitors), area);
        const QPoint probe(50, 50);
        const QColor base("#244766");
        const auto a = full.pixelColor(probe), b = half.pixelColor(probe);
        QVERIFY(qAbs(b.red() - (a.red() + base.red()) / 2) <= 3);
        QVERIFY(qAbs(b.blue() - (a.blue() + base.blue()) / 2) <= 3);
        QCOMPARE(pin.document()->render().convertToFormat(QImage::Format_ARGB32), source());
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QVERIFY(half.save(folder + "/pin-half-opacity.png"));
        }
    }
    void nativeWheelAndRebindingDispatchWithoutPhysicalInput() {
        struct KeyStateGuard {
            BYTE before[256]{};
            KeyStateGuard() {
                GetKeyboardState(before);
                BYTE local[256];
                std::copy(std::begin(before), std::end(before), std::begin(local));
                for (int k : {VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_SHIFT, VK_LSHIFT, VK_RSHIFT,
                              VK_MENU, VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN}) {
                    local[k] = 0;
                }
                SetKeyboardState(local);
            }
            ~KeyStateGuard() {
                SetKeyboardState(before);
            }
        } guard;
        QTemporaryDir d;
        QSettings settings(d.filePath("settings.ini"), QSettings::IniFormat);
        auto keys = defaults();
        keys["top"] = QKeySequence("F8");
        Shortcuts::instance().apply(keys, settings);
        PinWindow pin(source());
        QString error;
        QVERIFY(pin.open({150, 150}, &error));
        SendMessageW(pin.handle(), WM_KEYDOWN, VK_F8, 0);
        QVERIFY(!pin.topmost());
        keys["top"] = QKeySequence("F9");
        Shortcuts::instance().apply(keys, settings);
        SendMessageW(pin.handle(), WM_KEYDOWN, VK_F8, 0);
        QVERIFY(!pin.topmost());
        SendMessageW(pin.handle(), WM_KEYDOWN, VK_F9, 0);
        QVERIFY(pin.topmost());
        BYTE before[256]{};
        QVERIFY(GetKeyboardState(before));
        BYTE local[256];
        std::copy(std::begin(before), std::end(before), std::begin(local));
        local[VK_MENU] |= 0x80;
        QVERIFY(SetKeyboardState(local)); // Only this test thread's key state, no SendInput.
        SendMessageW(pin.handle(), WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(short(-120))),
                     MAKELPARAM(200, 200));
        QVERIFY(SetKeyboardState(before));
        QVERIFY(qAbs(pin.opacity() - 0.95) < 0.00001);
        QCOMPARE(pin.zoom(), 1.0);
        local[VK_MENU] &= 0x7f;
        QVERIFY(SetKeyboardState(local));
        SendMessageW(pin.handle(), WM_MOUSEWHEEL, MAKEWPARAM(0, 120), MAKELPARAM(200, 200));
        QVERIFY(SetKeyboardState(before));
        QVERIFY(qAbs(pin.zoom() - 1.1) < 0.00001);
        QVERIFY(qAbs(pin.opacity() - 0.95) < 0.00001);
        pin.finishEditing();
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == "pinOpacityHint") {
                QVERIFY(!w->isVisible());
            }
        }
    }
    void opacityHistoryRoundTripAndOldDefault() {
        QTemporaryDir d;
        QString id;
        {
            HistoryStore store(d.path());
            QTRY_VERIFY(store.ready());
            id = store.remember(std::make_shared<AnnotationDocument>(source()));
            store.setPins({{id, {10, 20}, 0.75, true, 0.35}});
            QVERIFY(store.flush());
        }
        {
            HistoryStore store(d.path());
            QTRY_VERIFY(store.ready());
            QCOMPARE(store.index().pins.first().opacity, 0.35);
        }
        QFile file(d.filePath("state.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto raw = file.readAll();
        file.close();
        QVERIFY(raw.contains("\"opacity\":0.35"));
        raw.replace("\"opacity\":0.35,", "");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(raw);
        file.close();
        HistoryStore old(d.path());
        QTRY_VERIFY(old.ready());
        QVERIFY(!old.readOnly());
        QCOMPARE(old.index().pins.first().opacity, 1.0);
    }
    void historyShortcutMigrationAndDisable() {
        QTemporaryDir dir;
        QSettings settings(dir.filePath("settings.ini"), QSettings::IniFormat);
        auto &shortcuts = Shortcuts::instance();
        shortcuts.load(settings);
        QCOMPARE(shortcuts.key("history"), QKeySequence("Ctrl+Shift+H"));
        QString error, bad;
        QVERIFY(!shortcuts.validate({{"history", shortcuts.key("capture")}}, &error, &bad));
        QCOMPARE(bad, QString("history"));
        settings.setValue("hotkey", "Ctrl+Shift+H");
        shortcuts.load(settings);
        QCOMPARE(shortcuts.key("capture"), QKeySequence("Ctrl+Shift+H"));
        QVERIFY(shortcuts.key("history").isEmpty());
        QVERIFY(shortcuts.validate({}, &error));
        settings.setValue("hotkey", "F1");
        settings.setValue("shortcuts/left", "H");
        shortcuts.load(settings);
        QVERIFY(shortcuts.key("history").isEmpty());
        QCOMPARE(shortcuts.key("left"), QKeySequence("H"));
        settings.remove("shortcuts/left");
        settings.setValue("shortcuts/history", "");
        shortcuts.load(settings);
        QVERIFY(shortcuts.key("history").isEmpty());
        QCOMPARE(shortcuts.key("capture"), QKeySequence("F1"));
        QVERIFY(shortcuts.validate({}, &error));
    }
    void launcherThemeRoundTrip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("settings.ini");
        QSettings settings(path, QSettings::IniFormat);
        settings.setValue("hotkey", "Ctrl+Shift+F23");
        settings.setValue("shortcuts/history", "Ctrl+Shift+F22");
        settings.setValue("glass/motion", 0);
        settings.setValue("glass/transparency", 88);
        settings.sync();

        const auto previousMode = qApp->property("fixtureWithoutDesktop");
        const auto previousImage = qApp->property("fixtureBackdrop");
        const auto restore = qScopeGuard([&] {
            qApp->setProperty("fixtureBackdrop", previousImage);
            qApp->setProperty("fixtureWithoutDesktop", previousMode);
        });
        QImage blue(620, 430, QImage::Format_RGB32);
        blue.fill(QColor("#5096e0"));
        qApp->setProperty("fixtureWithoutDesktop", true);
        qApp->setProperty("fixtureBackdrop", blue);

        // A new controller must pick up the dark choice from the first run.
        // Keep the backdrop identical so invalidating only on a source change fails.
        for (bool startsDark : {false, true}) {
            Controller controller(path);
            QWidget *panel = nullptr, *history = nullptr;
            for (auto *w : QApplication::topLevelWidgets()) {
                if (w->objectName() == "alpinePanel") panel = w;
                if (w->objectName() == "historyWindow") history = w;
            }
            QVERIFY(panel && history);
            panel->setAttribute(Qt::WA_DontShowOnScreen);
            history->setAttribute(Qt::WA_DontShowOnScreen);
            panel->show();
            auto *toggle = panel->findChild<QToolButton *>("togglePanelTheme");
            auto *tabs = panel->findChild<QWidget *>("launcherTabs");
            QVERIFY(toggle && toggle->isVisible() && toggle->isEnabled() && tabs);
            auto *open = tabs->findChild<QPushButton *>("panelHistory");
            QVERIFY(open && open->isEnabled());
            const auto tabRect = tabs->geometry();
            const auto matches = [panel](bool dark) {
                panel->grab(); // Paint the hidden widget tree synchronously.
                const auto plate = panel->property("liquidPlate").value<QImage>();
                if (plate.isNull() || panel->property("smokedGlass").toBool() != dark) return false;
                const auto c = plate.pixelColor(plate.rect().center());
                if (Appearance::options().transparency > 0 && c.blue() <= c.red() + 20)
                    return false;
                return c.alpha() > 200 && (dark ? c.lightness() < 115 : c.lightness() > 145);
            };
            QTRY_VERIFY_WITH_TIMEOUT(matches(startsDark), 1000);
            toggle->click();
            QTRY_VERIFY_WITH_TIMEOUT(matches(!startsDark), 1000);
            if (!startsDark) {
                toggle->click();
                QTRY_VERIFY_WITH_TIMEOUT(matches(false), 1000);
                toggle->click();
                QTRY_VERIFY_WITH_TIMEOUT(matches(true), 1000);
            }
            settings.sync();
            QCOMPARE(settings.value("glass/darkPanel").toBool(), !startsDark);
            panel->hide();
            panel->show();
            QTRY_VERIFY_WITH_TIMEOUT(matches(!startsDark), 1000);
            QCOMPARE(tabs->geometry(), tabRect);
            for (const auto *id : {"capture", "recordRegion", "pastePin", "panelHistory"}) {
                auto *button = tabs->findChild<QPushButton *>(id);
                QVERIFY(button && button->isVisible() && button->isEnabled());
            }
            QVERIFY(!history->isVisible());
            open->click();
            QTRY_VERIFY(history->isVisible());
            history->hide();
            panel->hide();
            QCOMPARE(settings.value("hotkey").toString(), QString("Ctrl+Shift+F23"));
            QCOMPARE(settings.value("shortcuts/history").toString(), QString("Ctrl+Shift+F22"));
            QCOMPARE(settings.value("glass/transparency").toInt(), 88);
            QCOMPARE(settings.value("glass/motion").toInt(), 0);
        }
    }
    void quickCaptureEditorSuspendsBothKeysAndPreservesDraft() {
        QTemporaryDir dir;
        const auto path = dir.filePath("settings.ini");
        QSettings settings(path, QSettings::IniFormat);
        settings.setValue("hotkey", "Ctrl+Shift+F23");
        settings.setValue("shortcuts/history", "Ctrl+Shift+F22");
        settings.sync();
        Controller controller(path);
        QWidget *panel = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == "alpinePanel") {
                panel = widget;
                break;
            }
        }
        QVERIFY(panel);
        auto *field = panel->findChild<QKeySequenceEdit *>();
        auto *apply = panel->findChild<QPushButton *>("applyCaptureKey");
        auto *other = panel->findChild<QPushButton *>("customizeShortcuts");
        QVERIFY(field && apply && other);
        auto available = [](UINT vk) {
            if (!RegisterHotKey(nullptr, 0x6a10, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, vk)) {
                return false;
            }
            UnregisterHotKey(nullptr, 0x6a10);
            return true;
        };
        // Simulate activation inside Qt without taking desktop focus.
        panel->setAttribute(Qt::WA_DontShowOnScreen);
        auto activate = [](QWidget *target) {
            QT_WARNING_PUSH
            QT_WARNING_DISABLE_DEPRECATED
            QApplication::setActiveWindow(target);
            QT_WARNING_POP
        };
        auto focusEditor = [&] {
            panel->show();
            activate(panel);
            field->setFocus(Qt::MouseFocusReason);
        };
        QVERIFY(!available(VK_F22) && !available(VK_F23));
        focusEditor();
        QVERIFY(field->hasFocus());
        QVERIFY(available(VK_F22) && available(VK_F23));
        QTest::keyClick(field, Qt::Key_F22, Qt::ControlModifier | Qt::ShiftModifier);
        other->setFocus(Qt::TabFocusReason);
        QVERIFY(!available(VK_F22) && !available(VK_F23));
        QCOMPARE(field->keySequence(), QKeySequence("Ctrl+Shift+F22"));
        QVERIFY(apply->isVisible());
        apply->click();
        QCOMPARE(field->keySequence(), QKeySequence("Ctrl+Shift+F23"));
        QCOMPARE(settings.value("hotkey").toString(), QString("Ctrl+Shift+F23"));
        focusEditor();
        field->setKeySequence(QKeySequence("Ctrl+Shift+F21"));
        activate(nullptr);
        QVERIFY(!available(VK_F22) && !available(VK_F23));
        QCOMPARE(field->keySequence(), QKeySequence("Ctrl+Shift+F21"));
        focusEditor();
        QVERIFY(available(VK_F22) && available(VK_F23));
        panel->hide();
        QVERIFY(!available(VK_F22) && !available(VK_F23));
        focusEditor();
        QCOMPARE(field->keySequence(), QKeySequence("Ctrl+Shift+F21"));
        apply->click();
        QVERIFY(available(VK_F23) && !available(VK_F22) && !available(VK_F21));
        QCOMPARE(settings.value("hotkey").toString(), QString("Ctrl+Shift+F21"));
        focusEditor();
        QVERIFY(available(VK_F22) && available(VK_F21));
        delete field;
        QVERIFY(!available(VK_F22) && !available(VK_F21));
    }
    void historyHotkeyDispatchAndRollback() {
        QTemporaryDir dir;
        const auto path = dir.filePath("settings.ini");
        QSettings settings(path, QSettings::IniFormat);
        settings.setValue("hotkey", "Ctrl+Shift+F23");
        settings.setValue("shortcuts/history", "Ctrl+Shift+F22");
        settings.sync();
        Controller controller(path);
        auto window = [](const QString &id) -> QWidget * {
            for (auto *widget : QApplication::topLevelWidgets()) {
                if (widget->objectName() == id) {
                    return widget;
                }
            }
            return nullptr;
        };
        auto available = [](UINT vk) {
            if (!RegisterHotKey(nullptr, 0x6a10, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, vk)) {
                return false;
            }
            UnregisterHotKey(nullptr, 0x6a10);
            return true;
        };
        auto *panel = window("alpinePanel");
        auto *history = window("historyWindow");
        auto *menu = window("trayMenu");
        QVERIFY(panel && history && menu);
        auto *open = panel->findChild<QPushButton *>("customizeShortcuts");
        auto *tab = panel->findChild<QWidget *>("panelHistory");
        auto *action = menu->findChild<QAction *>("showHistory");
        QVERIFY(open && tab && action);
        QVERIFY(!available(VK_F22) && !available(VK_F23));
        QVERIFY(tab->toolTip().contains("F22") && action->text().contains("F22"));
        // Exercise the Windows event dispatcher on this thread only, without SendInput.
        QVERIFY(!history->isVisible());
        QVERIFY(PostThreadMessageW(GetCurrentThreadId(), WM_HOTKEY,
                                   WPARAM(HotkeyService::Slot::History),
                                   MAKELPARAM(MOD_CONTROL | MOD_SHIFT, VK_F22)));
        QTRY_VERIFY(history->isVisible());
        QVERIFY(!controller.findChild<SelectionSession *>());
        history->hide();
        open->click();
        auto *dialog = window("shortcutSettings");
        QVERIFY(dialog);
        QVERIFY(available(VK_F22) && available(VK_F23));
        auto *field = dialog->findChild<QKeySequenceEdit *>("binding_history");
        auto *apply = dialog->findChild<QPushButton *>("capture");
        QVERIFY(field && field->isClearButtonEnabled() && apply);
        QVERIFY(RegisterHotKey(nullptr, 0x6a11, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F21));
        const auto release = qScopeGuard([] { UnregisterHotKey(nullptr, 0x6a11); });
        field->setKeySequence(QKeySequence("Ctrl+Shift+F21"));
        apply->click();
        QVERIFY(dialog->isVisible());
        QVERIFY(available(VK_F23));
        QCOMPARE(settings.value("shortcuts/history").toString(), QString("Ctrl+Shift+F22"));
        dialog->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!available(VK_F22) && !available(VK_F23));
        open->click();
        dialog = window("shortcutSettings");
        QVERIFY(dialog);
        dialog->findChild<QKeySequenceEdit *>("binding_history")
            ->setKeySequence(QKeySequence("Ctrl+Shift+F20"));
        dialog->findChild<QPushButton *>("capture")->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(available(VK_F22) && !available(VK_F20) && !available(VK_F23));
        QCOMPARE(settings.value("shortcuts/history").toString(), QString("Ctrl+Shift+F20"));
        QVERIFY(tab->toolTip().contains("F20") && action->text().contains("F20"));
        open->click();
        dialog = window("shortcutSettings");
        QVERIFY(dialog);
        dialog->findChild<QKeySequenceEdit *>("binding_history")->clear();
        dialog->findChild<QPushButton *>("capture")->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(available(VK_F20) && !available(VK_F23));
        QVERIFY(settings.value("shortcuts/history").toString().isEmpty());
        QVERIFY(!tab->toolTip().contains("F20") && !action->text().contains("F20"));
    }
    void shortcutSettingsRebindTwiceAndShowEvidence() {
        QTemporaryDir d;
        const auto path = d.filePath("settings.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            s.setValue("hotkey", "Ctrl+Shift+F23");
            s.setValue("shortcuts/history", "Ctrl+Shift+F22");
        }
        Controller controller(path);
        QWidget *panel = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->windowTitle() == "Cropo") {
                panel = w;
            }
        }
        QVERIFY(panel);
        auto *open = panel->findChild<QPushButton *>("customizeShortcuts");
        QVERIFY(open);
        open->click();
        RoundedDialog *dialog = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == "shortcutSettings") {
                dialog = qobject_cast<RoundedDialog *>(w);
            }
        }
        QVERIFY(dialog);
        const bool released =
            RegisterHotKey(nullptr, 0x6a10, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F23);
        if (released) {
            UnregisterHotKey(nullptr, 0x6a10);
        }
        QVERIFY2(released, "Key editor must be able to receive the current global shortcut");
        auto *field = dialog->findChild<QKeySequenceEdit *>("binding_rectangle");
        QVERIFY(field);
        QCOMPARE(dialog->findChildren<QKeySequenceEdit *>().size(), Shortcuts::actions().size());
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QVERIFY(dialog->grab().save(folder + "/shortcut-settings.png"));
        }
        field->setKeySequence(QKeySequence("F6"));
        dialog->findChild<QPushButton *>("capture")->click();
        QCOMPARE(Shortcuts::instance().key("rectangle"), QKeySequence("F6"));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        const bool unexpectedlyFree =
            RegisterHotKey(nullptr, 0x6a10, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F23);
        if (unexpectedlyFree) {
            UnregisterHotKey(nullptr, 0x6a10);
        }
        QVERIFY2(!unexpectedlyFree, "Global shortcut must resume after the editor closes");
        open->click();
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == "shortcutSettings") {
                dialog = qobject_cast<RoundedDialog *>(w);
            }
        }
        dialog->findChild<QKeySequenceEdit *>("binding_rectangle")
            ->setKeySequence(QKeySequence("F7"));
        dialog->findChild<QPushButton *>("capture")->click();
        QCOMPARE(Shortcuts::instance().key("rectangle"), QKeySequence("F7"));
        QSettings saved(path, QSettings::IniFormat);
        QCOMPARE(saved.value("shortcuts/rectangle").toString(), QString("F7"));
    }
};
int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setStyle("Fusion");
    RefineTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_refine.moc"
