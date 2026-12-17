#pragma once
#include <QImage>
#include <QRectF>
namespace Appearance::Detail {
// Coordinates are logical and local to the parent plate.
QImage lensPatch(const QImage &plate, QRectF rect, double radius, double magnify=1.04);
}
