#include "control_lens.h"
#include <QCache>
#include <QVector>
#include <cmath>
#include <algorithm>
namespace Appearance::Detail {
QImage lensPatch(const QImage &plate,QRectF rect,double radius,double magnify) {
    if (plate.isNull() || rect.isEmpty() || !(magnify > 0)) return {};
    const double scale=plate.devicePixelRatio();
    const int w=qRound(rect.width()*scale),h=qRound(rect.height()*scale);
    if(w<2||h<2||w>32000||h>32000||qint64(w)*h>600000)return {};
    if (plate.format() != QImage::Format_ARGB32_Premultiplied &&
        plate.format() != QImage::Format_RGB32) {
        return lensPatch(plate.convertToFormat(QImage::Format_ARGB32_Premultiplied),
                         rect, radius, magnify);
    }
    const int left=qRound(rect.left()*scale),top=qRound(rect.top()*scale);
    const double r=std::min({w*.5,h*.5,radius*scale});
    const auto key=QString("%1/%2/%3/%4/%5").arg(w).arg(h).arg(qRound(r*4)).arg(qRound(magnify*100)).arg(qRound(scale*100));
    struct Sample {qint16 x,y,mirrorX,mirrorY; quint8 weight;};
    static QCache<QString,QVector<Sample>> cache(16384);
    auto *field=cache.object(key);
    if(!field){
        field=new QVector<Sample>(w*h);
        const double rim=std::max(1.,r*.56);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
            const double px=x+.5-w*.5,py=y+.5-h*.5;
            const double qx=std::abs(px)-w*.5+r,qy=std::abs(py)-h*.5+r;
            const double u=std::max(0.,qx),v=std::max(0.,qy),len=std::sqrt(u*u+v*v);
            const double d=r-len-std::min(0.,std::max(qx,qy));
            const double t=std::clamp(1.-d/rim,0.,1.);
            const double nx=std::copysign(u,px)/std::max(.01,len),ny=std::copysign(v,py)/std::max(.01,len);
            const double bend=r*.51*t*t;
            const double mirror=std::max(0.,d)+scale*(2.+4.*t);
            (*field)[y*w+x]={qint16(qRound(px/magnify+w*.5-.5-nx*bend)),qint16(qRound(py/magnify+h*.5-.5-ny*bend)),
                qint16(qRound(x+nx*mirror)),qint16(qRound(y+ny*mirror)),quint8(qRound(112*t*t))};
        }
        cache.insert(key,field,std::max(1,int(field->size()*sizeof(Sample)/1024)));
    }
    QImage out(w,h,QImage::Format_ARGB32_Premultiplied);
    if (out.isNull()) return {};
    const auto *bits = plate.constBits();
    const auto stride = plate.bytesPerLine();
    const int endX = plate.width() - 1, endY = plate.height() - 1;
    const auto sample = [&](int x, int y) {
        const auto *line = bits + stride * std::clamp(y + top, 0, endY);
        return reinterpret_cast<const QRgb *>(line)[std::clamp(x + left, 0, endX)];
    };
    auto *dst = reinterpret_cast<QRgb *>(out.bits());
    const auto *samples = field->constData();
    for(int y=0;y<h;++y){
        for(int x=0;x<w;++x){
            const auto &a = *samples++;
            const auto c=sample(a.x,a.y);
            if(!a.weight){*dst++=c;continue;}
            const auto b=sample(a.mirrorX,a.mirrorY);
            // Independently interpolate pairs of premultiplied colour channels.
            constexpr unsigned lanes = 0x00ff00ffu;
            const auto rb = (c & lanes) * (256 - a.weight) + (b & lanes) * a.weight;
            const auto ag = ((c >> 8) & lanes) * (256 - a.weight) +
                            ((b >> 8) & lanes) * a.weight;
            *dst++ = ((rb >> 8) & lanes) | (ag & (lanes << 8));
        }
    }
    out.setDevicePixelRatio(scale);
    return out;
}
}
