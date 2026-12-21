#include "history.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {
constexpr qint64 maxJson = 32LL * 1024 * 1024, maxPixels = 32LL * 1024 * 1024;
QString uuid() {
    return QUuid::createUuid().toString(QUuid::Id128);
}
QString now() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}
void require(bool ok, QString message) {
    if (!ok) {
        throw message;
    }
}
bool hashName(const QString &s) {
    static const QRegularExpression re("^[a-f0-9]{64}$");
    return re.match(s).hasMatch();
}
bool idName(const QString &s) {
    static const QRegularExpression re("^[a-f0-9]{32}$");
    return re.match(s).hasMatch();
}
QString hash(const QByteArray &data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}
QByteArray bytes(QString path, qint64 limit = maxJson) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        throw QStringLiteral("无法读取历史文件 %1：%2")
            .arg(QFileInfo(path).fileName(), file.errorString());
    }
    require(file.size() > 0 && file.size() <= limit, QStringLiteral("历史文件大小无效。"));
    return file.readAll();
}
QJsonObject object(const QByteArray &data) {
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(data, &error);
    require(error.error == QJsonParseError::NoError && doc.isObject(),
            QStringLiteral("历史 JSON 损坏。"));
    return doc.object();
}
void atomicBytes(QString path, const QByteArray &data) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    require(file.open(QIODevice::WriteOnly),
            QStringLiteral("历史写入失败：%1").arg(file.errorString()));
    require(file.write(data) == data.size() && file.commit(),
            QStringLiteral("历史原子提交失败：%1").arg(file.errorString()));
}
void atomicPng(QString path, const QImage &image) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    require(file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit(),
            QStringLiteral("历史图片写入失败：%1").arg(file.errorString()));
}
QJsonArray point(QPointF p) {
    return {p.x(), p.y()};
}
QPointF readPoint(QJsonValue value) {
    const auto a = value.toArray();
    require(a.size() == 2 && a[0].isDouble() && a[1].isDouble(), QStringLiteral("历史坐标无效。"));
    QPointF p(a[0].toDouble(), a[1].toDouble());
    require(std::isfinite(p.x()) && std::isfinite(p.y()) && std::abs(p.x()) <= 1000000 &&
                std::abs(p.y()) <= 1000000,
            QStringLiteral("历史坐标超出范围。"));
    return p;
}
QJsonArray encodeMarks(const QList<Annotation> &marks) {
    QJsonArray result;
    for (const auto &m : marks) {
        QJsonArray points;
        for (auto p : m.points) {
            points.append(point(p));
        }
        QJsonObject mark{{"tool", int(m.tool)}, {"a", point(m.a)}, {"b", point(m.b)},
                         {"points", points}, {"color", m.color.name(QColor::HexArgb)},
                         {"width", m.width}, {"fontSize", m.fontSize}, {"text", m.text}};
        if (!m.replacedWords.isEmpty()) {
            QJsonArray words;
            for (const auto &word : m.replacedWords) {
                words.append(QJsonArray{word.x(), word.y(), word.width(), word.height()});
            }
            mark["replacedWords"] = words;
        }
        result.append(mark);
    }
    return result;
}
QList<Annotation> decodeMarks(QJsonValue value, QSize size) {
    require(value.isArray() && value.toArray().size() <= 500, QStringLiteral("历史标注数量无效。"));
    QList<Annotation> result;
    int remainingWords = 8192;
    for (const auto item : value.toArray()) {
        require(item.isObject(), QStringLiteral("历史标注无效。"));
        const auto o = item.toObject();
        Annotation m;
        const int tool = o["tool"].toInt(-1);
        require(tool >= 1 && tool <= 5, QStringLiteral("历史标注类型无效。"));
        m.tool = MarkTool(tool);
        m.a = readPoint(o["a"]);
        m.b = readPoint(o["b"]);
        m.color = QColor(o["color"].toString());
        m.width = o["width"].toDouble(-1);
        m.fontSize = o["fontSize"].toDouble(-1);
        m.text = o["text"].toString();
        require(m.color.isValid() && m.width >= 1 && m.width <= 32 && m.fontSize >= 8 &&
                    m.fontSize <= 160 && m.text.size() <= 2048,
                QStringLiteral("历史标注参数无效。"));
        require(o["points"].isArray() && o["points"].toArray().size() <= 8192,
                QStringLiteral("历史笔迹无效。"));
        for (auto p : o["points"].toArray()) {
            m.points.append(readPoint(p));
        }
        if (o.contains("replacedWords")) {
            const auto words = o["replacedWords"].toArray();
            require(m.tool == MarkTool::Text && !words.isEmpty() && words.size() <= remainingWords,
                    QStringLiteral("历史译文区域数量无效。"));
            remainingWords -= words.size();
            for (const auto &value : words) {
                const auto rect = value.toArray();
                require(rect.size() == 4, QStringLiteral("历史译文区域无效。"));
                const int x = rect[0].toInt(-1), y = rect[1].toInt(-1);
                const int w = rect[2].toInt(-1), h = rect[3].toInt(-1);
                require(x >= 0 && y >= 0 && w > 0 && h > 0 && w <= size.width() - x &&
                            h <= size.height() - y, QStringLiteral("历史译文区域超出图片范围。"));
                m.replacedWords.append(QRect(x, y, w, h));
            }
        }
        result.append(std::move(m));
    }
    require(validReplacementAreas(result, size), QStringLiteral("历史译文区域总面积超限。"));
    return result;
}
QJsonObject readDocument(QString root, QString key) {
    require(hashName(key), QStringLiteral("历史文档引用无效。"));
    const auto data = bytes(root + "/documents/" + key + ".json");
    require(hash(data) == key, QStringLiteral("历史文档校验失败。"));
    const auto doc = object(data);
    require(doc["schemaVersion"].toInt() == 1 && hashName(doc["source"].toString()),
            QStringLiteral("历史文档版本或图片引用无效。"));
    const QSize size(doc["width"].toInt(), doc["height"].toInt());
    require(size.width() > 0 && size.height() > 0 && size.width() <= 16384 &&
                size.height() <= 16384 && qint64(size.width()) * size.height() <= maxPixels,
            QStringLiteral("历史图片尺寸超限。"));
    decodeMarks(doc["marks"], size);
    const auto path = root + "/images/" + doc["source"].toString() + ".png";
    QImageReader reader(path, "PNG");
    require(reader.size() == size, QStringLiteral("历史图片缺失或尺寸不匹配。"));
    QFile png(path);
    require(png.open(QIODevice::ReadOnly) && png.size() >= 44 &&
                png.size() <= 160LL * 1024 * 1024 && png.seek(png.size() - 12),
            QStringLiteral("历史图片文件无效。"));
    require(png.read(12) == QByteArray::fromHex("0000000049454e44ae426082"),
            QStringLiteral("历史图片写入不完整。"));
    return doc;
}
QByteArray encodeIndex(const HistoryIndex &index) {
    QJsonArray groups, entries, pins;
    for (auto g : index.groups) {
        groups.append(QJsonObject{{"id", g.id}, {"name", g.name}});
    }
    for (auto e : index.entries) {
        entries.append(QJsonObject{{"id", e.id},
                                   {"group", e.group},
                                   {"created", e.created},
                                   {"updated", e.updated},
                                   {"width", e.size.width()},
                                   {"height", e.size.height()},
                                   {"revision", e.revision},
                                   {"document", e.document}});
    }
    for (auto p : index.pins) {
        pins.append(QJsonObject{{"documentId", p.documentId},
                                {"position", point(p.position)},
                                {"zoom", p.zoom},
                                {"topmost", p.topmost},
                                {"opacity", p.opacity}});
    }
    return QJsonDocument(
               QJsonObject{
                   {"schemaVersion", 1}, {"groups", groups}, {"entries", entries}, {"pins", pins}})
        .toJson(QJsonDocument::Compact);
}
HistoryIndex decodeIndex(QString root, const QByteArray &data) {
    const auto o = object(data);
    require(o["schemaVersion"].toInt() == 1, QStringLiteral("历史版本不支持。"));
    require(o["groups"].isArray() && o["entries"].isArray() && o["pins"].isArray(),
            QStringLiteral("历史索引结构无效。"));
    require(o["groups"].toArray().size() <= 32 && o["entries"].toArray().size() <= 200 &&
                o["pins"].toArray().size() <= 16,
            QStringLiteral("历史索引超过数量上限。"));
    HistoryIndex index;
    index.groups.clear();
    QSet<QString> groups, entries;
    for (auto value : o["groups"].toArray()) {
        auto g = value.toObject();
        const auto id = g["id"].toString(), name = g["name"].toString();
        require((id == "default" || idName(id)) && !groups.contains(id) &&
                    !name.trimmed().isEmpty() && name.size() <= 32,
                QStringLiteral("历史分组无效。"));
        groups.insert(id);
        index.groups.append({id, name});
    }
    require(groups.contains("default"), QStringLiteral("历史缺少默认分组。"));
    for (auto value : o["entries"].toArray()) {
        const auto e = value.toObject();
        HistoryEntry entry{e["id"].toString(),       e["group"].toString(),
                           e["created"].toString(),  e["updated"].toString(),
                           e["document"].toString(), {e["width"].toInt(), e["height"].toInt()},
                           e["revision"].toInt()};
        require(idName(entry.id) && !entries.contains(entry.id) && groups.contains(entry.group) &&
                    QDateTime::fromString(entry.created, Qt::ISODateWithMs).isValid(),
                QStringLiteral("历史条目无效。"));
        const auto doc = readDocument(root, entry.document);
        require(entry.size == QSize(doc["width"].toInt(), doc["height"].toInt()),
                QStringLiteral("历史尺寸不一致。"));
        entries.insert(entry.id);
        index.entries.append(entry);
    }
    for (auto value : o["pins"].toArray()) {
        const auto p = value.toObject();
        SavedPin pin{p["documentId"].toString(), readPoint(p["position"]).toPoint(),
                     p["zoom"].toDouble(), p["topmost"].toBool(true), p["opacity"].toDouble(1)};
        require(entries.contains(pin.documentId) && std::isfinite(pin.zoom) && pin.zoom >= 0.05 &&
                    pin.zoom <= 8,
                QStringLiteral("历史贴图引用或缩放无效。"));
        require(std::isfinite(pin.opacity) && pin.opacity >= 0.1 && pin.opacity <= 1,
                QStringLiteral("历史贴图不透明度无效。"));
        index.pins.append(pin);
    }
    return index;
}
HistoryDiskResult load(QString root) {
    HistoryDiskResult result;
    if (!QDir().mkpath(root)) {
        result.unsupported = true;
        result.error = QStringLiteral("历史目录不可写，原有数据已保护。");
        return result;
    }
    result.lock = std::make_shared<QLockFile>(root + "/history.lock");
    result.lock->setStaleLockTime(0);
    if (!result.lock->tryLock(0)) {
        result.unsupported = true;
        result.error = QStringLiteral("历史目录已被其他实例占用，已禁止并发写入。");
        return result;
    }
    // Only this format's abandoned QSaveFile temporaries, after exclusive lock.
    const QRegularExpression temporary("^\\.?[a-f0-9]{64}\\.(png|json)\\.[A-Za-z0-9]{6}$");
    for (const auto &folder : {QString("images"), QString("documents"), QString("previews")}) {
        const QDir dir(root + "/" + folder);
        for (auto file : dir.entryInfoList(QDir::Files | QDir::Hidden | QDir::NoSymLinks)) {
            if (temporary.match(file.fileName()).hasMatch()) {
                QFile::remove(file.absoluteFilePath());
            }
        }
    }
    const auto primary = root + "/state.json", previous = root + "/state.previous.json";
    if (!QFileInfo::exists(primary) && !QFileInfo::exists(previous)) {
        // A portable copy may lose its indexes during temporary-folder cleanup.
        // Never let the first empty startup commit delete surviving assets.
        for (const auto &folder : {QString("documents"), QString("images"), QString("previews")}) {
            const QDir dir(root + "/" + folder);
            const auto files = dir.entryInfoList({folder == "documents" ? "*.json" : "*.png"},
                                                  QDir::Files | QDir::Hidden | QDir::NoSymLinks);
            for (const auto &file : files) {
                if (hashName(file.completeBaseName())) {
                    result.unsupported = true;
                    result.error = QStringLiteral("历史索引丢失，已只读保护原有文件。请先备份 data/history 再恢复索引。");
                    return result;
                }
            }
        }
        return result;
    }
    try {
        const auto data = bytes(primary, 2 * 1024 * 1024);
        const auto o = object(data);
        if (o["schemaVersion"].toInt() > 1) {
            result.unsupported = true;
            result.error = QStringLiteral("历史由更新版本创建，已只读保护，请使用对应新版。 ");
            return result;
        }
        result.index = decodeIndex(root, data);
        result.manifest = data;
        return result;
    } catch (const QString &error) {
        result.error = error;
    }
    try {
        result.manifest = bytes(previous, 2 * 1024 * 1024);
        result.index = decodeIndex(root, result.manifest);
        result.recovered = true;
        result.error = QStringLiteral("历史主索引异常，已恢复上一次完整快照。");
    } catch (const QString &) {
        result.unsupported = true;
        result.error = QStringLiteral("历史索引和备份均无法读取，已只读保护原文件。");
    }
    return result;
}
void cleanup(QString root, const QByteArray &current, const QByteArray &previous) {
    QSet<QString> docs, images;
    for (const auto &data : {current, previous}) {
        if (data.isEmpty()) {
            continue;
        }
        for (auto value : object(data)["entries"].toArray()) {
            const auto key = value.toObject()["document"].toString();
            docs.insert(key);
            images.insert(object(bytes(root + "/documents/" + key + ".json"))["source"].toString());
        }
    }
    for (const auto &folder : {QString("documents"), QString("images"), QString("previews")}) {
        const auto retained = folder == "images" ? images : docs;
        const QString suffix = folder == "documents" ? ".json" : ".png";
        const QDir dir(root + "/" + folder);
        for (auto file : dir.entryInfoList(QDir::Files | QDir::NoSymLinks)) {
            if (file.fileName().endsWith(suffix) && hashName(file.completeBaseName()) &&
                !retained.contains(file.completeBaseName())) {
                QFile::remove(file.absoluteFilePath());
            }
        }
    }
}
HistoryDiskResult commit(QString root, HistoryIndex index, QHash<QString, DocumentSnapshot> updates,
                         QByteArray previous, std::shared_ptr<QLockFile> lock) {
    HistoryDiskResult result;
    try {
        require(lock && lock->isLocked(), QStringLiteral("历史目录未取得独占锁。"));
        for (auto folder : {"images", "documents", "previews"}) {
            require(QDir().mkpath(root + "/" + folder), QStringLiteral("无法创建历史目录。"));
        }
        for (auto &entry : index.entries) {
            if (updates.contains(entry.id)) {
                const auto &snapshot = updates[entry.id];
                auto source = snapshot.source;
                if (source.isNull()) {
                    // Keep only marks in the queue under memory pressure.
                    // Decoding is confined to this worker. A missing source
                    // fails the commit and retains the edit for retry.
                    const auto previousDoc = readDocument(root, entry.document);
                    const auto sourceKey = previousDoc["source"].toString();
                    source = QImageReader(root + "/images/" + sourceKey + ".png", "PNG").read();
                    require(!source.isNull() && source.size() == entry.size,
                            QStringLiteral("历史原图读取失败，标注尚未保存。"));
                }
                source = source.convertToFormat(QImage::Format_RGBA8888);
                require(!source.isNull(), QStringLiteral("历史原图为空。"));
                QCryptographicHash digest(QCryptographicHash::Sha256);
                digest.addData(QByteArray::number(source.width()) + "," +
                               QByteArray::number(source.height()) + ":");
                for (int y = 0; y < source.height(); ++y) {
                    digest.addData(
                        QByteArrayView(reinterpret_cast<const char *>(source.constScanLine(y)),
                                       source.width() * 4));
                }
                const auto sourceKey = QString::fromLatin1(digest.result().toHex());
                const auto imagePath = root + "/images/" + sourceKey + ".png";
                if (!QFileInfo::exists(imagePath)) {
                    atomicPng(imagePath, source);
                }
                const auto data = QJsonDocument(QJsonObject{{"schemaVersion", 1},
                                                            {"source", sourceKey},
                                                            {"width", source.width()},
                                                            {"height", source.height()},
                                                            {"marks", encodeMarks(snapshot.marks)}})
                                      .toJson(QJsonDocument::Compact);
                require(data.size() <= maxJson, QStringLiteral("标注文档超过历史存储上限。"));
                entry.document = hash(data);
                const auto docPath = root + "/documents/" + entry.document + ".json";
                if (!QFileInfo::exists(docPath)) {
                    atomicBytes(docPath, data);
                }
                const auto previewPath = root + "/previews/" + entry.document + ".png";
                if (!QFileInfo::exists(previewPath)) {
                    const QSize size =
                        source.size().scaled({160, 100}, Qt::KeepAspectRatio).expandedTo({1, 1});
                    QImage thumbnail(size, QImage::Format_ARGB32_Premultiplied);
                    thumbnail.fill(Qt::transparent);
                    {
                        QPainter painter(&thumbnail);
                        painter.setRenderHint(QPainter::Antialiasing);
                        painter.setRenderHint(QPainter::SmoothPixmapTransform);
                        painter.scale(double(size.width()) / source.width(),
                                      double(size.height()) / source.height());
                        painter.drawImage(0, 0, replacementBase(source, snapshot.marks));
                        for (auto &mark : snapshot.marks) {
                            painter.fillPath(annotationInk(mark), mark.color);
                        }
                    }
                    atomicPng(previewPath, thumbnail);
                }
            }
        }
        QSet<QString> assets;
        qint64 size = 0;
        for (auto e : index.entries) {
            const auto doc = readDocument(root, e.document);
            const auto source = doc["source"].toString();
            if (!assets.contains(source)) {
                size += QFileInfo(root + "/images/" + source + ".png").size();
                assets.insert(source);
            }
            size += QFileInfo(root + "/documents/" + e.document + ".json").size() +
                    QFileInfo(root + "/previews/" + e.document + ".png").size();
        }
        require(size <= 512LL * 1024 * 1024,
                QStringLiteral("历史存储达到 512 MiB，请清理历史后重试保存。"));
        result.manifest = encodeIndex(index);
        require(result.manifest.size() <= 2 * 1024 * 1024, QStringLiteral("历史索引过大。"));
        atomicBytes(root + "/state.previous.json", previous.isEmpty() ? result.manifest : previous);
        atomicBytes(root + "/state.json", result.manifest);
        result.index = std::move(index);
        // Cleanup failure cannot invalidate an already committed checkpoint.
        try {
            cleanup(root, result.manifest, previous);
        } catch (const QString &) {
        }
    } catch (const QString &error) {
        result.error = error;
    }
    return result;
}
struct OpenResult {
    DocumentSnapshot snapshot;
    QString error;
};
OpenResult readImage(QString root, QString key) {
    OpenResult result;
    try {
        const auto doc = readDocument(root, key);
        QImageReader reader(root + "/images/" + doc["source"].toString() + ".png", "PNG");
        result.snapshot.source = reader.read();
        require(!result.snapshot.source.isNull(),
                QStringLiteral("历史图片解码失败：%1").arg(reader.errorString()));
        result.snapshot.marks = decodeMarks(doc["marks"], result.snapshot.source.size());
    } catch (const QString &error) {
        result.error = error;
    }
    return result;
}
} // namespace

HistoryStore::HistoryStore(QString root, QObject *parent)
    : QObject(parent), root_(std::move(root)) {
    timer_.setSingleShot(true);
    timer_.setInterval(300);
    connect(&timer_, &QTimer::timeout, this, &HistoryStore::write);
    connect(&loader_, &QFutureWatcher<HistoryDiskResult>::finished, this, [this] {
        auto result = loader_.result();
        const auto additions = index_.entries;
        index_ = result.index;
        if (!additions.isEmpty()) {
            // Captures made while loading are already newest-first.
            index_.entries = additions + index_.entries;
        }
        while (index_.entries.size() > 200) {
            QSet<QString> active;
            for (auto pin : index_.pins) {
                active.insert(pin.documentId);
            }
            bool removed = false;
            for (int i = index_.entries.size() - 1; i >= 0; --i) {
                if (!active.contains(index_.entries[i].id)) {
                    pending_.remove(index_.entries[i].id);
                    index_.entries.removeAt(i);
                    removed = true;
                    break;
                }
            }
            if (!removed) {
                break;
            }
        }
        lock_ = result.lock;
        lastManifest_ = result.manifest;
        readOnly_ = result.unsupported;
        ready_ = true;
        if (!result.error.isEmpty()) {
            fail(result.error);
        }
        emit loaded();
        emit changed();
        if (dirty_ && !readOnly_) {
            timer_.start();
        }
    });
    connect(&writer_, &QFutureWatcher<HistoryDiskResult>::finished, this, [this] {
        const auto result = writer_.result();
        writing_ = false;
        if (!result.error.isEmpty()) {
            for (auto i = inFlight_.cbegin(); i != inFlight_.cend(); ++i) {
                if (!pending_.contains(i.key())) {
                    pending_.insert(i.key(), i.value());
                }
            }
            inFlight_.clear();
            dirty_ = true;
            writeFailed_ = true;
            fail(result.error);
            return;
        }
        for (const auto &saved : result.index.entries) {
            if (!inFlight_.contains(saved.id)) {
                continue;
            }
            if (auto *current = entry(saved.id)) {
                // Keep the most recent durable source reachable even when a
                // newer edit is pending. Older checkpoint files can already
                // be pruned on the next commit. Never replace newer marks.
                if (current->revision >= saved.revision) {
                    current->document = saved.document;
                }
            }
        }
        lastManifest_ = result.manifest;
        inFlight_.clear();
        lastError_.clear();
        writeFailed_ = false;
        emit committed();
        emit changed();
        if (dirty_) {
            timer_.start();
        }
    });
    loader_.setFuture(QtConcurrent::run([root = root_] { return load(root); }));
}
HistoryStore::~HistoryStore() {
    timer_.stop();
    loader_.disconnect(this);
    writer_.disconnect(this);
}
HistoryEntry *HistoryStore::entry(QString id) {
    for (auto &e : index_.entries) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}
void HistoryStore::fail(QString message) {
    lastError_ = std::move(message);
    emit errorOccurred(lastError_);
}
void HistoryStore::dirty() {
    dirty_ = true;
    writeFailed_ = false;
    if (ready_ && !readOnly_) {
        timer_.start();
    }
    emit changed();
}
void HistoryStore::trackDocument(const DocumentPtr &document, const QString &id) {
    auto *raw = document.get();
    liveIds_.insert(raw, id);
    const auto weak = std::weak_ptr<AnnotationDocument>(document);
    liveDocuments_[id] = weak;
    connect(raw, &AnnotationDocument::changed, this, [this, weak, id] {
        if (auto doc = weak.lock()) {
            remember(doc, id);
        }
    });
    connect(raw, &QObject::destroyed, this, [this, raw, id] {
        liveIds_.remove(raw);
        if (liveDocuments_.value(id).expired()) {
            liveDocuments_.remove(id);
        }
    });
}
QString HistoryStore::remember(DocumentPtr document, QString existingId) {
    if (readOnly_ || !document || document->source().isNull()) {
        return {};
    }
    auto id = liveIds_.value(document.get());
    // Reopening a pin or adding another view of the same live document is
    // not an edit. Actual edits arrive via changed() with an explicit ID.
    if (existingId.isEmpty() && !id.isEmpty() && entry(id)) {
        return id;
    }
    const auto &source = document->source();
    if (source.width() > 16384 || source.height() > 16384 ||
        qint64(source.width()) * source.height() > maxPixels ||
        source.sizeInBytes() > 128LL * 1024 * 1024) {
        fail(QStringLiteral(
            "历史图片超过单图上限（128 MiB / 16384 边长 / 32M 像素），本次尚未录入。"));
        return {};
    }
    QSet<qint64> sources;
    qint64 queuedBytes = 0;
    const auto count = [&](const QImage &image) {
        if (!sources.contains(image.cacheKey())) {
            sources.insert(image.cacheKey());
            queuedBytes += image.sizeInBytes();
        }
    };
    for (const auto &s : pending_) {
        count(s.source);
    }
    for (const auto &s : inFlight_) {
        count(s.source);
    }
    count(document->source());
    QImage queuedSource = source;
    if (queuedBytes > 256LL * 1024 * 1024) {
        const auto *stored = id.isEmpty() ? nullptr : entry(id);
        if (!stored || stored->document.isEmpty()) {
            fail(QStringLiteral("历史后台队列暂满，本次尚未录入。请保留贴图或先导出图片。"));
            return {};
        }
        // Existing pins never replace their source image. Persist edits even
        // if the pin closes before the current batch has finished writing.
        queuedSource = {};
    }
    if (id.isEmpty()) {
        id = existingId.isEmpty() ? uuid() : existingId;
        trackDocument(document, id);
    }
    auto *current = entry(id);
    if (!current) {
        if (index_.entries.size() >= 200) {
            QSet<QString> active;
            for (auto pin : index_.pins) {
                active.insert(pin.documentId);
            }
            for (int i = index_.entries.size() - 1; i >= 0; --i) {
                if (!active.contains(index_.entries[i].id)) {
                    pending_.remove(index_.entries[i].id);
                    index_.entries.removeAt(i);
                    break;
                }
            }
        }
        HistoryEntry value;
        value.id = id;
        value.created = value.updated = now();
        value.size = document->source().size();
        index_.entries.prepend(value);
        current = &index_.entries.first();
    }
    current->updated = now();
    ++current->revision;
    pending_[id] = {std::move(queuedSource), document->marks(), current->revision};
    dirty();
    return id;
}
void HistoryStore::setPins(QList<SavedPin> pins) {
    if (readOnly_ || (lastError_.isEmpty() && index_.pins == pins)) {
        return;
    }
    index_.pins = std::move(pins);
    dirty();
}
QString HistoryStore::createGroup(QString name) {
    name = name.trimmed();
    if (!ready_ || readOnly_ || name.isEmpty() || name.size() > 32 || index_.groups.size() >= 32) {
        return {};
    }
    for (auto g : index_.groups) {
        if (g.name == name) {
            return {};
        }
    }
    const auto id = uuid();
    index_.groups.append({id, name});
    dirty();
    return id;
}
bool HistoryStore::renameGroup(QString id, QString name) {
    name = name.trimmed();
    if (!ready_ || readOnly_ || id == "default" || name.isEmpty() || name.size() > 32) {
        return false;
    }
    for (auto g : index_.groups) {
        if (g.id != id && g.name == name) {
            return false;
        }
    }
    for (auto &g : index_.groups) {
        if (g.id == id) {
            g.name = name;
            dirty();
            return true;
        }
    }
    return false;
}
bool HistoryStore::removeGroup(QString id) {
    if (!ready_ || readOnly_ || id == "default") {
        return false;
    }
    for (int i = 0; i < index_.groups.size(); ++i) {
        if (index_.groups[i].id == id) {
            index_.groups.removeAt(i);
            for (auto &e : index_.entries) {
                if (e.group == id) {
                    e.group = "default";
                }
            }
            dirty();
            return true;
        }
    }
    return false;
}
bool HistoryStore::moveEntry(QString id, QString group) {
    if (!ready_ || readOnly_) {
        return false;
    }
    bool valid = false;
    for (auto g : index_.groups) {
        valid |= g.id == group;
    }
    if (auto *e = entry(id); e && valid) {
        e->group = group;
        dirty();
        return true;
    }
    return false;
}
bool HistoryStore::removeEntry(QString id) {
    if (!ready_ || readOnly_) {
        return false;
    }
    for (auto pin : index_.pins) {
        if (pin.documentId == id) {
            fail(QStringLiteral("请先关闭对应贴图，再删除这条历史。"));
            return false;
        }
    }
    for (int i = 0; i < index_.entries.size(); ++i) {
        if (index_.entries[i].id == id) {
            index_.entries.removeAt(i);
            pending_.remove(id);
            dirty();
            return true;
        }
    }
    return false;
}
void HistoryStore::write() {
    if (!ready_ || readOnly_ || writing_ || !dirty_) {
        return;
    }
    writing_ = true;
    dirty_ = false;
    writeFailed_ = false;
    inFlight_ = std::move(pending_);
    pending_.clear();
    writer_.setFuture(QtConcurrent::run(
        [root = root_, index = index_, updates = inFlight_, previous = lastManifest_,
         lock = lock_] { return commit(root, index, updates, previous, lock); }));
}
void HistoryStore::retry() {
    if (readOnly_) {
        return;
    }
    writeFailed_ = false;
    dirty_ = true;
    timer_.start();
}
bool HistoryStore::flush(int timeoutMs) {
    timer_.stop();
    if (readOnly_) {
        return false;
    }
    QElapsedTimer elapsed;
    elapsed.start();
    while ((!ready_ || writing_ || dirty_) && elapsed.elapsed() < timeoutMs) {
        if (writeFailed_ || readOnly_) {
            return false;
        }
        if (ready_ && !writing_) {
            write();
        }
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 5);
        QThread::msleep(1);
    }
    return ready_ && !writing_ && !dirty_ && !readOnly_;
}
const DocumentSnapshot *HistoryStore::latestSnapshot(const QString &id) const {
    const auto pending = pending_.constFind(id);
    if (pending != pending_.cend()) {
        return &pending.value();
    }
    const auto writing = inFlight_.constFind(id);
    return writing == inFlight_.cend() ? nullptr : &writing.value();
}
void HistoryStore::openDocument(QString id, std::function<void(DocumentPtr, QString)> callback) {
    auto *e = entry(id);
    if (!e) {
        callback({}, QStringLiteral("历史条目不存在。"));
        return;
    }
    if (auto live = liveDocuments_.value(id).lock()) {
        callback(live, {});
        return;
    }
    // Unsaved/current edits can be opened without reading a stale disk revision.
    if (const auto *s = latestSnapshot(id); s && !s->source.isNull()) {
        auto doc = std::make_shared<AnnotationDocument>(s->source, s->marks);
        trackDocument(doc, id);
        callback(doc, {});
        return;
    }
    const auto key = e->document;
    auto *watcher = new QFutureWatcher<OpenResult>(this);
    connect(watcher, &QFutureWatcher<OpenResult>::finished, this,
            [this, watcher, id, key, callback = std::move(callback)]() mutable {
                auto result = watcher->result();
                watcher->deleteLater();
                const auto *current = entry(id);
                if (!current) {
                    callback({}, QStringLiteral("历史已被删除。"));
                    return;
                }
                // A concurrent open may have finished, been edited and even
                // closed while the worker was decoding an older checkpoint.
                if (auto live = liveDocuments_.value(id).lock()) {
                    callback(live, {});
                    return;
                }
                const auto *latest = latestSnapshot(id);
                if (current->document != key || (latest && !latest->source.isNull())) {
                    openDocument(id, std::move(callback));
                    return;
                }
                if (!result.error.isEmpty()) {
                    callback({}, result.error);
                    return;
                }
                auto doc = std::make_shared<AnnotationDocument>(
                    result.snapshot.source, latest ? latest->marks : result.snapshot.marks);
                trackDocument(doc, id);
                callback(doc, {});
            });
    watcher->setFuture(QtConcurrent::run([root = root_, key] { return readImage(root, key); }));
}
void HistoryStore::preview(QString id, std::function<void(QImage)> callback) {
    auto *e = entry(id);
    if (!e || e->document.isEmpty()) {
        callback({});
        return;
    }
    auto *watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this,
            [watcher, callback = std::move(callback)] {
                callback(watcher->result());
                watcher->deleteLater();
            });
    watcher->setFuture(QtConcurrent::run([path = root_ + "/previews/" + e->document + ".png"] {
        QImageReader reader(path, "PNG");
        const auto size = reader.size();
        return size.width() > 0 && size.height() > 0 && size.width() <= 160 && size.height() <= 100
                   ? reader.read()
                   : QImage();
    }));
}
