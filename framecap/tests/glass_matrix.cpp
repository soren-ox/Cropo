#include "appearance.h"
#include "controller.h"
#include "editor.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <bit>
#include <cstdio>
#include <dwmapi.h>

namespace {
class ProbeApplication : public QApplication {
  public:
    using QApplication::QApplication;

    void observe(QWidget &target) {
        target_ = &target;
        samples_ = {};
        clock_.start();
    }
    QJsonArray finish() {
        target_.clear();
        return samples_;
    }
    bool notify(QObject *receiver, QEvent *event) override {
        if (receiver != target_ || event->type() != QEvent::Paint) {
            return QApplication::notify(receiver, event);
        }
        const auto start = clock_.nsecsElapsed();
        const bool result = QApplication::notify(receiver, event);
        samples_.append(QJsonObject{{"at_ms", start / 1e6},
                                    {"widget_paint_ms", (clock_.nsecsElapsed() - start) / 1e6}});
        return result;
    }

  private:
    QPointer<QWidget> target_;
    QElapsedTimer clock_;
    QJsonArray samples_;
};

quint64 processCpu() {
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) {
        return 0;
    }
    const auto asInteger = [](FILETIME time) {
        return (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    return asInteger(kernel) + asInteger(user);
}

void runEventLoopFor(int milliseconds) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

class Fixture : public QWidget {
  public:
    Fixture()
        : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                               Qt::WindowDoesNotAcceptFocus) {
        setAttribute(Qt::WA_ShowWithoutActivating);
    }

    QImage image;

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter(this).drawImage(rect(), image);
    }
};

QImage background(QString name, QSize size, const QImage &photo) {
    QImage image(size, QImage::Format_RGB32);
    if (name == "photo") {
        return photo.scaled(size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
            .copy(QRect(QPoint(), size));
    }
    image.fill(name == "black" ? Qt::black : Qt::white);
    if (name == "text") {
        QPainter painter(&image);
        painter.setFont(QFont("Segoe UI", 11));
        for (int y = 15; y < size.height(); y += 17) {
            for (int x = 8; x < size.width(); x += 360) {
                painter.drawText(
                    x, y, QStringLiteral("Cropo / Live desktop · 背景文字密排 · 0123456789"));
            }
        }
    }
    return image;
}

QWidget *topLevel(QString name) {
    for (auto *widget : QApplication::topLevelWidgets()) {
        if (widget->objectName() == name || widget->windowTitle() == name) {
            return widget;
        }
    }
    return nullptr;
}

void putAboveFixture(QWidget &widget, QPoint position) {
    widget.move(position);
    widget.show();
    SetWindowPos(reinterpret_cast<HWND>(widget.winId()), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool capture(QWidget &widget, const QString &path) {
    if (!QTest::qWaitForWindowExposed(&widget)) {
        return false;
    }
    DwmFlush();
    RECT rect{};
    GetWindowRect(reinterpret_cast<HWND>(widget.winId()), &rect);
    constexpr int border = 20;
    const QRect area(rect.left - border, rect.top - border, rect.right - rect.left + 2 * border,
                     rect.bottom - rect.top + 2 * border);
    return cropFrame(captureDesktop(enumerateMonitors(nullptr)), area).save(path);
}

bool officialBackdrop(QWidget &widget) {
    struct Policy {
        int state, flags;
        DWORD tint;
        int animation;
    };
    struct Data {
        int attribute;
        void *data;
        SIZE_T size;
    };
    const auto setAccent = std::bit_cast<BOOL(WINAPI *)(HWND, Data *)>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    const auto hwnd = reinterpret_cast<HWND>(widget.winId());
    Policy accent{};
    Data data{19, &accent, sizeof(accent)};
    if (setAccent) {
        setAccent(hwnd, &data);
    }
    DWM_BLURBEHIND blur{DWM_BB_ENABLE, FALSE, nullptr, FALSE};
    DwmEnableBlurBehindWindow(hwnd, &blur);

    // DWMWA_SYSTEMBACKDROP_TYPE / DWMSBT_TRANSIENTWINDOW from the Windows SDK.
    constexpr DWORD systemBackdropType = 38;
    constexpr int transientWindow = 3;
    constexpr MARGINS glassMargins{-1, -1, -1, -1};
    const auto extend = DwmExtendFrameIntoClientArea(hwnd, &glassMargins);
    const auto apply =
        DwmSetWindowAttribute(hwnd, systemBackdropType, &transientWindow, sizeof(transientWindow));
    std::fprintf(stderr, "Official Acrylic: extend=0x%08lx backdrop=0x%08lx layered=%d\n",
                 static_cast<unsigned long>(extend), static_cast<unsigned long>(apply),
                 bool(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED));
    return SUCCEEDED(apply);
}

bool compareNative(Fixture &fixture, QWidget &panel, const QDir &output, const QImage &photo) {
    Appearance::setOptions({true, false, false});
    if (Appearance::options().reducedTransparency || Appearance::options().highContrast) {
        return false;
    }
    const auto origin = fixture.geometry().topLeft() + QPoint(45, 45);
    for (const bool official : {false, true}) {
        const QString prefix = official ? "official" : "accent";
        for (const QString name : {"black", "white", "photo", "text", "move"}) {
            fixture.image = background(name == "move" ? "text" : name, fixture.size(), photo);
            if (name == "move") {
                QPainter painter(&fixture.image);
                painter.fillRect(0, 0, fixture.width() / 2, fixture.height(), QColor(34, 49, 70));
            }
            fixture.update();
            putAboveFixture(panel, origin);
            QTest::qWait(100);
            if (official && !officialBackdrop(panel)) {
                return false;
            }
            QTest::qWait(300);
            if (name == "move") {
                for (int step = 0; step < 6; ++step) {
                    panel.move(origin +
                               QPoint(step * (fixture.width() - panel.width() - 95) / 5, 0));
                    QApplication::processEvents();
                    if (!capture(panel,
                                 output.filePath(prefix + QString("-move-%1.png").arg(step)))) {
                        return false;
                    }
                }
            } else if (!capture(panel, output.filePath(prefix + "-" + name + ".png"))) {
                return false;
            }
            panel.hide();
        }
    }
    return true;
}

bool waitForHistory(HistoryStore &store) {
    for (int i = 0; i < 100 && !store.ready(); ++i) {
        QTest::qWait(10);
    }
    return store.ready();
}
} // namespace

int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ProbeApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption nativeComparison("native-compare",
                                              "Compare Accent and official DWM Acrylic.");
    parser.addOption(nativeComparison);
    const QCommandLineOption shadowComparison("shadow-compare",
                                              "Evaluate a clipped toolbar shadow.");
    parser.addOption(shadowComparison);
    const QCommandLineOption noAcrylic("no-acrylic", "Simulate windows without native Acrylic.");
    parser.addOption(noAcrylic);
    const QCommandLineOption motion("motion",
                                    "Measure entrance, lens, press and settled CPU time.");
    parser.addOption(motion);
    parser.addPositionalArgument("output", "Screenshot directory.");
    parser.addPositionalArgument("photo", "Local test photograph.");
    parser.process(app);
    const auto args = parser.positionalArguments();
    if (args.size() != 2) {
        parser.showHelp(2);
    }
    const QImage photo(args[1]);
    const QDir output(args[0]);
    if (photo.isNull() || !QDir().mkpath(output.absolutePath())) {
        return 2;
    }

    const QTemporaryDir temporary;
    if (!temporary.isValid()) {
        return 2;
    }
    const auto settingsPath = temporary.filePath("settings.ini");
    QSettings settings(settingsPath, QSettings::IniFormat);
    settings.setValue("hotkey", "Ctrl+Alt+Shift+F11");
    settings.sync();
    Controller controller(settingsPath);
    auto *menu = qobject_cast<SurfaceMenu *>(topLevel("trayMenu"));
    auto *panel = topLevel("Cropo");
    if (!menu || !panel) {
        return 3;
    }
    HistoryStore store(temporary.filePath("matrix-history"));
    if (!waitForHistory(store)) {
        return 3;
    }
    for (int i = 0; i < 5; ++i) {
        store.remember(std::make_shared<AnnotationDocument>(photo.scaled(360, 210)));
    }
    if (!store.flush()) {
        return 3;
    }
    HistoryWindow history(&store);
    AnnotationCanvas canvas;
    canvas.setDocument(std::make_shared<AnnotationDocument>(photo.scaled(360, 210)));
    EditorBar toolbar(&canvas);
    toolbar.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    toolbar.resize(toolbar.sizeHint());
    toolbar.setDimensions({1920, 1080});
    canvas.setTool(MarkTool::Pen);
    Fixture fixture;
    const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
    fixture.setGeometry(screen.adjusted(10, 10, -10, -10));
    fixture.show();
    if (parser.isSet(nativeComparison)) {
        return compareNative(fixture, *panel, output, photo) ? 0 : 4;
    }
    const auto origin = fixture.geometry().topLeft() + QPoint(45, 45);

    if (parser.isSet(shadowComparison)) {
        Appearance::setOptions({true, false, false});
        const QRect toolbarBounds(QPoint(45, 145), toolbar.size());
        const QRect aperture(70, 29, toolbar.width() - 50, 104);
        for (const QString name : {"black", "white", "photo", "text"}) {
            for (const bool shadow : {false, true}) {
                fixture.image = background(name, fixture.size(), photo);
                if (shadow) {
                    QPainter p(&fixture.image);
                    Appearance::drawToolbarShadow(p, toolbarBounds, aperture);
                }
                fixture.update();
                toolbar.setBackdrop(background(name, fixture.size(), photo), toolbarBounds);
                putAboveFixture(toolbar, fixture.geometry().topLeft() + toolbarBounds.topLeft());
                runEventLoopFor(100);
                if (!capture(toolbar,
                             output.filePath((shadow ? "shadow-" : "plain-") + name + ".png"))) {
                    return 4;
                }
                toolbar.hide();
            }
        }
        return 0;
    }

    if (parser.isSet(motion)) {
        Appearance::setOptions({});
        fixture.image = background("photo", fixture.size(), photo);
        fixture.update();
        const auto frozen = QRect(QPoint(45, 45), toolbar.size());
        toolbar.setBackdrop(fixture.image, frozen);
        QJsonObject report;
        report.insert("refresh_hz", QGuiApplication::primaryScreen()->refreshRate());
        report.insert("device_pixel_ratio", fixture.devicePixelRatioF());
        report.insert("system_reduced_motion", Appearance::options().reducedMotion);

        app.observe(history);
        putAboveFixture(history, origin);
        runEventLoopFor(760);
        report.insert("history_entrance", app.finish());
        history.hide();

        putAboveFixture(toolbar, origin);
        runEventLoopFor(200);
        app.observe(toolbar);
        canvas.setTool(MarkTool::Rectangle);
        runEventLoopFor(88);
        canvas.setTool(MarkTool::Text);
        runEventLoopFor(760);
        report.insert("toolbar_lens", app.finish());
        toolbar.hide();

        putAboveFixture(*panel, origin);
        runEventLoopFor(760);
        auto *button = panel->findChild<QPushButton *>("capture");
        if (!button) {
            return 5;
        }
        const auto geometry = button->geometry();
        app.observe(*button);
        QTest::mousePress(button, Qt::LeftButton, Qt::NoModifier, button->rect().center());
        runEventLoopFor(90);
        QTest::mouseMove(button, QPoint(-15, 0));
        runEventLoopFor(40);
        QTest::mouseMove(button, button->rect().center());
        runEventLoopFor(40);
        QTest::mouseRelease(button, Qt::LeftButton, Qt::NoModifier, QPoint(-15, 0));
        runEventLoopFor(760);
        report.insert("button_press_reverse", app.finish());
        report.insert("button_geometry_unchanged", button->geometry() == geometry);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(button, &leave);
        runEventLoopFor(800);
        report.insert("button_settled", !button->property("interactionAnimating").toBool());
        QElapsedTimer idle;
        idle.start();
        const auto cpu = processCpu();
        runEventLoopFor(5000);
        const double cpuMs = (processCpu() - cpu) / 10000.;
        report.insert("idle_wall_ms", double(idle.elapsed()));
        report.insert("idle_cpu_ms", cpuMs);
        report.insert("idle_cpu_percent_one_core", 100. * cpuMs / idle.elapsed());
        const auto *timer =
            app.findChild<QTimer *>("cropoAnimationClock", Qt::FindChildrenRecursively);
        report.insert("shared_clock_exists", timer != nullptr);
        report.insert("shared_clock_active_at_idle", timer && timer->isActive());
        QFile file(output.filePath("motion.json"));
        if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(report).toJson()) < 0) {
            return 5;
        }
        return 0;
    }

    auto take = [&](QWidget &widget, QString name, int settle = 220) {
        putAboveFixture(widget, origin);
        const bool simulateFallback =
            parser.isSet(noAcrylic) && widget.property("nativeSurface").toBool();
        if (simulateFallback) {
            runEventLoopFor(30);
            // Disable the OS material before painting the normal software scrim.
            Appearance::setOptions({.reducedMotion = true, .reducedTransparency = true});
            widget.setProperty("nativeSurface", false);
            Appearance::setOptions({.reducedMotion = true});
            widget.update();
        }
        QTest::qWait(settle);
        const bool ok = capture(widget, output.filePath(name + ".png"));
        widget.hide();
        if (simulateFallback) {
            widget.setProperty("nativeSurface", true);
        }
        return ok;
    };
    auto freeze = [&] {
        const auto rect = QRect(QPoint(45, 45), toolbar.size());
        toolbar.setBackdrop(fixture.image, rect);
    };
    for (const QString name : {"black", "white", "photo", "text"}) {
        fixture.image = background(name, fixture.size(), photo);
        fixture.update();
        freeze();
        menu->setActiveAction(menu->actions().at(1));
        if (!take(*panel, "home-" + name) || !take(toolbar, "toolbar-" + name) ||
            !take(*menu, "menu-" + name) || !take(history, "history-" + name, 350)) {
            return 4;
        }
        auto *bindings = panel->findChild<QPushButton *>("customizeShortcuts");
        bindings->click();
        QWidget *shortcuts = topLevel("shortcutSettings");
        if (!shortcuts || !take(*shortcuts, "shortcuts-" + name)) {
            return 4;
        }
    }

    if (parser.isSet(noAcrylic)) {
        return 0;
    }

    fixture.image = background("photo", fixture.size(), photo);
    fixture.update();
    Appearance::setOptions({true, false, false});
    if (!take(*panel, "reduced-motion", 30)) {
        return 4;
    }
    Appearance::setOptions({false, true, false});
    if (!take(*panel, "reduced-transparency", 520)) {
        return 4;
    }
    Appearance::setOptions({false, false, true});
    if (!take(*panel, "high-contrast", 520)) {
        return 4;
    }
    return 0;
}
