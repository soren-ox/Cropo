#pragma once
#include <QKeyEvent>
#include <QKeySequence>
#include <QMap>
#include <QObject>
#include <QSettings>

struct KeyAction {
    QString id, label, group, fallback;
    int scope;
};
// One source for dispatch, hints and persisted user overrides. Text editing has
// its own scope so letters typed through an IME never trigger drawing tools.
class Shortcuts : public QObject {
    Q_OBJECT
  public:
    static Shortcuts &instance();
    static const QList<KeyAction> &actions();
    QKeySequence key(const QString &id) const;
    QString hint(const QString &id) const;
    bool matches(const QString &id, const QKeyEvent *event) const;
    void load(QSettings &settings);
    bool validate(const QMap<QString, QKeySequence> &keys, QString *error,
                  QString *badId = nullptr) const;
    void apply(const QMap<QString, QKeySequence> &keys, QSettings &settings);
  signals:
    void changed();

  private:
    QMap<QString, QKeySequence> keys_;
};
