#include "../resources/cropo-icon.h"
#include <QBuffer>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QTextStream>

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    if (argc != 2) {
        return 2;
    }
    const QString directory = QString::fromLocal8Bit(argv[1]);
    if (!QDir().mkpath(directory)) {
        return 3;
    }
    QList<QByteArray> pngs;
    const QList<int> sizes = {16, 20, 24, 32, 40, 48, 64, 128, 256};
    for (int size : sizes) {
        const auto image = cropoIconImage(size);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG") ||
            !image.save(directory + QString("/cropo-%1.png").arg(size))) {
            return 4;
        }
        pngs.append(png);
    }
    QFile file(directory + "/cropo.ico");
    if (!file.open(QIODevice::WriteOnly)) {
        return 5;
    }
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint16(0) << quint16(1) << quint16(sizes.size());
    quint32 offset = 6 + 16 * sizes.size();
    for (int i = 0; i < sizes.size(); ++i) {
        const auto size = quint8(sizes[i] == 256 ? 0 : sizes[i]);
        stream << size << size << quint8(0) << quint8(0) << quint16(1) << quint16(32)
               << quint32(pngs[i].size()) << offset;
        offset += pngs[i].size();
    }
    for (const auto &png : pngs) {
        if (stream.writeRawData(png.constData(), png.size()) != png.size()) {
            return 6;
        }
    }
    if (!cropoIconImage(1024).save(directory + "/cropo-1024.png")) {
        return 7;
    }
    QImage preview(420, 110, QImage::Format_ARGB32_Premultiplied);
    preview.fill(QColor("#f7f9fc"));
    {
        QPainter painter(&preview);
        int x = 14;
        for (int size : {16, 24, 32, 48, 64, 96}) {
            painter.drawImage(x, (110 - size) / 2, cropoIconImage(size));
            x += size + 16;
        }
    }
    if (!preview.save(directory + "/cropo-icon-sizes.png")) {
        return 8;
    }
    QTextStream(stdout) << "cropo ICO sizes: 16,20,24,32,40,48,64,128,256; PNG master: 1024\n";
    return stream.status() == QDataStream::Ok ? 0 : 9;
}
