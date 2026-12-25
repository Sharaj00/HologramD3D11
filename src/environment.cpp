#include "environment.h"
#include "assets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

using namespace DirectX;

namespace {
RadianceImage hdr(std::span<const std::uint8_t> data)
{
    size_t cursor = 0;
    const auto byte = [&] {
        require(cursor < data.size(), "Truncated Radiance HDR data.");
        return data[cursor++];
    };
    const auto line = [&] {
        std::string text;
        for (auto c = byte(); c != '\n'; c = byte()) {
            require(text.size() < 2048 && cursor < 32 * 1024, "Invalid Radiance HDR header.");
            if (c != '\r') text.push_back(char(c));
        }
        return text;
    };
    const auto magic = line();
    require(magic == "#?RADIANCE" || magic == "#?RGBE", "Invalid Radiance HDR signature.");
    bool rgbe = false;
    for (auto field = line(); !field.empty(); field = line())
        if (field == "FORMAT=32-bit_rle_rgbe") rgbe = true;
    RadianceImage image;
    std::string yDir, xDir;
    std::istringstream dims(line());
    require(rgbe && (dims >> yDir >> image.height >> xDir >> image.width) &&
        (yDir == "-Y" || yDir == "+Y") && (xDir == "+X" || xDir == "-X") &&
        image.width && image.width <= 4096 && image.height && image.height <= 2048,
        "Expected an RGBE Radiance image of at most 4096x2048.");
    image.pixels.resize(size_t(image.width) * image.height);
    std::vector<std::array<std::uint8_t, 4>> scan(image.width);
    for (unsigned y = 0; y < image.height; ++y) {
        const std::array<std::uint8_t, 4> first{byte(), byte(), byte(), byte()};
        if (image.width >= 8 && first[0] == 2 && first[1] == 2 && first[2] < 128) {
            require((unsigned(first[2]) * 256 + first[3]) == image.width, "Invalid Radiance scanline width.");
            for (size_t channel = 0; channel < 4; ++channel) {
                for (unsigned x = 0; x < image.width;) {
                    const unsigned code = byte();
                    const unsigned count = code > 128 ? code - 128 : code;
                    require(count && count <= image.width - x, "Invalid Radiance run length.");
                    if (code > 128) {
                        const auto value = byte();
                        for (unsigned i = 0; i < count; ++i) scan[x++][channel] = value;
                    } else {
                        for (unsigned i = 0; i < count; ++i) scan[x++][channel] = byte();
                    }
                }
            }
        } else {
            scan[0] = first;
            for (unsigned x = 1; x < image.width; ++x) scan[x] = {byte(), byte(), byte(), byte()};
        }
        for (unsigned x = 0; x < image.width; ++x) {
            const auto v = scan[x];
            require(v[0] != 1 || v[1] != 1 || v[2] != 1, "Legacy Radiance run encoding is unsupported.");
            const float scale = v[3] ? std::ldexp(1.f, int(v[3]) - 136) : 0;
            const auto limit = [&](int channel) { return std::min(float(v[channel]) * scale, 64000.f); };
            const auto row = yDir == "-Y" ? y : image.height - 1 - y;
            const auto col = xDir == "+X" ? x : image.width - 1 - x;
            image.pixels[size_t(row) * image.width + col] = {limit(0), limit(1), limit(2)};
        }
    }
    return image;
}

float linear(float x)
{
    return x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
}

RadianceImage source(const std::wstring& name, const std::atomic_uint64_t& latest, std::uint64_t id)
{
    if (name == L"Studio") return {};
    Assets assets(name, latest, id);
    const auto ext = lowerExtension(assets.source);
    const auto bytes = assets.file(assets.source);
    if (ext == L".hdr") return hdr(bytes);
    if (ext == L".exr") return readExr(bytes);
    require(ext == L".png" || ext == L".jpg" || ext == L".jpeg",
        "Choose a Radiance HDR, OpenEXR, PNG or JPEG panorama.");
    const auto image = assets.image(bytes);
    RadianceImage converted{image.width, image.height, {}};
    converted.pixels.reserve(size_t(image.width) * image.height);
    for (size_t i = 0; i < image.rgba.size(); i += 4) {
        if (i % (64 * 1024) == 0) assets.cancel();
        converted.pixels.push_back({linear(float(image.rgba[i]) / 255), linear(float(image.rgba[i+1]) / 255),
            linear(float(image.rgba[i+2]) / 255)});
    }
    return converted;
}

XMVECTOR studio(FXMVECTOR d)
{
    const auto lobe = [&](float x, float y, float z, float exponent) {
        return std::pow(std::max(0.f, XMVectorGetX(XMVector3Dot(d,
            XMVector3Normalize(XMVectorSet(x, y, z, 0))))), exponent);
    };
    return XMVectorSet(.09f, .10f, .14f, 0) +
        XMVectorSet(7, 6, 4.5f, 0) * lobe(-.45f, .8f, .6f, 14) +
        XMVectorSet(2.5f, 3.2f, 5, 0) * lobe(.8f, .35f, -.3f, 17) +
        XMVectorSet(.66f, .56f, .46f, 0) * lobe(0, -.99f, .1f, 5);
}

XMVECTOR lookup(const RadianceImage& p, FXMVECTOR dir)
{
    if (!p.width) return studio(dir);
    XMFLOAT3 v;
    XMStoreFloat3(&v, dir);
    const float x = (std::atan2(v.z, v.x) / XM_2PI + .5f) * p.width - .5f;
    const float y = std::acos(std::clamp(v.y, -1.f, 1.f)) * p.height / XM_PI - .5f;
    const int left = int(std::floor(x)), top = int(std::floor(y));
    const auto texel = [&](int cx, int cy) {
        const auto col = unsigned(cx + int(p.width)) % p.width;
        const auto row = unsigned(std::clamp(cy, 0, int(p.height) - 1));
        return XMLoadFloat3(&p.pixels[size_t(row) * p.width + col]);
    };
    return XMVectorLerp(XMVectorLerp(texel(left, top), texel(left + 1, top), x - left),
        XMVectorLerp(texel(left, top + 1), texel(left + 1, top + 1), x - left), y - top);
}

XMVECTOR cube(unsigned face, float x, float y)
{
    const XMFLOAT3 dir[] = {{1, -y, -x}, {-1, -y, x}, {x, 1, y},
        {x, -1, -y}, {x, -y, 1}, {-x, -y, -1}};
    return XMVector3Normalize(XMLoadFloat3(&dir[face]));
}

float radical(unsigned i)
{
    i = (i << 16) | (i >> 16);
    i = ((i & 0x55555555u) << 1) | ((i & 0xaaaaaaaau) >> 1);
    i = ((i & 0x33333333u) << 2) | ((i & 0xccccccccu) >> 2);
    i = ((i & 0x0f0f0f0fu) << 4) | ((i & 0xf0f0f0f0u) >> 4);
    i = ((i & 0x00ff00ffu) << 8) | ((i & 0xff00ff00u) >> 8);
    return float(i) * 2.3283064365386963e-10f;
}

constexpr unsigned Samples = 96;

std::array<XMFLOAT3, Samples> hemisphere(float roughness, bool diffuse)
{
    std::array<XMFLOAT3, Samples> samples{};
    const float a2 = roughness * roughness * roughness * roughness;
    for (unsigned i = 0; i < Samples; ++i) {
        const float u = (float(i) + .5f) / Samples, v = radical(i);
        const float phi = XM_2PI * u;
        const float ct = std::sqrt(diffuse ? (1 - v) : (1 - v) / (1 + (a2 - 1) * v));
        const float st = std::sqrt(std::max(0.f, 1 - ct * ct));
        samples[i] = {std::cos(phi) * st, std::sin(phi) * st, ct};
    }
    return samples;
}
}

Environment prepareEnvironment(const std::wstring& name, const std::atomic_uint64_t& latest, std::uint64_t id)
{
    const auto image = source(name, latest, id);
    Environment result;
    const auto build = [&](std::vector<XMFLOAT4>& map, unsigned levels, unsigned base, bool diffuse) {
        for (unsigned level = 0; level < levels; ++level) {
            const unsigned size = base >> level;
            const auto basis = hemisphere(levels == 1 ? 1.f : float(level) / float(levels - 1), diffuse);
            for (unsigned face = 0; face < 6; ++face) {
                if (latest.load(std::memory_order_relaxed) != id) throw SupersededLoad{};
                for (unsigned y = 0; y < size; ++y) {
                    for (unsigned x = 0; x < size; ++x) {
                        const auto n = cube(face, 2 * (x + .5f) / size - 1, 2 * (y + .5f) / size - 1);
                        XMVECTOR value = XMVectorZero();
                        float weight = 0;
                        if (!diffuse && !level) {
                            value = lookup(image, n);
                            weight = 1;
                        } else {
                            const auto up = std::abs(XMVectorGetZ(n)) > .95f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(0, 0, 1, 0);
                            const auto tangent = XMVector3Normalize(XMVector3Cross(up, n));
                            const auto bitangent = XMVector3Cross(n, tangent);
                            for (const auto& s : basis) {
                                const auto h = tangent * s.x + bitangent * s.y + n * s.z;
                                const auto dir = diffuse ? h : XMVector3Normalize(2 * s.z * h - n);
                                const float w = diffuse ? 1.f : std::max(0.f, XMVectorGetX(XMVector3Dot(n, dir)));
                                if (w == 0) continue;
                                value += lookup(image, dir) * w;
                                weight += w;
                            }
                        }
                        XMFLOAT4 texel{};
                        XMStoreFloat4(&texel, value / std::max(weight, 1e-6f));
                        texel.w = 1;
                        map.push_back(texel);
                    }
                }
            }
        }
    };
    build(result.diffuse, 1, Environment::DiffuseSize, true);
    build(result.specular, Environment::SpecularLevels, Environment::SpecularSize, false);
    return result;
}

const std::vector<XMFLOAT2>& brdfLookup()
{
    static const auto values = [] {
        std::vector<XMFLOAT2> samples;
        constexpr unsigned size = Environment::BrdfSize;
        for (unsigned y = 0; y < size; ++y) {
            const float rough = (y + .5f) / size, a2 = rough * rough * rough * rough;
            const auto basis = hemisphere(rough, false);
            for (unsigned x = 0; x < size; ++x) {
                const float nv = (x + .5f) / size;
                const auto v = XMVectorSet(std::sqrt(1 - nv * nv), 0, nv, 0);
                float scale = 0, bias = 0;
                for (const auto& h : basis) {
                    const auto hVec = XMLoadFloat3(&h);
                    const float vh = std::max(0.f, XMVectorGetX(XMVector3Dot(v, hVec)));
                    const float nl = 2 * vh * h.z - nv;
                    if (nl <= 0) continue;
                    const float visible = 2 * nl * vh / std::max(h.z * (nl * std::sqrt(nv * nv * (1 - a2) + a2) +
                        nv * std::sqrt(nl * nl * (1 - a2) + a2)), 1e-6f);
                    const float f = std::pow(1 - vh, 5.f);
                    scale += (1 - f) * visible;
                    bias += f * visible;
                }
                samples.emplace_back(scale / Samples, bias / Samples);
            }
        }
        return samples;
    }();
    return values;
}
