#include "scanwave.h"
#include "appearance.h"
#include "editor.h"
#include "pixelblend.h"
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {
bool enabledMotion() {
    auto opt = Appearance::options();
    return opt.motion > 0 && !opt.reducedMotion && !opt.highContrast;
}
float smooth(float x) {
    x=std::clamp(x,0.f,1.f);
    return x*x*(3-2*x);
}
double farCorner(QPointF at, const QRectF &r) {
    return std::hypot(std::max(std::abs(r.left()-at.x()),std::abs(r.right()-at.x())),
                      std::max(std::abs(r.top()-at.y()),std::abs(r.bottom()-at.y())));
}
}

ScanWave::ScanWave(QWidget *host) : QWidget(host) {
    setObjectName("ocrScanLight");
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    hide();
    host->installEventFilter(this);
    timer_.setInterval(16);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_,&QTimer::timeout,this,&ScanWave::advance);
}

ScanWave *ScanWave::reveal(QWidget *host, const QImage &frozen, QPointF origin, double radius, double band) {
    if (!host || frozen.isNull() || host->size().isEmpty() || !enabledMotion()) return nullptr;
    auto *view=new ScanWave(host);
    view->mode_=Entrance;
    view->setObjectName("captureReveal");
    view->setGeometry(host->rect());
    view->origin_=origin;
    view->band_=band;
    view->end_=std::max(radius,farCorner(origin,QRectF(host->rect())));
    view->source(frozen,host->rect());
    view->clock_.start();
    view->show();
    view->raise();
    return view;
}
void ScanWave::source(const QImage &image,QRectF area) {
    frameElapsed_ = -1;
    area_=area;
    initial_=image;
    if (area.isEmpty() || image.isNull()) return;
    // Bound the cost on 4K/8K desktops. Only the moving refractive band uses
    // these smaller buffers. The rest is drawn from full-resolution pixels.
    const auto span=std::max(area.width(),area.height());
    const auto scale=std::min(1.5,1040./span);
    const auto size=(area.size()*scale).toSize().expandedTo({1,1});
    sharp_=image.scaled(size,Qt::IgnoreAspectRatio,Qt::FastTransformation)
                .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int reduction=std::clamp(std::max(size.width(),size.height())/55,3,18);
    soft_=sharp_.scaled((size/reduction).expandedTo({1,1}),Qt::IgnoreAspectRatio,
                        Qt::SmoothTransformation).scaled(size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    wave_=QImage(size,QImage::Format_ARGB32_Premultiplied);
}
bool ScanWave::eventFilter(QObject *obj,QEvent *event) {
    if (obj==parentWidget() && event->type()==QEvent::Resize && !isHidden()) {
        if (mode_==Entrance) { hide(); deleteLater(); }
        else if (mode_==Waiting) setRunning(true);
        else setRunning(false);
    }
    return false;
}
void ScanWave::setRunning(bool on) {
    if (!on || !enabledMotion()) {
        hide();
        timer_.stop();
        initial_={}; sharp_={}; soft_={}; wave_={};
        return;
    }
    mode_=Waiting;
    setGeometry(parentWidget()->rect());
    if (auto *canvas=qobject_cast<AnnotationCanvas*>(parentWidget());canvas && canvas->document()) {
        source(canvas->document()->render(),canvas->imageRect());
    } else if (auto *preview=qobject_cast<QLabel*>(parentWidget())) {
        const auto pixmap=preview->pixmap();
        QRectF bounds(QPointF(),pixmap.deviceIndependentSize());
        bounds.moveCenter(QRectF(rect()).center());
        source(pixmap.toImage(),bounds);
    } else return;
    if (initial_.isNull() || area_.isEmpty()) return;
    origin_=area_.topLeft()+QPointF(.61*area_.width(),.665*area_.height());
    end_=farCorner(origin_,area_);
    clock_.start();
    show();
    raise();
    update();
}
void ScanWave::complete() {
    if (!enabledMotion() || initial_.isNull() || isHidden()) {
        setRunning(false);
        return;
    }
    mode_=Resolve;
    frameElapsed_ = -1;
    clock_.restart();
    update();
}
double ScanWave::duration() const {
    return mode_==Entrance ? 624. : 470.;
}
void ScanWave::showEvent(QShowEvent *) {
    frameElapsed_ = -1;
    if (clock_.isValid()) timer_.start();
}
void ScanWave::hideEvent(QHideEvent *) { timer_.stop(); }
void ScanWave::advance() {
    if (!enabledMotion() || (mode_!=Waiting && clock_.elapsed()>=duration())) {
        setRunning(false);
        if (mode_==Entrance) deleteLater();
    } else {
        frameElapsed_ = -1;
        update();
    }
}
void ScanWave::paintEvent(QPaintEvent *) {
    if (wave_.isNull() || soft_.isNull() || sharp_.isNull() || area_.isEmpty() || end_<=0) return;
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
    p.setClipRect(area_);
    const bool opening=mode_!=Waiting;
    // The loupe can invalidate small regions several times between clock ticks.
    // Reuse the same wave and phase for all those paints to avoid visible seams.
    const bool newFrame = frameElapsed_ < 0;
    if (newFrame) frameElapsed_ = clock_.elapsed();
    const double elapsed = frameElapsed_;
    const double u=opening ? std::clamp(elapsed/duration(),0.,1.) : std::fmod(elapsed/1550.,1.);
    const double shortSide=std::min(area_.width(),area_.height());
    const double band=band_>0 ? band_ : std::clamp(shortSide*(opening?.37:.27),28.,360.);
    const double reach=end_+band;
    const double radius=opening ? reach*(u+.14*u*(1-u)) : (reach+band)*u-band;
    const double motion=std::clamp(double(Appearance::options().motion),0.,1.);
    // A shrinking portion of the old image remains outside the wave, exposing
    // the translated document (or capture UI) only as the ring passes over it.
    if (opening && radius < end_) {
        QPainterPath outer;
        outer.addRect(area_);
        outer.addEllipse(origin_,radius,radius);
        p.save();
        p.setClipPath(outer,Qt::IntersectClip);
        p.drawImage(area_,initial_,QRectF(initial_.rect()));
        p.restore();
    }
    if (newFrame) renderBand(opening, u, band, radius, motion);
    p.drawImage(area_,wave_);
    if(opening) {
        // Fine motes in the wake, seeded by index so pauses never introduce flicker.
        p.setPen(Qt::NoPen);
        for(int i=0;i<122;++i) {
            const double angle=i*2.39996323;
            const double k=std::fmod(i*.41421356+.03,1.);
            const double r=radius*(.22+.64*std::sqrt(k));
            p.setBrush(QColor(40,66,137,int(102*motion*(1-u)*(1-u)*(.35+.65*k))));
            const double dot=std::clamp(shortSide/1200.,.38,.93)*(.65+k);
            p.drawEllipse(origin_+QPointF(r*std::cos(angle),r*std::sin(angle)),dot,dot);
        }
    }
}
void ScanWave::renderBand(bool opening, double u, double band, double radius, double motion) {
    const int w=wave_.width(), h=wave_.height();
    const float sx=area_.width()/w, sy=area_.height()/h;
    const float ox=origin_.x()-area_.left(), oy=origin_.y()-area_.top();
    const float crest=radius, spread=band;
    const float strength=motion*(opening?smooth(float(u*3.8)):1.f);
    const float near=std::max(0.f,crest-spread), far=crest+spread;
    const auto *sharp=reinterpret_cast<const QRgb *>(sharp_.constBits());
    const auto *soft=reinterpret_cast<const QRgb *>(soft_.constBits());
    const auto sharpStride=sharp_.bytesPerLine()/sizeof(QRgb);
    const auto softStride=soft_.bytesPerLine()/sizeof(QRgb);
    // Warp along the normal of the wave. Its curved shoulder first compresses
    // the sampled letters, then pulls them back as it travels past.
    for(int y=0;y<h;++y){
        auto *dst=reinterpret_cast<QRgb*>(wave_.scanLine(y));
        const float dy=(y+.5f)*sy-oy;
        if (std::abs(dy)>=far) {std::fill_n(dst,w,0);continue;}
        for(int x=0;x<w;++x){
            const float dx=(x+.5f)*sx-ox;
            const float d2=dx*dx+dy*dy;
            if(d2>=far*far || d2<=near*near){dst[x]=0;continue;}
            const float d=std::sqrt(d2);
            const float t=(d-crest)/spread;
            const float q=1.f-t*t;
            const float mask=q*q*q;
            const float z=1.f/std::max(1.f,d);
            // Bend a single copy of the ink. Start bending only after the
            // unwarped image is covered, or high contrast text gets a ghost.
            const float coverage=smooth(mask*6.f);
            const float bend=std::max(0.f,1.f-1.55f*t*t);
            const float offset=spread*(opening?.39f:.28f)*bend*bend*bend*t*strength*z;
            const float fx=std::clamp(x+dx*offset/sx,0.f,float(w-1));
            const float fy=std::clamp(y+dy*offset/sy,0.f,float(h-1));
            const int px=int(fx), py=int(fy), next=std::min(px+1,w-1);
            const auto *top=sharp+py*sharpStride;
            const auto *bottom=sharp+std::min(py+1,h-1)*sharpStride;
            const auto wx=unsigned((fx-px)*256);
            const auto a=Optics::mixPixels(Optics::mixPixels(top[px],top[next],wx),
                                          Optics::mixPixels(bottom[px],bottom[next],wx),
                                          unsigned((fy-py)*256));
            const auto b=soft[py*softStride+px];
            const float blur=(opening?.96f:.37f)*strength*mask;
            const float tint=(opening?.325f:.13f)*strength*mask;
            const float violet=std::clamp(.46f+.49f*dx*z+.21f*dy*z,0.f,1.f);
            // Keep the boundary between the two full-resolution images
            // covered even when the user turns the motion slider way down.
            const float opacity=coverage*(opening?1.f:std::min(1.f,strength*4));
            const float wa=opacity*(1-blur)*(1-tint), wb=opacity*blur*(1-tint);
            const float wc=tint*opacity;
            dst[x]=qRgba(int(qRed(a)*wa+qRed(b)*wb+(45+116*violet)*wc),
                         int(qGreen(a)*wa+qGreen(b)*wb+(188-59*violet)*wc),
                         int(qBlue(a)*wa+qBlue(b)*wb+255*wc),
                         int(qAlpha(a)*wa+qAlpha(b)*wb+255*wc));
        }
    }
}
