#pragma once
#include "appearance.h"
#include "history.h"
#include <QComboBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSet>
class QStackedLayout;

class HistoryWindow : public RoundedDialog {
    Q_OBJECT
  public:
    explicit HistoryWindow(HistoryStore *store, QWidget *parent = nullptr);
  signals:
    void pinRequested(QString id);

  protected:
    void showEvent(QShowEvent *event) override;

  private:
    void refresh();
    void previews();
    void contextMenu(QPoint position);
    QString groupName(QString id) const;
    HistoryStore *store_;
    QComboBox *groups_;
    QListWidget *list_;
    QLabel *status_;
    QLabel *empty_;
    QStackedLayout *results_;
    QPushButton *open_;
    QSet<QString> requested_;
    bool refreshing_ = false;
};
