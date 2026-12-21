#include "editor.h"
#include "selection.h"
#include "scanwave.h"
#include <QApplication>
#include <QDir>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>

namespace {
class PaintTracker : public QObject {
  public:
    QRegion area;
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Paint)
            area += static_cast<QPaintEvent *>(event)->region();
        return false;
    }
};

void sendMouse(QWidget *widget, QEvent::Type type, QPointF at) {
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type, at, widget->mapToGlobal(at), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}

QImage syntheticImage(QSize size = {640, 240}) {
    QImage image(size, QImage::Format_RGB32);
    QPainter painter(&image);
    QLinearGradient sky(0, 0, size.width(), size.height());
    sky.setColorAt(0, QColor("#162946"));
    sky.setColorAt(1, QColor("#276f94"));
    painter.fillRect(image.rect(), sky);
    painter.setPen(QPen(QColor(190, 232, 255, 27), 1));
    for (int x = 0; x < size.width(); x += 32) {
        painter.drawLine(x, 0, x, size.height());
    }
    for (int y = 0; y < size.height(); y += 32) {
        painter.drawLine(0, y, size.width(), y);
    }
    return image;
}

bool saveEvidence(QString name, const QImage &image) {
    const QString folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
    return !image.isNull() &&
           (folder.isEmpty() || (QDir().mkpath(folder) && image.save(QDir(folder).filePath(name))));
}

QRect redInk(const QImage &image) {
    QRect bounds;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const auto pixel = image.pixel(x, y);
            if (qRed(pixel) > qBlue(pixel) + 70 && qRed(pixel) > qGreen(pixel) + 70) {
                bounds |= QRect(x, y, 1, 1);
            }
        }
    }
    return bounds;
}
} // namespace

class EditorOverlayTests : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        qApp->setStyle("Fusion");
        qApp->setStyleSheet(Appearance::styleSheet());
        Appearance::setOptions({true, false, false});
    }

    void translateAction_data() {
        QTest::addColumn<int>("screenWidth");
        QTest::addColumn<bool>("pinMode");
        QTest::newRow("capture") << 1024 << false;
        QTest::newRow("portrait") << 400 << false;
        QTest::newRow("pin-editor") << 800 << true;
    }

    void translateAction() {
        QFETCH(int, screenWidth);
        QFETCH(bool, pinMode);
        QWidget screen;
        screen.resize(screenWidth, 760);
        AnnotationCanvas canvas;
        canvas.setDocument(std::make_shared<AnnotationDocument>(syntheticImage()));
        EditorBar bar(&canvas, &screen, pinMode);
        bar.setDimensions({1346, 580});
        bar.adjustSize();
        bar.setBackdrop(syntheticImage(bar.size()));
        const auto name = QStringLiteral("editor-toolbar-%1.png").arg(QTest::currentDataTag());
        QVERIFY(saveEvidence(name, bar.grab().toImage()));
        QVERIFY(bar.width() <= screenWidth - 24);
        auto *ocr = bar.findChild<QToolButton *>("ocr");
        auto *translate = bar.findChild<QToolButton *>("translate");
        auto *select = bar.findChild<QToolButton *>("select");
        QVERIFY(ocr && translate && select);
        QVERIFY(!translate->isHidden());
        QVERIFY(bar.rect().contains(translate->geometry()));
        QCOMPARE(translate->size(), ocr->size());
        QCOMPARE(translate->y(), ocr->y());
        QVERIFY(translate->x() > ocr->geometry().right());
        const auto icon = translate->icon().pixmap(32, 32).toImage();
        QVERIFY(!icon.isNull());
        QVERIFY(icon != ocr->icon().pixmap(32, 32).toImage());
        QVERIFY(icon != select->icon().pixmap(32, 32).toImage()); // unknown icon fallback
        int ink = 0;
        for (int y = 0; y < icon.height(); ++y) {
            for (int x = 0; x < icon.width(); ++x) {
                ink += qAlpha(icon.pixel(x, y)) > 100;
            }
        }
        QVERIFY(ink > 30);
        QSignalSpy translations(&canvas, &AnnotationCanvas::translateRequested);
        QSignalSpy recognitions(&canvas, &AnnotationCanvas::ocrRequested);
        translate->click();
        QCOMPARE(translations.count(), 1);
        QCOMPARE(recognitions.count(), 0);
        ocr->click();
        QCOMPARE(translations.count(), 1);
        QCOMPARE(recognitions.count(), 1);
        if (!pinMode) {
            bar.setRecordingMode(true);
            bar.adjustSize();
            QVERIFY(!bar.grab().isNull());
            QVERIFY(translate->isHidden() && ocr->isHidden());
            auto *check = bar.findChild<QToolButton *>("check");
            auto *cancel = bar.findChild<QToolButton *>("close");
            QVERIFY(check && cancel && !check->isHidden() && !cancel->isHidden());
            QCOMPARE(check->y(), cancel->y());
            QVERIFY(bar.rect().contains(check->geometry().united(cancel->geometry())));
        }
    }

    void captureSweepSharesOnePhaseAcrossPartialRepaints() {
        const auto restore = qScopeGuard([] { Appearance::setOptions({true, false, false}); });
        Appearance::setOptions({});
        if (Appearance::options().reducedMotion || Appearance::options().highContrast)
            QSKIP("Motion is disabled");
        QWidget host;
        host.setAttribute(Qt::WA_DontShowOnScreen);
        host.resize(480, 300);
        host.show();
        auto *wave = ScanWave::reveal(&host, syntheticImage(host.size()), {130, 160});
        QVERIFY(wave);
        QTest::qWait(100);
        const auto first = host.grab().toImage();
        // An extra repaint without a timer delivery must use the exact same
        // phase as the rest of the window, even if the GUI thread was busy.
        QTest::qSleep(23);
        QCOMPARE(host.grab().toImage(), first);
        QTRY_VERIFY_WITH_TIMEOUT(host.grab().toImage() != first, 400);
    }

    void dragSelectionRepaintsOnlyChangedPixels() {
        const QRect physical(-1000, 0, 1000, 750);
        CaptureFrame frame;
        frame.monitors = {{QStringLiteral("test"), physical, {0, 0, 800, 600},
                           QGuiApplication::primaryScreen()}};
        frame.physicalDesktop = physical;
        frame.pixels = syntheticImage(physical.size());
        SelectionSession session(frame);
        auto *view = session.activeView();
        QVERIFY(view);
        view->setAttribute(Qt::WA_DontShowOnScreen);
        view->show();
        session.press(view, {-900, 90});
        session.move({-113, 647});
        QApplication::processEvents();
        const auto before = view->grab().toImage();
        PaintTracker tracker;
        view->installEventFilter(&tracker);
        session.move({-109, 649});
        QTRY_VERIFY_WITH_TIMEOUT(!tracker.area.isEmpty(), 1000);
        view->removeEventFilter(&tracker);
        qint64 repainted = 0;
        for (const auto &r : tracker.area) repainted += qint64(r.width()) * r.height();
        qInfo() << "Selection drag repainted" << repainted << "of"
                << view->width() * view->height() << "logical pixels";
        QVERIFY(repainted < view->width() * view->height() / 4);
        const auto after = view->grab().toImage();
        QVERIFY(before != after);
        const auto dpr = after.devicePixelRatio();
        QRegion pixels;
        for (const auto &r : tracker.area) {
            pixels += QRectF(QPointF(r.topLeft()) * dpr, QSizeF(r.size()) * dpr).toAlignedRect();
        }
        for (int y = 0; y < after.height(); ++y) {
            for (int x = 0; x < after.width(); ++x) {
                if (before.pixel(x,y) != after.pixel(x,y)) QVERIFY(pixels.contains({x,y}));
            }
        }
        session.release(view, {-109, 649});
        QCOMPARE(session.selectedImage().size(), QSize(791, 559));
        // A click outside cannot leave the previous capture available.
        session.press(view, {-995, 5});
        session.release(view, {-995, 5});
        QVERIFY(session.selection().isEmpty());
        QVERIFY(session.selectedImage().isNull());
        QVERIFY(!view->canvas()->document());
        QVERIFY(view->canvas()->isHidden());
    }

    void lostMouseCaptureRollsBackDrag_data() {
        QTest::addColumn<int>("reason");
        QTest::newRow("buttons-up") << int(QEvent::MouseMove);
        QTest::newRow("ungrab") << int(QEvent::UngrabMouse);
        QTest::newRow("deactivate") << int(QEvent::WindowDeactivate);
    }

    void lostMouseCaptureRollsBackDrag() {
        QFETCH(int, reason);
        auto interrupt = [reason](QWidget *target) {
            if (reason == QEvent::MouseMove) {
                const QPointF at(340, 180);
                QMouseEvent idle(QEvent::MouseMove, at, target->mapToGlobal(at),
                                 Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(target, &idle);
            } else {
                QEvent lost(static_cast<QEvent::Type>(reason));
                QApplication::sendEvent(target, &lost);
            }
        };
        CaptureFrame frame;
        frame.physicalDesktop = {-1000, 0, 1000, 750};
        frame.monitors = {{QStringLiteral("test"), frame.physicalDesktop, {0, 0, 800, 600},
                           QGuiApplication::primaryScreen()}};
        frame.pixels = syntheticImage(frame.physicalDesktop.size());
        SelectionSession session(frame);
        auto *view = session.activeView();
        QVERIFY(view);
        view->setAttribute(Qt::WA_DontShowOnScreen);
        view->show();
        sendMouse(view, QEvent::MouseButtonPress, {80, 100});
        sendMouse(view, QEvent::MouseButtonRelease, {480, 300});
        const auto original = session.selection();
        const auto doc = session.document();
        QVERIFY(doc);
        sendMouse(view, QEvent::MouseButtonPress, {200, 160});
        sendMouse(view, QEvent::MouseMove, {235, 185});
        QVERIFY(session.selection() != original);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(view, &leave);
        QVERIFY(session.selection() != original); // Crossing displays keeps capture.
        interrupt(view);
        sendMouse(view, QEvent::MouseButtonRelease, {340, 180});
        QCOMPARE(session.selection(), original);
        QVERIFY(session.document() == doc);
        QSignalSpy copied(&session, &SelectionSession::outputRequested);
        session.requestOutput(false);
        QCOMPARE(copied.count(), 1);

        auto *canvas = view->canvas();
        canvas->setTool(MarkTool::Rectangle);
        sendMouse(canvas, QEvent::MouseButtonPress, {20, 20});
        sendMouse(canvas, QEvent::MouseMove, {100, 80});
        interrupt(canvas);
        sendMouse(canvas, QEvent::MouseButtonRelease, {145, 110});
        QCOMPARE(doc->history()->count(), 0);
        // A normal release without an intervening move still records its final point.
        sendMouse(canvas, QEvent::MouseButtonPress, {20, 20});
        sendMouse(canvas, QEvent::MouseButtonRelease, {145, 110});
        QCOMPARE(doc->marks().size(), 1);
        QCOMPARE(doc->marks().first().b, canvas->toImage({145, 110}));
    }

    void dragAnnotationCommitsOnceAndCanBeInterrupted() {
        auto document = std::make_shared<AnnotationDocument>(syntheticImage());
        Annotation mark;
        mark.tool = MarkTool::Pen;
        mark.points = {{30, 60}, {180, 60}, {260, 120}};
        mark.a = mark.points.first();
        mark.b = mark.points.last();
        document->add(mark);
        AnnotationCanvas canvas;
        canvas.resize(320, 120);
        canvas.setDocument(document);
        const auto baseline = canvas.grab().toImage();
        sendMouse(&canvas, QEvent::MouseButtonPress, {60, 30});
        for (int step = 1; step <= 30; ++step)
            sendMouse(&canvas, QEvent::MouseMove, {60. + step, 30. + step});
        QCOMPARE(document->marks().first(), mark);
        const auto preview = canvas.grab().toImage();
        QVERIFY(preview != baseline);
        sendMouse(&canvas, QEvent::MouseButtonRelease, {90, 60});
        QCOMPARE(document->history()->count(), 2);
        QCOMPARE(document->marks().first(), translated(mark, {60, 60}));
        document->history()->undo();
        QCOMPARE(canvas.grab().toImage(), baseline);

        // An edit from another view invalidates the index during a drag.
        sendMouse(&canvas, QEvent::MouseButtonPress, {60, 30});
        sendMouse(&canvas, QEvent::MouseMove, {120, 50});
        document->remove(0);
        const auto afterRemoval = canvas.grab().toImage();
        sendMouse(&canvas, QEvent::MouseButtonRelease, {140, 80});
        QVERIFY(document->marks().isEmpty());
        QCOMPARE(canvas.grab().toImage(), afterRemoval);
    }

    void transparentTextOnCanvas() {
        auto document = std::make_shared<AnnotationDocument>(syntheticImage());
        AnnotationCanvas canvas;
        canvas.resize(document->source().size());
        canvas.setDocument(document);
        canvas.setTool(MarkTool::Text);
        const auto before = canvas.grab().toImage();
        const QPoint at(80, 72);
        QMouseEvent down(QEvent::MouseButtonPress, at, at, Qt::LeftButton, Qt::LeftButton,
                         Qt::NoModifier);
        QApplication::sendEvent(&canvas, &down);
        auto *edit = canvas.findChild<QPlainTextEdit *>("annotationText");
        QVERIFY(edit && !edit->isHidden());
        const auto value = QStringLiteral("Cropo   屏幕翻译与文字识别\n直接标注");
        edit->setPlainText(value);
        const auto editing = canvas.grab().toImage();
        QVERIFY(saveEvidence("editor-inline-input.png", editing));
        QCOMPARE(edit->geometry().topLeft(), at);
        QCOMPARE(edit->frameShape(), QFrame::NoFrame);
        QCOMPARE(edit->lineWrapMode(), QPlainTextEdit::NoWrap);
        QCOMPARE(editing.size(), before.size());
        // The short second line leaves empty space inside the editor. Both
        // the original grid and the gradient should be completely unchanged.
        const auto dpr = editing.devicePixelRatio();
        const auto probe = QRectF(edit->geometry().bottomRight() - QPoint(40, 18), QSizeF(32, 12));
        const auto sample = QRectF(probe.topLeft() * dpr, probe.size() * dpr).toAlignedRect();
        QVERIFY(editing.rect().contains(sample));
        QCOMPARE(editing.copy(sample), before.copy(sample));
        QVERIFY(document->marks().isEmpty());
        canvas.commitText();
        const auto committed = canvas.grab().toImage();
        QVERIFY(saveEvidence("editor-inline-committed.png", committed));
        QCOMPARE(document->marks().size(), 1);
        QCOMPARE(document->marks().first().text, value);
        QCOMPARE(document->marks().first().a, QPointF(at));
        const auto live = redInk(editing);
        const auto saved = redInk(committed);
        QVERIFY(!live.isEmpty() && !saved.isEmpty());
        // Native text hinting can differ slightly from the exported glyph path.
        qInfo() << "Live ink" << live << "committed ink" << saved << "DPR" << dpr;
        QVERIFY(qAbs(live.left() - saved.left()) <= 3 * dpr);
        QVERIFY(qAbs(live.top() - saved.top()) <= 3 * dpr);
        QVERIFY(qAbs(live.bottom() - saved.bottom()) <= 5 * dpr);
        document->history()->undo();
        QCOMPARE(canvas.grab().toImage(), before);
        document->history()->redo();
        QCOMPARE(canvas.grab().toImage(), committed);
    }
};

QTEST_MAIN(EditorOverlayTests)
#include "tst_editoroverlay.moc"
