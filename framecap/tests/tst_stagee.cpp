#include "controller.h"
#include "hdr.h"
#include "ocr.h"
#include "recording.h"
#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QSlider>
#include <QPaintEvent>
#include <QColorSpace>
#include <cstdio>
#include <limits>

class StageETests : public QObject {
    Q_OBJECT
    static CaptureFrame frame() {
        QString error;
        CaptureFrame f;
        f.monitors = enumerateMonitors(&error);
        for (const auto &m : f.monitors) {
            f.physicalDesktop = f.physicalDesktop.united(m.physical);
        }
        f.pixels = QImage(f.physicalDesktop.size(), QImage::Format_RGB32);
        f.pixels.fill(QColor("#f8f7f4"));
        return f;
    }
    static SelectionOverlay *view(SelectionSession &s) {
        for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *v = qobject_cast<SelectionOverlay *>(w);
                v && v->canvas()->parentWidget() == v &&
                v->monitor().name == s.frame().monitors.first().name) {
                return v;
            }
        }
        return nullptr;
    }
  private slots:
    void controllerFollowsWindowsMotionPreference() {
        Appearance::setOptions({});
        const auto system = Appearance::options();
        const auto restore = qScopeGuard([] { Appearance::setOptions({}); });
        const QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("settings.ini");
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.setValue("hotkey", "Ctrl+Alt+Shift+F11");
            settings.setValue("appearance/reducedMotion", false);
            settings.setValue("appearance/reducedTransparency", !system.reducedTransparency);
            settings.setValue("appearance/highContrast", !system.highContrast);
            settings.sync();
            QCOMPARE(settings.status(), QSettings::NoError);
        }

        Controller controller(path);
        const auto appearance = Appearance::options();
        QCOMPARE(appearance.reducedMotion, system.reducedMotion);
        QCOMPARE(appearance.reducedTransparency, system.reducedTransparency);
        QCOMPARE(appearance.highContrast, system.highContrast);

        QMenu *menu = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == "trayMenu") {
                menu = qobject_cast<QMenu *>(widget);
                break;
            }
        }
        QVERIFY(menu);
        for (const auto *action : menu->actions()) {
            QVERIFY(action->text() != QStringLiteral("外观与辅助功能"));
        }
    }
    void levelPreviewAndInterruptedDragPersistFinalValue() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("settings.ini");
        QSettings settings(path, QSettings::IniFormat);
        settings.setValue("hotkey", "Ctrl+Alt+Shift+F11");
        const auto restore = qScopeGuard([] { Appearance::setOptions({}); });
        Controller controller(path);
        QToolButton *preferences = nullptr;
        for (auto *window : QApplication::topLevelWidgets()) {
            if (window->objectName() == "alpinePanel")
                preferences = window->findChild<QToolButton *>("capturePreferences");
        }
        QVERIFY(preferences);
        preferences->click();
        QWidget *dialog = nullptr;
        for (auto *window : QApplication::topLevelWidgets())
            if (window->objectName() == "preferences") dialog = window;
        QVERIFY(dialog);
        const auto system = Appearance::options();
        auto *slider = dialog->findChild<QSlider *>("glass/transparency");
        QVERIFY(slider);
        slider->setSliderDown(true);
        for (int i = 99; i >= 25; --i) slider->setValue(i);
        if (system.transparency > 0) QTRY_COMPARE(Appearance::options().transparency, .25);
        QVERIFY(!settings.contains("glass/transparency"));
        slider->setValue(62);
        QEvent lost(QEvent::UngrabMouse);
        QApplication::sendEvent(slider, &lost);
        QVERIFY(!slider->isSliderDown());
        QCOMPARE(settings.value("glass/transparency").toInt(), 62);
        slider->setValue(41);
        QTest::qWait(50);
        QCOMPARE(settings.value("glass/transparency").toInt(), 41);
        if (system.transparency > 0) QCOMPARE(Appearance::options().transparency, .41);
    }
    void pinFramePreferencePersists() {
        const QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("settings.ini");
        QSettings(path, QSettings::IniFormat).setValue("hotkey", "Ctrl+Alt+Shift+F11");
        const auto restore = qScopeGuard([] { Appearance::setOptions({}); });
        for (const bool expected : {false, true, false}) {
            Controller controller(path);
            auto *pins = controller.findChild<PinManager *>();
            QVERIFY(pins);
            QCOMPARE(pins->frameEnabled(), expected);
            QAction *frameAction = nullptr;
            for (auto *widget : QApplication::topLevelWidgets()) {
                if (widget->objectName() == "trayMenu") {
                    frameAction = widget->findChild<QAction *>("pinFrame");
                    break;
                }
            }
            QVERIFY(frameAction && frameAction->isCheckable());
            QCOMPARE(frameAction->text(), QStringLiteral("置顶贴图描边与阴影"));
            QCOMPARE(frameAction->isChecked(), expected);
            frameAction->trigger();
            QCOMPARE(pins->frameEnabled(), !expected);
            const QSettings settings(path, QSettings::IniFormat);
            QVERIFY(settings.contains("pins/outline"));
            QCOMPARE(settings.value("pins/outline").toBool(), !expected);
        }
    }
    void candidateHierarchyOcclusionAndClipping() {
        const QRect desktop(-1000, -400, 2000, 1000);
        QList<WindowTarget> targets = {{{-200, -100, 400, 300}, 1, false},
                                       {{-250, -150, 100, 100}, 1, true},
                                       {{-180, -80, 300, 180}, 1, true},
                                       {{-400, -200, 600, 400}, 2, false},
                                       {{-190, -90, 15, 15}, 2, true}};
        auto list = targetCandidates(targets, {-175, -75}, desktop);
        QCOMPARE(list.size(), 3);
        QCOMPARE(list.first(), QRect(-200, -100, 50, 50));
        QCOMPARE(list.last(), QRect(-200, -100, 400, 300));
        QVERIFY(!list.contains(QRect(-190, -90, 15, 15)));
        QVERIFY(targetCandidates(targets, {999, 500}, desktop).isEmpty());
    }
    void captureRevealCanBeInterrupted() {
        const auto restore = qScopeGuard([] { Appearance::setOptions({}); });
        const auto f = frame();
        QVERIFY(f.valid());
        SelectionSession s(f);
        auto *v = view(s);
        QVERIFY(v);
        v->setAttribute(Qt::WA_DontShowOnScreen);
        v->show();
        const auto a = f.monitors.first().physical.topLeft()+QPoint(100,100);
        const auto b = a+QPoint(110,87);
        auto findWave = [&] { return v->findChild<QWidget *>("captureReveal"); };
        Appearance::setOptions({true, false, false});
        s.reveal(a);
        QVERIFY(!findWave());
        Appearance::setOptions({});
        s.setRecordingMode(true);
        s.reveal(a);
        QVERIFY(!findWave());
        s.setRecordingMode(false);
        if (Appearance::options().reducedMotion || Appearance::options().highContrast)
            QSKIP("Motion is disabled");
        s.reveal(a);
        auto *wave = findWave();
        QVERIFY(wave && wave->isVisible());
        QVERIFY(wave->testAttribute(Qt::WA_TransparentForMouseEvents));
        QCOMPARE(wave->geometry(),v->rect());
        s.press(v,a);
        QVERIFY(!wave->isVisible());
        s.release(v,b);
        QCOMPARE(s.selectedImage(),cropFrame(f,s.selection()).convertToFormat(s.selectedImage().format()));
        QTRY_VERIFY(!findWave());
        QKeyEvent clear(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        s.key(&clear);
        s.reveal(a);
        QVERIFY(findWave());
        QTRY_VERIFY_WITH_TIMEOUT(!findWave(),1400);
        s.reveal(a);
        QVERIFY(findWave());
        s.hide();
        QTRY_VERIFY(!findWave());
    }
    void automaticClickTabManualDragAndDisable() {
        auto f = frame();
        QVERIFY(f.valid());
        const auto origin = f.monitors.first().physical.topLeft();
        const QRect outer(origin + QPoint(100, 100), QSize(600, 400)),
            inner(origin + QPoint(160, 160), QSize(200, 100));
        f.targets = {{outer, 1, false}, {inner, 1, true}};
        SelectionSession s(f);
        auto *v = view(s);
        QVERIFY(v);
        s.setAutomaticSelection(true);
        s.hover(inner.center());
        QCOMPARE(s.candidate(), inner);
        QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        s.key(&tab);
        QCOMPARE(s.candidate(), outer);
        s.press(v, inner.center());
        s.release(v, inner.center());
        QCOMPARE(s.selection(), outer);
        QCOMPARE(s.selectedImage().size(), outer.size());
        QKeyEvent clear(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        s.key(&clear);
        const auto a = inner.topLeft() + QPoint(20, 20), b = a + QPoint(120, 50);
        s.press(v, a);
        s.release(v, b);
        QCOMPARE(s.selection(), selectionBetween(a, b, f.physicalDesktop));
        s.key(&clear);
        s.setAutomaticSelection(false);
        s.hover(inner.center());
        QVERIFY(s.candidate().isEmpty());
        s.press(v, a);
        s.release(v, a);
        QVERIFY(s.selection().isEmpty());
    }
    void recordingSelectionKeepsOnlyStartCancelAndDimensions() {
        SelectionSession s(frame());
        s.setRecordingMode(true);
        auto *v = view(s);
        QVERIFY(v);
        auto *bar = v->findChild<EditorBar *>();
        QVERIFY(bar);
        const auto start = v->monitor().physical.topLeft() + QPoint(200, 200);
        s.press(v, start);
        s.release(v, start + QPoint(321, 241));
        int controls = 0;
        for (auto *b : bar->findChildren<QToolButton *>(QString(), Qt::FindDirectChildrenOnly)) {
            if (!b->isHidden()) {
                ++controls;
                QVERIFY(b->objectName() == "check" || b->objectName() == "close");
            }
        }
        QCOMPARE(controls, 2);
        QSignalSpy ocr(&s, &SelectionSession::ocrRequested);
        s.requestOcr();
        QCOMPARE(ocr.count(), 0);
        QSignalSpy output(&s, &SelectionSession::outputRequested);
        auto *confirm = bar->findChild<QToolButton *>("check");
        QVERIFY(confirm);
        confirm->click();
        QCOMPARE(output.count(), 1);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        s.key(&enter);
        QCOMPARE(output.count(), 2);
    }
    void magnifierHasNoGreenCrosshair() {
        SelectionSession s(frame());
        auto *v = view(s);
        QVERIFY(v);
        v->movePointer(v->monitor().physical.topLeft() + QPoint(500, 400));
        const auto image = v->grab().toImage().convertToFormat(QImage::Format_RGB32);
        int green = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (image.pixel(x, y) == qRgb(22, 163, 107)) {
                    ++green;
                }
            }
        }
        QCOMPARE(green, 0);
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QDir().mkpath(folder);
            QVERIFY(image.save(folder + "/stagee-loupe-no-green.png"));
        }
    }
    void halfFloatColorAndPitchedRotatedSurface() {
        QCOMPARE(halfToLinear(0x3c00), 1.0);
        QCOMPARE(halfToLinear(0xc000), -2.0);
        QCOMPARE(halfToLinear(1), std::ldexp(1.0, -24));
        QCOMPARE(halfToLinear(0x7e00), 0.0);
        QCOMPARE(toneMapScRgb(0, 0, 0), qRgb(0, 0, 0));
        const auto gray = toneMapScRgb(4, 4, 4);
        QCOMPARE(qRed(gray), qGreen(gray));
        QCOMPARE(qGreen(gray), qBlue(gray));
        QVERIFY(qRed(toneMapScRgb(8, 8, 8)) > qRed(gray));
        const uchar bytes[] = {0,   0, 255, 255, 0,   255, 0,   255, 9, 9, 9, 9,
                               255, 0, 0,   255, 255, 255, 255, 255, 9, 9, 9, 9};
        QString error;
        auto image = decodeDesktopSurface(bytes, 2, 2, 12, false, 0, &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(image.pixel(0, 0), qRgb(255, 0, 0));
        QCOMPARE(image.pixel(0, 1), qRgb(0, 0, 255));
        auto rotated = decodeDesktopSurface(bytes, 2, 2, 12, false, 90, &error);
        QCOMPARE(rotated.pixel(1, 0), qRgb(255, 0, 0));
        AnnotationDocument doc(image);
        QCOMPARE(doc.render().colorSpace(), QColorSpace(QColorSpace::SRgb));
        QVERIFY(decodeDesktopSurface(bytes, 2, 2, 7, false, 0, &error).isNull());
        QVERIFY(!error.isEmpty());
    }
    void capabilityInventory() {
        const auto capabilities = hdrCapabilities();
        qInfo().noquote() << QJsonDocument(capabilities.toJson()).toJson(QJsonDocument::Compact);
        QVERIFY2(!capabilities.outputs.isEmpty(), qPrintable(capabilities.error));
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QFile f(folder + "/hdr-capabilities.json");
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(capabilities.toJson()).toJson());
        }
    }
    void localOcrSyntheticTextAndCancellation() {
        QImage image(1100, 300, QImage::Format_RGB32);
        image.fill(Qt::white);
        {
            QPainter p(&image);
            p.setPen(Qt::black);
            p.setFont(QFont("Microsoft YaHei UI", 36));
            p.drawText(QRect(30, 30, 1040, 240), Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("Cropo 2026\n本地文字识别"));
        }
        auto cancellation = std::make_shared<std::atomic_bool>(false);
        auto result = recognizeLocalText(image, "auto", cancellation);
        QVERIFY2(result.ok, qPrintable(result.error));
        const auto evidence = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!evidence.isEmpty()) {
            image.save(evidence + "/ocr-synthetic.png");
            QFile f(evidence + "/ocr-raw.json");
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(QJsonObject{{"text", result.text}, {"language", result.language}})
                        .toJson());
        }
        QVERIFY2(result.text.contains("Cropo", Qt::CaseInsensitive), qPrintable(result.text));
        QVERIFY(result.text.contains("2026"));
        QVERIFY2(result.text.contains(QStringLiteral("本地文字")), qPrintable(result.text));
        qInfo().noquote() << result.language << result.text;
        cancellation->store(true);
        QVERIFY(!recognizeLocalText(image, "auto", cancellation).ok);
        cancellation->store(false);
        auto missing = recognizeLocalText(image, "zz-ZZ", cancellation);
        QVERIFY(!missing.ok);
        QVERIFY(!missing.error.isEmpty());
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QVERIFY(image.save(folder + "/ocr-synthetic.png"));
            QFile f(folder + "/ocr-synthetic.json");
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(QJsonObject{{"text", result.text},
                                              {"language", result.language},
                                              {"synthetic_only", true},
                                              {"offline", true}})
                        .toJson());
        }
    }
    void recorderSyntheticStartStopAndNoOverwrite() {
        QVERIFY2(!recordingBackendPath().isEmpty(), "Missing test tools/ffmpeg.exe");
        QTemporaryDir temporary;
        const auto output = temporary.filePath("合成录屏.mp4");
        Recorder recorder;
        QSignalSpy saved(&recorder, &Recorder::saved), failed(&recorder, &Recorder::failed);
        QString error;
        QVERIFY(!recorder.start({0, 0, 1, 1}, output, &error, true));
        QCOMPARE(recorder.state(), Recorder::Idle);
        QVERIFY2(recorder.start({-20, 10, 321, 241}, output, &error, true), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(recorder.state() == Recorder::Recording || failed.count(), 20000);
        QVERIFY2(failed.isEmpty(),
                 failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QVERIFY(!recorder.start({0, 0, 320, 240}, temporary.filePath("second.mp4"), &error, true));
        QTest::qWait(900);
        recorder.stop();
        recorder.stop();
        QTRY_COMPARE_WITH_TIMEOUT(recorder.state(), Recorder::Idle, 25000);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(saved.count(), 1);
        QVERIFY(QFileInfo(output).size() > 1000);
        QVERIFY(!recorder.start({0, 0, 320, 240}, output, &error, true));
        QProcess decoder;
        decoder.start(recordingBackendPath(), {"-v", "error", "-i", output, "-f", "null", "-"});
        QVERIFY(decoder.waitForFinished(15000));
        QCOMPARE(decoder.exitCode(), 0);
        const auto first = temporary.filePath("odd-first.png");
        decoder.start(recordingBackendPath(),
                      {"-v", "error", "-i", output, "-frames:v", "1", first});
        QVERIFY(decoder.waitForFinished(15000));
        QCOMPARE(QImage(first).size(), QSize(322, 242));
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QFile::remove(folder + "/recording-synthetic.mp4");
            QVERIFY(QFile::copy(output, folder + "/recording-synthetic.mp4"));
        }
    }
    void dxgiSdrCaptureGeometry() {
        const auto capabilities = hdrCapabilities();
        if (std::any_of(capabilities.outputs.begin(), capabilities.outputs.end(),
                        [](const HdrOutput &o) { return o.active; })) {
            QSKIP("SDR-only check requires SDR outputs");
        }
        QString error;
        auto monitors = enumerateMonitors(&error);
        auto captured = captureAdvancedDesktop(monitors);
        QVERIFY2(captured.valid(), qPrintable(captured.error));
        QCOMPARE(captured.pixels.size(), captured.physicalDesktop.size());
        for (const auto &m : monitors) {
            QCOMPARE(cropFrame(captured, m.physical).size(), m.physical.size());
        }
        // Validate in memory only; never persist the user's desktop image.
    }
    void nativeWindowSnapshotAndSelectedDesktopRecording() {
        // A separate, opaque synthetic window is the sole saved desktop content.
        QProcess fixture;
        fixture.start(QCoreApplication::applicationFilePath(), {"--fixture"});
        QVERIFY(fixture.waitForStarted(5000));
        struct Guard {
            QProcess &p;
            ~Guard() {
                p.kill();
                p.waitForFinished(3000);
            }
        } guard{fixture};
        QTRY_VERIFY_WITH_TIMEOUT(fixture.bytesAvailable() > 0, 5000);
        auto object = QJsonDocument::fromJson(fixture.readAllStandardOutput().trimmed()).object();
        QVERIFY(!object.isEmpty());
        const QRect area(object.value("x").toInt(), object.value("y").toInt(),
                         object.value("w").toInt(), object.value("h").toInt());
        QVERIFY(area.width() > 100 && area.height() > 100);
        QString error;
        const auto monitors = enumerateMonitors(&error);
        QRect desktop;
        for (const auto &m : monitors) {
            desktop = desktop.united(m.physical);
        }
        auto candidates = targetCandidates(snapshotWindowTargets(desktop),
                                           area.topLeft() + QPoint(10, 10), desktop);
        QVERIFY(!candidates.isEmpty());
        QVERIFY(candidates.last().contains(area));
        QTemporaryDir temporary;
        const auto path = temporary.filePath("selected.mp4");
        Recorder recorder;
        QSignalSpy saved(&recorder, &Recorder::saved), failed(&recorder, &Recorder::failed);
        QVERIFY2(recorder.start(area, path, &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(recorder.state() == Recorder::Recording || !failed.isEmpty(),
                                 20000);
        QVERIFY2(failed.isEmpty(),
                 failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QTest::qWait(800);
        recorder.stop();
        QTRY_COMPARE_WITH_TIMEOUT(recorder.state(), Recorder::Idle, 25000);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(saved.count(), 1);
        QProcess decode;
        const auto first = temporary.filePath("first.png");
        decode.start(recordingBackendPath(), {"-v", "error", "-i", path, "-frames:v", "1", first});
        QVERIFY(decode.waitForFinished(15000));
        QCOMPARE(decode.exitCode(), 0);
        QImage image(first);
        QCOMPARE(image.size(), QSize((area.width() + 1) / 2 * 2, (area.height() + 1) / 2 * 2));
        const auto pixel = image.pixelColor(10, 10);
        QVERIFY2(std::abs(pixel.red() - 29) < 12 && std::abs(pixel.green() - 65) < 12 &&
                     std::abs(pixel.blue() - 107) < 12,
                 qPrintable(pixel.name()));
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!folder.isEmpty()) {
            QFile::remove(folder + "/recording-selected-synthetic-window.mp4");
            QVERIFY(QFile::copy(path, folder + "/recording-selected-synthetic-window.mp4"));
        }
    }
    void renderEnhancementUiEvidence() {
        const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (folder.isEmpty()) {
            return;
        }
        QDir().mkpath(folder);
        const auto originalAppearance = Appearance::options();
        struct RestoreAppearance {
            Appearance::Options value;
            ~RestoreAppearance() {
                Appearance::setOptions(value);
            }
        } restore{originalAppearance};
        auto stillAppearance = originalAppearance;
        stillAppearance.reducedMotion = true;
        Appearance::setOptions(stillAppearance);
        QImage image(700, 220, QImage::Format_RGB32);
        image.fill(Qt::white);
        {
            QPainter p(&image);
            p.setPen(Qt::black);
            p.setFont(QFont("Microsoft YaHei UI", 30));
            p.drawText(image.rect(), Qt::AlignCenter, "Cropo 2026");
        }
        auto window = std::make_unique<OcrWindow>(image);
        window->recognize();
        auto *text = window->findChild<QPlainTextEdit *>("ocrText");
        QVERIFY(text);
        QTRY_VERIFY_WITH_TIMEOUT(!text->isReadOnly(), 35000);
        QVERIFY(text->toPlainText().contains("Cropo", Qt::CaseInsensitive));
        QVERIFY(window->grab().save(folder + "/stagee-ocr.png"));
        Recorder recorder;
        QTemporaryDir temporary;
        QString error;
        QSignalSpy failed(&recorder, &Recorder::failed);
        QVERIFY(recorder.start({0, 0, 320, 240}, temporary.filePath("ui.mp4"), &error, true));
        QTRY_VERIFY_WITH_TIMEOUT(recorder.state() == Recorder::Recording || !failed.isEmpty(),
                                 20000);
        QVERIFY(failed.isEmpty());
        RecordingWindow control(&recorder);
        QVERIFY(control.grab().save(folder + "/stagee-recording-control.png"));
        recorder.stop();
        QTRY_COMPARE_WITH_TIMEOUT(recorder.state(), Recorder::Idle, 25000);
        QVERIFY(failed.isEmpty());
        SelectionSession s(frame());
        s.setRecordingMode(true);
        auto *v = view(s);
        QVERIFY(v);
        const auto a = v->monitor().physical.topLeft() + QPoint(200, 220);
        s.press(v, a);
        s.release(v, a + QPoint(800, 460));
        auto *bar = v->findChild<EditorBar *>();
        QVERIFY(bar);
        QVERIFY(!bar->isHidden());
        QVERIFY(v->rect().contains(bar->geometry()));
        QVERIFY(bar->grab().save(folder + "/stagee-recording-start-bar.png"));
        QVERIFY(v->grab().save(folder + "/stagee-recording-selection.png"));
    }
};
class SyntheticFixture : public QWidget {
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#1d416b"));
        p.setPen(Qt::white);
        p.setFont(QFont("Microsoft YaHei UI", 22));
        p.drawText(rect(), Qt::AlignCenter, "Cropo recording test");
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
    if (app.arguments().contains("--fixture")) {
        SyntheticFixture fixture;
        fixture.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                               Qt::WindowDoesNotAcceptFocus);
        fixture.setAttribute(Qt::WA_ShowWithoutActivating);
        fixture.resize(400, 260);
        fixture.move(QGuiApplication::primaryScreen()->availableGeometry().center() -
                     QPoint(200, 130));
        fixture.show();
        QTimer::singleShot(200, &fixture, [&fixture] {
            RECT r{};
            GetWindowRect(reinterpret_cast<HWND>(fixture.winId()), &r);
            QJsonObject data{{"x", int(r.left + 4)},
                             {"y", int(r.top + 4)},
                             {"w", int(r.right - r.left - 8)},
                             {"h", int(r.bottom - r.top - 8)}};
            auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
            std::printf("%s\n", bytes.constData());
            std::fflush(stdout);
        });
        QTimer::singleShot(40000, &app, &QApplication::quit);
        return app.exec();
    }
    StageETests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_stagee.moc"
