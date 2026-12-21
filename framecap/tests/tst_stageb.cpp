#include "controller.h"
#include "pins.h"
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMimeData>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <dwmapi.h>
#include <windowsx.h>

namespace {
constexpr UINT clickCountMessage = WM_APP + 20;
LRESULT CALLBACK fixtureProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    static int clicks = 0;
    if (msg == WM_LBUTTONDOWN) {
        ++clicks;
        return 0;
    }
    if (msg == clickCountMessage) {
        return clicks;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        HBRUSH brush = CreateSolidBrush(RGB(0x22, 0x44, 0x66));
        FillRect(dc, &ps.rcPaint, brush);
        DeleteObject(brush);
        EndPaint(window, &ps);
        return 0;
    }
    if (msg == WM_CLOSE) {
        DestroyWindow(window);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}
QImage pattern() {
    QImage image(200, 160, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    for (int y = 20; y < 140; ++y) {
        for (int x = 30; x < 170; ++x) {
            image.setPixel(x, y, qRgba(220, 80, 40, 255));
        }
    }
    // Separate semi-transparent island proves that alpha > 0 still captures input.
    for (int y = 20; y < 50; ++y) {
        for (int x = 175; x < 195; ++x) {
            image.setPixel(x, y, qRgba(40, 200, 100, 128));
        }
    }
    for (int y = 80; y < 110; ++y) {
        for (int x = 5; x < 20; ++x) {
            image.setPixel(x, y, qRgba(0, 0, 0, 1));
        }
    }
    return image;
}
QRect nativeRect(HWND window) {
    RECT r{};
    GetWindowRect(window, &r);
    return {r.left, r.top, r.right - r.left, r.bottom - r.top};
}
auto preserveClipboard() {
    auto *clipboard = QApplication::clipboard();
    QList<QPair<QString, QByteArray>> saved;
    if (const auto *mime = clipboard->mimeData()) {
        for (const auto &format : mime->formats()) {
            saved.append({format, mime->data(format)});
        }
    }
    return qScopeGuard([clipboard, saved] {
        // Leave anything copied by another application during the test alone.
        if (!clipboard->ownsClipboard()) return;
        if (saved.isEmpty()) {
            clipboard->clear();
            return;
        }
        auto *mime = new QMimeData;
        for (const auto &item : saved) {
            mime->setData(item.first, item.second);
        }
        clipboard->setMimeData(mime);
    });
}
} // namespace

class StageBTests : public QObject {
    Q_OBJECT
    QTemporaryDir directory_;
    QProcess fixture_;
    HWND target_ = nullptr;
    QPoint origin_;
    QPoint cursorBefore_;
    bool usedDesktopInput_ = false;
    int clicks() {
        DWORD_PTR count = 0;
        return SendMessageTimeoutW(target_, clickCountMessage, 0, 0, SMTO_ABORTIFHUNG, 1500, &count)
                   ? int(count)
                   : -1;
    }
    bool mouse(DWORD flags, DWORD data = 0) {
        usedDesktopInput_ = true;
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = flags;
        input.mi.mouseData = data;
        return SendInput(1, &input, sizeof(input)) == 1;
    }
    INPUT pointerInput(QPoint point, DWORD flags) {
        INPUT input{};
        input.type = INPUT_MOUSE;
        const int left = GetSystemMetrics(SM_XVIRTUALSCREEN),
                  top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        input.mi.dx = LONG((point.x() - left + 0.5) * 65536 / GetSystemMetrics(SM_CXVIRTUALSCREEN));
        input.mi.dy = LONG((point.y() - top + 0.5) * 65536 / GetSystemMetrics(SM_CYVIRTUALSCREEN));
        input.mi.dwFlags =
            flags | MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        return input;
    }
    bool mouseAt(QPoint point, DWORD flags) {
        usedDesktopInput_ = true;
        auto input = pointerInput(point, flags);
        return SendInput(1, &input, sizeof(input)) == 1;
    }
    bool click(QPoint point) {
        // Include the coordinates in the same injected event batch. A delay
        // between SetCursorPos and button-down can click a different window.
        usedDesktopInput_ = true;
        INPUT input[] = {pointerInput(point, MOUSEEVENTF_LEFTDOWN),
                         pointerInput(point, MOUSEEVENTF_LEFTUP)};
        const bool ok = SendInput(2, input, sizeof(INPUT)) == 2;
        QTest::qWait(35);
        return ok;
    }
  private slots:
    void initTestCase() {
        QVERIFY(directory_.isValid());
        cursorBefore_ = physicalCursor();
        const QString state = directory_.filePath("hit-fixture.json");
        fixture_.start(QCoreApplication::applicationFilePath(), {"--hit-fixture", state});
        QVERIFY(fixture_.waitForStarted(3000));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(state), 5000);
        QFile file(state);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto data = QJsonDocument::fromJson(file.readAll()).object();
        target_ = reinterpret_cast<HWND>(data["hwnd"].toString().toULongLong());
        QVERIFY(IsWindow(target_));
        origin_ = nativeRect(target_).topLeft() + QPoint(70, 70);
        QVERIFY(clicks() >= 0);
        if (qEnvironmentVariableIsSet("FRAMECAP_QA_ARTIFACTS")) {
            QDir dir(qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS"));
            QDir().mkpath(dir.path());
            QFile file(dir.filePath("stageb-environment.json"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QJsonDocument(
                           QJsonObject{{"native_dpi", int(GetDpiForWindow(target_))},
                                       {"qt_device_pixel_ratio",
                                        QGuiApplication::primaryScreen()->devicePixelRatio()},
                                       {"qt_scale_factor_override",
                                        qEnvironmentVariable("QT_SCALE_FACTOR")},
                                       {"test_executable", QCoreApplication::applicationFilePath()},
                                       {"drags", 100},
                                       {"moves_per_drag", 4}})
                           .toJson());
        }
    }
    void cleanupTestCase() {
        if (usedDesktopInput_) {
            mouse(MOUSEEVENTF_LEFTUP);
            SetCursorPos(cursorBefore_.x(), cursorBefore_.y());
        }
        if (fixture_.state() != QProcess::NotRunning) {
            fixture_.terminate();
            if (!fixture_.waitForFinished(1500)) {
                fixture_.kill();
                fixture_.waitForFinished();
            }
        }
    }
    void clipboardPngKeepsAlphaAndRejectsText() {
        const auto restore = preserveClipboard();
        QString error;
        QVERIFY(copyImage(pattern(), &error));
        QCOMPARE(clipboardPinImage(&error).convertToFormat(QImage::Format_ARGB32), pattern());
        QApplication::clipboard()->setText("https://example.invalid/image.png");
        QVERIFY(clipboardPinImage(&error).isNull());
        QVERIFY(!error.isEmpty());
        auto *mime = new QMimeData;
        mime->setData("image/png", "not a png");
        QApplication::clipboard()->setMimeData(mime);
        QVERIFY(clipboardPinImage(&error).isNull());
    }
    void pinLimitsAndLifetime() {
        PinManager manager;
        QString error;
        QImage empty(40, 40, QImage::Format_ARGB32);
        empty.fill(Qt::transparent);
        QVERIFY(!manager.add(empty, origin_, &error));
        QVERIFY(error.contains(QStringLiteral("完全透明")));
        QVERIFY(!manager.add({}, origin_, &error));
        for (int i = 0; i < 16; ++i) {
            QVERIFY2(manager.add(pattern(), origin_, &error, false), qPrintable(error));
        }
        QVERIFY(!manager.add(pattern(), origin_, &error, false));
        QCOMPARE(manager.windows().size(), 16);
        QList<HWND> handles;
        for (const auto *pin : manager.windows()) {
            handles.append(pin->handle());
        }
        manager.closeAll();
        QCOMPARE(manager.windows().size(), 0);
        for (HWND handle : handles) {
            QVERIFY(!IsWindow(handle));
        }
    }
    void transparentAndOpaqueClicksCrossProcess_data() {
        QTest::addColumn<double>("zoom");
        QTest::newRow("100-percent") << 1.0;
        QTest::newRow("150-percent") << 1.5;
        QTest::newRow("50-percent") << 0.5;
    }
    void transparentAndOpaqueClicksCrossProcess() {
        QFETCH(double, zoom);
        PinManager manager;
        QString error;
        auto *pin = manager.add(pattern(), origin_, &error, false);
        QVERIFY2(pin, qPrintable(error));
        QVERIFY(pin->setZoom(zoom, origin_, &error));
        QTest::qWait(60);
        const auto rect = pin->physicalGeometry();
        const QPoint transparent = rect.topLeft() + QPoint(qRound(10 * zoom), qRound(10 * zoom));
        const QPoint opaque = rect.topLeft() + QPoint(qRound(90 * zoom), qRound(70 * zoom));
        const QPoint partial = rect.topLeft() + QPoint(qRound(185 * zoom), qRound(35 * zoom));
        const QPoint barely = rect.topLeft() + QPoint(qRound(10 * zoom), qRound(95 * zoom));
        QCOMPARE(WindowFromPoint({transparent.x(), transparent.y()}), target_);
        QCOMPARE(WindowFromPoint({opaque.x(), opaque.y()}), pin->handle());
        QCOMPARE(WindowFromPoint({partial.x(), partial.y()}), pin->handle());
        QCOMPARE(WindowFromPoint({barely.x(), barely.y()}), pin->handle());
        const int before = clicks();
        QVERIFY(before >= 0);
        QVERIFY(click(transparent));
        QTRY_COMPARE(clicks(), before + 1);
        QVERIFY(click(opaque));
        QCOMPARE(clicks(), before + 1);
        QVERIFY(click(partial));
        QCOMPARE(clicks(), before + 1);
        QVERIFY(click(barely));
        QCOMPARE(clicks(), before + 1);
    }
    void layeredPixelsCompositeCorrectly() {
        PinManager manager;
        QString error;
        auto *pin = manager.add(pattern(), origin_, &error, false);
        QVERIFY(pin);
        QTest::qWait(100);
        const auto monitors = enumerateMonitors(&error);
        QVERIFY(!monitors.isEmpty());
        const auto image = cropFrame(captureDesktop(monitors), pin->physicalGeometry());
        QCOMPARE(image.size(), pattern().size());
        QCOMPARE(image.pixelColor(10, 10), QColor("#224466"));
        QCOMPARE(image.pixelColor(90, 70), QColor(220, 80, 40));
        const auto color = image.pixelColor(185, 35);
        QVERIFY(qAbs(color.red() - 37) <= 1);
        QVERIFY(qAbs(color.green() - 134) <= 1);
        QVERIFY(qAbs(color.blue() - 101) <= 1);
        if (qEnvironmentVariableIsSet("FRAMECAP_QA_ARTIFACTS")) {
            QDir dir(qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS"));
            QDir().mkpath(dir.path());
            QVERIFY(image.save(dir.filePath("stageb-layered-fixture.png")));
        }
    }
    void trayRestoresWholeWindowClickThrough() {
        QSettings settings(directory_.filePath("controller.ini"), QSettings::IniFormat);
        settings.setValue("hotkey", "Ctrl+Shift+F21");
        settings.sync();
        Controller controller(settings.fileName());
        QString error;
        const auto restore = preserveClipboard();
        QVERIFY(copyImage(pattern(), &error));
        usedDesktopInput_ = true;
        QVERIFY(SetCursorPos(origin_.x(), origin_.y()));
        controller.pastePin();
        auto *manager = controller.findChild<PinManager *>();
        QVERIFY(manager);
        QCOMPARE(manager->windows().size(), 1);
        auto *pin = manager->windows().first();
        const QPoint point = pin->physicalGeometry().topLeft() + QPoint(90, 70);
        pin->setInputTransparent(true);
        QVERIFY(pin->inputTransparent());
        QVERIFY(GetWindowLongPtrW(pin->handle(), GWL_EXSTYLE) & WS_EX_TRANSPARENT);
        QTest::qWait(40);
        QCOMPARE(WindowFromPoint({point.x(), point.y()}), target_);
        const int before = clicks();
        QVERIFY(click(point));
        QTRY_COMPARE(clicks(), before + 1);
        QMenu *tray = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == "trayMenu") {
                tray = qobject_cast<QMenu *>(widget);
            }
        }
        QVERIFY(tray);
        QAction *recover = nullptr;
        for (auto *action : tray->actions()) {
            if (action->objectName() == "recoverPins") {
                recover = action;
            }
        }
        QVERIFY(recover);
        QVERIFY(recover->isEnabled());
        recover->trigger();
        QVERIFY(!pin->inputTransparent());
        QVERIFY(!(GetWindowLongPtrW(pin->handle(), GWL_EXSTYLE) & WS_EX_TRANSPARENT));
        QTest::qWait(40);
        QCOMPARE(WindowFromPoint({point.x(), point.y()}), pin->handle());
        QVERIFY(click(point));
        QCOMPARE(clicks(), before + 1);
        pin->setInputTransparent(true);
        SetWindowPos(pin->handle(), nullptr, -30000, -30000, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        recover->trigger();
        QVERIFY(!pin->inputTransparent());
        QVERIFY(pin->physicalGeometry().intersects(nativeRect(target_)));
        manager->closeAll();
        QVERIFY(!recover->isEnabled());
    }
    void topmostAndOriginalSurviveZoom() {
        PinManager manager;
        QString error;
        auto *pin = manager.add(pattern(), origin_, &error, false);
        QVERIFY(pin);
        QVERIFY(GetWindowLongPtrW(pin->handle(), GWL_EXSTYLE) & WS_EX_TOPMOST);
        pin->setTopmost(false);
        QVERIFY(!pin->topmost());
        QVERIFY(!(GetWindowLongPtrW(pin->handle(), GWL_EXSTYLE) & WS_EX_TOPMOST));
        const QPoint opaque = origin_ + QPoint(90, 70);
        QCOMPARE(WindowFromPoint({opaque.x(), opaque.y()}), target_);
        pin->setTopmost(true);
        QVERIFY(pin->topmost());
        QVERIFY(GetWindowLongPtrW(pin->handle(), GWL_EXSTYLE) & WS_EX_TOPMOST);
        QCOMPARE(WindowFromPoint({opaque.x(), opaque.y()}), pin->handle());
        const QPoint anchor = origin_ + QPoint(90, 70);
        for (int i = 0; i < 30; ++i) {
            QVERIFY(pin->setZoom(1.75, anchor, &error));
            QVERIFY(pin->setZoom(1.0, anchor, &error));
        }
        QCOMPARE(pin->physicalGeometry(), QRect(origin_, QSize(200, 160)));
        QCOMPARE(pin->original(), pattern());
        QVERIFY(pin->setZoom(8.0, anchor, &error));
        QCOMPARE(pin->physicalGeometry().size(), QSize(1600, 1280));
        QVERIFY(pin->setZoom(1.0, anchor, &error));
        usedDesktopInput_ = true;
        QVERIFY(SetCursorPos(anchor.x(), anchor.y()));
        QVERIFY(mouse(MOUSEEVENTF_WHEEL, WHEEL_DELTA));
        QTRY_VERIFY(pin->zoom() > 1.0);
        const auto after = pin->physicalGeometry();
        QVERIFY(qAbs(double(anchor.x() - after.x()) / after.width() - 0.45) < 0.01);
        QCOMPARE(pin->original(), pattern());
    }
    void repeatedNativeDragsKeepExactSize() {
        PinManager manager;
        QString error;
        auto *pin = manager.add(pattern(), origin_, &error, false);
        QVERIFY(pin);
        QVERIFY(pin->setZoom(1.375, origin_, &error));
        const QSize expected(275, 220);
        QCOMPARE(nativeRect(pin->handle()).size(), expected);
        // Real SendInput drags, including repeated mouse events within each drag.
        for (int drag = 0; drag < 100; ++drag) {
            const auto before = nativeRect(pin->handle());
            const QPoint start = before.topLeft() + QPoint(100, 80);
            QVERIFY(mouseAt(start, MOUSEEVENTF_LEFTDOWN));
            QTRY_COMPARE(GetCapture(), pin->handle());
            for (int step = 1; step <= 4; ++step) {
                const QPoint point =
                    start + QPoint((drag % 2 ? -1 : 1) * step * 3, (drag % 2 ? -1 : 1) * step * 2);
                QVERIFY(mouseAt(point, 0));
                QCoreApplication::processEvents();
                QTest::qWait(1);
                QCOMPARE(nativeRect(pin->handle()).size(), expected);
            }
            QVERIFY(mouseAt(start + QPoint(drag % 2 ? -12 : 12, drag % 2 ? -8 : 8),
                            MOUSEEVENTF_LEFTUP));
            QTRY_VERIFY(GetCapture() != pin->handle());
            QCOMPARE(nativeRect(pin->handle()).topLeft(),
                     before.topLeft() + QPoint(drag % 2 ? -12 : 12, drag % 2 ? -8 : 8));
            QCOMPARE(nativeRect(pin->handle()).size(), expected);
        }
        QCOMPARE(nativeRect(pin->handle()), QRect(origin_, expected));
        // Suggested DPI rectangles must not accumulate a size change.
        for (int dpi : {96, 120, 144, 192, 120, 96}) {
            RECT suggested{origin_.x(), origin_.y(), origin_.x() + 700, origin_.y() + 560};
            SendMessageW(pin->handle(), WM_DPICHANGED, MAKELONG(dpi, dpi),
                         reinterpret_cast<LPARAM>(&suggested));
            QCOMPARE(nativeRect(pin->handle()).size(), expected);
        }
        QCOMPARE(pin->original(), pattern());
    }
    void roundedCornerClickAndEditablePinLifecycle() {
        QImage image(200, 160, QImage::Format_ARGB32);
        image.fill(QColor("#2288cc"));
        PinManager manager;
        QString error;
        auto *pin = manager.add(image, origin_, &error, false);
        QVERIFY2(pin, qPrintable(error));
        pin->document()->setRounded(true); // Exercise transparent pixels independently of the
                                           // product's rectangular default.
        QTest::qWait(40);
        const auto corner = origin_ + QPoint(1, 1);
        const auto center = origin_ + QPoint(100, 80);
        QCOMPARE(WindowFromPoint({corner.x(), corner.y()}), target_);
        const int before = clicks();
        QVERIFY(click(corner));
        QTRY_COMPARE(clicks(), before + 1);
        QCOMPARE(WindowFromPoint({center.x(), center.y()}), pin->handle());
        const auto rect = pin->physicalGeometry();
        pin->edit();
        QTest::qWait(60);
        QVERIFY(!IsWindowVisible(pin->handle()));
        EditorWindow *editor = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (auto *candidate = qobject_cast<EditorWindow *>(widget)) {
                editor = candidate;
            }
        }
        QVERIFY(editor);
        QVERIFY(editor->isVisible());
        auto *canvas = editor->canvas();
        QCOMPARE(canvas->document(), pin->document());
        Annotation mark;
        mark.tool = MarkTool::Arrow;
        mark.a = {30, 120};
        mark.b = {150, 40};
        mark.width = 5;
        canvas->document()->add(mark);
        const auto rendered = pin->document()->render();
        QPointer<EditorWindow> weak = editor;
        editor->close();
        QTRY_VERIFY(weak.isNull());
        QVERIFY(IsWindowVisible(pin->handle()));
        QCOMPARE(pin->physicalGeometry(), rect);
        QCOMPARE(pin->original(), image);
        pin->document()->history()->undo();
        QCOMPARE(pin->document()->marks().size(), 0);
        pin->document()->history()->redo();
        QCOMPARE(pin->document()->render(), rendered);
        pin->document()->setRounded(false);
        QTest::qWait(30);
        QCOMPARE(WindowFromPoint({corner.x(), corner.y()}), pin->handle());
        pin->document()->setRounded(true);
        QTest::qWait(30);
        QCOMPARE(WindowFromPoint({corner.x(), corner.y()}), target_);
        QVERIFY(click(corner));
        QTRY_COMPARE(clicks(), before + 2);
    }
    void selectionPinWorkflowAndCancelRegression() {
        QSettings settings(directory_.filePath("workflow.ini"), QSettings::IniFormat);
        settings.setValue("hotkey", "Ctrl+Shift+F21");
        settings.sync();
        Controller controller(settings.fileName());
        controller.capture();
        QTRY_VERIFY_WITH_TIMEOUT(controller.findChild<SelectionSession *>(), 5000);
        auto *session = controller.findChild<SelectionSession *>();
        SelectionOverlay *overlay = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *candidate = qobject_cast<SelectionOverlay *>(w)) {
                if (candidate->monitor().physical.contains(origin_)) {
                    overlay = candidate;
                }
            }
        }
        QVERIFY(overlay);
        session->press(overlay, origin_);
        session->release(overlay, origin_ + QPoint(80, 60));
        const auto expected = session->selectedImage();
        const auto source = session->document()->source();
        QKeyEvent pinEvent(QEvent::KeyPress, Qt::Key_T, Qt::ControlModifier);
        session->key(&pinEvent);
        QTRY_VERIFY(!controller.findChild<SelectionSession *>());
        auto *manager = controller.findChild<PinManager *>();
        QVERIFY(manager);
        QCOMPARE(manager->windows().size(), 1);
        auto *pin = manager->windows().first();
        QCOMPARE(pin->original(), source);
        QCOMPARE(pin->document()->render(), expected);
        QCOMPARE(pin->physicalGeometry(), QRect(origin_, QSize(80, 60)));
        QPointer<PinWindow> weak = pin;
        const HWND handle = pin->handle();
        PostMessageW(handle, WM_KEYDOWN, VK_ESCAPE, 0);
        QTRY_VERIFY(weak.isNull());
        QVERIFY(!IsWindow(handle));
        QCOMPARE(manager->windows().size(), 0);
    }
    void nativeLoupeLeavesNoTrails() {
        QString error;
        const auto monitors = enumerateMonitors(&error);
        QVERIFY(!monitors.isEmpty());
        CaptureFrame frame;
        frame.monitors = monitors;
        for (const auto &m : monitors) {
            frame.physicalDesktop = frame.physicalDesktop.united(m.physical);
        }
        frame.pixels = QImage(frame.physicalDesktop.size(), QImage::Format_RGB32);
        frame.pixels.fill(QColor("#274a68"));
        SelectionSession session(frame);
        session.show();
        QTest::qWait(80);
        const auto monitor = monitors.first();
        QPoint end;
        for (int i = 0; i < 60; ++i) {
            end = monitor.physical.topLeft() +
                  QPoint(80 + (i * 83) % std::max(1, monitor.physical.width() - 420),
                         80 + (i * 59) % std::max(1, monitor.physical.height() - 360));
            QVERIFY(mouseAt(end, 0));
            QTest::qWait(12);
        }
        QTest::qWait(50);
        DwmFlush();
        const auto incremental = captureDesktop(monitors);
        QVERIFY2(incremental.valid(), qPrintable(incremental.error));
        QCOMPARE(physicalCursor(), end);
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (auto *overlay = qobject_cast<SelectionOverlay *>(widget)) {
                overlay->repaint();
            }
        }
        QTest::qWait(35);
        DwmFlush();
        const auto full = captureDesktop(monitors);
        QVERIFY2(full.valid(), qPrintable(full.error));
        QCOMPARE(physicalCursor(), end);
        QCOMPARE(incremental.pixels, full.pixels);
        if (qEnvironmentVariableIsSet("FRAMECAP_QA_ARTIFACTS")) {
            QFile record(qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS") + "/loupe-native.json");
            QVERIFY(record.open(QIODevice::WriteOnly));
            record.write(QJsonDocument(QJsonObject{{"real_pointer_movements", 60},
                                                   {"incremental_equals_forced_full_repaint", true},
                                                   {"synthetic_background", true},
                                                   {"desktop_pixels_saved", false}})
                             .toJson());
        }
    }
};

int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setStyle("Fusion");
    app.setFont(QFont("Microsoft YaHei UI", 10));
    if (argc == 3 && QByteArray(argv[1]) == "--hit-fixture") {
        WNDCLASSW wc{};
        wc.lpfnWndProc = fixtureProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"Framecap.QA.HitTarget";
        RegisterClassW(&wc);
        const auto area = QGuiApplication::primaryScreen()->geometry();
        POINT center{area.center().x(), area.center().y()};
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        GetMonitorInfoW(MonitorFromPoint(center, MONITOR_DEFAULTTOPRIMARY), &info);
        const int width = std::min(900L, info.rcWork.right - info.rcWork.left - 80),
                  height = std::min(650L, info.rcWork.bottom - info.rcWork.top - 80);
        // Keep the external test target visible without activation or raising on
        // clicks through a hole. Each new topmost pin is above this fixture.
        HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                      wc.lpszClassName, L"Framecap QA click target", WS_POPUP,
                                      info.rcWork.left + 40, info.rcWork.top + 40, width, height,
                                      nullptr, nullptr, wc.hInstance, nullptr);
        ShowWindow(window, SW_SHOWNOACTIVATE);
        QTimer::singleShot(100, &app, [&] {
            const DWORD current = GetCurrentThreadId(),
                        foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
            const bool attached =
                foreground && current != foreground && AttachThreadInput(current, foreground, TRUE);
            SetForegroundWindow(window);
            if (attached) {
                AttachThreadInput(current, foreground, FALSE);
            }
            QFile file(QString::fromLocal8Bit(argv[2]));
            if (file.open(QIODevice::WriteOnly)) {
                file.write(
                    QJsonDocument(
                        QJsonObject{{"hwnd", QString::number(reinterpret_cast<quintptr>(window))}})
                        .toJson());
            }
        });
        QTimer::singleShot(80000, &app, &QCoreApplication::quit);
        return app.exec();
    }
    StageBTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_stageb.moc"
