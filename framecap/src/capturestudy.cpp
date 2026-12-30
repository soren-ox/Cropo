#include "capturestudy.h"
#include "appearance_shadow.h"
#include "control_lens.h"
#include "launchertabs.h"
#include "../resources/cropo-mark.h"
#include <QApplication>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWindow>
#include <algorithm>
#include <cmath>

namespace {
// Extrude the ten contours into a single solid with nine openings. Project
// the two parallel faces and join their matching edges in camera space.
void drawOrbit(QPainter &p, const QQuaternion &pose, double lift) {
    const auto n=pose.rotatedVector({0,0,1});
    const auto x=pose.rotatedVector({1,0,0}), y=pose.rotatedVector({0,1,0});
    const double size=69.+3.*lift;
    const double sign=n.z()>=0?1:-1;
    const double depth=5.3;
    const double camera=590.;
    auto project=[&](double u,double v,double z){
        QVector3D pt=x*float(u)+y*float(v)+n*float(z);
        double scale=camera/(camera-pt.z());
        return QPointF(pt.x()*scale,pt.y()*scale);
    };
    QPainterPath front,back,sides;
    sides.setFillRule(Qt::WindingFill);
    QPointF a,b;
    const auto &contours=cropoMark();
    for(int i=0;i<contours.elementCount();++i){
        const auto e=contours.elementAt(i);
        const auto u=(e.x-512)*size/413.,v=(e.y-512)*size/413.;
        auto c=project(u,v,depth*sign), d=project(u,v,-depth*sign);
        if(e.isMoveTo()){
            front.moveTo(c);back.moveTo(d);
        } else {
            front.lineTo(c);back.lineTo(d);
            // Keep all wall quads wound consistently where they overlap.
            auto edge=c-a, dz=b-a;
            sides.moveTo(a);
            if(edge.x()*dz.y()-edge.y()*dz.x()>0){
                sides.lineTo(c);sides.lineTo(d);sides.lineTo(b);
            } else {
                sides.lineTo(b);sides.lineTo(d);sides.lineTo(c);
            }
            sides.closeSubpath();
        }
        a=c;b=d;
    }
    p.save();p.setPen(Qt::NoPen);
    p.translate(0,83.+lift*4);p.scale(1.,.145);
    QRadialGradient shadow(QPointF(0,0),64.);
    shadow.setColorAt(0,QColor(8,19,34,35));shadow.setColorAt(1,QColor(8,19,34,0));
    p.setBrush(shadow);p.drawEllipse(QPointF(),64.,64.);
    p.restore();
    QLinearGradient edge(0,-size,0,size);
    edge.setColorAt(0,QColor("#171a20"));edge.setColorAt(.32,QColor("#bac4d1"));
    edge.setColorAt(.56,QColor("#333941"));edge.setColorAt(1,QColor("#090a0c"));
    p.fillPath(back,QColor("#14161a"));
    p.fillPath(sides,edge);
    const double glint=std::clamp(.26+.33*n.x()*sign+.21*n.y()*sign,.11,.72);
    QLinearGradient graphite(-size*.58,-size,size*.58,size);
    graphite.setColorAt(0,QColor("#151719"));
    graphite.setColorAt(glint-.10,QColor("#202328"));
    graphite.setColorAt(glint,QColor("#5d646f"));
    graphite.setColorAt(glint+.18,QColor("#111315"));
    graphite.setColorAt(1,QColor("#040507"));
    p.fillPath(front,graphite);
    p.strokePath(front,QPen(QColor(176,193,214,95),.72,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
}

constexpr QRect logoArea(198, 58, 224, 210);
constexpr double logoY = 162.;
} // namespace

CaptureStudy::CaptureStudy(QWidget *parent) : QWidget(parent) {
    tabs_ = new LauncherTabs(this);
    setObjectName("captureHero");
    setFixedSize(W, H);
    setMouseTracking(true);
    installEventFilter(this);
    if (window() != this) window()->installEventFilter(this);
    animation_.setStep([this](double dt) {
        bool live = false;
        for (auto *s : {&x_, &y_, &active_, &scale_}) {
            s->advance(dt, s == &scale_ ? Appearance::Motion::press : Appearance::Motion::hover);
            if (s->settled() || Appearance::options().reducedMotion) {
                s->value = s->target;
                s->velocity = 0;
            } else {
                live = true;
            }
        }
        if(!pressed_ && !about_) {
            if(Appearance::options().reducedMotion) {
                orientation_=QQuaternion();momentum_={};
            } else if(momentum_.length()>18){
                orientation_=(QQuaternion::fromAxisAndAngle(momentum_.normalized(),
                              float(momentum_.length()*dt))*orientation_).normalized();
                momentum_*=float(std::exp(-4.3*dt)); live=true;
            } else if(std::abs(orientation_.scalar())<.999995){
                orientation_=QQuaternion::slerp(orientation_,QQuaternion(),float(1-std::exp(-5.7*dt)));
                live=true;
            } else orientation_=QQuaternion();
        }
        update(logoArea);
        if (!live) {
            animation_.stop();
        }
    });
}

QRectF CaptureStudy::finder() const {
    const double motion = Appearance::options().motion;
    const QSizeF size(210,172);
    QRectF f(QPointF(), size);
    f.moveCenter({W * .5 + motion * 8 * x_.value, logoY + motion * (5 * y_.value - 4*active_.value + 3*scale_.value)});
    return f;
}

bool CaptureStudy::hitsLogo(QPointF point) const {
    if (about_) return false;
    // Include the holes in the mark, but leave the corners around it free
    // for moving the window without accidentally starting a capture.
    const auto delta = point - finder().center();
    return QPointF::dotProduct(delta, delta) <= 76.*76.;
}
void CaptureStudy::aim(QPointF point, bool inside) {
    // Keep the pressed cursor stable as the rotating silhouette moves under it.
    const bool hit = pressed_ || (inside && hitsLogo(point));
    const auto cursorShape=dragging_?Qt::ClosedHandCursor:hit?Qt::PointingHandCursor:Qt::ArrowCursor;
    if(cursor().shape()!=cursorShape)setCursor(cursorShape);
    if (Appearance::options().reducedMotion) {
        return;
    }
    x_.target = hit ? std::clamp((point.x() - W * .5) / 100., -1., 1.) : 0;
    y_.target = hit ? std::clamp((point.y() - logoY) / 82., -1., 1.) : 0;
    active_.target = hit ? 1 : 0;
    scale_.target = pressed_ ? 1 : 0;
    if (!x_.settled() || !y_.settled() || !active_.settled() || !scale_.settled()) {
        animation_.start();
    }
}
void CaptureStudy::cancelGesture() {
    pressed_ = dragging_ = false;
    momentum_ = {};
    aim({}, false);
    if (isVisible()) animation_.start();
}
bool CaptureStudy::eventFilter(QObject *o, QEvent *e) {
    if (o == this && e->type() == QEvent::Leave && !pressed_) aim({}, false);
    if (o == this && pressed_ && (e->type() == QEvent::UngrabMouse ||
                                 (e->type() == QEvent::EnabledChange && !isEnabled()))) {
        cancelGesture();
    }
    if (o == window() && isVisible()) {
        if (e->type() == QEvent::WindowDeactivate) {
            cancelGesture();
        } else if (e->type() == QEvent::Leave && !pressed_) {
            aim({}, false);
        }
    }
    return false;
}
void CaptureStudy::mouseMoveEvent(QMouseEvent *e) {
    if (pressed_ && !(e->buttons() & Qt::LeftButton)) {
        // Restore the actual hover in one cursor update, without flashing an arrow.
        pressed_ = dragging_ = false;
        momentum_ = {};
        animation_.start();
    }
    if (pressed_) rotateTo(e->position());
    aim(e->position(), rect().contains(e->position().toPoint()));
}
void CaptureStudy::showEvent(QShowEvent *e) {
    QWidget::showEvent(e);
    if(!Appearance::options().reducedMotion&&!about_){
        orientation_=QQuaternion::fromEulerAngles(-12.f,-58.f,-17.f);
        momentum_=QVector3D(50,282,75);
        animation_.start();
    }
}
void CaptureStudy::rotateTo(QPointF pos) {
    if(!dragging_ && (pos-start_).manhattanLength()<QApplication::startDragDistance())return;
    dragging_=true;
    const auto delta=pos-last_;
    last_=pos;
    const double distance=std::hypot(delta.x(),delta.y());
    if(distance<.01)return;
    const double seconds=std::clamp(dragTime_.restart()/1000.,.008,.06);
    const QVector3D axis=QVector3D(float(delta.y()),float(-delta.x()),0).normalized();
    const auto angle=float(distance*.92);
    orientation_=(QQuaternion::fromAxisAndAngle(axis,angle)*orientation_).normalized();
    momentum_=momentum_*.25f+axis*float(std::min(620.,angle/seconds)*.75);
    // Keep every motion delta, but project the contours only at display cadence.
    animation_.start();
}
void CaptureStudy::hideEvent(QHideEvent *e) {
    animation_.stop();
    toolsKey_ = 0;
    toolsPatch_ = {};
    dragging_=false;orientation_=QQuaternion();momentum_={};
    pressed_ = false;
    unsetCursor();
    for (auto *s : {&x_, &y_, &active_, &scale_}) {
        *s = {0, 0, 0};
    }
    QWidget::hideEvent(e);
}
void CaptureStudy::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton) {
        if (hitsLogo(e->position())) {
            pressed_ = true;
            dragging_=false;
            momentum_={};
            start_=last_=e->position();
            dragTime_.start();
            aim(e->position(), true);
        } else if (window()->windowHandle()) {
            window()->windowHandle()->startSystemMove();
        }
    }
}
void CaptureStudy::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && pressed_) {
        rotateTo(e->position());
        const bool moved=dragging_ || (e->position()-start_).manhattanLength()>=QApplication::startDragDistance();
        pressed_=dragging_=false;
        if(dragTime_.elapsed()>90)momentum_={};
        aim(e->position(),true);
        animation_.start();
        if(moved) return;
        if (hitsLogo(e->position())) {
            if(!about_)emit activated();
        }
    }
}

void CaptureStudy::setAbout(bool open) {
    if (about_ == open) return;
    about_ = open;
    cancelGesture();
    orientation_=QQuaternion();momentum_={};
    update();
}

void CaptureStudy::paintLogo(QPainter &p, const QQuaternion &rotation, double lift) {
    const auto dpr = std::max(2., devicePixelRatioF());
    // Reuse the stationary projection while the live backdrop changes.
    if (dragging_ || animation_.isActive()) {
        drawOrbit(p, rotation, lift);
    } else {
        if (orbit_.isNull() || orbit_.devicePixelRatio() != dpr ||
            cachedRotation_ != rotation || cachedLift_ != lift) {
            cachedRotation_ = rotation;
            cachedLift_ = lift;
            orbit_ = QImage(QSize(200, 200) * dpr, QImage::Format_ARGB32_Premultiplied);
            orbit_.setDevicePixelRatio(dpr);
            orbit_.fill(Qt::transparent);
            QPainter ink(&orbit_);
            ink.setRenderHint(QPainter::Antialiasing);
            ink.translate(100, 100);
            drawOrbit(ink, rotation, lift);
        }
        p.drawImage(QPointF(-100, -100), orbit_);
    }
}
void CaptureStudy::paintEvent(QPaintEvent *event) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const auto opt = Appearance::options();

    const bool dark = window()->property("smokedGlass").toBool();
    constexpr QRect tools(460, 20, 138, 44);
    constexpr int pad = Appearance::Detail::pillPadding;
    if (event->region().intersects(tools.adjusted(-pad, -pad, pad, pad))) {
        p.save();
        QPainterPath capsule;
        capsule.addRoundedRect(tools, 22, 22);
        if (opt.transparency > 0) {
            Appearance::Detail::drawPillShadow(p, tools, dark);
            const auto plate = window()->property("liquidPlate").value<QImage>();
            if (toolsKey_ != plate.cacheKey()) {
                toolsKey_ = plate.cacheKey();
                toolsPatch_ = Appearance::Detail::lensPatch(plate, tools, 22);
            }
            if (!toolsPatch_.isNull()) {
                p.save();
                p.setClipPath(capsule);
                p.drawImage(tools, toolsPatch_);
                p.restore();
            }
        }
        auto wash = dark ? QColor(24, 25, 29) : QColor(Qt::white);
        wash.setAlpha(255 - qRound((dark ? 109 : 77) * opt.transparency));
        p.fillPath(capsule, wash);
        p.restore();
    }
    if (!event->region().intersects(logoArea)) return;
    p.save();
    p.translate(finder().center());
    if (about_) {
        auto font = this->font();
        font.setPixelSize(23);
        font.setWeight(QFont::Bold);
        p.setFont(font);
        p.setPen(QColor(dark ? "#f5f5f7" : Appearance::Design::ink));
        p.drawText(QRectF(-90, -33, 180, 35), Qt::AlignCenter, "Cropo");
        font.setPixelSize(14);
        font.setWeight(QFont::Medium);
        p.setFont(font);
        p.setPen(QColor(dark ? "#d6d6db" : Appearance::Design::secondaryInk));
        p.drawText(QRectF(-90, 4, 180, 28), Qt::AlignCenter,
                   QStringLiteral("版本 %1").arg(QApplication::applicationVersion()));
    } else {
        const auto tilt=QQuaternion::fromEulerAngles(float(-18*opt.motion*y_.value),
                                                      float(24*opt.motion*x_.value),0);
        auto rotation=dragging_ ? orientation_ : tilt*orientation_;
        if(opt.motion<1 && !dragging_)rotation=QQuaternion::slerp(QQuaternion(),rotation,float(opt.motion));
        paintLogo(p,rotation,opt.motion*(active_.value-scale_.value));
    }
    p.restore();
}
