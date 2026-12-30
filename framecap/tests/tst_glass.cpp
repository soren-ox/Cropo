#include "appearance.h"
#include "appearance_shadow.h"
#include "liquidcontrols.h"
#include "core.h"
#include "editor.h"
#include "optics.h"
#include <QtTest>
#include <QPainter>
#include <QVBoxLayout>
#include <QLabel>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QGraphicsOpacityEffect>
#include <QScopeGuard>
#include <QScreen>
#include <QStandardItemModel>
#include <dwmapi.h>

namespace {
class Pattern : public QWidget {
  public:
    bool alternate = false;
    Pattern() : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint) {
        setAttribute(Qt::WA_ShowWithoutActivating);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#1688db"));
        for (int x = 0; x < width(); x += 12) {
            p.fillRect(x, 0, 6, height(), QColor("#e95363"));
        }
        p.fillRect(0, height() / 2, width() / 2, height() / 2,
                   QColor(alternate ? "#007aff" : "#ff453a"));
        p.fillRect(width() / 2, height() / 2, width() / 2, height() / 2, QColor("#007aff"));
    }
};

// Only inspect this test's own, same-thread layered popups. Querying HWNDs
// also catches a hidden, leaked window that a screenshot would miss.
QList<HWND> attachedShadows(HWND owner) {
    struct Search {
        HWND owner;
        QList<HWND> windows;
    } search{owner, {}};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM data) -> BOOL {
        auto &found = *reinterpret_cast<Search *>(data);
        if (GetWindow(hwnd, GW_OWNER) == found.owner &&
            (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED)) {
            found.windows.append(hwnd);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.windows;
}

} // namespace
class GlassTests : public QObject {
    Q_OBJECT
  private slots:
    void menuAndFrozenToolbarStayReadable_data() {
        QTest::addColumn<bool>("native");
        QTest::addColumn<QColor>("background");
        for (bool native : {false, true}) {
            for (const auto color : {QColor(Qt::black), QColor(Qt::white)}) {
                QTest::newRow(
                    qPrintable(QString("%1-%2").arg(native ? "menu" : "toolbar", color.name())))
                    << native << color;
            }
        }
    }
    void menuAndFrozenToolbarStayReadable() {
        QFETCH(bool, native);
        QFETCH(QColor, background);
        Appearance::setOptions({true, false, false});
        QWidget fixture(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                                     Qt::WindowDoesNotAcceptFocus);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.setStyleSheet(QString("background:%1").arg(background.name()));
        fixture.setGeometry(40, 40, 740, 540);
        fixture.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture));
        SurfaceMenu menu;
        menu.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                            Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        menu.setAttribute(Qt::WA_ShowWithoutActivating);
        menu.addAction(QStringLiteral("开始截图\tF1"));
        menu.addAction(QStringLiteral("从剪贴板贴图"));
        auto *disabled = menu.addAction(QStringLiteral("恢复所有贴图操作 (0)"));
        disabled->setEnabled(false);
        menu.addSeparator();
        menu.addAction(QStringLiteral("历史与分组…"));
        menu.addAction(QStringLiteral("退出 Cropo"));
        menu.adjustSize();
        AnnotationCanvas canvas;
        QImage content(240, 180, QImage::Format_RGB32);
        content.fill(background);
        canvas.setDocument(std::make_shared<AnnotationDocument>(content));
        EditorBar bar(&canvas);
        bar.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                           Qt::WindowDoesNotAcceptFocus);
        bar.setAttribute(Qt::WA_ShowWithoutActivating);
        bar.resize(bar.sizeHint());
        bar.setDimensions({803, 577});
        QImage frozen(bar.size(), QImage::Format_RGB32);
        frozen.fill(background);
        bar.setBackdrop(frozen);
        QWidget *surface = native ? static_cast<QWidget *>(&menu) : static_cast<QWidget *>(&bar);
        surface->move(80, 80);
        if (native) {
            menu.show();
        } else {
            bar.reveal();
        }
        QVERIFY(QTest::qWaitForWindowExposed(surface));
        QTest::qWait(300);
        DwmFlush();
        RECT rect{};
        GetWindowRect(reinterpret_cast<HWND>(surface->winId()), &rect);
        const auto image =
            cropFrame(captureDesktop(enumerateMonitors(nullptr)),
                      {rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top});
        QVERIFY(!image.isNull());
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QVERIFY(
                image.save(folder + QString("/readability-%1-%2.png")
                                        .arg(native ? "menu" : "toolbar",
                                             background == QColor(Qt::white) ? "white" : "black")));
        }
        auto luminance = [](QColor c) {
            auto linear = [](int value) {
                double s = value / 255.;
                return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linear(c.red()) + 0.7152 * linear(c.green()) +
                   0.0722 * linear(c.blue());
        };
        const auto base = image.pixelColor(
            image.width() - qRound(14 * surface->devicePixelRatioF()), image.height() / 2);
        const QColor ink(native ? (menu.property("liquidLevel").isValid() &&
                                           menu.property("liquidLevel").toInt() < 147
                                       ? "#eff7ff"
                                       : Appearance::Design::ink)
                         : bar.property("lightBackdropInk").toBool()
                             ? Appearance::Design::toolbarLightInk
                             : Appearance::Design::toolbarDarkInk);
        const double foreground = luminance(ink);
        const double behind = luminance(base);
        const double ratio =
            (std::max(foreground, behind) + 0.05) / (std::min(foreground, behind) + 0.05);
        QVERIFY2(ratio >= 4.5,
                 qPrintable(QString("%1 on %2: surface %3 has only %4:1 text contrast")
                                .arg(native ? "menu" : "toolbar", background.name(), base.name())
                                .arg(ratio)));
        if (background == QColor(Qt::white)) {
            QVERIFY2(base.red() >= 225 && base.green() >= 225 && base.blue() >= 225,
                     "White desktop must not become dark gray glass");
        }
        // A blank center column at the top must not contain alternating frame,
        // highlight and second-frame rails. Permit one smooth edge transition.
        int turns = 0;
        double previous = luminance(image.pixelColor(image.width() / 2, 0));
        int direction = 0;
        for (int y = 1; y < qRound(6 * surface->devicePixelRatioF()); ++y) {
            double next = luminance(image.pixelColor(image.width() / 2, y));
            int slope = next > previous + 0.015 ? 1 : next < previous - 0.015 ? -1 : 0;
            if (slope && direction && slope != direction) {
                ++turns;
            }
            if (slope) {
                direction = slope;
            }
            previous = next;
        }
        QVERIFY2(turns <= 1, "Multiple alternating top-edge rails");
        surface->hide();
        Appearance::setOptions({});
    }
    void cardTintKeepsDarkInkAtAllLevels() {
        GlassSurface bar;
        bar.resize(420, 86);
        bar.show();
        QImage img(bar.size(), QImage::Format_RGB32);
        img.fill(Qt::black);
        bar.setBackdrop(img);
        for (double v : {1., .5, 0., .5, 1.}) {
            Appearance::setOptions({true, false, false, 0, v});
            auto face = bar.grab().toImage();
            auto c = face.pixelColor(face.rect().center());
            QVERIFY(!bar.property("lightBackdropInk").toBool());
            QVERIFY(c.red() >= 215);
            if (v > 0 && Appearance::options().transparency > 0) {
                QVERIFY(std::abs(c.red() - qRound(255 * (1 - .15 * v))) <= 2);
            } else {
                QCOMPARE(c.alpha(), 255);
            }
        }
        Appearance::setOptions({});
    }
    void contactDoesNotFollowMouseAndClearsOnCancel() {
        Appearance::setOptions({});
        if (Appearance::options().reducedMotion) {
            QSKIP("system animation disabled");
        }
        RoundedDialog dialog;
        dialog.resize(300, 170);
        ActionButton b("test", &dialog);
        b.setGeometry(24, 66, 220, 50);
        b.setObjectName("capture");
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("entranceAnimating").toBool(), 2000);
        auto send = [&](QPointF point, Qt::MouseButtons buttons) {
            QMouseEvent e(QEvent::MouseMove, point, b.mapToGlobal(point), Qt::NoButton, buttons,
                          Qt::NoModifier);
            QApplication::sendEvent(&b, &e);
        };
        send({30, 23}, Qt::NoButton);
        QVERIFY(!b.property("pressAnchor").isValid());
        QTest::mousePress(&b, Qt::LeftButton, Qt::NoModifier, {35, 15});
        QTest::qWait(105);
        send({185, 29}, Qt::LeftButton);
        QCOMPARE(b.property("pressAnchor").toPointF(), QPointF(35, 15));
        QVERIFY(!dialog.property("specular").isValid());
        QTest::mouseRelease(&b, Qt::LeftButton, Qt::NoModifier, {185, 29});
        QTRY_VERIFY_WITH_TIMEOUT(!b.property("pressAnchor").isValid(), 2000);
        QTest::mousePress(&b, Qt::LeftButton, Qt::NoModifier, {119, 22});
        QEvent lost(QEvent::WindowDeactivate);
        QApplication::sendEvent(&b, &lost);
        QVERIFY(!b.property("pressAnchor").isValid());
        QVERIFY(!b.property("interactionAnimating").toBool());
        QVERIFY(!b.isDown());
        QTest::mousePress(&b, Qt::LeftButton, Qt::NoModifier, {80, 20});
        send({90, 22}, Qt::NoButton);
        QVERIFY(!b.property("pressAnchor").isValid());
        QVERIFY(!b.isDown());
        QTest::mouseRelease(&b, Qt::LeftButton);
        b.hide();
        QVERIFY(!b.property("pressAnchor").isValid());
        dialog.hide();
        QVERIFY(!dialog.property("liquidPlate").isValid());
    }
    void sliderAndSwitchInput() {
        QWidget window;
        window.resize(500, 220);
        LiquidSlider slider("Motion", &window);
        slider.setGeometry(0, 0, 400, 68);
        LiquidSwitch toggle("Automatic", &window);
        toggle.move(0, 110);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::mouseClick(&slider, Qt::LeftButton, Qt::NoModifier, {200, 44});
        QCOMPARE(slider.value(), 50);
        QTest::keyClick(&slider, Qt::Key_Right);
        QCOMPARE(slider.value(), 51);
        QTest::keyClick(&slider, Qt::Key_End);
        QCOMPARE(slider.value(), 100);
        QTest::keyClick(&slider, Qt::Key_Home);
        QCOMPARE(slider.value(), 0);
        QTest::mousePress(&slider, Qt::LeftButton, Qt::NoModifier, {34, 44});
        QTest::mouseRelease(&slider, Qt::LeftButton, Qt::NoModifier, {366, 44});
        QCOMPARE(slider.value(), 100);
        QVERIFY(!slider.isSliderDown());
        QTest::keyClick(&toggle, Qt::Key_Space);
        QVERIFY(toggle.isChecked());
        QTest::keyClick(&toggle, Qt::Key_Return);
        QVERIFY(!toggle.isChecked());
        QTest::mousePress(&toggle, Qt::LeftButton, Qt::NoModifier, {32, 23});
        QMouseEvent move(QEvent::MouseMove, QPointF(58, 23), toggle.mapToGlobal(QPointF(58, 23)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&toggle, &move);
        QTest::mouseRelease(&toggle, Qt::LeftButton, Qt::NoModifier, {58, 23});
        QVERIFY(toggle.isChecked());
    }
    void glassHasNoShoulderSeams() {
        Appearance::setOptions({});
        for (double scale : {1., 1.25, 1.5, 2.}) {
            for (auto size : {QSize(144, 53), QSize(254, 35), QSize(564, 72), QSize(94, 44),
                              QSize(211, 134), QSize(92, 45), QSize(59, 37), QSize(76, 28)}) {
                for (auto glass : {Appearance::Glass::Clear, Appearance::Glass::Accent}) {
                    const int w = qRound(size.width() * scale), h = qRound(size.height() * scale);
                    double r = std::min(36., size.height() * .5);
                    QImage img(w, h, QImage::Format_RGB32);
                    img.setDevicePixelRatio(scale);
                    img.fill(QColor("#f5f5f7"));
                    QPainter p(&img);
                    Appearance::drawGlass(p, QRectF(0, 0, w / scale, h / scale), r, glass, 0, {},
                                          Appearance::Rim::Window);
                    p.end();
                    for (int shoulder : {qRound(r * scale), w - qRound(r * scale)}) {
                        for (int y = 2; y < h - 2; ++y) {
                            auto a = img.pixelColor(shoulder - 1, y),
                                 b = img.pixelColor(shoulder, y);
                            int step = std::max({std::abs(a.red() - b.red()),
                                                 std::abs(a.green() - b.green()),
                                                 std::abs(a.blue() - b.blue())});
                            QVERIFY2(step <= 8, qPrintable(QString("%1x%2 x=%3 y=%4 step=%5")
                                                               .arg(w)
                                                               .arg(h)
                                                               .arg(shoulder)
                                                               .arg(y)
                                                               .arg(step)));
                        }
                    }
                }
            }
        }
    }
    void cardBendsAndFiltersBackground() {
        QImage img(360, 200, QImage::Format_RGB32);
        img.fill(Qt::black);
        QPainter p(&img);
        p.fillRect(8, 0, 32, 200, Qt::white);
        for (int i = 130; i < 230; i += 2) {
            p.fillRect(i, 0, 1, 200, Qt::white);
        }
        p.end();
        for (auto backend : {Optics::Backend::Preferred, Optics::Backend::Software}) {
            bool gpu = false;
            auto face = Optics::render(img, img.rect(), img.size(), 28, true, &gpu, backend,
                                       Optics::Profile::Card, 1.);
            qInfo() << "Card hardware" << gpu;
            QVERIFY(!face.isNull());
            QVERIFY(face.pixelColor(1, 100).red() > 120);
            QVERIFY(face.pixelColor(60, 100).red() < 5);
            QVERIFY(std::abs(face.pixelColor(180, 100).red() - 128) < 55);
        }
    }
    void cardTextureCropsRelightsAndResizes() {
        if (qEnvironmentVariableIsSet("CROPO_SOFTWARE_GLASS"))
            QSKIP("Desktop GPU glass is disabled");
        Optics::CardTexture texture;
        Optics::CardTexture::warmUp();
        const QSize initial(320, 192);
        HDC dc = nullptr;
        // Shader compilation is asynchronous. Skip only before the first successful acquisition.
        if (!QTest::qWaitFor([&] { return dc || (dc = texture.beginCopy(initial)); }, 3000))
            QSKIP("D3D11 GDI-compatible card textures are unavailable");
        const auto release = qScopeGuard([&] { if (dc) texture.endCopy(); });
        auto fill = [](HDC target, RECT rect, COLORREF color) {
            const auto brush = CreateSolidBrush(color);
            if (!brush) return false;
            const bool painted = FillRect(target, &rect, brush) != 0;
            DeleteObject(brush);
            return painted;
        };
        // Reverse the colours on reuse, then change both the input and output dimensions.
        for (int i = 0; i < 3; ++i) {
            const QSize size = i == 2 ? QSize(400, 224) : initial;
            const QSize output = i == 2 ? QSize(100, 72) : QSize(96, 64);
            const int half = size.width() / 2;
            const QRect left(0, 0, half, size.height()), right = left.translated(half, 0);
            auto draw = [&](QRect crop, QPointF light) {
                return texture.render(crop, output, 18., 2., light);
            };
            const QPointF nearLeft(.12, .5), nearRight(.88, .5);
            if (i) dc = texture.beginCopy(size);
            QVERIFY(dc);
            QVERIFY(!texture.beginCopy(size));
            QVERIFY(draw(left, nearLeft).isNull());
            const auto red = RGB(176, 90, 90), blue = RGB(90, 90, 176);
            QVERIFY(fill(dc, {0, 0, half, size.height()}, i == 1 ? blue : red));
            QVERIFY(fill(dc, {half, 0, size.width(), size.height()}, i == 1 ? red : blue));
            QVERIFY(texture.endCopy());
            dc = nullptr;
            QVERIFY(!texture.endCopy());
            QVERIFY(draw(left.translated(-1, 0), nearLeft).isNull());
            QVERIFY(draw(right.translated(1, 0), nearLeft).isNull());
            QVERIFY(draw(left.translated(0, -1), nearLeft).isNull());
            QVERIFY(draw(right.translated(0, 1), nearLeft).isNull());

            const auto a = draw(left, nearLeft);
            const auto b = draw(right, nearLeft);
            const auto relit = draw(left, nearRight);
            QCOMPARE(a.size(), output);
            QCOMPARE(b.size(), output);
            QCOMPARE(relit.size(), output);
            const auto center = a.rect().center();
            const auto l = a.pixelColor(center), r = b.pixelColor(center);
            const int sign = i == 1 ? -1 : 1;
            QVERIFY(sign * (l.red() - l.blue()) > 80);
            QVERIFY(sign * (r.blue() - r.red()) > 80);
            QCOMPARE(relit.pixelColor(center), l);
            const int y = center.y(), x = output.width() - 2;
            QVERIFY(a.pixelColor(1, y).green() > relit.pixelColor(1, y).green() + 3);
            QVERIFY(relit.pixelColor(x, y).green() > a.pixelColor(x, y).green() + 3);
        }
    }
    void animatedSurfaceHideRestoresWholeBackdropImmediately() {
        Appearance::setOptions({});
        QWidget fixture(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.setStyleSheet("background:#496785;");
        fixture.setGeometry(100, 100, 600, 420);
        fixture.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture));
        QTest::qWait(60);
        DwmFlush();
        const auto monitors = enumerateMonitors(nullptr);
        RECT rect{};
        GetWindowRect(reinterpret_cast<HWND>(fixture.winId()), &rect);
        const QRect area(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
        const auto before = cropFrame(captureDesktop(monitors), area);
        QVERIFY(!before.isNull());
        RoundedDialog surface;
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setWindowFlags(surface.windowFlags() | Qt::WindowStaysOnTopHint);
        surface.setGeometry(140, 140, 240, 260);
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        QTest::qWait(80);
        if (!Appearance::options().reducedMotion) {
            QVERIFY(surface.windowOpacity() > 0.12 && surface.windowOpacity() < 0.95);
        }
        surface.hide();
        QVERIFY(!IsWindowVisible(reinterpret_cast<HWND>(surface.winId())));
        QTest::qWait(20);
        DwmFlush();
        const auto after = cropFrame(captureDesktop(monitors), area);
        QVERIFY(after == before);
        Appearance::setOptions({});
    }
    void toolbarCastsShadowOnlyOutsideFaceAndSelection(){
        Appearance::setOptions({true,false,false});
        const auto restore=qScopeGuard([]{Appearance::setOptions({});});
        if(!Appearance::options().transparency)QSKIP("System transparency disabled");
        QImage layer(600,160,QImage::Format_ARGB32_Premultiplied);
        layer.fill(Qt::transparent);
        QPainter p(&layer);
        Appearance::drawToolbarShadow(p,QRect(32,28,528,90),QRect(90,108,120,40));
        p.end();
        QCOMPARE(qAlpha(layer.pixel(254,98)),0);
        QCOMPARE(qAlpha(layer.pixel(130,120)),0);
        QVERIFY(qAlpha(layer.pixel(280,121))>0);
        QCOMPARE(qAlpha(layer.pixel(280,153)),0);
    }
    void shadowProfileHasContinuousCorners_data() {
        QTest::addColumn<double>("scale");
        QTest::addColumn<QSize>("logical");
        for (int percent : {100, 125, 150, 175, 200}) {
            for (QSize sz : {QSize(181, 93), QSize(391, 229)}) {
                const auto id = QString("%1pct-%2x%3").arg(percent).arg(sz.width()).arg(sz.height());
                QTest::newRow(qPrintable(id)) << percent / 100. << sz;
            }
        }
    }
    void shadowProfileHasContinuousCorners() {
        QFETCH(double, scale);
        QFETCH(QSize, logical);
        const QSize face = logical * scale;
        const QImage image = Appearance::Detail::cardShadow(face, scale);
        QVERIFY(!image.isNull());
        const int pad = qCeil(100 * scale);
        QCOMPARE(image.size(), face + QSize(2 * pad, 2 * pad));
        const int w = image.width(), h = image.height();
        const double radius = Appearance::radius * scale;
        int peak = 0, inner = 0, asymmetry = 0, cutoff = 0;
        for (int y = 0; y < h; ++y) {
            const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            const double dy = std::max(0., pad + radius - std::min(y, h - y - 1) - .5);
            for (int x = 0; x <= (w - 1) / 2; ++x) {
                const int a = qAlpha(row[x]);
                asymmetry = std::max(asymmetry, std::abs(a - qAlpha(row[w - 1 - x])));
                peak = std::max(peak, a);
                if (x == 0 || y == 0 || y == h - 1) {
                    cutoff = std::max(cutoff, a);
                }
                const double dx = std::max(0., pad + radius - x - .5);
                if (dx * dx + dy * dy < radius * radius - .01) {
                    inner = std::max(inner, a);
                }
            }
        }
        QCOMPARE(asymmetry, 0);
        QCOMPARE(inner, 0);
        QCOMPARE(cutoff, 0);
        QVERIFY(peak >= 16 && peak <= 42);
        // Outside the antialiasing fringe the shadow should reach a plateau
        // smoothly at each corner. Check both the small and tiled paths.
        for (int y : {pad - 2, h - pad + 1}) {
            int previous = 0;
            for (int x = 0; x <= w / 2; ++x) {
                const int a = qAlpha(image.pixel(x, y));
                QVERIFY2(a >= previous && a - previous <= 2, "Break in the corner falloff");
                if (x > pad + qCeil(radius)) {
                    QCOMPARE(a, previous);
                }
                previous = a;
            }
            QVERIFY(previous > 0);
        }
        for (int direction : {-1, 1}) {
            int previous = 255;
            for (int d = 1; d < pad; ++d) {
                const int y = direction < 0 ? pad - 1 - d : h - pad + d;
                const int a = qAlpha(image.pixel(w / 2, y));
                QVERIFY2(a <= previous, "Unexpected second shadow band");
                previous = a;
            }
        }
        QVERIFY(qAlpha(image.pixel(w / 2, h - pad + 1)) >
                qAlpha(image.pixel(w / 2, pad - 2)));
        const int inset = pad + qCeil(radius + 27 * scale);
        for (int y = inset; y < h - inset; ++y) {
            QCOMPARE(image.pixel(pad - 2, y), image.pixel(pad - 2, h / 2));
        }
    }
    void shadowAppearsDuringEntrance_data() {
        QTest::addColumn<QString>("kind");
        for (const auto &kind : {"dialog", "menu", "comboOptions", "sideDialog", "downCombo"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }
    void shadowAppearsDuringEntrance() {
        QFETCH(QString, kind);
        Appearance::setOptions({});
        if (!Appearance::options().transparency || Appearance::options().reducedMotion)
            QSKIP("Motion or transparency disabled");
        QWidget fixture(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.setStyleSheet("background: white");
        fixture.setGeometry(50, 50, 540, 440);
        fixture.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture));
        RoundedDialog dialog;
        SurfaceMenu menu;
        const bool side = kind == "sideDialog";
        const bool down = kind == "downCombo";
        menu.setObjectName(down ? QStringLiteral("comboOptions") : kind);
        menu.addAction("One");
        menu.addAction("Two");
        menu.addAction("Three");
        QWidget &surface = (kind == "dialog" || side) ? static_cast<QWidget &>(dialog) : menu;
        surface.setWindowFlag(Qt::WindowStaysOnTopHint);
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setGeometry(160, 150, 240, 180);
        // Probe just outside the edge nearest the trigger. The opposite
        // edge can still be far from its final position during the spring.
        if (side) dialog.setProperty("growthSource", QRect(105, 230, 20, 20));
        if (&surface == &menu) menu.setProperty("growthSource", QRect(270, down ? 100 : 345, 20, 20));
        DwmFlush();
        QElapsedTimer elapsed;
        elapsed.start();
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        const auto exposed = elapsed.elapsed();
        const auto owner = reinterpret_cast<HWND>(surface.winId());
        QCOMPARE(attachedShadows(owner).size(), 1);
        RECT face{};
        QVERIFY(GetWindowRect(owner, &face));
        const auto dpr = surface.devicePixelRatioF();
        const int x = side ? face.left - qRound(3 * dpr) : (face.left + face.right) / 2;
        const int y = side ? (face.top + face.bottom) / 2
                           : down ? face.top - qRound(2 * dpr) : face.bottom + qRound(8 * dpr);
        const auto visible = [&] {
            const auto shadows = attachedShadows(owner);
            if (shadows.size() != 1 || !IsWindowVisible(shadows.first())) return false;
            DwmFlush();
            const HDC dc = GetDC(nullptr);
            const auto pixel = GetPixel(dc, x, y);
            ReleaseDC(nullptr, dc);
            return pixel != CLR_INVALID && GetRValue(pixel) < 254;
        };
        while (!visible() && elapsed.elapsed() < 2000) QTest::qWait(2);
        qInfo() << "exposed ms" << exposed << "shadow ms" << elapsed.elapsed()
                << "window opacity" << surface.windowOpacity();
        QVERIFY(visible());
        QVERIFY2(surface.property("entranceAnimating").toBool(), "Shadow waited for the spring");
        QVERIFY(surface.windowOpacity() < 1.);
        const HWND first = attachedShadows(owner).first();
        QTRY_VERIFY_WITH_TIMEOUT(!surface.property("entranceAnimating").toBool(), 2000);
        QCOMPARE(attachedShadows(owner), QList<HWND>{first});
        QVERIFY(visible());
        surface.hide();
        QVERIFY(attachedShadows(owner).isEmpty());
    }
    void closeMidShadowEntranceDoesNotResurrectPopup() {
        const auto restore=qScopeGuard([]{Appearance::setOptions({});});
        Appearance::setOptions({});
        if(!Appearance::options().transparency || Appearance::options().reducedMotion)
            QSKIP("Motion or transparency disabled");
        RoundedDialog surface;
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setGeometry(104,100,244,170);
        surface.setProperty("growthSource", QRect(50, 140, 30, 30));
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        HWND h=reinterpret_cast<HWND>(surface.winId());
        for(int n=0;n<4;++n){
            QCOMPARE(attachedShadows(h).size(),1);
            QVERIFY(surface.property("entranceAnimating").toBool());
            QTest::qWait(15);
            surface.move(105+2*n,101+n);
            surface.resize(244+n,170+n);
            surface.hide();
            QVERIFY(attachedShadows(h).isEmpty());
            surface.show();
            QTest::qWait(20);
            QCOMPARE(attachedShadows(h).size(),1);
        }
        surface.hide();
        QTest::qWait(180);
        QVERIFY(attachedShadows(h).isEmpty());
        // Exercise both completion and cancellation after the first DIB
        // allocation. Repeated entrances must not retain a bitmap or DC per show.
        const DWORD baseline = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        QVERIFY(baseline != 0);
        for (int i = 0; i < 8; ++i) {
            surface.show();
            QVERIFY(QTest::qWaitForWindowExposed(&surface));
            QCOMPARE(attachedShadows(h).size(), 1);
            if (i % 2) {
                QTRY_VERIFY_WITH_TIMEOUT(!surface.property("entranceAnimating").toBool(), 2000);
            } else {
                QTest::qWait(12);
            }
            surface.hide();
            QVERIFY(attachedShadows(h).isEmpty());
        }
        QTest::qWait(30);
        const DWORD remaining = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        qInfo() << "GDI objects before and after shadow entrances" << baseline << remaining;
        QVERIFY(remaining <= baseline + 2);
    }
    void shadowTracksRapidNativeChanges() {
        const auto restore = qScopeGuard([] { Appearance::setOptions({}); });
        Appearance::setOptions({true, false, false});
        if (Appearance::options().transparency <= 0) {
            QSKIP("System transparency is disabled");
        }
        constexpr auto flags = Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                               Qt::WindowDoesNotAcceptFocus | Qt::WindowStaysOnTopHint;
        QWidget fixture(nullptr, Qt::Tool | flags);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.setGeometry(50, 50, 550, 430);
        fixture.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture));
        const HWND ground = reinterpret_cast<HWND>(fixture.winId());
        HWND lastHalo = nullptr;
        {
            // Attach the real shadow by itself so the test never needs to
            // sample the desktop or issue global input.
            QWidget surface(nullptr, Qt::Dialog | flags);
            surface.setAttribute(Qt::WA_ShowWithoutActivating);
            Appearance::Detail::attachCardShadow(&surface);
            surface.setGeometry(154, 148, 227, 169);
            surface.show();
            QVERIFY(QTest::qWaitForWindowExposed(&surface));
            const HWND owner = reinterpret_cast<HWND>(surface.winId());
            const auto aligned = [&] {
                const auto shadows = attachedShadows(owner);
                if (shadows.size() != 1 || !IsWindowVisible(shadows.first())) {
                    return false;
                }
                RECT card{}, halo{};
                if (!GetWindowRect(owner, &card) || !GetWindowRect(shadows.first(), &halo)) {
                    return false;
                }
                InflateRect(&card, qCeil(100 * surface.devicePixelRatioF()),
                            qCeil(100 * surface.devicePixelRatioF()));
                return bool(EqualRect(&halo, &card));
            };
            QTRY_VERIFY_WITH_TIMEOUT(aligned(), 1500);
            for (int i = 0; i < 16; ++i) {
                surface.move(155 + 5 * i, 148 + 3 * i);
                if (i % 3 == 0) {
                    surface.resize(229 + 2 * i, 169 + i);
                }
                if (i % 4 == 3) {
                    QTRY_VERIFY_WITH_TIMEOUT(aligned(), 1500);
                }
            }
            RECT card{};
            QVERIFY(GetWindowRect(owner, &card));
            const LONG x = (card.left + card.right) / 2;
            const LONG y = (card.top + card.bottom) / 2;
            const LONG gap = qRound(8 * surface.devicePixelRatioF());
            QCOMPARE(WindowFromPoint(POINT{x, y}), owner);
            QCOMPARE(WindowFromPoint(POINT{x, card.bottom + gap}), ground);
            QCOMPARE(WindowFromPoint(POINT{card.left - gap, y}), ground);
            surface.showMinimized();
            QTRY_VERIFY_WITH_TIMEOUT(attachedShadows(owner).isEmpty(), 1500);
            surface.showNormal();
            QTRY_VERIFY_WITH_TIMEOUT(aligned(), 1500);
            surface.setProperty("entranceAnimating", true);
            QVERIFY(aligned());
            surface.setProperty("entranceAnimating", false);
            QVERIFY(aligned());
            surface.setProperty("captureExcluded", true);
            QVERIFY(attachedShadows(owner).isEmpty());
            surface.setProperty("captureExcluded", QVariant());
            QTRY_VERIFY_WITH_TIMEOUT(aligned(), 1500);
            Appearance::setOptions({true, false, false, 0., 0.});
            surface.update();
            QTRY_VERIFY_WITH_TIMEOUT(attachedShadows(owner).isEmpty(), 1500);
            Appearance::setOptions({true, false, false});
            surface.update();
            QTRY_VERIFY_WITH_TIMEOUT(aligned(), 1500);
            for (int i = 0; i < 5; ++i) {
                surface.move(155 + i * 8, 147 + i);
                surface.hide();
                QVERIFY(attachedShadows(owner).isEmpty());
                surface.show();
                QTRY_VERIFY_WITH_TIMEOUT(aligned(), 1500);
            }
            surface.hide();
            QTest::qWait(30); // Drain outstanding geometry callbacks.
            QVERIFY(attachedShadows(owner).isEmpty());
            surface.show();
            QTRY_VERIFY_WITH_TIMEOUT(aligned(), 1500);
            lastHalo = attachedShadows(owner).first();
        }
        QVERIFY(!IsWindow(lastHalo));
    }
    void shadowFollowsCardAndLeavesNoHitArea() {
        Appearance::setOptions({true, false, false});
        if (Appearance::options().transparency == 0) {
            QSKIP("System transparency is disabled");
        }
        QWidget fixture(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.setStyleSheet("background:#ececef");
        fixture.setGeometry(70, 70, 640, 490);
        fixture.show();
        QVERIFY(QTest::qWaitForWindowExposed(&fixture));
        QTest::qWait(130);
        DwmFlush();
        RECT rect{};
        const auto ground = reinterpret_cast<HWND>(fixture.winId());
        QVERIFY(GetWindowRect(ground, &rect));
        const QRect area(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
        const auto monitors = enumerateMonitors(nullptr);
        const auto before = cropFrame(captureDesktop(monitors), area);
        QVERIFY(!before.isNull());
        RoundedDialog surface;
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setWindowFlags(surface.windowFlags() | Qt::WindowStaysOnTopHint);
        surface.setGeometry(160, 150, 240, 200);
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        for (int cycle = 0; cycle < 2; ++cycle) {
            if (cycle) {
                surface.move(340, 188);
                surface.resize(258, 208);
            }
            QTest::qWait(300);
            DwmFlush();
            const auto card = reinterpret_cast<HWND>(surface.winId());
            RECT bounds{};
            QVERIFY(GetWindowRect(card, &bounds));
            const int x = (bounds.left + bounds.right) / 2;
            const int dy = qRound(9 * surface.devicePixelRatioF());
            const auto actual = cropFrame(captureDesktop(monitors), area);
            const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
            if (!folder.isEmpty()) {
                QVERIFY(actual.save(folder + QString("/shadow-%1.png").arg(cycle)));
            }
            auto falloff = [&](int y) {
                const QPoint point = QPoint(x, y) - area.topLeft();
                return qGray(before.pixel(point)) - qGray(actual.pixel(point));
            };
            const int below = falloff(bounds.bottom + dy);
            const int above = falloff(bounds.top - dy);
            qInfo() << "shadow" << cycle << "above" << above << "below" << below;
            QVERIFY(above >= 0 && above < below && below >= 12 && below < 40);
            QVERIFY(falloff(bounds.bottom + 6 * dy) < below);
            QCOMPARE(WindowFromPoint(POINT{x, bounds.bottom + dy}), ground);
            QCOMPARE(WindowFromPoint(POINT{x, bounds.top + dy}), card);
        }
        surface.hide();
        QTest::qWait(60);
        DwmFlush();
        QCOMPARE(cropFrame(captureDesktop(monitors), area), before);
        Appearance::setOptions({});
    }
    void nativeMoveDropsOldBackdrop_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("smoked");
        QTest::newRow("main") << QStringLiteral("alpinePanel") << false;
        QTest::newRow("launcher") << QStringLiteral("alpinePanel") << true;
        QTest::newRow("dialog") << QStringLiteral("dialog") << false;
    }
    void nativeMoveDropsOldBackdrop() {
        Appearance::setOptions({true, false, false});
        const auto reset = qScopeGuard([] { Appearance::setOptions({}); });
        if (Appearance::options().transparency <= 0) QSKIP("Windows transparency disabled");
        Pattern ground;
        ground.setGeometry(30, 30, 760, 420);
        ground.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ground));
        DwmFlush();
        QFETCH(QString, name);
        QFETCH(bool, smoked);
        RoundedDialog surface;
        surface.setObjectName(name);
        surface.setProperty("smokedGlass", smoked);
        surface.setWindowFlags(surface.windowFlags() | Qt::WindowStaysOnTopHint |
                               Qt::WindowDoesNotAcceptFocus);
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setGeometry(100, 268, 224, 138);
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        const auto hwnd = reinterpret_cast<HWND>(surface.winId());
        const auto material = [&] {
            const auto image = surface.property("liquidPlate").value<QImage>();
            return image.isNull() ? QColor() : image.pixelColor(image.rect().center());
        };
        const auto desktop = [&] {
            DwmFlush();
            RECT r{};
            if (!GetWindowRect(hwnd, &r)) return QColor();
            const HDC dc = GetDC(nullptr);
            const auto rgb = GetPixel(dc, (r.left + r.right) / 2, (r.top + r.bottom) / 2);
            ReleaseDC(nullptr, dc);
            return rgb == CLR_INVALID ? QColor() : QColor(GetRValue(rgb), GetGValue(rgb), GetBValue(rgb));
        };
        const auto red = [](QColor c) { return c.isValid() && c.red() > c.blue() + 30; };
        const auto blue = [](QColor c) { return c.isValid() && c.blue() > c.red() + 30; };
        QTRY_VERIFY_WITH_TIMEOUT(red(material()) && red(desktop()), 3000);
        const auto initial = material();
        if (smoked) QVERIFY(initial.lightness() < 110);
        SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        QCOMPARE(material(), initial);
        surface.move(460, 268);
        QCoreApplication::processEvents();
        const auto first = material();
        const auto screen = desktop();
        qInfo() << "red to blue, before release:" << initial << first << screen;
        QVERIFY(blue(first));
        if (smoked) QVERIFY(first.lightness() < 110);
        QVERIFY(qAbs(first.alpha() - initial.alpha()) <= 1);
        QTRY_VERIFY_WITH_TIMEOUT(blue(material()) && blue(desktop()), 1500);
        QVERIFY(surface.property("movingGlass").toBool());
        // Reverse without releasing. The blue image must also disappear.
        surface.move(100, 268);
        QCoreApplication::processEvents();
        qInfo() << "reverse before release" << material() << surface.property("liquidGeometry")
                << surface.property("dragTile").isValid();
        QVERIFY(red(material()));
        QVERIFY(qAbs(material().alpha() - initial.alpha()) <= 1);
        QTRY_VERIFY_WITH_TIMEOUT(red(material()) && red(desktop()), 1500);
        // Release in the same event turn as the final move, before any timer.
        surface.move(460, 268);
        SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
        QVERIFY(blue(material()));
        QVERIFY(!surface.property("dragTile").isValid());
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("liquidGeometry").toRect() == surface.geometry(), 1500);
        QTRY_VERIFY_WITH_TIMEOUT(blue(desktop()), 1500);
        if (smoked) QVERIFY(material().lightness() < 110);
        surface.hide();
    }
    void nativeMoveKeepsDetailAtDesktopCoordinates() {
        Appearance::setOptions({true, false, false});
        const auto reset = qScopeGuard([] { Appearance::setOptions({}); });
        if (Appearance::options().transparency <= 0) QSKIP("Windows transparency disabled");
        QWidget ground(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        ground.setAttribute(Qt::WA_ShowWithoutActivating);
        ground.setStyleSheet("background:#101010");
        ground.setGeometry(40, 40, 600, 400);
        QWidget stripe(&ground);
        stripe.setGeometry(200, 0, 400, 400);
        stripe.setStyleSheet("background:#787878");
        ground.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ground));
        DwmFlush();
        RoundedDialog surface;
        surface.setObjectName("alpinePanel");
        surface.setWindowFlag(Qt::WindowStaysOnTopHint);
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setGeometry(80, 110, 320, 200);
        surface.show();
        const auto plate = [&] { return surface.property("liquidPlate").value<QImage>(); };
        const auto light = [](const QImage &image, int x) {
            return qGray(image.pixelColor(x * image.width() / 4, image.height() / 2).rgb());
        };
        QTRY_VERIFY_WITH_TIMEOUT(!plate().isNull() && light(plate(), 3) - light(plate(), 1) > 20, 3000);
        const auto before = plate();
        const HWND hwnd = reinterpret_cast<HWND>(surface.winId());
        SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        // Track the fixed stripe as it travels across the glass, including
        // small moves that fit in the margin of the same desktop sample.
        for (const int dx : {1, 32, 64, 96, 128, 96, 64, 32, 0}) {
            surface.move(80 + dx, 110);
            QTRY_COMPARE_WITH_TIMEOUT(surface.property("liquidGeometry").toRect(),
                                      surface.geometry(), 500);
            const auto during = plate();
            QVERIFY(!during.isNull());
            const int y = during.height() / 2;
            const int boundary = qRound((160 - dx) * surface.devicePixelRatioF());
            const int offset = qRound(16 * surface.devicePixelRatioF());
            QVERIFY(qAbs(qGray(during.pixelColor(boundary - offset, y).rgb()) - light(before, 1)) <= 4);
            QVERIFY(qAbs(qGray(during.pixelColor(boundary + offset, y).rgb()) - light(before, 3)) <= 4);
        }
        SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!plate().isNull() && light(plate(), 3) - light(plate(), 1) > 20, 3000);
        surface.hide();
    }
    void nativeMoveUpdatesWithoutPausing_data() {
        nativeMoveDropsOldBackdrop_data();
    }
    void nativeMoveUpdatesWithoutPausing() {
        Appearance::setOptions({true, false, false});
        const auto reset = qScopeGuard([] { Appearance::setOptions({}); });
        if (Appearance::options().transparency <= 0) QSKIP("Windows transparency disabled");
        Pattern ground;
        ground.setGeometry(30, 30, 760, 420);
        ground.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ground));
        DwmFlush();
        QFETCH(QString, name);
        QFETCH(bool, smoked);
        RoundedDialog surface;
        surface.setObjectName(name);
        surface.setProperty("smokedGlass", smoked);
        surface.setWindowFlags(surface.windowFlags() | Qt::WindowStaysOnTopHint |
                               Qt::WindowDoesNotAcceptFocus);
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setGeometry(100, 268, 224, 138);
        surface.show();
        const HWND hwnd = reinterpret_cast<HWND>(surface.winId());
        auto *clock = surface.findChild<QTimer *>("cardRefresh");
        QVERIFY(clock);
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("glassFingerprint").isValid(), 3000);
        const auto plate = surface.property("liquidPlate").value<QImage>();
        const auto edge = surface.property("liquidEdge").value<QImage>();
        QVERIFY(!plate.isNull() && !edge.isNull());
        SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        QVERIFY(surface.property("movingGlass").toBool());
        QCOMPARE(surface.property("liquidPlate").value<QImage>().cacheKey(), plate.cacheKey());
        const QPoint center = plate.rect().center();
        const auto material = [&] { return surface.property("liquidPlate").value<QImage>(); };
        const auto hue = [&] {
            const auto image = material();
            if (image.isNull()) return 0;
            const auto c = image.pixelColor(center);
            return c.red() - c.blue();
        };
        // Cross the colour boundary in both directions without a quiet
        // interval. Check actual pixels outside the lens transition zone.
        int updates = 0;
        auto key = plate.cacheKey();
        for (int i = 1; i <= 60; ++i) {
            const int x = 100 + 12 * (30 - qAbs(30 - i));
            surface.move(x, 268);
            QTest::qWait(10);
            const auto image = material();
            QVERIFY(!image.isNull() && surface.property("liquidEdge").isValid());
            QVERIFY(qAbs(qAlpha(image.pixel(center)) - qAlpha(plate.pixel(center))) <= 1);
            if (x + 112 < 410 - 48) QVERIFY(hue() > 30);
            if (x + 112 > 410 + 48) QVERIFY(hue() < -30);
            if (image.cacheKey() != key) ++updates;
            key = image.cacheKey();
        }
        QVERIFY(updates >= 12);
        // A stationary hold is still live, including changes under the HWND.
        QVERIFY(surface.property("movingGlass").toBool());
        ground.alternate = true;
        ground.repaint();
        QTRY_VERIFY_WITH_TIMEOUT(hue() < -30, 1000);
        ground.alternate = false;
        ground.repaint();
        QTRY_VERIFY_WITH_TIMEOUT(hue() > 30, 1000);
        const auto moving = material();
        // Both GPU modes use the same grid. With identical pixels Qt can
        // retain the same image, so change the source exactly at release.
        ground.alternate = true;
        ground.repaint();
        SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
        QVERIFY(!surface.property("dragTile").isValid());
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("glassFingerprint").isValid(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(hue() < -30, 1000);
        QCOMPARE(surface.property("liquidGeometry").toRect(), surface.geometry());
        QVERIFY(surface.property("liquidPlate").value<QImage>().cacheKey() != moving.cacheKey());
        QVERIFY(surface.property("liquidEdge").value<QImage>().cacheKey() != edge.cacheKey());
        DWORD affinity = 1;
        QVERIFY(GetWindowDisplayAffinity(hwnd, &affinity));
        QCOMPARE(affinity, DWORD(WDA_NONE));
        QVERIFY(surface.property("cardTile").isValid());
        surface.hide();
        QVERIFY(!surface.property("cardTile").isValid());
        QVERIFY(!clock->isActive());
    }
    void liveGlassPreservesRecordingExclusion() {
        Appearance::setOptions({true, false, false});
        const auto reset = qScopeGuard([] { Appearance::setOptions({}); });
        if (Appearance::options().transparency <= 0) QSKIP("Windows transparency disabled");
        Pattern ground;
        ground.setGeometry(30, 30, 760, 420);
        ground.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ground));
        RoundedDialog surface;
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setWindowFlag(Qt::WindowStaysOnTopHint);
        surface.setGeometry(100, 268, 224, 138);
        surface.show();
        const auto hwnd = reinterpret_cast<HWND>(surface.winId());
        const auto hue = [&] {
            const auto plate = surface.property("liquidPlate").value<QImage>();
            if (plate.isNull()) return 0;
            const auto c = plate.pixelColor(plate.rect().center());
            return c.red() - c.blue();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hue() > 30, 3000);
        SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("dragTile").isValid(), 1000);
        constexpr DWORD excluded = 0x11;
        if (!SetWindowDisplayAffinity(hwnd, excluded)) QSKIP("Display affinity unsupported");
        const auto restore = qScopeGuard([=] { SetWindowDisplayAffinity(hwnd, WDA_NONE); });
        ground.alternate = true;
        ground.repaint();
        QTRY_VERIFY_WITH_TIMEOUT(!surface.property("dragTile").isValid(), 1000);
        SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("cardTile").isValid(), 1000);
        DWORD affinity = 0;
        QVERIFY(GetWindowDisplayAffinity(hwnd, &affinity));
        QCOMPARE(affinity, excluded);
        QVERIFY(hue() > 30);
        QVERIFY(SetWindowDisplayAffinity(hwnd, WDA_NONE));
        QTRY_VERIFY_WITH_TIMEOUT(hue() < -30, 1500);
        surface.hide();
    }
    void nativeMoveReleasesBufferOnInterruption() {
        Appearance::setOptions({true, false, false});
        const auto reset = qScopeGuard([] { Appearance::setOptions({}); });
        if (Appearance::options().transparency <= 0) QSKIP("Windows transparency disabled");
        Pattern ground;
        ground.setGeometry(30, 30, 760, 420);
        ground.show();
        QVERIFY(QTest::qWaitForWindowExposed(&ground));
        DwmFlush();
        RoundedDialog surface;
        surface.setWindowFlags(surface.windowFlags() | Qt::WindowStaysOnTopHint |
                               Qt::WindowDoesNotAcceptFocus);
        surface.setAttribute(Qt::WA_ShowWithoutActivating);
        surface.setGeometry(100, 268, 224, 138);
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        const HWND hwnd = reinterpret_cast<HWND>(surface.winId());
        auto *clock = surface.findChild<QTimer *>("cardRefresh");
        QVERIFY(clock);
        SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("dragTile").isValid(), 1500);
        Appearance::setOptions({true, true, false});
        QVERIFY(!surface.property("dragTile").isValid());
        QVERIFY(!clock->isActive());
        surface.move(460, 268);
        Appearance::setOptions({true, false, false});
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("dragTile").isValid(), 1500);
        QCOMPARE(surface.property("liquidGeometry").toRect(), surface.geometry());
        // A window above the final position blocks the read. Don't leave
        // the blue image on the uncovered portion after an immediate release.
        QWidget cover(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                               Qt::WindowDoesNotAcceptFocus);
        cover.setAttribute(Qt::WA_ShowWithoutActivating);
        cover.setGeometry(110, 275, 60, 60);
        cover.show();
        QVERIFY(QTest::qWaitForWindowExposed(&cover));
        surface.move(100, 268);
        SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
        QVERIFY(!surface.property("dragTile").isValid());
        QVERIFY(!surface.property("liquidGeometry").isValid());
        const auto image = surface.property("liquidPlate").value<QImage>();
        QVERIFY(!image.isNull());
        const auto c = image.pixelColor(image.rect().center());
        QVERIFY(qAbs(c.red() - c.blue()) < 5);
        cover.hide();
        QTRY_COMPARE_WITH_TIMEOUT(surface.property("liquidGeometry").toRect(), surface.geometry(), 1500);
        SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("dragTile").isValid(), 1500);
        surface.hide();
        QVERIFY(!clock->isActive());
        QVERIFY(!surface.property("dragTile").isValid());
        QVERIFY(!surface.property("movingGlass").toBool());
    }
    void cardSuppressesTextAndRefreshesInPlace() {
        Appearance::setOptions({true, false, false});
        if (Appearance::options().reducedTransparency || Appearance::options().highContrast) {
            QSKIP("Windows transparency is disabled; clear transparency cannot be validated");
        }
        Pattern pattern;
        pattern.setGeometry(100, 100, 600, 420);
        pattern.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pattern));
        RoundedDialog surface;
        surface.setWindowFlags(surface.windowFlags() | Qt::WindowStaysOnTopHint);
        surface.setGeometry(140, 140, 240, 320);
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        QTest::qWait(400);
        DwmFlush();
        QVERIFY(!surface.property("nativeGlass").toBool());
        QVERIFY(surface.property("clearGlass").toBool());
        const auto monitors = enumerateMonitors(nullptr);
        RECT rect{};
        GetWindowRect(reinterpret_cast<HWND>(surface.winId()), &rect);
        const QRect area(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
        auto first = cropFrame(captureDesktop(monitors), area);
        QVERIFY(!first.isNull());
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        QDir().mkpath(folder);
        QVERIFY(first.save(folder + "/live-glass-first.png"));
        const int dpr = qRound(surface.devicePixelRatioF());
        Q_UNUSED(dpr);
        // Letter-scale detail must stay muted behind the foreground.
        int contrast = 0;
        for (int x = 50; x < 150; ++x) {
            const auto a = first.pixelColor(x, 60), b = first.pixelColor(x + 7, 60);
            contrast =
                std::max(contrast, std::abs(a.red() - b.red()) + std::abs(a.blue() - b.blue()));
        }
        QVERIFY2(contrast < 52,
                 qPrintable(QString("Fine backdrop contrast %1: fine detail remains distracting")
                                .arg(contrast)));
        pattern.alternate = true;
        pattern.update();
        const auto oldHash = surface.property("glassFingerprint");
        QTRY_VERIFY_WITH_TIMEOUT(surface.property("glassFingerprint") != oldHash, 3000);
        DWORD affinity = 1;
        QVERIFY(GetWindowDisplayAffinity(reinterpret_cast<HWND>(surface.winId()), &affinity));
        QCOMPARE(affinity, DWORD(WDA_NONE));
        QTest::qWait(120);
        DwmFlush();
        const auto second = cropFrame(captureDesktop(monitors), area);
        QVERIFY(second.save(folder + "/live-glass-updated.png"));
        const QPoint probe(first.width() / 2, first.height() - 50);
        const auto a = first.pixelColor(probe), b = second.pixelColor(probe);
        QVERIFY2(std::abs(a.red() - b.red()) + std::abs(a.blue() - b.blue()) > 25,
                 qPrintable(QString("Backdrop did not update: %1 -> %2").arg(a.name(), b.name())));
        const auto corner = first.pixelColor(0, 0);
        QVERIFY(corner != QColor(Qt::black) && corner != QColor(Qt::white));
        Appearance::setOptions({true, true, false});
        QVERIFY(!surface.property("nativeGlass").toBool());
        const auto opaque = surface.grab().toImage();
        QCOMPARE(opaque.pixelColor(opaque.width() / 2, opaque.height() - 8).alpha(), 255);
        QCOMPARE(opaque.pixelColor(0, 0).alpha(), 0);
        Appearance::setOptions({});
    }
    void buttonPressReversesWithoutChangingHitGeometryAndStops() {
        Appearance::setOptions({});
        ActionButton button(QStringLiteral("开始截图"));
        button.setObjectName("capture");
        button.resize(200, 42);
        button.show();
        QVERIFY(QTest::qWaitForWindowExposed(&button));
        button.clearFocus();
        QTest::qWait(50);
        const auto geometry = button.geometry();
        const auto before = button.grab().toImage();
        QSignalSpy clicked(&button, &QPushButton::clicked);
        QTest::mousePress(&button, Qt::LeftButton, Qt::NoModifier, button.rect().center());
        QTest::qWait(100);
        QVERIFY(button.grab().toImage() != before);
        QCOMPARE(button.geometry(), geometry);
        QTest::mouseRelease(&button, Qt::LeftButton, Qt::NoModifier, button.rect().center());
        QCOMPARE(clicked.count(), 1);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(&button, &leave);
        for (int i = 0; i < 3; ++i) {
            QTest::mousePress(&button, Qt::LeftButton);
            QTest::qWait(20);
            QTest::mouseRelease(&button, Qt::LeftButton);
        }
        // A late OS hover on release must not keep painting after the light dies.
        QEvent enter(QEvent::Enter);
        QApplication::sendEvent(&button, &enter);
        QTRY_VERIFY_WITH_TIMEOUT(!button.property("interactionAnimating").toBool(), 1500);
        QVERIFY(!button.property("pressAnchor").isValid());
        QCOMPARE(button.geometry(), geometry);
        Appearance::setOptions({true, true, true});
        QTest::mousePress(&button, Qt::LeftButton);
        QVERIFY(!button.property("interactionAnimating").toBool());
        QTest::mouseRelease(&button, Qt::LeftButton);
        QVERIFY(!button.property("interactionAnimating").toBool());
        Appearance::setOptions({});
    }
    void primaryPressHasOneCompleteFaceAndNoClippedHover() {
        Appearance::setOptions({});
        QWidget parent;
        parent.setStyleSheet("background:#d9e5f2;");
        parent.resize(390, 100);
        ActionButton button(QStringLiteral("开始截图"), &parent);
        button.setObjectName("capture");
        button.setGeometry(20, 20, 350, 44);
        Appearance::polish(&parent);
        auto palette = parent.palette();
        palette.setColor(QPalette::Window, QColor("#d9e5f2"));
        parent.setPalette(palette);
        parent.setAutoFillBackground(true);
        parent.show();
        QVERIFY(QTest::qWaitForWindowExposed(&parent));
        button.clearFocus();
        const auto geometry = button.geometry();
        const auto initial = button.grab().toImage();
        QEvent enter(QEvent::Enter);
        QApplication::sendEvent(&button, &enter);
        QTest::qWait(350);
        const auto hover = button.grab().toImage();
        const int mid = hover.height() / 2;
        QCOMPARE(hover.pixelColor(0, mid), initial.pixelColor(0, mid));
        QCOMPARE(hover.pixelColor(hover.width() - 1, mid),
                 initial.pixelColor(initial.width() - 1, mid));
        QTest::mousePress(&button, Qt::LeftButton);
        QTest::qWait(160);
        const auto pressed = button.grab().toImage();
        // The face expands inside the fixed hit rectangle, with empty pixels
        // beyond both edges and no static stylesheet face underneath it.
        const QColor backdrop("#d9e5f2");
        const auto span = [&](const QImage &frame) {
            int colored = 0;
            for (int x = 0; x < frame.width(); ++x) {
                if (frame.pixelColor(x, mid) != backdrop) {
                    ++colored;
                }
            }
            return colored;
        };
        QVERIFY(span(pressed) > span(initial));
        QCOMPARE(pressed.pixelColor(0, mid), backdrop);
        QCOMPARE(pressed.pixelColor(pressed.width() - 1, mid), backdrop);
        QCOMPARE(button.geometry(), geometry);
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QVERIFY(initial.save(folder + "/primary-idle.png"));
            QVERIFY(hover.save(folder + "/primary-hover.png"));
            QVERIFY(pressed.save(folder + "/primary-press.png"));
        }
        QTest::mouseRelease(&button, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!button.property("interactionAnimating").toBool(), 1500);
        Appearance::setOptions({});
    }
    void surfaceEntranceSpringsWithoutMovingGeometryAndSettles() {
        Appearance::setOptions({});
        RoundedDialog surface;
        surface.resize(320, 220);
        surface.show();
        QVERIFY(QTest::qWaitForWindowExposed(&surface));
        if (!Appearance::options().reducedMotion) {
            const auto geometry = surface.geometry();
            QVERIFY(surface.property("entranceAnimating").toBool());
            QVERIFY(surface.graphicsEffect());
            QTRY_VERIFY_WITH_TIMEOUT(!surface.property("entranceAnimating").toBool(), 2000);
            QVERIFY(!surface.graphicsEffect());
            QCOMPARE(surface.windowOpacity(), 1.0);
            QCOMPARE(surface.geometry(), geometry);
        }
        surface.hide();
        Appearance::setOptions({true, false, false});
        RoundedDialog reduced;
        reduced.resize(320, 220);
        reduced.show();
        QVERIFY(QTest::qWaitForWindowExposed(&reduced));
        QVERIFY(!reduced.property("entranceAnimating").toBool());
        QVERIFY(!reduced.graphicsEffect());
        QCOMPARE(reduced.windowOpacity(), 1.0);
        reduced.hide();
        Appearance::setOptions({});
    }
    void frozenToolbarBackdropIsBoundedAndOpaqueFallbackWorks() {
        Appearance::setOptions({true, false, false});
        GlassSurface surface;
        surface.resize(400, 80);
        QImage source(500, 120, QImage::Format_RGB32);
        source.fill(QColor("#127fff"));
        surface.setBackdrop(source);
        surface.reveal();
        QVERIFY(surface.property("localBackdrop").toBool());
        const auto image = surface.grab().toImage();
        QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
        QVERIFY(!surface.property("nativeGlass").toBool());
        if (!Appearance::options().reducedTransparency && !Appearance::options().highContrast) {
            source.fill(QColor("#ff7627"));
            surface.setBackdrop(source);
            const auto changed = surface.grab().toImage();
            QVERIFY(changed.pixelColor(image.width() / 2, image.height() / 2) !=
                    image.pixelColor(image.width() / 2, image.height() / 2));
        }
        Appearance::setOptions({true, true, false});
        QCOMPARE(surface.grab().toImage().pixelColor(image.width() / 2, image.height() - 8).alpha(),
                 255);
        surface.hide();
        Appearance::setOptions({});
    }
    void paddedBackdropKeepsItsContentCoordinates() {
        Appearance::setOptions({true, false, false});
        if (Appearance::options().reducedTransparency || Appearance::options().highContrast) {
            QSKIP("System transparency is disabled");
        }
        GlassSurface surface;
        surface.resize(200, 100);
        QImage padded(240, 70, QImage::Format_RGB32);
        padded.fill(QColor("#e55143"));
        {
            QPainter p(&padded);
            p.fillRect(QRect(5, 12, 86, 44), QColor("#2577e9"));
        }
        surface.setBackdrop(padded, QRect(5, 12, 86, 44));
        surface.reveal();
        const auto blue = surface.grab().toImage();
        qInfo() << "D3D11 toolbar refraction:" << surface.property("gpuBackdrop").toBool();
        const auto sample = [](const QImage &image) {
            return image.pixelColor(image.width() / 2, image.height() / 2);
        };
        QVERIFY(sample(blue).blue() > sample(blue).red());
        surface.setBackdrop(padded, QRect(145, 12, 86, 44));
        const auto red = surface.grab().toImage();
        QVERIFY(sample(red).red() > sample(red).blue());
        QCOMPARE(blue.pixelColor(0, 0).alpha(), 0);
        surface.hide();
        Appearance::setOptions({});
    }

    void gpuAndSoftwareShareTheSameLens() {
        QImage image(281, 149, QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                image.setPixel(
                    x, y, qRgb((x * 13 + y * 3) % 256, (x + y * 11) % 256, (x * 3 + y * 7) % 256));
            }
        }
        const QRect content(24, 17, 228, 101);
        const QSize output(115, 51);
        for (bool clear : {false, true}) {
            const auto software = Optics::render(image, content, output, 13, clear, nullptr,
                                                 Optics::Backend::Software);
            QVERIFY(!software.isNull());
            bool hardware = false;
            const auto gpu = Optics::render(image, content, output, 13, clear, &hardware);
            if (!hardware) {
                QSKIP("D3D11 refraction is unavailable");
            }
            int maxChannelError = 0;
            for (int y = 0; y < output.height(); ++y) {
                for (int x = 0; x < output.width(); ++x) {
                    const auto a = software.pixel(x, y), b = gpu.pixel(x, y);
                    maxChannelError =
                        std::max({maxChannelError, std::abs(qRed(a) - qRed(b)),
                                  std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))});
                }
            }
            qInfo() << "GPU/software maximum channel difference:" << maxChannelError;
            QVERIFY(maxChannelError <= 2);
        }
    }

    void menuSelectionTracksKeyboardAndRespectsReducedMotion() {
        Appearance::setOptions({true, false, false});
        SurfaceMenu menu;
        auto *first = menu.addAction(QStringLiteral("开始截图"));
        auto *second = menu.addAction(QStringLiteral("从剪贴板贴图"));
        menu.popup(QPoint(85, 85));
        QVERIFY(QTest::qWaitForWindowExposed(&menu));
        menu.setActiveAction(first);
        const auto firstImage = menu.grab().toImage();
        QTest::keyClick(&menu, Qt::Key_Down);
        QCOMPARE(menu.activeAction(), second);
        const auto secondImage = menu.grab().toImage();
        const auto rect = menu.actionGeometry(second);
        const QPoint at = QPoint(rect.right() - 19, rect.center().y()) * menu.devicePixelRatioF();
        QVERIFY(firstImage.pixelColor(at) != secondImage.pixelColor(at));
        menu.hide();
        Appearance::setOptions({});
    }

    void comboOpensAwayFromEdgeAndSkipsDisabledRows_data() {
        QTest::addColumn<bool>("above");
        QTest::addColumn<bool>("reduced");
        QTest::newRow("top") << false << false;
        QTest::newRow("bottom") << true << false;
        QTest::newRow("bottom-reduced") << true << true;
    }
    void comboOpensAwayFromEdgeAndSkipsDisabledRows() {
        QFETCH(bool, above);
        QFETCH(bool, reduced);
        const auto restore = qScopeGuard([] { Appearance::setOptions({}); });
        Appearance::setOptions({reduced, false, false});
        const QRect area = QGuiApplication::primaryScreen()->availableGeometry();
        QWidget host(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        host.setGeometry(area.center().x() - 120, above ? area.bottom() - 63 : area.top(), 240, 64);
        GlassComboBox combo(&host);
        combo.setGeometry(12, 12, 216, 40);
        combo.addItems({"Previous", "Current", "Disabled", "Heading", "Next"});
        combo.setCurrentIndex(1);
        auto *model = qobject_cast<QStandardItemModel *>(combo.model());
        QVERIFY(model);
        model->item(2)->setEnabled(false);
        model->item(3)->setSelectable(false);
        QSignalSpy activated(&combo, &QComboBox::activated);
        QSignalSpy textActivated(&combo, &QComboBox::textActivated);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        const QRect trigger(combo.mapToGlobal(QPoint()), combo.size());
        QTest::mouseClick(&combo, Qt::LeftButton);
        QPointer<SurfaceMenu> menu = combo.findChild<SurfaceMenu *>("comboOptions");
        QVERIFY(menu && menu->isVisible());
        QCOMPARE(menu->property("growthSource").toRect(), trigger);
        const auto options = Appearance::options();
        QCOMPARE(menu->property("entranceAnimating").toBool(),
                 !options.reducedMotion && !options.highContrast);
        const QRect bounds = menu->geometry();
        QVERIFY(area.adjusted(-1, -1, 1, 1).contains(bounds));
        const int gap = above ? trigger.top() - bounds.bottom() - 1
                              : bounds.top() - trigger.bottom() - 1;
        QVERIFY2(qAbs(gap - 12) <= 1, qPrintable(QString("Unexpected gap of %1 px").arg(gap)));
        QCOMPARE(menu->actions().size(), combo.count());
        QCOMPARE(menu->activeAction(), menu->actions().at(1));
        QVERIFY(!menu->actions().at(2)->isEnabled());
        QVERIFY(!menu->actions().at(3)->isEnabled());
        QTest::keyClick(menu.data(), Qt::Key_Down);
        QCOMPARE(menu->activeAction(), menu->actions().at(4));
        QCOMPARE(combo.currentIndex(), 1);
        QVERIFY(activated.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(menu && !menu->property("entranceAnimating").toBool(), 2000);
        QCOMPARE(menu->geometry(), bounds);
        QTest::keyClick(menu.data(), Qt::Key_Return);
        QCOMPARE(combo.currentIndex(), 4);
        QCOMPARE(activated.size(), 1);
        QCOMPARE(activated.first().first().toInt(), 4);
        QCOMPARE(textActivated.size(), 1);
        QCOMPARE(textActivated.first().first().toString(), QStringLiteral("Next"));
        QTRY_VERIFY_WITH_TIMEOUT(menu.isNull(), 2000);
    }
    void comboCanReopenBeforeOldPopupIsDeleted() {
        Appearance::setOptions({});
        QWidget host(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        host.setGeometry(80, 80, 240, 64);
        GlassComboBox combo(&host);
        combo.setGeometry(12, 12, 216, 40);
        combo.addItems({"One", "Two", "Three"});
        QSignalSpy activated(&combo, &QComboBox::activated);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        const auto popup = [&] { return combo.findChild<SurfaceMenu *>("comboOptions"); };
        combo.showPopup();
        QPointer<SurfaceMenu> first = popup();
        QVERIFY(first && first->isVisible());
        const auto firstOwner = reinterpret_cast<HWND>(first->winId());
        combo.showPopup();
        QCOMPARE(popup(), first.data());
        QCOMPARE(combo.findChildren<SurfaceMenu *>().size(), 1);
        combo.hidePopup();
        QVERIFY(!popup());
        QVERIFY(!first || !first->isVisible());
        QVERIFY(attachedShadows(firstOwner).isEmpty());
        // Reopen in the same event turn, before the old menu's deferred deletion.
        combo.showPopup();
        QPointer<SurfaceMenu> second = popup();
        QVERIFY(second && second != first && second->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(first.isNull(), 2000);
        QVERIFY(second && second->isVisible());
        QCOMPARE(popup(), second.data());
        const auto secondOwner = reinterpret_cast<HWND>(second->winId());
        QTest::keyClick(second.data(), Qt::Key_Down);
        QTest::keyClick(second.data(), Qt::Key_Escape);
        QCOMPARE(combo.currentIndex(), 0);
        QVERIFY(activated.isEmpty());
        QVERIFY(!popup());
        QVERIFY(attachedShadows(secondOwner).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(second.isNull(), 2000);
        QVERIFY(combo.findChildren<SurfaceMenu *>().isEmpty());
        QVERIFY(!QApplication::activePopupWidget());
    }

    void frozenToolbarHasOneFractionalCoverageMask() {
        Appearance::setOptions({true, false, false});
        GlassSurface surface;
        surface.resize(320, 64);
        QImage source(320, 64, QImage::Format_RGB32);
        source.fill(QColor("#05070b"));
        surface.setBackdrop(source);
        surface.reveal();
        const auto actual = surface.grab().toImage();
        const double dpr = surface.devicePixelRatioF();
        QImage mask(actual.size(), QImage::Format_ARGB32_Premultiplied);
        mask.setDevicePixelRatio(dpr);
        mask.fill(Qt::transparent);
        {
            QPainter p(&mask);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawRoundedRect(QRectF(surface.rect()), Appearance::radius, Appearance::radius);
        }
        int fractional = 0;
        for (int y = 0; y < actual.height(); ++y) {
            for (int x = 0; x < actual.width(); ++x) {
                const int expected = mask.pixelColor(x, y).alpha(),
                          alpha = actual.pixelColor(x, y).alpha();
                QVERIFY2(std::abs(alpha - expected) <= 1,
                         qPrintable(QString("Duplicate or binary mask at %1,%2: %3 vs %4")
                                        .arg(x)
                                        .arg(y)
                                        .arg(alpha)
                                        .arg(expected)));
                if (expected > 20 && expected < 235) {
                    ++fractional;
                }
            }
        }
        QVERIFY(fractional >= 16);
        QCOMPARE(actual.pixelColor(0, 0).alpha(), 0);
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QVERIFY(actual.save(folder + "/toolbar-single-alpha-mask.png"));
        }
        surface.hide();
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
    GlassTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_glass.moc"
