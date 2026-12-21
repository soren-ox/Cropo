#include "appearance_internal.h"
#include "appearance_shadow.h"
#include <QApplication>
#include <QAbstractNativeEventFilter>
#include <QCursor>
#include <QPointer>
#include <QMouseEvent>
#include <algorithm>
#include <cmath>
#include <windows.h>

namespace {
using Appearance::Detail::EntranceEffect;
using Appearance::Detail::nativeBackdrop;
class SurfaceMotion : public QObject, public QAbstractNativeEventFilter {
  public:
    explicit SurfaceMotion(QObject *parent) : QObject(parent) {
        qApp->installNativeEventFilter(this);
        timer_.setStep([this](double dt) {
            for (auto it = surfaces_.begin(); it != surfaces_.end();) {
                auto *surface = it.key();
                auto &state = it.value();
                if (!surface->isVisible()) {
                    finish(surface, state);
                    it = surfaces_.erase(it);
                    continue;
                }
                state.spring.advance(dt, Appearance::Motion::entrance);
                surface->setWindowOpacity(std::clamp(state.spring.value, 0.08, 1.0));
                if (state.effect) {
                    state.effect->setProgress(state.spring.value);
                }
                if (state.spring.settled() || Appearance::options().reducedMotion) {
                    finish(surface, state);
                    it = surfaces_.erase(it);
                } else {
                    ++it;
                }
            }
            if (surfaces_.isEmpty()) {
                timer_.stop();
            }
        });
    }
    ~SurfaceMotion() override {
        qApp->removeNativeEventFilter(this);
    }
    void forget(QWidget *w) {
        surfaces_.remove(w);
        if (surfaces_.isEmpty()) {
            timer_.stop();
        }
    }
    bool nativeEventFilter(const QByteArray &, void *message, qintptr *) override {
        const auto *msg = static_cast<MSG *>(message);
        if (msg->message == WM_ENTERSIZEMOVE || msg->message == WM_EXITSIZEMOVE) {
            // Windows owns a nested message loop during startSystemMove().
            // Sampling the desktop inside it repeatedly changes capture affinity.
            auto *w = QWidget::find(WId(msg->hwnd));
            if (w && w->property("nativeSurface").toBool()) {
                const bool moving = msg->message == WM_ENTERSIZEMOVE;
                w->setProperty("movingGlass", moving);
                auto *clock = w->findChild<QTimer *>("cardRefresh", Qt::FindDirectChildrenOnly);
                if (clock && moving) clock->stop();
                if (clock && !moving && w->isVisible() && Appearance::options().transparency > 0)
                    clock->start(0);
            }
        }
        if (msg->message == WM_SETTINGCHANGE || msg->message == WM_THEMECHANGED ||
            msg->message == WM_DWMCOMPOSITIONCHANGED) {
            Appearance::refreshSystemOptions();
            for (auto *w : QApplication::topLevelWidgets()) {
                if (w->property("nativeSurface").toBool()) {
                    nativeBackdrop(w);
                    w->update();
                }
            }
        }
        return false;
    }

  protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        // Installed only on registered surfaces, never on the global event queue.
        auto *w = qobject_cast<QWidget *>(object);
        if (!w) return false;
        if (event->type() == QEvent::Show || event->type() == QEvent::Resize ||
            event->type() == QEvent::WinIdChange ||
            event->type() == QEvent::DevicePixelRatioChange) {
            nativeBackdrop(w);
        }
        if (event->type() == QEvent::Show && !qobject_cast<RoundedDialog *>(w)) {
            Appearance::Detail::preparePatch(w);
        } else if (event->type() == QEvent::Hide ||
                   ((event->type() == QEvent::Move || event->type() == QEvent::Resize ||
                     event->type() == QEvent::DevicePixelRatioChange) &&
                    w->property("liquidGeometry").isValid() &&
                    (w->geometry() != w->property("liquidGeometry").toRect() ||
                     event->type() == QEvent::DevicePixelRatioChange))) {
            auto *clock = w->findChild<QTimer *>("cardRefresh", Qt::FindDirectChildrenOnly);
            if (event->type() == QEvent::Hide || !clock) {
                if (event->type() == QEvent::Hide) w->setProperty("movingGlass", QVariant());
                Appearance::Detail::releasePatch(w);
                if (clock) {
                    clock->stop();
                }
            } else if (w->isVisible() && Appearance::options().transparency > 0) {
                // During a system drag transmit the live desktop immediately.
                // A frozen texture would otherwise move with the card until release.
                // Invalidate once, not on every move in the native resize loop.
                if (w->property("glassFingerprint").isValid()) {
                    w->setProperty("glassFingerprint", QVariant());
                    w->setProperty("liquidEdge", QVariant());
                    w->setProperty("liquidPlate", QVariant());
                    w->update();
                }
                // Coalesce programmatic moves as well. Native drags resume at WM_EXITSIZEMOVE.
                if (!w->property("movingGlass").toBool()) clock->start(24);
            }
        }
        if (event->type() == QEvent::Show && !Appearance::options().reducedMotion) {
            auto it = surfaces_.find(w);
            if (it == surfaces_.end()) {
                QPointF origin(0.5, 0.5);
                auto source=w->property("growthSource").toRect();
                if(qobject_cast<QMenu *>(w) || source.isValid()) {
                    const auto point=w->mapFromGlobal(source.isValid()?source.center():QCursor::pos());
                    const double u=point.x()/double(std::max(1,w->width()));
                    const double v=point.y()/double(std::max(1,w->height()));
                    if((u<0||u>1) && v>.04 && v<.96)
                        origin={u<.5?0.:1.,std::clamp(v,.08,.92)};
                    else origin={std::clamp(u,.08,.92),v>.5?1.:0.};
                }
                it = surfaces_.insert(w, {SpringValue{1 - .88 * Appearance::options().motion, 0, 1},
                                          new EntranceEffect(w, origin)});
            } else {
                it->spring.target = 1;
            }
            auto &state = it.value();
            w->setGraphicsEffect(state.effect);
            state.effect->setProgress(state.spring.value);
            w->setWindowOpacity(state.spring.value);
            w->setProperty("entranceAnimating", true);
            if (!timer_.isActive()) {
                timer_.start();
            }
        }
        if (event->type() == QEvent::Hide || event->type() == QEvent::Destroy) {
            auto it = surfaces_.find(w);
            if (it != surfaces_.end()) {
                if (event->type() != QEvent::Destroy) {
                    finish(w, it.value());
                }
                surfaces_.erase(it);
            }
            if (event->type() != QEvent::Destroy) {
                w->setWindowOpacity(1);
            }
            if (surfaces_.isEmpty()) {
                timer_.stop();
            }
        }
        return false;
    }

  private:
    struct State {
        SpringValue spring;
        QPointer<EntranceEffect> effect;
    };
    void finish(QWidget *w, State &state) {
        w->setWindowOpacity(1);
        w->setGraphicsEffect(nullptr);
        state.effect = nullptr;
        w->setProperty("entranceAnimating", false);
    }
    QHash<QWidget *, State> surfaces_;
    Appearance::FrameTrack timer_;
};
} // namespace

void Appearance::Detail::registerSurface(QWidget *w) {
    attachCardShadow(w);
    w->setMouseTracking(true);
    w->setProperty("nativeSurface", true);
    w->setProperty("entranceAnimating", false);
    static QPointer<SurfaceMotion> motion;
    if (!motion) {
        motion = new SurfaceMotion(qApp);
    }
    w->installEventFilter(motion);
    QObject::connect(w, &QObject::destroyed, motion, [guard = QPointer<SurfaceMotion>(motion), w] {
        if (guard) {
            guard->forget(w);
        }
    });
}

void SpringValue::advance(double dt, Appearance::Motion::SpringProfile profile) {
    const auto [response, damping] = profile;
    // Exact damped spring; reversal retains velocity and has no frame-step drift.
    const double omega = 2 * 3.141592653589793 / response;
    const double delta = value - target;
    if (damping < 1) {
        const double a = damping * omega, b = omega * std::sqrt(1 - damping * damping),
                     c = (velocity + a * delta) / b, decay = std::exp(-a * dt);
        const double wave = delta * std::cos(b * dt) + c * std::sin(b * dt);
        value = target + decay * wave;
        velocity = decay * ((-delta * b * std::sin(b * dt) + c * b * std::cos(b * dt)) - a * wave);
        return;
    }
    const double c = velocity + omega * delta, decay = std::exp(-omega * dt);
    value = target + (delta + c * dt) * decay;
    velocity = (velocity - omega * c * dt) * decay;
}
bool SpringValue::settled() const {
    return std::abs(value - target) < 0.002 && std::abs(velocity) < 0.02;
}
