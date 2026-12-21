#include "controller.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QTimer>

int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    app.setApplicationName("Cropo");
    app.setApplicationVersion("0.5.9.1");
    app.setOrganizationName("Framecap");
    app.setQuitOnLastWindowClosed(false);
    app.setWindowIcon(applicationIcon());
    app.setFont(QFont(QStringList{"Geist", "Microsoft YaHei UI"}, 10));
    app.setStyle("Fusion");
    app.setStyleSheet(Appearance::styleSheet());
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu, false);
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, false);
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Cropo — 原生截图与贴图工具"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"capture", QStringLiteral("立即开始区域截图")});
    parser.addOption({"paste", QStringLiteral("从剪贴板贴图")});
    parser.addOption({"record", QStringLiteral("选择录屏范围，录制中则停止保存")});
    parser.addOption({"restore-pins", QStringLiteral("恢复所有贴图操作，关闭鼠标穿透")});
    parser.addOption({"resident", QStringLiteral("只在托盘常驻，不打开说明窗口")});
    parser.addOption({"quit", QStringLiteral("退出本会话中的已有实例")});
    parser.addOption({"settings", QStringLiteral("配置文件路径"), "path"});
    parser.addOption(
        {"identity", QStringLiteral("独立实例命名空间，用于开发验证"), "name", "framecap-v02"});
    parser.process(app);
    const QByteArray command = parser.isSet("quit")           ? "quit"
                               : parser.isSet("record")       ? "record"
                               : parser.isSet("capture")      ? "capture"
                               : parser.isSet("paste")        ? "paste"
                               : parser.isSet("restore-pins") ? "restore-pins"
                                                              : "show";
    SingleInstance instance;
    QString error;
    auto result = instance.start(parser.value("identity"), command, &error);
    if (result == SingleInstance::Forwarded) {
        return 0;
    }
    if (result == SingleInstance::Failed) {
        // An unattended --quit must return its failure status to the caller.
        if (parser.isSet("quit")) {
            qWarning("%s", qPrintable(error));
            return 2;
        }
        QMessageBox::warning(nullptr, QStringLiteral("Cropo"), error);
        return 2;
    }
    if (parser.isSet("quit")) {
        return 0;
    }
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        QMessageBox::warning(nullptr, QStringLiteral("Cropo"),
                             QStringLiteral("系统托盘不可用，请在交互式 Windows 桌面运行。"));
        return 3;
    }
    QString settings = parser.value("settings");
    if (settings.isEmpty()) {
        settings = QDir(app.applicationDirPath()).filePath("data/settings.ini");
    }
    QDir().mkpath(QFileInfo(settings).absolutePath());
    Controller controller(settings);
    QObject::connect(&instance, &SingleInstance::commandReceived, &app,
                     [&](const QByteArray &message) {
                         if (message == "capture") {
                             controller.capture();
                         } else if (message == "record") {
                             controller.selectRecording();
                         } else if (message == "paste") {
                             controller.pastePin();
                         } else if (message == "restore-pins") {
                             controller.recoverPins();
                         } else if (message == "quit") {
                             controller.quit();
                         } else if (message == "show") {
                             controller.showPanel();
                         }
                     });
    QTimer::singleShot(0, &app, [&] {
        if (parser.isSet("capture")) {
            controller.capture();
        } else if (parser.isSet("record")) {
            controller.selectRecording();
        } else if (parser.isSet("paste")) {
            controller.pastePin();
        } else if (parser.isSet("restore-pins")) {
            controller.recoverPins();
        } else if (!parser.isSet("resident")) {
            controller.showPanel();
        }
    });
    return app.exec();
}
