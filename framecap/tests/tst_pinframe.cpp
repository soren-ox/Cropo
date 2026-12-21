#include "pins.h"
#include "historywindow.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QRegion>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <algorithm>

namespace {
QRect bounds(HWND window) {
    RECT r{};
    GetWindowRect(window, &r);
    return {r.left, r.top, r.right - r.left, r.bottom - r.top};
}

QList<HWND> strips(HWND pin) {
    struct Query {
        HWND pin;
        QList<HWND> result;
    } query{pin, {}};
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND window, LPARAM opaque) -> BOOL {
            auto &q = *reinterpret_cast<Query *>(opaque);
            // Count hidden strips too. Disabling the frame must release the HWNDs.
            if (GetWindow(window, GW_OWNER) == q.pin) {
                q.result.append(window);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&query));
    return query.result;
}

void checkFrame(HWND owner) {
    const auto edges = strips(owner);
    QCOMPARE(edges.size(), 4);
    QRegion frame;
    for (HWND edge : edges) {
        QVERIFY(IsWindowVisible(edge));
        constexpr DWORD expected = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
        QCOMPARE(DWORD(GetWindowLongPtrW(edge, GWL_EXSTYLE)) & expected, expected);
        QVERIFY(!frame.intersects(bounds(edge)));
        frame += bounds(edge);
    }
    const auto pin = bounds(owner);
    QVERIFY(!frame.intersects(pin));
    QCOMPARE(frame + pin, QRegion(frame.boundingRect()));
}
} // namespace

class PinFrameTests : public QObject {
    Q_OBJECT
  private slots:
    void dragCancellationAndCaptureTransfer() {
        QImage image(120, 90, QImage::Format_ARGB32);
        image.fill(Qt::green);
        PinManager pins;
        QString error;
        auto *pin = pins.add(image, {120, 140}, &error, false);
        QVERIFY2(pin, qPrintable(error));
        auto *other = pins.add(image, {340, 140}, &error, false);
        QVERIFY2(other, qPrintable(error));
        const HWND hwnd = pin->handle();
        const auto previous = GetCursor();
        const auto restoreCursor = qScopeGuard([previous] { SetCursor(previous); });
        QSignalSpy moved(pin, &PinWindow::changed);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        QCOMPARE(GetCapture(), hwnd);
        QCOMPARE(GetCursor(), LoadCursorW(nullptr, IDC_SIZEALL));
        for (int i = 0; i < 100; ++i) {
            if (i % 10 == 0) SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, 0);
            QCOMPARE(GetCursor(), LoadCursorW(nullptr, IDC_SIZEALL));
        }
        pins.setFrameEnabled(true);
        QCOMPARE(GetCapture(), hwnd);
        SendMessageW(hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(hwnd),
                     MAKELPARAM(HTNOWHERE, WM_MOUSEMOVE));
        QCOMPARE(GetCursor(), LoadCursorW(nullptr, IDC_SIZEALL));
        QVERIFY(SetWindowPos(hwnd, nullptr, 170, 155, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE));
        checkFrame(hwnd);
        // A missing button-up must not leave the pointer captured or
        // discard the last committed position.
        SendMessageW(hwnd, WM_MOUSEMOVE, 0, 0);
        QVERIFY(GetCapture() != hwnd);
        QCOMPARE(moved.count(), 1);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
        QCOMPARE(moved.count(), 1);
        QCOMPARE(bounds(hwnd).topLeft(), QPoint(170, 155));
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        QCOMPARE(GetCapture(), hwnd);
        SetCapture(other->handle());
        SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
        QCOMPARE(GetCapture(), other->handle());
        ReleaseCapture();
        QCOMPARE(moved.count(), 1);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
        QVERIFY(GetCapture() != hwnd);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        QVERIFY(pin->setZoom(1.5, bounds(hwnd).center(), &error));
        const auto zoomed = bounds(hwnd);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
        QCOMPARE(bounds(hwnd), zoomed);
        checkFrame(hwnd);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
        pin->setInputTransparent(true);
        QVERIFY(GetCapture() != hwnd);
        pins.recoverAll();
        QVERIFY(!pin->inputTransparent());
    }
    void unchangedSurfaceSkipsUploadButEditsStillRefresh() {
        QImage image(120, 90, QImage::Format_ARGB32);
        image.fill(Qt::green);
        PinWindow pin(image);
        QString error;
        QVERIFY2(pin.open({120, 140}, &error), qPrintable(error));
        QSignalSpy changed(&pin, &PinWindow::changed);
        for (int i = 0; i < 50; ++i) {
            QVERIFY(pin.setZoom(1, {140, 160}, &error));
            QVERIFY(pin.setOpacity(1, &error));
        }
        QCOMPARE(changed.count(), 0);
        pin.document()->setRounded(true);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(pin.physicalGeometry(), QRect(120, 140, 120, 90));
        pin.document()->setRounded(false);
        QCOMPARE(changed.count(), 2);
    }
    void historyDoesNotResetOnPinMovesOrReencodeOnOpen() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        HistoryStore store(tmp.path());
        QImage image(120, 90, QImage::Format_ARGB32);
        image.fill(Qt::green);
        const auto older = store.remember(std::make_shared<AnnotationDocument>(image));
        const auto id = store.remember(std::make_shared<AnnotationDocument>(image));
        QVERIFY(!id.isEmpty());
        QTRY_VERIFY(store.ready());
        QCOMPARE(store.index().entries.first().id, id);
        QCOMPARE(store.index().entries.last().id, older);
        QVERIFY(store.flush());
        const auto revision = store.index().entries.first().revision;
        DocumentPtr document;
        store.openDocument(id, [&](DocumentPtr doc, QString) { document = std::move(doc); });
        QTRY_VERIFY(document);
        QCOMPARE(store.remember(document), id);
        QCOMPARE(store.index().entries.first().revision, revision);
        HistoryWindow window(&store);
        window.show();
        auto *list = window.findChild<QListWidget *>("historyEntries");
        QVERIFY(list);
        QCOMPARE(list->count(), 2);
        QTRY_VERIFY(!list->item(0)->icon().isNull());
        const auto icon = list->item(0)->icon().cacheKey();
        QSignalSpy resets(list->model(), &QAbstractItemModel::modelReset);
        for (int i = 0; i < 32; ++i) {
            store.setPins({{id, {i, 10}, 1, true}});
        }
        QVERIFY(store.flush());
        QCOMPARE(resets.count(), 0);
        QCOMPARE(list->item(0)->icon().cacheKey(), icon);
        QSignalSpy changes(&store, &HistoryStore::changed);
        store.setPins(store.index().pins);
        QCOMPARE(changes.count(), 0);
        auto *toggle = window.findChild<QToolButton *>("viewToggle");
        QVERIFY(toggle);
        toggle->click();
        QTRY_COMPARE(list->visualItemRect(list->item(0)).height(), 78);
        document->add(Annotation{});
        QVERIFY(store.flush());
        QCOMPARE(store.index().entries.first().revision, revision + 1);
        QTRY_VERIFY(!list->item(0)->icon().isNull());
    }
    void oldReadCannotOverwriteAnEditThatAlreadyClosed() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        HistoryStore store(tmp.path());
        QTRY_VERIFY(store.ready());
        QImage source(120, 90, QImage::Format_ARGB32);
        source.fill(Qt::green);
        const auto id = store.remember(std::make_shared<AnnotationDocument>(source));
        QVERIFY(store.flush());
        DocumentPtr opened;
        store.openDocument(id, [&](DocumentPtr doc, QString) { opened = std::move(doc); });
        // The disk result is delivered through the event loop. Change and
        // close the live document before that earlier completion is handled.
        auto edited = std::make_shared<AnnotationDocument>(source);
        edited->add(Annotation{});
        QCOMPARE(store.remember(edited, id), id);
        edited.reset();
        QTRY_VERIFY(opened);
        QCOMPARE(opened->marks().size(), 1);
        QVERIFY(store.flush());
    }
    void existingEditSurvivesFullQueueCloseAndRetry() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        HistoryStore store(tmp.path());
        QTRY_VERIFY(store.ready());
        QImage image(120, 90, QImage::Format_ARGB32);
        image.fill(Qt::green);
        auto original = std::make_shared<AnnotationDocument>(image);
        const auto id = store.remember(original);
        QVERIFY(store.flush());
        // Reserve the full queue without ever encoding or reading the two
        // temporary image buffers. Remove them before pumping any events.
        QList<QString> pressure;
        for (int i = 0; i < 2; ++i) {
            QImage buffer(8192, 4096, QImage::Format_RGBA8888);
            QVERIFY(!buffer.isNull());
            pressure.append(store.remember(std::make_shared<AnnotationDocument>(std::move(buffer))));
            QVERIFY(!pressure.last().isEmpty());
        }
        original->add(Annotation{});
        original.reset();
        for (const auto &temporary : pressure) {
            QVERIFY(store.removeEntry(temporary));
        }
        const QDir images(tmp.filePath("images"));
        const auto blobs = images.entryList({"*.png"}, QDir::Files);
        QCOMPARE(blobs.size(), 1);
        const auto blob = images.filePath(blobs.first());
        QVERIFY(QFile::rename(blob, blob + ".hold"));
        QVERIFY(!store.flush());
        QVERIFY(!store.lastError().isEmpty());
        QVERIFY(QFile::rename(blob + ".hold", blob));
        DocumentPtr opened;
        store.openDocument(id, [&](DocumentPtr doc, QString) { opened = std::move(doc); });
        QTRY_VERIFY(opened);
        QCOMPARE(opened->marks().size(), 1);
        opened.reset();
        store.retry();
        QVERIFY(store.flush());
        QVERIFY(store.lastError().isEmpty());
        store.openDocument(id, [&](DocumentPtr doc, QString) { opened = std::move(doc); });
        QTRY_VERIFY(opened);
        QCOMPARE(opened->marks().size(), 1);
        QCOMPARE(opened->source().convertToFormat(image.format()), image);
    }
    void geometryAndLifetime() {
        for (QSize size : {QSize(230, 120), QSize(100, 185), QSize(1, 1)}) {
            QImage image(size, QImage::Format_ARGB32);
            image.fill(Qt::yellow);
            QString error;
            PinManager pins;
            pins.setFrameEnabled(true);
            const QPoint origin(120, 140);
            auto *pin = pins.add(image, origin, &error, false);
            QVERIFY2(pin, qPrintable(error));
            const auto handle = pin->handle();
            checkFrame(handle);
            QCOMPARE(bounds(handle), QRect(origin, size));
            // At a monitor boundary a single strip can receive a DPI change
            // before its owner. It must ignore the independently scaled rect.
            RECT suggested{50, 30, 650, 430};
            for (HWND edge : strips(handle)) {
                QCOMPARE(SendMessageW(edge, WM_NCHITTEST, 0, 0), LRESULT(HTTRANSPARENT));
                QCOMPARE(SendMessageW(edge, WM_MOUSEACTIVATE, 0, 0), LRESULT(MA_NOACTIVATE));
                const auto before = bounds(edge);
                SendMessageW(edge, WM_DPICHANGED, MAKELONG(192, 192),
                             reinterpret_cast<LPARAM>(&suggested));
                QCOMPARE(bounds(edge), before);
            }
            SendMessageW(handle, WM_DPICHANGED, MAKELONG(144, 144),
                         reinterpret_cast<LPARAM>(&suggested));
            QCOMPARE(bounds(handle), QRect(origin, size));
            checkFrame(handle);
            pin->setTopmost(false);
            QVERIFY(strips(handle).isEmpty());
            pin->setTopmost(true);
            checkFrame(handle);
            QVERIFY(pin->setZoom(1.5, origin, &error));
            checkFrame(handle);
            QCOMPARE(bounds(handle), QRect(origin, size * 1.5));
            QVERIFY(SetWindowPos(handle, nullptr, 183, 219, 0, 0,
                                 SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER));
            checkFrame(handle);
            ShowWindow(handle, SW_HIDE);
            QVERIFY(strips(handle).isEmpty());
            ShowWindow(handle, SW_SHOWNOACTIVATE);
            checkFrame(handle);
            QCOMPARE(pin->original(), image);
            QCOMPARE(pin->document()->render().convertToFormat(image.format()), image);
            const auto finalEdges = strips(handle);
            pins.closeAll();
            for (HWND edge : finalEdges) {
                QVERIFY(!IsWindow(edge));
            }
        }
    }

    void livePreferenceAppliesToAllPins() {
        QImage image(90, 64, QImage::Format_ARGB32);
        image.fill(Qt::yellow);
        QString error;
        PinManager pins;
        QVERIFY(!pins.frameEnabled());
        auto *first = pins.add(image, QPoint(120, 140), &error, false);
        QVERIFY2(first, qPrintable(error));
        QVERIFY(strips(first->handle()).isEmpty());
        pins.setFrameEnabled(true);
        QVERIFY(pins.frameEnabled());
        checkFrame(first->handle());
        auto *second = pins.add(image, QPoint(320, 140), &error, false);
        QVERIFY2(second, qPrintable(error));
        checkFrame(second->handle());
        pins.setFrameEnabled(false);
        QVERIFY(!pins.frameEnabled());
        QVERIFY(strips(first->handle()).isEmpty());
        QVERIFY(strips(second->handle()).isEmpty());
        QVERIFY(first->setZoom(1.5, QPoint(120, 140), &error));
        QVERIFY(strips(first->handle()).isEmpty());
        auto *third = pins.add(image, QPoint(120, 320), &error, false);
        QVERIFY2(third, qPrintable(error));
        QVERIFY(strips(third->handle()).isEmpty());
        pins.setFrameEnabled(true);
        checkFrame(first->handle());
        checkFrame(second->handle());
        checkFrame(third->handle());
    }

    void outsideOnlyAndClickThrough() {
        QWidget board(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        board.setAttribute(Qt::WA_ShowWithoutActivating);
        board.setStyleSheet("background:#f2f4f7;");
        board.setGeometry(90, 90, 460, 340);
        board.show();
        QVERIFY(QTest::qWaitForWindowExposed(&board));
        const auto boardHandle = reinterpret_cast<HWND>(board.winId());
        QImage image(224, 128, QImage::Format_ARGB32);
        image.fill(QColor("#e64534"));
        image.setPixelColor(0, 0, Qt::transparent);
        PinManager pins;
        QVERIFY(!pins.frameEnabled());
        QString error;
        const auto origin = bounds(boardHandle).center() - QPoint(112, 64);
        auto *opened = pins.add(image, origin, &error, false);
        QVERIFY2(opened, qPrintable(error));
        auto &pin = *opened;
        QTest::qWait(60);
        const auto face = pin.physicalGeometry();
        const int pad = qRound(16 * std::clamp(GetDpiForWindow(pin.handle()) / 96., 1., 4.));
        const auto sample = face.adjusted(-pad, -pad, pad, pad);
        QVERIFY(bounds(boardHandle).contains(sample));
        const auto pixels = [&] {
            return captureDesktop({MonitorInfo{{}, sample, {}, nullptr}}).pixels;
        };
        const int x = sample.width() / 2;
        QVERIFY(strips(pin.handle()).isEmpty());
        const auto plain = pixels();
        QCOMPARE(plain.size(), sample.size());
        const int belowY = pad + face.height() + pad / 4;
        const QColor background("#f2f4f7");
        QCOMPARE(plain.pixelColor(x, pad - 1), background);
        QCOMPARE(plain.pixelColor(x, belowY), background);
        QCOMPARE(plain.pixelColor(x, pad), QColor("#e64534"));
        const auto original = pin.document()->render();
        pins.setFrameEnabled(true);
        QTest::qWait(50);
        checkFrame(pin.handle());
        const auto edges = strips(pin.handle());
        const auto full = pixels();
        QCOMPARE(full.size(), sample.size());
        QCOMPARE(pin.physicalGeometry(), face);
        QCOMPARE(pin.document()->render(), original);
        QCOMPARE(full.pixelColor(pad, pad), background);
        QCOMPARE(full.pixelColor(x, pad), QColor("#e64534"));
        const int stroke = full.pixelColor(x, pad - 1).red();
        const int below = full.pixelColor(x, belowY).red();
        QVERIFY(stroke < 200);
        QVERIFY(below > stroke && below < 237);
        QCOMPARE(WindowFromPoint({face.center().x(), face.top() - 1}), boardHandle);
        pin.setInputTransparent(true);
        pins.setFrameEnabled(false);
        QVERIFY(strips(pin.handle()).isEmpty());
        for (HWND edge : edges) {
            QVERIFY(!IsWindow(edge));
        }
        QTest::qWait(50);
        // Compare the whole sample, including all four sides and the transparent corner.
        QCOMPARE(pixels(), plain);
        QCOMPARE(pin.physicalGeometry(), face);
        QCOMPARE(pin.document()->render(), original);
        QVERIFY(pin.inputTransparent());
        QCOMPARE(WindowFromPoint({face.center().x(), face.top() - 1}), boardHandle);
        QCOMPARE(WindowFromPoint({face.center().x(), face.center().y()}), boardHandle);
        pins.setFrameEnabled(true);
        checkFrame(pin.handle());
        QVERIFY(pin.inputTransparent());
        QCOMPARE(WindowFromPoint({face.center().x(), face.center().y()}), boardHandle);
        QVERIFY(pin.setOpacity(.5, &error));
        QTest::qWait(40);
        const auto half = pixels();
        QCOMPARE(half.size(), sample.size());
        QVERIFY(qAbs(half.pixelColor(x, pad - 1).red() - (stroke + background.red()) / 2) <= 3);
        QVERIFY(qAbs(half.pixelColor(x, belowY).red() - (below + background.red()) / 2) <= 3);
        pin.setTopmost(false);
        QTest::qWait(40);
        const auto off = pixels();
        QCOMPARE(off.size(), sample.size());
        QCOMPARE(off.pixelColor(x, pad - 1), background);
        QCOMPARE(off.pixelColor(x, belowY), background);
        pins.closeAll();
        // Newly created pins inherit the live preference, including after a restore.
        QVERIFY2(pins.add(image, origin, &error, false), qPrintable(error));
        QTest::qWait(50);
        QCOMPARE(pixels(), full);
    }
};

int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    PinFrameTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_pinframe.moc"
