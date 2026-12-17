#include "capturestudy.h"
#include "control_lens.h"
#include "../resources/cropo-mark.h"
#include <QApplication>
#include <QMouseEvent>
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
    edge.setColorAt(0,QColor("#171a20"));edge.setColorAt(.32,QColor("#737a83"));
    edge.setColorAt(.56,QColor("#333941"));edge.setColorAt(1,QColor("#090a0c"));
    p.fillPath(back,QColor("#14161a"));
    p.fillPath(sides,edge);
    const double glint=std::clamp(.26+.33*n.x()*sign+.21*n.y()*sign,.11,.72);
    QLinearGradient graphite(-size*.58,-size,size*.58,size);
    graphite.setColorAt(0,QColor("#151719"));
    graphite.setColorAt(glint-.10,QColor("#202328"));
    graphite.setColorAt(glint,QColor("#41464d"));
    graphite.setColorAt(glint+.18,QColor("#111315"));
    graphite.setColorAt(1,QColor("#040507"));
    p.fillPath(front,graphite);
    p.strokePath(front,QPen(QColor(12,15,19,132),.45,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
}
} // namespace

CaptureStudy::CaptureStudy(QWidget *parent) : QWidget(parent) {
    setObjectName("captureHero");
    setFixedSize(W, H);
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
    qApp->installEventFilter(this);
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
        update(QRect(181,70,258,220));
        if (!live) {
            animation_.stop();
        }
    });
}

QRectF CaptureStudy::finder() const {
    const double motion = Appearance::options().motion;
    const QSizeF size(210,172);
    QRectF f(QPointF(), size);
    f.moveCenter({W * .5 + motion * 8 * x_.value, 175 + motion * (5 * y_.value - 4*active_.value + 3*scale_.value)});
    return f;
}

void CaptureStudy::aim(QPointF point, bool inside) {
    const bool hit = inside && QRectF(205, 89, 210, 172).contains(point);
    const auto cursorShape=dragging_?Qt::ClosedHandCursor:hit?Qt::PointingHandCursor:Qt::ArrowCursor;
    if(cursor().shape()!=cursorShape)setCursor(cursorShape);
    if (Appearance::options().reducedMotion) {
        return;
    }
    x_.target = hit ? std::clamp((point.x() - W * .5) / 100., -1., 1.) : 0;
    y_.target = hit ? std::clamp((point.y() - 175) / 82., -1., 1.) : 0;
    active_.target = hit ? 1 : 0;
    scale_.target = pressed_ ? 1 : 0;
    if (!x_.settled() || !y_.settled() || !active_.settled() || !scale_.settled()) {
        animation_.start();
    }
}
bool CaptureStudy::eventFilter(QObject *o, QEvent *e) {
    if (o==this && e->type()==QEvent::UngrabMouse && pressed_) {
        pressed_=dragging_=false;
        momentum_={};
        aim({},false);
        if(isVisible())animation_.start();
    }
    if (isVisible() && e->type() == QEvent::MouseMove) {
        if (auto *w = qobject_cast<QWidget *>(o); w && w->window() == window()) {
            const auto pos = mapFromGlobal(static_cast<QMouseEvent *>(e)->globalPosition());
            if(pressed_ && !about_) rotateTo(pos);
            aim(pos, rect().contains(pos.toPoint()));
        }
    } else if (o == window() &&
               (e->type() == QEvent::Leave || e->type() == QEvent::WindowDeactivate)) {
        if(e->type()==QEvent::WindowDeactivate){
            pressed_=dragging_=false; momentum_={};animation_.start();
        }
        aim({},false);
    }
    return false;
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
    update(QRect(181,70,258,220));
}
void CaptureStudy::hideEvent(QHideEvent *e) {
    animation_.stop();
    dragging_=false;orientation_=QQuaternion();momentum_={};
    dock_ = {};
    sourceKey_ = 0;
    pressed_ = false;
    for (auto *s : {&x_, &y_, &active_, &scale_}) {
        *s = {0, 0, 0};
    }
    QWidget::hideEvent(e);
}
void CaptureStudy::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton) {
        if (QRectF(205, 89, 210, 172).contains(e->position())) {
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
        const bool moved=dragging_ || (e->position()-start_).manhattanLength()>=QApplication::startDragDistance();
        pressed_=dragging_=false;
        if(dragTime_.elapsed()>90)momentum_={};
        aim(e->position(),true);
        animation_.start();
        if(moved) return;
        if (QRectF(205, 89, 210, 172).contains(e->position())) {
            if(!about_)emit activated();
        }
    }
}

void CaptureStudy::setAbout(bool open) {
    about_ = open;
    orientation_=QQuaternion();momentum_={};
    update();
}
void CaptureStudy::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const auto opt = Appearance::options();

    const QRectF dock(28, dockY, W - 56, dockH);
    const QRectF tools(504, 20, 94, 44);
    const auto plate = window()->property("liquidPlate").value<QImage>();
    const auto f = finder();
    if (sourceKey_!=plate.cacheKey()) {
        sourceKey_=plate.cacheKey();
        dock_=Appearance::Detail::lensPatch(plate,dock,dock.height()*.5);
    }
    auto glass = [&](QRectF box, double radius, const QImage &texture, bool focus = false) {
        if (opt.transparency > 0) {
            p.save();p.setPen(Qt::NoPen);
            QPainterPath outside;
            outside.addRect(box.adjusted(-17,-14,17,21));
            outside.addRoundedRect(box,radius,radius);
            p.setClipPath(outside,Qt::IntersectClip);
            // Soft falloff, cut out the whole lens so it never fills with shadow.
            for(int i=14;i>0;--i) {
                p.setBrush(QColor(0,18,44,qRound(4.2*std::exp(-i*i/96.))));
                p.drawRoundedRect(box.adjusted(-i,4-i,i,4+i),radius+i,radius+i);
            }
            p.restore();
        }
        p.save();
        QPainterPath mask;
        mask.addRoundedRect(box, radius, radius);
        p.setClipPath(mask, Qt::IntersectClip);
        if (!texture.isNull()) {
            p.drawImage(box, texture);
        }
        p.fillRect(box, QColor(255, 255, 255, focus ? 38 : 80));
        p.setOpacity(focus ? .56 : .30);
        Appearance::drawGlass(p, box, radius, Appearance::Glass::Clear, 0, {},
                              Appearance::Rim::Window);
        p.restore();
    };
    glass(dock, dock.height() * .5, dock_);
    glass(tools, 22, {});

    p.save();
    p.translate(f.center());
    if (about_) {
        auto font = this->font();
        font.setPixelSize(23);
        font.setWeight(QFont::Bold);
        p.setFont(font);
        p.setPen(QColor(Appearance::Design::ink));
        p.drawText(QRectF(-90, -33, 180, 35), Qt::AlignCenter, "Cropo");
        font.setPixelSize(14);
        font.setWeight(QFont::Medium);
        p.setFont(font);
        p.setPen(QColor(Appearance::Design::secondaryInk));
        p.drawText(QRectF(-90, 4, 180, 28), Qt::AlignCenter,
                   QStringLiteral("版本 %1").arg(QApplication::applicationVersion()));
    } else {
        const auto tilt=QQuaternion::fromEulerAngles(float(-18*opt.motion*y_.value),
                                                      float(24*opt.motion*x_.value),0);
        auto rotation=dragging_ ? orientation_ : tilt*orientation_;
        if(opt.motion<1 && !dragging_)rotation=QQuaternion::slerp(QQuaternion(),rotation,float(opt.motion));
        drawOrbit(p,rotation,opt.motion*(active_.value-scale_.value));
    }
    p.restore();
}
