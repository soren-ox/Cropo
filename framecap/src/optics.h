#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QRect>
#include <memory>

struct HDC__;

namespace Optics {
enum class Backend { Preferred, Software, Warm };
// Card uses a curved viewport and a small Gaussian footprint. Control lenses
// keep their sharp texture so that the underlying track bends while dragging.
enum class Profile { Control, Card, Thumb };

// One local desktop texture per live surface. All DC and immediate context
// calls are made by the GUI thread. Only the filtered card crosses into Qt.
class CardTexture {
  public:
    CardTexture();
    ~CardTexture();
    static void warmUp();
    HDC__ *beginCopy(QSize size);
    bool endCopy();
    QImage render(QRect crop, QSize output, double radius, double sigma, QPointF light);

  private:
    struct State;
    void discard();
    QElapsedTimer retry_;
    std::unique_ptr<State> state_;
};
QImage render(const QImage &source, const QRect &content, QSize output, double radius,
              bool strongLens, bool *hardware = nullptr, Backend backend = Backend::Preferred,
              Profile profile = Profile::Control, double scale = 1);
} // namespace Optics
