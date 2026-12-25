#pragma once

#include "model.h"

struct BlendStamp {
    std::uint64_t modified = 0, size = 0, created = 0;
    bool operator==(const BlendStamp&) const = default;
};

struct BlendChanged {};

BlendStamp blendStamp(const std::filesystem::path& path) noexcept;
Model readBlend(const std::filesystem::path& source, const std::filesystem::path& blender,
    BlendStamp stamp, const std::atomic_uint64_t& latest, std::uint64_t id);
