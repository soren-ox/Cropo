#include "appearance_clock.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Appearance {
class FrameClock final : public QObject {
  public:
    explicit FrameClock(QObject *parent) : QObject(parent) {
        timer_.setObjectName("cropoAnimationClock");
        timer_.setParent(this);
        timer_.setSingleShot(true);
        timer_.setTimerType(Qt::PreciseTimer);
        connect(&timer_, &QTimer::timeout, this, [this] { tick(); });
    }

    void start(FrameTrack *track) {
        active_.insert(track);
        if (!timer_.isActive() && !ticking_) {
            clock_.start();
            last_ = 0;
            double refresh = 60.;
            for (const auto *screen : QGuiApplication::screens()) {
                refresh = std::max(refresh, screen->refreshRate());
            }
            period_ = 1e9 / std::clamp(refresh, 60., 360.);
            deadline_ = period_;
            schedule();
        }
    }

    void stop(FrameTrack *track) {
        active_.remove(track);
        if (active_.isEmpty()) {
            timer_.stop();
        }
    }

  private:
    void schedule() {
        const auto remaining = deadline_ - clock_.nsecsElapsed();
        timer_.start(std::max(1, int(std::ceil(remaining / 1e6))));
    }

    void tick() {
        ticking_ = true;
        const auto now = clock_.nsecsElapsed();
        const double dt = std::min(0.25, (now - last_) / 1e9);
        last_ = now;
        const auto tracks = active_;
        for (auto *track : tracks) {
            if (active_.contains(track)) {
                const auto step = track->step_;
                step(dt);
            }
        }
        ticking_ = false;
        if (!active_.isEmpty()) {
            deadline_ += period_;
            if (deadline_ < now) {
                deadline_ += period_ * std::ceil((now - deadline_) / period_);
            }
            schedule();
        }
    }

    QTimer timer_;
    QElapsedTimer clock_;
    QSet<FrameTrack *> active_;
    bool ticking_ = false;
    qint64 last_ = 0;
    double period_ = 0;
    double deadline_ = 0;
};

namespace {
QPointer<FrameClock> clock;
}

FrameTrack::~FrameTrack() {
    stop();
}
void FrameTrack::setStep(std::function<void(double)> step) {
    step_ = std::move(step);
}
void FrameTrack::start() {
    if (active_ || !step_) {
        return;
    }
    if (!clock) {
        clock = new FrameClock(qApp);
    }
    active_ = true;
    clock->start(this);
}
void FrameTrack::stop() {
    if (active_) {
        active_ = false;
        if (clock) {
            clock->stop(this);
        }
    }
}
} // namespace Appearance
