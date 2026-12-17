#include "controller.h"
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QPlainTextEdit>
#include <QtMath>
#include <QLayout>
#include <QPainter>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QInputMethodEvent>
#include <QTextDocument>
#include <QStyleOptionComboBox>
#include <QHelpEvent>
#include <QHideEvent>
#include <QLineEdit>
#include <QTest>
#include <algorithm>

class StageCTests : public QObject {
    Q_OBJECT
    QImage source(QSize size = {640, 400}, QColor color = Qt::white) {
        QImage image(size, QImage::Format_ARGB32);
        image.fill(color);
        return image;
    }
    Annotation arrow() {
        Annotation m;
        m.tool = MarkTool::Arrow;
        m.a = {70, 210};
        m.b = {350, 75};
        m.width = 6;
        m.color = QColor("#007aff");
        return m;
    }
    void drag(AnnotationCanvas &canvas, QPoint from, QPoint to) {
        QMouseEvent down(QEvent::MouseButtonPress, from, from, Qt::LeftButton, Qt::LeftButton,
                         Qt::NoModifier);
        QApplication::sendEvent(&canvas, &down);
        QMouseEvent move(QEvent::MouseMove, to, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &move);
        QMouseEvent up(QEvent::MouseButtonRelease, to, to, Qt::LeftButton, Qt::NoButton,
                       Qt::NoModifier);
        QApplication::sendEvent(&canvas, &up);
    }
  private slots:
    void roundCornersKeepPixelsAndDimensions() {
        const auto original = source({237, 143}, QColor("#224466"));
        AnnotationDocument doc(original);
        doc.setRounded(true); // Library mask remains covered; no product UI enables it.
        const auto result = doc.render();
        QCOMPARE(result.size(), original.size());
        QCOMPARE(result.devicePixelRatio(), 1.0);
        QCOMPARE(result.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(result.pixelColor(236, 142).alpha(), 0);
        QCOMPARE(result.pixelColor(20, 0), original.pixelColor(20, 0));
        QCOMPARE(result.pixelColor(118, 71), original.pixelColor(118, 71));
        bool antialiased = false;
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                int a = result.pixelColor(x, y).alpha();
                if (a > 0 && a < 255) {
                    antialiased = true;
                }
            }
        }
        QVERIFY(antialiased);
        QCOMPARE(doc.source(), original);
        doc.setRounded(false);
        QCOMPARE(doc.render(), original.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        doc.history()->undo();
        QCOMPARE(doc.render(), result);
        doc.history()->redo();
        QVERIFY(!doc.rounded());
    }
    void smallImagesAndAlpha() {
        for (const QSize size : {QSize(1, 1), QSize(2, 13), QSize(31, 17)}) {
            AnnotationDocument doc(source(size));
            QCOMPARE(doc.render().size(), size);
            QVERIFY(!doc.render().isNull());
        }
        auto image = source();
        image.setPixelColor(200, 200, QColor(20, 40, 60, 128));
        AnnotationDocument doc(image);
        QCOMPARE(doc.render().pixelColor(200, 200).alpha(), 128);
        QCOMPARE(doc.source(), image);
    }
    void inkBoundsMatchRaster_data() {
        QTest::addColumn<int>("kind");
        for (int type = 1; type <= 5; ++type) {
            QTest::newRow(qPrintable(QString::number(type))) << type;
        }
    }
    void inkBoundsMatchRaster() {
        QFETCH(int, kind);
        Annotation m = arrow();
        m.tool = MarkTool(kind);
        m.a = {60, 55};
        m.b = {330, 230};
        m.width = 7;
        m.text = QStringLiteral("中文 Abgj\n第二行 123");
        m.fontSize = 32;
        m.points = {{50, 70}, {100, 40}, {230, 120}, {320, 88}};
        AnnotationDocument doc(source({640, 400}, Qt::transparent));
        doc.setRounded(false);
        doc.add(m);
        QRect actual;
        QPoint sample;
        for (int y = 0; y < 400; ++y) {
            for (int x = 0; x < 640; ++x) {
                if (qAlpha(doc.render().pixel(x, y))) {
                    actual = actual.united(QRect(x, y, 1, 1));
                    sample = {x, y};
                }
            }
        }
        const auto vector = annotationBounds(m);
        QVERIFY(!actual.isEmpty());
        QVERIFY2(vector.adjusted(-1, -1, 1, 1).contains(QRectF(actual)),
                 qPrintable(QString("vector %1,%2 %3x%4 raster %5,%6 %7x%8")
                                .arg(vector.x())
                                .arg(vector.y())
                                .arg(vector.width())
                                .arg(vector.height())
                                .arg(actual.x())
                                .arg(actual.y())
                                .arg(actual.width())
                                .arg(actual.height())));
        QVERIFY(std::abs(actual.left() - vector.left()) < 3);
        QVERIFY(std::abs(actual.right() + 1 - vector.right()) < 3);
        QVERIFY(std::abs(actual.top() - vector.top()) < 3);
        QVERIFY(std::abs(actual.bottom() + 1 - vector.bottom()) < 3);
        QCOMPARE(doc.hit(sample, 2), 0);
    }
    void undoRedoBranchAndEditing() {
        AnnotationDocument doc(source());
        const auto empty = doc.render();
        auto m = arrow();
        doc.add(m);
        const auto added = doc.render();
        auto moved = translated(m, {15, 20});
        doc.replace(0, moved);
        const auto afterMove = doc.render();
        QVERIFY(afterMove != added);
        doc.remove(0);
        QCOMPARE(doc.render(), empty);
        doc.history()->undo();
        QCOMPARE(doc.render(), afterMove);
        doc.history()->undo();
        QCOMPARE(doc.render(), added);
        doc.history()->undo();
        QCOMPARE(doc.render(), empty);
        doc.history()->redo();
        QCOMPARE(doc.render(), added);
        doc.history()->redo();
        QCOMPARE(doc.render(), afterMove);
        doc.history()->undo();
        doc.setRounded(true);
        QVERIFY(!doc.history()->canRedo());
        doc.history()->undo();
        QCOMPARE(doc.render(), added);
    }
    void canvasCoordinatesAndGestures_data() {
        QTest::addColumn<int>("displayWidth");
        QTest::newRow("half") << 320;
        QTest::newRow("native") << 640;
        QTest::newRow("double") << 1280;
    }
    void canvasCoordinatesAndGestures() {
        QFETCH(int, displayWidth);
        auto doc = std::make_shared<AnnotationDocument>(source());
        AnnotationCanvas canvas;
        canvas.resize(displayWidth, displayWidth * 400 / 640);
        canvas.setDocument(doc);
        const double scale = displayWidth / 640.0;
        canvas.setTool(MarkTool::Rectangle);
        drag(canvas, QPoint(qRound(60 * scale), qRound(60 * scale)),
             QPoint(qRound(240 * scale), qRound(180 * scale)));
        QCOMPARE(doc->marks().size(), 1);
        QCOMPARE(doc->marks()[0].a, QPointF(60, 60));
        QCOMPARE(doc->marks()[0].b, QPointF(240, 180));
        canvas.setTool(MarkTool::Select);
        drag(canvas, QPoint(qRound(60 * scale), qRound(100 * scale)),
             QPoint(qRound(90 * scale), qRound(120 * scale)));
        QCOMPARE(doc->marks()[0].a, QPointF(90, 80));
        QKeyEvent undo(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(canvas.handleKey(&undo));
        QCOMPARE(doc->marks()[0].a, QPointF(60, 60));
        QKeyEvent redo(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(canvas.handleKey(&redo));
        QCOMPARE(doc->marks()[0].a, QPointF(90, 80));
    }
    void toolSwitchCancelsUncommittedDraftAndMove() {
        auto doc = std::make_shared<AnnotationDocument>(source());
        AnnotationCanvas canvas;
        canvas.resize(640, 400);
        canvas.setDocument(doc);
        canvas.setTool(MarkTool::Rectangle);
        QMouseEvent down(QEvent::MouseButtonPress, QPointF(60, 60), QPointF(60, 60), Qt::LeftButton,
                         Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &down);
        QMouseEvent move(QEvent::MouseMove, QPointF(240, 180), QPointF(240, 180), Qt::NoButton,
                         Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &move);
        canvas.setTool(MarkTool::Pen);
        QMouseEvent up(QEvent::MouseButtonRelease, QPointF(240, 180), QPointF(240, 180),
                       Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &up);
        QCOMPARE(doc->marks().size(), 0);
        canvas.setTool(MarkTool::Rectangle);
        drag(canvas, {60, 60}, {240, 180});
        QCOMPARE(doc->marks().size(), 1);
        const auto original = doc->marks().first();
        canvas.setTool(MarkTool::Select);
        QMouseEvent moveDown(QEvent::MouseButtonPress, QPointF(60, 100), QPointF(60, 100),
                             Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &moveDown);
        QMouseEvent moveExisting(QEvent::MouseMove, QPointF(100, 140), QPointF(100, 140),
                                 Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &moveExisting);
        canvas.setTool(MarkTool::Pen);
        QMouseEvent moveUp(QEvent::MouseButtonRelease, QPointF(100, 140), QPointF(100, 140),
                           Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &moveUp);
        QCOMPARE(doc->marks().size(), 1);
        QCOMPARE(doc->marks().first(), original);
    }
    void chineseTextCommitModifyCancel() {
        auto doc = std::make_shared<AnnotationDocument>(source());
        AnnotationCanvas canvas;
        canvas.resize(640, 400);
        canvas.setDocument(doc);
        canvas.setTool(MarkTool::Text);
        drag(canvas, {600, 360}, {600, 360});
        auto *edit = canvas.findChild<QPlainTextEdit *>();
        QVERIFY(edit);
        QVERIFY(!edit->isHidden());
        edit->setPlainText(QStringLiteral("边界文字\n第二行"));
        canvas.commitText();
        QCOMPARE(doc->marks().size(), 1);
        QVERIFY(QRectF(0, 0, 640, 400).contains(annotationBounds(doc->marks()[0])));
        const auto first = doc->marks()[0];
        auto changed = first;
        changed.text = QStringLiteral("修改中文");
        doc->replace(0, changed);
        doc->history()->undo();
        QCOMPARE(doc->marks()[0].text, first.text);
        drag(canvas, {100, 100}, {100, 100});
        edit->setPlainText(QStringLiteral("取消这段"));
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(edit, &escape);
        canvas.commitText();
        QCOMPARE(doc->marks().size(), 1);
    }
    void rectangularDefaultRetainsAllEdgePixels() {
        const auto original = source({237, 143}, QColor("#224466"));
        auto doc = std::make_shared<AnnotationDocument>(original);
        QVERIFY(!doc->rounded());
        QCOMPARE(doc->render(), original.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        AnnotationCanvas canvas;
        canvas.setDocument(doc);
        EditorBar bar(&canvas);
        bar.setDimensions(original.size());
        bar.ensurePolished();
        bar.adjustSize();
        for (auto *button : bar.findChildren<QToolButton *>()) {
            QVERIFY(!button->text().contains(QStringLiteral("圆角")));
            QVERIFY(!button->toolTip().contains(QStringLiteral("圆角")));
        }
    }
    void imePreeditCommitAndCancel() {
        auto doc = std::make_shared<AnnotationDocument>(source());
        AnnotationCanvas canvas;
        canvas.resize(320, 200);
        canvas.setDocument(doc);
        canvas.setTool(MarkTool::Text);
        drag(canvas, {100, 60}, {100, 60});
        auto *edit = canvas.findChild<QPlainTextEdit *>();
        QVERIFY(edit);
        QVERIFY(edit->placeholderText().isEmpty());
        QCOMPARE(edit->font().pixelSize(), 14);
        QVERIFY(canvas.imageRect().contains(QRectF(edit->geometry())));
        const QList<QInputMethodEvent::Attribute> attributes = {
            {QInputMethodEvent::Cursor, 2, 1, {}}};
        QInputMethodEvent preedit(QStringLiteral("ge ge"), attributes);
        QApplication::sendEvent(edit, &preedit);
        QVERIFY(edit->toPlainText().isEmpty());
        QVERIFY(!edit->isHidden());
        QCOMPARE(doc->marks().size(), 0);
        QInputMethodEvent commit;
        commit.setCommitString(QStringLiteral("哥哥"));
        QApplication::sendEvent(edit, &commit);
        QCOMPARE(edit->toPlainText(), QStringLiteral("哥哥"));
        QKeyEvent done(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier);
        QApplication::sendEvent(edit, &done);
        QCOMPARE(doc->marks().size(), 1);
        QCOMPARE(doc->marks().first().text, QStringLiteral("哥哥"));
        QCOMPARE(doc->marks().first().fontSize, 28.0);
        drag(canvas, {220, 150}, {220, 150});
        QInputMethodEvent composing(QStringLiteral("qu xiao"), attributes);
        QApplication::sendEvent(edit, &composing);
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(edit, &escape);
        QVERIFY(!edit->isHidden());
        QCOMPARE(doc->marks().size(), 1);
        QApplication::sendEvent(edit, &escape);
        QVERIFY(edit->isHidden());
        QCOMPARE(doc->marks().size(), 1);
        doc->history()->undo();
        QCOMPARE(doc->marks().size(), 0);
        doc->history()->redo();
        QCOMPARE(doc->marks().first().text, QStringLiteral("哥哥"));
    }
    void selectionUsesQueuedMouseEventCoordinates() {
        const auto monitors = enumerateMonitors(nullptr);
        QVERIFY(!monitors.isEmpty());
        auto monitor = monitors.first();
        monitor.logical = {0, 0, 800, 600};
        monitor.physical = {0, 0, 1000, 750};
        CaptureFrame frame;
        frame.monitors = {monitor};
        frame.physicalDesktop = monitor.physical;
        frame.pixels = source(monitor.physical.size(), QColor("#274a68"));
        SelectionSession session(frame);
        SelectionOverlay *view = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (auto *candidate = qobject_cast<SelectionOverlay *>(widget)) {
                view = candidate;
                break;
            }
        }
        QVERIFY(view);
        const QPointF start(80, 60), end(240, 180);
        QMouseEvent down(QEvent::MouseButtonPress, start, view->mapToGlobal(start.toPoint()),
                         Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view, &down);
        QMouseEvent up(QEvent::MouseButtonRelease, end, view->mapToGlobal(end.toPoint()),
                       Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view, &up);
        const auto expected =
            selectionBetween(localToPhysical(start, monitor, view->size()),
                             localToPhysical(end, monitor, view->size()), frame.physicalDesktop);
        QCOMPARE(session.selection(), expected);
    }
    void loupeIncrementalPaintMatchesFullPaint() {
        const auto monitors = enumerateMonitors(nullptr);
        QVERIFY(!monitors.isEmpty());
        auto monitor = monitors.first();
        monitor.logical = {0, 0, 800, 600};
        monitor.physical = {0, 0, 1000, 750};
        CaptureFrame frame;
        frame.monitors = {monitor};
        frame.physicalDesktop = monitor.physical;
        frame.pixels = source(monitor.physical.size(), QColor("#274a68"));
        SelectionSession session(frame);
        SelectionOverlay *overlay = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *view = qobject_cast<SelectionOverlay *>(w)) {
                overlay = view;
                break;
            }
        }
        QVERIFY(overlay);
        overlay->refresh(true, false);
        overlay->movePointer({100, 100});
        const double dpr = overlay->devicePixelRatioF();
        QImage partial(qCeil(overlay->width() * dpr), qCeil(overlay->height() * dpr),
                       QImage::Format_ARGB32_Premultiplied);
        partial.setDevicePixelRatio(dpr);
        partial.fill(Qt::transparent);
        overlay->render(&partial);
        for (int i = 0; i < 60; ++i) {
            const auto damage = overlay->movePointer({100 + (i * 79) % 780, 100 + (i * 47) % 530});
            {
                QPainter painter(&partial);
                overlay->render(&painter, damage.topLeft(), QRegion(damage));
            }
            QImage full(partial.size(), partial.format());
            full.setDevicePixelRatio(dpr);
            full.fill(Qt::transparent);
            overlay->render(&full);
            QVERIFY2(partial == full,
                     qPrintable(QString("Incremental loupe repaint differs at movement %1, DPR %2")
                                    .arg(i)
                                    .arg(dpr)));
        }
    }
    void surfacesHaveTransparentCornersAndAlignedControls() {
        SurfaceMenu menu;
        menu.addAction(QStringLiteral("开始截图\tF1"));
        menu.addAction(QStringLiteral("从剪贴板贴图"));
        menu.addSeparator();
        menu.addAction(QStringLiteral("退出 Cropo"));
        menu.ensurePolished();
        menu.adjustSize();
        const auto image = menu.grab().toImage();
        QVERIFY(image.hasAlphaChannel());
        // Native DWM owns antialiased outer clipping; software fallback owns
        // its own alpha curve. Native corners are checked on the real desktop.
        if (menu.property("nativeGlass").toBool()) {
            QVERIFY(image.pixelColor(0, 0).alpha() >= 165);
            QVERIFY(image.pixelColor(image.width() - 1, image.height() - 1).alpha() >= 165);
        } else {
            QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
            QCOMPARE(image.pixelColor(image.width() - 1, image.height() - 1).alpha(), 0);
        }
        const int centerAlpha = image.pixelColor(image.width() / 2, image.height() - 5).alpha();
        QVERIFY(centerAlpha >= (menu.property("nativeGlass").toBool() ? 30 : 195));
        QVERIFY(Appearance::options().reducedTransparency || Appearance::options().highContrast ||
                centerAlpha < 255);
        Appearance::setOptions({false, true, false});
        const auto opaque = menu.grab().toImage();
        QCOMPARE(opaque.pixelColor(opaque.width() / 2, opaque.height() - 5).alpha(), 255);
        QCOMPARE(opaque.pixelColor(0, 0).alpha(), 0);
        Appearance::setOptions({});
        AnnotationCanvas canvas;
        canvas.setDocument(std::make_shared<AnnotationDocument>(source()));
        EditorBar bar(&canvas);
        bar.setDimensions({640, 400});
        bar.ensurePolished();
        bar.adjustSize();
        const auto rendered =
            bar.grab(); // Deliver hidden resize events before reading the rendered layout.
        QVERIFY(!rendered.isNull());
        QRect previous;
        for (auto *button :
             bar.findChildren<QToolButton *>(QString(), Qt::FindDirectChildrenOnly)) {
            QVERIFY2(bar.rect().contains(button->geometry()),
                     qPrintable(QString("%1: button (%2,%3 %4x%5), bar %6x%7")
                                    .arg(button->objectName())
                                    .arg(button->x())
                                    .arg(button->y())
                                    .arg(button->width())
                                    .arg(button->height())
                                    .arg(bar.width())
                                    .arg(bar.height())));
            if (button->iconSize() == QSize(22, 22)) {
                QCOMPARE(button->size(), QSize(36, 36));
                if (!previous.isNull()) {
                    QVERIFY(!previous.intersects(button->geometry()));
                }
                previous = button->geometry();
            }
        }
        for (auto *combo : bar.findChildren<QComboBox *>()) {
            QVERIFY(bar.rect().contains(combo->geometry()));
            QStyleOptionComboBox option;
            option.initFrom(combo);
            option.currentText = combo->currentText();
            option.editable = false;
            option.frame = true;
            const auto field = combo->style()->subControlRect(QStyle::CC_ComboBox, &option,
                                                              QStyle::SC_ComboBoxEditField, combo);
            for (int i = 0; i < combo->count(); ++i) {
                QVERIFY2(
                    combo->fontMetrics().horizontalAdvance(combo->itemText(i)) + 2 <= field.width(),
                    qPrintable(
                        QString("Clipped %1: requires %2px, available %3px")
                            .arg(combo->itemText(i))
                            .arg(combo->fontMetrics().horizontalAdvance(combo->itemText(i)) + 2)
                            .arg(field.width())));
            }
        }
        const QString folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QVERIFY(menu.grab().save(folder + "/stagec-menu.png"));
        }
    }
    void clippingAndAtomicPngExport() {
        AnnotationDocument doc(source({320, 200}, Qt::transparent));
        auto m = arrow();
        m.a = {-20, -10};
        m.b = {350, 230};
        m.width = 12;
        doc.add(m);
        Annotation text;
        text.tool = MarkTool::Text;
        text.a = {290, 175};
        text.text = QStringLiteral("出界文字");
        doc.add(text);
        QTemporaryDir dir;
        QString error;
        const auto path = dir.filePath("export.png");
        QVERIFY(savePngAtomic(doc.render(), path, &error));
        const QImage loaded(path);
        QCOMPARE(loaded.size(), QSize(320, 200));
        QCOMPARE(loaded.convertToFormat(QImage::Format_ARGB32_Premultiplied), doc.render());
        QVERIFY(loaded.pixelColor(0, 0).alpha() >
                0); // Rectangular canvas retains the arrow crossing this corner.
    }
    void screenshotAndPinShareLayersAndHistory() {
        QString error;
        const auto monitors = enumerateMonitors(&error);
        QVERIFY(!monitors.isEmpty());
        CaptureFrame frame;
        frame.monitors = monitors;
        for (const auto &m : monitors) {
            frame.physicalDesktop = frame.physicalDesktop.united(m.physical);
        }
        frame.pixels = source(frame.physicalDesktop.size(), QColor("#e1eaf4"));
        SelectionSession session(frame);
        SelectionOverlay *view = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *o = qobject_cast<SelectionOverlay *>(w)) {
                view = o;
                break;
            }
        }
        QVERIFY(view);
        const auto origin = view->monitor().physical.topLeft() + QPoint(80, 80);
        session.press(view, origin);
        session.release(view, origin + QPoint(640, 400));
        auto doc = session.document();
        QVERIFY(doc);
        doc->add(arrow());
        PinWindow pin(doc);
        QCOMPARE(pin.original(), doc->source());
        QCOMPARE(pin.document()->render(), session.selectedImage());
        auto text = Annotation();
        text.tool = MarkTool::Text;
        text.a = {40, 40};
        text.text = QStringLiteral("共享编辑器");
        pin.document()->add(text);
        QCOMPARE(session.document()->marks().size(), 2);
        QCOMPARE(session.selectedImage(), pin.document()->render());
        pin.document()->history()->undo();
        QCOMPARE(doc->marks().size(), 1);
        QCOMPARE(session.selectedImage(), pin.document()->render());
    }
    void springCanReverseAndAccessibility() {
        SpringValue spring;
        for (int i = 0; i < 10; ++i) {
            spring.advance(0.016);
        }
        QVERIFY(spring.value > 0 && spring.value < 1);
        const double velocity = spring.velocity;
        spring.target = 0;
        QCOMPARE(spring.velocity, velocity);
        spring.advance(0.016);
        for (int i = 0; i < 80; ++i) {
            spring.advance(0.016);
        }
        QVERIFY(spring.settled());
        QVERIFY(std::abs(spring.value) < 0.002);
        Appearance::setOptions({true, true, true});
        GlassSurface surface;
        surface.resize(300, 80);
        surface.reveal();
        QVERIFY(!surface.graphicsEffect());
        QCOMPARE(surface.windowOpacity(), 1.0);
        const auto pixels = surface.grab().toImage();
        QCOMPARE(pixels.pixelColor(pixels.rect().center()).alpha(), 255);
        Appearance::setOptions({});
        surface.hide();
    }
    void renderUiEvidence() {
        const QString folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (folder.isEmpty()) {
            return;
        }
        QDir().mkpath(folder);
        auto doc = std::make_shared<AnnotationDocument>(source({1000, 620}, QColor("#eaf0f6")));
        Annotation title;
        title.tool = MarkTool::Text;
        title.a = {80, 65};
        title.fontSize = 44;
        title.color = QColor("#203149");
        title.text = QStringLiteral("Cropo · 每一笔，清晰如初");
        doc->add(title);
        Annotation box;
        box.a = {80, 180};
        box.b = {570, 410};
        box.width = 4;
        box.color = QColor("#007aff");
        doc->add(box);
        auto a = arrow();
        a.a = {710, 460};
        a.b = {490, 320};
        a.color = QColor("#ff453a");
        doc->add(a);
        Appearance::setOptions({true, false, false});
        EditorWindow window(doc);
        window.resize(1000, 760);
        window.ensurePolished();
        window.layout()->activate();
        QVERIFY(window.grab().save(folder + "/stagec-editor.png"));
        QVERIFY(doc->render().save(folder + "/stagec-export.png"));
        auto *editorBar = window.findChild<EditorBar *>();
        QVERIFY(editorBar);
        QVERIFY(editorBar->grab().save(folder + "/stagec-toolbar.png"));
        auto *textTool = editorBar->findChild<QToolButton *>("text");
        QVERIFY(textTool);
        QHelpEvent hint(QEvent::ToolTip, QPoint(10, 10), QPoint(400, 300));
        QApplication::sendEvent(textTool, &hint);
        QWidget *popup = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == "framecapHint") {
                popup = widget;
            }
        }
        QVERIFY(popup);
        QVERIFY(popup->grab().save(folder + "/stagec-tooltip.png"));
        QHideEvent hide;
        QApplication::sendEvent(&window, &hide);
        QVERIFY(!popup->isVisible());
        AnnotationCanvas input;
        input.resize(520, 260);
        input.setDocument(
            std::make_shared<AnnotationDocument>(source({520, 260}, QColor("#8da8be"))));
        input.setTool(MarkTool::Text);
        drag(input, {100, 70}, {100, 70});
        input.findChild<QPlainTextEdit *>()->setPlainText(
            QStringLiteral("中文文字标注\nCtrl+Enter 完成"));
        QVERIFY(input.grab().save(folder + "/stagec-text-input.png"));
        QTemporaryDir settings;
        QSettings config(settings.filePath("visual.ini"), QSettings::IniFormat);
        config.setValue("hotkey", "Ctrl+Shift+F23");
        config.sync();
        Controller controller(config.fileName());
        QWidget *panel = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->windowTitle() == QStringLiteral("Cropo")) {
                panel = widget;
            }
        }
        QVERIFY(panel);
        panel->ensurePolished();
        panel->adjustSize();
        QVERIFY(panel->grab().save(folder + "/stagec-panel.png"));
        auto *keyField = panel->findChild<QKeySequenceEdit *>();
        QVERIFY(keyField);
        auto *keyText = keyField->findChild<QLineEdit *>();
        QVERIFY(keyText);
        QCOMPARE(keyText->height(), keyField->height());
        Appearance::setOptions(
            {true, false,
             false}); // Stable visual evidence after Controller loaded appearance defaults.
        QString error;
        CaptureFrame frame;
        frame.monitors = enumerateMonitors(&error);
        QVERIFY(!frame.monitors.isEmpty());
        for (const auto &m : frame.monitors) {
            frame.physicalDesktop = frame.physicalDesktop.united(m.physical);
        }
        frame.pixels = source(frame.physicalDesktop.size(), QColor("#8da8be"));
        {
            QPainter p(&frame.pixels);
            QLinearGradient wallpaper(270, 240, 1320, 880);
            wallpaper.setColorAt(0, QColor("#3c246c"));
            wallpaper.setColorAt(0.53, QColor("#786abc"));
            wallpaper.setColorAt(1, QColor("#146b82"));
            p.fillRect(frame.pixels.rect(), wallpaper);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(192, 241, 255, 157), 3));
            for (int x = 0; x < frame.pixels.width() + 680; x += 137) {
                p.drawLine(x - 420, 0, x + 420, frame.pixels.height());
            }
        }
        SelectionSession session(frame);
        SelectionOverlay *overlay = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *o = qobject_cast<SelectionOverlay *>(w)) {
                overlay = o;
                break;
            }
        }
        QVERIFY(overlay);
        const auto at = overlay->monitor().physical.topLeft() + QPoint(300, 200);
        session.press(overlay, at);
        session.release(overlay, at + QPoint(900, 560));
        session.document()->add(arrow());
        QVERIFY(overlay->grab().save(folder + "/stagec-selection.png"));
        QKeyEvent clear(QEvent::KeyPress, Qt::Key_Backspace,
                        Qt::NoModifier); // Separate unselected fixture for the magnifier.
        SelectionSession empty(frame);
        SelectionOverlay *loupe = nullptr;
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *o = qobject_cast<SelectionOverlay *>(w)) {
                if (o != overlay) {
                    loupe = o;
                    break;
                }
            }
        }
        QVERIFY(loupe);
        QVERIFY(loupe->grab().save(folder + "/stagec-loupe.png"));
        Appearance::setOptions({});
    }
    void selectionPaintBudget() {
        QString error;
        const auto monitors = enumerateMonitors(&error);
        QVERIFY2(!monitors.isEmpty(), qPrintable(error));
        CaptureFrame frame;
        frame.monitors = monitors;
        for (const auto &m : monitors) {
            frame.physicalDesktop = frame.physicalDesktop.united(m.physical);
        }
        frame.pixels = QImage(frame.physicalDesktop.size(), QImage::Format_RGB32);
        frame.pixels.fill(QColor("#7192ac"));
        SelectionSession session(frame);
        SelectionOverlay *view = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (auto *candidate = qobject_cast<SelectionOverlay *>(widget)) {
                view = candidate;
                break;
            }
        }
        QVERIFY(view);
        const auto m = view->monitor();
        const QPoint start = m.physical.topLeft() + QPoint(180, 180);
        session.press(view, start);
        session.release(view, start + QPoint(600, 400));
        QImage output(qCeil(view->width() * view->devicePixelRatioF()),
                      qCeil(view->height() * view->devicePixelRatioF()),
                      QImage::Format_ARGB32_Premultiplied);
        output.setDevicePixelRatio(view->devicePixelRatioF());
        QList<double> samples;
        for (int i = 0; i < 33; ++i) {
            QElapsedTimer timer;
            timer.start();
            view->render(&output);
            if (i >= 3) {
                samples.append(timer.nsecsElapsed() / 1e6);
            }
        }
        double sum = 0;
        int over = 0;
        for (double ms : samples) {
            sum += ms;
            if (ms > 16.7) {
                ++over;
            }
        }
        auto sorted = samples;
        std::sort(sorted.begin(), sorted.end());
        const QJsonObject report{
            {"mean_ms", sum / samples.size()},
            {"p95_ms", sorted.at(28)},
            {"over_16_7_ms_percent", 100.0 * over / samples.size()},
            {"samples", samples.size()},
            {"width", output.width()},
            {"height", output.height()},
            {"qt_dpr", view->devicePixelRatioF()},
            {"measurement", "hidden native Qt widget software paint; synthetic image; excludes "
                            "desktop compositor and input latency"}};
        const QString path = qEnvironmentVariable("FRAMECAP_PERF_REPORT");
        if (!path.isEmpty()) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QJsonDocument(report).toJson());
        }
        qInfo().noquote() << QJsonDocument(report).toJson(QJsonDocument::Compact);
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
    StageCTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_stagec.moc"
