#include "controller.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <algorithm>

namespace {
DocumentPtr fixture(QSize size = {320, 200}, QColor color = QColor("#426b91")) {
    QImage image(size, QImage::Format_ARGB32);
    image.fill(color);
    image.setPixelColor(0, 0, QColor(80, 100, 140, 64));
    auto doc = std::make_shared<AnnotationDocument>(image);
    for (int tool = 1; tool <= 5; ++tool) {
        Annotation mark;
        mark.tool = MarkTool(tool);
        mark.a = {20.5, 30.25};
        mark.b = {260.75, 150.5};
        mark.points = {{20, 30}, {70, 90}, {190, 50}};
        mark.text = QStringLiteral("文字 Abgj\n第二行");
        mark.fontSize = 23;
        mark.width = 4;
        mark.color = QColor(255, 69, 58, 210);
        doc->add(mark);
    }
    return doc;
}
QByteArray read(QString path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    return f.readAll();
}
bool write(QString path, QByteArray data) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}
DocumentPtr noiseImage() {
    QImage image(3072, 2048, QImage::Format_RGB32);
    quint32 state = 0x13579abc;
    for (int y = 0; y < image.height(); ++y) {
        auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            row[x] = state | 0xff000000;
        }
    }
    return std::make_shared<AnnotationDocument>(image);
}
} // namespace
class StageDTests : public QObject {
    Q_OBJECT
  private slots:
    void sourceMarksGroupsAndWindowStateRoundTrip() {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QString id, group;
        const auto original = fixture();
        {
            HistoryStore store(folder.path());
            QTRY_VERIFY(store.ready());
            id = store.remember(original);
            group = store.createGroup(QStringLiteral("设计参考"));
            QVERIFY(!id.isEmpty() && !group.isEmpty());
            QVERIFY(store.moveEntry(id, group));
            store.setPins({{id, {-1850, -300}, 0.75, false}});
            QVERIFY(store.flush());
        }
        HistoryStore restored(folder.path());
        QTRY_VERIFY(restored.ready());
        QVERIFY(!restored.readOnly());
        QCOMPARE(restored.index().entries.size(), 1);
        QCOMPARE(restored.index().entries.first().group, group);
        QCOMPARE(restored.index().pins.first().position, QPoint(-1850, -300));
        QCOMPARE(restored.index().pins.first().zoom, 0.75);
        QVERIFY(!restored.index().pins.first().topmost);
        DocumentPtr document;
        QString error;
        restored.openDocument(id, [&](DocumentPtr d, QString e) {
            document = d;
            error = e;
        });
        QTRY_VERIFY(document || !error.isEmpty());
        QVERIFY2(document, qPrintable(error));
        QCOMPARE(document->marks(), original->marks());
        QCOMPARE(document->render(), original->render());
        QVERIFY(!document->history()->canUndo());
        QVERIFY(!document->rounded());
        DocumentPtr same;
        restored.openDocument(id, [&](DocumentPtr d, QString) { same = d; });
        QCOMPARE(document, same);
        document->remove(0);
        QVERIFY(restored.flush());
        QCOMPARE(document->marks().size(), 4);
    }
    void corruptPrimaryRecoversPreviousCompleteSnapshot() {
        QTemporaryDir folder;
        QString first;
        {
            HistoryStore store(folder.path());
            QTRY_VERIFY(store.ready());
            first = store.remember(fixture());
            QVERIFY(store.flush());
            store.remember(fixture({31, 23}, Qt::green));
            QVERIFY(store.flush());
        }
        QVERIFY(write(folder.filePath("state.json"), "{interrupted"));
        HistoryStore store(folder.path());
        QSignalSpy errors(&store, &HistoryStore::errorOccurred);
        QTRY_VERIFY(store.ready());
        QVERIFY(!store.readOnly());
        QCOMPARE(store.index().entries.size(), 1);
        QCOMPARE(store.index().entries.first().id, first);
        QCOMPARE(errors.count(), 1);
        QVERIFY(!store.createGroup(QStringLiteral("恢复后")).isEmpty());
        QVERIFY(store.flush());
    }
    void concurrentHistoryOpensShareEditableDocument() {
        QTemporaryDir folder;
        QString id;
        {
            HistoryStore store(folder.path());
            QTRY_VERIFY(store.ready());
            id = store.remember(fixture());
            QVERIFY(store.flush());
        }
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        DocumentPtr first, second;
        store.openDocument(id, [&](DocumentPtr doc, QString) { first = doc; });
        store.openDocument(id, [&](DocumentPtr doc, QString) { second = doc; });
        QTRY_VERIFY(first && second);
        QCOMPARE(first, second);
        first->remove(0);
        QCOMPARE(second->marks().size(), 4);
        QVERIFY(store.flush());
    }
    void previousCheckpointAssetsSurviveCleanup() {
        QTemporaryDir folder;
        QString first, key;
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        first = store.remember(fixture());
        QVERIFY(store.flush());
        key = store.index().entries.first().document;
        store.remember(fixture({45, 32}, Qt::yellow));
        QVERIFY(store.flush());
        QVERIFY(store.removeEntry(first));
        QVERIFY(store.flush());
        QVERIFY(QFileInfo::exists(folder.filePath(
            "documents/" + key + ".json"))); // Previous manifest still references it.
        store.createGroup(QStringLiteral("第三次提交"));
        QVERIFY(store.flush());
        QVERIFY(!QFileInfo::exists(folder.filePath("documents/" + key + ".json")));
    }
    void missingReferencedDocumentRecoversBackup() {
        QTemporaryDir folder;
        QString first, key;
        {
            HistoryStore store(folder.path());
            QTRY_VERIFY(store.ready());
            first = store.remember(fixture());
            QVERIFY(store.flush());
            store.remember(fixture({42, 33}, Qt::green));
            QVERIFY(store.flush());
            key = store.index().entries.first().document;
        }
        QVERIFY(QFile::remove(folder.filePath("documents/" + key + ".json")));
        HistoryStore restored(folder.path());
        QTRY_VERIFY(restored.ready());
        QVERIFY(!restored.readOnly());
        QCOMPARE(restored.index().entries.first().id, first);
        QCOMPARE(restored.index().entries.size(), 1);
    }
    void missingBothIndexesDoesNotPurgeScreenshots() {
        QTemporaryDir folder;
        QString key;
        {
            HistoryStore store(folder.path());
            QTRY_VERIFY(store.ready());
            store.remember(fixture());
            QVERIFY(store.flush());
            key = store.index().entries.first().document;
        }
        const auto path = folder.filePath("documents/" + key + ".json");
        const auto bytes = read(path);
        QVERIFY(!bytes.isEmpty());
        QVERIFY(QFile::remove(folder.filePath("state.json")));
        QVERIFY(QFile::remove(folder.filePath("state.previous.json")));
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        QVERIFY(store.readOnly());
        store.setPins({});
        QVERIFY(!store.flush(100));
        QCOMPARE(read(path), bytes);
        QVERIFY(!QFileInfo::exists(folder.filePath("state.json")));
    }
    void futureSchemaAndDoubleCorruptionAreReadOnly_data() {
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("future") << QByteArray("{\"schemaVersion\":99}");
        QTest::newRow("both-damaged") << QByteArray("{damaged");
    }
    void futureSchemaAndDoubleCorruptionAreReadOnly() {
        QFETCH(QByteArray, data);
        QTemporaryDir folder;
        QVERIFY(write(folder.filePath("state.json"), data));
        QVERIFY(write(folder.filePath("state.previous.json"), "{damaged backup"));
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        QVERIFY(store.readOnly());
        QVERIFY(store.remember(fixture()).isEmpty());
        QVERIFY(store.createGroup(QStringLiteral("不应写入")).isEmpty());
        store.setPins({{"unknown", {0, 0}, 1, true}});
        QVERIFY(store.index().pins.isEmpty());
        QVERIFY(!store.flush(100));
        QCOMPARE(read(folder.filePath("state.json")), data);
        QCOMPARE(read(folder.filePath("state.previous.json")), QByteArray("{damaged backup"));
    }
    void exclusiveDirectoryLockPreventsConcurrentWriter() {
        QTemporaryDir folder;
        HistoryStore owner(folder.path());
        QTRY_VERIFY(owner.ready());
        owner.remember(fixture());
        QVERIFY(owner.flush());
        const auto before = read(folder.filePath("state.json"));
        HistoryStore other(folder.path());
        QTRY_VERIFY(other.ready());
        QVERIFY(other.readOnly());
        other.remember(fixture());
        QVERIFY(!other.flush());
        QCOMPARE(read(folder.filePath("state.json")), before);
    }
    void failedAtomicReplaceKeepsPreviousAndCanRetry() {
        QTemporaryDir folder;
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        store.remember(fixture());
        QVERIFY(store.flush());
        const auto previous = read(folder.filePath("state.json"));
        const auto path = folder.filePath("state.json");
        HANDLE locked =
            CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, FILE_SHARE_READ,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(locked != INVALID_HANDLE_VALUE);
        store.remember(fixture({51, 42}, Qt::cyan));
        const bool flushed = store.flush();
        CloseHandle(locked);
        QVERIFY(!flushed);
        QVERIFY(!store.lastError().isEmpty());
        QCOMPARE(read(path), previous);
        QCOMPARE(read(folder.filePath("state.previous.json")), previous);
        store.retry();
        QVERIFY(store.flush());
        QCOMPARE(store.index().entries.size(), 2);
        QVERIFY(read(path) != previous);
    }
    void processKilledDuringPngWriteKeepsCheckpoint() {
        QTemporaryDir folder;
        QByteArray before;
        {
            HistoryStore store(folder.path());
            QTRY_VERIFY(store.ready());
            store.remember(fixture());
            QVERIFY(store.flush());
            before = read(folder.filePath("state.json"));
        }
        QProcess child;
        child.setProgram(QCoreApplication::applicationFilePath());
        child.setArguments({"--interrupted-write", folder.path()});
        child.start();
        QVERIFY(child.waitForStarted());
        QElapsedTimer timeout;
        timeout.start();
        bool found = false;
        while (timeout.elapsed() < 15000 && child.state() != QProcess::NotRunning) {
            for (auto name :
                 QDir(folder.filePath("images")).entryList(QDir::Files | QDir::Hidden)) {
                if (name.contains(".png.")) {
                    found = true;
                }
            }
            if (found) {
                break;
            }
            QTest::qWait(2);
        }
        child.kill();
        QVERIFY(child.waitForFinished());
        QVERIFY2(found, child.readAllStandardOutput().constData());
        QCOMPARE(read(folder.filePath("state.json")), before);
        HistoryStore recovered(folder.path());
        QTRY_VERIFY(recovered.ready());
        QVERIFY(!recovered.readOnly());
        QCOMPARE(recovered.index().entries.size(), 1);
        for (auto name : QDir(folder.filePath("images")).entryList(QDir::Files | QDir::Hidden)) {
            QVERIFY(!name.contains(".png."));
        }
    }
    void groupOperationsAndActiveDocumentDeletion() {
        QTemporaryDir folder;
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        const auto id = store.remember(fixture());
        const auto group = store.createGroup(QStringLiteral("临时组"));
        QVERIFY(!group.isEmpty());
        QVERIFY(store.createGroup(QStringLiteral("临时组")).isEmpty());
        QVERIFY(store.renameGroup(group, QStringLiteral("已重命名")));
        QVERIFY(store.moveEntry(id, group));
        store.setPins({{id, {10, 20}, 1, true}});
        QVERIFY(!store.removeEntry(id));
        QVERIFY(store.removeGroup(group));
        QCOMPARE(store.index().entries.first().group, QString("default"));
        QVERIFY(!store.removeGroup("default"));
        store.setPins({});
        QVERIFY(store.removeEntry(id));
        QVERIFY(store.flush());
        QCOMPARE(store.index().entries.size(), 0);
    }
    void updatesDuringWorkerCommitRetainLatestRevision() {
        QTemporaryDir folder;
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        const auto doc = noiseImage();
        const auto id = store.remember(doc);
        QSignalSpy committed(&store, &HistoryStore::committed);
        QTest::qWait(310);
        Annotation m;
        m.tool = MarkTool::Text;
        m.a = {30, 30};
        m.text = QStringLiteral("写入中继续编辑");
        doc->add(m);
        const auto group = store.createGroup(QStringLiteral("最终分组"));
        QVERIFY(store.moveEntry(id, group));
        store.setPins({{id, {240, 180}, 0.5, false}});
        QVERIFY(store.flush(15000));
        QVERIFY(committed.count() >= 1);
        QCOMPARE(store.index().entries.first().group, group);
        const auto json = QJsonDocument::fromJson(
                              read(folder.filePath(
                                  "documents/" + store.index().entries.first().document + ".json")))
                              .object();
        QCOMPARE(json["marks"].toArray().size(), 1);
        QCOMPARE(store.index().pins.first().position, QPoint(240, 180));
    }
    void manyRecordsKeepNativeMovesResponsive() {
        QTemporaryDir folder;
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        for (int i = 0; i < 205; ++i) {
            store.remember(fixture({64, 40}, QColor::fromHsv(i, 150, 200)));
        }
        QCOMPARE(store.index().entries.size(), 200);
        QVERIFY(store.flush(15000));
        const auto image = noiseImage();
        QElapsedTimer enqueue;
        enqueue.start();
        store.remember(image);
        const double enqueueMs = enqueue.nsecsElapsed() / 1e6;
        QVERIFY(enqueueMs < 30);
        PinWindow pin(fixture()->source());
        QString error;
        QVERIFY(pin.open({100, 100}, &error));
        const auto size = pin.physicalGeometry().size();
        QTimer ticks;
        ticks.setInterval(1);
        int count = 0;
        connect(&ticks, &QTimer::timeout, this, [&] { ++count; });
        ticks.start();
        QSignalSpy commit(&store, &HistoryStore::committed);
        QTest::qWait(310);
        QList<double> moves;
        for (int i = 0; i < 200; ++i) {
            QElapsedTimer timer;
            timer.start();
            QVERIFY(SetWindowPos(pin.handle(), nullptr, 100 + i % 40, 100 + i % 30, size.width(),
                                 size.height(), SWP_NOZORDER | SWP_NOACTIVATE));
            moves.append(timer.nsecsElapsed() / 1e6);
            QTest::qWait(1);
            QCOMPARE(pin.physicalGeometry().size(), size);
        }
        QVERIFY(store.flush(15000));
        QVERIFY(count > 30);
        std::sort(moves.begin(), moves.end());
        const QJsonObject report{{"records", 200},
                                 {"native_moves", 200},
                                 {"enqueue_ms", enqueueMs},
                                 {"move_p95_ms", moves[189]},
                                 {"event_loop_ticks", count},
                                 {"physical_input_automated", false},
                                 {"measurement", "programmatic HWND movement while background PNG "
                                                 "encoding; excludes physical pointer latency"}};
        const auto qa = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (!qa.isEmpty()) {
            QDir().mkpath(qa);
            QVERIFY(write(qa + "/staged-responsiveness.json", QJsonDocument(report).toJson()));
        }
        qInfo().noquote() << QJsonDocument(report).toJson(QJsonDocument::Compact);
    }
    void historyRejectsOversizeBeforeQueueingAssets() {
        QTemporaryDir folder;
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        QSignalSpy errors(&store, &HistoryStore::errorOccurred);
        QImage invalid(16385, 1, QImage::Format_ARGB32);
        invalid.fill(Qt::red);
        QVERIFY(store.remember(std::make_shared<AnnotationDocument>(invalid)).isEmpty());
        QCOMPARE(store.index().entries.size(), 0);
        QCOMPARE(errors.count(), 1);
        QVERIFY(store.flush());
        QVERIFY(QDir(folder.filePath("images")).entryList(QDir::Files).isEmpty());
        QVERIFY(QDir(folder.filePath("documents")).entryList(QDir::Files).isEmpty());
        QImage boundary(16384, 1, QImage::Format_ARGB32);
        boundary.fill(Qt::blue);
        QVERIFY(!store.remember(std::make_shared<AnnotationDocument>(boundary)).isEmpty());
        QVERIFY(store.flush());
        QCOMPARE(store.index().entries.size(), 1);
        QCOMPARE(errors.count(), 1);
    }
    void successfulZoomFallbackDoesNotReportRestoreFailure() {
        QTemporaryDir folder;
        const auto config = folder.filePath("settings.ini");
        {
            QSettings settings(config, QSettings::IniFormat);
            settings.setValue("hotkey", "Ctrl+Shift+F22");
        }
        QImage image(2000, 2000, QImage::Format_ARGB32);
        image.fill(QColor("#426b91"));
        const auto original = std::make_shared<AnnotationDocument>(image);
        const auto position =
            enumerateMonitors(nullptr).first().physical.topLeft() + QPoint(80, 80);
        {
            HistoryStore store(folder.filePath("history"));
            QTRY_VERIFY(store.ready());
            const auto id = store.remember(original);
            QVERIFY(!id.isEmpty());
            store.setPins({{id, position, 8.0, true}});
            QVERIFY(store.flush());
        }
        Controller controller(config);
        auto *pins = controller.findChild<PinManager *>();
        QVERIFY(pins);
        QTRY_COMPARE(pins->windows().size(), 1);
        QCOMPARE(pins->windows().first()->zoom(), 1.0);
        QCOMPARE(pins->windows().first()->document()->source(), image);
        QWidget *panel = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->windowTitle() == QStringLiteral("Cropo")) {
                panel = widget;
            }
        }
        QVERIFY(panel);
        QStringList statuses;
        for (const auto *label : panel->findChildren<QLabel *>()) {
            statuses.append(label->text());
        }
        QVERIFY2(!statuses.join('\n').contains(QStringLiteral("部分贴图未恢复")),
                 qPrintable(statuses.join('\n')));
    }
    void controllerRestartRestoresPinsAndClosedPinsStayClosed() {
        QTemporaryDir folder;
        const auto config = folder.filePath("settings.ini");
        {
            QSettings settings(config, QSettings::IniFormat);
            settings.setValue("hotkey", "Ctrl+Shift+F22");
        }
        const auto position =
            enumerateMonitors(nullptr).first().physical.topLeft() + QPoint(80, 80);
        const auto original = fixture();
        QString id;
        {
            HistoryStore store(folder.filePath("history"));
            QTRY_VERIFY(store.ready());
            id = store.remember(original);
            store.setPins({{id, position, 0.5, false}, {id, {-99999, -99999}, 1, true}});
            QVERIFY(store.flush());
        }
        {
            Controller controller(config);
            auto *pins = controller.findChild<PinManager *>();
            QVERIFY(pins);
            QTRY_COMPARE(pins->windows().size(), 2);
            QCOMPARE(pins->windows().first()->zoom(), 0.5);
            QVERIFY(!pins->windows().first()->topmost());
            QCOMPARE(pins->windows().first()->document()->render(), original->render());
            for (auto *pin : pins->windows()) {
                QVERIFY(!pin->inputTransparent());
                QVERIFY(enumerateMonitors(nullptr).first().physical.intersects(
                    pin->physicalGeometry()));
            }
            pins->windows().first()->close();
            QTRY_COMPARE(pins->windows().size(), 1);
            QTest::qWait(350);
        }
        {
            Controller controller(config);
            auto *pins = controller.findChild<PinManager *>();
            QTRY_COMPARE(pins->windows().size(), 1);
            QVERIFY(pins->windows().first()->topmost());
        }
    }
    void exitDuringStartupPreservesQueuedAndNewPins() {
        QTemporaryDir folder;
        const auto config = folder.filePath("settings.ini");
        {
            QSettings settings(config, QSettings::IniFormat);
            settings.setValue("hotkey", "Ctrl+Shift+F22");
        }
        QString original;
        {
            HistoryStore store(folder.filePath("history"));
            QTRY_VERIFY(store.ready());
            original = store.remember(fixture());
            store.setPins({{original, {100, 100}, 0.5, false}});
            QVERIFY(store.flush());
        }
        {
            Controller controller(config);
            auto *pins = controller.findChild<PinManager *>();
            QString error;
            QVERIFY(pins->addDocument(fixture({160, 100}, Qt::cyan), {200, 200}, &error));
            // No event processing: destructor must wait for load and preserve both.
        }
        HistoryStore store(folder.filePath("history"));
        QTRY_VERIFY(store.ready());
        QVERIFY(!store.readOnly());
        QCOMPARE(store.index().pins.size(), 2);
        bool originalKept = false;
        for (auto p : store.index().pins) {
            originalKept |= p.documentId == original && p.zoom == 0.5 && !p.topmost;
        }
        QVERIFY(originalKept);
    }
    void topmostMenuHasCleanActionTextAndStillToggles() {
        PinWindow pin(fixture());
        QString error;
        QVERIFY(pin.open({100, 100}, &error));
        bool clean = false;
        const auto qa = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        QTimer::singleShot(0, this, [&] {
            for (auto *widget : QApplication::topLevelWidgets()) {
                if (auto *menu = qobject_cast<SurfaceMenu *>(widget); menu && menu->isVisible()) {
                    for (auto *action : menu->actions()) {
                        if (action->text().startsWith(QStringLiteral("取消置顶"))) {
                            clean = !action->isCheckable();
                            menu->setActiveAction(action);
                            if (!qa.isEmpty()) {
                                menu->grab().save(qa + "/staged-pin-menu.png");
                            }
                            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                            QApplication::sendEvent(menu, &enter);
                            return;
                        }
                    }
                    menu->close();
                }
            }
        });
        SendMessageW(pin.handle(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin.handle()),
                     MAKELPARAM(150, 150));
        QVERIFY(clean);
        QVERIFY(!pin.topmost());
    }
    void historyUiEvidence() {
        const auto qa = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
        if (qa.isEmpty()) {
            return;
        }
        QTemporaryDir folder;
        HistoryStore store(folder.path());
        QTRY_VERIFY(store.ready());
        const auto group = store.createGroup(QStringLiteral("设计参考"));
        for (int i = 0; i < 6; ++i) {
            const auto id =
                store.remember(fixture({640, 400}, QColor::fromHsv(200 + i * 15, 50, 235)));
            if (i % 2) {
                store.moveEntry(id, group);
            }
        }
        QVERIFY(store.flush());
        HistoryWindow window(&store);
        window.show();
        QTest::qWait(150);
        QVERIFY(window.grab().save(qa + "/staged-history.png"));
        auto *groups = window.findChild<QComboBox *>("historyGroups");
        auto *list = window.findChild<QListWidget *>("historyEntries");
        QVERIFY(groups && list);
        groups->setCurrentIndex(groups->findData(group));
        QCOMPARE(list->count(), 3);
        QTest::qWait(100);
        QVERIFY(window.grab().save(qa + "/staged-history-group.png"));
        window.hide();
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
    if (argc == 3 && QByteArray(argv[1]) == "--seed-portable-history") {
        HistoryStore store(QString::fromLocal8Bit(argv[2]));
        QObject::connect(&store, &HistoryStore::loaded, &app, [&] {
            const auto first = store.remember(fixture()),
                       second = store.remember(fixture({240, 160}, Qt::cyan));
            const auto group = store.createGroup(QStringLiteral("重启验证"));
            store.moveEntry(first, group);
            const auto origin = enumerateMonitors(nullptr).first().physical.topLeft();
            store.setPins({{first, origin + QPoint(120, 120), 0.5, false},
                           {second, origin + QPoint(360, 180), 1, true}});
            app.exit(store.flush() ? 0 : 3);
        });
        return app.exec();
    }
    if (argc == 3 && QByteArray(argv[1]) == "--interrupted-write") {
        HistoryStore store(QString::fromLocal8Bit(argv[2]));
        QObject::connect(&store, &HistoryStore::loaded, &app, [&] {
            store.remember(noiseImage());
            QTextStream(stdout) << "BEGIN_HISTORY_WRITE\n" << Qt::flush;
            const bool ok = store.flush(30000);
            app.exit(ok ? 0 : 3);
        });
        return app.exec();
    }
    StageDTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_staged.moc"
