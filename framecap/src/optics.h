#pragma once
#include <QImage>
#include <QRect>

namespace Optics {
enum class Backend { Preferred, Software };
// Card uses a curved viewport and a small Gaussian footprint. Control lenses
// keep their sharp texture so that the underlying track bends while dragging.
enum class Profile { Control, Card, Thumb };
QImage render(const QImage &source, const QRect &content, QSize output, double radius,
              bool strongLens, bool *hardware = nullptr, Backend backend = Backend::Preferred,
              Profile profile = Profile::Control, double scale = 1);
} // namespace Optics
