#include "annotations.h"
#include <QColorSpace>
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPathStroker>
#include <QUndoCommand>
#include <algorithm>
#include <cmath>

QPainterPath annotationInk(const Annotation &m) {
    QPainterPath path;
    if (m.tool == MarkTool::Text) {
        QFont font("Microsoft YaHei UI");
        font.setPixelSize(qRound(m.fontSize));
        const QFontMetricsF metrics(font);
        double baseline = m.a.y() + metrics.ascent();
        for (const auto &line : m.text.split('\n')) {
            path.addText(QPointF(m.a.x(), baseline), font, line);
            baseline += metrics.lineSpacing();
        }
        return path;
    }
    if (m.tool == MarkTool::Rectangle) {
        path.addRect(QRectF(m.a, m.b).normalized());
    } else if (m.tool == MarkTool::Ellipse) {
        path.addEllipse(QRectF(m.a, m.b).normalized());
    } else if (m.tool == MarkTool::Pen && !m.points.isEmpty()) {
        path.moveTo(m.points.first());
        for (qsizetype i = 1; i < m.points.size(); ++i) {
            path.lineTo(m.points[i]);
        }
        if (m.points.size() == 1) {
            path.lineTo(m.points.first() + QPointF(0.01, 0));
        }
    } else if (m.tool == MarkTool::Arrow) {
        const QPointF delta = m.b - m.a;
        const double length = std::hypot(delta.x(), delta.y());
        const double head = std::min(length, std::max(12.0, m.width * 4));
        path.moveTo(m.a);
        path.lineTo(length > 0.01 ? m.b - delta / length * head * 0.55 : m.b);
    } else {
        return path;
    }
    QPainterPathStroker stroke;
    stroke.setWidth(m.width);
    stroke.setCapStyle(Qt::RoundCap);
    stroke.setJoinStyle(Qt::RoundJoin);
    auto ink = stroke.createStroke(path);
    if (m.tool == MarkTool::Arrow) {
        const QPointF delta = m.b - m.a;
        const double length = std::hypot(delta.x(), delta.y());
        if (length > 0.01) {
            const QPointF unit = delta / length, normal(-unit.y(), unit.x());
            const double head = std::min(length, std::max(12.0, m.width * 4));
            QPainterPath triangle;
            triangle.moveTo(m.b);
            triangle.lineTo(m.b - unit * head + normal * head * 0.42);
            triangle.lineTo(m.b - unit * head - normal * head * 0.42);
            triangle.closeSubpath();
            ink = ink.united(triangle);
        }
    }
    return ink;
}
QRectF annotationBounds(const Annotation &mark) {
    return annotationInk(mark).boundingRect();
}
Annotation translated(Annotation mark, QPointF delta) {
    mark.a += delta;
    mark.b += delta;
    for (auto &p : mark.points) {
        p += delta;
    }
    return mark;
}
class MarkCommand : public QUndoCommand {
  public:
    enum Operation { Add, Replace, Remove };
    MarkCommand(AnnotationDocument *doc, int index, Annotation value, Operation op)
        : doc_(doc), index_(index), after_(std::move(value)), op_(op) {
        if (op != Add) {
            before_ = doc->marks_.at(index);
        }
        setText(op == Add      ? QStringLiteral("添加标注")
                : op == Remove ? QStringLiteral("删除标注")
                               : QStringLiteral("修改标注"));
    }
    void redo() override {
        if (op_ == Add) {
            doc_->marks_.insert(index_, after_);
        } else if (op_ == Remove) {
            doc_->marks_.removeAt(index_);
        } else {
            doc_->marks_[index_] = after_;
        }
        doc_->invalidate();
    }
    void undo() override {
        if (op_ == Add) {
            doc_->marks_.removeAt(index_);
        } else if (op_ == Remove) {
            doc_->marks_.insert(index_, before_);
        } else {
            doc_->marks_[index_] = before_;
        }
        doc_->invalidate();
    }

  private:
    AnnotationDocument *doc_;
    int index_;
    Annotation before_, after_;
    Operation op_;
};
class CornerCommand : public QUndoCommand {
  public:
    CornerCommand(AnnotationDocument *doc, bool value) : doc_(doc), value_(value) {
        setText(QStringLiteral("更改圆角"));
    }
    void redo() override {
        doc_->rounded_ = value_;
        doc_->invalidate();
    }
    void undo() override {
        doc_->rounded_ = !value_;
        doc_->invalidate();
    }

  private:
    AnnotationDocument *doc_;
    bool value_;
};
AnnotationDocument::AnnotationDocument(QImage source) : source_(std::move(source)) {
    source_.setDevicePixelRatio(1);
    history_.setUndoLimit(200);
}
AnnotationDocument::AnnotationDocument(QImage source, QList<Annotation> restoredMarks)
    : AnnotationDocument(std::move(source)) {
    marks_ = std::move(restoredMarks);
}
double AnnotationDocument::radius() const {
    return std::min({16.0, source_.width() / 2.0, source_.height() / 2.0});
}
QPainterPath AnnotationDocument::canvasPath() const {
    QPainterPath path;
    path.addRoundedRect(QRectF(QPointF(), source_.size()), rounded_ ? radius() : 0,
                        rounded_ ? radius() : 0);
    return path;
}
const QImage &AnnotationDocument::render() const {
    if (!cache_.isNull() || source_.isNull()) {
        return cache_;
    }
    cache_ = QImage(source_.size(), QImage::Format_ARGB32_Premultiplied);
    cache_.setColorSpace(source_.colorSpace());
    cache_.fill(Qt::transparent);
    {
        QPainter p(&cache_);
        p.setRenderHint(QPainter::Antialiasing);
        p.drawImage(0, 0, source_);
        for (const auto &mark : marks_) {
            p.fillPath(annotationInk(mark), mark.color);
        }
    }
    if (rounded_) {
        // Separate AA mask avoids QPainter's hard clip and preserves edge alpha.
        QImage mask(source_.size(), QImage::Format_ARGB32_Premultiplied);
        mask.fill(Qt::transparent);
        {
            QPainter p(&mask);
            p.setRenderHint(QPainter::Antialiasing);
            p.fillPath(canvasPath(), Qt::white);
        }
        QPainter p(&cache_);
        p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        p.drawImage(0, 0, mask);
    }
    return cache_;
}
void AnnotationDocument::invalidate() {
    cache_ = {};
    emit changed();
}
void AnnotationDocument::add(Annotation m) {
    if (marks_.size() >= 500 || m.tool == MarkTool::Select) {
        return;
    }
    m.width = std::clamp(m.width, 1.0, 32.0);
    m.fontSize = std::clamp(m.fontSize, 8.0, 160.0);
    m.text = m.text.left(2048);
    if (m.points.size() > 8192) {
        m.points.resize(8192);
    }
    history_.push(new MarkCommand(this, marks_.size(), std::move(m), MarkCommand::Add));
}
void AnnotationDocument::replace(int i, Annotation m) {
    if (i < 0 || i >= marks_.size() || marks_.at(i) == m) {
        return;
    }
    m.text = m.text.left(2048);
    if (m.points.size() > 8192) {
        m.points.resize(8192);
    }
    history_.push(new MarkCommand(this, i, std::move(m), MarkCommand::Replace));
}
void AnnotationDocument::remove(int i) {
    if (i >= 0 && i < marks_.size()) {
        history_.push(new MarkCommand(this, i, {}, MarkCommand::Remove));
    }
}
void AnnotationDocument::setRounded(bool value) {
    if (value != rounded_) {
        history_.push(new CornerCommand(this, value));
    }
}
int AnnotationDocument::hit(QPointF point, double tolerance) const {
    QPainterPathStroker stroke;
    stroke.setWidth(tolerance * 2);
    for (int i = int(marks_.size()) - 1; i >= 0; --i) {
        const auto path = annotationInk(marks_[i]);
        if (path.contains(point) || stroke.createStroke(path).contains(point)) {
            return i;
        }
    }
    return -1;
}
