#pragma once

#include "appearance.h"
#include <QGraphicsEffect>
#include <QPainter>
#include <algorithm>
#include <cstdio>

namespace Appearance::Detail {
inline constexpr int dragMargin = 72;
void registerSurface(QWidget *widget);
void nativeBackdrop(QWidget *widget);
void preparePatch(QWidget *widget);
void setMovingGlass(QWidget *widget, bool moving);
void releasePatch(QWidget *widget, bool preserveBrightness = false);
void drawSurface(QPainter &p, QWidget *widget, bool maskedFace = false);
void paintSurface(QWidget *widget);
void installHintFilter();
// Composite-only entrance: the HWND, layout and hit rectangles never move.
// The effect is removed at rest so settled surfaces keep their normal paint path.
class EntranceEffect : public QGraphicsEffect {
  public:
    explicit EntranceEffect(QWidget *surface, QPointF origin = {0.5, 0.5})
        : QGraphicsEffect(surface), origin_(origin), menu_(qobject_cast<QMenu *>(surface)),
          local_(!surface->isWindow()), stretch_(surface->objectName() == "comboOptions"),
          anchor_(surface->property("growthSource").toRect()) {}
    ~EntranceEffect() override {
        if (profiling_) {
            for (const auto &frame : measurements_) {
                std::fprintf(stderr, "entrance\t%d\t%d\t%.3f\t%.3f\t%.3f\n", frame.width,
                             frame.height, frame.at / 1e6, frame.paint / 1e6, frame.source / 1e6);
            }
        }
    }
    void setProgress(double progress) {
        progress_ = std::clamp(progress, 0.0, 1.04);
        update();
    }
    bool isSelector() const { return stretch_; }
    bool opensAbove() const { return origin_.y() > .5; }
    double progress() const { return progress_; }
    QRect anchor() const { return anchor_; }
    // The window and its separate native shadow share one pivot and spring.
    // Coordinates are logical for the widget and physical for the shadow DIB.
    QTransform faceTransform(const QRectF &face, double scale = 1.) const {
        const QPointF pivot = face.topLeft() +
            QPointF(face.width() * origin_.x(), face.height() * origin_.y());
        const double left = 1 - progress_;
        const double motion = std::clamp(left, 0., 1.);
        const bool anchored = menu_ || anchor_.isValid();
        double shift = anchored ? motion * (.5 - origin_.y()) * -22. : 5 * motion;
        double sx = 1 - .065 * left, sy = sx;
        if (stretch_) {
            // The mouth of the list starts narrower than its button. Keep the
            // text on a single smooth transform while the neck stretches in
            // the click-through shadow layer outside the popup's hit bounds.
            const double start = std::clamp(.60 * anchor_.width() * scale /
                                                std::max(1., face.width()), .28, .76);
            sx = 1 - (1 - start) * motion * motion;
            sy = 1 - .89 * motion;
            const double pull = 4 * motion * (1 - motion);
            shift = (opensAbove() ? -1. : 1.) * 4.5 * pull * pull;
        } else if (anchored) {
            const bool side = origin_.x() == 0 || origin_.x() == 1;
            sx = 1 - (side ? .69 : .36) * left;
            sy = 1 - (side ? .29 : menu_ ? .65 : .33) * left;
        }
        QTransform transform;
        transform.translate(pivot.x(), pivot.y() + shift * scale);
        transform.scale(sx, sy);
        transform.translate(-pivot.x(), -pivot.y());
        return transform;
    }

  protected:
    void draw(QPainter *painter) override {
        if (profiling_ && !clock_.isValid()) {
            clock_.start();
        }
        const qint64 start = profiling_ ? clock_.nsecsElapsed() : 0;
        qint64 source = 0;
        if (menu_ || !local_ || snapshot_.isNull()) {
            // A popup is already interactive while it scales in. Keep live
            // hover/keyboard feedback instead of freezing the first action.
            snapshot_ = sourcePixmap(Qt::LogicalCoordinates, &sourceOffset_);
            source = profiling_ ? clock_.nsecsElapsed() - start : 0;
        }
        const auto &pixmap = snapshot_;
        if (pixmap.isNull()) {
            return;
        }
        const auto size = QSizeF(pixmap.size()) / pixmap.devicePixelRatio();
        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        if (local_) {
            painter->setOpacity(std::clamp(progress_, 0.0, 1.0));
        }
        painter->setWorldTransform(faceTransform(QRectF(sourceOffset_, size)), true);
        painter->drawPixmap(sourceOffset_, pixmap);
        painter->restore();
        if (profiling_) {
            measurements_.append(
                {pixmap.width(), pixmap.height(), start, clock_.nsecsElapsed() - start, source});
        }
    }

  private:
    struct Measurement {
        int width;
        int height;
        qint64 at;
        qint64 paint;
        qint64 source;
    };
    const bool profiling_ = qEnvironmentVariableIsSet("CROPO_QA_PROFILE_ENTRANCE");
    QElapsedTimer clock_;
    QList<Measurement> measurements_;
    QPixmap snapshot_;
    QPoint sourceOffset_;
    QPointF origin_;
    bool menu_, local_, stretch_;
    QRect anchor_;
    double progress_ = 1;
};
} // namespace Appearance::Detail
