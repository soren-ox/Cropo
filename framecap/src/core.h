#pragma once
#include <QAbstractNativeEventFilter>
#include <QImage>
#include <QIcon>
#include <QKeySequence>
#include <QLocalServer>
#include <QLockFile>
#include <QObject>
#include <QRect>
#include <QScreen>
#include <memory>
#include <windows.h>

struct MonitorInfo {
    QString name;
    QRect physical;
    QRect logical;
    QScreen *screen = nullptr; // Used only on the GUI thread.
};
struct WindowTarget {
    QRect bounds;
    quintptr root = 0; // Native top-level identity; entries remain in front-to-back order.
    bool child = false;
};
struct CaptureFrame {
    QImage pixels;
    QRect physicalDesktop;
    QList<MonitorInfo> monitors;
    QString error;
    QList<WindowTarget> targets;
    QString captureNote;
    bool valid() const {
        return error.isEmpty() && !pixels.isNull();
    }
};

// Rectangles use [x, x+width), [y, y+height) at the desktop pixel boundary.
QRect selectionBetween(QPoint a, QPoint b, const QRect &bounds);
QRect moveWithin(QRect rect, QPoint delta, const QRect &bounds);
QPointF physicalToLocal(QPointF point, const MonitorInfo &monitor, QSizeF viewSize);
QPoint localToPhysical(QPointF point, const MonitorInfo &monitor, QSizeF viewSize);
QImage cropFrame(const CaptureFrame &frame, const QRect &physicalSelection);
QList<MonitorInfo> enumerateMonitors(QString *error);
CaptureFrame captureDesktop(QList<MonitorInfo> monitors);
QList<WindowTarget> snapshotWindowTargets(const QRect &desktop);
QList<QRect> targetCandidates(const QList<WindowTarget> &targets, QPoint point,
                              const QRect &desktop);
void disableWindowTransitions(HWND window);
QPoint physicalCursor();
HWND externalForeground();
void restoreForeground(HWND window);
QString windowsError(DWORD code);
QIcon applicationIcon();
bool savePngAtomic(const QImage &image, const QString &path, QString *error);
bool copyImage(const QImage &image, QString *error);

struct NativeHotkey {
    UINT modifiers = 0;
    UINT key = 0;
};
bool decodeHotkey(const QKeySequence &sequence, NativeHotkey *result, QString *error);
class HotkeyService : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
  public:
    // Each thread hotkey needs its own pair of IDs for atomic replacement.
    enum class Slot { Capture = 0x5F41, History = 0x5F43 };
    explicit HotkeyService(QObject *parent = nullptr, Slot slot = Slot::Capture);
    ~HotkeyService() override;
    bool replace(const QKeySequence &sequence, QString *error);
    void release();
    QKeySequence sequence() const {
        return sequence_;
    }
    bool registered() const {
        return id_ != 0;
    }
    bool nativeEventFilter(const QByteArray &, void *message, qintptr *result) override;
  signals:
    void activated();

  private:
    const int firstId_;
    int id_ = 0;
    QKeySequence sequence_;
};

class SingleInstance : public QObject {
    Q_OBJECT
  public:
    enum Result { Primary, Forwarded, Failed };
    explicit SingleInstance(QObject *parent = nullptr);
    Result start(const QString &identity, const QByteArray &command, QString *error);
  signals:
    void commandReceived(QByteArray command);

  private:
    std::unique_ptr<QLockFile> lock_;
    QLocalServer server_;
};
