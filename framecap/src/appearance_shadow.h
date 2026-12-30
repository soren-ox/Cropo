#pragma once
#include <QImage>

class QWidget;
class QPainter;

namespace Appearance::Detail {
inline constexpr int pillPadding = 17;
// The halo has its own transparent surface. The real HWND and its hit test
// remain exactly the size of the card.
void attachCardShadow(QWidget *surface);
void drawPillShadow(QPainter &p, const QRect &bounds, bool dark);
QImage cardShadow(QSize face, double scale);
} // namespace Appearance::Detail
