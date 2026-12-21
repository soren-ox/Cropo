#include "appearance_internal.h"
#include "optics.h"
#include <QMouseEvent>
#include <QCache>
#include <QOperatingSystemVersion>
#include <QPointer>
#include <QFutureWatcher>
#include <QThreadPool>
#include <QtConcurrentRun>
#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QWindow>
#include <algorithm>
#include <memory>
#include <cmath>
#include <windows.h>
#include <dwmapi.h>

namespace {
// Read only the rectangle behind our own card. For an already visible
// window, exclude it just for the synchronous GDI copy. Keep pre-existing
// display affinity (e.g. recording controls) untouched.
struct Region {
    HWND id;
    QPoint origin;
    QSize pixels;
    double scale;
    bool floating;
};
Region describe(QWidget *w) {
    const QRect placement = w->geometry();
    auto *screen = QGuiApplication::screenAt(placement.center());
    if (!screen) screen = w->screen();
    const auto anchor = screen ? screen->geometry().topLeft() : QPoint();
    const double dpr = w->devicePixelRatioF();
    return {reinterpret_cast<HWND>(w->internalWinId()), anchor + (placement.topLeft() - anchor)*dpr,
            w->size()*dpr, dpr, w->objectName() != "alpinePanel"};
}

QImage backdropPatch(const Region &region, bool live) {
    const HWND h = region.id;
    DWORD pid = 0;
    if (!h || !GetWindowThreadProcessId(h, &pid) || pid != GetCurrentProcessId()) return {};
    if (live != bool(IsWindowVisible(h))) {
        return {};
    }
    if (live) {
        if (IsIconic(h) || QOperatingSystemVersion::current().microVersion() < 19041) {
            return {};
        }
        RECT box{};
        if (!GetWindowRect(h, &box)) {
            return {};
        }
        // Don't reflect a popup or another foreground app into the card.
        for (HWND above = GetWindow(h, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
            if (!IsWindowVisible(above) || IsIconic(above)) {
                continue;
            }
            RECT r{}, intersection{};
            if (!GetWindowRect(above, &r) || !IntersectRect(&intersection, &r, &box)) {
                continue;
            }
            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) &&
                cloaked) {
                continue;
            }
            if (GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TRANSPARENT) {
                continue;
            }
            return {};
        }
    }
    POINT pos{region.origin.x(), region.origin.y()};
    const int width=region.pixels.width(), height=region.pixels.height();
    if (live) {
        RECT actual{};
        if (!GetWindowRect(h,&actual) || std::abs(actual.right-actual.left-width)>1 ||
            std::abs(actual.bottom-actual.top-height)>1) return {};
        pos={actual.left,actual.top};
    }
    if (width < 2 || height < 2 || qint64(width) * height > 2900000) {
        return {};
    }
    HDC desktopDC = GetDC(nullptr);
    if (!desktopDC) {
        return {};
    }
    HDC dc = CreateCompatibleDC(desktopDC);
    BITMAPINFO info{};
    auto &header = info.bmiHeader;
    header.biSize = sizeof(header);
    header.biWidth = width;
    header.biHeight = -height;
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP dib = CreateDIBSection(desktopDC, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    QImage img;
    if (dc && dib && bits) {
        auto old = SelectObject(dc, dib);
        if (old && old != HGDI_ERROR) {
            DWORD prior = 0;
            constexpr DWORD exclude = 0x11;
            bool scoped = live && GetWindowDisplayAffinity(h, &prior) && prior == WDA_NONE &&
                          SetWindowDisplayAffinity(h, exclude);
            // DWM already composes the desktop. CAPTUREBLT can flash the
            // hardware pointer on repeated reads. Leave actual captures alone.
            bool copied = (!live || scoped) && BitBlt(dc, 0, 0, width, height, desktopDC, pos.x,
                                                      pos.y, SRCCOPY);
            if (scoped) {
                if (!SetWindowDisplayAffinity(h, prior)) {
                    SetWindowDisplayAffinity(h, WDA_NONE);
                    copied = false;
                }
            }
            if (copied) {
                GdiFlush();
                img = QImage(static_cast<const uchar *>(bits), width, height, QImage::Format_RGB32)
                          .copy();
            }
        }
        if (old && old != HGDI_ERROR) {
            SelectObject(dc, old);
        }
    }
    if (dib) {
        DeleteObject(dib);
    }
    if (dc) {
        DeleteDC(dc);
    }
    ReleaseDC(nullptr, desktopDC);
    return img;
}

// Only material pixels enter the lens. Text, artwork and focus rings
// are drawn after this pass, in the widget's own coordinate space.
QImage cardFace(const QImage &refracted, QSize pixels, double scale, double transparency,
                bool window, bool floating = false) {
    QImage plate(pixels, QImage::Format_ARGB32_Premultiplied);
    if (plate.isNull()) {
        return {};
    }
    plate.fill(Qt::transparent);
    const QRectF bounds(plate.rect());
    const double r =
        std::min({Appearance::radius * scale, bounds.width() / 2., bounds.height() / 2.});
    QPainter paint(&plate);
    paint.setRenderHint(QPainter::Antialiasing);
    paint.setPen(Qt::NoPen);
    // Never overpaint the whole HWND with an almost opaque copy of an old frame.
    // Direct transmission follows the compositor even between background samples.
    const double transmission = (window ? (floating ? .40 : .37) : .15) * transparency;
    if (transparency > 0 && !refracted.isNull()) {
        paint.setRenderHint(QPainter::SmoothPixmapTransform);
        paint.setOpacity(window ? (floating ? .90 : .82) : 1.);
        paint.drawImage(bounds, refracted);
        paint.setOpacity(1);
        paint.fillRect(bounds, QColor(255,255,255,qRound(255*(1-transmission))));
    } else {
        // Without a filtered backdrop keep foreground text legible, especially
        // in floating menus. Full glass replaces this temporary tint on publish.
        const int transmission=window ? (floating ? 50 : 91) : 12;
        paint.fillRect(bounds, QColor(252,252,253,255-qRound(transmission*transparency)));
    }
    if (window && transparency>0) {
        QLinearGradient light(0,0,pixels.width()*.32,pixels.height());
        light.setColorAt(0,QColor(255,255,255,36));
        light.setColorAt(.55,QColor(255,255,255,0));
        light.setColorAt(1,QColor(56,96,170,9));
        paint.setOpacity(transparency);
        paint.fillRect(bounds,light);
        if(floating){
            // 0.3 logical pixels at 8% coverage, dark neutral, never a white frame.
            paint.setPen(QPen(QColor(20,30,48,20),.30*scale));
            paint.setBrush(Qt::NoBrush);
            paint.drawRoundedRect(bounds.adjusted(.15*scale,.15*scale,-.15*scale,-.15*scale),r,r);
        }
        paint.setOpacity(1);
    }
    // Cache the device-pixel mask. Only the four corners require compositing.
    static thread_local QCache<QString,QImage> masks(16384);
    const QString key=QStringLiteral("%1x%2@%3").arg(pixels.width()).arg(pixels.height()).arg(r);
    std::unique_ptr<QImage> local;
    auto *mask=masks.object(key);
    if(!mask){
        auto next=new QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        next->fill(Qt::transparent);
        QPainter outer(next);
        outer.setRenderHint(QPainter::Antialiasing);
        outer.setPen(Qt::NoPen);outer.setBrush(Qt::white);
        outer.drawRoundedRect(bounds,r,r);
        outer.end();
        mask=next;
        if(next->sizeInBytes()/1024<=masks.maxCost())masks.insert(key,next,std::max(1,int(next->sizeInBytes()/1024)));
        else local.reset(next);
    }
    paint.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    const int side=qCeil(r);
    if(2*side>pixels.width()||2*side>pixels.height())paint.drawImage(0,0,*mask);
    else for(int x:{0,pixels.width()-side})for(int y:{0,pixels.height()-side}){
        QRect part(x,y,side,side);
        paint.drawImage(part,*mask,part);
    }
    
    paint.end();
    plate.setDevicePixelRatio(scale);
    return plate;
}
} // namespace
namespace Appearance::Detail {
void releasePatch(QWidget *w) {
    w->setProperty("patchEpoch",w->property("patchEpoch").toUInt()+1);
    w->setProperty("glassFingerprint", QVariant());
    for (const auto *key : {"liquidEdge", "liquidSource", "liquidGeometry", "liquidLevel",
                            "busyBackdrop", "gpuEdge", "liquidPlate", "gpuSelection"}) {
        w->setProperty(key, QVariant());
    }
}
void nativeBackdrop(QWidget *w) {
    if (!w->isWindow() || !w->testAttribute(Qt::WA_WState_Created)) {
        return;
    }
    // The transparent Qt window supplies the only curve. No Acrylic,
    // backdrop blur, binary HRGN or additional DWM frame.
    const auto h = reinterpret_cast<HWND>(w->winId());
    if (w->property("customFrameHwnd").toULongLong()!=quintptr(h)) {
        const int custom = 1;
        const COLORREF none = 0xfffffffe;
        DwmSetWindowAttribute(h, 33, &custom, sizeof(custom));
        DwmSetWindowAttribute(h, 34, &none, sizeof(none));
        w->setProperty("customFrameHwnd",qulonglong(quintptr(h)));
    }
    const auto o = Appearance::options();
    const bool enabled = !o.reducedTransparency && !o.highContrast;
    w->setProperty("nativeGlass", false);
    w->setProperty("clearGlass", enabled);
    if (!enabled) {
        releasePatch(w);
    }
    if (auto *clock = w->findChild<QTimer *>("cardRefresh", Qt::FindDirectChildrenOnly)) {
        if (!enabled) {
            clock->stop();
        } else if (w->isVisible() && !clock->isActive()) {
            clock->start(40);
        }
    }
}
namespace {
struct PlateResult {
    QImage edge;
    QImage plate;
    double transmission=0;
    quint64 fingerprint=0;
    bool gpu=false;
};
PlateResult process(const Region &r,const QImage &photo,quint64 previous,bool hasPrevious) {
    PlateResult frame;
    if(photo.isNull() || r.pixels.isEmpty())return frame;
    frame.fingerprint=qHashBits(photo.constBits(),photo.sizeInBytes());
    if(hasPrevious && frame.fingerprint==previous)return frame;
    // A low-pass sample should not pay for 32 taps per physical display pixel.
    // Keep full-resolution glyphs, contour and coverage in the compositor.
    const double sampling=std::min({1.,(r.floating?.45:.58)/r.scale,
                                 std::sqrt(150000./(r.pixels.width()*double(r.pixels.height())))});
    const double grid=r.scale*sampling;
    const auto size=r.pixels*sampling;
    const double sigma=r.floating?10.25:3.;
    frame.edge=Optics::render(photo,photo.rect(),size,Appearance::radius*grid,true,&frame.gpu,
                    Optics::Backend::Software,
                    Optics::Profile::Card,grid*sigma/3.);
    return frame;
}
void publish(QWidget *w,const PlateResult &frame) {
    w->setProperty("glassFingerprint", frame.fingerprint);
    w->setProperty("liquidEdge",frame.edge);
    w->setProperty("liquidGeometry",w->geometry());
    w->setProperty("gpuEdge",frame.gpu);
    if (!frame.plate.isNull() && frame.transmission == options().transparency) {
        w->setProperty("plateTransparency", frame.transmission);
        w->setProperty("liquidPlate", frame.plate);
    } else {
        w->setProperty("liquidPlate",QVariant());
    }
}
QThreadPool *renderLane(){
    static auto *pool=[]{
        auto *p=new QThreadPool(qApp);
        p->setMaxThreadCount(1);
        p->setExpiryTimeout(-1);
        return p;
    }();
    return pool;
}
void requestFrame(QWidget *w,QTimer *clock, bool beforeShow=false) {
    const double transmission=options().transparency;
    if(!w->isVisible() || transmission<=0 || w->property("movingGlass").toBool() ||
       w->property("captureExcluded").toBool())return;
    if(w->isMinimized()){clock->start(150);return;}
    if(w->property("patchPending").toBool())return;
    // Let controls and pins drag without competing with synchronous GDI
    // readbacks. A newly opened popup still needs its first backdrop.
    if (w->property("liquidGeometry").isValid() &&
        ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000)) {
        clock->start(32);
        return;
    }
    const auto region=describe(w);
    const auto geometry=w->geometry();
    const auto epoch=w->property("patchEpoch").toUInt();
    const auto previous=w->property("glassFingerprint");
    const bool valid=previous.isValid() && w->property("liquidGeometry").toRect()==geometry;
    // Owner-affinity changes can send synchronous window messages. Never
    // call into a closing HWND from a pool that the event loop must drain.
    QElapsedTimer elapsed;
    elapsed.start();
    const QPointer<QWidget> guard(w);
    w->setProperty("patchPending",true);
    const auto photo=backdropPatch(region,!beforeShow);
    if (!guard) return;
    if (photo.isNull() || !w->isVisible() || epoch!=w->property("patchEpoch").toUInt() ||
        geometry!=w->geometry() || w->property("movingGlass").toBool()) {
        w->setProperty("patchPending",false);
        if (!w->isVisible() || options().transparency<=0 || w->property("movingGlass").toBool())return;
        if (!photo.isNull()) { clock->start(24); return; }
        // DWM can still be positioning the window at the first tick. Avoid
        // an idle-period wait for the very first layer, then back off.
        int retry=clock->property("retries").toInt();
        clock->setProperty("retries",std::min(2,retry+1));
        clock->start(!valid && retry<2 ? 12 : 85);
        return;
    }
    clock->setProperty("retries",0);
    auto *watch=new QFutureWatcher<PlateResult>(w);
    QObject::connect(watch,&QFutureWatcher<PlateResult>::finished,w,[=] {
        const auto result=watch->result();
        watch->deleteLater();
        w->setProperty("patchPending",false);
        if(!w->isVisible() || options().transparency<=0 || w->property("movingGlass").toBool())return;
        if(epoch!=w->property("patchEpoch").toUInt() || geometry!=w->geometry()
               || region.scale!=w->devicePixelRatioF() ||
               region.id!=reinterpret_cast<HWND>(w->internalWinId())) {
            if (!clock->isActive()) clock->start(16);
            return;
        }
        const bool changed=!result.edge.isNull();
        if(changed) {publish(w,result); w->update();}
        const int idle=changed?0:std::min(5,clock->property("idle").toInt()+1);
        clock->setProperty("idle",idle);
        const int period= 16+idle*11;
        clock->start(std::max(1,period-int(elapsed.elapsed())));
    });
    // One job per window, serialized across windows. The worker owns no QWidget.
    // Capture only on demand and restore display affinity before doing optics.
    watch->setFuture(QtConcurrent::run(renderLane(),[region,previous,valid,photo,transmission]{
        auto frame = process(region,photo,previous.toULongLong(),valid);
        if (!frame.edge.isNull()) {
            frame.transmission = transmission;
            frame.plate = cardFace(frame.edge, region.pixels, region.scale, transmission, true,
                                   region.floating);
        }
        return frame;
    }));
}
}
void preparePatch(QWidget *w) {
    releasePatch(w);
    const bool fixture=qApp->property("fixtureWithoutDesktop").toBool();
    const bool alignment=qApp->property("verifySyntheticPatch").toBool();
    if(fixture||alignment||w->windowType()==Qt::ToolTip) {
        if(options().transparency<=0)return;
        const auto region=describe(w);
        const auto photo=fixture?qApp->property("fixtureBackdrop").value<QImage>():backdropPatch(region,false);
        if(alignment)w->setProperty("liquidSource",photo);
        auto frame=process(region,photo,0,false);
        if(!frame.edge.isNull())publish(w,frame);
        if(alignment||w->windowType()==Qt::ToolTip)return;
    }
    auto *clock=w->findChild<QTimer *>("cardRefresh",Qt::FindDirectChildrenOnly);
    if(!clock){
        clock=new QTimer(w);
        clock->setObjectName("cardRefresh");
        clock->setTimerType(Qt::PreciseTimer);
        clock->setSingleShot(true);
        QObject::connect(clock,&QTimer::timeout,w,[w,clock]{
            if(qApp->property("fixtureWithoutDesktop").toBool()){
                if(!w->isVisible()||options().transparency<=0)return;
                const auto photo=qApp->property("fixtureBackdrop").value<QImage>();
                if(w->property("fixtureKey").toLongLong()==photo.cacheKey()
                    && w->property("glassFingerprint").isValid()){
                    clock->start(20);
                    return;
                }
                w->setProperty("fixtureKey",photo.cacheKey());
                const auto frame=process(describe(w),photo,w->property("glassFingerprint").toULongLong(),
                            w->property("glassFingerprint").isValid());
                if(!frame.edge.isNull()){publish(w,frame);w->update();}
                clock->start(20);
            } else requestFrame(w,clock);
        });
    }
    clock->setProperty("idle",0);
    clock->setProperty("retries",0);
    if(options().transparency<=0)return;
    // QDialog has chosen its position, but the native window is still hidden.
    // Start the first refraction alongside the initial paint. No affinity
    // changes are needed until the first live refresh of the visible card.
    if (!fixture && w->objectName()=="alpinePanel" && w->isVisible() &&
        w->internalWinId() && !IsWindowVisible(reinterpret_cast<HWND>(w->internalWinId()))) {
        requestFrame(w,clock,true);
    } else {
        clock->start(0);
    }
}

void drawSurface(QPainter &p, QWidget *w, bool maskedFace) {
    if (maskedFace) {
        return;
    }
    const double scale = w->devicePixelRatioF();
    const QSize pixels(qRound(w->width() * scale), qRound(w->height() * scale));
    auto plate = w->property("liquidPlate").value<QImage>();
    if (plate.isNull() || plate.size() != pixels || plate.devicePixelRatio() != scale ||
        w->property("plateTransparency").toDouble() != options().transparency) {
        plate = cardFace(w->property("liquidEdge").value<QImage>(), pixels, scale,
                         options().transparency, w->isWindow(), w->objectName()!="alpinePanel");
        w->setProperty("plateTransparency", options().transparency);
        w->setProperty("liquidPlate", plate);
    }
    p.drawImage(QPointF(), plate);
}
void paintSurface(QWidget *widget) {
    QPainter p(widget);
    drawSurface(p, widget);
}
} // namespace Appearance::Detail

void Appearance::drawToolbarShadow(QPainter &p, const QRect &bounds, const QRect &selection) {
    const auto current = options();
    if (current.reducedTransparency || current.highContrast || bounds.isEmpty()) {
        return;
    }
    p.save();
    QPainterPath clip;
    clip.addRect(QRectF(bounds).adjusted(-10, -10, 10, 13));
    QPainterPath face;
    face.addRoundedRect(QRectF(bounds),radius,radius);
    clip=clip.subtracted(face);
    if(!selection.isEmpty()){
        QPainterPath output;
        output.addRect(QRectF(selection));
        clip=clip.subtracted(output);
    }
    p.setClipPath(clip, Qt::IntersectClip);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    for (int spread = 9; spread >= 1; --spread) {
        // Several sparse, shallow layers keep the shadow from reading as a second rim.
        p.setBrush(QColor(15, 15, 15, 2 + (9 - spread) / 3));
        const QRectF extent =
            QRectF(bounds.translated(0, 3)).adjusted(-spread, -spread, spread, spread);
        p.drawRoundedRect(extent, radius + spread, radius + spread);
    }
    p.restore();
}

QImage Appearance::refractBackdrop(const QImage &image, const QRect &content, QSize logicalSize,
                                   double cornerRadius, Glass material, bool *hardware) {
    if (logicalSize.isEmpty() || content.isEmpty()) {
        return {};
    }
    const double scale = std::clamp(content.width() / double(logicalSize.width()), 1., 3.);
    return Optics::render(image, content, logicalSize * scale, cornerRadius * scale,
                          material == Glass::Clear, hardware);
}

namespace {
// The same signed distance describes the top, bottom and both shoulders.
// Varying the specular field with the normal avoids a vertical brightness
// step where a straight segment becomes a curve. Cache only generated
// material, never a screen texture or the pointer position.
QImage lensFinish(QSize pixels, double radius, Appearance::Glass material, double transmission) {
    static QCache<QString, QImage> cache(12 * 1024);
    const auto key = QString("%1/%2/%3/%4/%5")
                         .arg(pixels.width())
                         .arg(pixels.height())
                         .arg(qRound(8 * radius))
                         .arg(int(material))
                         .arg(qRound(100 * transmission));
    if (auto *hit = cache.object(key)) {
        return *hit;
    }
    QImage result(pixels, QImage::Format_ARGB32_Premultiplied);
    if (result.isNull()) {
        return {};
    }
    const float hw = pixels.width() * .5f, hh = pixels.height() * .5f;
    const float r = std::max(.5f, std::min({hw, hh, float(radius)}));
    const bool blue = material == Appearance::Glass::Accent;
    const bool danger = material == Appearance::Glass::Danger;
    const bool tint = blue || danger;
    const float t = transmission;
    const auto bell = [](float v) { return std::exp(-v * v); };
    const auto channel = [](float x) { return std::clamp(qRound(x), 0, 255); };
    for (int y = 0; y < pixels.height(); ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(result.scanLine(y));
        float py = y + .5f - hh, qy = std::abs(py) - hh + r;
        for (int x = 0; x < pixels.width(); ++x) {
            float px = x + .5f - hw, qx = std::abs(px) - hw + r;
            float u = std::max(qx, 0.f), v = std::max(qy, 0.f);
            float length = std::sqrt(u * u + v * v);
            float depth = std::max(0.f, r - length - std::min(std::max(qx, qy), 0.f)) / r;
            float nx = std::copysign(u, px) / std::max(.001f, length);
            float ny = std::copysign(v, py) / std::max(.001f, length);
            // Straight sections have the same unit normal as the adjacent arc.
            if (length < .001f) {
                nx = qx > qy ? std::copysign(1.f, px) : 0.f;
                ny = qy > qx ? std::copysign(1.f, py) : 0.f;
            }
            float height = py / hh, along = px / hw;
            float edge = bell(depth / .45f);
            float rim = bell((depth - .064f) / .082f);
            float inner = bell((depth - .25f) / .19f);
            float facing = std::clamp(.5f + .38f * ny + .12f * nx, 0.f, 1.f);
            float softLight = bell((along - .20f * ny) / .76f) * ny * ny;
            float reflection =
                t * (rim * (.11f + .37f * facing) + inner * softLight * (.075f + .08f * facing));
            float shade =
                t * (edge * (.10f + .085f * nx * nx) + .085f * bell(depth / .07f) * (1.f - facing));
            float baseAlpha = tint ? (.47f - .09f * height) : (.14f - .06f * height);
            float alpha = 1.f - t + t * baseAlpha;
            // Composite in premultiplied colour. Avoid a hard joint even
            // where rim light and internal reflection overlap.
            float a = alpha * (1.f - shade) + shade;
            float outA = a * (1.f - reflection) + reflection;
            auto comp = [&](float color, float shadow, float light) {
                float base = (color * alpha * (1.f - shade) + shadow * shade) * (1.f - reflection);
                return channel(base + light * reflection);
            };
            line[x] = qRgba(comp(blue     ? 39.f
                                 : danger ? 255.f
                                          : 170.f,
                                 19, 241),
                            comp(blue     ? 144.f
                                 : danger ? 74.f
                                          : 173.f,
                                 32, 250),
                            comp(blue     ? 255.f
                                 : danger ? 93.f
                                          : 188.f,
                                 68, 255),
                            channel(outA * 255.f));
        }
    }
    cache.insert(key, new QImage(result), std::max(1, int(result.sizeInBytes() / 1024)));
    return result;
}
} // namespace

void Appearance::drawGlass(QPainter &p, const QRectF &rect, double radius, Glass material,
                           double light, QPointF lightPoint, Rim role, double spread) {
    if (rect.isEmpty()) {
        return;
    }
    const auto o = options();
    const bool blue = material == Glass::Accent;
    const bool danger = material == Glass::Danger;
    const double t = o.transparency;
    radius = std::min({radius, rect.height() / 2, rect.width() / 2});
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QPainterPath path;
    path.addRoundedRect(rect, radius, radius);
    if (t > 0 && role != Rim::Window) {
        for (int i = 1; i <= 4; ++i) {
            p.setBrush(QColor(22, 27, 39, qRound((5 - i) * 2.7 * t)));
            p.drawRoundedRect(
                rect.translated(0, 1.3).adjusted(-i * .43, -i * .43, i * .43, i * .43),
                radius + i * .43, radius + i * .43);
        }
    }
    p.setClipPath(path, Qt::IntersectClip);
    if (t == 0) {
        p.fillRect(rect, QColor(blue ? "#91C5FF" : danger ? "#FF9EA4" : "#E6E6E9"));
        p.restore();
        return;
    }
    const auto dpr = p.device()->devicePixelRatioF();
    const QSize resolution(std::max(1, qRound(rect.width() * dpr)),
                           std::max(1, qRound(rect.height() * dpr)));
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(rect, lensFinish(resolution, radius * dpr, material, t));
    if (light > .001) {
        QPointF point(rect.left() + rect.width() * lightPoint.x(),
                      rect.top() + rect.height() * lightPoint.y());
        QRadialGradient glow(point, (.35 + .65 * spread) *
                                        std::max(rect.height() * .98, rect.width() * .29));
        glow.setColorAt(0, QColor(255, 255, 255, qRound(t * 126 * std::clamp(light, 0., 1.))));
        glow.setColorAt(1, QColor(244, 250, 255, 0));
        p.fillRect(rect, glow);
    }
    p.restore();
}
using namespace Appearance::Detail;
GlassSurface::GlassSurface(QWidget *parent) : QWidget(parent) {
    setMouseTracking(true);
    setAttribute(Qt::WA_TranslucentBackground);
    timer_.setStep([this](double dt) {
        if (Appearance::options().reducedMotion) {
            finishReveal();
            return;
        }
        spring_.advance(dt, Appearance::Motion::entrance);
        if (auto *effect = static_cast<EntranceEffect *>(graphicsEffect())) {
            effect->setProgress(spring_.value);
        }
        if (spring_.settled()) {
            finishReveal();
        }
    });
}
void GlassSurface::finishReveal() {
    timer_.stop();
    setGraphicsEffect(nullptr);
}
void GlassSurface::hideEvent(QHideEvent *event) {
    finishReveal();
    QWidget::hideEvent(event);
}
void GlassSurface::reveal() {
    if (!isVisible() && !Appearance::options().reducedMotion && !timer_.isActive()) {
        spring_ = {1 - .85 * Appearance::options().motion, 0, 1};
        auto *effect = new EntranceEffect(this);
        effect->setProgress(spring_.value);
        setGraphicsEffect(effect);
        timer_.start();
    }
    show();
}
void GlassSurface::paintEvent(QPaintEvent *) {
    const auto options = Appearance::options();
    if (!backdrop_.isNull() && !options.reducedTransparency && !options.highContrast) {
        const auto dpr = devicePixelRatioF();
        const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
        if (glassFace_.size() != pixels || glassFace_.devicePixelRatio() != dpr ||
            property("faceTransmission").toDouble() != options.transparency) {
            updateGlassFace();
        }
        if (!glassFace_.isNull()) {
            QPainter p(this);
            p.drawImage(QPointF(), glassFace_);

            return;
        }
    }
    glassFace_ = {};
    paintSurface(this);
}
void GlassSurface::backdropInkChanged(bool) {}
void GlassSurface::updateGlassFace() {
    const auto dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    bool gpu = false;
    auto layer = Optics::render(backdrop_, backdropContent_, pixels, Appearance::radius * dpr, true,
                                &gpu, Optics::Backend::Software, Optics::Profile::Card, dpr);
    setProperty("gpuBackdrop", gpu);
    const double transmission = Appearance::options().transparency;
    glassFace_ = cardFace(layer, pixels, dpr, transmission, false);
    setProperty("faceTransmission", transmission);
    setProperty("liquidPlate", glassFace_);
}
void GlassSurface::setBackdrop(const QImage &image, const QRect &content) {
    const QRect sampled = content.isEmpty() ? image.rect() : content.intersected(image.rect());
    if (backdrop_.cacheKey() == image.cacheKey() && backdropContent_ == sampled) {
        return;
    }
    setProperty("liquidPlate", QVariant());
    backdrop_ = image;
    backdropContent_ = sampled;
    glassFace_ = {};
    setProperty("localBackdrop", !sampled.isEmpty());
    update();
}
RoundedDialog::RoundedDialog(QWidget *parent) : QDialog(parent) {
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    Appearance::polish(this);
    Appearance::roundWindow(this);
    registerSurface(this);
}
void RoundedDialog::showEvent(QShowEvent *event) {
    // QDialog centres itself on first show. Its initial geometry before
    // showEvent can be the default construction position on another screen.
    QDialog::showEvent(event);
    if (!event->spontaneous()) {
        preparePatch(this);
    }
}
void RoundedDialog::paintEvent(QPaintEvent *) {
    paintSurface(this);
}
void RoundedDialog::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && e->position().y() < 65 && windowHandle()) {
        windowHandle()->startSystemMove();
    }
}
