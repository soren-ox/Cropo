#pragma once
#include "appearance.h"
#include <QQuaternion>

class LauncherTabs;

// The viewfinder only samples the launcher's already processed card.
class CaptureStudy final : public QWidget {
    Q_OBJECT
  public:
    explicit CaptureStudy(QWidget *parent);
    void setAbout(bool open);
    static constexpr int W = 620, H = 430;
    LauncherTabs *tabs() const { return tabs_; }
  signals:
    void activated();

  protected:
    void showEvent(QShowEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void hideEvent(QHideEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

  private:
    void aim(QPointF point, bool inside);
    void cancelGesture();
    bool hitsLogo(QPointF point) const;
    void paintLogo(QPainter &, const QQuaternion &, double lift);
    QRectF finder() const;
    LauncherTabs *tabs_;
    QImage orbit_;
    qint64 toolsKey_ = 0;
    QImage toolsPatch_;
    QQuaternion cachedRotation_;
    double cachedLift_ = 0;
    bool pressed_ = false, about_ = false, dragging_=false;
    QPointF start_,last_;
    QQuaternion orientation_;
    QVector3D momentum_;
    QElapsedTimer dragTime_;
    void rotateTo(QPointF);
    SpringValue x_{0, 0, 0}, y_{0, 0, 0}, active_{0, 0, 0}, scale_{0, 0, 0};
    Appearance::FrameTrack animation_;
};
