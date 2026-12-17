#pragma once

#include "appearance.h"
#include <QGraphicsEffect>
#include <QPainter>
#include <algorithm>
#include <cstdio>

namespace Appearance::Detail {
void registerSurface(QWidget *widget);
void nativeBackdrop(QWidget *widget);
void preparePatch(QWidget *widget);
void releasePatch(QWidget *widget);
void drawSurface(QPainter &p, QWidget *widget, bool maskedFace = false);
void paintSurface(QWidget *widget);
void installHintFilter();
// Composite-only entrance: the HWND, layout and hit rectangles never move.
// The effect is removed at rest so settled surfaces keep their normal paint path.
class EntranceEffect : public QGraphicsEffect {
  public:
    explicit EntranceEffect(QWidget *surface, QPointF origin = {0.5, 0.5})
        : QGraphicsEffect(surface), origin_(origin), menu_(qobject_cast<QMenu *>(surface)),
          local_(!surface->isWindow()),stretch_(surface->objectName()=="comboOptions"),
          anchored_(surface->property("growthSource").toRect().isValid()) {}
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
        const QPointF pivot =
            sourceOffset_ + QPointF(size.width() * origin_.x(), size.height() * origin_.y());
        const double left = 1 - progress_;
        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        if (local_) {
            painter->setOpacity(std::clamp(progress_, 0.0, 1.0));
        }
        const double motion=std::clamp(left,0.,1.);
        const double shift=menu_||anchored_ ? motion*(.5-origin_.y())*-22. : 5*motion;
        painter->translate(pivot + QPointF(0,shift));
        double sx=1-.065*left,sy=sx;
        if(menu_||anchored_) {
            const bool side=origin_.x()==0 || origin_.x()==1;
            sx=1-(side?.69:stretch_?.25:.36)*left;
            sy=1-(side?.29:stretch_?.84:menu_?.65:.33)*left;
        }
        painter->scale(sx,sy);
        painter->translate(-pivot);
        if(stretch_ && motion>.025) {
            // Stretch the neck nearest the selector. All bands use common
            // device-pixel boundaries and converge to the unwarped menu.
            const int rows=std::max(1,int(size.height()/3));
            for(int i=0;i<rows;++i){
                double t=(i+.5)/rows;
                if(origin_.y()>.5)t=1-t;
                double inset=size.width()*.19*motion*std::exp(-t*7.);
                int a=pixmap.height()*i/rows,b=pixmap.height()*(i+1)/rows;
                double y=size.height()*i/rows;
                painter->drawPixmap(QRectF(sourceOffset_.x()+inset,sourceOffset_.y()+y,
                        size.width()-2*inset,size.height()/rows+.34),pixmap,
                        QRectF(0,a,pixmap.width(),b-a));
            }
        } else painter->drawPixmap(sourceOffset_,pixmap);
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
    bool menu_, local_, stretch_, anchored_;
    double progress_ = 1;
};
} // namespace Appearance::Detail
