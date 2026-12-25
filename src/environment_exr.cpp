#include "assets.h"
#include "environment.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#pragma warning(push, 0)
#pragma warning(disable: 4702)
#define TINYEXR_USE_THREAD 0
#define TINYEXR_IMPLEMENTATION
#include "tinyexr.h"
#pragma warning(pop)

RadianceImage readExr(const std::vector<std::uint8_t>& bytes)
{
    EXRVersion version{};
    require(ParseEXRVersionFromMemory(&version, bytes.data(), bytes.size()) == TINYEXR_SUCCESS &&
        !version.multipart && !version.non_image && !version.tiled, "Expected a single-part scanline OpenEXR.");
    struct Header {
        EXRHeader value;
        Header() { InitEXRHeader(&value); }
        ~Header() { FreeEXRHeader(&value); }
    } header;
    const char* message = nullptr;
    auto status = ParseEXRHeaderFromMemory(&header.value, &version, bytes.data(), bytes.size(), &message);
    if (message) FreeEXRErrorMessage(message);
    require(status == TINYEXR_SUCCESS, "Invalid OpenEXR header.");
    const auto& box = header.value.data_window;
    const int64_t w = int64_t(box.max_x) - box.min_x + 1, h = int64_t(box.max_y) - box.min_y + 1;
    require(w > 0 && h > 0 && w <= 4096 && h <= 2048 && w*h <= 4*1024*1024 &&
        header.value.num_channels >= 3 && header.value.num_channels <= 4, "OpenEXR dimensions or channels exceed the budget.");
    int red = -1, green = -1, blue = -1;
    for (int i = 0; i < header.value.num_channels; ++i) {
        const auto& channel = header.value.channels[i];
        require(channel.x_sampling == 1 && channel.y_sampling == 1, "OpenEXR subsampling is unsupported.");
        if (strcmp(channel.name, "R") == 0) red = i;
        if (strcmp(channel.name, "G") == 0) green = i;
        if (strcmp(channel.name, "B") == 0) blue = i;
        const int type = header.value.pixel_types[i];
        require(type == TINYEXR_PIXELTYPE_HALF || type == TINYEXR_PIXELTYPE_FLOAT,
            "Expected half or float OpenEXR pixels.");
        header.value.requested_pixel_types[i] = TINYEXR_PIXELTYPE_FLOAT;
    }
    require(red >= 0 && green >= 0 && blue >= 0, "OpenEXR requires R, G and B channels.");
    struct Image {
        EXRImage value;
        Image() { InitEXRImage(&value); }
        ~Image() { FreeEXRImage(&value); }
    } image;
    message = nullptr;
    status = LoadEXRImageFromMemory(&image.value, &header.value, bytes.data(), bytes.size(), &message);
    if (message) FreeEXRErrorMessage(message);
    require(status == TINYEXR_SUCCESS && image.value.images && image.value.width == w && image.value.height == h,
        "OpenEXR scanline decoding failed.");
    RadianceImage result{unsigned(w), unsigned(h), {}};
    result.pixels.reserve(size_t(w*h));
    for (int64_t i = 0; i < w*h; ++i) {
        const auto pixel = [&](int ch) {
            const float sample = reinterpret_cast<const float*>(image.value.images[ch])[i];
            return std::isfinite(sample) ? std::clamp(sample, 0.f, 64000.f) : 0.f;
        };
        result.pixels.push_back({pixel(red), pixel(green), pixel(blue)});
    }
    return result;
}
