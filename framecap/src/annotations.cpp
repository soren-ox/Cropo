#include "annotations.h"
#include <QColorSpace>
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPathStroker>
#include <QUndoCommand>
#include <algorithm>
#include <array>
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
        path.reserve(m.points.size() + 1);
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
    if (delta.isNull()) return mark;
    mark.a += delta;
    mark.b += delta;
    for (auto &p : mark.points) {
        p += delta;
    }
    return mark;
}
namespace {
int difference(QRgb a, QRgb b) {
    return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) +
           std::abs(qBlue(a) - qBlue(b)) + std::abs(qAlpha(a) - qAlpha(b));
}

// Use a narrow horizontal median to reject isolated neighbouring glyphs. Avoid
// sampling the sides of a word, which often contain icons or the next word.
QRgb edgeSample(const QImage &image, QRect word, int x, int y) {
    std::array<QRgb, 7> samples;
    for (int i = 0; i < 7; ++i) {
        const int sx = std::clamp(x + i - 3, word.left(), word.right());
        samples[i] = qPremultiply(image.pixelColor(sx, y).rgba());
    }
    std::sort(samples.begin(), samples.end(), [](QRgb a, QRgb b) { return qGray(a) < qGray(b); });
    return samples[3];
}

struct Column {
    int top, bottom;
    QRgb first, last;
    Column(const QImage &image, QRect word, int x)
        : top(std::max(0, word.top() - 2)), bottom(std::min(image.height() - 1, word.bottom() + 2)) {
        if (top == word.top() && bottom == word.bottom()) {
            const int side = word.left() > 0 ? word.left() - 1 : std::min(image.width() - 1, word.right() + 1);
            first = last = qPremultiply(image.pixelColor(side, word.center().y()).rgba());
            return;
        }
        first = edgeSample(image, word, x, top == word.top() ? bottom : top);
        last = edgeSample(image, word, x, bottom == word.bottom() ? top : bottom);
    }
    QRgb at(int y) const {
        if (first == last || top == bottom) {
            return first;
        }
        const int range = bottom - top;
        const auto mix = [&](int a, int b) {
            return (a * (bottom - y) + b * (y - top) + range / 2) / range;
        };
        return qRgba(mix(qRed(first), qRed(last)), mix(qGreen(first), qGreen(last)),
                     mix(qBlue(first), qBlue(last)), mix(qAlpha(first), qAlpha(last)));
    }
};
} // namespace

QColor replacementInk(const QImage &source, const QVector<QRect> &words) {
    // Weight recurring, strongly contrasting colours above antialiased edges.
    struct Bin { qint64 weight = 0; int count = 0, r = 0, g = 0, b = 0; };
    std::array<Bin, 4096> bins{};
    int best = 0;
    QRgb background = qRgb(255, 255, 255);
    for (const auto &box : words) {
        const QRect word = box.intersected(source.rect());
        if (word.isEmpty()) {
            continue;
        }
        for (int x = word.left(); x <= word.right(); x += 1 + word.width() / 512) {
            const Column column(source, word, x);
            for (int y = word.top(); y <= word.bottom(); y += 1 + word.height() / 48) {
                background = column.at(y);
                const QRgb pixel = source.pixelColor(x, y).rgba();
                const int d = difference(qPremultiply(pixel), background);
                if (qAlpha(pixel) < 64 || d < 24) {
                    continue;
                }
                const int key = (qRed(pixel) >> 4) * 256 + (qGreen(pixel) >> 4) * 16 + (qBlue(pixel) >> 4);
                auto &bin = bins[key];
                bin.weight += d * d;
                ++bin.count;
                bin.r += qRed(pixel);
                bin.g += qGreen(pixel);
                bin.b += qBlue(pixel);
                if (bin.weight > bins[best].weight) {
                    best = key;
                }
            }
        }
    }
    const auto &bin = bins[best];
    if (!bin.count) {
        return QColor(qGray(background) < 128 ? Qt::white : Qt::black);
    }
    return QColor(bin.r / bin.count, bin.g / bin.count, bin.b / bin.count);
}

QImage replacementBase(const QImage &source, const QList<Annotation> &marks) {
    QImage base;
    for (const auto &mark : marks) {
        if (mark.tool != MarkTool::Text || mark.replacedWords.isEmpty()) {
            continue;
        }
        if (base.isNull()) {
            base = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            if (base.isNull()) {
                return source;
            }
        }
        for (const auto &box : mark.replacedWords) {
            const auto word = box.intersected(source.rect());
            if (word.isEmpty()) {
                continue;
            }
            const int pad = word.height() >= 22 ? 2 : 1;
            const auto area = word.adjusted(-pad, -pad, pad, pad).intersected(source.rect());
            QVector<Column> columns;
            columns.reserve(area.width());
            for (int x = area.left(); x <= area.right(); ++x) {
                columns.emplaceBack(source, word, x);
            }
            for (int y = area.top(); y <= area.bottom(); ++y) {
                auto *row = reinterpret_cast<QRgb *>(base.scanLine(y));
                for (int x = area.left(); x <= area.right(); ++x) {
                    const QRgb color = columns.at(x - area.left()).at(y);
                    // Extend only strokes that reach the OCR box boundary.
                    if (!word.contains(x, y)) {
                        const int sx = std::clamp(x, word.left(), word.right());
                        const int sy = std::clamp(y, word.top(), word.bottom());
                        if (difference(qPremultiply(source.pixelColor(sx, sy).rgba()), color) < 24) {
                            continue;
                        }
                    }
                    row[x] = color;
                }
            }
        }
    }
    return base.isNull() ? source : base;
}

bool validReplacementAreas(const QList<Annotation> &marks, QSize sourceSize) {
    qint64 remainingPixels = 32LL * 1024 * 1024;
    int remainingWords = 8192;
    const QRect image(QPoint(), sourceSize);
    for (const auto &mark : marks) {
        if (mark.replacedWords.isEmpty()) {
            continue;
        }
        if (mark.tool != MarkTool::Text || mark.replacedWords.size() > remainingWords) {
            return false;
        }
        remainingWords -= mark.replacedWords.size();
        for (const auto &word : mark.replacedWords) {
            if (!word.isValid() || !image.contains(word)) {
                return false;
            }
            remainingPixels -= qint64(word.width()) * word.height();
            if (remainingPixels < 0) {
                return false;
            }
        }
    }
    return true;
}

class TranslationCommand : public QUndoCommand {
  public:
    TranslationCommand(AnnotationDocument *document, QList<Annotation> marks)
        : doc_(document), marks_(std::move(marks)) {
        setText(QStringLiteral("替换为译文"));
    }
    void redo() override {
        doc_->marks_.append(marks_);
        doc_->invalidate();
    }
    void undo() override {
        doc_->marks_.resize(doc_->marks_.size() - marks_.size());
        doc_->invalidate();
    }

  private:
    AnnotationDocument *doc_;
    QList<Annotation> marks_;
};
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
    return renderWithoutInk(-1);
}
const QImage &AnnotationDocument::renderWithoutInk(int omitted) const {
    if ((!cache_.isNull() && omitted_ == omitted) || source_.isNull()) {
        return cache_;
    }
    omitted_ = omitted;
    cache_ = replacementBase(source_, marks_).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (!marks_.isEmpty()) {
        QPainter p(&cache_);
        p.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < marks_.size(); ++i) {
            if (i == omitted) {
                continue;
            }
            const auto &mark = marks_.at(i);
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
bool AnnotationDocument::addTranslations(QList<Annotation> marks) {
    if (marks.isEmpty() || marks.size() > 500 - marks_.size()) {
        return false;
    }
    for (auto &mark : marks) {
        if (mark.tool != MarkTool::Text || mark.text.trimmed().isEmpty() || mark.text.size() > 2048 ||
            mark.replacedWords.isEmpty() || !mark.color.isValid() || !std::isfinite(mark.fontSize)) {
            return false;
        }
        mark.fontSize = std::clamp(mark.fontSize, 8., 160.);
        mark.points.clear();
    }
    if (!validReplacementAreas(marks_ + marks, source_.size())) {
        return false;
    }
    history_.push(new TranslationCommand(this, std::move(marks)));
    return true;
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
    const double pad = std::max(1., tolerance * 2);
    for (int i = int(marks_.size()) - 1; i >= 0; --i) {
        const auto path = annotationInk(marks_[i]);
        // Creating a second stroke around every glyph is expensive. The
        // control-point bounds conservatively contain the full path.
        if (!path.controlPointRect().adjusted(-pad, -pad, pad, pad).contains(point)) continue;
        if (path.contains(point) || stroke.createStroke(path).contains(point)) {
            return i;
        }
    }
    return -1;
}
