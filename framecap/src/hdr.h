#pragma once
#include "core.h"
#include <QJsonObject>

struct HdrOutput {
    QString name;
    QRect bounds;
    bool active = false;
    int bits = 0;
    double peakNits = 0;
};
struct HdrCapabilities {
    QList<HdrOutput> outputs;
    QString error;
    QJsonObject toJson() const;
};
HdrCapabilities hdrCapabilities();
// Optional scRGB -> SDR PNG pipeline. No HDR file/container is claimed.
CaptureFrame captureAdvancedDesktop(QList<MonitorInfo> monitors);
double halfToLinear(quint16 bits);
QRgb toneMapScRgb(double r, double g, double b);
QImage decodeDesktopSurface(const uchar *data, int width, int height, qsizetype rowPitch,
                            bool floating, int rotation, QString *error);
