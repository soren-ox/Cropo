#include "appearance.h"
#include "core.h"
#include <QApplication>
#include <QDir>
#include <QPainter>
#include <QTest>
#include <dwmapi.h>

// DWM casts a soft shadow into transparent corners of rounded Acrylic HWNDs.
// Accept only bounded, neutral darkening: never a white leak or a black rim.
static bool softShadow(QColor actual, QColor backdrop) {
    const double scale = double(actual.red() * backdrop.red() + actual.green() * backdrop.green() +
                                actual.blue() * backdrop.blue()) /
                         (backdrop.red() * backdrop.red() + backdrop.green() * backdrop.green() +
                          backdrop.blue() * backdrop.blue());
    return scale >= 0.80 && scale <= 1.015 &&
           std::abs(actual.red() - scale * backdrop.red()) <= 3 &&
           std::abs(actual.green() - scale * backdrop.green()) <= 3 &&
           std::abs(actual.blue() - scale * backdrop.blue()) <= 3;
}

class NativeSurfaceTests : public QObject {
    Q_OBJECT
  private slots:
    void roundedEdgeCoverage_data() {
        QTest::addColumn<bool>("dialog");
        QTest::addColumn<QColor>("backdrop");
        for (bool dialog : {false, true}) {
            for (const auto color :
                 {QColor("#000000"), QColor("#ffffff"), QColor("#73b9d2"), QColor("#294568")}) {
                QTest::newRow(
                    qPrintable(QString("%1-%2").arg(dialog ? "panel" : "menu", color.name())))
                    << dialog << color;
            }
        }
    }
    void roundedEdgeCoverage() {
        QFETCH(bool, dialog);
        QFETCH(QColor, backdrop);
        Appearance::setOptions({true, false, false});
        QWidget fixture(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                                     Qt::WindowDoesNotAcceptFocus);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.setStyleSheet(QString("background:%1;").arg(backdrop.name()));
        fixture.setGeometry(40, 40, 640, 480);
        fixture.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture));
        QTest::qWait(250);
        DwmFlush();
        RoundedDialog panel;
        SurfaceMenu menu;
        menu.addAction(QStringLiteral("开始截图\tF1"));
        menu.addAction(QStringLiteral("从剪贴板贴图"));
        menu.adjustSize();
        panel.resize(220, 180);
        QWidget *surface = dialog ? static_cast<QWidget *>(&panel) : static_cast<QWidget *>(&menu);
        surface->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                                Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        surface->setAttribute(Qt::WA_ShowWithoutActivating);
        surface->move(90, 90);
        surface->show();
        QVERIFY(QTest::qWaitForWindowExposed(surface));
        QTest::qWait(300);
        DwmFlush();
        QVERIFY(!surface->property("nativeGlass").toBool());
        QVERIFY(surface->property("clearGlass").toBool());
        const auto hwnd = reinterpret_cast<HWND>(surface->winId());
        RECT r{};
        QVERIFY(GetWindowRect(hwnd, &r));
        const auto monitors = enumerateMonitors(nullptr);
        const QRect area(r.left, r.top, r.right - r.left, r.bottom - r.top);
        const auto image = cropFrame(captureDesktop(monitors), area);
        QVERIFY(!image.isNull());
        auto mask = surface->grab().toImage();
        mask.setDevicePixelRatio(1);
        QCOMPARE(mask.size(), image.size());
        const int extent = qCeil(Appearance::radius * surface->devicePixelRatioF());
        // One antialiased software curve now owns the entire window shape.
        for (int x : {0, mask.width() - 1}) {
            QCOMPARE(mask.pixelColor(x, 0).alpha(), 0);
            QCOMPARE(mask.pixelColor(x, mask.height() - 1).alpha(), 0);
        }
        QVERIFY(mask.pixelColor(mask.width() / 2, 0).alpha() > 20);
        QVERIFY(mask.pixelColor(mask.width() / 2, mask.height() - 1).alpha() > 20);
        QImage coverage(mask.size(), QImage::Format_ARGB32_Premultiplied);
        coverage.fill(Qt::transparent);
        {
            QPainter p(&coverage);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawRoundedRect(QRectF(coverage.rect()), extent, extent);
        }
        auto error = [&](const QImage &pixels) {
            int worst = 0, count = 0;
            for (const auto start :
                 {QPoint(), QPoint(image.width() - extent, 0), QPoint(0, image.height() - extent),
                  QPoint(image.width() - extent, image.height() - extent)}) {
                for (int y = 0; y < extent; ++y) {
                    for (int x = 0; x < extent; ++x) {
                        const auto point = start + QPoint(x, y);
                        const int alpha = coverage.pixelColor(point).alpha();
                        if (alpha < 20 || alpha > 235) {
                            continue;
                        }
                        const auto actual = pixels.pixelColor(point);
                        for (int channel = 0; channel < 3; ++channel) {
                            const int base = channel == 0   ? backdrop.red()
                                             : channel == 1 ? backdrop.green()
                                                            : backdrop.blue();
                            // R24 places x=width-4 inside the corner for many more rows
                            // than the old R8 DWM clip. Use the centre above/below the
                            // text, then the blank gap before the title until y=radius.
                            const int edgeDistance =
                                std::min(point.y(), pixels.height() - 1 - point.y());
                            const int sampleX =
                                edgeDistance < qRound(8 * surface->devicePixelRatioF())
                                    ? pixels.width() / 2
                                    : qRound(38 * surface->devicePixelRatioF());
                            const auto face = pixels.pixelColor(sampleX, point.y());
                            const int full = channel == 0   ? face.red()
                                             : channel == 1 ? face.green()
                                                            : face.blue();
                            const int value = channel == 0   ? actual.red()
                                              : channel == 1 ? actual.green()
                                                             : actual.blue();
                            // DWM and Qt place arc samples independently. Keep a
                            // one-physical-pixel geometric envelope, as in the
                            // desktop fringe regression below.
                            int low = 255, high = 0;
                            for (int dy = -1; dy <= 1; ++dy) {
                                for (int dx = -1; dx <= 1; ++dx) {
                                    const auto adjacent = point + QPoint(dx, dy);
                                    if (!coverage.rect().contains(adjacent)) {
                                        continue;
                                    }
                                    const double fraction =
                                        coverage.pixelColor(adjacent).alpha() / 255.;
                                    // DWM's neutral shadow is also composited beneath
                                    // the arc. Use the same 20% shadow bound as the
                                    // outer-corner regression, rather than treating
                                    // every shadowed white pixel as lost AA coverage.
                                    const int predictedLow =
                                        qRound(base * 0.8 + (full - base * 0.8) * fraction);
                                    const int predictedHigh =
                                        qRound(base + (full - base) * fraction);
                                    low = std::min(low, predictedLow);
                                    high = std::max(high, predictedHigh);
                                }
                            }
                            worst = std::max(worst, std::max({0, low - value, value - high}));
                        }
                        ++count;
                    }
                }
            }
            return std::pair(worst, count);
        };
        const auto [worst, count] = error(image);
        QVERIFY(count >= 8);
        const QString folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QDir().mkpath(folder);
            QVERIFY(
                image.save(folder + QString("/smooth-edge-%1-%2.png")
                                        .arg(dialog ? "panel" : "menu", backdrop.name().mid(1))));
        }
        qInfo() << "fractional edge pixels" << count << "maximum coverage error" << worst;
        QVERIFY2(
            worst <= 20,
            qPrintable(
                QString("Fractional corner coverage lost: maximum channel error %1").arg(worst)));
        const auto region = CreateRectRgn(0, 0, 1, 1);
        const int type = GetWindowRgn(hwnd, region);
        DeleteObject(region);
        QCOMPARE(type, 0);
        Appearance::setOptions({});
    }
    void popupCompositesCorners_data() {
        QTest::addColumn<int>("kind");
        QTest::addColumn<QColor>("backdrop");
        for (int kind = 0; kind < 3; ++kind) {
            QTest::newRow(qPrintable(QString("menu-%1-light").arg(kind)))
                << kind << QColor("#73b9d2");
            QTest::newRow(qPrintable(QString("menu-%1-dark").arg(kind)))
                << kind << QColor("#294568");
        }
    }
    void popupCompositesCorners() {
        QFETCH(int, kind);
        QFETCH(QColor, backdrop);
        const auto monitors = enumerateMonitors(nullptr);
        QVERIFY(!monitors.isEmpty());
        QWidget fixture(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.setStyleSheet(QString("background:%1;").arg(backdrop.name()));
        fixture.setGeometry(
            QRect(monitors.first().logical.topLeft() + QPoint(40, 40), QSize(660, 480)));
        disableWindowTransitions(reinterpret_cast<HWND>(fixture.winId()));
        fixture.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture));
        // Exposure only confirms Qt's HWND. On a busy compositor the first
        // desktop frame can still contain the previous app, even after Flush.
        // Establish the actual colored fixture before testing popup corners.
        const auto fixtureReady = [&] {
            DwmFlush();
            RECT r{};
            if (!GetWindowRect(reinterpret_cast<HWND>(fixture.winId()), &r)) {
                return false;
            }
            const auto image = cropFrame(captureDesktop(monitors),
                                         QRect(r.left, r.top, r.right - r.left, r.bottom - r.top));
            if (image.isNull()) {
                return false;
            }
            for (const auto point :
                 {QPoint(10, 10), QPoint(image.width() - 11, 10), QPoint(10, image.height() - 11),
                  QPoint(image.width() - 11, image.height() - 11), image.rect().center()}) {
                const auto c = image.pixelColor(point);
                if (std::abs(c.red() - backdrop.red()) > 1 ||
                    std::abs(c.green() - backdrop.green()) > 1 ||
                    std::abs(c.blue() - backdrop.blue()) > 1) {
                    return false;
                }
            }
            return true;
        };
        QTRY_VERIFY_WITH_TIMEOUT(fixtureReady(), 8000);
        SurfaceMenu root(kind == 1 ? &fixture : nullptr);
        SurfaceMenu submenu(&root);
        SurfaceMenu *menu = kind == 2 ? &submenu : &root;
        // Geometry/compositor regression must not grab the user's input or
        // auto-dismiss when they work in another app. These remain real native
        // SurfaceMenu HWNDs; interactive popup behavior is covered separately.
        for (auto *w : {&root, &submenu}) {
            w->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                              Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
            w->setAttribute(Qt::WA_ShowWithoutActivating);
        }
        root.addAction(QStringLiteral("开始截图\tF1"));
        root.addAction(QStringLiteral("从剪贴板贴图"));
        if (kind == 2) {
            root.addMenu(&submenu);
            submenu.setTitle(QStringLiteral("外观与辅助功能"));
        }
        if (kind == 2) {
            submenu.addAction(QStringLiteral("减少动态效果"));
        }
        menu->addSeparator();
        menu->addAction(QStringLiteral("关闭菜单"));
        for (int cycle = 0; cycle < 3; ++cycle) {
            Appearance::setOptions({true, cycle == 1, false});
            // Exercise the nested menu HWND without opening the parent popup:
            // its delayed hover cascade can move this independently positioned
            // fixture during a desktop sample. Input/cascade behavior is separate.
            menu->ensurePolished();
            menu->adjustSize();
            menu->move(
                fixture.mapToGlobal(QPoint((kind == 2 ? 300 : 30) + cycle * 10, 30 + cycle * 10)));
            menu->show();
            QVERIFY(QTest::qWaitForWindowExposed(menu));
            QTest::qWait(60);
            DwmFlush();
            const auto hwnd = reinterpret_cast<HWND>(menu->winId());
            QVERIFY2(menu->isVisible() && IsWindowVisible(hwnd),
                     "Popup closed before desktop sampling");
            RECT r{};
            QVERIFY(GetWindowRect(hwnd, &r));
            const QRect area(r.left, r.top, r.right - r.left, r.bottom - r.top);
            auto nativeRegion = CreateRectRgn(0, 0, 1, 1);
            qInfo() << "native region" << GetWindowRgn(hwnd, nativeRegion) << "includes origin"
                    << bool(PtInRegion(nativeRegion, 0, 0));
            DeleteObject(nativeRegion);
            const auto desktop = captureDesktop(monitors);
            QVERIFY2(desktop.valid(), qPrintable(desktop.error));
            QVERIFY2(menu->isVisible() && IsWindowVisible(hwnd),
                     "Popup closed during desktop sampling");
            const auto composited = cropFrame(desktop, area);
            QVERIFY(!composited.isNull());
            const QString folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
            if (!folder.isEmpty()) {
                QDir().mkpath(folder);
                QVERIFY(composited.save(folder + QString("/native-menu-%1-%2-%3.png")
                                                     .arg(kind)
                                                     .arg(backdrop.name().mid(1))
                                                     .arg(cycle)));
            }
            qInfo() << "kind" << kind << "cycle" << cycle << "DPR" << menu->devicePixelRatioF()
                    << "frameless" << bool(menu->windowFlags() & Qt::FramelessWindowHint)
                    << "layered" << bool(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED)
                    << "visible" << menu->isVisible() << "native-visible"
                    << bool(IsWindowVisible(hwnd)) << "corner" << composited.pixelColor(0, 0)
                    << "backdrop" << backdrop;
            // Verify desktop composition, not just the alpha in QWidget::grab().
            // Only fully exterior pixels are required to be identical.
            // The first fractional pixel belongs to the antialias band.
            const double physicalRadius =
                menu->property("nativeGlass").toBool()
                    ? menu->property("nativeCornerRadius").toDouble() * menu->devicePixelRatioF()
                    : Appearance::radius * menu->devicePixelRatioF();
            const int clearExtent = std::max(1, qFloor(physicalRadius * (1 - std::sqrt(0.5))));
            for (const auto corner :
                 {QPoint(0, 0), QPoint(composited.width() - clearExtent, 0),
                  QPoint(0, composited.height() - clearExtent),
                  QPoint(composited.width() - clearExtent, composited.height() - clearExtent)}) {
                for (int y = 0; y < clearExtent; ++y) {
                    for (int x = 0; x < clearExtent; ++x) {
                        const auto actual = composited.pixelColor(corner + QPoint(x, y));
                        // Desktop capture can round the solid fixture by one channel level.
                        const bool sameBackdrop =
                            std::abs(actual.red() - backdrop.red()) <= 1 &&
                            std::abs(actual.green() - backdrop.green()) <= 1 &&
                            std::abs(actual.blue() - backdrop.blue()) <= 1;
                        QVERIFY2(menu->property("nativeGlass").toBool()
                                     ? softShadow(actual, backdrop)
                                     : sameBackdrop,
                                 qPrintable(QString("Outer corner %1 differs from backdrop %2")
                                                .arg(actual.name(), backdrop.name())));
                    }
                }
            }
            auto surface =
                menu->grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
            surface.setDevicePixelRatio(1); // Compare in physical desktop pixels.
            QCOMPARE(surface.size(), composited.size());
            QImage expected(surface.size(), QImage::Format_ARGB32_Premultiplied);
            expected.fill(backdrop);
            {
                QPainter painter(&expected);
                painter.drawImage(0, 0, surface);
            }
            const auto center = QPoint(composited.width() / 2,
                                       composited.height() - qRound(5 * menu->devicePixelRatioF()));
            const int alpha = surface.pixelColor(center).alpha();
            if (cycle == 1 || Appearance::options().reducedTransparency ||
                Appearance::options().highContrast) {
                QCOMPARE(alpha, 255);
            } else {
                QVERIFY(alpha >= 30 && alpha < 255); // A non-opaque live clear layer.
            }
            const auto actual = composited.pixelColor(center), wanted = expected.pixelColor(center);
            const bool nativeGlass = menu->property("nativeGlass").toBool();
            QVERIFY2(nativeGlass || (std::abs(actual.red() - wanted.red()) <= 3 &&
                                     std::abs(actual.green() - wanted.green()) <= 3 &&
                                     std::abs(actual.blue() - wanted.blue()) <= 3),
                     qPrintable(QString("Glass tint differs: desktop %1, expected %2")
                                    .arg(actual.name(), wanted.name())));
            // Inspect the actual corner band. On DWM windows the configured
            // software radius is unrelated to the real Windows clip.
            const int extent = qCeil(physicalRadius + menu->devicePixelRatioF());
            for (const auto corner :
                 {QPoint(0, 0), QPoint(composited.width() - extent, 0),
                  QPoint(0, composited.height() - extent),
                  QPoint(composited.width() - extent, composited.height() - extent)}) {
                for (int y = 0; y < extent; ++y) {
                    for (int x = 0; x < extent; ++x) {
                        const auto point = corner + QPoint(x, y);
                        const auto a = composited.pixelColor(point), e = expected.pixelColor(point);
                        bool clearCorner = surface.pixelColor(point).alpha() == 0;
                        // DWM and Qt rasterize their matching curve independently.
                        // Allow only a one-physical-pixel antialias transition band.
                        if (nativeGlass && clearCorner) {
                            for (int dy = -1; dy <= 1; ++dy) {
                                for (int dx = -1; dx <= 1; ++dx) {
                                    const QPoint adjacent = point + QPoint(dx, dy);
                                    if (surface.rect().contains(adjacent) &&
                                        surface.pixelColor(adjacent).alpha() > 0) {
                                        clearCorner = false;
                                    }
                                }
                            }
                        }
                        const int tolerance = 3;
                        const bool matches = std::abs(a.red() - e.red()) <= tolerance &&
                                             std::abs(a.green() - e.green()) <= tolerance &&
                                             std::abs(a.blue() - e.blue()) <= tolerance;
                        const bool cleanNativeRim =
                            a != QColor(Qt::black) && a != QColor(Qt::white) &&
                            a.lightness() >= std::min(backdrop.lightness(), 150) - 20;
                        QVERIFY2(
                            nativeGlass
                                ? (softShadow(a, backdrop) || (!clearCorner && cleanNativeRim))
                                : matches,
                            qPrintable(QString("Corner fringe at %1,%2: desktop %3, expected %4")
                                           .arg(point.x())
                                           .arg(point.y())
                                           .arg(a.name(), e.name())));
                    }
                }
            }
            menu->hide();
            root.hide();
            QTest::qWait(20);
            DwmFlush();
            const auto restored = cropFrame(captureDesktop(monitors), area);
            for (int y = 0; y < restored.height(); ++y) {
                for (int x = 0; x < restored.width(); ++x) {
                    const auto c = restored.pixelColor(x, y);
                    QVERIFY2(std::abs(c.red() - backdrop.red()) <= 1 &&
                                 std::abs(c.green() - backdrop.green()) <= 1 &&
                                 std::abs(c.blue() - backdrop.blue()) <= 1,
                             "Hidden popup left visible pixels behind");
                }
            }
        }
        Appearance::setOptions({});
    }
};
int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setStyle("Fusion");
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu, false);
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, false);
    NativeSurfaceTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_surfaces.moc"
