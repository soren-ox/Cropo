#include "shortcuts.h"
#include "recording.h"
#include "core.h"
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QUuid>

QString recordingBackendPath() {
    const QString local = QDir(QCoreApplication::applicationDirPath()).filePath("tools/ffmpeg.exe");
    return QFileInfo::exists(local) ? local : QStandardPaths::findExecutable("ffmpeg.exe");
}
QStringList recordingArguments(QRect r, const QString &temporary, bool synthetic) {
    QStringList args = {"-hide_banner", "-loglevel", "warning", "-nostats",
                        "-progress",    "pipe:1",    "-y"};
    if (synthetic) {
        args << "-f" << "lavfi" << "-re" << "-i"
             << QString("testsrc=size=%1x%2:rate=30").arg(r.width()).arg(r.height());
    } else {
        args << "-f" << "gdigrab" << "-framerate" << "30" << "-draw_mouse" << "1" << "-offset_x"
             << QString::number(r.x()) << "-offset_y" << QString::number(r.y()) << "-video_size"
             << QString("%1x%2").arg(r.width()).arg(r.height()) << "-i" << "desktop";
    }
    // H.264/yuv420 needs even dimensions; pad at most one black pixel at right/bottom.
    args << "-an" << "-vf" << "pad=ceil(iw/2)*2:ceil(ih/2)*2,format=nv12" << "-c:v" << "h264_mf"
         << "-b:v" << "10000000" << "-t" << "14400" << "-movflags" << "+faststart" << "-f" << "mp4"
         << temporary;
    return args;
}
Recorder::Recorder(QObject *parent) : QObject(parent) {
    process_.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
    startup_.setSingleShot(true);
    startup_.setInterval(15000);
    stopTimeout_.setSingleShot(true);
    stopTimeout_.setInterval(20000);
    connect(&startup_, &QTimer::timeout, this, [this] {
        timedOut_ = true;
        process_.kill();
    });
    connect(&stopTimeout_, &QTimer::timeout, this, [this] {
        timedOut_ = true;
        process_.kill();
    });
    connect(&process_, &QProcess::readyReadStandardError, this, [this] {
        errors_ += process_.readAllStandardError();
        if (errors_.size() > 8192) {
            errors_ = errors_.right(8192);
        }
    });
    connect(&process_, &QProcess::readyReadStandardOutput, this, [this] {
        progress_ += process_.readAllStandardOutput();
        while (progress_.contains('\n')) {
            const auto i = progress_.indexOf('\n');
            const auto line = progress_.left(i).trimmed();
            progress_.remove(0, i + 1);
            if (line.startsWith("frame=") && line.mid(6).toLongLong() > 0) {
                receivedFrames_ = true;
                if (state_ == Starting) {
                    startup_.stop();
                    elapsed_.start();
                    setState(Recording);
                }
            }
        }
        if (progress_.size() > 8192) {
            progress_.clear();
        }
    });
    connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            &Recorder::finish);
    connect(&process_, &QProcess::started, this, [this] {
        if (state_ == Stopping) {
            process_.write("q\n");
        }
    });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(-1, QProcess::CrashExit);
        }
    });
}
Recorder::~Recorder() {
    process_.disconnect(this);
    if (process_.state() != QProcess::NotRunning) {
        process_.write("q\n");
        if (!process_.waitForFinished(5000)) {
            process_.kill();
            process_.waitForFinished(3000);
        }
    }
}
void Recorder::setState(State value) {
    if (state_ != value) {
        state_ = value;
        emit stateChanged();
    }
}
bool Recorder::start(QRect area, QString output, QString *error, bool synthetic) {
    if (state_ != Idle) {
        *error = QStringLiteral("正在录制或保存，请先停止当前录制。");
        return false;
    }
    const auto backend = recordingBackendPath();
    if (backend.isEmpty()) {
        *error = QStringLiteral("缺少录制后端 tools/ffmpeg.exe，请使用完整 Cropo 文件夹。");
        return false;
    }
    if (area.width() < 2 || area.height() < 2 || area.width() > 7680 || area.height() > 4320 ||
        qint64(area.width()) * area.height() > 7680LL * 4320) {
        *error = QStringLiteral("录制范围需为 2×2 至 7680×4320 像素。");
        return false;
    }
    if (QFileInfo::exists(output) || !QDir().mkpath(QFileInfo(output).absolutePath())) {
        *error = QStringLiteral("目标已存在或保存目录不可写。");
        return false;
    }
    area_ = area;
    output_ = std::move(output);
    temporary_ = output_ + "." + QUuid::createUuid().toString(QUuid::Id128) + ".partial.mp4";
    QFile probe(temporary_);
    if (!probe.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        *error = probe.errorString();
        return false;
    }
    probe.close();
    errors_.clear();
    progress_.clear();
    receivedFrames_ = false;
    timedOut_ = false;
    elapsed_.invalidate();
    setState(Starting);
    process_.start(backend, recordingArguments(area_, temporary_, synthetic));
    if (state_ != Idle) {
        startup_.start();
    }
    return true;
}
void Recorder::stop() {
    if (state_ == Idle || state_ == Stopping) {
        return;
    }
    startup_.stop();
    setState(Stopping);
    // Interactive quit finalizes the MP4 index; terminating the process corrupts it.
    process_.write("q\n");
    stopTimeout_.start();
}
void Recorder::finish(int code, QProcess::ExitStatus status) {
    if (state_ == Idle) {
        return;
    }
    startup_.stop();
    stopTimeout_.stop();
    errors_ += process_.readAllStandardError();
    const bool valid = !timedOut_ && status == QProcess::NormalExit && code == 0 &&
                       receivedFrames_ && QFileInfo(temporary_).size() > 256;
    QString error;
    if (valid && QFile::rename(temporary_, output_)) {
        setState(Idle);
        emit saved(output_);
        return;
    }
    if (valid) {
        error = QStringLiteral("视频已写完，但无法改名。临时文件保留于：%1").arg(temporary_);
    } else {
        // Keep any nonempty interrupted video for manual recovery; never call it saved.
        error = QStringLiteral("录制未完成：%1")
                    .arg(timedOut_ ? QStringLiteral("后端超时")
                         : !receivedFrames_ && code == 0
                             ? QStringLiteral("尚未录到画面，请在开始后稍候再停止。")
                             : QString::fromLocal8Bit(errors_.right(1600)));
        if (QFileInfo(temporary_).size() > 256) {
            error += QStringLiteral("\n临时文件保留：%1").arg(temporary_);
        } else {
            QFile::remove(temporary_);
        }
    }
    setState(Idle);
    emit failed(error);
}
RecordingWindow::RecordingWindow(Recorder *recorder, QWidget *parent)
    : RoundedDialog(parent), recorder_(recorder) {
    setWindowTitle(QStringLiteral("Cropo · 正在录屏"));
    setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);
    setFixedWidth(356);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(15, 10, 12, 10);
    layout->setSpacing(10);
    auto *badge = new QLabel;
    badge->setPixmap(
        Appearance::icon("record", QColor(Appearance::Design::warning)).pixmap(20, 20));
    badge->setAlignment(Qt::AlignCenter);
    badge->setFixedSize(38, 38);
    badge->setStyleSheet(QStringLiteral("background:%1;border:1px solid %2;border-radius:19px;")
                             .arg(QLatin1StringView(Appearance::Design::recordBadge),
                                  QLatin1StringView(Appearance::Design::recordEdge)));
    layout->addWidget(badge);
    auto *info = new QVBoxLayout;
    info->setSpacing(2);
    label_ = new QLabel;
    label_->setStyleSheet(
        QStringLiteral("font-family:'Geist';font-weight:700;font-size:21px;color:%1;")
            .arg(QLatin1StringView(Appearance::Design::ink)));
    info->addWidget(label_);
    detail_ = new QLabel;
    detail_->setStyleSheet(QStringLiteral("color:%1;font-size:12px;")
                               .arg(QLatin1StringView(Appearance::Design::secondaryInk)));
    info->addWidget(detail_);
    layout->addLayout(info, 1);
    stop_ = new ActionButton(QStringLiteral("停止"));
    stop_->setFixedSize(93, 45);
    stop_->setIcon(Appearance::icon("stop", QColor(Appearance::Design::ink)));
    stop_->setIconSize({18, 18});
    stop_->setAutoDefault(false);
    stop_->setObjectName("capture");
    stop_->setProperty("dangerGlass", true);
    stop_->setToolTip(QStringLiteral("停止并保存 · %1").arg(Shortcuts::instance().hint("capture")));
    layout->addWidget(stop_);
    connect(stop_, &QPushButton::clicked, recorder, &Recorder::stop);
    connect(&timer_, &QTimer::timeout, this, &RecordingWindow::refresh);
    connect(recorder, &Recorder::stateChanged, this, [this] {
        refresh();
        if (recorder_->state() == Recorder::Idle) {
            hide();
        }
    });
    Appearance::polish(this);
    refresh();
    // Supported Windows builds omit this control from screen capture.
    setProperty("captureExcluded",
                bool(SetWindowDisplayAffinity(reinterpret_cast<HWND>(winId()),
                                              0x11 /* WDA_EXCLUDEFROMCAPTURE */)));
}
void RecordingWindow::refresh() {
    const auto state = recorder_->state();
    if (state == Recorder::Recording) {
        // Align with the next visible second. There is no animated subsecond
        // counter, and starting / stopping already emit stateChanged().
        timer_.setTimerType(Qt::PreciseTimer);
        timer_.setSingleShot(true);
        timer_.start(1000 - int(recorder_->elapsedMs() % 1000));
    } else {
        timer_.stop();
    }
    const auto seconds = recorder_->elapsedMs() / 1000;
    label_->setText(state == Recorder::Starting   ? QStringLiteral("正在准备…")
                    : state == Recorder::Stopping ? QStringLiteral("正在保存…")
                                                  : QStringLiteral("%1:%2")
                                                        .arg(seconds / 60, 2, 10, QChar('0'))
                                                        .arg(seconds % 60, 2, 10, QChar('0')));
    stop_->setEnabled(state == Recorder::Starting || state == Recorder::Recording);
    detail_->setText(QStringLiteral("%1×%2 · 30 帧 · 无音频")
                         .arg(recorder_->area().width())
                         .arg(recorder_->area().height()));
}
void RecordingWindow::closeEvent(QCloseEvent *event) {
    if (recorder_->state() != Recorder::Idle) {
        recorder_->stop();
        event->ignore();
    } else {
        event->accept();
    }
}
void RecordingWindow::keyPressEvent(QKeyEvent *event) {
    if (Shortcuts::instance().matches("cancel", event)) {
        recorder_->stop();
    } else {
        event->ignore();
    }
}
