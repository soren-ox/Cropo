#include "pins.h"
#include <QApplication>
#include <QRegion>
#include <QTest>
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
