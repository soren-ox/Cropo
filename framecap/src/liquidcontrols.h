#pragma once
#include "appearance.h"
#include <QCheckBox>
#include <QSlider>
#include <array>

class LiquidSwitch final : public QCheckBox {
  public:
    explicit LiquidSwitch(const QString &title, QWidget *parent = nullptr);

  protected:
    bool hitButton(const QPoint &p) const override;
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void paintEvent(QPaintEvent *) override;

  private:
    void animate();
    void resetDrag();
    bool held_ = false, dragging_ = false;
    double startX_ = 0, origin_ = 0, lastX_ = 0, velocity_ = 0;
    QElapsedTimer sample_;
    SpringValue position_{0, 0, 0}, open_{0, 0, 0};
    Appearance::FrameTrack clock_;
};

class LiquidSlider final : public QSlider {
  public:
    explicit LiquidSlider(const QString &title, QWidget *parent = nullptr);

  protected:
    bool event(QEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void paintEvent(QPaintEvent *) override;

  private:
    // Right-aligned units, tens and hundreds for the 0–100 controls.
    struct Reel {
        int digit = 0;
        double position = 0, from = 0, travel = 0;
        double elapsed = 0, duration = 0;
        bool rolling = false, carried = false, entering = false;
    };
    std::array<Reel, 3> reels_;
    void setCounter(int oldValue, int newValue);
    void settleCounter();
    bool advanceCounter(double dt);
    void paintCounter(QPainter &, double motion) const;
    void animate();
    void seek(double x);
    QRectF track() const;
    double offset_ = 0;
    SpringValue position_{0, 0, 0}, open_{0, 0, 0};
    Appearance::FrameTrack clock_;
};
