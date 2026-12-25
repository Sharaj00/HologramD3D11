#pragma once

#include <DirectXMath.h>
#include <atomic>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

constexpr unsigned MaxJoints = MAX_SKIN_JOINTS;
constexpr unsigned MaxSceneJointBindings = 16'384;

struct Vertex {
    DirectX::XMFLOAT3 position, normal;
    DirectX::XMFLOAT2 uv;
    DirectX::XMUINT4 joints{};
    DirectX::XMFLOAT4 weights{};
    DirectX::XMFLOAT2 uv1{};
    DirectX::XMFLOAT4 tint{1, 1, 1, 1};
    DirectX::XMFLOAT4 tangent{};
};

struct Image {
    unsigned width, height;
    std::vector<std::uint8_t> rgba;
};

enum class Map : unsigned { Base, MetallicRoughness, Normal, Occlusion, Emissive, Shade, Opacity, Count };
inline constexpr size_t MapCount = size_t(Map::Count);
enum class Alpha : int { Opaque, Mask, Blend };

struct Texture {
    int image = -1;
    unsigned addressU = 10497, addressV = 10497;
    unsigned uv = 0;
    bool transformed = false;
    DirectX::XMFLOAT3 u{1, 0, 0}, v{0, 1, 0};
};

struct Toon {
    DirectX::XMFLOAT3 shade{1, 1, 1}, outline{};
    float shift = 0, toony = .9f, width = 0;
    unsigned outlineMode = 0;
};

struct Part {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices, lodIndices;
    int node = -1, skin = -1;
    std::array<Texture, MapCount> maps{};
    DirectX::XMFLOAT4 color{1, 1, 1, 1};
    DirectX::XMFLOAT3 emissive{};
    float metallic = 0, roughness = .65f, normalScale = 1, occlusion = 1;
    Alpha alpha = Alpha::Opaque;
    float cutoff = .5f;
    bool unlit = false;
    bool baseAlpha = true;
    bool doubleSided = false;
    std::optional<Toon> toon;
};

struct Transform {
    DirectX::XMFLOAT3 translation{0, 0, 0};
    DirectX::XMFLOAT4 rotation{0, 0, 0, 1};
    DirectX::XMFLOAT3 scale{1, 1, 1};
};

struct Node {
    int parent;
    Transform transform;
    std::optional<DirectX::XMFLOAT4X4> matrix;
};

struct Skin {
    std::vector<unsigned> joints;
    std::vector<DirectX::XMFLOAT4X4> inverseBind;
};

enum class Channel { Translation, Rotation, Scale };

struct Track {
    unsigned node;
    Channel channel;
    bool step;
    std::vector<float> times;
    std::vector<DirectX::XMFLOAT4> values;
};

struct Clip {
    std::wstring name;
    std::vector<Track> tracks;
    float duration = 0;
};

struct Model {
    std::vector<Node> nodes;
    std::vector<unsigned> order;
    std::vector<Part> parts;
    std::vector<Image> images;
    std::vector<Skin> skins;
    std::vector<Clip> clips;
    DirectX::XMFLOAT3 center{};
    DirectX::XMFLOAT3 halfExtent{};
    float radius = 1;
    bool reverseFront = false;

    void pose(int clip, float seconds, std::vector<Transform>& transforms,
              std::vector<DirectX::XMFLOAT4X4>& globals) const;
    void palette(unsigned skin, const std::vector<DirectX::XMFLOAT4X4>& globals,
                 DirectX::XMFLOAT4X4* matrices) const;
};

struct SupersededLoad {};
Model readModel(const std::filesystem::path& path,
              const std::atomic_uint64_t& latest, std::uint64_t request);
