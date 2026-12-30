#include "capturestudy.h"
#include "control_lens.h"
#include "launchertabs.h"
#include "liquidcontrols.h"
#include "pixelblend.h"
#include <QApplication>
#include <QDir>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalSpy>
#include <QTest>

namespace {
void sendPointer(QWidget *target, QEvent::Type kind, QPointF point,
                 Qt::MouseButtons held = Qt::LeftButton) {
    const auto button = kind == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    if (kind == QEvent::MouseButtonRelease) held = Qt::NoButton;
    QMouseEvent event(kind, point, target->mapToGlobal(point), button, held, Qt::NoModifier);
    QApplication::sendEvent(target, &event);
}

// Exercise the production hero without registering a global shortcut, reading
// the desktop, moving the cursor, or starting the screenshot controller.
struct Hero {
    QList<int> actions;
    QWidget panel;
    CaptureStudy scene{&panel};
    Hero() {
        Appearance::setOptions({true, false, false});
        for (int i = 0; i < 4; ++i) {
            QObject::connect(scene.tabs()->button(i), &QPushButton::clicked, &panel,
                             [this, i] { actions.append(i); });
        }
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
        sendPointer(&scene, kind, point);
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

    void blendingPreservesCoverage() {
        const auto dark = qRgb(170, 8, 12);
        const auto light = qRgb(224, 221, 218);
        for (unsigned fraction = 0; fraction <= 256; ++fraction) {
            const QRgb blended = Optics::mixPixels(dark, light, fraction);
            QCOMPARE(qAlpha(blended), 255);
            QCOMPARE(qRed(blended), qRound(170. + 54. * fraction / 256.));
            QCOMPARE(qGreen(blended), qRound(8. + 213. * fraction / 256.));
            QCOMPARE(qBlue(blended), qRound(12. + 206. * fraction / 256.));
        }
        QCOMPARE(Optics::mixPixels(dark, 0, 128), qRgba(85,4,6,128));
    }

    void bareLogoAndAboutView() {
        Hero hero;
        const auto first = hero.frame();
        QVERIFY(save(first, "still"));
        int red = 0, graphite = 0;
        for (int y = 32; y < 253; ++y) {
            for (int x = 205; x < 415; ++x) {
                const QColor c = first.pixelColor(x * 2, y * 2);
                if (c.red() > 140 && c.red() > 2 * c.green()) ++red;
                if (y > 140 && c.lightness() < 75) ++graphite;
            }
        }
        QCOMPARE(red, 0);
        QVERIFY(graphite > 1500);
        const QRect mark(230, 88, 160, 150);
        const auto logo = crop(first, mark);
        auto hover = [&](QPoint point) {
            sendPointer(&hero.scene, QEvent::MouseMove, point, Qt::NoButton);
            return hero.scene.cursor().shape();
        };
        const QPoint center(310, 162);
        QCOMPARE(hover(center), Qt::PointingHandCursor);
        // Hover only. Pressing this former hat position would start a system move.
        QCOMPARE(hover({284, 76}), Qt::ArrowCursor);
        hero.scene.setAbout(true);
        QCOMPARE(hover(center), Qt::ArrowCursor);
        QVERIFY(logo != crop(hero.frame(), mark));
        hero.scene.setAbout(false);
        QCOMPARE(hover(center), Qt::PointingHandCursor);
        QTRY_VERIFY_WITH_TIMEOUT(logo == crop(hero.frame(), mark), 1000);
    }

    void noSnowfallOrIdleDecoration() {
        Hero hero;
        Appearance::setOptions({});
        hero.panel.hide();
        hero.panel.show();
        const QRect field(18, 90, 166, 174);
        const auto start = crop(hero.frame(), field);
        QVERIFY(!hero.panel.findChild<QTimer *>("captureSnowfall"));
        QTest::qWait(130);
        QVERIFY(start == crop(hero.frame(), field));
        QVERIFY(!hero.panel.findChild<QTimer *>("captureSnowfall"));
    }

    void tapAndDrag() {
        Hero hero;
        const auto initial = hero.frame();
        QSignalSpy clicks(&hero.scene, &CaptureStudy::activated);
        hero.mouse(QEvent::MouseButtonPress, {310, 175});
        hero.mouse(QEvent::MouseButtonRelease, {310, 175});
        QCOMPARE(clicks.size(), 1);
        hero.mouse(QEvent::MouseButtonPress, {310, 175});
        hero.mouse(QEvent::MouseMove, {372, 155});
        const auto spin = hero.frame();
        QVERIFY(save(spin, "drag"));
        QVERIFY(crop(initial, {245, 145, 130, 90}) != crop(spin, {245, 145, 130, 90}));
        hero.mouse(QEvent::MouseButtonRelease, {450, 181});
        QCOMPARE(clicks.size(), 1);
    }

    void interruptedDragRestoresCursor() {
        Hero hero;
        QSignalSpy clicks(&hero.scene, &CaptureStudy::activated);
        const QPoint center(310, 175);
        auto drag = [&] {
            hero.mouse(QEvent::MouseButtonPress, center);
            hero.mouse(QEvent::MouseMove, {445, 150});
            QCOMPARE(hero.scene.cursor().shape(), Qt::ClosedHandCursor);
            hero.mouse(QEvent::MouseMove, {-5, 140});
            QCOMPARE(hero.scene.cursor().shape(), Qt::ClosedHandCursor);
        };
        drag();
        sendPointer(&hero.scene, QEvent::MouseMove, center, Qt::NoButton);
        QCOMPARE(hero.scene.cursor().shape(), Qt::PointingHandCursor);
        hero.mouse(QEvent::MouseButtonRelease, center);
        drag();
        QEvent lost(QEvent::UngrabMouse);
        QApplication::sendEvent(&hero.scene, &lost);
        QCOMPARE(hero.scene.cursor().shape(), Qt::ArrowCursor);
        drag();
        hero.scene.setAbout(true);
        QCOMPARE(hero.scene.cursor().shape(), Qt::ArrowCursor);
        hero.scene.setAbout(false);
        drag();
        hero.panel.hide();
        QCOMPARE(hero.scene.cursor().shape(), Qt::ArrowCursor);
        QCOMPARE(clicks.size(), 0);
    }

    void tabsOnlyActivateTheReleaseTarget() {
        Hero hero;
        Appearance::setOptions({});
        auto *tabs = hero.scene.tabs();
        auto *first = tabs->button(0);
        // An implicit mouse grab keeps the first button as the event receiver.
        const auto point = [&](int i) {
            return first->mapFrom(tabs, tabs->button(i)->geometry().center());
        };
        const auto drag = [&](QPoint destination) {
            sendPointer(first, QEvent::MouseButtonPress, point(0));
            sendPointer(first, QEvent::MouseMove, destination);
        };
        const auto release = [&](QPoint destination) {
            sendPointer(first, QEvent::MouseButtonRelease, destination);
        };
        const auto initial = crop(hero.frame(), tabs->geometry());
        drag(point(3));
        QVERIFY(hero.actions.isEmpty());
        release(point(3));
        QCOMPARE(hero.actions, QList<int>{3});
        QVERIFY(tabs->button(3)->hasFocus());
        QTRY_VERIFY_WITH_TIMEOUT(initial != crop(hero.frame(), tabs->geometry()), 1000);
        hero.actions.clear();

        tabs->button(1)->setEnabled(false);
        drag(point(1));
        release(point(1));
        const QPoint outside = point(3) + QPoint(180, 0);
        drag(outside);
        release(outside);
        QVERIFY(hero.actions.isEmpty());

        drag(point(3));
        QTest::keyClick(first, Qt::Key_Escape);
        release(point(3));
        QVERIFY(hero.actions.isEmpty());
        drag(point(3));
        QEvent lost(QEvent::UngrabMouse);
        QApplication::sendEvent(first, &lost);
        release(point(3));
        QVERIFY(hero.actions.isEmpty());
        drag(point(3));
        sendPointer(first, QEvent::MouseMove, point(2), Qt::NoButton);
        release(point(3));
        QVERIFY(hero.actions.isEmpty());

        // Cancellation must leave the next gesture usable, even on a quick reversal.
        drag(point(3));
        release(point(2));
        QCOMPARE(hero.actions, QList<int>{2});
        QVERIFY(tabs->button(2)->hasFocus());
    }

    void tabsArrowKeysMoveFocusAndReturnCommits() {
        Hero hero;
        auto *tabs = hero.scene.tabs();
        tabs->button(1)->setEnabled(false);
        tabs->button(0)->setFocus(Qt::TabFocusReason);
        QVERIFY(tabs->button(0)->hasFocus());
        QTest::keyClick(tabs->button(0), Qt::Key_Right);
        QVERIFY(tabs->button(2)->hasFocus());
        QTest::keyClick(tabs->button(2), Qt::Key_Left);
        QVERIFY(tabs->button(0)->hasFocus());
        QTest::keyClick(tabs->button(0), Qt::Key_Left);
        QVERIFY(tabs->button(3)->hasFocus());
        QVERIFY(hero.actions.isEmpty());
        QTest::keyClick(tabs->button(3), Qt::Key_Return);
        QCOMPARE(hero.actions, QList<int>{3});
    }

    void releaseWinsOverStaleSwitchVelocity() {
        Hero hero;
        LiquidSwitch toggle("Test", &hero.panel);
        toggle.show();
        auto mouse = [&](QEvent::Type kind, int x, Qt::MouseButtons held) {
            sendPointer(&toggle, kind, QPoint(x, 23), held);
        };
        mouse(QEvent::MouseButtonPress, 32, Qt::LeftButton);
        mouse(QEvent::MouseMove, 56, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, 28, Qt::NoButton);
        QVERIFY(!toggle.isChecked());
        mouse(QEvent::MouseButtonPress, 32, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, 100, Qt::NoButton);
        QVERIFY(toggle.isChecked());
        QVERIFY(!toggle.isDown());
    }

    void lensInputFormats() {
        // Odd-width RGB888 input includes padding and must never be read as QRgb.
        QImage rgb(127, 87, QImage::Format_RGB888);
        for (int y = 0; y < rgb.height(); ++y)
            for (int x = 0; x < rgb.width(); ++x)
                rgb.setPixelColor(x, y, QColor(2*x, 2*y, x+y));
        rgb.setDevicePixelRatio(1.25);
        const auto argb = rgb.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QRectF sample(-4, 48, 112, 31);
        const auto patch = Appearance::Detail::lensPatch(rgb, sample, 15);
        QVERIFY(!patch.isNull());
        QCOMPARE(patch.devicePixelRatio(), 1.25);
        QVERIFY(patch == Appearance::Detail::lensPatch(argb, sample, 15));
    }
};

QTEST_MAIN(HolidayTests)
#include "tst_holiday.moc"
