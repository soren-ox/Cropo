#include "editor.h"
#include <QApplication>
#include <QDir>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalSpy>
#include <QTest>

namespace {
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
