#include "ocr.h"
#include "core.h"
#include "editor.h"
#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QPainter>
#include <QShowEvent>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {
// The label remains accessible as text. Only the glyphs and the small lens
// beside them are animated, leaving the actual close button independent.
enum class Progress { Idle, Reading, Complete };
class ProgressLabel final : public QLabel {
  public:
    ProgressLabel() {
        setMinimumHeight(38);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        track_.setStep([this](double) {
            if (!needsFrame()) track_.stop();
            update();
        });
    }
    void setProgress(Progress phase, const QString &message) {
        setText(message);
        if (phase_ != phase) elapsed_.start();
        phase_ = phase;
        if (needsFrame()) track_.start();
        else track_.stop();
        update();
    }

  protected:
    void showEvent(QShowEvent *event) override {
        QLabel::showEvent(event);
        if (needsFrame()) track_.start();
    }
    void hideEvent(QHideEvent *event) override {
        track_.stop();
        QLabel::hideEvent(event);
    }
    void paintEvent(QPaintEvent *event) override {
        if (phase_ == Progress::Idle) {
            QLabel::paintEvent(event);
            return;
        }
        const auto options = Appearance::options();
        const bool busy = phase_ == Progress::Reading;
        const bool animate = track_.isActive();
        const double seconds = elapsed_.elapsed() * .001;
        const double time = animate ? seconds * (.75 + .25 * options.motion) : 0.;
        const auto label = fontMetrics().elidedText(text(), Qt::ElideRight, width() - 44);
        const double span = fontMetrics().horizontalAdvance(label);
        const auto ink = QColor(Appearance::Design::ink);
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        p.setPen(ink);
        if (busy && animate) {
            // Pass a narrow glint across the ink only. The masked edges begin
            // and end off the text so there is no visible reset at the seam.
            const double radius = 27.;
            const double x = (span + 2 * radius) * std::fmod(time / 1.26, 1.) - radius;
            QLinearGradient glint(x - radius, 0, x + radius, 0);
            glint.setColorAt(0, ink);
            glint.setColorAt(.51, QColor(41, 43, 47).lighter(100 + qRound(options.motion * 174)));
            glint.setColorAt(1, ink);
            p.setPen(QPen(glint, 1.));
        }
        const bool capsule = objectName() == "translationStatus";
        const double lensX = capsule ? width() - 23. : span + 24.;
        p.drawText(rect(), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, label);

        p.translate(lensX, height() * .5 - 1.);
        const QRectF face(-14, -14, 28, 28);
        if (busy) {
            Appearance::drawGlass(p, face, 14, Appearance::Glass::Clear, .52,
                                  {.42 + .19 * std::sin(time * 4.), .25});
            p.setPen(QPen(ink, 1.75, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(QRectF(-5, -5, 10, 10), qRound((70 - std::fmod(time * 430., 360.)) * 16),
                      272 * 16);
            return;
        }
        // One quick spring into the blue confirmation, followed by the two
        // strokes of the check. Reduced motion renders the resting pose.
        const double u = animate ? std::min(1., seconds / .36) : 1.;
        const double scale = 1. - .32 * std::exp(-5. * u) * std::cos(9. * u) * (1. - u) * options.motion;
        p.scale(scale, scale);
        QLinearGradient blue(-10, -14, 10, 14);
        blue.setColorAt(0, QColor("#59c7ff"));
        blue.setColorAt(.54, QColor("#269cff"));
        blue.setColorAt(1, QColor("#007aff"));
        p.setBrush(options.highContrast ? QBrush(QColor("#0059bf")) : QBrush(blue));
        p.setPen(Qt::NoPen);
        p.drawEllipse(face);
        const double reveal = std::min(1., u * 1.82);
        const QPointF a(-5.1, 0.), b(-1.2, 3.7), c(5.6, -4.3);
        p.setPen(QPen(Qt::white, 2., Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(a, a + (b - a) * std::min(1., reveal / .34));
        if (reveal > .34) p.drawLine(b, b + (c - b) * ((reveal - .34) / .66));
    }

  private:
    bool needsFrame() const {
        const auto options = Appearance::options();
        return isVisible() && !options.reducedMotion && !options.highContrast && options.motion > 0 &&
               (phase_ == Progress::Reading ||
                (phase_ == Progress::Complete && elapsed_.elapsed() < 360));
    }
    Appearance::FrameTrack track_;
    QElapsedTimer elapsed_;
    Progress phase_ = Progress::Idle;
};
void showStatus(QLabel *label, Progress phase, const QString &message) {
    static_cast<ProgressLabel *>(label)->setProgress(phase, message);
}
} // namespace

// Inline translation uses only a small cancellable status capsule, so the
// screenshot remains the working surface from recognition to final output.
OcrWindow::OcrWindow(DocumentPtr document, QWidget *parent)
    : RoundedDialog(parent), image_(document->source()), document_(std::move(document)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Cropo · 英译中"));
    setFixedSize(304, 56);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(16, 8, 10, 8);
    row->setSpacing(8);
    auto *icon = new QLabel;
    icon->setPixmap(Appearance::icon("translate", QColor("#007aff")).pixmap(24, 24));
    row->addWidget(icon);
    status_ = new ProgressLabel;
    status_->setObjectName("translationStatus");
    status_->setProperty("look", "section");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    row->addWidget(status_, 1);
    auto *cancel = new ActionToolButton;
    cancel->setFixedSize(34, 34);
    cancel->setIcon(Appearance::icon("close"));
    cancel->setAccessibleName(QStringLiteral("取消翻译"));
    connect(cancel, &QToolButton::clicked, this, &QDialog::reject);
    row->addWidget(cancel);
    connect(&watcher_, &QFutureWatcher<OcrResult>::finished, this, &OcrWindow::finish);
    QTimer::singleShot(0, this, &OcrWindow::recognize);
}

OcrWindow::OcrWindow(QImage image, QWidget *parent, bool inSelection)
    : RoundedDialog(parent), image_(std::move(image)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Cropo · 文字识别"));
    resize(inSelection ? QSize(486, 345) : QSize(614, 486));
    setMinimumSize(394, inSelection ? 295 : 385);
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
    languages_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    languages_->setMinimumWidth(114);
    languages_->setMaximumWidth(205);
    languages_->setAccessibleName(QStringLiteral("识别语言"));
    languages_->addItem(QStringLiteral("自动 · 系统语言"), "auto");
    row->addWidget(languages_, 1);
    languageLabel->setBuddy(languages_);
    retry_ = new ActionButton(QStringLiteral("重新识别"));
    retry_->setFixedHeight(42);
    retry_->setIcon(Appearance::icon("redo"));
    retry_->setAutoDefault(false);
    row->addWidget(retry_);
    layout->addLayout(row);
    connect(retry_, &QPushButton::clicked, this, &OcrWindow::recognize);
    if (!inSelection) {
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
        auto *light = new ScanLight(source);
        connect(this, &OcrWindow::scanning, light, &ScanLight::setRunning);
        connect(this, &OcrWindow::succeeded, light, &ScanLight::complete);
    }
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
    status_ = new ProgressLabel;
    status_->setTextFormat(Qt::PlainText);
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
        showStatus(status_, Progress::Idle, QStringLiteral("已复制文字。"));
    });
    connect(&watcher_, &QFutureWatcher<OcrResult>::finished, this, &OcrWindow::finish);
    connect(languages_, &QComboBox::activated, this, [this] { recognize(); });
    connect(text_, &QPlainTextEdit::textChanged, this, [this] {
        copy_->setEnabled(!watcher_.isRunning() && !text_->toPlainText().trimmed().isEmpty());
    });
    Appearance::polish(this);
    QTimer::singleShot(0, this, &OcrWindow::recognize);
}
OcrWindow::~OcrWindow() {
    // Workers own their input and flag. Never stall the GUI while a process exits.
    cancelled_->store(true);
    watcher_.disconnect(this);
}
void OcrWindow::reject() {
    // A worker's completion event may already be queued ahead of deleteLater.
    cancelled_->store(true);
    emit scanning(false);
    RoundedDialog::reject();
}
void OcrWindow::addLanguages(const QJsonArray &languages) {
    for (const auto &item : languages) {
        const auto value = item.toObject();
        const auto tag = value.value("tag").toString();
        if (tag.isEmpty() || languages_->findData(tag) >= 0) continue;
        QString label = value.value("name").toString();
        if (tag.startsWith("zh-Hans", Qt::CaseInsensitive)) label = QStringLiteral("简体中文");
        if (tag.startsWith("zh-Hant", Qt::CaseInsensitive)) label = QStringLiteral("繁体中文");
        if (tag.startsWith("en-", Qt::CaseInsensitive)) label = QStringLiteral("英语 · ") + tag;
        if (tag == "eng") label = QStringLiteral("英文 · English");
        if (tag == "jpn") label = QStringLiteral("日文 · 日本語");
        if (tag == "kor") label = QStringLiteral("韩文 · 한국어");
        languages_->addItem(label.isEmpty() ? tag : label, tag);
    }
}
void OcrWindow::recognize() {
    if (watcher_.isRunning() || cancelled_->load()) return;
    translating_ = false;
    status_->setToolTip({});
    if (!document_) {
        retry_->setEnabled(false);
        copy_->setEnabled(false);
        languages_->setEnabled(false);
        text_->setReadOnly(true);
    }
    showStatus(status_, Progress::Reading,
               document_ ? QStringLiteral("正在识别英文…") : QStringLiteral("正在本机识别…"));
    emit scanning(true);
    const auto lang = document_ ? QStringLiteral("eng") : languages_->currentData().toString();
    watcher_.setFuture(QtConcurrent::run(recognizeLocalText, image_, lang, cancelled_));
}
void OcrWindow::finish() {
    if (cancelled_->load()) return;
    const auto result = watcher_.result();
    if (document_) {
        if (!translating_ && result.ok && !result.lines.isEmpty()) {
            auto lines = result.lines;
            QRegion covered;
            for (const auto &mark : document_->marks()) {
                for (const auto &word : mark.replacedWords) covered += word;
            }
            if (!covered.isEmpty()) {
                lines.removeIf([&](const OcrLine &line) {
                    return std::any_of(line.words.cbegin(), line.words.cend(),
                                       [&](const QRect &word) { return covered.contains(word.center()); });
                });
                if (lines.isEmpty()) {
                    emit scanning(false);
                    accept();
                    return;
                }
            }
            translating_ = true;
            status_->setText(QStringLiteral("正在将英文替换为中文…"));
            watcher_.setFuture(QtConcurrent::run(translateEnglishLines, std::move(lines), cancelled_));
            return;
        }
        if (translating_ && result.ok) {
            const auto marks = translationMarks(image_, result.lines);
            if (!marks.isEmpty() && document_->addTranslations(marks)) {
                showStatus(status_, Progress::Complete, QStringLiteral("已替换为中文"));
                emit succeeded();
                const auto opt = Appearance::options();
                const int delay = (opt.reducedMotion || opt.highContrast || opt.motion <= 0) ? 0 : 490;
                if (auto *cancel = findChild<QToolButton *>())
                    cancel->setAccessibleName(QStringLiteral("关闭翻译提示"));
                QTimer::singleShot(delay, this, [this] {
                    if (cancelled_->load()) return;
                    emit scanning(false);
                    accept();
                });
                return;
            }
        }
        emit scanning(false);
        const QString message = !result.error.isEmpty() ? result.error :
            (translating_ ? QStringLiteral("无法放入译文，请缩小选区。")
                          : QStringLiteral("未识别到英文，请重新框选。"));
        showStatus(status_, Progress::Idle, message.left(30));
        status_->setToolTip(message);
        return;
    }
    retry_->setEnabled(true);
    languages_->setEnabled(true);
    addLanguages(result.languages);
    text_->setReadOnly(false);
    const bool hasResult = result.ok && !result.text.trimmed().isEmpty();
    if (hasResult) {
        text_->setPlainText(result.text);
    }
    const bool retained = !hasResult && !text_->toPlainText().trimmed().isEmpty();
    copy_->setText(retained ? QStringLiteral("复制原内容") : QStringLiteral("复制文字"));
    copy_->setEnabled(!text_->toPlainText().trimmed().isEmpty());
    if (hasResult) {
        showStatus(status_, Progress::Complete, QStringLiteral("本机识别完成 · 可编辑后复制"));
        emit succeeded();
    } else {
        emit scanning(false);
        const auto reason = result.ok ? QStringLiteral("没有识别到文字，请换一种语言或调整选区。")
                                      : result.error;
        showStatus(status_, Progress::Idle, retained
            ? QStringLiteral("本次未识别到文字，已保留上次内容。") : reason);
        status_->setToolTip(reason);
    }
}
void showOcrWindow(QImage image, QWidget *parent) {
    if (image.isNull()) return;
    auto *window = new OcrWindow(std::move(image), parent);
    window->show();
    window->raise();
    window->activateWindow();
}
void showTranslationWindow(AnnotationCanvas *canvas) {
    if (!canvas || !canvas->document()) return;
    auto *window = new OcrWindow(canvas->document(), canvas->window());
    auto *light = new ScanLight(canvas);
    QObject::connect(window, &OcrWindow::scanning, light, &ScanLight::setRunning);
    QObject::connect(window, &OcrWindow::succeeded, light, &ScanLight::complete);
    QObject::connect(window, &QObject::destroyed, light, &QObject::deleteLater);
    window->setWindowModality(Qt::WindowModal);
    const auto top = canvas->mapToGlobal(QPoint(canvas->width() / 2, 0));
    window->move(top.x() - window->width() / 2, top.y() + 6);
    window->show();
    window->raise();
    window->activateWindow();
}
