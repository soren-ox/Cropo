#include "controller.h"
#include "shortcuts.h"
#include <QtTest>
#include <QTemporaryDir>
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
    void shortcutSettingsRebindTwiceAndShowEvidence() {
        QTemporaryDir d;
        const auto path = d.filePath("settings.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            s.setValue("hotkey", "Ctrl+Shift+F23");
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
