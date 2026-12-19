#pragma once
#include "appearance.h"
#include <QColor>
#include <QImage>
#include <QObject>
#include <QPainterPath>
#include <QUndoStack>
#include <memory>

enum class MarkTool { Select, Rectangle, Ellipse, Arrow, Pen, Text };
struct Annotation {
    MarkTool tool = MarkTool::Rectangle;
    QPointF a, b;
    QVector<QPointF> points;
    QColor color = QColor(Appearance::Design::annotationRed);
    double width = 3, fontSize = 28;
    QString text;
    // Fixed in original image pixels even when the translated caption moves.
    QVector<QRect> replacedWords;
    bool operator==(const Annotation &) const = default;
};
QPainterPath annotationInk(const Annotation &mark);
QRectF annotationBounds(const Annotation &mark);
Annotation translated(Annotation mark, QPointF delta);
QColor replacementInk(const QImage &source, const QVector<QRect> &words);
QImage replacementBase(const QImage &source, const QList<Annotation> &marks);
bool validReplacementAreas(const QList<Annotation> &marks, QSize sourceSize);

// All geometry is in original physical image pixels; UI scale never enters export.
class AnnotationDocument : public QObject {
    Q_OBJECT
  public:
    explicit AnnotationDocument(QImage source);
    AnnotationDocument(QImage source, QList<Annotation> restoredMarks);
    const QImage &source() const {
        return source_;
    }
    const QList<Annotation> &marks() const {
        return marks_;
    }
    QUndoStack *history() {
        return &history_;
    }
    bool rounded() const {
        return rounded_;
    }
    double radius() const;
    QPainterPath canvasPath() const;
    const QImage &render() const;
    const QImage &renderWithoutInk(int omitted) const;
    void add(Annotation mark);
    bool addTranslations(QList<Annotation> marks);
    void replace(int index, Annotation mark);
    void remove(int index);
    void setRounded(bool enabled);
    int hit(QPointF point, double tolerance) const;
  signals:
    void changed();

  private:
    friend class MarkCommand;
    friend class TranslationCommand;
    friend class CornerCommand;
    void invalidate();
    QImage source_;
    QList<Annotation> marks_;
    QUndoStack history_;
    bool rounded_ = false;
    mutable QImage cache_;
    mutable int omitted_ = -1;
};
using DocumentPtr = std::shared_ptr<AnnotationDocument>;
