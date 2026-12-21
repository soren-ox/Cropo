#pragma once
#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QWidget>

// Transient view of pre-action pixels. The document and the clipboard always
// receive the clean image, independent of the animation's progress.
class ScanWave : public QWidget {
  public:
    static ScanWave *reveal(QWidget *host, const QImage &frozen, QPointF localOrigin,
                            double maxRadius = 0, double bandLogical = 0);
    void syncClock(QElapsedTimer clock) {
        clock_ = clock;
        frameElapsed_ = -1;
        if (timer_.isActive()) timer_.start();
    }
    void setRunning(bool on);
    void complete();

  protected:
    explicit ScanWave(QWidget *host);
    void paintEvent(QPaintEvent *) override;
    void hideEvent(QHideEvent *) override;
    void showEvent(QShowEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

  private:
    enum Mode { Waiting, Resolve, Entrance };
    Mode mode_ = Waiting;
    void source(const QImage &image, QRectF area);
    void advance();
    void renderBand(bool opening, double u, double band, double radius, double motion);
    double duration() const;
    QTimer timer_;
    QElapsedTimer clock_;
    qint64 frameElapsed_ = -1;
    QRectF area_;
    QPointF origin_;
    double end_ = 0, band_ = 0;
    QImage initial_, sharp_, soft_, wave_;
};

class ScanLight final : public ScanWave {
  public:
    explicit ScanLight(QWidget *parent) : ScanWave(parent) {}
};
