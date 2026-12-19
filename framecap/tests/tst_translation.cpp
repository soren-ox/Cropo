#include "ocr.h"
#include "editor.h"
#include "history.h"
#include "selection.h"
#include <QApplication>
#include <QDir>
#include <QJsonObject>
#include <QPainter>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace {
QImage sample(bool dark) {
    QImage image(744, 226, QImage::Format_RGB32);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient background(0, 0, 0, image.height());
    background.setColorAt(0, dark ? QColor("#142338") : QColor("#FAFBFF"));
    background.setColorAt(1, dark ? QColor("#263B57") : QColor("#E7EDF7"));
    p.fillRect(image.rect(), background);
    QFont font("Segoe UI");
    font.setPixelSize(32);
    font.setWeight(QFont::DemiBold);
    p.setFont(font);
    p.setPen(dark ? Qt::white : QColor("#182739"));
    p.drawText(42, 59, "Good morning");
    font.setPixelSize(21);
    font.setWeight(QFont::Normal);
    p.setFont(font);
    p.drawText(42, 112, "Please select a language from the list.");
    p.setPen(dark ? QColor("#6EC3FF") : QColor("#0966BA"));
    p.drawText(42, 166, "Save your changes");
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#DA4839"));
    p.drawEllipse(QPointF(659, 65), 14, 14);
    return image;
}
bool save(const QImage &img, const QString &name) {
    const auto dir = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
    return dir.isEmpty() || img.save(QDir(dir).filePath(name + ".png"));
}
}

class TranslationTests : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        qApp->setStyle("Fusion");
        qApp->setStyleSheet(Appearance::styleSheet());
        qApp->setProperty("fixtureWithoutDesktop", true);
        qApp->setProperty("fixtureBackdrop", sample(false));
        Appearance::setOptions({});
    }
    void directReplacement_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void directReplacement() {
        QFETCH(bool, dark);
        const QString prefix = dark ? "dark" : "light";
        auto image = sample(dark);
        QVERIFY(save(image, prefix + "-before"));
        auto doc = std::make_shared<AnnotationDocument>(image);
        const auto cancel = std::make_shared<std::atomic_bool>(false);
        auto ocr = recognizeLocalText(image, "eng", cancel);
        qInfo() << ocr.text << ocr.language;
        QVERIFY2(ocr.ok, qPrintable(ocr.error));
        QVERIFY(ocr.text.contains("morning", Qt::CaseInsensitive));
        QCOMPARE(ocr.lines.size(), 3);
        for (const auto &line : ocr.lines) {
            QVERIFY(!line.words.isEmpty());
            for (const auto &word : line.words) QVERIFY(image.rect().contains(word));
        }
        auto result = translateEnglishLines(ocr.lines, cancel);
        QVERIFY2(result.ok, qPrintable(result.error));
        for (const auto &line : result.lines) qInfo() << line.text << line.words;
        auto marks = translationMarks(image, result.lines);
        QCOMPARE(marks.size(), 3);
        QCOMPARE(marks[0].text, QStringLiteral("早上好"));
        QVERIFY(marks[1].text.contains(QStringLiteral("语言")));
        for (const auto &mark : marks) {
            QVERIFY(!mark.replacedWords.isEmpty());
            QVERIFY(!mark.text.contains("<unk>"));
            QRect row;
            for (const auto &word : mark.replacedWords) row |= word;
            QVERIFY(QRectF(row.adjusted(-1, -2, 2, 2)).contains(annotationBounds(mark)));
        }
        QVERIFY(doc->addTranslations(marks));
        const auto after = doc->render();
        QVERIFY(save(after, prefix + "-after"));
        QVERIFY(save(replacementBase(image, marks), prefix + "-clean"));
        QCOMPARE(doc->source(), image);
        QVERIFY(after != image.convertToFormat(after.format()));
        QCOMPARE(after.copy(530, 0, 214, 226), image.copy(530, 0, 214, 226).convertToFormat(after.format()));
        QCOMPARE(doc->history()->count(), 1);
        doc->history()->undo();
        QCOMPARE(doc->render(), image.convertToFormat(after.format()));
        doc->history()->redo();
        QCOMPARE(doc->render(), after);
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QString id;
        {
            HistoryStore store(tmp.path());
            QTRY_VERIFY_WITH_TIMEOUT(store.ready(), 5000);
            id = store.remember(doc);
            QVERIFY(!id.isEmpty());
            QVERIFY(store.flush());
        }
        HistoryStore disk(tmp.path());
        QTRY_VERIFY_WITH_TIMEOUT(disk.ready(), 5000);
        DocumentPtr restored;
        QString error;
        disk.openDocument(id, [&](DocumentPtr d, QString e) { restored = d; error = e; });
        QTRY_VERIFY_WITH_TIMEOUT(restored || !error.isEmpty(), 5000);
        QVERIFY2(restored, qPrintable(error));
        QVERIFY(restored->marks() == marks);
        QCOMPARE(restored->render(), after);
        cancel->store(true);
        QVERIFY(!translateEnglishLines(ocr.lines, cancel).ok);
    }
    void scanRespectsMotionAndReusesCanvas() {
        auto doc = std::make_shared<AnnotationDocument>(sample(true));
        QWidget surface;
        surface.setAttribute(Qt::WA_DontShowOnScreen);
        surface.resize(doc->source().size());
        AnnotationCanvas canvas(&surface);
        canvas.setGeometry(surface.rect());
        canvas.setDocument(doc);
        ScanLight light(&canvas);
        surface.show();
        const auto before = canvas.grab().toImage();
        const auto restore = qScopeGuard([] { Appearance::setOptions({}); });
        Appearance::setOptions({true, false, false});
        light.setRunning(true);
        QVERIFY(light.isHidden());
        light.complete();
        QCOMPARE(canvas.grab().toImage(), before);
        Appearance::setOptions({false, false, false, .1, 1.});
        if (Appearance::options().reducedMotion || Appearance::options().highContrast) return;
        light.setRunning(true);
        light.complete();
        QTest::qWait(120);
        QVERIFY(!light.isHidden());
        light.setRunning(true);
        QTest::qWait(420);
        QVERIFY(!light.isHidden());
        light.setRunning(false);
        QCOMPARE(canvas.grab().toImage(), before);
        QVERIFY(doc->marks().isEmpty());
    }
    void toolAndSweep() {
        auto doc = std::make_shared<AnnotationDocument>(sample(false));
        QWidget surface;
        surface.setAttribute(Qt::WA_DontShowOnScreen);
        surface.resize(doc->source().size());
        AnnotationCanvas canvas(&surface);
        canvas.setGeometry(surface.rect());
        canvas.setDocument(doc);
        surface.show();
        auto *light = new ScanLight(&canvas);
        QPointer<OcrWindow> w = new OcrWindow(doc, &surface);
        w->setAttribute(Qt::WA_DontShowOnScreen);
        connect(w, &OcrWindow::scanning, light, &ScanLight::setRunning);
        connect(w, &OcrWindow::succeeded, light, &ScanLight::complete);
        QSignalSpy completed(w, &OcrWindow::succeeded);
        connect(w, &OcrWindow::succeeded, &surface, [&] {
            QTimer::singleShot(185, w, [&] {
                if (w) {
                    save(w->grab().toImage(), "translate-success");
                    save(canvas.grab().toImage(), "sweep-reveal");
                }
            });
        });
        w->show();
        const auto opt = Appearance::options();
        const bool animated = !opt.reducedMotion && !opt.highContrast && opt.motion > 0;
        if (animated) {
            QTRY_VERIFY_WITH_TIMEOUT(!light->isHidden(), 1500);
        } else {
            QVERIFY(light->isHidden());
        }
        QTest::qWait(480);
        if (w) QVERIFY(save(w->grab().toImage(), "translate-wait"));
        QVERIFY(save(canvas.grab().toImage(), "sweep"));
        QTRY_VERIFY_WITH_TIMEOUT(!w || completed.count() == 1, 20000);
        if (w) qInfo() << w->findChild<QLabel *>("translationStatus")->text();
        QTRY_VERIFY_WITH_TIMEOUT(!w, 2000);
        QCOMPARE(completed.count(), 1);
        QVERIFY(!light->isVisible());
        QCOMPARE(doc->marks().size(), 3);
        QCOMPARE(doc->history()->count(), 1);
        QVERIFY(save(canvas.grab().toImage(), "sweep-finished"));
        auto *again = new OcrWindow(doc, &surface);
        again->setAttribute(Qt::WA_DontShowOnScreen);
        QPointer<OcrWindow> repeated(again);
        again->show();
        QTRY_VERIFY_WITH_TIMEOUT(!repeated, 12000);
        QCOMPARE(doc->marks().size(), 3);
        QCOMPARE(doc->history()->count(), 1);
    }
    void recognizeAndSwitchLanguage() {
        QPointer<OcrWindow> w = new OcrWindow(sample(false), nullptr, true);
        w->setAttribute(Qt::WA_DontShowOnScreen);
        w->show();
        auto *combo = w->findChild<QComboBox *>("ocrLanguages");
        auto *edit = w->findChild<QPlainTextEdit *>("ocrText");
        QVERIFY(combo && edit);
        QTRY_VERIFY_WITH_TIMEOUT(combo->findData("eng") >= 0 && combo->isEnabled(), 12000);
        for (int i = 0; i < combo->count(); ++i) qInfo() << combo->itemText(i);
        combo->setCurrentIndex(combo->findData("eng"));
        emit combo->activated(combo->currentIndex());
        QTRY_VERIFY_WITH_TIMEOUT(!edit->isReadOnly(), 12000);
        QVERIFY(edit->toPlainText().contains("language"));
        QVERIFY(save(w->grab().toImage(), "ocr-english"));
        const auto edited = QStringLiteral("手动修改的识别结果");
        edit->setPlainText(edited);
        combo->addItem("Missing test language", "zz-ZZ");
        combo->setCurrentIndex(combo->count() - 1);
        emit combo->activated(combo->currentIndex());
        QTRY_VERIFY_WITH_TIMEOUT(!edit->isReadOnly(), 12000);
        QCOMPARE(edit->toPlainText(), edited);
        QVERIFY(w->findChild<QPushButton *>("capture")->isEnabled());
        QCOMPARE(w->findChild<QPushButton *>("capture")->text(), QStringLiteral("复制原内容"));
        QVERIFY(w->findChild<QLabel *>("ocrStatus")->text().contains(QStringLiteral("保留上次内容")));
        w->reject();
        QTRY_VERIFY(!w);
    }
    void preserveUncertainOrMixedText() {
        const QVector<QRect> words{QRect(3, 4, 32, 12)};
        const QVector<OcrLine> lines{{"TOOT", words, false}, {QStringLiteral("设置 Cropo"), words},
                                     {"https://example.com", words}, {"me@example.com", words}};
        auto result = translateEnglishLines(lines, std::make_shared<std::atomic_bool>(false));
        QVERIFY(!result.ok);
        QVERIFY(result.lines.isEmpty());
    }
    void fittedFontAndInlineEditing() {
        auto doc = std::make_shared<AnnotationDocument>(sample(false));
        AnnotationCanvas canvas;
        canvas.resize(doc->source().size());
        canvas.setDocument(doc);
        EditorBar bar(&canvas);
        Annotation label;
        label.tool = MarkTool::Text;
        label.text = QStringLiteral("早上好");
        label.a = label.b = QPointF(42, 26);
        label.fontSize = 31;
        label.replacedWords = {QRect(43, 35, 77, 24), QRect(132, 35, 121, 31)};
        QVERIFY(doc->addTranslations({label}));
        QTest::mouseDClick(&canvas, Qt::LeftButton, Qt::NoModifier,
                           annotationBounds(label).center().toPoint());
        auto *editor = canvas.findChild<QPlainTextEdit *>("annotationText");
        QVERIFY(editor && !editor->isHidden());
        QComboBox *font = nullptr;
        for (auto *combo : bar.findChildren<QComboBox *>()) {
            if (combo->findText("28 px") >= 0) font = combo;
        }
        QVERIFY(font);
        QCOMPARE(font->currentText(), "31 px");
        editor->setPlainText(QStringLiteral("早安"));
        canvas.commitText();
        QCOMPARE(doc->marks().first().text, QStringLiteral("早安"));
        QCOMPARE(doc->marks().first().replacedWords, label.replacedWords);
        doc->history()->undo();
        QCOMPARE(doc->marks().first().text, label.text);
        doc->history()->undo();
        QVERIFY(doc->marks().isEmpty());
    }
    void closeCancelsWithoutChanges() {
        auto doc = std::make_shared<AnnotationDocument>(sample(false));
        QPointer<OcrWindow> w = new OcrWindow(doc, nullptr);
        QSignalSpy scans(w, &OcrWindow::scanning);
        w->setAttribute(Qt::WA_DontShowOnScreen);
        w->show();
        w->recognize();
        w->reject();
        QCOMPARE(scans.size(), 2);
        QVERIFY(!scans.last().first().toBool());
        QTRY_VERIFY(!w);
        QTest::qWait(250);
        QVERIFY(doc->marks().isEmpty());
        QVERIFY(!doc->history()->canUndo());
    }
};

QTEST_MAIN(TranslationTests)
#include "tst_translation.moc"
