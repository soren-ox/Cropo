#pragma once
#include "appearance.h"
#include <QImage>
#include <QJsonArray>
#include <QFutureWatcher>
#include <QPlainTextEdit>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <atomic>
#include <memory>

struct OcrResult {
    QString text, error, language;
    QJsonArray languages;
    bool ok = false;
};
OcrResult recognizeLocalText(QImage image, QString language,
                             std::shared_ptr<std::atomic_bool> cancelled);
class OcrWindow : public RoundedDialog {
    Q_OBJECT
  public:
    explicit OcrWindow(QImage image, QWidget *parent = nullptr);
    ~OcrWindow() override;
    void recognize();

  private:
    QImage image_;
    QFutureWatcher<OcrResult> watcher_;
    std::shared_ptr<std::atomic_bool> cancelled_;
    QPlainTextEdit *text_;
    QComboBox *languages_;
    QLabel *status_;
    QPushButton *copy_, *retry_;
};
void showOcrWindow(QImage image, QWidget *parent = nullptr);
