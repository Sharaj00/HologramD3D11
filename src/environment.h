#pragma once

#include <DirectXMath.h>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <vector>

struct Environment {
    static constexpr unsigned DiffuseSize = 16, SpecularSize = 64, SpecularLevels = 7, BrdfSize = 64;
    std::vector<DirectX::XMFLOAT4> diffuse;
    std::vector<DirectX::XMFLOAT4> specular;
};

Environment prepareEnvironment(const std::wstring& name, const std::atomic_uint64_t& latest, std::uint64_t id);
const std::vector<DirectX::XMFLOAT2>& brdfLookup();

struct RadianceImage {
    unsigned width = 0, height = 0;
    std::vector<DirectX::XMFLOAT3> pixels;
};

RadianceImage readExr(const std::vector<std::uint8_t>& bytes);
