#pragma once
#include "appearance.h"
#include <QProcess>
#include <QTimer>
#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>

QString recordingBackendPath();
QStringList recordingArguments(QRect area, const QString &temporary, bool synthetic = false);
class Recorder : public QObject {
    Q_OBJECT
  public:
    enum State { Idle, Starting, Recording, Stopping };
    Q_ENUM(State)
    explicit Recorder(QObject *parent = nullptr);
    ~Recorder() override;
    bool start(QRect area, QString output, QString *error, bool synthetic = false);
    void stop();
    State state() const {
        return state_;
    }
    QRect area() const {
        return area_;
    }
    QString outputPath() const {
        return output_;
    }
    qint64 elapsedMs() const {
        return elapsed_.isValid() ? elapsed_.elapsed() : 0;
    }
  signals:
    void stateChanged();
    void saved(QString path);
    void failed(QString message);

  private:
    void finish(int code, QProcess::ExitStatus status);
    void setState(State value);
    QProcess process_;
    QTimer startup_, stopTimeout_;
    QElapsedTimer elapsed_;
    State state_ = Idle;
    QRect area_;
    QString output_, temporary_;
    QByteArray errors_, progress_;
    bool receivedFrames_ = false, timedOut_ = false;
};
class RecordingWindow : public RoundedDialog {
    Q_OBJECT
  public:
    explicit RecordingWindow(Recorder *recorder, QWidget *parent = nullptr);

  protected:
    void closeEvent(QCloseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;

  private:
    void refresh();
    Recorder *recorder_;
    QLabel *label_, *detail_;
    QPushButton *stop_;
    QTimer timer_;
};
