#include "core.h"
#include "../resources/cropo-icon.h"
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QIcon>
#include <QImageWriter>
#include <QLocalSocket>
#include <QMimeData>
#include <QPainter>
#include <QSaveFile>
#include <QTimer>
#include <algorithm>
#include <dwmapi.h>

QRect selectionBetween(QPoint a, QPoint b, const QRect &bounds) {
    const int l = std::clamp(std::min(a.x(), b.x()), bounds.x(), bounds.x() + bounds.width());
    const int t = std::clamp(std::min(a.y(), b.y()), bounds.y(), bounds.y() + bounds.height());
    const int r = std::clamp(std::max(a.x(), b.x()), bounds.x(), bounds.x() + bounds.width());
    const int d = std::clamp(std::max(a.y(), b.y()), bounds.y(), bounds.y() + bounds.height());
    return QRect(l, t, r - l, d - t);
}
QRect moveWithin(QRect rect, QPoint delta, const QRect &bounds) {
    rect = rect.intersected(bounds);
    if (rect.isEmpty()) {
        return {};
    }
    return QRect(QPoint(std::clamp(rect.x() + delta.x(), bounds.x(),
                                   bounds.x() + bounds.width() - rect.width()),
                        std::clamp(rect.y() + delta.y(), bounds.y(),
                                   bounds.y() + bounds.height() - rect.height())),
                 rect.size());
}
QPointF physicalToLocal(QPointF p, const MonitorInfo &m, QSizeF size) {
    return {(p.x() - m.physical.x()) * size.width() / m.physical.width(),
            (p.y() - m.physical.y()) * size.height() / m.physical.height()};
}
QPoint localToPhysical(QPointF p, const MonitorInfo &m, QSizeF size) {
    return {m.physical.x() + qRound(p.x() * m.physical.width() / size.width()),
            m.physical.y() + qRound(p.y() * m.physical.height() / size.height())};
}
QImage cropFrame(const CaptureFrame &frame, const QRect &rect) {
    const QRect clipped = rect.intersected(frame.physicalDesktop);
    if (!frame.valid() || clipped.isEmpty()) {
        return {};
    }
    QImage image = frame.pixels.copy(
        QRect(clipped.topLeft() - frame.physicalDesktop.topLeft(), clipped.size()));
    image.setDevicePixelRatio(1.0);
    return image;
}
QString windowsError(DWORD code) {
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<wchar_t *>(&text), 0, nullptr);
    QString result = text ? QString::fromWCharArray(text).trimmed()
                          : QStringLiteral("Windows 错误 %1").arg(code);
    if (text) {
        LocalFree(text);
    }
    return result;
}
QPoint physicalCursor() {
    POINT p{};
    GetCursorPos(&p);
    return {p.x, p.y};
}
HWND externalForeground() {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (w) {
        GetWindowThreadProcessId(w, &pid);
    }
    return pid != GetCurrentProcessId() ? w : nullptr;
}
void restoreForeground(HWND w) {
    if (w && IsWindow(w) && IsWindowVisible(w)) {
        SetForegroundWindow(w);
    }
}
QList<MonitorInfo> enumerateMonitors(QString *error) {
    QList<MonitorInfo> monitors;
    const auto callback = [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) {
            return FALSE;
        }
        auto *list = reinterpret_cast<QList<MonitorInfo> *>(data);
        list->append({QString::fromWCharArray(info.szDevice),
                      QRect(info.rcMonitor.left, info.rcMonitor.top,
                            info.rcMonitor.right - info.rcMonitor.left,
                            info.rcMonitor.bottom - info.rcMonitor.top),
                      {},
                      nullptr});
        return TRUE;
    };
    if (!EnumDisplayMonitors(nullptr, nullptr, callback, reinterpret_cast<LPARAM>(&monitors))) {
        *error = QStringLiteral("无法枚举显示器：%1").arg(windowsError(GetLastError()));
        return {};
    }
    for (auto &m : monitors) {
        for (auto *s : QGuiApplication::screens()) {
            if (s->name().compare(m.name, Qt::CaseInsensitive) == 0) {
                m.screen = s;
                break;
            }
        }
        if (!m.screen) {
            // Windows Qt may expose the monitor's friendly name. Its virtual desktop
            // origin remains in native coordinates even when the size is scaled.
            QList<QScreen *> candidates;
            for (auto *s : QGuiApplication::screens()) {
                if (s->geometry().topLeft() == m.physical.topLeft()) {
                    candidates.append(s);
                }
            }
            if (candidates.size() == 1) {
                m.screen = candidates.first();
            }
        }
        if (!m.screen) {
            *error = QStringLiteral("显示器映射已变化，请重试截图。");
            return {};
        }
        m.logical = m.screen->geometry();
    }
    if (monitors.isEmpty()) {
        *error = QStringLiteral("没有可用显示器。");
    }
    return monitors;
}
void disableWindowTransitions(HWND window) {
    // A hidden HWND can remain in DWM's fade-out animation and enter BitBlt.
    // This setting affects only our window, not the user's system animations.
    const BOOL disabled = TRUE;
    DwmSetWindowAttribute(window, DWMWA_TRANSITIONS_FORCEDISABLED, &disabled, sizeof(disabled));
}
CaptureFrame captureDesktop(QList<MonitorInfo> monitors) {
    CaptureFrame frame;
    frame.monitors = std::move(monitors);
    for (const auto &m : frame.monitors) {
        frame.physicalDesktop = frame.physicalDesktop.united(m.physical);
    }
    const auto r = frame.physicalDesktop;
    const qint64 bytes = qint64(r.width()) * r.height() * 4;
    if (r.isEmpty() || bytes <= 0 || bytes > 512LL * 1024 * 1024) {
        frame.error = QStringLiteral("桌面尺寸过大或无效（上限 512 MiB）。");
        return frame;
    }
    DwmFlush();
    HDC desktop = GetDC(nullptr);
    HDC memory = desktop ? CreateCompatibleDC(desktop) : nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = r.width();
    info.bmiHeader.biHeight = -r.height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *pixels = nullptr;
    HBITMAP bitmap =
        memory ? CreateDIBSection(desktop, &info, DIB_RGB_COLORS, &pixels, nullptr, 0) : nullptr;
    HGDIOBJ old = bitmap ? SelectObject(memory, bitmap) : nullptr;
    const bool selected = old && old != HGDI_ERROR;
    bool ok = false;
    DWORD failure = GetLastError();
    if (selected) {
        // Desktop gaps remain black; all capture operations use physical coordinates.
        PatBlt(memory, 0, 0, r.width(), r.height(), BLACKNESS);
        ok = BitBlt(memory, 0, 0, r.width(), r.height(), desktop, r.x(), r.y(),
                    SRCCOPY | CAPTUREBLT);
        failure = GetLastError();
        if (ok) {
            GdiFlush();
            frame.pixels = QImage(static_cast<uchar *>(pixels), r.width(), r.height(),
                                  r.width() * 4, QImage::Format_RGB32)
                               .copy();
        }
    }
    if (selected) {
        SelectObject(memory, old);
    }
    if (bitmap) {
        DeleteObject(bitmap);
    }
    if (memory) {
        DeleteDC(memory);
    }
    if (desktop) {
        ReleaseDC(nullptr, desktop);
    }
    if (!ok || frame.pixels.isNull()) {
        frame.error = QStringLiteral("截图失败：%1").arg(windowsError(failure));
    }
    return frame;
}
QIcon applicationIcon() {
    return cropoApplicationIcon();
}
bool savePngAtomic(const QImage &image, const QString &path, QString *error) {
    if (image.isNull()) {
        *error = QStringLiteral("没有可保存的图像。");
        return false;
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = file.errorString();
        return false;
    }
    QImageWriter writer(&file, "png");
    if (!writer.write(image)) {
        *error = writer.errorString();
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        *error = file.errorString();
        return false;
    }
    return true;
}
bool copyImage(const QImage &image, QString *error) {
    if (image.isNull()) {
        *error = QStringLiteral("没有可复制的图像。");
        return false;
    }
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG")) {
        *error = QStringLiteral("PNG 编码失败。");
        return false;
    }
    auto *mime = new QMimeData;
    mime->setImageData(image);
    mime->setData("image/png", png);
    QApplication::clipboard()->setMimeData(mime);
    if (!QApplication::clipboard()->ownsClipboard() ||
        !QApplication::clipboard()->mimeData()->hasImage()) {
        *error = QStringLiteral("剪贴板暂时不可用，请重试。");
        return false;
    }
    return true;
}
bool decodeHotkey(const QKeySequence &sequence, NativeHotkey *out, QString *error) {
    if (sequence.count() != 1) {
        *error = QStringLiteral("请设置一个按键组合。");
        return false;
    }
    const auto combination = sequence[0];
    const auto modifiers = combination.keyboardModifiers();
    UINT vk = 0;
    const int key = combination.key();
    if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) {
        vk = key;
    } else if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
        vk = VK_F1 + key - Qt::Key_F1;
    } else if (key == Qt::Key_Print) {
        vk = VK_SNAPSHOT;
    } else {
        *error = QStringLiteral("支持字母、数字、F1–F24 或 PrintScreen。");
        return false;
    }
    const UINT mods = (modifiers.testFlag(Qt::ControlModifier) ? MOD_CONTROL : 0) |
                      (modifiers.testFlag(Qt::AltModifier) ? MOD_ALT : 0) |
                      (modifiers.testFlag(Qt::ShiftModifier) ? MOD_SHIFT : 0) |
                      (modifiers.testFlag(Qt::MetaModifier) ? MOD_WIN : 0);
    if (!mods && key < Qt::Key_F1) {
        *error = QStringLiteral("字母或数字需搭配 Ctrl、Alt、Shift 或 Win。");
        return false;
    }
    *out = {mods, vk};
    return true;
}
HotkeyService::HotkeyService(QObject *p, Slot slot) : QObject(p), firstId_(int(slot)) {
    qApp->installNativeEventFilter(this);
}
HotkeyService::~HotkeyService() {
    qApp->removeNativeEventFilter(this);
    if (id_) {
        UnregisterHotKey(nullptr, id_);
    }
}
void HotkeyService::release() {
    if (id_) {
        UnregisterHotKey(nullptr, id_);
    }
    id_ = 0;
}
bool HotkeyService::replace(const QKeySequence &sequence, QString *error) {
    if (registered() && sequence == sequence_) {
        return true;
    }
    NativeHotkey key;
    if (!decodeHotkey(sequence, &key, error)) {
        return false;
    }
    const int next = id_ == firstId_ ? firstId_ + 1 : firstId_;
    if (!RegisterHotKey(nullptr, next, key.modifiers | MOD_NOREPEAT, key.key)) {
        *error =
            QStringLiteral("快捷键 %1 注册失败，可能已被占用。%2")
                .arg(sequence.toString(QKeySequence::NativeText), windowsError(GetLastError()));
        return false;
    }
    if (id_) {
        UnregisterHotKey(nullptr, id_);
    }
    id_ = next;
    sequence_ = sequence;
    return true;
}
bool HotkeyService::nativeEventFilter(const QByteArray &, void *message, qintptr *result) {
    const auto *m = static_cast<MSG *>(message);
    if (m->message == WM_HOTKEY && int(m->wParam) == id_ && id_) {
        // Qt's windows_dispatcher_MSG path passes no result storage for
        // thread messages such as WM_HOTKEY (RegisterHotKey uses no HWND).
        if (result) {
            *result = 0;
        }
        emit activated();
        return true;
    }
    return false;
}
SingleInstance::SingleInstance(QObject *p) : QObject(p) {
    connect(&server_, &QLocalServer::newConnection, this, [this] {
        while (auto *socket = server_.nextPendingConnection()) {
            socket->setParent(this);
            auto data = std::make_shared<QByteArray>();
            auto received = std::make_shared<bool>(false);
            auto read = [this, socket, data, received] {
                if (*received) {
                    return;
                }
                *data += socket->readAll();
                if (data->size() > 128) {
                    *received = true;
                    socket->abort();
                    socket->deleteLater();
                    return;
                }
                if (data->contains('\n')) {
                    *received = true;
                    const QByteArray command = data->left(data->indexOf('\n'));
                    auto dispatched = std::make_shared<bool>(false);
                    const auto acknowledge = [this, socket, command, dispatched] {
                        if (*dispatched || socket->bytesToWrite()) {
                            return;
                        }
                        *dispatched = true;
                        socket->disconnectFromServer();
                        socket->deleteLater();
                        emit commandReceived(command);
                    };
                    connect(socket, &QLocalSocket::bytesWritten, socket, acknowledge);
                    socket->write("ok\n");
                    socket->flush();
                    acknowledge();
                }
            };
            connect(socket, &QLocalSocket::readyRead, this, read);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(2000, socket, [socket] {
                socket->abort();
                socket->deleteLater();
            });
            read();
        }
    });
}
SingleInstance::Result SingleInstance::start(const QString &identity, const QByteArray &command,
                                             QString *error) {
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    const QByteArray input =
        (qEnvironmentVariable("USERNAME") + ":" + QString::number(session) + ":" + identity)
            .toUtf8();
    const QString name =
        "Framecap_" +
        QString::fromLatin1(
            QCryptographicHash::hash(input, QCryptographicHash::Sha256).toHex().left(24));
    lock_ = std::make_unique<QLockFile>(QDir::temp().filePath(name + ".lock"));
    lock_->setStaleLockTime(0);
    if (!lock_->tryLock()) {
        QLocalSocket socket;
        socket.connectToServer(name);
        if (!socket.waitForConnected(2000)) {
            *error = QStringLiteral("已有实例正在启动或没有响应，请稍后重试。");
            return Failed;
        }
        socket.write(command + '\n');
        socket.flush();
        // A quit receiver can exit before waitForBytesWritten observes the
        // write completion. A server acknowledgement confirms receipt instead.
        // The pipe is listening before the tray and the history UI finish
        // initialising. A cold start can exceed two seconds. Allow a normal
        // shutdown to queue without delaying interactive capture commands.
        const int ackTimeout = command == "quit" ? 6000 : 2000;
        QByteArray reply;
        QElapsedTimer deadline;
        deadline.start();
        while (!reply.contains('\n') && deadline.elapsed() < ackTimeout) {
            reply += socket.readAll();
            if (reply.contains('\n')) {
                break;
            }
            if (!socket.waitForReadyRead(std::max(1, ackTimeout - int(deadline.elapsed())))) {
                reply += socket.readAll();
                break;
            }
        }
        if (reply != "ok\n") {
            *error = QStringLiteral("已有实例未确认收到指令，请稍后重试。");
            return Failed;
        }
        return Forwarded;
    }
    QLocalServer::removeServer(name);
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    if (!server_.listen(name)) {
        *error = server_.errorString();
        return Failed;
    }
    return Primary;
}
