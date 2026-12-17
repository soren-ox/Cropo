#include "core.h"
#include "selection.h"
#include "controller.h"
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QKeyEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <future>
#include <thread>

class StageATests : public QObject {
    Q_OBJECT
  private:
    static UINT sendShortcut(const NativeHotkey &key) {
        QList<INPUT> input;
        const auto add = [&](WORD vk, bool up) {
            INPUT event{};
            event.type = INPUT_KEYBOARD;
            event.ki.wVk = vk;
            event.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
            input.append(event);
        };
        if (key.modifiers & MOD_CONTROL) {
            add(VK_CONTROL, false);
        }
        if (key.modifiers & MOD_SHIFT) {
            add(VK_SHIFT, false);
        }
        add(WORD(key.key), false);
        add(WORD(key.key), true);
        if (key.modifiers & MOD_SHIFT) {
            add(VK_SHIFT, true);
        }
        if (key.modifiers & MOD_CONTROL) {
            add(VK_CONTROL, true);
        }
        return SendInput(UINT(input.size()), input.data(), sizeof(INPUT));
    }
    static CaptureFrame fixture() {
        CaptureFrame frame;
        frame.physicalDesktop = {-80, -60, 320, 240};
        frame.pixels = QImage(320, 240, QImage::Format_RGB32);
        for (int y = 0; y < 240; ++y) {
            for (int x = 0; x < 320; ++x) {
                frame.pixels.setPixel(x, y, qRgb(x % 256, y % 256, (x + y) % 256));
            }
        }
        return frame;
    }
  private slots:
    void geometry_data() {
        QTest::addColumn<QPoint>("a");
        QTest::addColumn<QPoint>("b");
        QTest::addColumn<QRect>("expected");
        QTest::newRow("forward") << QPoint(20, 30) << QPoint(620, 430) << QRect(20, 30, 600, 400);
        QTest::newRow("reverse") << QPoint(620, 430) << QPoint(20, 30) << QRect(20, 30, 600, 400);
        QTest::newRow("negative-monitor")
            << QPoint(-1700, -400) << QPoint(-1100, 0) << QRect(-1700, -400, 600, 400);
        QTest::newRow("one-pixel") << QPoint(0, 0) << QPoint(1, 1) << QRect(0, 0, 1, 1);
        QTest::newRow("clip-bounds")
            << QPoint(-3000, -2000) << QPoint(9000, 9000) << QRect(-1920, -1080, 4480, 2520);
        QTest::newRow("no-drag") << QPoint(25, 25) << QPoint(25, 25) << QRect(25, 25, 0, 0);
    }
    void geometry() {
        QFETCH(QPoint, a);
        QFETCH(QPoint, b);
        QFETCH(QRect, expected);
        QCOMPARE(selectionBetween(a, b, {-1920, -1080, 4480, 2520}), expected);
    }
    void movementClampsWithoutResizing() {
        const QRect bounds(-1920, -1080, 4480, 2520), original(-1500, -500, 600, 400);
        auto moved = moveWithin(original, {-9999, 9999}, bounds);
        QCOMPARE(moved, QRect(-1920, 1040, 600, 400));
        for (int i = 0; i < 500; ++i) {
            moved = moveWithin(moved, {1, -1}, bounds);
            moved = moveWithin(moved, {-1, 1}, bounds);
        }
        QCOMPARE(moved.size(), original.size());
    }
    void monitorMapping_data() {
        QTest::addColumn<QRect>("physical");
        QTest::addColumn<QSizeF>("logicalSize");
        QTest::addColumn<QPoint>("pixel");
        QTest::addColumn<QPointF>("local");
        QTest::newRow("125-percent-left") << QRect(-1920, 0, 1920, 1080) << QSizeF(1536, 864)
                                          << QPoint(-960, 540) << QPointF(768, 432);
        QTest::newRow("200-percent-above") << QRect(0, -2160, 3840, 2160) << QSizeF(1920, 1080)
                                           << QPoint(1920, -1080) << QPointF(960, 540);
        QTest::newRow("portrait") << QRect(2560, 0, 1080, 1920) << QSizeF(720, 1280)
                                  << QPoint(3100, 960) << QPointF(360, 640);
    }
    void monitorMapping() {
        QFETCH(QRect, physical);
        QFETCH(QSizeF, logicalSize);
        QFETCH(QPoint, pixel);
        QFETCH(QPointF, local);
        MonitorInfo m;
        m.physical = physical;
        QCOMPARE(physicalToLocal(pixel, m, logicalSize), local);
        QCOMPARE(localToPhysical(local, m, logicalSize), pixel);
    }
    void pixelCropAcrossNegativeOrigin() {
        const auto f = fixture();
        const auto out = cropFrame(f, {-30, -20, 100, 80});
        QCOMPARE(out.size(), QSize(100, 80));
        QCOMPARE(out.devicePixelRatio(), 1.0);
        for (int y = 0; y < 80; ++y) {
            for (int x = 0; x < 100; ++x) {
                QCOMPARE(out.pixel(x, y), f.pixels.pixel(50 + x, 40 + y));
            }
        }
        QCOMPARE(cropFrame(f, {-90, -70, 20, 20}).size(), QSize(10, 10));
        QVERIFY(cropFrame(f, {400, 400, 5, 5}).isNull());
    }
    void pngRoundtripAndWriteFailure() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto image = cropFrame(fixture(), {-30, -20, 100, 80});
        const auto path = dir.filePath(QStringLiteral("像素测试.png"));
        QString error;
        QVERIFY2(savePngAtomic(image, path, &error), qPrintable(error));
        const QImage loaded(path);
        QCOMPARE(loaded.size(), image.size());
        QCOMPARE(loaded.convertToFormat(QImage::Format_RGB32), image);
        QVERIFY(!savePngAtomic(image, dir.filePath("missing/image.png"), &error));
        QVERIFY(!error.isEmpty());
        const auto original = QFileInfo(path).size();
        QVERIFY(!savePngAtomic({}, path, &error));
        QCOMPARE(QFileInfo(path).size(), original);
    }
    void clipboardPreservesExactPixels() {
        auto *old = new QMimeData;
        const auto *current = QApplication::clipboard()->mimeData();
        if (current) {
            for (const auto &format : current->formats()) {
                old->setData(format, current->data(format));
            }
        }
        const auto image = cropFrame(fixture(), {-30, -20, 100, 80});
        QString error;
        const bool copied = copyImage(image, &error);
        const auto clipboard =
            QApplication::clipboard()->image().convertToFormat(QImage::Format_RGB32);
        const bool png = QApplication::clipboard()->mimeData()->hasFormat("image/png");
        QApplication::clipboard()->setMimeData(old);
        QVERIFY2(copied, qPrintable(error));
        QCOMPARE(clipboard, image);
        QVERIFY(png);
    }
    void shortcutValidation() {
        NativeHotkey key;
        QString error;
        QVERIFY(decodeHotkey(QKeySequence("Ctrl+Shift+A"), &key, &error));
        QCOMPARE(key.key, UINT('A'));
        QCOMPARE(key.modifiers, UINT(MOD_CONTROL | MOD_SHIFT));
        QVERIFY(decodeHotkey(QKeySequence("F6"), &key, &error));
        QCOMPARE(key.key, UINT(VK_F6));
        QVERIFY(!decodeHotkey(QKeySequence("A"), &key, &error));
        QVERIFY(!decodeHotkey(QKeySequence("Ctrl+K, Ctrl+C"), &key, &error));
        QVERIFY(!decodeHotkey(QKeySequence(), &key, &error));
    }
    void occupiedShortcutKeepsPreviousRegistration() {
        std::promise<bool> ready;
        std::promise<void> stop;
        auto stopFuture = stop.get_future();
        std::thread blocker([&] {
            const bool ok =
                RegisterHotKey(nullptr, 0x5F99, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F23);
            ready.set_value(ok);
            stopFuture.wait();
            if (ok) {
                UnregisterHotKey(nullptr, 0x5F99);
            }
        });
        const bool blockerReady = ready.get_future().get();
        HotkeyService service;
        QString error;
        const bool initial = service.replace(QKeySequence("Ctrl+Shift+F22"), &error);
        const bool rejected = !service.replace(QKeySequence("Ctrl+Shift+F23"), &error);
        const auto retained = service.sequence();
        const bool stillRegistered = service.registered();
        stop.set_value();
        blocker.join();
        QVERIFY(blockerReady);
        QVERIFY(initial);
        QVERIFY(rejected);
        QVERIFY(stillRegistered);
        QCOMPARE(retained, QKeySequence("Ctrl+Shift+F22"));
        QVERIFY(error.contains(QStringLiteral("注册失败")));
    }
    void nativeHotkeyDispatches_data() {
        QTest::addColumn<QString>("sequence");
        QTest::newRow("F2") << QString("F2");
        QTest::newRow("default-Ctrl-Shift-A") << QString("Ctrl+Shift+A");
        QTest::newRow("Ctrl-Shift-F22") << QString("Ctrl+Shift+F22");
    }
    void nativeHotkeyDispatches() {
        QFETCH(QString, sequence);
        HotkeyService service;
        QString error;
        NativeHotkey key;
        QVERIFY2(service.replace(QKeySequence(sequence), &error), qPrintable(error));
        QVERIFY(decodeHotkey(QKeySequence(sequence), &key, &error));
        QSignalSpy activated(&service, &HotkeyService::activated);
        const UINT expected =
            2 + 2 * bool(key.modifiers & MOD_CONTROL) + 2 * bool(key.modifiers & MOD_SHIFT);
        QCOMPARE(sendShortcut(key), expected);
        QTRY_COMPARE_WITH_TIMEOUT(activated.count(), 1, 2000);
    }
    void hotkeyStartsCaptureWhileResident_data() {
        nativeHotkeyDispatches_data();
    }
    void hotkeyStartsCaptureWhileResident() {
        QFETCH(QString, sequence);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("hotkey.ini");
        QSettings settings(path, QSettings::IniFormat);
        settings.setValue("hotkey", sequence);
        settings.sync();
        Controller controller(path);
        NativeHotkey key;
        QString error;
        QVERIFY(decodeHotkey(QKeySequence(sequence), &key, &error));
        const UINT expected =
            2 + 2 * bool(key.modifiers & MOD_CONTROL) + 2 * bool(key.modifiers & MOD_SHIFT);
        // Never call Controller::capture directly: exercise the real Windows
        // hotkey dispatch while the panel is closed, then repeat after cancel.
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(sendShortcut(key), expected);
            QTRY_VERIFY_WITH_TIMEOUT(controller.findChild<SelectionSession *>(), 3000);
            auto *session = controller.findChild<SelectionSession *>();
            QVERIFY(!session->frame().pixels.isNull());
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            session->key(&escape);
            QTRY_VERIFY(!controller.findChild<SelectionSession *>());
        }
    }
    void singleInstanceForwardsCommand() {
        const QString name = "test_" + QString::number(GetCurrentProcessId());
        QString error;
        SingleInstance first;
        QSignalSpy received(&first, &SingleInstance::commandReceived);
        QCOMPARE(first.start(name, "show", &error), SingleInstance::Primary);
        auto future = QtConcurrent::run([name] {
            SingleInstance second;
            QString error;
            return qMakePair(second.start(name, "capture", &error), error);
        });
        QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), 4000);
        QVERIFY2(future.result().first == SingleInstance::Forwarded,
                 qPrintable(future.result().second));
        QTRY_COMPARE_WITH_TIMEOUT(received.count(), 1, 3000);
        QCOMPARE(received.takeFirst().at(0).toByteArray(), QByteArray("capture"));
    }
    void sessionKeyboardSelectionAndCancel() {
        SelectionSession session(fixture());
        QSignalSpy output(&session, &SelectionSession::outputRequested),
            cancel(&session, &SelectionSession::cancelled);
        QKeyEvent all(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
        session.key(&all);
        QCOMPARE(session.selection(), fixture().physicalDesktop);
        QKeyEvent save(QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
        session.key(&save);
        QCOMPARE(output.count(), 1);
        QCOMPARE(output.takeFirst().at(0).toBool(), true);
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        session.key(&escape);
        QCOMPARE(cancel.count(), 1);
    }
    void singleInstanceAcknowledgesBeforeReceiverExit() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (int i = 0; i < 20; ++i) {
            const QString identity = QString("ack-exit-%1-%2").arg(GetCurrentProcessId()).arg(i);
            const QString ready = dir.filePath(QString::number(i) + ".ready");
            QProcess receiver;
            receiver.start(QCoreApplication::applicationFilePath(),
                           {"--ipc-exit-fixture", identity, ready, i == 0 ? "2600" : "0"});
            QVERIFY(receiver.waitForStarted(3000));
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready), 4000);
            SingleInstance sender;
            QString error;
            QCOMPARE(sender.start(identity, "quit", &error), SingleInstance::Forwarded);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QVERIFY(receiver.waitForFinished(4000));
            QCOMPARE(receiver.exitCode(), 0);
        }
    }
    void captureKnownDesktopPixels() {
        QString error;
        const auto monitors = enumerateMonitors(&error);
        QVERIFY2(!monitors.isEmpty(), qPrintable(error));
        const auto m = monitors.first();
        QWidget tile;
        tile.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        tile.setStyleSheet("background:#224466;");
        tile.resize(180, 120);
        tile.move(m.logical.center() - QPoint(90, 60));
        tile.show();
        tile.raise();
        QVERIFY(QTest::qWaitForWindowExposed(&tile));
        QTest::qWait(150);
        const auto frame = captureDesktop(monitors);
        QVERIFY2(frame.valid(), qPrintable(frame.error));
        const auto logical = tile.geometry().center() - m.logical.topLeft();
        const auto point = localToPhysical(logical, m, m.logical.size());
        const auto sample = cropFrame(frame, {point - QPoint(3, 3), QSize(6, 6)});
        QCOMPARE(sample.size(), QSize(6, 6));
        for (int y = 0; y < 6; ++y) {
            for (int x = 0; x < 6; ++x) {
                QCOMPARE(sample.pixelColor(x, y), QColor("#224466"));
            }
        }
        tile.hide();
    }
    void controllerLifecycleWithExternalFixture() {
        LASTINPUTINFO lastInput{sizeof(LASTINPUTINFO), 0};
        QVERIFY(GetLastInputInfo(&lastInput));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString statePath = dir.filePath("fixture.json");
        QWidget bridge;
        bridge.setWindowFlags(Qt::Tool);
        bridge.setWindowTitle("Framecap QA");
        bridge.show();
        bridge.activateWindow();
        SetForegroundWindow(reinterpret_cast<HWND>(bridge.winId()));
        QTest::qWait(50);
        QProcess fixtureProcess;
        const auto cleanup = qScopeGuard([&] {
            if (fixtureProcess.state() != QProcess::NotRunning) {
                fixtureProcess.terminate();
                if (!fixtureProcess.waitForFinished(1500)) {
                    fixtureProcess.kill();
                    fixtureProcess.waitForFinished();
                }
            }
        });
        fixtureProcess.start(
            QCoreApplication::applicationFilePath(),
            {"--focus-fixture", statePath, QString::number(GetCurrentProcessId())});
        QVERIFY(fixtureProcess.waitForStarted(3000));
        AllowSetForegroundWindow(DWORD(fixtureProcess.processId()));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(statePath), 5000);
        QFile stateFile(statePath);
        QVERIFY(stateFile.open(QIODevice::ReadOnly));
        const auto json = QJsonDocument::fromJson(stateFile.readAll()).object();
        const HWND fixtureWindow = reinterpret_cast<HWND>(json["hwnd"].toString().toULongLong());
        enum FocusResult { Ready, DesktopInput, Timeout };
        auto waitForFixtureFocus = [&] {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < 8000) {
                LASTINPUTINFO input{sizeof(LASTINPUTINFO), 0};
                const bool inputRead = GetLastInputInfo(&input);
                const HWND foreground = GetForegroundWindow();
                if (foreground == fixtureWindow) {
                    if (inputRead) {
                        lastInput = input;
                    }
                    return Ready;
                }
                DWORD pid = 0;
                if (foreground) {
                    GetWindowThreadProcessId(foreground, &pid);
                }
                if (inputRead && input.dwTime != lastInput.dwTime && pid &&
                    pid != GetCurrentProcessId()) {
                    return DesktopInput;
                }
                QTest::qWait(20);
            }
            return Timeout;
        };
        auto focusResult = waitForFixtureFocus();
        if (focusResult == DesktopInput) {
            QSKIP("Foreground check interrupted by desktop input; rerun on an idle desktop");
        }
        QCOMPARE(focusResult, Ready);
        QSettings config(dir.filePath("settings.ini"), QSettings::IniFormat);
        config.setValue("hotkey", "Ctrl+Shift+F21");
        config.sync();
        Controller controller(dir.filePath("settings.ini"));
        controller.showPanel();
        QWidget *panel = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->windowTitle() == QStringLiteral("Cropo")) {
                panel = w;
            }
        }
        QVERIFY(panel);
        QTest::qWait(100);
        if (qEnvironmentVariableIsSet("FRAMECAP_QA_ARTIFACTS")) {
            QDir().mkpath(qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS"));
            QVERIFY(panel->grab().save(
                QDir(qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS")).filePath("panel.png")));
        }
        auto start = [&]() -> SelectionSession * {
            controller.capture();
            QElapsedTimer timer;
            timer.start();
            while (!controller.findChild<SelectionSession *>() && timer.elapsed() < 5000) {
                QTest::qWait(20);
            }
            if (!controller.findChild<SelectionSession *>()) {
                QStringList labels;
                for (const auto *label : panel->findChildren<QLabel *>()) {
                    labels.append(label->text());
                }
                qWarning() << "Capture did not start:" << labels;
            }
            return controller.findChild<SelectionSession *>();
        };
        auto selectFixture = [&](SelectionSession *session) {
            RECT rect{};
            GetWindowRect(fixtureWindow, &rect);
            const QPoint center((rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2);
            SelectionOverlay *overlay = nullptr;
            for (auto *w : QApplication::topLevelWidgets()) {
                auto *o = qobject_cast<SelectionOverlay *>(w);
                if (o && o->isVisible() && o->monitor().physical.contains(center)) {
                    overlay = o;
                }
            }
            if (overlay) {
                session->press(overlay, center - QPoint(16, 12));
                session->release(overlay, center + QPoint(16, 12));
            }
            return overlay != nullptr;
        };
        auto *session = start();
        QVERIFY(session);
        QVERIFY(selectFixture(session));
        QCOMPARE(session->selection().size(), QSize(32, 24));
        auto *old = new QMimeData;
        const auto *current = QApplication::clipboard()->mimeData();
        if (current) {
            for (const auto &format : current->formats()) {
                old->setData(format, current->data(format));
            }
        }
        QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        session->key(&copy);
        QTRY_VERIFY(!controller.findChild<SelectionSession *>());
        const auto image = QApplication::clipboard()->image();
        QApplication::clipboard()->setMimeData(old);
        QCOMPARE(image.size(), QSize(32, 24));
        QImage source(32, 24, QImage::Format_RGB32);
        source.fill(QColor("#224466"));
        AnnotationDocument rounded(source);
        QCOMPARE(image.convertToFormat(QImage::Format_ARGB32_Premultiplied), rounded.render());
        QCOMPARE(image.pixelColor(0, 0), QColor("#224466"));
        QCOMPARE(image.pixelColor(31, 23), QColor("#224466"));
        QCOMPARE(image.pixelColor(16, 12), QColor("#224466"));
        focusResult = waitForFixtureFocus();
        if (focusResult == DesktopInput) {
            QSKIP("Foreground check interrupted by desktop input; rerun on an idle desktop");
        }
        QCOMPARE(focusResult, Ready);
        session = start();
        QVERIFY(session);
        QVERIFY(selectFixture(session));
        const QRect before = session->selection();
        QKeyEvent save(QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
        session->key(&save);
        QFileDialog *dialog = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *d = qobject_cast<QFileDialog *>(w)) {
                dialog = d;
            }
        }
        QVERIFY(dialog);
        const QPointer<QFileDialog> saveDialog = dialog;
        QTest::qWait(100);
        dialog->reject();
        QCOMPARE(session->selection(), before);
        QTRY_VERIFY(saveDialog && !saveDialog->isVisible());
        session->key(&save);
        QTRY_VERIFY(saveDialog && saveDialog->isVisible());
        dialog->setDirectory(dir.path());
        dialog->selectFile("controller-output.png");
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(dir.filePath("controller-output.png")), 5000);
        QTRY_VERIFY(!controller.findChild<SelectionSession *>());
        const QImage saved(dir.filePath("controller-output.png"));
        QCOMPARE(saved.size(), QSize(32, 24));
        QCOMPARE(saved.convertToFormat(QImage::Format_ARGB32_Premultiplied), rounded.render());
        focusResult = waitForFixtureFocus();
        if (focusResult == DesktopInput) {
            QSKIP("Foreground check interrupted by desktop input; rerun on an idle desktop");
        }
        QCOMPARE(focusResult, Ready);
        session = start();
        QVERIFY(session);
        QVERIFY(selectFixture(session));
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        session->key(&escape);
        QTRY_VERIFY(!controller.findChild<SelectionSession *>());
        focusResult = waitForFixtureFocus();
        if (focusResult == DesktopInput) {
            QSKIP("Foreground check interrupted by desktop input; rerun on an idle desktop");
        }
        QCOMPARE(focusResult, Ready);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::qWait(100);
    }
    void hiddenWindowsLeaveNoResidue_data() {
        QTest::addColumn<int>("entry");
        QTest::newRow("panel-button") << 0;
        QTest::newRow("visible-panel-capture") << 1;
        QTest::newRow("tray-menu") << 2;
    }
    void hiddenWindowsLeaveNoResidue() {
        QFETCH(int, entry);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QProcess background;
        const auto cleanup = qScopeGuard([&] {
            if (background.state() != QProcess::NotRunning) {
                background.terminate();
                if (!background.waitForFinished(1500)) {
                    background.kill();
                    background.waitForFinished();
                }
            }
        });
        const auto statePath = dir.filePath("background.json");
        background.start(
            QCoreApplication::applicationFilePath(),
            {"--occlusion-fixture", statePath, QString::number(GetCurrentProcessId())});
        QVERIFY(background.waitForStarted(3000));
        AllowSetForegroundWindow(DWORD(background.processId()));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(statePath), 5000);
        QFile stateFile(statePath);
        QVERIFY(stateFile.open(QIODevice::ReadOnly));
        const auto json = QJsonDocument::fromJson(stateFile.readAll()).object();
        const HWND fixtureWindow = reinterpret_cast<HWND>(json["hwnd"].toString().toULongLong());
        QVERIFY(SetWindowPos(fixtureWindow, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        QString error;
        const auto monitors = enumerateMonitors(&error);
        QVERIFY2(!monitors.isEmpty(), qPrintable(error));
        const auto m = monitors.first();
        QSettings config(dir.filePath("settings.ini"), QSettings::IniFormat);
        config.setValue("hotkey", "Ctrl+Shift+F21");
        config.sync();
        Controller controller(dir.filePath("settings.ini"));
        controller.showPanel();
        QWidget *panel = nullptr;
        QMenu *menu = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->windowTitle() == QStringLiteral("Cropo")) {
                panel = w;
            }
            if (auto *candidate = qobject_cast<QMenu *>(w);
                candidate && candidate->objectName() == "trayMenu") {
                menu = candidate;
            }
        }
        QVERIFY(panel);
        QVERIFY(menu);
        panel->move(m.logical.center() - QPoint(panel->width() / 2, panel->height() / 2));
        QVERIFY(SetWindowPos(reinterpret_cast<HWND>(panel->winId()), HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
        for (int attempt = 0; attempt < 4; ++attempt) {
            SetForegroundWindow(fixtureWindow);
            controller.showPanel();
            panel->raise();
            panel->activateWindow();
            SetForegroundWindow(reinterpret_cast<HWND>(panel->winId()));
            QTest::qWait(300);
            QWidget *subject = panel;
            if (entry == 2) {
                panel->hide();
                QTest::qWait(300);
                // Centre the entire popup plus the 16-pixel residue margin on the tile,
                // including when a larger action font increases the row height.
                const auto popupSize = menu->sizeHint();
                menu->popup(m.logical.center() -
                            QPoint(popupSize.width() / 2, popupSize.height() / 2));
                QVERIFY(SetWindowPos(reinterpret_cast<HWND>(menu->winId()), HWND_TOPMOST, 0, 0, 0,
                                     0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
                subject = menu;
                QTest::qWait(300);
            }
            RECT windowRect{}, fixtureRect{};
            QVERIFY(GetWindowRect(reinterpret_cast<HWND>(subject->winId()), &windowRect));
            QVERIFY(GetWindowRect(fixtureWindow, &fixtureRect));
            const QRect sample(QPoint(windowRect.left - 16, windowRect.top - 16),
                               QPoint(windowRect.right + 15, windowRect.bottom + 15));
            QVERIFY(QRect(fixtureRect.left, fixtureRect.top, fixtureRect.right - fixtureRect.left,
                          fixtureRect.bottom - fixtureRect.top)
                        .contains(sample));
            const auto visible = cropFrame(captureDesktop(monitors), sample);
            QVERIFY(!visible.isNull());
            int changed = 0;
            for (int y = 0; y < visible.height(); ++y) {
                for (int x = 0; x < visible.width(); ++x) {
                    if (visible.pixel(x, y) != qRgb(0x22, 0x44, 0x66)) {
                        ++changed;
                    }
                }
            }
            QVERIFY2(changed > 500,
                     "The controller window must visibly cover the fixture before capture");
            if (entry == 0) {
                auto *button = panel->findChild<QPushButton *>("capture");
                QVERIFY(button);
                QTest::mouseClick(button, Qt::LeftButton);
            } else if (entry == 1) {
                controller.capture();
            } else {
                QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                                  menu->actionGeometry(menu->actions().first()).center());
            }
            QTRY_VERIFY_WITH_TIMEOUT(controller.findChild<SelectionSession *>(), 5000);
            auto *session = controller.findChild<SelectionSession *>();
            const auto frozen = cropFrame(session->frame(), sample);
            QVERIFY(!frozen.isNull());
            int residue = 0;
            for (int y = 0; y < frozen.height(); ++y) {
                for (int x = 0; x < frozen.width(); ++x) {
                    if (frozen.pixel(x, y) != qRgb(0x22, 0x44, 0x66)) {
                        ++residue;
                    }
                }
            }
            if (qEnvironmentVariableIsSet("FRAMECAP_QA_ARTIFACTS") && attempt == 0) {
                const QDir artifacts(qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS"));
                QDir().mkpath(artifacts.path());
                QVERIFY(visible.save(artifacts.filePath(QString("visible-%1.png").arg(entry))));
                QVERIFY(frozen.save(artifacts.filePath(QString("frozen-%1.png").arg(entry))));
            }
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            session->key(&escape);
            QTRY_VERIFY(!controller.findChild<SelectionSession *>());
            QVERIFY2(
                residue == 0,
                qPrintable(QString("%1 residual pixels after hiding controller window, attempt %2")
                               .arg(residue)
                               .arg(attempt)));
        }
    }
};
int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setFont(QFont("Microsoft YaHei UI", 10));
    app.setStyle("Fusion");
    if (argc == 5 && QByteArray(argv[1]) == "--ipc-exit-fixture") {
        app.setQuitOnLastWindowClosed(false);
        SingleInstance receiver;
        QString error;
        if (receiver.start(QString::fromLocal8Bit(argv[2]), "show", &error) !=
            SingleInstance::Primary) {
            return 5;
        }
        QObject::connect(&receiver, &SingleInstance::commandReceived, &app,
                         &QCoreApplication::quit);
        QFile ready(QString::fromLocal8Bit(argv[3]));
        if (!ready.open(QIODevice::WriteOnly)) {
            return 6;
        }
        ready.write("ready");
        ready.close();
        // Model an already listening primary still constructing the UI.
        QThread::msleep(QByteArray(argv[4]).toUInt());
        return app.exec();
    }
    if (argc == 4 && (QByteArray(argv[1]) == "--focus-fixture" ||
                      QByteArray(argv[1]) == "--occlusion-fixture")) {
        const bool occlusion = QByteArray(argv[1]) == "--occlusion-fixture";
        QWidget tile;
        tile.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint |
                            (occlusion ? Qt::WindowFlags() : Qt::WindowStaysOnTopHint));
        tile.setWindowTitle("Framecap test fixture");
        tile.setStyleSheet("background:#224466;");
        const auto available = QGuiApplication::primaryScreen()->geometry();
        tile.resize(occlusion ? QSize(qMin(1000, available.width() - 80),
                                      qMin(700, available.height() - 80))
                              : QSize(520, 320));
        tile.move(available.center() - QPoint(tile.width() / 2, tile.height() / 2));
        tile.show();
        tile.raise();
        tile.activateWindow();
        SetForegroundWindow(reinterpret_cast<HWND>(tile.winId()));
        QTimer::singleShot(100, &app, [&] {
            // Arrange a real external foreground window even when CTest starts
            // in the background. Only fixture setup attaches input queues;
            // the Controller must restore focus on its own in the assertions.
            const DWORD thread = GetCurrentThreadId();
            const DWORD foregroundThread = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
            const bool attached = foregroundThread && foregroundThread != thread &&
                                  AttachThreadInput(thread, foregroundThread, TRUE);
            tile.activateWindow();
            SetForegroundWindow(reinterpret_cast<HWND>(tile.winId()));
            if (attached) {
                AttachThreadInput(thread, foregroundThread, FALSE);
            }
            AllowSetForegroundWindow(QString::fromLocal8Bit(argv[3]).toULong());
            QFile state(QString::fromLocal8Bit(argv[2]));
            if (state.open(QIODevice::WriteOnly)) {
                state.write(
                    QJsonDocument(QJsonObject{{"hwnd", QString::number(tile.winId())}}).toJson());
            }
        });
        QTimer::singleShot(30000, &app, &QCoreApplication::quit);
        return app.exec();
    }
    StageATests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_stagea.moc"
