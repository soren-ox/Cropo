#pragma once
#include <QRgb>

namespace Optics {
// Mix coverage and premultiplied colour together. Each 16-bit lane holds
// one 8-bit channel and its fraction. Weight ranges from 0 through 256.
inline QRgb mixPixels(QRgb a, QRgb b, unsigned weight) {
    constexpr unsigned lanes = 0x00ff00ffu;
    const auto rb = (a & lanes) * (256 - weight) + (b & lanes) * weight + 0x00800080u;
    const auto ag = ((a >> 8) & lanes) * (256 - weight) +
                    ((b >> 8) & lanes) * weight + 0x00800080u;
    return ((rb >> 8) & lanes) | (ag & (lanes << 8));
}
}
