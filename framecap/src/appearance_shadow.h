#pragma once
#include <QImage>

class QWidget;

namespace Appearance::Detail {
// The halo has its own transparent surface. The real HWND and its hit test
// remain exactly the size of the card.
void attachCardShadow(QWidget *surface);
QImage cardShadow(QSize face, double scale);
} // namespace Appearance::Detail
