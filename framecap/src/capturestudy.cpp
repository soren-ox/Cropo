#include "capturestudy.h"
#include "control_lens.h"
#include "pixelblend.h"
#include "../resources/cropo-mark.h"
#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <array>
#include <QThreadPool>
#include <QtConcurrentRun>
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

constexpr QRect logoArea(184, 10, 252, 272);
constexpr QPointF hatOrigin(-68, -143);

// A view pair contains the same geometry and studio lights with the bulbs
// switched off/on. Blend the actual indirect light on the fleece separately
// for each lamp. The wire, fur and brass sockets stay sharp throughout.
struct CrownView {
    QImage dim;
    std::array<QImage, 7> lit;
    std::array<QPointF, 7> centers{};
    explicit CrownView(int index, const QJsonArray &list) {
        const auto base = QString(":/resources/winter/crown-%1-").arg(index+6, 2, 10, QChar('0'));
        dim = QImage(base + "0.png").convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const auto bright = QImage(base + "1.png").convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (int i=0; i<7 && i<list.size(); ++i) {
            auto xy = list[i].toArray();
            if (xy.size()==2) centers[i]={xy[0].toDouble(), xy[1].toDouble()};
            if (bright.isNull()) continue;
            // Bake a soft falloff once per bulb, without a circular cut at
            // the edge of its reflected light on the fleece.
            lit[i]=bright.copy(QRect((centers[i]*3).toPoint()-QPoint(30,30),QSize(60,60)));
            QPainter mask(&lit[i]);
            QRadialGradient falloff(30,30,30);
            falloff.setColorAt(.42,Qt::white);
            falloff.setColorAt(1,Qt::transparent);
            mask.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            mask.fillRect(lit[i].rect(),falloff);
        }
    }
    void shade(QImage &art, double t, const CrownView &other, double phase) const {
        if (dim.isNull() || dim.size()!=other.dim.size()) {
            art = {};
            return;
        }
        if (art.size() != dim.size()) {
            art = QImage(dim.size(), QImage::Format_ARGB32_Premultiplied);
            art.setDevicePixelRatio(3);
        }
        auto *dst = reinterpret_cast<QRgb *>(art.bits());
        if (!dst) return;
        const auto *src = reinterpret_cast<const QRgb *>(dim.constBits());
        const auto count = qsizetype(dim.width()) * dim.height();
        if (phase>0) {
            const unsigned weight=qRound(phase*256);
            const auto *adjacent = reinterpret_cast<const QRgb *>(other.dim.constBits());
            for (qsizetype i = 0; i < count; ++i)
                dst[i] = Optics::mixPixels(src[i], adjacent[i], weight);
        } else {
            std::copy_n(src, count, dst);
        }
        QPainter p(&art);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        constexpr QRgb colours[]={0xff3020,0xffb436,0x00ec94,0xff9830,0x1386ff,0xff193e,0xffc058};
        constexpr double rates[]={1.01, .74, 1.18, .91, .82, 1.08, .69};
        for(int i=0;i<7;i++){
            const auto pos=centers[i]*(1-phase)+other.centers[i]*phase;
            const auto v=2*3.14159265*(t*rates[i]*.69+i*.38197);
            const double u=std::clamp(.5+.55*std::sin(v)+.14*std::sin(v*1.93+i),0.,1.);
            const double power=.045+.955*u*u*(3.-2.*u);
            p.save();
            const QRectF patch(pos.x()-10,pos.y()-10,20,20);
            QRadialGradient glow(pos,12.);
            QColor c=QColor::fromRgb(colours[i]);
            c.setAlphaF(.55*power);
            glow.setColorAt(0,c);
            c.setAlphaF(.24*power);
            glow.setColorAt(.38,c);
            c.setAlpha(0);
            glow.setColorAt(1,c);
            p.setOpacity(.68*power*(1-phase));
            p.drawImage(patch,lit[i]);
            if (phase>0) {
                p.setOpacity(.68*power*phase);
                p.drawImage(patch,other.lit[i]);
            }
            p.setOpacity(1.);
            p.setBrush(glow);
            p.drawEllipse(pos,12.,12.);
            QRadialGradient core(pos,3.15);
            core.setColorAt(0,QColor(255,255,240,qRound(255*power)));
            core.setColorAt(.41,QColor(255,251,215,qRound(211*power)));
            core.setColorAt(1,QColor(255,235,185,0));
            p.setBrush(core);
            p.drawEllipse(pos,3.15,3.15);
            p.restore();
        }
    }
};

// First-time PNG decoding must not compete with every paint during a spin.
// Only the GUI thread accesses the futures. Workers own their images and
// never reference a widget. Limit decoding to two threads, including startup.
class CrownViews {
  public:
    CrownViews() {
        QFile file(":/resources/winter/lamps.json");
        if (file.open(QIODevice::ReadOnly))
            lamps_ = QJsonDocument::fromJson(file.readAll()).object();
        loader_.setMaxThreadCount(2);
        loader_.setExpiryTimeout(1000);
    }
    void prime(bool still) {
        if (still) {
            request(0);
        } else {
            request(4);
            request(5);
        }
    }
    void warm() {
        if (warming_) return;
        warming_ = true;
        // The opening rotation starts between +4 and +5 and sweeps toward 0.
        for (int i : {4, 5, 3, 2, 1, 0, -1, -2, -3, -4, -5, -6, 6})
            request(i);
    }
    bool ready(int index) { return request(index).isFinished(); }
    CrownView get(int index) { return request(index).result(); }

  private:
    QFuture<CrownView> &request(int index) {
        auto &future = views_.at(index + 6);
        if (future.isCanceled()) {
            const auto list = lamps_.value(QString::number(index)).toArray();
            future = QtConcurrent::run(&loader_, [index, list] { return CrownView(index, list); });
        }
        return future;
    }
    QJsonObject lamps_;
    std::array<QFuture<CrownView>, 13> views_;
    bool warming_ = false;
    QThreadPool loader_;
};
CrownViews &crowns() {
    static CrownViews cache;
    return cache;
}

// Seed by index, so redraws and display scale changes never reshuffle the snow.
void snow(QPainter &p, double seconds) {
    p.save();
    for (int i = 1; i <= 45; ++i) {
        const double depth = std::fmod(i * .414214, 1.);
        const double angle = i * 1.83 + seconds * (.5 + depth * .4);
        const double x = 32 + std::fmod(i * 339.65, 552.) + 10 * std::sin(angle);
        const double y = 17 + std::fmod(i * 97.31 + seconds * (12 + depth * 20), 258.);
        // Stay clear of the wordmark, top controls and action dock.
        const double edge = std::clamp((std::abs(x - 321) - 133) / 25., 0., 1.);
        const double start = 17 + 72 * edge;
        const double fade = std::clamp(std::min(y - start, 275 - y) / 32., 0., 1.);
        if (fade == 0) continue;
        const double r = 1 + depth * 1.7;
        p.setOpacity(fade * (.47 + depth * .45));
        if (i % 7 == 0) {
            p.save();
            p.translate(x, y);
            p.rotate(angle * 22);
            p.setPen(QPen(QColor(120, 165, 203, 170), 1.15, Qt::SolidLine, Qt::RoundCap));
            for (int k = 0; k < 6; ++k) {
                p.drawLine(QPointF(), QPointF(0, 3.5 + depth * 2));
                p.drawLine(QPointF(-1.3, 3.2), QPointF(0, 2));
                p.drawLine(QPointF(1.3, 3.2), QPointF(0, 2));
                p.rotate(60);
            }
            p.restore();
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(111, 158, 205, 116));
            p.drawEllipse(QPointF(x, y + .5), r, r);
            p.setBrush(QColor(255, 255, 255, 234));
            p.drawEllipse(QPointF(x, y), r * .78, r * .78);
        }
    }
    p.restore();
}
} // namespace

CaptureStudy::CaptureStudy(QWidget *parent) : QWidget(parent) {
    // Decode only the opening pose while the panel builds its controls.
    // Other views wait until the panel is actually shown.
    crowns().prime(Appearance::options().reducedMotion);
    setObjectName("captureHero");
    setFixedSize(W, H);
    setMouseTracking(true);
    installEventFilter(this);
    if (window() != this) window()->installEventFilter(this);
    // Independent of the high-refresh spring clock. Only rearm from a
    // visible paint, so covered or minimised panels cannot queue frames.
    snowfall_.setParent(this);
    snowfall_.setObjectName("captureSnowfall");
    snowfall_.setSingleShot(true);
    snowfall_.setInterval(40);
    connect(&snowfall_, &QTimer::timeout, this, [this] {
        if (isVisible() && !about_ && window()->isActiveWindow() && !window()->isMinimized()) {
            winterTime_ += Appearance::options().motion * std::min(.1, snowStep_.restart() / 1000.);
            const QRegion field = QRegion(12, 81, W - 24, 201) + QRect(155, 10, 332, 71);
            update(field);
        }
    });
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
    f.moveCenter({W * .5 + motion * 8 * x_.value, 175 + motion * (5 * y_.value - 4*active_.value + 3*scale_.value)});
    return f;
}

bool CaptureStudy::hitsLogo(QPointF point) const {
    if (about_) return false;
    // Include the holes in the mark, but leave the corners around it free
    // for moving the window without accidentally starting a capture.
    const auto delta = point - finder().center();
    if (QPointF::dotProduct(delta, delta) <= 76.*76.) return true;
    if (hat_.isNull()) return false;
    // Keep the transparent area around the crown draggable as window chrome.
    const QPoint px = ((hatPose_.inverted().map(point) - hatOrigin) * hat_.devicePixelRatio()).toPoint();
    return hat_.valid(px) && qAlpha(hat_.pixel(px)) > 96;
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
    y_.target = hit ? std::clamp((point.y() - 175) / 82., -1., 1.) : 0;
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
        if (e->type() == QEvent::WindowActivate) {
            update();
        } else if (e->type() == QEvent::WindowDeactivate) {
            snowfall_.stop();
            snowStep_.invalidate();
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
        crowns().warm();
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
    snowfall_.stop();
    snowStep_.invalidate();
    dragging_=false;orientation_=QQuaternion();momentum_={};
    dock_ = {};
    sourceKey_ = 0;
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
    if (open) {
        snowfall_.stop();
        snowStep_.invalidate();
    }
    orientation_=QQuaternion();momentum_={};
    update();
}

void CaptureStudy::paintLogo(QPainter &p, const QQuaternion &rotation, double lift) {
    const auto dpr = std::max(2., devicePixelRatioF());
    // Reuse the projected contours for the ambient animation. Dragging and
    // spinning still draw directly at the display resolution.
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

    // The hat rests on the highest part of the projected disk. As the mark
    // turns edge-on, the crown settles with it rather than floating above.
    const auto n = rotation.rotatedVector({0, 0, 1});
    const double projected = std::hypot(n.x(), n.z());
    const double scale = 1 + lift * 3. / 69.;
    p.scale(scale, scale);
    p.translate(35 * n.x() * n.y(), 55 * (1 - projected));
    p.rotate(-13 + 9 * n.x() * n.z());
    p.scale(1 - .19 * n.x() * n.x(), 1);
    hatPose_ = p.worldTransform();
    const double yaw=std::clamp(-6.*n.x(),-6.,6.);
    const int lower=int(std::floor(yaw));
    const auto phase=yaw-lower;
    if (yaw!=cachedYaw_ || winterTime_!=cachedWinterTime_) {
        auto &views = crowns();
        if (!hat_.isNull() && (!views.ready(lower) || (phase > 0 && !views.ready(lower + 1)))) {
            // Keep the previous view attached to the rotating mark while
            // workers finish decoding the next pair. Retry on the next tick.
            animation_.start();
        } else {
            cachedYaw_=yaw;
            cachedWinterTime_=winterTime_;
            const auto base = views.get(lower);
            if (phase > 0) base.shade(hat_, winterTime_, views.get(lower + 1), phase);
            else base.shade(hat_, winterTime_, base, 0);
        }
    }
    p.save();
    p.scale(1.,.27);
    QRadialGradient contact(0,-185,52);
    contact.setColorAt(0,QColor(10,13,26,83));
    contact.setColorAt(1,QColor(10,13,26,0));
    p.setPen(Qt::NoPen);
    p.setBrush(contact);
    p.drawEllipse(QPointF(0,-185),52.,52.);
    p.restore();
    p.drawImage(hatOrigin, hat_);
}

void CaptureStudy::paintEvent(QPaintEvent *event) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const auto opt = Appearance::options();

    const QRectF dock(28, dockY, W - 56, dockH);
    const QRectF tools(504, 20, 94, 44);
    auto glass = [&](QRectF box, double radius, const QImage &texture, bool focus = false) {
        // The broadest shadow extends 14 px and is shifted 4 px down.
        // Keep the snow and spin damage above it, so neither repaints the dock.
        if (!event->region().intersects(box.adjusted(-14, -10, 14, 18).toAlignedRect())) return;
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
        if (!event->region().intersects(box.toAlignedRect())) return;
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
    if (event->region().intersects(dock.toAlignedRect())) {
        const auto plate = window()->property("liquidPlate").value<QImage>();
        if (sourceKey_ != plate.cacheKey()) {
            sourceKey_ = plate.cacheKey();
            dock_ = Appearance::Detail::lensPatch(plate, dock, dock.height() * .5);
        }
    }
    glass(dock, dock.height() * .5, dock_);
    glass(tools, 22, {});

    if (!about_ && !opt.highContrast && event->rect().top() < 282) snow(p, winterTime_);
    if (!about_ && !opt.highContrast && !opt.reducedMotion && isVisible() &&
        window()->isActiveWindow() && !window()->isMinimized()) {
        if (!snowfall_.isActive()) {
            if (!snowStep_.isValid()) snowStep_.start();
            snowfall_.start();
        }
    } else {
        snowfall_.stop();
        snowStep_.invalidate();
    }

    if (!event->region().intersects(logoArea)) return;
    p.save();
    p.translate(finder().center());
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
        paintLogo(p,rotation,opt.motion*(active_.value-scale_.value));
    }
    p.restore();
}
