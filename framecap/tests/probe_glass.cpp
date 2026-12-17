#include "appearance.h"
#include "core.h"
#include <QApplication>
#include <QPainter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QDir>
#include <QTest>
#include <dwmapi.h>
#include <bit>
class PatternProbe : public QWidget {
  public:
    PatternProbe()
        : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                               Qt::WindowDoesNotAcceptFocus) {
        setAttribute(Qt::WA_ShowWithoutActivating);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#007aff"));
        p.fillRect(0, 0, width() / 2, height(), QColor("#ff453a"));
        for (int x = 0; x < width(); x += 12) {
            p.fillRect(x, 0, 6, 50, QColor("#1688db"));
        }
    }
};
int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    Appearance::setOptions({true, false, false});
    PatternProbe pattern;
    pattern.setGeometry(80, 80, 620, 440);
    pattern.show();
    QTest::qWait(100);
    RoundedDialog surface;
    surface.setWindowFlags(surface.windowFlags() | Qt::WindowStaysOnTopHint |
                           Qt::WindowDoesNotAcceptFocus);
    surface.setAttribute(Qt::WA_ShowWithoutActivating);
    surface.setGeometry(100, 100, 500, 350);
    surface.show();
    QTest::qWait(100);
    struct Policy {
        int state, flags;
        DWORD tint;
        int animation;
    };
    struct Data {
        int attribute;
        void *data;
        SIZE_T bytes;
    };
    using Fn = BOOL(WINAPI *)(HWND, Data *);
    auto fn = std::bit_cast<Fn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    const auto hwnd = reinterpret_cast<HWND>(surface.winId());
    const auto folder = qEnvironmentVariable("FRAMECAP_QA_ARTIFACTS");
    QDir().mkpath(folder);
    QJsonArray rows;
    if (qEnvironmentVariableIsSet("FRAMECAP_SMOOTH_PROBE")) {
        for (int mode = -1; mode < 5; ++mode) {
            if (mode == 0) {
                SetWindowRgn(hwnd, nullptr, TRUE);
            }
            if (mode == 1) {
                surface.setProperty("nativeCornerRadius", 0.0);
                surface.update();
            }
            if (mode == 2) {
                Policy policy{0, 0, 0, 0};
                Data data{19, &policy, sizeof(policy)};
                fn(hwnd, &data);
                const int kind = 3;
                DwmSetWindowAttribute(hwnd, 38, &kind, sizeof(kind));
                MARGINS margins{-1, -1, -1, -1};
                DwmExtendFrameIntoClientArea(hwnd, &margins);
            }
            if (mode == 3) {
                SetWindowLongPtrW(hwnd, GWL_STYLE,
                                  GetWindowLongPtrW(hwnd, GWL_STYLE) | WS_THICKFRAME | WS_CAPTION);
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                             SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                                 SWP_NOACTIVATE);
            }
            if (mode == 4) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                                  GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & ~WS_EX_LAYERED);
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                             SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                                 SWP_NOACTIVATE);
            }
            QTest::qWait(400);
            DwmFlush();
            RECT r{};
            GetWindowRect(hwnd, &r);
            const auto result = cropFrame(captureDesktop(enumerateMonitors(nullptr)),
                                          {r.left, r.top, r.right - r.left, r.bottom - r.top});
            result.save(folder + QString("/smooth-%1.png").arg(mode));
            result.copy(0, 0, 24, 24)
                .scaled(480, 480)
                .save(folder + QString("/corner-%1.png").arg(mode));
            surface.grab().save(folder + QString("/alpha-%1.png").arg(mode));
        }
        return 0;
    }
    if (qEnvironmentVariableIsSet("FRAMECAP_CORNER_PROBE")) {
        surface.hide();
        pattern.setStyleSheet("background:#294568;");
        QWidget backdrop(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                                      Qt::WindowDoesNotAcceptFocus);
        backdrop.setAttribute(Qt::WA_ShowWithoutActivating);
        backdrop.setStyleSheet("background:#294568;");
        backdrop.setGeometry(40, 40, 660, 480);
        backdrop.show();
        QTest::qWait(100);
        for (int mode = 0; mode < 12; ++mode) {
            SurfaceMenu menu;
            menu.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                                Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
            menu.setAttribute(Qt::WA_ShowWithoutActivating);
            menu.addAction(QStringLiteral("开始截图\tF1"));
            menu.addAction(QStringLiteral("从剪贴板贴图"));
            menu.addSeparator();
            menu.addAction(QStringLiteral("关闭菜单"));
            menu.adjustSize();
            menu.move(90, 90);
            menu.show();
            QTest::qWait(20);
            const auto mh = reinterpret_cast<HWND>(menu.winId());
            RECT mr{};
            GetClientRect(mh, &mr);
            Policy policy{4, mode == 1 ? 0 : mode == 2 ? 32 : 2, 0x30d0d0d0, 0};
            Data data{19, &policy, sizeof(policy)};
            fn(mh, &data);
            if (mode == 3) {
                DWM_BLURBEHIND blur{DWM_BB_ENABLE, FALSE, nullptr, FALSE};
                DwmEnableBlurBehindWindow(mh, &blur);
            }
            if (mode >= 4) {
                const int radius = mode == 4 ? 12 : mode == 5 ? 16 : 20;
                auto region =
                    CreateRoundRectRgn(0, 0, mr.right + 1, mr.bottom + 1, radius * 2, radius * 2);
                SetWindowRgn(mh, region, TRUE);
            }
            if (mode >= 7 && mode <= 10) {
                policy = {mode == 7 ? 5 : 0, 2, 0x30d0d0d0, 0};
                fn(mh, &data);
                const int kind = 3;
                DwmSetWindowAttribute(mh, 38, &kind, sizeof(kind));
                if (mode == 9) {
                    MARGINS margins{-1, -1, -1, -1};
                    DwmExtendFrameIntoClientArea(mh, &margins);
                }
                if (mode == 10) {
                    const int corner = 1;
                    DwmSetWindowAttribute(mh, 33, &corner, sizeof(corner));
                }
            }
            if (mode == 11) {
                const int corner = 1;
                DwmSetWindowAttribute(mh, 33, &corner, sizeof(corner));
            }
            QTest::qWait(400);
            DwmFlush();
            GetWindowRect(mh, &mr);
            const auto screen =
                cropFrame(captureDesktop(enumerateMonitors(nullptr)),
                          {mr.left, mr.top, mr.right - mr.left, mr.bottom - mr.top});
            screen.save(folder + QString("/corner-%1.png").arg(mode));
            auto reg = CreateRectRgn(0, 0, 1, 1);
            GetWindowRgn(mh, reg);
            const auto pixels = menu.grab().toImage();
            QJsonArray grid;
            for (int y = 0; y < 5; ++y) {
                QJsonArray line;
                for (int x = 0; x < 5; ++x) {
                    line.append(QJsonObject{{"xy", QString("%1,%2").arg(x).arg(y)},
                                            {"screen", screen.pixelColor(x, y).name()},
                                            {"alpha", pixels.pixelColor(x, y).alpha()},
                                            {"region", bool(PtInRegion(reg, x, y))}});
                }
                grid.append(line);
            }
            DeleteObject(reg);
            rows.append(QJsonObject{{"mode", mode},
                                    {"dpi", int(GetDpiForWindow(mh))},
                                    {"dpr", menu.devicePixelRatioF()},
                                    {"radius", menu.property("nativeCornerRadius").toDouble()},
                                    {"grid", grid}});
            menu.hide();
            QTest::qWait(50);
        }
        QFile file(folder + "/corners.json");
        file.open(QIODevice::WriteOnly);
        file.write(QJsonDocument(rows).toJson());
        return 0;
    }
    for (const DWORD tint :
         {0x18fff9f4u, 0x01000000u, 0x10000000u, 0x40000000u, 0x80ffffffu, 0x10b0b0b0u, 0x30b0b0b0u,
          0x60b0b0b0u, 0x80b0b0b0u, 0xa0b0b0b0u, 0x10d0d0d0u, 0x30d0d0d0u}) {
        Policy policy{4, 2, tint, 0};
        Data data{19, &policy, sizeof(policy)};
        fn(hwnd, &data);
        QTest::qWait(250);
        DwmFlush();
        RECT r{};
        GetWindowRect(hwnd, &r);
        const auto image = cropFrame(captureDesktop(enumerateMonitors(nullptr)),
                                     {r.left, r.top, r.right - r.left, r.bottom - r.top});
        const auto name = QString::number(tint, 16);
        image.save(folder + "/probe-" + name + ".png");
        rows.append(QJsonObject{
            {"tint", name},
            {"red", image.pixelColor(50, image.height() - 60).name()},
            {"blue", image.pixelColor(image.width() - 50, image.height() - 60).name()}});
    }
    QFile file(folder + "/probe-summary.json");
    file.open(QIODevice::WriteOnly);
    file.write(QJsonDocument(rows).toJson());
}
