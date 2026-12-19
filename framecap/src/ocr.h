#pragma once
#include "appearance.h"
#include "annotations.h"
#include "scanwave.h"
#include <QFutureWatcher>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QPlainTextEdit>
#include <atomic>
#include <memory>

struct OcrLine {
    QString text;
    QVector<QRect> words;
    bool reliable = true;
};
struct OcrResult {
    QString text, error, language;
    QJsonArray languages;
    bool ok = false;
    QVector<OcrLine> lines;
};
using CancelFlag = std::shared_ptr<std::atomic_bool>;
OcrResult recognizeLocalText(QImage image, QString language, CancelFlag cancelled);
OcrResult translateEnglishLines(QVector<OcrLine> lines, CancelFlag cancelled);
QList<Annotation> translationMarks(const QImage &source, const QVector<OcrLine> &lines);

class OcrWindow : public RoundedDialog {
    Q_OBJECT
  public:
    explicit OcrWindow(QImage image, QWidget *parent = nullptr, bool inSelection = false);
    explicit OcrWindow(DocumentPtr document, QWidget *parent);
    ~OcrWindow() override;
    void reject() override;
    void recognize();

  signals:
    void scanning(bool busy);
    void succeeded();

  private:
    void finish();
    void addLanguages(const QJsonArray &languages);
    QImage image_;
    DocumentPtr document_;
    QFutureWatcher<OcrResult> watcher_;
    CancelFlag cancelled_ = std::make_shared<std::atomic_bool>(false);
    QPlainTextEdit *text_ = nullptr;
    QComboBox *languages_ = nullptr;
    QLabel *status_ = nullptr;
    QPushButton *copy_ = nullptr, *retry_ = nullptr;
    bool translating_ = false;
};
void showOcrWindow(QImage image, QWidget *parent = nullptr);
class AnnotationCanvas;
void showTranslationWindow(AnnotationCanvas *canvas);
