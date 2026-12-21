#pragma once
#include "annotations.h"
#include <QFutureWatcher>
#include <QHash>
#include <QTimer>
#include <QLockFile>
#include <functional>

struct HistoryGroup {
    QString id, name;
    bool operator==(const HistoryGroup &) const = default;
};
struct HistoryEntry {
    QString id, group = "default", created, updated, document;
    QSize size;
    int revision = 0;
    bool operator==(const HistoryEntry &) const = default;
};
struct SavedPin {
    QString documentId;
    QPoint position;
    double zoom = 1;
    bool topmost = true;
    double opacity = 1;
    bool operator==(const SavedPin &) const = default;
};
struct DocumentSnapshot {
    // An edit of an already committed document can reuse its immutable
    // source from disk when the queued image budget is full.
    QImage source;
    QList<Annotation> marks;
    int revision = 0;
};
struct HistoryIndex {
    QList<HistoryGroup> groups = {{"default", QStringLiteral("未分组")}};
    QList<HistoryEntry> entries;
    QList<SavedPin> pins;
};
struct HistoryDiskResult {
    HistoryIndex index;
    QByteArray manifest;
    QString error;
    bool recovered = false, unsupported = false;
    std::shared_ptr<QLockFile> lock;
};
// No PNG encoding, hashing or file operations on the UI/drag path. One worker
// commits immutable blobs before the manifest; the previous checkpoint stays live.
class HistoryStore : public QObject {
    Q_OBJECT
  public:
    explicit HistoryStore(QString root, QObject *parent = nullptr);
    ~HistoryStore() override;
    bool ready() const {
        return ready_;
    }
    bool readOnly() const {
        return readOnly_;
    }
    const HistoryIndex &index() const {
        return index_;
    }
    QString root() const {
        return root_;
    }
    QString lastError() const {
        return lastError_;
    }
    QString remember(DocumentPtr document, QString existingId = {});
    void setPins(QList<SavedPin> pins);
    QString createGroup(QString name);
    bool renameGroup(QString id, QString name);
    bool removeGroup(QString id);
    bool moveEntry(QString id, QString group);
    bool removeEntry(QString id);
    void openDocument(QString id, std::function<void(DocumentPtr, QString)> callback);
    void preview(QString id, std::function<void(QImage)> callback);
    bool flush(int timeoutMs = 5000);
    void retry();
  signals:
    void loaded();
    void changed();
    void committed();
    void errorOccurred(QString error);

  private:
    void dirty();
    void write();
    void fail(QString message);
    HistoryEntry *entry(QString id);
    const DocumentSnapshot *latestSnapshot(const QString &id) const;
    void trackDocument(const DocumentPtr &document, const QString &id);
    QString root_, lastError_;
    HistoryIndex index_;
    QByteArray lastManifest_;
    std::shared_ptr<QLockFile> lock_;
    QHash<QString, DocumentSnapshot> pending_, inFlight_;
    QHash<AnnotationDocument *, QString> liveIds_;
    QHash<QString, std::weak_ptr<AnnotationDocument>> liveDocuments_;
    QFutureWatcher<HistoryDiskResult> loader_, writer_;
    QTimer timer_;
    bool ready_ = false, readOnly_ = false, dirty_ = false, writing_ = false, writeFailed_ = false;
};
