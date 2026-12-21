#pragma once
#include "annotations.h"
#include "appearance.h"
#include <QLabel>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QPointer>
#include <QFileDialog>
#include <QComboBox>
#include <array>

class AnnotationCanvas : public QWidget {
    Q_OBJECT
  public:
    explicit AnnotationCanvas(QWidget *parent = nullptr);
    void setDocument(DocumentPtr document);
    DocumentPtr document() const {
        return document_;
    }
    MarkTool tool() const {
        return tool_;
    }
    QColor color() const {
        return color_;
    }
    double penWidth() const {
        return width_;
    }
    double fontSize() const {
        return fontSize_;
    }
    void setTool(MarkTool tool);
    void setColor(QColor color);
    void setWidth(double value);
    void setFontSize(double value);
    bool handleKey(QKeyEvent *event);
    void commitText();
    QRectF imageRect() const;
    void setImageViewport(QRectF viewport) {
        if (viewport == viewport_) {
            return;
        }
        viewport_ = viewport;
        if (!text_->isHidden()) {
            layoutText();
        }
        update();
    }
    QPointF toImage(QPointF point) const;
    bool selectionLocked() const;
  signals:
    void toolChanged();
    void outputRequested(bool save);
    void pinRequested();
    void doneRequested();
    void ocrRequested();
    void translateRequested();

  protected:
    bool event(QEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

  private:
    void beginText(QPointF at, int index = -1);
    void layoutText();
    void cancelText();
    Annotation fitted(Annotation mark) const;
    void styleSelection();
    DocumentPtr document_;
    MarkTool tool_ = MarkTool::Select;
    QColor color_ = QColor(Appearance::Design::annotationRed);
    double width_ = 3, fontSize_ = 28;
    int selected_ = -1, textIndex_ = -1;
    bool dragging_ = false, moving_ = false;
    QString preedit_;
    bool committing_ = false;
    Annotation draft_;
    QPainterPath movingInk_;
    QRectF movingBounds_;
    QPointF start_, moveOffset_;
    QRectF viewport_;
    QPlainTextEdit *text_;
};

class EditorBar : public GlassSurface {
    Q_OBJECT
  public:
    EditorBar(AnnotationCanvas *canvas, QWidget *parent = nullptr, bool pinMode = false);
    void setDimensions(QSize size);
    void setRecordingMode(bool enabled);

  protected:
    bool eventFilter(QObject *, QEvent *) override;
    void paintEvent(QPaintEvent *event) override;

    void backdropInkChanged(bool light) override;

  private:
    void refreshIcons();
    void sync();
    AnnotationCanvas *canvas_;
    QLabel *dimensions_;
    QToolButton *undo_, *redo_;
    QComboBox *widths_, *fonts_;
    QList<QPair<MarkTool, QToolButton *>> tools_;
    QToolButton *firstOutput_ = nullptr, *lastOutput_ = nullptr;
    struct Group {
        SpringValue lift{0, 0, 0};
        QPointF contact;
        QRectF region;
        qint64 sourceKey = 0;
        QImage patch;
        bool hovered = false, pressed = false;
    };
    std::array<Group, 3> groups_;
    SpringValue lens_{0, 0, 0};
    Appearance::FrameTrack lensTimer_;
    QList<QPair<QColor, QToolButton *>> colors_;
};

class EditorWindow : public RoundedDialog {
    Q_OBJECT
  public:
    explicit EditorWindow(DocumentPtr document, QWidget *parent = nullptr);
    AnnotationCanvas *canvas() const {
        return canvas_;
    }

  protected:
    void closeEvent(QCloseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;

  private:
    void save();
    AnnotationCanvas *canvas_;
    QPointer<QFileDialog> saveDialog_;
};
