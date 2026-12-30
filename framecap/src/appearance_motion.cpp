#include "appearance_internal.h"
#include "appearance_shadow.h"
#include <QApplication>
#include <QAbstractNativeEventFilter>
#include <QCursor>
#include <QDynamicPropertyChangeEvent>
#include <QPointer>
#include <QMouseEvent>
#include <algorithm>
#include <cmath>
#include <windows.h>

namespace {
using Appearance::Detail::EntranceEffect;
using Appearance::Detail::nativeBackdrop;
double entranceOpacity(double progress, bool selector) {
    const double value = std::clamp(progress, 0.08, 1.);
    return selector ? 1 - (1 - value) * (1 - value) : value;
}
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
                const bool selector = state.effect && state.effect->isSelector();
                state.spring.advance(dt, selector ? Appearance::Motion::selectOpen
                                                  : Appearance::Motion::entrance);
                surface->setWindowOpacity(entranceOpacity(state.spring.value, selector));
                if (state.effect) {
                    // Select labels arrive in order. Invalidate their cached
                    // source only until all rows have reached full opacity.
                    if (selector && state.effect->progress() < 1) surface->update();
                    state.effect->setProgress(state.spring.value);
                }
                const auto options = Appearance::options();
                if (state.spring.settled() || options.reducedMotion ||
                    (selector && (state.spring.value >= 1 || options.highContrast))) {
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
            auto *w = QWidget::find(WId(msg->hwnd));
            if (w && w->property("nativeSurface").toBool()) {
                Appearance::Detail::setMovingGlass(w, msg->message == WM_ENTERSIZEMOVE);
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
        if (event->type() == QEvent::DynamicPropertyChange &&
            static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "smokedGlass") {
            // Retint the last refracted frame immediately. Reject any plate
            // still being composed with the old tint, keeping the live tile.
            w->setProperty("patchEpoch", w->property("patchEpoch").toUInt() + 1);
            w->setProperty("liquidPlate", QVariant());
            w->update();
        }
        if ((event->type() == QEvent::MouseMove || event->type() == QEvent::Enter ||
             event->type() == QEvent::Leave) && !w->property("movingGlass").toBool() &&
            w->property("gpuEdge").toBool() && !Appearance::options().reducedMotion) {
            // Wake an idle specular highlight without restarting a pending frame.
            auto *clock = w->findChild<QTimer *>("cardRefresh", Qt::FindDirectChildrenOnly);
            if (clock && clock->isActive() && clock->remainingTime() > 12) clock->start(8);
        }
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
                    (w->property("liquidGeometry").isValid() || w->property("movingGlass").toBool()) &&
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
                const bool moving = w->property("movingGlass").toBool();
                // Coalesce input bursts. A move can only bring the deadline
                // forward, never push an already scheduled frame back.
                if (moving && event->type() == QEvent::Move) {
                    const auto last = w->property("dragFrameTime").value<QElapsedTimer>();
                    const auto delta = w->pos() - w->property("liquidGeometry").toRect().topLeft();
                    const bool jump = delta.manhattanLength() > Appearance::Detail::dragMargin;
                    constexpr int minFrameMs = 9;
                    const int due = !last.isValid() || jump ? 0
                        : std::max(0, minFrameMs - int(last.elapsed()));
                    // An expired Windows timer may still be waiting behind
                    // input. Post an immediate tick once for a large reversal.
                    if (!clock->isActive() || clock->remainingTime() > due ||
                        (!due && clock->interval() != 0)) clock->start(due);
                } else {
                    Appearance::Detail::releasePatch(w);
                    w->update();
                    clock->start(moving ? 0 : 24);
                }
            }
        }
        if (event->type() == QEvent::Show && !Appearance::options().reducedMotion &&
            !(Appearance::options().highContrast && w->objectName() == "comboOptions")) {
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
            w->setWindowOpacity(entranceOpacity(state.spring.value, state.effect->isSelector()));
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
