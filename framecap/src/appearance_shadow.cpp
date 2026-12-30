#include "appearance_shadow.h"
#include "appearance_internal.h"
#include <QEvent>
#include <QTimer>
#include <QDynamicPropertyChangeEvent>
#include <QCache>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>
#include <QWindow>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <windows.h>

namespace {
constexpr int padding = 100;
// The existing non-interactive halo spans the gap between the trigger and
// list. It is updated atomically with the shadow and cleared on every hide.
void drawSelectBridge(QImage &frame, QWidget *popup, const Appearance::Detail::EntranceEffect &effect,
                      const QRectF &face, const QRectF &visible, double scale) {
    const double progress = effect.progress();
    const auto anchor = effect.anchor();
    if (progress >= .975 || !anchor.isValid()) return;
    const QRectF source(face.topLeft() + QPointF(popup->mapFromGlobal(anchor.topLeft())) * scale,
                        QSizeF(anchor.size()) * scale);
    const bool up = effect.opensAbove();
    const double start = up ? source.top() : source.bottom();
    const double gap = up ? start - visible.bottom() : visible.top() - start;
    // Qt may clamp the popup over the button when the screen is very small.
    if (gap < 3 * scale || gap > 24 * scale) return;
    const double inset = std::min(visible.width() * .25, visible.height() * .22);
    const double left = std::max(source.left() + source.height() * .4, visible.left() + inset);
    const double right = std::min(source.right() - source.height() * .4, visible.right() - inset);
    const double radius = std::min(42 * scale, .47 * (right - left));
    if (radius < 4 * scale) return;
    const double x = std::clamp(source.center().x(), left + radius, right - radius);
    const double height = gap + scale;

    // One continuous waist narrows to zero. Each half then retracts towards
    // its own surface, with matching tangents at the instant of separation.
    constexpr double snap = .77;
    const double t = std::min(progress / snap, 1.);
    const double neck = radius * .86 * (1 - t * t);
    const double recoil = std::clamp((.975 - progress) / (.975 - snap), 0., 1.);
    const double reach = .5 * height * recoil * recoil;
    QPainterPath path;
    auto lobe = [&](double y, double d) {
        path.moveTo(-radius, y);
        path.cubicTo(-radius * .56, y, -neck, y + d * .37, -neck, y + d);
        path.lineTo(neck, y + d);
        path.cubicTo(neck, y + d * .37, radius * .56, y, radius, y);
        path.closeSubpath();
    };
    lobe(0, reach);
    lobe(height, -reach);
    QPainter painter(&frame);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(x, start + (up ? scale : -scale));
    if (up) painter.scale(1, -1);
    QLinearGradient glass(0, 0, 0, height);
    glass.setColorAt(0, QColor(157, 200, 245, 138));
    glass.setColorAt(.45, QColor(204, 225, 247, 185));
    glass.setColorAt(1, QColor(240, 244, 250, 205));
    painter.fillPath(path, glass);
}
struct Penumbra {
    // CSS box-shadow uses a standard deviation of half the blur radius.
    std::array<float, 801> coverage;
    explicit Penumbra(double sigma) {
        for (int i = 0; i <= 800; ++i) {
            coverage[i] = float(.04 * std::erfc((i - 400) * .25 / (std::sqrt(2.) * sigma)));
        }
    }
    float at(double distance) const {
        return coverage[std::clamp(400 + qRound(distance * 4), 0, 800)];
    }
};

class CardShadow final : public QObject {
  public:
    explicit CardShadow(QWidget *surface) : QObject(surface) {
        surface->installEventFilter(this);
        if (auto *handle = surface->windowHandle()) handle->installEventFilter(this);
    }
    ~CardShadow() override { clear(); }

  private:
    HWND halo_ = nullptr;
    QSize size_;
    POINT position_{};
    double dpr_ = 0;
    bool pending_=false;
    // Reuse the unscaled profile and one output DIB during the entrance.
    // Once settled, Windows retains the final image without these buffers.
    QImage profile_, frame_;
    QTransform transform_;
    BYTE level_ = 0;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    void releaseBitmap() {
        frame_ = {};
        profile_ = {};
        if (oldBitmap_ && oldBitmap_ != HGDI_ERROR) SelectObject(dc_, oldBitmap_);
        if (dc_) DeleteDC(dc_);
        if (bitmap_) DeleteObject(bitmap_);
        dc_ = nullptr;
        bitmap_ = nullptr;
        oldBitmap_ = nullptr;
    }

    void clear() {
        releaseBitmap();
        if (halo_ && IsWindow(halo_) && GetWindowLongPtrW(halo_, GWLP_USERDATA) ==
                                          reinterpret_cast<LONG_PTR>(this)) {
            DestroyWindow(halo_);
        }
        halo_ = nullptr;
        size_ = {};
    }
    bool eventFilter(QObject *target, QEvent *e) override {
        // On a fast reopen the QWidget show events can all precede native
        // visibility. Expose is the first reliable opportunity in that case.
        if (target != parent()) {
            if (e->type() == QEvent::Expose && !halo_) {
                if (auto *w = qobject_cast<QWidget *>(parent()); w && w->windowHandle() == target)
                    sync(w);
            }
            return false;
        }
        switch (e->type()) {
        case QEvent::Destroy:
        case QEvent::Hide:
            clear();
            break;
        case QEvent::WinIdChange:
            clear();
            if (auto *handle = static_cast<QWidget *>(target)->windowHandle())
                handle->installEventFilter(this);
            break;
        case QEvent::DynamicPropertyChange: {
            auto key=static_cast<QDynamicPropertyChangeEvent*>(e)->propertyName();
            if(key!="entranceAnimating" && key!="captureExcluded")break;
            [[fallthrough]];
        }
        case QEvent::UpdateRequest: // The effect can composite a cached face without a paint event.
        case QEvent::Show:
        case QEvent::ShowToParent: // On reopen, Show can precede the native ShowWindow call.
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::DevicePixelRatioChange:
        case QEvent::WindowStateChange:
        case QEvent::ZOrderChange:
        case QEvent::Paint: {
            auto *w=static_cast<QWidget*>(target);
            if (e->type() == QEvent::UpdateRequest && halo_ && !dc_) break;
            sync(w);
            // Win32 can report the previous physical rectangle until WM_WINDOWPOSCHANGED
            // unwinds, particularly for a DPI transition or a rapid resize.
            if(e->type()!=QEvent::Paint && e->type()!=QEvent::UpdateRequest && !pending_){
                pending_=true;
                QTimer::singleShot(0,this,[this,w]{
                    pending_=false;
                    sync(w);
                });
            }
            break;
        }
        default:
            break;
        }
        return false;
    }
    void sync(QWidget *w) {
        if ((w->windowType() != Qt::Dialog && w->windowType() != Qt::Popup) ||
            !w->isVisible() || !w->internalWinId() || w->isMinimized() ||
            w->property("captureExcluded").isValid() || Appearance::options().transparency <= 0) {
            if (halo_) clear();
            return;
        }
        const HWND owner = reinterpret_cast<HWND>(w->internalWinId());
        const double scale = w->devicePixelRatioF();
        RECT bounds{};
        if (!IsWindowVisible(owner) || IsIconic(owner) || !GetWindowRect(owner, &bounds)) {
            clear();
            return;
        }
        const QSize face(bounds.right - bounds.left, bounds.bottom - bounds.top);
        const int pad = qCeil(padding * scale);
        const POINT pos{bounds.left - pad, bounds.top - pad};
        if(halo_ && (!IsWindow(halo_) || GetWindowLongPtrW(halo_,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(this)))
            clear();
        const auto *effect = dynamic_cast<Appearance::Detail::EntranceEffect *>(w->graphicsEffect());
        QTransform transform;
        if (effect && !face.isEmpty()) {
            const QRectF card(QPoint(pad, pad), face);
            // The HWND clips the leading edge of an anchored menu. Keep the
            // shadow against that visible edge even when the spring overshoots.
            const auto visible = effect->faceTransform(card, scale).mapRect(card).intersected(card);
            if (!visible.isEmpty() && visible != card) {
                transform.translate(visible.left(), visible.top());
                transform.scale(visible.width() / face.width(), visible.height() / face.height());
                transform.translate(-pad, -pad);
            }
        }
        const BYTE level = effect ? BYTE(qRound(255 * w->windowOpacity())) : 255;
        const bool resized = !halo_ || size_ != face || dpr_ != scale;
        if (!resized && transform == transform_ && level == level_) {
            if (pos.x != position_.x || pos.y != position_.y) {
                if(!SetWindowPos(halo_,nullptr,pos.x,pos.y,0,0,
                                 SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOSIZE)){clear();return;}
                position_ = pos;
            }
            if(!IsWindowVisible(halo_))ShowWindow(halo_,SW_SHOWNOACTIVATE);
            if (!effect && dc_) releaseBitmap();
            return;
        }
        // A click-through owned popup follows the native stacking group, including
        // topmost menus. Its entire interior is cut out before presentation.
        if (!halo_) {
            halo_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                                        WS_EX_TOOLWINDOW,
                                    L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
            if (!halo_) {
                return;
            }
            SetWindowLongPtrW(halo_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        }
        if (resized || !dc_) {
            releaseBitmap();
            profile_ = Appearance::Detail::cardShadow(face, scale);
            if (profile_.isNull() || !prepare(profile_)) {
                clear();
                return;
            }
        }
        if (transform.isIdentity()) {
            std::memcpy(frame_.bits(), profile_.constBits(), profile_.sizeInBytes());
        } else {
            frame_.fill(Qt::transparent);
            QPainter p(&frame_);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setCompositionMode(QPainter::CompositionMode_Source);
            p.setTransform(transform);
            p.drawImage(0, 0, profile_);
        }
        if (effect && effect->isSelector()) {
            const QRectF card(QPoint(pad, pad), face);
            drawSelectBridge(frame_, w, *effect, card, transform.mapRect(card), scale);
        }
        if (!present(pos, level)) {
            clear();
            return;
        }
        size_ = face;
        dpr_ = scale;
        position_ = pos;
        transform_ = transform;
        level_ = level;
        if (!IsWindowVisible(halo_)) ShowWindow(halo_, SW_SHOWNOACTIVATE);
        if (!effect) releaseBitmap();
    }
    bool prepare(const QImage &image) {
        BITMAPINFO info{};
        auto &b = info.bmiHeader;
        b.biSize = sizeof(b);
        b.biWidth = image.width();
        b.biHeight = -image.height();
        b.biPlanes = 1;
        b.biBitCount = 32;
        b.biCompression = BI_RGB;
        dc_ = CreateCompatibleDC(nullptr);
        if (!dc_) return false;
        void *bits = nullptr;
        bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap_ || !bits) return false;
        frame_ = QImage(static_cast<uchar *>(bits), image.width(), image.height(), image.format());
        oldBitmap_ = SelectObject(dc_, bitmap_);
        return !frame_.isNull() && oldBitmap_ && oldBitmap_ != HGDI_ERROR;
    }
    bool present(POINT at, BYTE level) {
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, level, AC_SRC_ALPHA};
        SIZE size{frame_.width(), frame_.height()};
        return UpdateLayeredWindow(halo_, nullptr, &at, &size, dc_, &origin, 0, &blend, ULW_ALPHA);
    }
};
} // namespace

void Appearance::Detail::attachCardShadow(QWidget *surface) {
    new CardShadow(surface);
}

void Appearance::Detail::drawPillShadow(QPainter &p, const QRect &bounds, bool dark) {
    // Cache a continuous falloff in device pixels. The launcher moves and
    // stretches the entire pill, including its shadow, with one transform.
    constexpr int pad = pillPadding;
    const auto box = bounds.adjusted(-pad, -pad, pad, pad);
    const double scale = p.device()->devicePixelRatioF();
    static QCache<QString, QImage> cache(4096);
    const auto key = QStringLiteral("%1x%2@%3").arg(bounds.width()).arg(bounds.height()).arg(scale);
    QImage mask;
    if (auto *cached = cache.object(key)) {
        mask = *cached;
    } else {
        mask = QImage(box.size() * scale, QImage::Format_ARGB32_Premultiplied);
        if (mask.isNull()) return;
        static const Penumbra contact(1.7), diffuse(5.2);
        const double r = bounds.height() * .5;
        for (int y = 0; y < mask.height(); ++y) {
            const double dy = (y + .5) / scale - pad - r;
            auto *row = reinterpret_cast<QRgb *>(mask.scanLine(y));
            for (int x = 0; x <= (mask.width() - 1) / 2; ++x) {
                const double dx = std::max(0., pad + r - (x + .5) / scale);
                const auto distance = [&](double v) { return std::sqrt(dx * dx + v * v) - r; };
                const auto alpha = contact.at(distance(dy - 1)) + diffuse.at(distance(dy - 4));
                row[x] = row[mask.width() - 1 - x] = qRgba(0, 0, 0, qRound(255 * alpha));
            }
        }
        cache.insert(key, new QImage(mask), std::max(1, int(mask.sizeInBytes() / 1024)));
    }
    p.save();
    p.setOpacity(p.opacity() * (dark ? 1. : .72));
    p.drawImage(box, mask);
    p.restore();
}

QImage Appearance::Detail::cardShadow(QSize face, double scale) {
    const int pad = qCeil(padding * scale);
    const QSize size = face + QSize(2 * pad, 2 * pad);
    if (face.isEmpty() || scale <= 0 || qint64(size.width()) * size.height() > 12000000) {
        return {};
    }
    // A rounded rectangle has straight, translation-invariant edges. Rasterize
    // the two Gaussian profiles only on a small tile and stretch its center.
    const int span=2*qCeil((Appearance::radius+27)*scale)+4;
    if(face.width()>span && face.height()>span) {
        static QCache<int,QImage> tiles(8);
        const int key=qRound(scale*10000);
        if(!tiles.contains(key))tiles.insert(key,new QImage(cardShadow(QSize(span,span),scale)));
        const auto &tile=*tiles.object(key);
        QImage result(size,QImage::Format_ARGB32_Premultiplied);
        if(result.isNull() || tile.isNull())return {};
        result.fill(Qt::transparent);
        QPainter p(&result);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        const int cut=pad+span/2-1;
        const int xs[]={0,cut,size.width()-cut,size.width()};
        const int ys[]={0,cut,size.height()-cut,size.height()};
        const int ts[]={0,cut,tile.width()-cut,tile.width()};
        for(int y=0;y<3;++y)for(int x=0;x<3;++x){
            if(x==1&&y==1)continue;
            p.drawImage(QRect(xs[x],ys[y],xs[x+1]-xs[x],ys[y+1]-ys[y]),tile,
                        QRect(ts[x],ts[y],ts[x+1]-ts[x],ts[y+1]-ts[y]));
        }
        p.end();
        return result;
    }
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    if (img.isNull()) {
        return {};
    }
    img.fill(Qt::transparent);
    const double hx = face.width() / (2 * scale), hy = face.height() / (2 * scale);
    const double r = std::min({double(Appearance::radius), hx, hy});
    static const Penumbra nearLayer(18), farLayer(27.95);
    // Sample the two Gaussian falloffs along the rounded rectangle's normal.
    // Only the exterior needs to be visited. The field is symmetric in X.
    for (int y = 0; y < img.height(); ++y) {
        const double py = (y + .5 - pad) / scale - hy;
        auto *row = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x <= (img.width() - 1) / 2; ++x) {
            const double dx = r - (x + .5 - pad) / scale;
            auto distance = [&](double offset) {
                const double dy = std::abs(py - offset) - hy + r;
                return (dx > 0 && dy > 0 ? std::sqrt(dx * dx + dy * dy) : std::max(dx, dy)) - r;
            };
            const double d = distance(0);
            if (d <= 0) {
                break;
            }
            const double a = nearLayer.at(distance(16.5)), b = farLayer.at(distance(26.4));
            const int alpha = qRound(255 * (a + b - a * b) * std::min(1., d * scale));
            row[x] = row[img.width() - 1 - x] = qRgba(0, 0, 0, alpha);
        }
    }
    return img;
}
