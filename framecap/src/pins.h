#pragma once
#include "core.h"
#include "editor.h"
#include <QList>

// Native layered windows keep both the pixels and hit testing in physical
// coordinates. Qt remains responsible for images, the tray and application life.
class PinWindow : public QObject {
    Q_OBJECT
  public:
    explicit PinWindow(QImage image, QObject *parent = nullptr);
    explicit PinWindow(DocumentPtr document, QObject *parent = nullptr);
    ~PinWindow() override;
    bool open(QPoint physicalPosition, QString *error);
    HWND handle() const {
        return window_;
    }
    const QImage &original() const {
        return image_;
    }
    DocumentPtr document() const {
        return document_;
    }
    void edit();
    void finishEditing();
    QRect physicalGeometry() const;
    double zoom() const {
        return zoom_;
    }
    double opacity() const {
        return opacity_;
    }
    bool setOpacity(double value, QString *error);
    void adjustOpacity(double steps);
    bool topmost() const {
        return topmost_;
    }
    bool inputTransparent() const {
        return transparent_;
    }
    bool setZoom(double zoom, QPoint physicalAnchor, QString *error);
    void setTopmost(bool enabled);
    void setFrameEnabled(bool enabled);
    void setInputTransparent(bool enabled);
    void recover();
    void close();
  signals:
    void changed();
    void errorOccurred(QString error);

  private:
    static LRESULT CALLBACK windowProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT message(UINT, WPARAM, LPARAM);
    bool render(const QImage &pixels, QPoint position, QString *error);
    class Frame;
    void syncFrame();
    std::unique_ptr<Frame> frame_;
    bool syncingFrame_ = false;
    bool frameEnabled_ = false;
    void contextMenu(QPoint physicalPosition);
    void movePhysical(QPoint position);
    void finishDrag();
    void updateTitle();
    QImage image_, displayPixels_;
    qint64 displayKey_ = 0;
    double opacity_ = 1, opacityRemainder_ = 0;
    QPointer<QWidget> opacityHint_;
    QTimer opacityHintTimer_;
    void showOpacityHint();
    HWND window_ = nullptr;
    double zoom_ = 1.0;
    bool topmost_ = true, transparent_ = false, dragging_ = false, closing_ = false;
    QPoint dragCursor_, dragOrigin_;
    QSize displaySize_;
    DocumentPtr document_;
    QPointer<EditorWindow> editor_;
};

QImage clipboardPinImage(QString *error);

class PinManager : public QObject {
    Q_OBJECT
  public:
    explicit PinManager(QObject *parent = nullptr) : QObject(parent) {}
    ~PinManager() override;
    PinWindow *add(QImage image, QPoint physicalPosition, QString *error, bool fitToScreen = true);
    PinWindow *addDocument(DocumentPtr document, QPoint physicalPosition, QString *error,
                           bool fitToScreen = true);
    const QList<PinWindow *> &windows() const {
        return pins_;
    }
    bool frameEnabled() const {
        return frameEnabled_;
    }
    void setFrameEnabled(bool enabled);
    void recoverAll();
    void closeAll();
  signals:
    void added(PinWindow *pin);
    void changed();
    void errorOccurred(QString error);

  private:
    QList<PinWindow *> pins_;
    bool frameEnabled_ = false;
};
