#include "ocr.h"
#include "core.h"
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QElapsedTimer>
#include <QPainter>
#include <QToolButton>
#include <QRegularExpression>
#include <QtConcurrent/QtConcurrentRun>

static void initializeOcrResources() {
    Q_INIT_RESOURCE(enhancements);
}
OcrResult recognizeLocalText(QImage image, QString language,
                             std::shared_ptr<std::atomic_bool> cancelled) {
    OcrResult result;
    if (image.isNull() || image.width() > 16384 || image.height() > 16384 ||
        image.sizeInBytes() > 128LL * 1024 * 1024) {
        result.error = QStringLiteral("图片为空或超过 OCR 上限（128 MiB / 16384 px）。");
        return result;
    }
    initializeOcrResources();
    QTemporaryDir temporary(QDir::tempPath() + "/Cropo-OCR-XXXXXX");
    if (!temporary.isValid()) {
        result.error = QStringLiteral("无法创建 OCR 临时目录。");
        return result;
    }
    QFile script(":/resources/ocr.ps1"), copy(temporary.filePath("recognize.ps1"));
    if (!script.open(QIODevice::ReadOnly) || !copy.open(QIODevice::WriteOnly)) {
        result.error = QStringLiteral("无法准备本地 OCR。");
        return result;
    }
    copy.write(script.readAll());
    copy.close();
    if (image.width() > 2560 || image.height() > 2560) {
        image = image.scaled(2560, 2560, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    const auto path = temporary.filePath("input.png");
    if (cancelled->load()) {
        return result;
    }
    // Composite alpha onto white: transparent pixels must not become black OCR noise.
    QImage flattened(image.size(), QImage::Format_RGB32);
    flattened.fill(Qt::white);
    {
        QPainter painter(&flattened);
        painter.drawImage(0, 0, image);
    }
    QString error;
    if (!savePngAtomic(flattened, path, &error)) {
        result.error = error;
        return result;
    }
    QProcess process;
    process.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
    const auto shell = QDir(qEnvironmentVariable("SystemRoot", "C:/Windows"))
                           .filePath("System32/WindowsPowerShell/v1.0/powershell.exe");
    process.start(shell, {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
                          temporary.filePath("recognize.ps1"), "-ImagePath", path, "-LanguageTag",
                          language});
    if (!process.waitForStarted(5000)) {
        result.error =
            QStringLiteral("无法启动 Windows 本地文字识别：%1").arg(process.errorString());
        return result;
    }
    QElapsedTimer timer;
    timer.start();
    QByteArray output, diagnostic;
    while (!process.waitForFinished(150)) {
        output += process.readAllStandardOutput();
        diagnostic += process.readAllStandardError();
        if (cancelled->load() || timer.elapsed() > 30000 ||
            output.size() + diagnostic.size() > 2 * 1024 * 1024) {
            process.kill();
            process.waitForFinished(3000);
            result.error = cancelled->load()
                               ? QStringLiteral("已取消识别。")
                               : QStringLiteral("文字识别超时或结果过大，请缩小选区重试。");
            return result;
        }
    }
    output += process.readAllStandardOutput();
    diagnostic += process.readAllStandardError();
    const auto object = QJsonDocument::fromJson(output.trimmed()).object();
    result.languages = object.value("languages").toArray();
    result.language = object.value("language").toString();
    result.ok = object.value("ok").toBool() && process.exitStatus() == QProcess::NormalExit &&
                process.exitCode() == 0;
    if (result.ok) {
        result.text = object.value("text").toString();
        // Windows OCR inserts word separators between individual Chinese glyphs.
        result.text.replace(
            QRegularExpression(QStringLiteral(
                "(?<=[\\p{Han}，。！？、；：“”‘’（）]) +(?=[\\p{Han}，。！？、；：“”‘’（）])")),
            QString());
    } else {
        result.error =
            QStringLiteral("本地 OCR 不可用：%1")
                .arg(object.value("error").toString(QString::fromUtf8(diagnostic.left(1000))));
    }
    return result;
}
OcrWindow::OcrWindow(QImage image, QWidget *parent)
    : RoundedDialog(parent), image_(std::move(image)),
      cancelled_(std::make_shared<std::atomic_bool>(false)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Cropo · 文字识别"));
    resize(648, 515);
    setMinimumSize(500, 370);
    setWindowIcon(applicationIcon());
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 21, 24, 18);
    layout->setSpacing(13);
    auto *header = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("提取文字"));
    title->setProperty("look", "title");
    header->addWidget(title);
    header->addStretch();
    auto *close = new ActionToolButton;
    close->setFixedSize(34, 34);
    close->setIcon(Appearance::icon("close"));
    close->setAccessibleName(QStringLiteral("关闭文字识别"));
    header->addWidget(close);
    connect(close, &QToolButton::clicked, this, &QWidget::close);
    layout->addLayout(header);
    auto *row = new QHBoxLayout;
    auto *languageLabel = new QLabel(QStringLiteral("识别语言"));
    languageLabel->setProperty("look", "secondaryText");
    row->addWidget(languageLabel);
    languages_ = new GlassComboBox;
    languages_->setObjectName("ocrLanguages");
    languages_->setStyleSheet("QComboBox#ocrLanguages{padding-right:24px;}");
    languages_->setFixedHeight(35);
    languages_->setMaximumWidth(224);
    languages_->setAccessibleName(QStringLiteral("识别语言"));
    languages_->addItem(QStringLiteral("自动 · 系统语言"), "auto");
    row->addWidget(languages_, 1);
    languageLabel->setBuddy(languages_);
    row->addStretch();
    retry_ = new ActionButton(QStringLiteral("重新识别"));
    retry_->setFixedHeight(42);
    retry_->setIcon(Appearance::icon("redo"));
    retry_->setAutoDefault(false);
    row->addWidget(retry_);
    layout->addLayout(row);
    connect(retry_, &QPushButton::clicked, this, &OcrWindow::recognize);
    auto *source = new QLabel;
    source->setAlignment(Qt::AlignCenter);
    source->setStyleSheet("background:rgba(249,252,255,176);border-radius:16px;padding:8px;");
    source->setFixedHeight(95);
    source->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto *toggle = new ActionButton(QStringLiteral("隐藏原图"));
    toggle->setFixedHeight(42);
    toggle->setAutoDefault(false);
    toggle->setAccessibleName(QStringLiteral("显示或隐藏原图"));
    row->insertWidget(row->count() - 1, toggle);
    const double dpr = devicePixelRatioF();
    auto preview = QPixmap::fromImage(
        image_.scaled(QSize(424, 79) * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    preview.setDevicePixelRatio(dpr);
    source->setPixmap(preview);
    source->setAccessibleName(QStringLiteral("识别原图"));
    layout->addWidget(source);
    connect(toggle, &QPushButton::clicked, source, [toggle, source] {
        source->setVisible(source->isHidden());
        toggle->setText(source->isHidden() ? QStringLiteral("显示原图")
                                           : QStringLiteral("隐藏原图"));
    });
    auto *meta = new QHBoxLayout;
    auto *resultLabel = new QLabel(QStringLiteral("识别结果"));
    resultLabel->setProperty("look", "section");
    auto *length = new QLabel;
    length->setProperty("look", "secondaryText");
    meta->addWidget(resultLabel);
    meta->addStretch();
    meta->addWidget(length);
    layout->addLayout(meta);
    text_ = new QPlainTextEdit;
    text_->setMinimumHeight(74);
    connect(text_, &QPlainTextEdit::textChanged, length, [this, length] {
        length->setText(QStringLiteral("%1 个字符").arg(text_->toPlainText().toUcs4().size()));
    });
    text_->setObjectName("ocrText");
    text_->setStyleSheet(
        QStringLiteral("QPlainTextEdit{background:%1;border:1px solid "
                       "%2;border-radius:17px;padding:15px;font-size:15px;selection-"
                       "background-color:%3;} QPlainTextEdit:focus{border-color:%4;}")
            .arg(QLatin1StringView(Appearance::Design::controlPanel),
                 QLatin1StringView(Appearance::Design::outline),
                 QLatin1StringView(Appearance::Design::accent),
                 QLatin1StringView(Appearance::Design::focus)));
    text_->setAccessibleName(QStringLiteral("识别结果，可编辑"));
    layout->addWidget(text_, 1);
    auto *footer = new QHBoxLayout;
    status_ = new QLabel;
    status_->setWordWrap(true);
    status_->setProperty("look", "secondaryText");
    status_->setObjectName("ocrStatus");
    footer->addWidget(status_, 1);
    copy_ = new ActionButton(QStringLiteral("复制文字"));
    copy_->setObjectName("capture");
    copy_->setIcon(Appearance::icon("paste", QColor(Appearance::Design::ink)));
    copy_->setFixedSize(121, 44);
    copy_->setAutoDefault(false);
    footer->addWidget(copy_);
    layout->addLayout(footer);
    connect(copy_, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(text_->toPlainText());
        status_->setText(QStringLiteral("已复制文字。"));
    });
    connect(&watcher_, &QFutureWatcher<OcrResult>::finished, this, [this] {
        if (cancelled_->load()) {
            return;
        }
        auto r = watcher_.result();
        retry_->setEnabled(true);
        languages_->setEnabled(true);
        text_->setReadOnly(false);
        for (const auto &v : r.languages) {
            auto o = v.toObject();
            auto tag = o.value("tag").toString();
            if (languages_->findData(tag) < 0) {
                languages_->addItem(o.value("name").toString() + " · " + tag, tag);
            }
        }
        text_->setPlainText(r.text);
        copy_->setEnabled(r.ok && !r.text.trimmed().isEmpty());
        status_->setText(
            r.ok ? (r.text.trimmed().isEmpty()
                        ? QStringLiteral("没有识别到文字，可调整范围或选择语言重试。")
                        : QStringLiteral("识别完成 · %1 · 可修改后复制").arg(r.language))
                 : r.error);
    });
    connect(text_, &QPlainTextEdit::textChanged, this, [this] {
        copy_->setEnabled(!watcher_.isRunning() && !text_->toPlainText().trimmed().isEmpty());
    });
    Appearance::polish(this);
    QTimer::singleShot(0, this, &OcrWindow::recognize);
}
OcrWindow::~OcrWindow() {
    cancelled_->store(true);
    watcher_.waitForFinished();
}
void OcrWindow::recognize() {
    if (watcher_.isRunning()) {
        return;
    }
    cancelled_->store(false);
    retry_->setEnabled(false);
    copy_->setEnabled(false);
    languages_->setEnabled(false);
    text_->setReadOnly(true);
    status_->setText(QStringLiteral("正在本机识别…"));
    watcher_.setFuture(QtConcurrent::run(recognizeLocalText, image_,
                                         languages_->currentData().toString(), cancelled_));
}
void showOcrWindow(QImage image, QWidget *parent) {
    if (image.isNull()) {
        return;
    }
    auto *window = new OcrWindow(std::move(image), parent);
    window->show();
    window->raise();
    window->activateWindow();
}
