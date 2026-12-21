#pragma once
#include "core.h"
#include "editor.h"
#include <QLabel>
#include <QPointer>
#include <QWidget>

class SelectionOverlay;
class ScanLight;
class ScanWave;
class SelectionSession : public QObject {
    Q_OBJECT
  public:
    explicit SelectionSession(CaptureFrame frame, QObject *parent = nullptr);
    ~SelectionSession() override;
    void show();
    void reveal(QPoint physicalOrigin);
    void hide();
    QImage selectedImage() const;
    DocumentPtr document() const {
        return document_;
    }
    const CaptureFrame &frame() const {
        return frame_;
    }
    QRect selection() const {
        return selection_;
    }
    void press(SelectionOverlay *view, QPoint point);
    void cancelDrag(SelectionOverlay *owner = nullptr);
    void move(QPoint point);
    void release(SelectionOverlay *view, QPoint point);
    void key(QKeyEvent *event);
    void requestOutput(bool save);
    void requestPin();
    void requestOcr();
    void requestTranslation();
    SelectionOverlay *activeView() const { return active_; }
    void inspecting(bool active);
    void scanning(bool active);
    void scanSucceeded();
    bool automaticSelection() const {
        return automatic_;
    }
    void setAutomaticSelection(bool enabled) {
        automatic_ = enabled;
        hover(physicalCursor());
    }
    void setRecordingMode(bool enabled);
    bool recordingMode() const {
        return recording_;
    }
    QRect candidate() const {
        return candidate_;
    }
    void hover(QPoint point);
  signals:
    void cancelled();
    void outputRequested(bool save);
    void pinRequested();
    void ocrRequested();
    void translationRequested();

  private:
    void refresh();
    void dismissReveal();
    void clear();
    CaptureFrame frame_;
    QRect selection_, original_;
    QPoint anchor_;
    bool dragging_ = false;
    bool moving_ = false;
    bool automatic_ = false, recording_ = false;
    QRect candidate_, pressedCandidate_;
    QList<QRect> candidates_;
    int candidateIndex_ = 0;
    int resizing_ = 0; // left=1, right=2, top=4, bottom=8
    QList<SelectionOverlay *> overlays_;
    QList<QPointer<ScanWave>> reveals_;
    SelectionOverlay *active_ = nullptr;
    DocumentPtr document_;
};

class SelectionOverlay : public QWidget {
    Q_OBJECT
  public:
    SelectionOverlay(SelectionSession *session, MonitorInfo monitor);
    const MonitorInfo &monitor() const {
        return monitor_;
    }
    AnnotationCanvas *canvas() const {
        return canvas_;
    }
    void refresh(bool active, bool dragging);
    void updateAperture(QRect before, QRect after);
    void prepareReveal();
    void inspecting(bool active);
    void scanning(bool active);
    void scanSucceeded();
    QRect movePointer(QPoint physical);
    void setRecordingMode(bool enabled) {
        bar_->setRecordingMode(enabled);
    }

  protected:
    bool event(QEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;

  private:
    struct LensPatch {
        QRect source;
        QSize logicalSize;
        double radius = 0;
        QImage image;
    };
    LensPatch hintLens_, loupeLens_;
    QImage refracted(LensPatch &cache, QRect box, double radius) const;
    QString hintText() const;
    QRect hintRect(const QString &text) const;
    QRectF localRect(QRect physical) const;
    SelectionSession *session_;
    MonitorInfo monitor_;
    EditorBar *bar_;
    AnnotationCanvas *canvas_;
    ScanLight *light_ = nullptr;
    bool active_ = false;
    QPoint cursor_;
    QRect backdropSample_, backdropSelection_;
    QRect loupeRect() const;
};
