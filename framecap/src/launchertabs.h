#pragma once
#include "appearance.h"
#include <array>

// Native buttons retain shortcuts, tab order and accessibility. The lens,
// content and elastic bar share a single coordinate system and frame clock.
class LauncherTabs final : public QWidget {
  public:
    explicit LauncherTabs(QWidget *parent);
    enum Item { Capture, Record, Paste, History };
    void select(Item item);
    QPushButton *button(int i) const { return buttons_.at(i); }

  protected:
    bool eventFilter(QObject *, QEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void hideEvent(QHideEvent *) override;

  private:
    void refreshTone();
    void retarget(double position, double pull);
    void release(int index);
    void step(double dt);
    void reset();
    int hit(QPointF position) const;
    std::array<QPushButton *, 4> buttons_{};
    std::array<QPixmap, 4> accent_{}, normal_{};
    bool smoked_ = false;
    int selected_ = 0, pressed_ = -1, keyboard_ = -1;
    bool dragging_ = false;
    QPointF origin_;
    QElapsedTimer raised_;
    SpringValue x_, lift_, zoom_, pull_;
    Appearance::FrameTrack motion_;
    qint64 plateKey_ = 0;
    QImage patch_;
};
