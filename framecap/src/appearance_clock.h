#pragma once

#include <functional>

namespace Appearance {
// A track is registered only while it has work. It keeps its own spring state
// and receives the same monotonic dt as every other active track.
class FrameTrack {
  public:
    FrameTrack() = default;
    ~FrameTrack();
    FrameTrack(const FrameTrack &) = delete;
    FrameTrack &operator=(const FrameTrack &) = delete;
    void setStep(std::function<void(double)> step);
    void start();
    void stop();
    bool isActive() const {
        return active_;
    }

  private:
    friend class FrameClock;
    std::function<void(double)> step_;
    bool active_ = false;
};
} // namespace Appearance
