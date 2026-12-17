#include "hdr.h"
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <QColorSpace>
#include <QJsonArray>
#include <QPainter>
#include <QSet>
#include <QTransform>
#include <algorithm>
#include <cmath>
#include <cstring>
using Microsoft::WRL::ComPtr;
namespace {
QString failure(HRESULT hr) {
    return QStringLiteral("DXGI 0x%1").arg(quint32(hr), 8, 16, QChar('0'));
}
QRect bounds(const RECT &r) {
    return {r.left, r.top, r.right - r.left, r.bottom - r.top};
}
bool isHdr(const DXGI_OUTPUT_DESC1 &d) {
    return d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ||
           d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
}
} // namespace
QJsonObject HdrCapabilities::toJson() const {
    QJsonArray list;
    for (const auto &o : outputs) {
        list.append(QJsonObject{{"name", o.name},
                                {"hdr_active", o.active},
                                {"bits", o.bits},
                                {"peak_nits", o.peakNits},
                                {"x", o.bounds.x()},
                                {"y", o.bounds.y()},
                                {"width", o.bounds.width()},
                                {"height", o.bounds.height()}});
    }
    return {{"outputs", list},
            {"error", error},
            {"output_format", "8-bit sRGB PNG; HDR input tone-mapped to SDR"}};
}
HdrCapabilities hdrCapabilities() {
    HdrCapabilities result;
    ComPtr<IDXGIFactory1> factory;
    auto hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        result.error = failure(hr);
        return result;
    }
    for (UINT ai = 0; ai < 16; ++ai) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (!adapter) {
            continue;
        }
        for (UINT oi = 0; oi < 16; ++oi) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (!output) {
                continue;
            }
            DXGI_OUTPUT_DESC d{};
            if (FAILED(output->GetDesc(&d)) || !d.AttachedToDesktop) {
                continue;
            }
            HdrOutput info{QString::fromWCharArray(d.DeviceName), bounds(d.DesktopCoordinates),
                           false, 8, 0};
            ComPtr<IDXGIOutput6> advanced;
            DXGI_OUTPUT_DESC1 desc{};
            if (SUCCEEDED(output.As(&advanced)) && SUCCEEDED(advanced->GetDesc1(&desc))) {
                info.active = isHdr(desc);
                info.bits = int(desc.BitsPerColor);
                info.peakNits = desc.MaxLuminance;
            }
            result.outputs.append(info);
        }
    }
    if (result.outputs.isEmpty()) {
        result.error = QStringLiteral("没有可用的 DXGI 桌面输出。");
    }
    return result;
}
double halfToLinear(quint16 bits) {
    const int exponent = (bits >> 10) & 31, mantissa = bits & 1023;
    const double sign = (bits & 0x8000) ? -1 : 1;
    if (exponent == 31) {
        return mantissa ? 0 : sign * 65504;
    }
    return sign * std::ldexp(exponent ? 1.0 + mantissa / 1024.0 : mantissa / 1024.0,
                             exponent ? exponent - 15 : -14);
}
QRgb toneMapScRgb(double r, double g, double b) {
    // scRGB 1.0 = 80 nit. Fixed ACES approximation, 203-nit paper white.
    // This is a practical SDR preview/export, not an HDR-preserving container.
    auto channel = [](double value) {
        double x = std::isfinite(value) ? std::max(0.0, value) * (80.0 / 203.0) : 0;
        x = std::clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        x = x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1.0 / 2.4) - 0.055;
        return qRound(255 * x);
    };
    return qRgb(channel(r), channel(g), channel(b));
}
QImage decodeDesktopSurface(const uchar *data, int width, int height, qsizetype rowPitch,
                            bool floating, int rotation, QString *error) {
    const int bpp = floating ? 8 : 4;
    if (!data || width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        qint64(width) * height * bpp > 512LL * 1024 * 1024 || rowPitch < qint64(width) * bpp ||
        rowPitch > 1024 * 1024 ||
        (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270)) {
        *error = QStringLiteral("DXGI 像素布局无效或超过内存上限。");
        return {};
    }
    QImage image(width, height, QImage::Format_RGB32);
    if (image.isNull()) {
        *error = QStringLiteral("无法分配截图缓冲。");
        return {};
    }
    for (int y = 0; y < height; ++y) {
        auto *out = reinterpret_cast<QRgb *>(image.scanLine(y));
        const auto *row = data + y * rowPitch;
        for (int x = 0; x < width; ++x) {
            if (floating) {
                quint16 v[4];
                std::memcpy(v, row + x * 8, 8);
                out[x] = toneMapScRgb(halfToLinear(v[0]), halfToLinear(v[1]), halfToLinear(v[2]));
            } else {
                out[x] = qRgb(row[x * 4 + 2], row[x * 4 + 1], row[x * 4]);
            }
        }
    }
    if (rotation) {
        image = image.transformed(QTransform().rotate(rotation));
    }
    image.setColorSpace(QColorSpace::SRgb);
    image.setDevicePixelRatio(1);
    return image;
}
CaptureFrame captureAdvancedDesktop(QList<MonitorInfo> monitors) {
    CaptureFrame result;
    result.monitors = std::move(monitors);
    for (const auto &m : result.monitors) {
        result.physicalDesktop = result.physicalDesktop.united(m.physical);
    }
    auto fail = [&](QString message) {
        result.pixels = {};
        result.error =
            QStringLiteral("增强采集失败：%1。可从托盘关闭增强采集后重试。").arg(message);
        return result;
    };
    const auto size = result.physicalDesktop.size();
    if (size.isEmpty() || qint64(size.width()) * size.height() * 4 > 512LL * 1024 * 1024) {
        return fail(QStringLiteral("桌面超过 512 MiB"));
    }
    result.pixels = QImage(size, QImage::Format_RGB32);
    if (result.pixels.isNull()) {
        return fail(QStringLiteral("无法分配内存"));
    }
    result.pixels.fill(Qt::black);
    ComPtr<IDXGIFactory1> factory;
    auto hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        return fail(failure(hr));
    }
    QSet<QString> captured;
    bool toneMapped = false;
    DwmFlush();
    for (UINT ai = 0; ai < 16; ++ai) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (!adapter) {
            continue;
        }
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        for (UINT oi = 0; oi < 16; ++oi) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (!output) {
                continue;
            }
            DXGI_OUTPUT_DESC desc{};
            if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop) {
                continue;
            }
            const QString name = QString::fromWCharArray(desc.DeviceName);
            const auto monitor = std::find_if(result.monitors.begin(), result.monitors.end(),
                                              [&](const MonitorInfo &m) { return m.name == name; });
            if (monitor == result.monitors.end()) {
                continue;
            }
            if (bounds(desc.DesktopCoordinates) != monitor->physical) {
                return fail(QStringLiteral("显示器布局已改变"));
            }
            if (!device) {
                hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, &device, nullptr, &context);
                if (FAILED(hr)) {
                    return fail(failure(hr));
                }
            }
            ComPtr<IDXGIOutput6> advanced;
            DXGI_OUTPUT_DESC1 details{};
            bool hdr = SUCCEEDED(output.As(&advanced)) && SUCCEEDED(advanced->GetDesc1(&details)) &&
                       isHdr(details);
            ComPtr<IDXGIOutput5> output5;
            if (FAILED(output.As(&output5))) {
                return fail(QStringLiteral("系统不支持 DuplicateOutput1"));
            }
            DXGI_FORMAT format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
            ComPtr<IDXGIOutputDuplication> duplication;
            hr = output5->DuplicateOutput1(device.Get(), 0, 1, &format, &duplication);
            if (FAILED(hr)) {
                return fail(failure(hr));
            }
            DXGI_OUTDUPL_FRAME_INFO info{};
            ComPtr<IDXGIResource> resource;
            hr = duplication->AcquireNextFrame(1200, &info, &resource);
            if (FAILED(hr)) {
                return fail(failure(hr));
            }
            // Every acquired frame is released, including map/format/error exits.
            struct FrameGuard {
                IDXGIOutputDuplication *d;
                ~FrameGuard() {
                    d->ReleaseFrame();
                }
            } guard{duplication.Get()};
            ComPtr<ID3D11Texture2D> texture;
            hr = resource.As(&texture);
            if (FAILED(hr)) {
                return fail(failure(hr));
            }
            D3D11_TEXTURE2D_DESC td{};
            texture->GetDesc(&td);
            if (td.Format != format || td.Width > 16384 || td.Height > 16384 ||
                quint64(td.Width) * td.Height * (hdr ? 8 : 4) > 512ULL * 1024 * 1024) {
                return fail(QStringLiteral("不支持的像素格式或纹理大小"));
            }
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            td.MiscFlags = 0;
            ComPtr<ID3D11Texture2D> staging;
            hr = device->CreateTexture2D(&td, nullptr, &staging);
            if (FAILED(hr)) {
                return fail(failure(hr));
            }
            context->CopyResource(staging.Get(), texture.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
            if (FAILED(hr)) {
                return fail(failure(hr));
            }
            const int rotation = desc.Rotation == DXGI_MODE_ROTATION_ROTATE90    ? 90
                                 : desc.Rotation == DXGI_MODE_ROTATION_ROTATE180 ? 180
                                 : desc.Rotation == DXGI_MODE_ROTATION_ROTATE270 ? 270
                                                                                 : 0;
            QString error;
            auto image =
                decodeDesktopSurface(static_cast<uchar *>(mapped.pData), int(td.Width),
                                     int(td.Height), mapped.RowPitch, hdr, rotation, &error);
            context->Unmap(staging.Get(), 0);
            if (image.isNull()) {
                return fail(error);
            }
            if (image.size() != monitor->physical.size()) {
                return fail(QStringLiteral("旋转后的尺寸与显示器不一致"));
            }
            {
                QPainter painter(&result.pixels);
                painter.drawImage(monitor->physical.topLeft() - result.physicalDesktop.topLeft(),
                                  image);
            }
            captured.insert(name);
            toneMapped |= hdr;
        }
    }
    for (const auto &m : result.monitors) {
        if (!captured.contains(m.name)) {
            return fail(QStringLiteral("部分显示器未采集"));
        }
    }
    result.pixels.setColorSpace(QColorSpace::SRgb);
    result.captureNote = toneMapped ? QStringLiteral("HDR 已映射为 SDR · PNG 保持原始尺寸")
                                    : QStringLiteral("DXGI · SDR");
    return result;
}
