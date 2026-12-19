#include "ocr.h"
#include "core.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>

// The worker receives only recognized text on stdin. Word coordinates stay in
// physical pixels on the Qt side and are paired with output by original index.
OcrResult translateEnglishLines(QVector<OcrLine> lines, CancelFlag cancelled) {
    OcrResult result;
    if (cancelled->load()) return result;
    const QRegularExpression english(QStringLiteral("[A-Za-z]{2}"));
    const QRegularExpression otherScript(QStringLiteral("[\\p{Han}\\p{Hangul}\\p{Hiragana}\\p{Katakana}]"));
    const QRegularExpression link(QStringLiteral("^(?:https?://|www\\.)|^\\S+@\\S+\\.\\S+$"),
                                  QRegularExpression::CaseInsensitiveOption);
    QStringList original;
    QVector<OcrLine> selected;
    for (const auto &line : lines) {
        const QString text = line.text.simplified();
        if (!line.reliable || line.words.isEmpty() || !text.contains(english) ||
            text.contains(otherScript) || text.contains(link)) continue;
        original.append(text);
        selected.append(line);
    }
    if (original.isEmpty()) {
        result.error = QStringLiteral("没找到可替换的英文，请重新框选。");
        return result;
    }
    const QString text = original.join('\n');
    if (text.size() > 12000 || selected.size() > 500) {
        result.error = QStringLiteral("选区文字过多，请分段翻译。");
        return result;
    }
    const QDir runtime(QCoreApplication::applicationDirPath() + "/tools/translate");
    QFile script(":/resources/translate.py");
    if (!script.open(QIODevice::ReadOnly) || !runtime.exists("python.exe") ||
        !runtime.exists("en_zh/model/model.bin")) {
        result.error = QStringLiteral("缺少离线翻译包，请检查 tools/translate。");
        return result;
    }
    QProcess worker;
    worker.setWorkingDirectory(runtime.absolutePath());
    worker.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
    worker.start(runtime.filePath("python.exe"),
                 {"-IB", "-X", "utf8", "-c", QString::fromUtf8(script.readAll())});
    if (!worker.waitForStarted(5000)) {
        result.error = QStringLiteral("无法启动本地翻译引擎。");
        return result;
    }
    worker.write(QJsonDocument(QJsonObject{{"text", text}}).toJson(QJsonDocument::Compact));
    worker.closeWriteChannel();
    QElapsedTimer clock;
    clock.start();
    while (!worker.waitForFinished(80) && worker.state() != QProcess::NotRunning) {
        if (cancelled->load() || clock.elapsed() > 60000) {
            worker.kill();
            worker.waitForFinished(2000);
            result.error = QStringLiteral("翻译超时，请缩小选区。");
            return result;
        }
    }
    if (cancelled->load()) return result;
    const auto output = QJsonDocument::fromJson(worker.readAllStandardOutput()).object();
    const auto translations = output.value("text").toString().split('\n');
    if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0 ||
        translations.size() != selected.size() || !output.contains("text")) {
        result.error = QStringLiteral("离线翻译失败，请检查语言包后重试。");
        return result;
    }
    const QRegularExpression han(QStringLiteral("\\p{Han}"));
    for (int i = 0; i < translations.size(); ++i) {
        QString value = translations[i].trimmed();
        if (value.size() > 2048 || value.size() > original[i].size() * 2 + 4 ||
            value.contains("<unk>") || !value.contains(han) || value == original[i]) continue;
        selected[i].text = value;
        result.lines.append(selected[i]);
    }
    result.ok = !result.lines.isEmpty();
    if (!result.ok) result.error = QStringLiteral("未得到可替换的中文，请尝试框选完整英文句子。");
    return result;
}

QList<Annotation> translationMarks(const QImage &source, const QVector<OcrLine> &lines) {
    QList<Annotation> marks;
    for (const auto &line : lines) {
        Annotation m;
        m.tool = MarkTool::Text;
        m.text = line.text;
        QRect row;
        for (const auto &word : line.words) {
            const auto clipped = source.rect().intersected(word);
            if (clipped.isEmpty()) continue;
            row = row.united(clipped);
            m.replacedWords.append(clipped);
        }
        if (row.height() < 4 || row.width() < 7 || m.text.isEmpty()) continue;
        m.color = replacementInk(source, m.replacedWords);
        // Fit by actual ink rather than the font's em box. Keep the original
        // left edge and optical centre, including when the translation is shorter.
        int lo = 8, hi = std::clamp(qRound(row.height() * 1.3), 8, 160);
        QRectF best;
        while (lo <= hi) {
            const int mid = (lo + hi) / 2;
            m.fontSize = mid;
            const auto bounds = annotationBounds(m);
            if (bounds.width() <= row.width() + 1 && bounds.height() <= row.height() + 2) {
                best = bounds;
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
        if (best.isEmpty()) continue;
        m.fontSize = hi;
        m.a = QPointF(row.left() - best.left(), QRectF(row).center().y() - best.center().y());
        m.b = m.a;
        marks.append(m);
    }
    return marks;
}
