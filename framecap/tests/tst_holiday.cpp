#include "capturestudy.h"
#include "pixelblend.h"
#include <QApplication>
#include <QDir>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalSpy>
#include <QTest>

namespace {
// Exercise the production hero without registering a global shortcut, reading
// the desktop, moving the cursor, or starting the screenshot controller.
struct Hero {
    QWidget panel;
    CaptureStudy scene{&panel};
    Hero() {
        Appearance::setOptions({true, false, false});
        panel.setAttribute(Qt::WA_DontShowOnScreen);
        panel.setFixedSize(scene.size());
        panel.show();
        // Qt's own active widget is enough for an offscreen test. Do not
        // request focus from the native window manager.
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        QApplication::setActiveWindow(&panel);
        QT_WARNING_POP
    }

    QImage frame() {
        QImage image(scene.size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        QPainter p(&image);
        QLinearGradient paper(0, 0, 125, 300);
        paper.setColorAt(0, Qt::white);
        paper.setColorAt(1, QColor("#f2f5fa"));
        p.fillRect(scene.rect(), paper);
        scene.render(&p, QPoint(), QRegion(), QWidget::DrawChildren);
        p.end();
        return image;
    }

    void mouse(QEvent::Type kind, QPointF point) {
        const auto button = kind == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        const auto held = kind == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(kind, point, scene.mapToGlobal(point), button, held, Qt::NoModifier);
        QApplication::sendEvent(&scene, &event);
    }
};

QImage crop(const QImage &image, QRect rect) {
    return image.copy(QRect(rect.topLeft() * 2, rect.size() * 2));
}

bool save(const QImage &image, const QString &name) {
    const auto path = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
    if (path.isEmpty()) return true;
    QDir dir(path);
    return dir.mkpath(".") && crop(image, {0, 8, CaptureStudy::W, 270})
                                  .save(dir.filePath("holiday-" + name + ".png"));
}
} // namespace

class HolidayTests : public QObject {
    Q_OBJECT
  private slots:
    void cleanup() { Appearance::setOptions({}); }

    void rotationPreservesCoverage() {
        const auto velvet = qRgb(170, 8, 12);
        const auto fleece = qRgb(224, 221, 218);
        for (unsigned fraction = 0; fraction <= 256; ++fraction) {
            const QRgb blended = Optics::mixPixels(velvet, fleece, fraction);
            QCOMPARE(qAlpha(blended), 255);
            QCOMPARE(qRed(blended), qRound(170. + 54. * fraction / 256.));
            QCOMPARE(qGreen(blended), qRound(8. + 213. * fraction / 256.));
            QCOMPARE(qBlue(blended), qRound(12. + 206. * fraction / 256.));
        }
        QCOMPARE(Optics::mixPixels(velvet, 0, 128), qRgba(85,4,6,128));
    }

    void reducedMotionPreservesHatAndLogo() {
        Hero hero;
        const auto first = hero.frame();
        QVERIFY(save(first, "still"));
        int velvet = 0, graphite = 0;
        for (int y = 32; y < 253; ++y) {
            for (int x = 205; x < 415; ++x) {
                const QColor c = first.pixelColor(x * 2, y * 2);
                if (y < 95 && c.red() > 140 && c.red() > 2 * c.green()) ++velvet;
                if (y > 140 && c.lightness() < 75) ++graphite;
            }
        }
        QVERIFY(velvet > 650);
        QVERIFY(graphite > 1500);
        auto *snow = hero.scene.findChild<QTimer *>("captureSnowfall");
        QVERIFY(snow);
        QVERIFY(!snow->isActive());
        QTest::qWait(130);
        QVERIFY(first == hero.frame());
        hero.scene.setAbout(true);
        const auto about = hero.frame();
        QVERIFY(crop(first, {238, 40, 136, 58}) != crop(about, {238, 40, 136, 58}));
        QVERIFY(!snow->isActive());
    }

    void snowAndLampsStopWhenHidden() {
        Hero hero;
        Appearance::setOptions({});
        if (Appearance::options().reducedMotion || Appearance::options().highContrast)
            QSKIP("System accessibility preferences disable the snow animation");
        QVERIFY(hero.panel.isActiveWindow());
        auto *snow = hero.scene.findChild<QTimer *>("captureSnowfall");
        QVERIFY(snow);
        QSignalSpy ticks(snow, &QTimer::timeout);
        const auto start = hero.frame();
        QVERIFY(snow->isActive());
        QImage moving;
        for (int i = 0; i < 6; ++i) {
            QTest::qWait(55);
            moving = hero.frame();
        }
        QVERIFY(save(moving, "snow"));
        QVERIFY(ticks.size() >= 3);
        const QRect field(18, 90, 185, 174);
        // Sample the amber bulb over the opaque cuff, not snow behind it.
        const QRect lamps(287, 113, 9, 9);
        QVERIFY(crop(start, field) != crop(moving, field));
        QVERIFY(crop(start, lamps) != crop(moving, lamps));
        QVERIFY(crop(start, {0, 290, 620, 140}) == crop(moving, {0, 290, 620, 140}));
        hero.scene.setAbout(true);
        hero.frame();
        QVERIFY(!snow->isActive());
        hero.scene.setAbout(false);
        hero.frame();
        QVERIFY(snow->isActive());
        hero.panel.hide();
        QVERIFY(!snow->isActive());
        const auto count = ticks.size();
        QTest::qWait(140);
        QCOMPARE(ticks.size(), count);
    }

    void tapAndDrag() {
        Hero hero;
        const auto initial = hero.frame();
        QSignalSpy clicks(&hero.scene, &CaptureStudy::activated);
        // The crown protrudes above the original rectangular hit area.
        for (auto point : {QPoint(310, 175), QPoint(284, 76)}) {
            hero.mouse(QEvent::MouseButtonPress, point);
            hero.mouse(QEvent::MouseButtonRelease, point);
        }
        QCOMPARE(clicks.size(), 2);
        hero.mouse(QEvent::MouseButtonPress, {310, 175});
        hero.mouse(QEvent::MouseMove, {372, 155});
        const auto spin = hero.frame();
        QVERIFY(save(spin, "drag"));
        QVERIFY(crop(initial, {245, 145, 130, 90}) != crop(spin, {245, 145, 130, 90}));
        hero.mouse(QEvent::MouseButtonRelease, {450, 181});
        QCOMPARE(clicks.size(), 2);
    }
};

QTEST_MAIN(HolidayTests)
#include "tst_holiday.moc"
