#pragma once
#include "cropo-mark.h"
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPixmap>

// The shell icon keeps the original white-on-carbon treatment. Use the
// same contours, without the tile, for the interactive graphite sculpture.
inline QImage cropoIconImage(int pixels) {
    const int n = std::max(256, pixels);
    QImage image(n, n, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(n / 1024., n / 1024.);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#202529"));
        p.drawRoundedRect(QRectF(0, 0, 1024, 1024), 222, 222);
        p.fillPath(cropoMark(), Qt::white);
    }
    return image.scaled(pixels,pixels,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
}
inline QIcon cropoApplicationIcon() {
    static const QIcon icon = [] {
        QIcon result;
        for (int size : {16, 20, 24, 32, 40, 48, 64, 128, 256})
            result.addPixmap(QPixmap::fromImage(cropoIconImage(size)));
        return result;
    }();
    return icon;
}