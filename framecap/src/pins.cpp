#include "shortcuts.h"
#include "pins.h"
#include <QProgressBar>
#include "ocr.h"
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QImageReader>
#include <QMimeData>
#include <QPointer>
#include <QMenu>
#include <QLabel>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <windowsx.h>

namespace {
constexpr qint64 maxSourceBytes = 128LL * 1024 * 1024;
constexpr qint64 maxSurfaceBytes = 64LL * 1024 * 1024;
constexpr wchar_t pinClass[] = L"Framecap.PhysicalPin.02";
QRect workArea(QPoint point) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromPoint({point.x(), point.y()}, MONITOR_DEFAULTTONEAREST),
                         &info)) {
        return {};
    }
    return {info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left,
            info.rcWork.bottom - info.rcWork.top};
}
bool validSourceSize(QSize size) {
    return size.width() > 0 && size.height() > 0 && size.width() <= 16384 &&
           size.height() <= 16384 && qint64(size.width()) * size.height() * 4 <= maxSourceBytes;
}
QPoint mouseMessagePosition() {
    // Use the queued event's screen position. Reading GetCursorPos here can
    // observe a later move and skip the first/last part of a fast drag.
    const DWORD position = GetMessagePos();
    return {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
}
} // namespace

QImage clipboardPinImage(QString *error) {
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime) {
        *error = QStringLiteral("剪贴板暂时不可用，请重试。");
        return {};
    }
    // Prefer PNG: Windows bitmap conversions can discard alpha. Do not read
    // paths, fetch URLs or interpret arbitrary clipboard text.
    if (mime->hasFormat("image/png")) {
        QByteArray data = mime->data("image/png");
        if (data.size() > maxSourceBytes) {
            *error = QStringLiteral("剪贴板图片过大（上限 128 MiB）。");
            return {};
        }
        QBuffer buffer(&data);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "PNG");
        if (!reader.canRead()) {
            *error = QStringLiteral("剪贴板 PNG 内容无效。");
            return {};
        }
        if (!validSourceSize(reader.size())) {
            *error = QStringLiteral("PNG 尺寸无效或过大（最多 16384 边长、32M 像素）。");
            return {};
        }
        QImage image = reader.read();
        if (image.isNull()) {
            *error = QStringLiteral("无法读取剪贴板 PNG：%1").arg(reader.errorString());
        }
        image.setDevicePixelRatio(1.0);
        return image;
    }
    QImage image = QApplication::clipboard()->image();
    if (!validSourceSize(image.size())) {
        *error = QStringLiteral("剪贴板没有可用图片，或图片超过尺寸上限。");
        return {};
    }
    image.setDevicePixelRatio(1.0);
    return image;
}

PinWindow::PinWindow(QImage image, QObject *parent)
    : PinWindow(std::make_shared<AnnotationDocument>(std::move(image)), parent) {}
PinWindow::PinWindow(DocumentPtr document, QObject *parent)
    : QObject(parent), image_(document->source()), document_(std::move(document)) {
    opacityHintTimer_.setSingleShot(true);
    opacityHintTimer_.setInterval(1000);
    connect(&opacityHintTimer_, &QTimer::timeout, this, [this] {
        if (opacityHint_) {
            opacityHint_->hide();
        }
    });
    connect(document_.get(), &AnnotationDocument::changed, this, [this] {
        if (!window_ || editor_) {
            return;
        }
        QString error;
        setZoom(zoom_, physicalGeometry().topLeft(), &error);
        if (!error.isEmpty()) {
            emit errorOccurred(error);
        }
    });
}
PinWindow::~PinWindow() {
    delete opacityHint_;
    if (editor_) {
        editor_->disconnect(this);
        delete editor_;
    }
    if (window_) {
        DestroyWindow(window_);
    }
}
void PinWindow::finishEditing() {
    if (opacityHint_) {
        opacityHint_->hide();
    }
    if (editor_) {
        editor_->close();
    }
}
void PinWindow::edit() {
    if (editor_) {
        editor_->show();
        editor_->raise();
        editor_->activateWindow();
        return;
    }
    if (!window_ || closing_) {
        return;
    }
    if (opacityHint_) {
        opacityHint_->hide();
    }
    dragging_ = false;
    if (GetCapture() == window_) {
        ReleaseCapture();
    }
    editor_ = new EditorWindow(document_);
    editor_->setWindowFlag(Qt::WindowStaysOnTopHint, topmost_);
    ShowWindow(window_, SW_HIDE);
    connect(editor_, &QObject::destroyed, this, [this] {
        editor_ = nullptr;
        if (!window_ || closing_) {
            return;
        }
        QString error;
        setZoom(zoom_, physicalGeometry().topLeft(), &error);
        if (!error.isEmpty()) {
            emit errorOccurred(error);
        }
        SetWindowPos(window_, topmost_ ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    });
    editor_->show();
    editor_->raise();
    editor_->activateWindow();
}
QRect PinWindow::physicalGeometry() const {
    RECT r{};
    if (!window_ || !GetWindowRect(window_, &r)) {
        return {};
    }
    return {r.left, r.top, r.right - r.left, r.bottom - r.top};
}
bool PinWindow::open(QPoint position, QString *error) {
    if (window_) {
        return true;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &PinWindow::windowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = pinClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        *error = windowsError(GetLastError());
        return false;
    }
    window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, pinClass,
                              L"Cropo · 贴图", WS_POPUP, position.x(), position.y(), 1, 1, nullptr,
                              nullptr, wc.hInstance, this);
    if (!window_) {
        *error = windowsError(GetLastError());
        return false;
    }
    disableWindowTransitions(window_);
    if (!setZoom(zoom_, position, error)) {
        DestroyWindow(window_);
        return false;
    }
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    return true;
}
bool PinWindow::render(const QImage &pixels, QPoint position, QString *error) {
    HDC desktop = GetDC(nullptr);
    HDC memory = desktop ? CreateCompatibleDC(desktop) : nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = pixels.width();
    info.bmiHeader.biHeight = -pixels.height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap =
        memory ? CreateDIBSection(desktop, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    HGDIOBJ previous = bitmap ? SelectObject(memory, bitmap) : nullptr;
    const bool selected = previous && previous != HGDI_ERROR;
    bool ok = false;
    if (selected) {
        for (int y = 0; y < pixels.height(); ++y) {
            std::memcpy(static_cast<uchar *>(bits) + qint64(y) * pixels.width() * 4,
                        pixels.constScanLine(y), pixels.width() * 4);
        }
        POINT destination{position.x(), position.y()}, origin{};
        SIZE size{pixels.width(), pixels.height()};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, BYTE(qRound(opacity_ * 255)), AC_SRC_ALPHA};
        ok = UpdateLayeredWindow(window_, desktop, &destination, &size, memory, &origin, 0, &blend,
                                 ULW_ALPHA);
    }
    const DWORD failure = GetLastError();
    if (selected) {
        SelectObject(memory, previous);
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
    if (!ok) {
        *error = QStringLiteral("无法显示贴图：%1").arg(windowsError(failure));
    }
    return ok;
}
bool PinWindow::setZoom(double zoom, QPoint anchor, QString *error) {
    if (!std::isfinite(zoom)) {
        *error = QStringLiteral("缩放比例无效。");
        return false;
    }
    zoom = std::clamp(zoom, 0.05, 8.0);
    const QSize size(std::max(1, qRound(image_.width() * zoom)),
                     std::max(1, qRound(image_.height() * zoom)));
    if (size.width() > 16384 || size.height() > 16384 ||
        qint64(size.width()) * size.height() * 4 > maxSurfaceBytes) {
        *error = QStringLiteral("此缩放尺寸过大，请降低比例（显示缓冲上限 64 MiB）。");
        return false;
    }
    if (!window_) {
        zoom_ = zoom;
        return true;
    }
    const auto before = physicalGeometry();
    QPoint position = before.topLeft();
    if (!displaySize_.isEmpty()) {
        // Derive from the original image, never from a repeatedly rounded HWND.
        const QPointF local = anchor - before.topLeft();
        position = anchor - QPoint(qRound(local.x() * size.width() / displaySize_.width()),
                                   qRound(local.y() * size.height() / displaySize_.height()));
    }
    const auto &content = document_->render();
    auto scaled = content.size() == size
                      ? content
                      : content.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    scaled = scaled.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (scaled.isNull()) {
        *error = QStringLiteral("贴图缩放内存不足。");
        return false;
    }
    if (!render(scaled, position, error)) {
        return false;
    }
    displayPixels_ = scaled;
    displaySize_ = size;
    zoom_ = zoom;
    updateTitle();
    emit changed();
    return true;
}
bool PinWindow::setOpacity(double value, QString *error) {
    if (!std::isfinite(value)) {
        *error = QStringLiteral("不透明度无效。");
        return false;
    }
    value = std::clamp(value, 0.1, 1.0);
    const auto old = opacity_;
    opacity_ = value;
    if (window_ && !displayPixels_.isNull() &&
        !render(displayPixels_, physicalGeometry().topLeft(), error)) {
        opacity_ = old;
        return false;
    }
    updateTitle();
    if (old != opacity_) {
        emit changed();
    }
    return true;
}
void PinWindow::adjustOpacity(double steps) {
    // Retain high-resolution wheel fractions without letting a limit accumulate.
    opacityRemainder_ += steps * 5;
    const int points =
        int(std::copysign(std::floor(std::abs(opacityRemainder_) + 1e-9), opacityRemainder_));
    opacityRemainder_ -= points;
    QString error;
    if (!setOpacity(opacity_ + points / 100.0, &error)) {
        emit errorOccurred(error);
    }
    if ((opacity_ <= 0.1 && opacityRemainder_ < 0) || (opacity_ >= 1 && opacityRemainder_ > 0)) {
        opacityRemainder_ = 0;
    }
    showOpacityHint();
}
void PinWindow::showOpacityHint() {
    if (!opacityHint_) {
        auto *hint = new RoundedDialog;
        hint->setObjectName("pinOpacityHint");
        hint->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint |
                             Qt::WindowDoesNotAcceptFocus | Qt::WindowStaysOnTopHint);
        hint->setAttribute(Qt::WA_ShowWithoutActivating);
        hint->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *layout = new QVBoxLayout(hint);
        layout->setContentsMargins(14, 9, 14, 9);
        auto *label = new QLabel(hint);
        label->setObjectName("opacityPercent");
        label->setAlignment(Qt::AlignCenter);
        label->setStyleSheet("font-size:13px;font-weight:600;");
        layout->addWidget(label);
        auto *level = new QProgressBar;
        level->setObjectName("opacityTrack");
        level->setFixedSize(114, 6);
        level->setRange(0, 100);
        level->setTextVisible(false);
        level->setStyleSheet("QProgressBar{border:none;border-radius:3px;background:rgba(55,80,115,"
                             "42);}QProgressBar::chunk{background:#0067E6;border-radius:3px;}");
        layout->addWidget(level);
        opacityHint_ = hint;
        // Qt's transparent mouse attribute alone does not cover native pin HWNDs.
        const auto hwnd = reinterpret_cast<HWND>(hint->winId());
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                          GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_TRANSPARENT |
                              WS_EX_NOACTIVATE);
    }
    opacityHint_->findChild<QLabel *>("opacityPercent")
        ->setText(QStringLiteral("不透明度  %1%").arg(qRound(opacity_ * 100)));
    opacityHint_->findChild<QProgressBar *>("opacityTrack")->setValue(qRound(opacity_ * 100));
    opacityHint_->adjustSize();
    // Use the pin's physical center, then convert using its actual monitor.
    QPoint logical = QCursor::pos();
    QString ignored;
    const QPoint anchor = physicalGeometry().center();
    for (const auto &m : enumerateMonitors(&ignored)) {
        if (m.physical.contains(anchor)) {
            logical = physicalToLocal(anchor, m, m.logical.size()).toPoint() + m.logical.topLeft();
            break;
        }
    }
    if (auto *screen = QGuiApplication::screenAt(logical)) {
        const auto area = screen->availableGeometry().adjusted(6, 6, -6, -6);
        logical -= QPoint(opacityHint_->width() / 2, opacityHint_->height() / 2);
        logical.setX(std::clamp(logical.x(), area.left(),
                                std::max(area.left(), area.right() - opacityHint_->width() + 1)));
        logical.setY(std::clamp(logical.y(), area.top(),
                                std::max(area.top(), area.bottom() - opacityHint_->height() + 1)));
    }
    opacityHint_->move(logical);
    opacityHint_->show();
    opacityHintTimer_.start();
}
void PinWindow::updateTitle() {
    const auto text = QStringLiteral("Cropo · 贴图 · %1×%2 px · %3%%4 · 不透明度 %5%")
                          .arg(image_.width())
                          .arg(image_.height())
                          .arg(qRound(zoom_ * 100))
                          .arg(transparent_ ? QStringLiteral(" · 穿透（托盘可恢复）") : QString())
                          .arg(qRound(opacity_ * 100));
    if (window_) {
        SetWindowTextW(window_, reinterpret_cast<LPCWSTR>(text.utf16()));
    }
}
void PinWindow::movePhysical(QPoint position) {
    // Always provide the canonical width AND height, including on DPI changes.
    SetWindowPos(window_, nullptr, position.x(), position.y(), displaySize_.width(),
                 displaySize_.height(), SWP_NOZORDER | SWP_NOACTIVATE);
}
void PinWindow::setTopmost(bool enabled) {
    if (!window_) {
        return;
    }
    if (!SetWindowPos(window_, enabled ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
        emit errorOccurred(windowsError(GetLastError()));
        return;
    }
    topmost_ = enabled;
    emit changed();
}
void PinWindow::setInputTransparent(bool enabled) {
    if (!window_) {
        return;
    }
    dragging_ = false;
    if (GetCapture() == window_) {
        ReleaseCapture();
    }
    const auto style = GetWindowLongPtrW(window_, GWL_EXSTYLE);
    SetLastError(0);
    if (!SetWindowLongPtrW(window_, GWL_EXSTYLE,
                           enabled ? (style | WS_EX_TRANSPARENT) : (style & ~WS_EX_TRANSPARENT)) &&
        GetLastError()) {
        emit errorOccurred(windowsError(GetLastError()));
        return;
    }
    transparent_ = enabled;
    updateTitle();
    emit changed();
}
void PinWindow::recover() {
    if (!window_ || closing_) {
        return;
    }
    setInputTransparent(false);
    if (editor_) {
        editor_->show();
        editor_->raise();
        editor_->activateWindow();
        return;
    }
    const auto bounds = physicalGeometry(), area = workArea(bounds.center());
    if (!area.isEmpty()) {
        const QPoint position(
            std::clamp(bounds.x(), area.x(),
                       std::max(area.x(), area.x() + area.width() - bounds.width())),
            std::clamp(bounds.y(), area.y(),
                       std::max(area.y(), area.y() + area.height() - bounds.height())));
        movePhysical(position);
    }
    SetWindowPos(window_, topmost_ ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
void PinWindow::close() {
    if (closing_) {
        return;
    }
    closing_ = true;
    dragging_ = false;
    opacityHintTimer_.stop();
    if (opacityHint_) {
        opacityHint_->hide();
    }
    if (window_) {
        if (GetCapture() == window_) {
            ReleaseCapture();
        }
        DestroyWindow(window_);
    }
    deleteLater();
}
void PinWindow::contextMenu(QPoint position) {
    if (opacityHint_) {
        opacityHint_->hide();
    }
    SurfaceMenu menu;
    menu.setObjectName("pinMenu");
    const auto label = [](QString text, QString id) {
        return text + "\t" + Shortcuts::instance().hint(id);
    };
    const auto title = QStringLiteral("%1 × %2 px  ·  缩放 %3%")
                           .arg(image_.width())
                           .arg(image_.height())
                           .arg(qRound(zoom_ * 100));
    menu.addAction(title)->setEnabled(false);
    menu.addSeparator();
    auto *editAction =
        menu.addAction(Appearance::icon("pen"), label(QStringLiteral("编辑标注…"), "edit"));
    auto *larger =
        menu.addAction(Appearance::icon("plus"), label(QStringLiteral("放大"), "zoomIn"));
    auto *smaller =
        menu.addAction(Appearance::icon("minus"), label(QStringLiteral("缩小"), "zoomOut"));
    auto *reset = menu.addAction(Appearance::icon("capture"),
                                 label(QStringLiteral("原始像素 100%"), "zoomReset"));
    auto *top = menu.addAction(
        label(topmost_ ? QStringLiteral("取消置顶") : QStringLiteral("置顶"), "top"));
    top->setIcon(Appearance::icon("pin"));
    auto *through = menu.addAction(Appearance::icon("select"),
                                   label(QStringLiteral("鼠标穿透（托盘恢复）"), "through"));
    auto *copy =
        menu.addAction(Appearance::icon("paste"), label(QStringLiteral("复制标注图"), "copy"));
    menu.addSeparator();
    menu.addAction(QStringLiteral("不透明度 %1% · Alt＋滚轮").arg(qRound(opacity_ * 100)))
        ->setEnabled(false);
    auto *restoreOpacity = menu.addAction(Appearance::icon("undo"),
                                          label(QStringLiteral("恢复不透明 100%"), "opacityReset"));
    menu.addSeparator();
    auto *closeAction =
        menu.addAction(Appearance::icon("close"), label(QStringLiteral("关闭贴图"), "cancel"));
    SetForegroundWindow(window_);
    const QPointer<PinWindow> alive(this);
    QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
    QPoint logical = QCursor::pos();
    if (screen) {
        QString ignored;
        for (const auto &m : enumerateMonitors(&ignored)) {
            if (m.physical.contains(position)) {
                logical =
                    physicalToLocal(position, m, m.logical.size()).toPoint() + m.logical.topLeft();
            }
        }
    }
    auto *action = menu.exec(logical);
    if (!alive) {
        return;
    }
    QString error;
    if (action == editAction) {
        edit();
    } else if (action == larger || action == smaller || action == reset) {
        setZoom(action == reset ? 1.0 : zoom_ * (action == larger ? 1.1 : 1.0 / 1.1),
                physicalGeometry().center(), &error);
    } else if (action == top) {
        setTopmost(!topmost_);
    } else if (action == through) {
        setInputTransparent(true);
    } else if (action == copy) {
        copyImage(document_->render(), &error);
    } else if (action == restoreOpacity) {
        setOpacity(1, &error);
        showOpacityHint();
    } else if (action == closeAction) {
        close();
    }
    if (!error.isEmpty()) {
        emit errorOccurred(error);
    }
}

LRESULT CALLBACK PinWindow::windowProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    auto *self = reinterpret_cast<PinWindow *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<PinWindow *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) {
        return DefWindowProcW(window, msg, w, l);
    }
    const auto result = self->message(msg, w, l);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        self->window_ = nullptr;
    }
    return result;
}
LRESULT PinWindow::message(UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_LBUTTONDOWN:
        if (opacityHint_) {
            opacityHint_->hide();
        }
        dragCursor_ = mouseMessagePosition();
        dragOrigin_ = physicalGeometry().topLeft();
        dragging_ = true;
        SetCapture(window_);
        return 0;
    case WM_MOUSEMOVE:
        if (dragging_ && (w & MK_LBUTTON)) {
            movePhysical(dragOrigin_ + mouseMessagePosition() - dragCursor_);
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragging_) {
            movePhysical(dragOrigin_ + mouseMessagePosition() - dragCursor_);
        }
        dragging_ = false;
        if (GetCapture() == window_) {
            ReleaseCapture();
        }
        emit changed();
        return 0;
    case WM_CAPTURECHANGED:
        dragging_ = false;
        return 0;
    case WM_DPICHANGED:
        // Product rule: one source pixel at 100% is one desktop physical pixel,
        // on every monitor. Windows' suggested DIP-scaled size is not adopted.
        movePhysical(physicalGeometry().topLeft());
        return 0;
    case WM_CONTEXTMENU:
        dragging_ = false;
        if (GetCapture() == window_) {
            ReleaseCapture();
        }
        contextMenu(l == LPARAM(-1) ? physicalGeometry().center()
                                    : QPoint(GET_X_LPARAM(l), GET_Y_LPARAM(l)));
        return 0;
    case WM_MOUSEWHEEL: {
        QString error;
        const double steps = double(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA;
        if (GetKeyState(VK_MENU) < 0) {
            adjustOpacity(steps);
            return 0;
        }
        setZoom(zoom_ * std::pow(1.1, steps), {GET_X_LPARAM(l), GET_Y_LPARAM(l)}, &error);
        if (!error.isEmpty()) {
            emit errorOccurred(error);
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        QString error;
        setZoom(1.0, physicalCursor(), &error);
        if (!error.isEmpty()) {
            emit errorOccurred(error);
        }
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        int key = int(w);
        if (w >= VK_F1 && w <= VK_F24) {
            key = Qt::Key_F1 + int(w) - VK_F1;
        } else if (w == VK_ESCAPE) {
            key = Qt::Key_Escape;
        } else if (w == VK_DELETE) {
            key = Qt::Key_Delete;
        } else if (w == VK_RETURN) {
            key = Qt::Key_Return;
        } else if (w == VK_BACK) {
            key = Qt::Key_Backspace;
        } else if (w == VK_UP) {
            key = Qt::Key_Up;
        } else if (w == VK_DOWN) {
            key = Qt::Key_Down;
        } else if (w == VK_LEFT) {
            key = Qt::Key_Left;
        } else if (w == VK_RIGHT) {
            key = Qt::Key_Right;
        } else if (w == VK_HOME) {
            key = Qt::Key_Home;
        } else if (w == VK_END) {
            key = Qt::Key_End;
        } else if (w == VK_PRIOR) {
            key = Qt::Key_PageUp;
        } else if (w == VK_NEXT) {
            key = Qt::Key_PageDown;
        } else if (w == VK_INSERT) {
            key = Qt::Key_Insert;
        } else if (w == VK_TAB) {
            key = Qt::Key_Tab;
        } else if (w >= VK_NUMPAD0 && w <= VK_NUMPAD9) {
            key = '0' + int(w) - VK_NUMPAD0;
        } else if (w == VK_ADD) {
            key = Qt::Key_Plus;
        } else if (w == VK_SUBTRACT) {
            key = Qt::Key_Minus;
        } else {
            BYTE state[256]{};
            GetKeyboardState(state);
            WCHAR chars[4]{};
            const int count = ToUnicodeEx(UINT(w), MapVirtualKeyW(UINT(w), MAPVK_VK_TO_VSC), state,
                                          chars, 4, 4, GetKeyboardLayout(0));
            if (count > 0) {
                key = QChar(chars[0]).toUpper().unicode();
            } else {
                const auto ch = MapVirtualKeyW(UINT(w), MAPVK_VK_TO_CHAR) & 0xffff;
                if (ch) {
                    key = int(ch);
                }
            }
            // Ctrl combinations still identify their printable base key.
            if (w >= 'A' && w <= 'Z') {
                key = int(w);
            }
        }
        Qt::KeyboardModifiers mods;
        if (GetKeyState(VK_CONTROL) < 0) {
            mods |= Qt::ControlModifier;
        }
        if (GetKeyState(VK_SHIFT) < 0) {
            mods |= Qt::ShiftModifier;
        }
        if (GetKeyState(VK_MENU) < 0) {
            mods |= Qt::AltModifier;
        }
        if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) {
            mods |= Qt::MetaModifier;
        }
        QKeyEvent event(QEvent::KeyPress, key, mods);
        const auto match = [&](const char *id) {
            return Shortcuts::instance().matches(id, &event);
        };
        QString error;
        if (match("cancel") || match("closePin")) {
            close();
        } else if (match("top")) {
            setTopmost(!topmost_);
        } else if (match("through")) {
            setInputTransparent(true);
        } else if (match("copy")) {
            copyImage(document_->render(), &error);
        } else if (match("edit")) {
            edit();
        } else if (match("ocr")) {
            showOcrWindow(document_->render());
        } else if (match("opacityUp")) {
            adjustOpacity(1);
        } else if (match("opacityDown")) {
            adjustOpacity(-1);
        } else if (match("opacityReset")) {
            setOpacity(1, &error);
            showOpacityHint();
        } else if (match("zoomReset") || match("zoomIn") || match("zoomOut")) {
            setZoom(match("zoomReset") ? 1.0 : zoom_ * (match("zoomIn") ? 1.1 : 1.0 / 1.1),
                    physicalGeometry().center(), &error);
        } else {
            return DefWindowProcW(window_, msg, w, l);
        }
        if (!error.isEmpty()) {
            emit errorOccurred(error);
        }
        return 0;
    }
    case WM_CLOSE:
        close();
        return 0;
    }
    return DefWindowProcW(window_, msg, w, l);
}

PinManager::~PinManager() {
    blockSignals(true);
    closeAll();
}
PinWindow *PinManager::add(QImage image, QPoint position, QString *error, bool fit) {
    if (!validSourceSize(image.size())) {
        *error = QStringLiteral("图片尺寸无效或过大。");
        return nullptr;
    }
    return addDocument(std::make_shared<AnnotationDocument>(std::move(image)), position, error,
                       fit);
}
PinWindow *PinManager::addDocument(DocumentPtr document, QPoint position, QString *error,
                                   bool fit) {
    if (!document) {
        *error = QStringLiteral("没有图片文档。");
        return nullptr;
    }
    auto image = document->source();
    if (!validSourceSize(image.size())) {
        *error = QStringLiteral("没有可贴图的图片，或图片超过尺寸上限。");
        return nullptr;
    }
    qint64 bytes = qint64(image.width()) * image.height() * 4;
    for (const auto *pin : pins_) {
        bytes += qint64(pin->original().width()) * pin->original().height() * 4;
    }
    if (pins_.size() >= 16 || bytes > 256LL * 1024 * 1024) {
        *error =
            QStringLiteral("贴图数量或内存达到上限，请先关闭部分贴图（16 张 / 256 MiB 原图）。");
        return nullptr;
    }
    image = image.convertToFormat(QImage::Format_ARGB32);
    bool visible = false;
    for (int y = 0; y < image.height() && !visible; ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(row[x])) {
                visible = true;
                break;
            }
        }
    }
    if (!visible) {
        *error = QStringLiteral("这张图片完全透明，无法显示贴图。");
        return nullptr;
    }
    auto *pin = new PinWindow(std::move(document), this);
    const QRect area = workArea(position);
    double zoom = 1.0;
    if (fit && !area.isEmpty()) {
        zoom = std::min({1.0, 0.85 * area.width() / pin->original().width(),
                         0.85 * area.height() / pin->original().height()});
    }
    // A very wide/large screen must still obey the display buffer limit.
    zoom = std::min(zoom, std::sqrt(double(maxSurfaceBytes) / (qint64(pin->original().width()) *
                                                               pin->original().height() * 4)));
    if (!pin->setZoom(zoom, position, error) || !pin->open(position, error)) {
        delete pin;
        return nullptr;
    }
    pins_.append(pin);
    connect(pin, &PinWindow::destroyed, this, [this, pin] {
        pins_.removeAll(pin);
        emit changed();
    });
    connect(pin, &PinWindow::errorOccurred, this, &PinManager::errorOccurred);
    connect(pin, &PinWindow::changed, this, &PinManager::changed);
    if (fit) {
        pin->recover();
    }
    emit added(pin);
    emit changed();
    return pin;
}
void PinManager::recoverAll() {
    for (auto *pin : pins_) {
        pin->recover();
    }
}
void PinManager::closeAll() {
    const auto windows = pins_;
    for (auto *pin : windows) {
        pin->disconnect(this);
        delete pin;
    }
    pins_.clear();
    emit changed();
}
