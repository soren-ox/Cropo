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
struct Region {
    HWND id;
    QPoint origin;
    QSize pixels;
    double scale;
    bool floating;
    bool smoked;
};
Region describe(QWidget *w) {
    const QRect placement = w->geometry();
    auto *screen = QGuiApplication::screenAt(placement.center());
    if (!screen) screen = w->screen();
    const auto anchor = screen ? screen->geometry().topLeft() : QPoint();
    const double dpr = w->devicePixelRatioF();
    return {reinterpret_cast<HWND>(w->internalWinId()), anchor + (placement.topLeft() - anchor)*dpr,
            w->size()*dpr, dpr, w->objectName() != "alpinePanel",
            w->property("smokedGlass").toBool()};
}

struct Readback {
    HBITMAP bitmap = nullptr;
    void *bits = nullptr;
    QSize size;
    Readback() = default;
    Readback(const Readback &) = delete;
    Readback &operator=(const Readback &) = delete;
    ~Readback() { clear(); }

    void clear() {
        if (bitmap) DeleteObject(bitmap);
        bitmap = nullptr;
        bits = nullptr;
    }

    bool prepare(HDC dc, QSize pixels) {
        if (bitmap && size == pixels) return true;
        clear();
        size = pixels;
        BITMAPINFO info{};
        auto &header = info.bmiHeader;
        header.biSize = sizeof(header);
        header.biWidth = size.width();
        header.biHeight = -size.height();
        header.biPlanes = 1;
        header.biBitCount = 32;
        header.biCompression = BI_RGB;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        return bitmap && bits;
    }

    QImage copy(QRect crop) const {
        return QImage(static_cast<const uchar *>(bits), size.width(), size.height(),
                      QImage::Format_RGB32).copy(crop);
    }
};

struct Grid {
    QSize pixels;
    double scale, sigma;
};
Grid cardGrid(const Region &r, bool preview) {
    const double density = preview ? .38 : (r.floating ? .45 : .58);
    const double budget = preview ? 45000. : 150000.;
    const double ratio = std::min({1., density / r.scale,
        std::sqrt(budget / (r.pixels.width() * double(r.pixels.height())))});
    auto size = (r.pixels * ratio).expandedTo(QSize(1,1));
    if (double(size.width()) * size.height() > budget) {
        size = QSize(std::max(1, qFloor(r.pixels.width()*ratio)),
                     std::max(1, qFloor(r.pixels.height()*ratio)));
    }
    return {size, r.scale * ratio, r.floating ? 10.25 : 3.};
}

// Retain a single surface in physical desktop coordinates. No other window
// can overwrite its contents, even when a menu pops up during a drag.
struct GlassTile {
    Optics::CardTexture texture;
    Readback buffer;
    QRect bounds;
    HMONITOR monitor = nullptr;
    QElapsedTimer age;
    bool moving = false, gpu = false;
    int period = 16;
    QPointF light{.28,.12};
    QElapsedTimer lightTime;
    QRect lastArea;
    QImage lastProbe;
    int stable = 0;

    // Compare the same desktop locations across two fresh captures. Sampling
    // the interior avoids the moving refraction and highlight at the rim.
    // This affects only when to recapture, never which crop we display.
    void observe(const QImage &image, QRect face) {
        if (!moving) return;
        // With no movement even a small change near a corner is meaningful.
        if (lastArea == face) {
            stable = lastProbe == image ? std::min(3,stable+1) : 0;
            lastProbe = image;
            return;
        }
        bool quiet = lastProbe.size() == image.size() && lastArea.size() == face.size();
        const auto delta = face.topLeft() - lastArea.topLeft();
        const int w = image.width(), h = image.height();
        const double offsetX = double(delta.x()) * w / face.width();
        const double offsetY = double(delta.y()) * h / face.height();
        const int dx = qRound(offsetX), dy = qRound(offsetY);
        const int nx = offsetX < dx ? -1 : 1, ny = offsetY < dy ? -1 : 1;
        const QRect inner = image.rect().adjusted(w/6,h/6,-w/6,-h/6);
        const QRect common = inner.intersected(inner.translated(-dx,-dy));
        if (common.width() < w/3 || common.height() < h/3 || w < 12 || h < 12) quiet = false;
        int changed = 0;
        for (int y = common.top(); quiet && y <= common.bottom(); y += std::max(1,h/16)) {
            for (int x = common.left(); x <= common.right(); x += std::max(1,w/22)) {
                const auto a = image.pixel(x,y);
                const auto b = lastProbe.pixel(x+dx,y+dy);
                // At fractional offsets a stationary edge falls between
                // texels. Ignore differences inside that local range.
                const auto c = lastProbe.pixel(x+dx+nx,y+dy);
                const auto d = lastProbe.pixel(x+dx,y+dy+ny);
                const auto outside = [=](int shift) {
                    const auto channel = [shift](QRgb v) { return int((v >> shift) & 255); };
                    const auto [lo,hi] = std::minmax({channel(b),channel(c),channel(d)});
                    return channel(a) < lo-4 || channel(a) > hi+4;
                };
                if ((outside(0) || outside(8) || outside(16)) && ++changed >= 3) {
                    quiet = false;
                    break;
                }
            }
        }
        stable = quiet ? std::min(3,stable+1) : 0;
        lastProbe = image;
        lastArea = face;
    }

    int samplePeriod() const {
        if (!gpu) return 50;
        return stable >= 3 ? 48 : period;
    }

    QImage crop(const Region &region, QRect face) {
        const auto content = face.translated(-bounds.topLeft());
        if (!gpu) return buffer.copy(content);
        const auto grid = cardGrid(region, false);
        POINT pointer{};
        const auto motion = Appearance::options().motion;
        const QPointF resting(.28,.12);
        auto aim = resting;
        if (motion > 0 && GetCursorPos(&pointer)) {
            const QPoint local = QPoint(pointer.x, pointer.y) - face.topLeft();
            if (QRect(QPoint(),face.size()).contains(local)) {
                const QPointF point(double(local.x()) / face.width(), double(local.y()) / face.height());
                aim += (point - resting) * motion;
            }
        }
        // Give the reflection the same response time at different refresh
        // rates. Clamp a wake from idle so the first sample cannot snap.
        const double ms = lightTime.isValid() ? std::clamp(lightTime.nsecsElapsed()/1e6,1.,24.) : 12.;
        lightTime.start();
        if (motion <= 0 || (aim-light).manhattanLength() < .001)
            light = aim;
        else
            light += (aim - light) * (1. - std::exp(-ms/28.));
        return texture.render(content,grid.pixels,Appearance::radius*grid.scale,
                              grid.sigma*grid.scale,light);
    }
};
std::shared_ptr<GlassTile> surfaceTile(QWidget *w, bool moving) {
    const char *key = moving ? "dragTile" : "cardTile";
    auto tile = w->property(key).value<std::shared_ptr<GlassTile>>();
    if (!tile) {
        tile = std::make_shared<GlassTile>();
        tile->moving = moving;
        if (w->property("glassLight").isValid())
            tile->light = w->property("glassLight").toPointF();
        w->setProperty(key,QVariant::fromValue(tile));
    }
    const double refresh = w->screen() ? w->screen()->refreshRate() : 60.;
    tile->period = qRound(1000. / std::clamp(refresh, 60., moving ? 80. : 120.));
    return tile;
}

bool copyDesktop(HDC dc, HDC desktop, HWND window, bool live, const QRect &area) {
    DWORD prior = 0;
    constexpr DWORD exclude = 0x11;
    if (live && (!GetWindowDisplayAffinity(window,&prior) || prior != WDA_NONE ||
                 !SetWindowDisplayAffinity(window,exclude))) return false;
    // Never wait for a shader, a frame fence or a map while excluded. Using
    // CAPTUREBLT here can make the hardware pointer flash on every read.
    const bool copied = BitBlt(dc,0,0,area.width(),area.height(),desktop,
                               area.x(),area.y(),SRCCOPY);
    if (live && !SetWindowDisplayAffinity(window,prior)) {
        SetWindowDisplayAffinity(window,WDA_NONE);
        return false;
    }
    return copied;
}

// Exclude only our own window for the synchronous copy. Keep pre-existing
// display affinity (e.g. recording controls) untouched.
QImage backdropPatch(const Region &region, bool live, GlassTile *tile = nullptr) {
    const HWND h = region.id;
    DWORD pid = 0;
    if (!h || !GetWindowThreadProcessId(h, &pid) || pid != GetCurrentProcessId()) return {};
    if (live != bool(IsWindowVisible(h))) {
        return {};
    }
    QRect face(region.origin, region.pixels);
    constexpr qint64 maxPixels = 2900000;
    if (face.width() < 2 || face.height() < 2 ||
        qint64(face.width()) * face.height() > maxPixels) return {};
    int pad = tile && tile->moving ? qRound(Appearance::Detail::dragMargin * region.scale) : 0;
    if (qint64(face.width() + 2 * pad) * (face.height() + 2 * pad) > maxPixels) pad = 0;
    HMONITOR monitor = nullptr;
    if (live) {
        if (IsIconic(h) || QOperatingSystemVersion::current().microVersion() < 19041) {
            return {};
        }
        RECT box{};
        if (!GetWindowRect(h, &box) || std::abs(box.right-box.left-face.width()) > 1 ||
            std::abs(box.bottom-box.top-face.height()) > 1) {
            return {};
        }
        face.moveTopLeft(QPoint(box.left, box.top));
        DWORD affinity = 0;
        if (!GetWindowDisplayAffinity(h,&affinity) || affinity != WDA_NONE) return {};
        const RECT padded{box.left-pad,box.top-pad,box.right+pad,box.bottom+pad};
        // Don't reflect a popup or another foreground app into the card.
        for (HWND above = GetWindow(h, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
            if (!IsWindowVisible(above) || IsIconic(above)) {
                continue;
            }
            RECT r{}, intersection{};
            if (!GetWindowRect(above, &r) || !IntersectRect(&intersection, &r, &padded)) {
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
            if (IntersectRect(&intersection, &r, &box)) return {};
            // A popup in the margin must not become part of a future crop.
            pad = 0;
        }
        if (tile && tile->moving) {
            monitor = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
            if (tile->monitor == monitor && tile->bounds.contains(face) &&
                tile->age.isValid() && tile->age.elapsed() < tile->samplePeriod()) {
                const auto cached = tile->crop(region, face);
                if (!cached.isNull()) return cached;
            }
        }
    }
    const QRect area = face.adjusted(-pad,-pad,pad,pad);
    HDC desktopDC = GetDC(nullptr);
    if (!desktopDC) {
        return {};
    }
    if (tile) {
        tile->age.start();
        tile->bounds = area;
        tile->monitor = monitor;
        tile->gpu = false;
        // Capture straight into a BGRA DXGI surface and sample that same
        // texture with the lens shader. The software DIB is a fallback only.
        if (auto dc = tile->texture.beginCopy(area.size())) {
            const bool copied = copyDesktop(dc,desktopDC,h,live,area);
            const bool released = tile->texture.endCopy();
            if (copied && released) {
                tile->gpu = true;
                auto frame = tile->crop(region,face);
                if (!frame.isNull()) {
                    ReleaseDC(nullptr,desktopDC);
                    tile->buffer.clear();
                    tile->observe(frame,face);
                    return frame;
                }
                tile->gpu = false;
            }
        }
    }
    HDC dc = CreateCompatibleDC(desktopDC);
    Readback once;
    auto &buffer = tile ? tile->buffer : once;
    QImage img;
    if (dc && buffer.prepare(desktopDC, area.size())) {
        auto old = SelectObject(dc, buffer.bitmap);
        if (old && old != HGDI_ERROR) {
            if (copyDesktop(dc,desktopDC,h,live,area)) {
                GdiFlush();
                img = buffer.copy(face.translated(-area.topLeft()));
            }
        }
        if (old && old != HGDI_ERROR) {
            SelectObject(dc, old);
        }
    }
    if (dc) {
        DeleteDC(dc);
    }
    ReleaseDC(nullptr, desktopDC);
    if (tile) {
        if (img.isNull()) tile->age.invalidate();
        else tile->age.start();
    }
    return img;
}

// Only material pixels enter the lens. Text, artwork and focus rings
// are drawn after this pass, in the widget's own coordinate space.
QImage cardFace(const QImage &refracted, QSize pixels, double scale, double transparency,
                bool window, bool floating = false, bool smoked = false) {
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
    const bool launcher = window && !floating;
    const double transmission = (launcher ? .38 : window ? .40 : .15) * transparency;
    const double coverage = launcher ? .96 : window ? .90 : 1.;
    const auto tint = smoked ? QColor(40,40,42) : QColor(255,255,255);
    if (transparency > 0 && !refracted.isNull()) {
        paint.setRenderHint(QPainter::SmoothPixmapTransform);
        paint.setOpacity(coverage);
        paint.drawImage(bounds, refracted);
        paint.setOpacity(1);
        auto wash = tint;
        wash.setAlpha(qRound(255*(1-transmission)));
        paint.fillRect(bounds, wash);
    } else {
        // Keep the same coverage while a first or replacement sample is missing.
        const int through = window ? qRound(255 * transmission * (1. - coverage))
                                   : qRound(12 * transparency);
        auto base = smoked ? tint : QColor(252,252,253);
        base.setAlpha(255-through);
        paint.fillRect(bounds, base);
    }
    if (launcher && transparency > 0) {
        // Reflect the actual edge colours. A single rounded contour keeps the
        // highlights continuous at the transition between sides and corners.
        paint.setBrush(Qt::NoBrush);
        paint.setOpacity(transparency);
        if (!refracted.isNull()) {
            QBrush reflection(refracted);
            reflection.setTransform(QTransform::fromScale(
                bounds.width() / refracted.deviceIndependentSize().width(),
                bounds.height() / refracted.deviceIndependentSize().height()));
            paint.setCompositionMode(smoked ? QPainter::CompositionMode_Screen
                                            : QPainter::CompositionMode_Multiply);
            paint.setOpacity((smoked ? .29 : .22) * transparency);
            paint.setPen(QPen(reflection, 3.2 * scale));
            paint.drawRoundedRect(bounds, r, r);
            paint.setCompositionMode(QPainter::CompositionMode_SourceOver);
            paint.setOpacity(transparency);
        }
        QLinearGradient light(bounds.topLeft(), bounds.bottomRight());
        light.setColorAt(0., smoked ? QColor(210,223,243,108) : QColor(188,210,235,62));
        light.setColorAt(.28, smoked ? QColor(175,192,212,12) : QColor(160,185,210,10));
        light.setColorAt(.50, QColor(138,158,183,0));
        light.setColorAt(.79, smoked ? QColor(167,181,201,30) : QColor(80,95,115,16));
        light.setColorAt(1., smoked ? QColor(221,228,239,90) : QColor(75,88,108,36));
        paint.setPen(QPen(light, 1.85 * scale));
        paint.drawRoundedRect(bounds, r, r);
        paint.setOpacity(1.);
    } else if (window && transparency>0) {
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
void releasePatch(QWidget *w, bool preserveBrightness) {
    const auto edge = preserveBrightness ? w->property("liquidEdge").value<QImage>() : QImage();
    w->setProperty("patchEpoch",w->property("patchEpoch").toUInt()+1);
    w->setProperty("glassFingerprint", QVariant());
    for (const auto *key : {"dragTile", "cardTile", "glassLight", "dragFrameTime", "liquidEdge", "liquidSource",
                            "liquidGeometry", "liquidLevel", "busyBackdrop", "gpuEdge",
                            "liquidPlate", "gpuSelection"}) {
        w->setProperty(key, QVariant());
    }
    if (edge.isNull()) return;

    // A plain white placeholder flashes on dark desktops. Keep only a single
    // brightness value, never any text, shapes or hue from the previous position.
    // The compositor still transmits the desktop at the current position.
    int sum = 0;
    for (int y = 1; y < 16; y += 2)
        for (int x = 1; x < 16; x += 2)
            sum += qGray(edge.pixel(x * edge.width() / 16, y * edge.height() / 16));
    const int gray = (sum + 32) / 64;
    QImage tone(1, 1, QImage::Format_RGB32);
    tone.fill(qRgb(gray, gray, gray));
    const auto scale = w->devicePixelRatioF();
    const auto transmission = options().transparency;
    w->setProperty("plateTransparency", transmission);
    w->setProperty("liquidPlate", cardFace(tone, w->size() * scale, scale, transmission,
                                          true, w->objectName() != "alpinePanel",
                                          w->property("smokedGlass").toBool()));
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
PlateResult process(const Region &r,const QImage &photo,quint64 previous,bool hasPrevious,
                    bool moving=false, bool filtered=false) {
    PlateResult frame;
    if(photo.isNull() || r.pixels.isEmpty())return frame;
    // A low-pass sample should not pay for 32 taps per physical display pixel.
    // Keep full-resolution glyphs, contour and coverage in the compositor.
    if (filtered) {
        frame.gpu = true;
        frame.fingerprint = qHashBits(photo.constBits(), photo.sizeInBytes());
        if (!hasPrevious || frame.fingerprint != previous) frame.edge = photo;
        return frame;
    }
    const auto [size,grid,sigma] = cardGrid(r, moving);
    // During a drag only the preview grid needs hashing. The normal path
    // checks the original image first so an idle surface can skip scaling.
    const auto input = moving ? photo.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                              : photo;
    frame.fingerprint=qHashBits(input.constBits(),input.sizeInBytes());
    if(hasPrevious && frame.fingerprint==previous)return frame;
    frame.edge=Optics::render(input,input.rect(),size,Appearance::radius*grid,true,&frame.gpu,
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
void dragFrame(QWidget *w, QTimer *clock) {
    const auto region = describe(w);
    const auto geometry = w->geometry();
    const auto epoch = w->property("patchEpoch").toUInt();
    const auto previous = w->property("glassFingerprint");
    const QPointer<QWidget> guard(w);
    QElapsedTimer elapsed;
    elapsed.start();
    // A hide or exit can drop the window's reference during a native read.
    const auto tile = surfaceTile(w,true);
    const auto photo = backdropPatch(region, true, tile.get());
    if (!guard || epoch != w->property("patchEpoch").toUInt() || !w->isVisible() ||
        w->property("captureExcluded").toBool() || options().transparency <= 0) return;
    if (geometry != w->geometry() || region.scale != w->devicePixelRatioF() ||
        region.id != reinterpret_cast<HWND>(w->internalWinId())) {
        w->setProperty("dragTile", QVariant());
        clock->start(1);
        return;
    }
    // Finish the bounded preview and submit the paint on this tick. An
    // asynchronous job would be stale by the next position change.
    auto frame = process(region, photo, previous.toULongLong(), previous.isValid(), true, tile->gpu);
    if (!frame.edge.isNull()) {
        frame.transmission = options().transparency;
        frame.plate = cardFace(frame.edge, region.pixels, region.scale, frame.transmission,
                               true, region.floating, region.smoked);
        publish(w, frame);
        w->repaint();
    } else if (!photo.isNull() && previous.isValid() &&
               frame.fingerprint == previous.toULongLong()) {
        w->setProperty("liquidGeometry", geometry);
    } else {
        w->setProperty("dragTile", QVariant());
        const auto last = w->property("liquidGeometry").toRect();
        if (last.isValid() && last != geometry) {
            releasePatch(w, true);
            w->repaint();
        }
    }
    if (!guard || !w->isVisible() || !w->property("movingGlass").toBool() ||
        options().transparency <= 0) return;
    w->setProperty("dragFrameTime", QVariant::fromValue(elapsed));
    // Refresh the background even during a stationary hold.
    const int period = tile->samplePeriod();
    const int next = photo.isNull() ? 32 : std::max(1, period - int(tile->age.elapsed()));
    if (!clock->isActive() || clock->remainingTime() > next) clock->start(next);
}

void requestFrame(QWidget *w,QTimer *clock, bool beforeShow=false) {
    const double transmission=options().transparency;
    if(!w->isVisible() || transmission<=0 ||
       w->property("captureExcluded").toBool()){
        w->setProperty("dragTile",QVariant());
        w->setProperty("cardTile",QVariant());
        return;
    }
    if(w->isMinimized()){clock->start(150);return;}
    if (w->property("movingGlass").toBool()) {
        if (!beforeShow) dragFrame(w, clock);
        return;
    }
    if (w->property("patchPending").toBool()) return;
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
    const auto tile = surfaceTile(w,false);
    const auto photo=backdropPatch(region,!beforeShow,tile.get());
    const bool filtered = tile->gpu;
    const int framePeriod = filtered ? tile->period : 16;
    if (!guard) return;
    if (photo.isNull() || !w->isVisible() || epoch!=w->property("patchEpoch").toUInt() ||
        geometry!=w->geometry()) {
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
        if (!w->isVisible() || options().transparency <= 0 ||
            w->property("captureExcluded").toBool()) return;
        const bool moving = w->property("movingGlass").toBool();
        if(epoch!=w->property("patchEpoch").toUInt() || geometry!=w->geometry()
               || region.scale!=w->devicePixelRatioF() ||
               region.id!=reinterpret_cast<HWND>(w->internalWinId())) {
            if (!moving && !clock->isActive()) clock->start(16);
            return;
        }
        const bool changed=!result.edge.isNull();
        if(changed) {publish(w,result); w->update();}
        // A duplicate is expected when a display refreshes faster than a
        // video. Only slow down after a run of identical material frames.
        const int idle=changed?0:std::min(9,clock->property("idle").toInt()+1);
        clock->setProperty("idle",idle);
        const int period=framePeriod+std::max(0,idle-4)*11;
        clock->start(std::max(1,period-int(elapsed.elapsed())));
    });
    // One job per window, serialized across windows. The worker owns no QWidget.
    // The GPU has already filtered its sample. On software the same job
    // computes refraction before finishing the full-resolution plate.
    watch->setFuture(QtConcurrent::run(renderLane(),[region,previous,valid,photo,transmission,filtered]{
        auto frame = process(region,photo,previous.toULongLong(),valid,false,filtered);
        if (!frame.edge.isNull()) {
            frame.transmission = transmission;
            frame.plate = cardFace(frame.edge, region.pixels, region.scale, transmission, true,
                                   region.floating, region.smoked);
        }
        return frame;
    }));
}
}
void setMovingGlass(QWidget *w, bool moving) {
    auto *clock = w->findChild<QTimer *>("cardRefresh", Qt::FindDirectChildrenOnly);
    const auto last = w->property("liquidGeometry").toRect();
    // Mouse-up can beat the queued preview. Finish the final crop before
    // retiring the tile, including when the new position is obscured.
    if (!moving && w->property("movingGlass").toBool() && clock && w->isVisible() &&
        last.isValid() && last != w->geometry()) {
        const QPointer<QWidget> guard(w);
        requestFrame(w, clock);
        if (!guard) return;
    }
    // An earlier worker must not win a reversal back to the same position.
    w->setProperty("patchEpoch", w->property("patchEpoch").toUInt() + 1);
    if (const auto old = w->property(moving ? "cardTile" : "dragTile").value<std::shared_ptr<GlassTile>>())
        w->setProperty("glassLight", old->light);
    w->setProperty("movingGlass", moving);
    if (clock) clock->setProperty("idle",0);
    if (moving) w->setProperty("cardTile", QVariant());
    w->setProperty("dragFrameTime", QVariant());
    if (!moving) {
        w->setProperty("dragTile", QVariant());
        w->setProperty("glassFingerprint", QVariant());
    }
    if (clock && w->isVisible() && options().transparency > 0) clock->start(0);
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
    Optics::CardTexture::warmUp();
    // QDialog has chosen its position, but the native window is still hidden.
    // Start the first refraction alongside the initial paint. No affinity
    // changes are needed until the first live refresh of the visible card.
    if (!fixture && qobject_cast<RoundedDialog *>(w) && w->isVisible() &&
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
                         options().transparency, w->isWindow(), w->objectName()!="alpinePanel",
                         w->property("smokedGlass").toBool());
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
                                &gpu, Optics::Backend::Warm, Optics::Profile::Card, dpr);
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
