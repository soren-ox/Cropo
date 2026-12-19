#include "ocr.h"
#include "core.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>

namespace {
struct Language {
    const char *tag;
    const char *windows;
    QString name;
};
const Language extras[] = {{"eng", "en", QStringLiteral("英文")},
                           {"jpn", "ja", QStringLiteral("日文")},
                           {"kor", "ko", QStringLiteral("韩文")}};

struct Engines {
    QString executable;
    QMap<QString, QString> models;
    Engines() {
        const auto app = QCoreApplication::applicationDirPath();
        const auto local = app + "/tools/tesseract/tesseract.exe";
        const auto system = QDir(qEnvironmentVariable("ProgramFiles", "C:/Program Files"))
                                .filePath("Tesseract-OCR/tesseract.exe");
        executable = QFileInfo(local).isFile() ? local : system;
        if (!QFileInfo(executable).isFile()) {
            return;
        }
        const QStringList roots{app + "/tools/translate/tessdata",
                                QFileInfo(executable).absolutePath() + "/tessdata"};
        for (const auto &language : extras) {
            for (const auto &root : roots) {
                if (QFileInfo(root + "/" + language.tag + ".traineddata").isFile()) {
                    models.insert(language.tag, root);
                    break;
                }
            }
        }
    }

    QJsonArray languages(const QJsonArray &installed) const {
        QJsonArray others, available;
        auto tags = models.keys();
        for (const auto &value : installed) {
            auto item = value.toObject();
            const auto tag = item.value("tag").toString();
            const auto prefix = tag.section('-', 0, 0).toLower();
            bool alias = false;
            for (const auto &language : extras) {
                if (prefix == language.windows) {
                    tags.append(language.tag);
                    alias = true;
                }
            }
            if (prefix == "zh") {
                tags.append("eng");
            }
            if (!alias && !tag.isEmpty()) {
                others.append(item);
            }
        }
        for (const auto &language : extras) {
            if (tags.contains(language.tag)) {
                available.append(QJsonObject{{"tag", language.tag}, {"name", language.name}});
            }
        }
        for (const auto &item : others) {
            available.append(item);
        }
        return available;
    }
};

// Only cache the OS language inventory. Never cache images, words or recognition results.
QMutex inventoryLock;
QJsonArray windowsLanguages;
QJsonArray inventory(const QJsonObject &response = {}) {
    QMutexLocker lock(&inventoryLock);
    if (response.value("languages").isArray()) {
        windowsLanguages = response.value("languages").toArray();
    }
    return windowsLanguages;
}

struct Input {
    QSize original, scaled;
    int pad = 0;

    QRect originalBox(QRectF box) const {
        if (box.isEmpty()) {
            return {};
        }
        const double sx = double(original.width()) / scaled.width();
        const double sy = double(original.height()) / scaled.height();
        const QRectF transformed((box.x() - pad) * sx, (box.y() - pad) * sy,
                                 box.width() * sx, box.height() * sy);
        return transformed.toAlignedRect().intersected(QRect(QPoint(), original));
    }

    bool prepare(const QImage &image, const QString &path, bool extra, QString *error) {
        original = image.size();
        const int longest = std::max(image.width(), image.height());
        const double factor = std::min(extra ? 3. : 1., (extra ? 3600. : 2560.) / longest);
        scaled = {std::max(1, qRound(image.width() * factor)),
                  std::max(1, qRound(image.height() * factor))};
        pad = extra ? 12 : 0;
        // Flatten transparent pixels before measuring the polarity of small UI labels.
        QImage flat(scaled, QImage::Format_RGB32);
        if (flat.isNull()) {
            *error = QStringLiteral("识别图像内存不足。");
            return false;
        }
        flat.fill(Qt::white);
        {
            QPainter painter(&flat);
            if (factor < 1.) {
                // Preserve the original area resampling for dense high-DPI pages.
                const auto smaller = image.scaled(scaled, Qt::IgnoreAspectRatio,
                                                  Qt::SmoothTransformation);
                painter.drawImage(flat.rect(), smaller, smaller.rect());
            } else {
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(flat.rect(), image, image.rect());
            }
        }
        if (extra) {
            int dark = 0, sampled = 0;
            for (int y = 0; y < flat.height(); y += std::max(1, flat.height() / 80)) {
                for (int x = 0; x < flat.width(); x += std::max(1, flat.width() / 80)) {
                    dark += qGray(flat.pixel(x, y)) < 118;
                    ++sampled;
                }
            }
            if (dark * 2 > sampled) {
                flat.invertPixels();
            }
            QImage padded(scaled + QSize(2 * pad, 2 * pad), QImage::Format_Grayscale8);
            if (padded.isNull()) {
                *error = QStringLiteral("识别图像内存不足。");
                return false;
            }
            padded.fill(Qt::white);
            QPainter painter(&padded);
            painter.drawImage(pad, pad, flat);
            painter.end();
            flat = std::move(padded);
        }
        return savePngAtomic(flat, path, error);
    }
};

QString cleanText(QString text) {
    static const QRegularExpression spaces(QStringLiteral(
        "(?<=[\\p{Han}\\p{Hiragana}\\p{Katakana}，。！？、；：“”‘’（）]) +"
        "(?=[\\p{Han}\\p{Hiragana}\\p{Katakana}，。！？、；：“”‘’（）])"));
    return text.trimmed().replace(spaces, QString());
}

// Split widely separated columns before placing translated lines. Windows' original
// line string retains its native punctuation and word spacing when no split is needed.
struct LineBuilder {
    OcrResult &result;
    OcrLine pending;
    bool split = false;
    explicit LineBuilder(OcrResult &out) : result(out) {}
    void finish(const QString &native = {}) {
        if (!split && !native.isEmpty()) {
            pending.text = native;
        }
        pending.text = cleanText(pending.text);
        if (!pending.text.isEmpty()) {
            if (!result.text.isEmpty()) {
                result.text += '\n';
            }
            result.text += pending.text;
            result.lines.append(std::move(pending));
        }
        pending = {};
        split = false;
    }
    void append(QString word, QRect rect, double confidence = 100.) {
        word = word.trimmed();
        if (word.isEmpty() || rect.isEmpty()) {
            return;
        }
        if (!pending.words.isEmpty()) {
            const auto &prev = pending.words.back();
            const int gap = std::max(rect.left() - prev.right(), prev.left() - rect.right()) - 1;
            if (gap > std::max(18, 2 * std::max(prev.height(), rect.height()))) {
                finish();
                split = true;
            } else {
                pending.text += ' ';
            }
        }
        pending.text += word;
        pending.words.append(rect);
        // Keep uncertain results in the editable OCR panel, but never paint
        // over a line which may actually be a graphic or a different script.
        if (confidence < 30.) pending.reliable = false;
    }
};

void parseTsv(const QByteArray &tsv, const Input &input, OcrResult &result) {
    LineBuilder line(result);
    QByteArray key;
    for (const auto &row : tsv.split('\n')) {
        if (!row.startsWith("5\t")) {
            continue;
        }
        const auto fields = row.split('\t');
        if (fields.size() < 12) {
            continue;
        }
        const auto next = fields[1] + '/' + fields[2] + '/' + fields[3] + '/' + fields[4];
        if (!key.isEmpty() && key != next) {
            line.finish();
        }
        key = next;
        const QRectF box(fields[6].toInt(), fields[7].toInt(), fields[8].toInt(),
                         fields[9].toInt());
        line.append(QString::fromUtf8(fields[11]), input.originalBox(box), fields[10].toDouble());
    }
    line.finish();
}

QByteArray run(const QString &program, const QStringList &args, const QString &directory,
               const CancelFlag &cancelled, QString *error) {
    if (cancelled->load()) {
        return {};
    }
    QProcess process;
    process.setWorkingDirectory(directory);
    process.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
    process.start(program, args);
    if (!process.waitForStarted(5000)) {
        *error = QStringLiteral("无法启动本地文字识别：%1").arg(process.errorString());
        return {};
    }
    QElapsedTimer timer;
    timer.start();
    QByteArray output, diagnostics;
    do {
        process.waitForFinished(100);
        output += process.readAllStandardOutput();
        diagnostics += process.readAllStandardError();
        if (cancelled->load() || timer.elapsed() > 30000 ||
            output.size() + diagnostics.size() > 2 * 1024 * 1024) {
            process.kill();
            process.waitForFinished(3000);
            *error = cancelled->load() ? QStringLiteral("已取消识别。")
                                       : QStringLiteral("文字识别超时或结果过大，请缩小选区重试。");
            return {};
        }
    } while (process.state() != QProcess::NotRunning);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = QStringLiteral("本地 OCR 不可用：%1")
                     .arg(QString::fromUtf8(diagnostics.left(600)).trimmed());
    }
    return output;
}
} // namespace

OcrResult recognizeLocalText(QImage image, QString language, CancelFlag cancelled) {
    OcrResult result;
    if (image.isNull() || image.width() > 16384 || image.height() > 16384 ||
        image.sizeInBytes() > 128LL * 1024 * 1024) {
        result.error = QStringLiteral("图片为空或超过 OCR 上限（128 MiB / 16384 px）。");
        return result;
    }
    if (!cancelled) {
        cancelled = std::make_shared<std::atomic_bool>(false);
    }
    if (cancelled->load()) {
        return result;
    }
    const Engines engines;
    QTemporaryDir temporary(QDir::tempPath() + "/Cropo-OCR-XXXXXX");
    if (!temporary.isValid()) {
        result.error = QStringLiteral("无法创建 OCR 临时目录。");
        return result;
    }
    const auto path = temporary.filePath("input.png");
    const auto windows = [&](const QString &tag, QString *error) -> QJsonObject {
        QFile script(":/resources/ocr.ps1");
        QFile copy(temporary.filePath("recognize.ps1"));
        if (!script.open(QIODevice::ReadOnly) || !copy.open(QIODevice::WriteOnly) ||
            copy.write(script.readAll()) != script.size()) {
            *error = QStringLiteral("无法准备 Windows 本地文字识别。");
            return {};
        }
        copy.close();
        const auto shell = QDir(qEnvironmentVariable("SystemRoot", "C:/Windows"))
                               .filePath("System32/WindowsPowerShell/v1.0/powershell.exe");
        const QStringList args{"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass",
                               "-File", copy.fileName(), "-ImagePath", path, "-LanguageTag", tag};
        const auto bytes = run(shell, args, temporary.path(), cancelled, error);
        return QJsonDocument::fromJson(bytes.trimmed()).object();
    };

    Input input;
    if (engines.models.contains(language)) {
        if (!input.prepare(image, path, true, &result.error)) {
            return result;
        }
        // Sparse UI screenshots often contain separate labels and illustrations.
        // A single text block is a fallback for very tight one-line selections.
        for (const auto &mode : {QStringLiteral("11"), QStringLiteral("6")}) {
            const QStringList args{"input.png", "stdout", "--tessdata-dir",
                                   engines.models.value(language), "-l", language,
                                   "--dpi", "300", "--psm", mode, "-c", "tessedit_create_tsv=1"};
            const auto tsv = run(engines.executable, args, temporary.path(), cancelled, &result.error);
            if (cancelled->load() || !result.error.isEmpty()) {
                break;
            }
            if (!tsv.startsWith("level\t")) {
                result.error = QStringLiteral("本地识别未返回文字位置。");
                break;
            }
            parseTsv(tsv, input, result);
            if (!result.lines.isEmpty() || mode == "6") {
                // The language picker runs Windows OCR first. A one-click English
                // replacement needs no second process just to enumerate languages.
                result.languages = engines.languages(inventory());
                result.language = language;
                result.ok = !cancelled->load();
                return result;
            }
        }
        if (cancelled->load()) {
            return result;
        }
        // A missing DLL, model or Tesseract executable must not disable Windows OCR.
        result.error.clear();
    }

    if (!input.prepare(image, path, false, &result.error)) {
        return result;
    }
    const auto object = windows(language, &result.error);
    result.languages = engines.languages(inventory(object));
    result.language = object.value("language").toString();
    result.ok = object.value("ok").toBool() && result.error.isEmpty() && !cancelled->load();
    if (!result.ok) {
        const auto message = object.value("error").toString();
        if (!message.isEmpty()) {
            result.error = QStringLiteral("本地 OCR 不可用：%1").arg(message);
        } else if (result.error.isEmpty()) {
            result.error = QStringLiteral("未能读取 Windows 文字识别结果。");
        }
        return result;
    }
    LineBuilder line(result);
    for (const auto &entry : object.value("lines").toArray()) {
        const auto native = entry.toObject();
        for (const auto &value : native.value("words").toArray()) {
            const auto word = value.toObject();
            const QRectF box(word.value("x").toDouble(), word.value("y").toDouble(),
                             word.value("w").toDouble(), word.value("h").toDouble());
            line.append(word.value("text").toString(), input.originalBox(box));
        }
        line.finish(native.value("text").toString());
    }
    if (result.lines.isEmpty()) {
        result.text = cleanText(object.value("text").toString());
    }
    return result;
}
