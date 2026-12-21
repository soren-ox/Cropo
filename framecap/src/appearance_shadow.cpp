#include "appearance_shadow.h"
#include "appearance.h"
#include <QEvent>
#include <QTimer>
#include <QDynamicPropertyChangeEvent>
#include <QCache>
#include <QPainter>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <windows.h>

namespace {
constexpr int padding = 100;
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
        // Grow only the opacity of an already aligned native shadow. Avoid a
        // full-strength shadow popping in on the last frame of the entrance.
        fade_.setStep([this](double dt) {
            elapsed_ += dt;
            const auto opts=Appearance::options();
            if (!halo_ || !IsWindow(halo_) || GetWindowLongPtrW(halo_,GWLP_USERDATA)!=
                  reinterpret_cast<LONG_PTR>(this) || !IsWindowVisible(halo_) ||
                  opts.transparency<=0) {
                clear();
                return;
            }
            const double t=std::min(1.,elapsed_ / std::max(.001,.110*opts.motion));
            const BYTE level=BYTE(qRound(255*(1-std::pow(1-t,3.))));
            if (!present(position_,level)) {
                clear();
                return;
            }
            if (level==255) stopFade();
        });
    }
    ~CardShadow() override { clear(); }

  private:
    HWND halo_ = nullptr;
    QSize size_;
    POINT position_{};
    double dpr_ = 0;
    bool pending_=false;
    Appearance::FrameTrack fade_;
    // The bitmap is identical on every fade tick. Keep one selected DIB
    // for the duration of the animation and vary only SourceConstantAlpha.
    HDC fadeDC_ = nullptr;
    HBITMAP fadeBitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    SIZE bitmapSize_{};
    double elapsed_=0;
    bool animateNext_=false;
    void stopFade(){
        fade_.stop();
        if (oldBitmap_ && oldBitmap_ != HGDI_ERROR) SelectObject(fadeDC_, oldBitmap_);
        if (fadeDC_) DeleteDC(fadeDC_);
        if (fadeBitmap_) DeleteObject(fadeBitmap_);
        fadeDC_ = nullptr;
        fadeBitmap_ = nullptr;
        oldBitmap_ = nullptr;
        elapsed_=0;
        animateNext_=false;
    }

    void clear() {
        stopFade();
        if (halo_ && IsWindow(halo_) && GetWindowLongPtrW(halo_, GWLP_USERDATA) ==
                                          reinterpret_cast<LONG_PTR>(this)) {
            DestroyWindow(halo_);
        }
        halo_ = nullptr;
        size_ = {};
    }
    bool eventFilter(QObject *target, QEvent *e) override {
        switch (e->type()) {
        case QEvent::Destroy:
        case QEvent::WinIdChange:
        case QEvent::Hide:
            clear();
            break;
        case QEvent::DynamicPropertyChange: {
            auto key=static_cast<QDynamicPropertyChangeEvent*>(e)->propertyName();
            if(key!="entranceAnimating" && key!="captureExcluded")break;
            if(key=="entranceAnimating" && !target->property("entranceAnimating").toBool())
                animateNext_=!Appearance::options().reducedMotion;
            [[fallthrough]];
        }
        case QEvent::Show:
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::DevicePixelRatioChange:
        case QEvent::WindowStateChange:
        case QEvent::ZOrderChange:
        case QEvent::Paint: {
            auto *w=static_cast<QWidget*>(target);
            if ((w->windowType()!=Qt::Dialog && w->windowType()!=Qt::Popup) ||
                !w->isVisible() || w->isMinimized() || w->property("captureExcluded").isValid() ||
                Appearance::options().transparency<=0 || w->property("entranceAnimating").toBool()) {
                if(halo_ || animateNext_)clear();
                break;
            }
            if(w->internalWinId())
                sync(reinterpret_cast<HWND>(w->internalWinId()),w->devicePixelRatioF());
            // Win32 can report the previous physical rectangle until WM_WINDOWPOSCHANGED
            // unwinds, particularly for a DPI transition or a rapid resize.
            if(e->type()!=QEvent::Paint && !pending_){
                pending_=true;
                QTimer::singleShot(0,this,[this,w]{
                    pending_=false;
                    if((w->windowType()==Qt::Dialog || w->windowType()==Qt::Popup)
                       && w->isVisible() && w->internalWinId() && !w->isMinimized()
                       && !w->property("entranceAnimating").toBool()
                       && !w->property("captureExcluded").isValid()
                       && Appearance::options().transparency>0)
                         sync(reinterpret_cast<HWND>(w->internalWinId()),w->devicePixelRatioF());
                });
            }
            break;
        }
        default:
            break;
        }
        return false;
    }
    void sync(HWND owner, double scale) {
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
        if (halo_ && size_ == face && dpr_ == scale) {
            if (pos.x != position_.x || pos.y != position_.y) {
                if(!SetWindowPos(halo_,nullptr,pos.x,pos.y,0,0,
                                 SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOSIZE)){clear();return;}
                position_ = pos;
            }
            if(!IsWindowVisible(halo_))ShowWindow(halo_,SW_SHOWNOACTIVATE);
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
        const auto image = Appearance::Detail::cardShadow(face, scale);
        const bool startFade=animateNext_ && !fade_.isActive();
        stopFade();
        if (image.isNull() || !prepare(image) || !present(pos, startFade ? 0 : 255)) {
            clear();
            return;
        }
        size_ = face;
        dpr_ = scale;
        position_ = pos;
        ShowWindow(halo_, SW_SHOWNOACTIVATE);
        if(startFade) {
            fade_.start();
        } else {
            stopFade();
        }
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
        fadeDC_ = CreateCompatibleDC(nullptr);
        if (!fadeDC_) return false;
        void *bits = nullptr;
        fadeBitmap_ = CreateDIBSection(fadeDC_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!fadeBitmap_ || !bits) return false;
        std::memcpy(bits, image.constBits(), image.sizeInBytes());
        oldBitmap_ = SelectObject(fadeDC_, fadeBitmap_);
        bitmapSize_ = {image.width(), image.height()};
        return oldBitmap_ && oldBitmap_ != HGDI_ERROR;
    }
    bool present(POINT at, BYTE level) {
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, level, AC_SRC_ALPHA};
        return fadeDC_ && UpdateLayeredWindow(halo_, nullptr, &at, &bitmapSize_, fadeDC_,
                                              &origin, 0, &blend, ULW_ALPHA);
    }
};
} // namespace

void Appearance::Detail::attachCardShadow(QWidget *surface) {
    new CardShadow(surface);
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
