#include "optics.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace {
using Microsoft::WRL::ComPtr;

constexpr char shader[] = R"hlsl(
Texture2D<float4> background : register(t0);
SamplerState linearClamp : register(s0);
cbuffer Lens : register(b0) {
    float2 outputSize;
    float2 sourceOrigin;
    float2 sourceStep;
    float2 sourceSize;
    float radius;
    float rimWidth;
    float bend;
    float dispersion;
    float4 card;
};

float4 vertex(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
}

float3 sampleBackdrop(float2 pixel) {
    float2 lo = float2(0.5, 0.5);
    return background.SampleLevel(linearClamp, clamp(pixel, lo, sourceSize-lo) / sourceSize, 0).rgb;
}

float4 pixel(float4 position : SV_Position) : SV_Target {
    if (card.x > 0) {
        float2 halfSize = outputSize * 0.5;
        float band = 0.7 * min(halfSize.x, halfSize.y);
        float3 sum = 0;
        float weights = 0;
        float2 unit = float2(1, 0);
        [loop] for (int i = 0; i < 32; ++i) {
            float r2 = (i + 0.5) * (6.25 / 32.0);
            float2 p = position.xy + unit * (sqrt(r2) * card.x);
            unit = float2(-0.73736886*unit.x - 0.67549029*unit.y,
                           0.67549029*unit.x - 0.73736886*unit.y);
            float2 v = p - halfSize;
            float2 bounds = abs(v) - halfSize + radius;
            float sd = length(max(bounds, 0)) + min(0, max(bounds.x,bounds.y)) - radius;
            if (sd <= 0) {
                float k = pow(saturate(1 + sd / band), 12.0);
                float2 uv = p - v / max(length(v), 0.001) * (0.065*k) * outputSize;
                float weight = exp(-r2*0.5);
                sum += weight * sampleBackdrop(sourceOrigin + uv * sourceStep);
                weights += weight;
            }
        }
        float3 rgb = sum / max(0.0001, weights);
        float y = dot(rgb, float3(0.2126,0.7152,0.0722));
        return float4(saturate(lerp(y.xxx, rgb, 1.5)), 1);
    }
    float2 centered = position.xy - outputSize * 0.5;
    float2 q = abs(centered) - outputSize * 0.5 + radius;
    float2 corner = max(q, 0);
    float len = length(corner);
    float distance = len + min(max(q.x, q.y), 0) - radius;
    float2 direction = float2(centered.x >= 0 ? 1 : -1, centered.y >= 0 ? 1 : -1);
    float2 normal = direction * (len > 0 ? corner / len : (q.x > q.y ? float2(1, 0) : float2(0, 1)));
    float edge = saturate(1 + distance / rimWidth);
    // A rounded cross section. Compute tan(i - t) with Snell's law,
    // using an air/glass index ratio of 1 / 1.49.
    float si = edge * 0.985;
    float ci = sqrt(saturate(1 - si * si));
    float st = si / 1.49;
    float ct = sqrt(saturate(1 - st * st));
    float lens = (si * ct - ci * st) / max(0.001, ci * ct + si * st);
    float2 offset = -normal * (bend * lens);
    float2 sourcePixel = sourceOrigin + position.xy * sourceStep;
    float2 bent = sourcePixel + offset;
    float3 sharp = sampleBackdrop(bent);
    float3 dispersed = float3(sampleBackdrop(bent + offset * dispersion).r, sharp.g,
                              sampleBackdrop(bent - offset * dispersion).b);
    float rimLight = saturate(dot(normal, float2(-0.64, -0.77)));
    float3 color = dispersed + edge * edge * (0.088 * rimLight - 0.035);
    return float4(saturate(color), 1);
}
)hlsl";

struct Constants {
    float width, height, left, top, stepX, stepY, sourceWidth, sourceHeight;
    float radius, rimWidth, bend, dispersion;
    float sigma, spare1, spare2, spare3;
};
static_assert(sizeof(Constants) == 64);

struct Rgb {
    float red, green, blue;

    Rgb operator+(Rgb other) const {
        return {red + other.red, green + other.green, blue + other.blue};
    }
    Rgb operator*(float weight) const {
        return {red * weight, green * weight, blue * weight};
    }
};

// Read-only view of the RGBA texture. Avoid calling QImage accessors for
// each of the twelve neighbouring texels of a dispersed sample.
struct TextureView {
    const uchar *data;
    qsizetype stride;
    int w, h;
    explicit TextureView(const QImage &image)
        : data(image.constBits()), stride(image.bytesPerLine()), w(image.width()), h(image.height()) {}
    Rgb sample(float x, float y) const {
        x = std::clamp(x - 0.5f, 0.0f, float(w - 1));
        y = std::clamp(y - 0.5f, 0.0f, float(h - 1));
        const int x0 = int(x), y0 = int(y);
        const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const auto read = [&](int col, int row) -> Rgb {
            const auto *p = data + row * stride + col * 4;
            return {p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
        };
        const float tx = x - x0, ty = y - y0;
        const Rgb top = read(x0, y0) * (1 - tx) + read(x1, y0) * tx;
        const Rgb bottom = read(x0, y1) * (1 - tx) + read(x1, y1) * tx;
        return top * (1 - ty) + bottom * ty;
    }
};

// Approximate a Gaussian by three separable box passes on machines without
// D3D11. Work in premultiplied colour to exclude taps outside rounded corners.
QImage softwareCard(const QImage &texture, QSize output, const Constants &lens) {
    QImage a(output, QImage::Format_ARGB32_Premultiplied), b(output, a.format());
    if (a.isNull() || b.isNull()) {
        return {};
    }
    float w = output.width() * .5f, h = output.height() * .5f;
    const auto band = .7f * std::min(w, h);
    const TextureView tex(texture);
    const bool direct = texture.size()==output && lens.left==0 && lens.top==0 &&
                        std::abs(lens.stepX-1)<.00001 && std::abs(lens.stepY-1)<.00001;
    for (int y = 0; y < output.height(); ++y) {
        auto row = reinterpret_cast<QRgb *>(a.scanLine(y));
        for (int x = 0; x < output.width(); ++x) {
            float dx = x + .5f - w, dy = y + .5f - h;
            float qx = std::abs(dx) - w + lens.radius, qy = std::abs(dy) - h + lens.radius;
            float sd = (qx>0 && qy>0 ? std::sqrt(qx*qx+qy*qy) : std::max(qx,qy)) - lens.radius;
            if (sd > 0) {
                row[x] = 0;
                continue;
            }
            float t = std::max(0.f, 1 + sd / band);
            float t3 = t * t * t;
            float k = t3 * t3 * t3 * t3 * .065f / std::max(.001f, std::sqrt(dx*dx+dy*dy));
            // Most of a full-card sample has sub-quantization displacement.
            // One direct texel gives at most a one-level colour difference.
            if (direct && k*std::max(std::abs(dx)*w,std::abs(dy)*h)<.0009f) {
                const auto *c=tex.data+y*tex.stride+4*x;
                row[x]=qRgb(c[0],c[1],c[2]);
                continue;
            }
            auto rgb = tex.sample(lens.left + (x + .5f - dx * k * 2 * w) * lens.stepX,
                              lens.top + (y + .5f - dy * k * 2 * h) * lens.stepY);
            row[x] = qRgb(qRound(rgb.red * 255), qRound(rgb.green * 255), qRound(rgb.blue * 255));
        }
    }
    auto pass = [](const QImage &from, QImage &to, int radius, bool vertical) {
        int width = from.width(), n = vertical ? from.height() : width;
        int stride = vertical ? width : 1, count = 2 * radius + 1;
        const auto *src = reinterpret_cast<const QRgb *>(from.constBits());
        auto *dst = reinterpret_cast<QRgb *>(to.bits());
        for (int i = 0; i < (vertical ? width : from.height()); ++i) {
            int offset = vertical ? i : i * width;
            auto in = src + offset;
            auto out = dst + offset;
#if defined(__SSE2__)
            // Average all BGRA channels together. For count <= 15 the
            // rounded-up reciprocal errs by less than 1/count for any
            // possible channel sum, so the rounded bytes match integer division.
            if (count <= 15) {
                const auto zero = _mm_setzero_si128();
                const auto inv = _mm_set1_epi16(short((65536 + count - 1) / count));
                auto pixel = [&](int j) {
                    auto v = _mm_cvtsi32_si128(int(in[std::clamp(j, 0, n - 1) * stride]));
                    return _mm_unpacklo_epi8(v, zero);
                };
                auto sum = _mm_set1_epi16(short(radius));
                for (int j = -radius; j <= radius; ++j)
                    sum = _mm_add_epi16(sum, pixel(j));
                for (int j = 0; j < n; ++j) {
                    auto avg = _mm_mulhi_epu16(sum, inv);
                    out[j * stride] = QRgb(_mm_cvtsi128_si32(_mm_packus_epi16(avg, zero)));
                    sum = _mm_add_epi16(_mm_sub_epi16(sum, pixel(j - radius)),
                                        pixel(j + radius + 1));
                }
                continue;
            }
#endif
            int r = 0, g = 0, b = 0, a = 0;
            auto add = [&](int j, int sign) {
                QRgb v = in[std::clamp(j, 0, n - 1) * stride];
                r += sign * qRed(v);
                g += sign * qGreen(v);
                b += sign * qBlue(v);
                a += sign * qAlpha(v);
            };
            for (int j = -radius; j <= radius; ++j) {
                add(j, 1);
            }
            for (int j = 0; j < n; ++j) {
                out[j * stride] = qRgba((r + radius) / count, (g + radius) / count,
                                        (b + radius) / count, (a + radius) / count);
                add(j - radius, -1);
                add(j + radius + 1, 1);
            }
        }
    };
    for (int i = 0; i < 3; i++) {
        int radius = std::max(1, qRound(lens.sigma - (i + 0.5) / 3.));
        pass(a, b, radius, false);
        pass(b, a, radius, true);
    }
    for (int y = 0; y < a.height(); ++y) {
        auto row = reinterpret_cast<QRgb *>(a.scanLine(y));
        for (int x = 0; x < a.width(); ++x) {
            QRgb c = qUnpremultiply(row[x]);
            float v = qRed(c) * .2126f + qGreen(c) * .7152f + qBlue(c) * .0722f;
            auto sat = [v](int ch) { return std::clamp(qRound(1.5f * ch - .5f * v), 0, 255); };
            row[x] = qRgb(sat(qRed(c)), sat(qGreen(c)), sat(qBlue(c)));
        }
    }
    return a;
}

QImage renderSoftware(const QImage &texture, QSize output, const Constants &lens) {
    QImage result(output, QImage::Format_RGB32);
    if (result.isNull()) {
        return {};
    }
    const float halfW = lens.width * 0.5f, halfH = lens.height * 0.5f;
    const TextureView tex(texture);
    const auto clamp = [](float value) { return std::clamp(value, 0.0f, 1.0f); };
    for (int y = 0; y < output.height(); ++y) {
        auto *row = reinterpret_cast<QRgb *>(result.scanLine(y));
        for (int x = 0; x < output.width(); ++x) {
            const float px = x + 0.5f - halfW, py = y + 0.5f - halfH;
            const float qx = std::abs(px) - halfW + lens.radius,
                        qy = std::abs(py) - halfH + lens.radius;
            const float cx = std::max(0.0f, qx), cy = std::max(0.0f, qy);
            const float len = std::sqrt(cx * cx + cy * cy);
            const float distance = len + std::min(0.0f, std::max(qx, qy)) - lens.radius;
            if (distance <= -lens.rimWidth && lens.stepX == 1 && lens.stepY == 1 &&
                lens.left == 0 && lens.top == 0 && tex.w >= output.width() && tex.h >= output.height()) {
                const auto *c = tex.data + y * tex.stride + 4 * x;
                row[x] = qRgb(c[0], c[1], c[2]);
                continue;
            }
            const float nx = std::copysign(len > 0 ? cx / len : float(qx > qy), px);
            const float ny = std::copysign(len > 0 ? cy / len : float(qx <= qy), py);
            const float edge = clamp(1 + distance / lens.rimWidth);
            const float si = edge * 0.985f, ci = std::sqrt(clamp(1 - si * si));
            const float st = si / 1.49f, ct = std::sqrt(clamp(1 - st * st));
            const float shift =
                lens.bend * ((si * ct - ci * st) / std::max(0.001f, ci * ct + si * st));
            const float ox = -nx * shift, oy = -ny * shift;
            const float sx = lens.left + (x + 0.5f) * lens.stepX + ox;
            const float sy = lens.top + (y + 0.5f) * lens.stepY + oy;
            const auto sharp = tex.sample(sx, sy);
            const auto red = tex.sample(sx + ox * lens.dispersion, sy + oy * lens.dispersion);
            const auto blue = tex.sample(sx - ox * lens.dispersion, sy - oy * lens.dispersion);
            const Rgb color{red.red, sharp.green, blue.blue};
            const float rimLight = clamp(-0.64f * nx - 0.77f * ny);
            const float light = edge * edge * (0.088f * rimLight - 0.035f);
            const auto channel = [&](float value) { return qRound(clamp(value + light) * 255); };
            row[x] = qRgb(channel(color.red), channel(color.green), channel(color.blue));
        }
    }
    return result;
}

class LensRenderer {
  public:
    LensRenderer() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                     D3D11_SDK_VERSION, &device_, nullptr, &context_))) {
            return;
        }
        auto module = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) {
            return;
        }
        const auto compile =
            std::bit_cast<decltype(&D3DCompile)>(GetProcAddress(module, "D3DCompile"));
        ComPtr<ID3DBlob> vertexCode, pixelCode, errors;
        const bool compiled =
            compile &&
            SUCCEEDED(compile(shader, sizeof(shader) - 1, "Cropo lens", nullptr, nullptr, "vertex",
                              "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vertexCode, &errors)) &&
            SUCCEEDED(compile(shader, sizeof(shader) - 1, "Cropo lens", nullptr, nullptr, "pixel",
                              "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pixelCode,
                              errors.ReleaseAndGetAddressOf()));
        if (compiled) {
            device_->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(),
                                        nullptr, &vertex_);
            device_->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                       nullptr, &pixel_);
        }
        vertexCode.Reset();
        pixelCode.Reset();
        errors.Reset();
        FreeLibrary(module);
        if (!vertex_ || !pixel_) {
            return;
        }
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = sizeof(Constants);
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(device_->CreateBuffer(&buffer, nullptr, &constants_))) {
            return;
        }
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        ready_ = SUCCEEDED(device_->CreateSamplerState(&sampler, &sampler_));
    }

    QImage draw(const QImage &source, QSize output, const Constants &lens) {
        if (!ready_ || qint64(output.width()) * output.height() > 4194304 ||
            qint64(source.width()) * source.height() > 4194304) {
            return {};
        }
        if (!prepareSource(source.size()) || !prepareOutput(output)) {
            return {};
        }
        context_->UpdateSubresource(source_.Get(), 0, nullptr, source.constBits(),
                                    UINT(source.bytesPerLine()), 0);
        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &lens, 0, 0);
        D3D11_VIEWPORT viewport{0, 0, lens.width, lens.height, 0, 1};
        context_->RSSetViewports(1, &viewport);
        auto *target = view_.Get();
        context_->OMSetRenderTargets(1, &target, nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vertex_.Get(), nullptr, 0);
        context_->PSSetShader(pixel_.Get(), nullptr, 0);
        auto *texture = backdrop_.Get();
        auto *sampler = sampler_.Get();
        auto *constants = constants_.Get();
        context_->PSSetShaderResources(0, 1, &texture);
        context_->PSSetSamplers(0, 1, &sampler);
        context_->PSSetConstantBuffers(0, 1, &constants);
        context_->Draw(3, 0);
        texture = nullptr;
        context_->PSSetShaderResources(0, 1, &texture);
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        context_->CopyResource(readback_.Get(), target_.Get());

        QImage result(output, QImage::Format_RGBA8888);
        if (result.isNull()) {
            return {};
        }
        D3D11_MAPPED_SUBRESOURCE pixels{};
        if (FAILED(context_->Map(readback_.Get(), 0, D3D11_MAP_READ, 0, &pixels))) {
            ready_ = SUCCEEDED(device_->GetDeviceRemovedReason());
            return {};
        }
        const auto *data = static_cast<const unsigned char *>(pixels.pData);
        for (int y = 0; y < output.height(); ++y) {
            std::memcpy(result.scanLine(y), data + size_t(y) * pixels.RowPitch,
                        size_t(output.width()) * 4);
        }
        context_->Unmap(readback_.Get(), 0);
        return result;
    }

  private:
    static D3D11_TEXTURE2D_DESC textureDesc(QSize size) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = UINT(size.width());
        desc.Height = UINT(size.height());
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        return desc;
    }
    bool prepareSource(QSize size) {
        if (sourceSize_ == size) {
            return true;
        }
        auto desc = textureDesc(size);
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture)) ||
            FAILED(device_->CreateShaderResourceView(texture.Get(), nullptr, &view))) {
            return false;
        }
        source_ = std::move(texture);
        backdrop_ = std::move(view);
        sourceSize_ = size;
        return true;
    }
    bool prepareOutput(QSize size) {
        if (outputSize_ == size) {
            return true;
        }
        auto desc = textureDesc(size);
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> texture, readback;
        ComPtr<ID3D11RenderTargetView> view;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture)) ||
            FAILED(device_->CreateRenderTargetView(texture.Get(), nullptr, &view))) {
            return false;
        }
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &readback))) {
            return false;
        }
        target_ = std::move(texture);
        readback_ = std::move(readback);
        view_ = std::move(view);
        outputSize_ = size;
        return true;
    }

    bool ready_ = false;
    QSize sourceSize_, outputSize_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11PixelShader> pixel_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Buffer> constants_;
    ComPtr<ID3D11Texture2D> source_, target_, readback_;
    ComPtr<ID3D11ShaderResourceView> backdrop_;
    ComPtr<ID3D11RenderTargetView> view_;
};
} // namespace

QImage Optics::render(const QImage &source, const QRect &content, QSize output, double radius,
                      bool strongLens, bool *hardware, Backend backend, Profile profile,
                      double scale) {
    if (hardware) {
        *hardware = false;
    }
    if (source.isNull() || content.isEmpty() || !source.rect().contains(content) ||
        output.isEmpty()) {
        return {};
    }
    const QSize textureSize(
        std::max(1, qRound(source.width() * (output.width() / double(content.width())))),
        std::max(1, qRound(source.height() * (output.height() / double(content.height())))));
    if (textureSize.width() > 4096 || textureSize.height() > 4096) {
        return {};
    }
    const auto texture = source.scaled(textureSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGBA8888);
    if (texture.isNull()) {
        return {};
    }
    const float scaleX = texture.width() / float(source.width()),
                scaleY = texture.height() / float(source.height());
    Constants lens{float(output.width()),
                   float(output.height()),
                   content.x() * scaleX,
                   content.y() * scaleY,
                   content.width() * scaleX / output.width(),
                   content.height() * scaleY / output.height(),
                   float(texture.width()),
                   float(texture.height()),
                   float(std::clamp(radius, 0.0, std::min(output.width(), output.height()) * 0.5)),
                   std::clamp(float(radius) * (strongLens ? .54f : .42f), 2.f,
                              float(std::max(6, output.height())) / 3.f),
                   std::max(2.0f, float(radius) * (strongLens ? .64f : .47f)),
                   strongLens ? 0.045f : 0.031f,
                   0,
                   0,
                   0,
                   0};
    if (profile == Profile::Card) {
        lens.sigma = 3.f * float(scale);
    }
    if (profile == Profile::Thumb) {
        lens.bend = 37.f * float(output.height()) / 120.f;
        lens.dispersion = .12f;
        lens.rimWidth = lens.radius * .86f;
    }

    if (backend == Backend::Preferred) {
        static LensRenderer renderer;
        auto result = renderer.draw(texture, output, lens);
        if (!result.isNull()) {
            if (hardware) {
                *hardware = true;
            }
            return result;
        }
    }
    if (lens.sigma > 0) {
        return softwareCard(texture, output, lens);
    }
    return renderSoftware(texture, output, lens);
}
