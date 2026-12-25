#include "assets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <locale>
#include <limits>
#include <sstream>

using namespace DirectX;

namespace {
void triangle(Part& part, const std::array<XMFLOAT3, 3>& positions)
{
    require(part.vertices.size() <= 999'997, "STL exceeds the triangle vertex budget.");
    for (const auto& p : positions) {
        for (auto v : {p.x, p.y, p.z})
            require(std::isfinite(v) && std::abs(v) <= 1e9f, "Invalid STL vertex position.");
    }
    const auto a = XMLoadFloat3(&positions[0]), b = XMLoadFloat3(&positions[1]), c = XMLoadFloat3(&positions[2]);
    XMFLOAT3 normal{};
    XMStoreFloat3(&normal, XMVector3Normalize(XMVector3Cross(b - a, c - a)));
    for (const auto& position : positions) {
        part.indices.push_back(std::uint32_t(part.vertices.size()));
        part.vertices.push_back({position, normal, {}});
    }
}

void asciiStl(Assets& assets, std::span<const std::uint8_t> bytes, Part& part)
{
    std::istringstream stream(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    stream.imbue(std::locale::classic());
    const auto token = [&] {
        std::string text;
        stream >> text;
        return text;
    };
    bool solid = false;
    while (stream) {
        const auto keyword = token();
        if (keyword.empty()) break;
        if (keyword == "solid" || keyword == "endsolid") {
            require(solid != (keyword == "solid"), "Invalid ASCII STL solid structure.");
            solid = keyword == "solid";
            stream.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
            continue;
        }
        require(solid && keyword == "facet" && token() == "normal", "Invalid ASCII STL facet.");
        float x, y, z;
        require(bool(stream >> x >> y >> z) && token() == "outer" && token() == "loop", "Invalid ASCII STL facet normal.");
        std::array<XMFLOAT3, 3> positions{};
        for (auto& vertex : positions)
            require(token() == "vertex" && bool(stream >> vertex.x >> vertex.y >> vertex.z), "Invalid ASCII STL vertex.");
        require(token() == "endloop" && token() == "endfacet", "Incomplete ASCII STL triangle.");
        triangle(part, positions);
        if ((part.vertices.size() % 3072) == 0) assets.cancel();
    }
    require(!solid, "ASCII STL is missing endsolid.");
}
}

Model readStl(Assets& assets)
{
    const auto bytes = assets.file(assets.source);
    Part part;
    part.node = 0;
    part.color = {.52f, .52f, .52f, 1};
    part.doubleSided = true;
    std::uint32_t count = 0;
    if (bytes.size() >= 84) std::memcpy(&count, bytes.data() + 80, sizeof(count));
    if (bytes.size() == 84 + uint64_t(count) * 50) {
        require(count <= 333'333, "Binary STL exceeds the triangle vertex budget.");
        part.vertices.reserve(size_t(count) * 3);
        part.indices.reserve(size_t(count) * 3);
        for (std::uint32_t i = 0; i < count; ++i) {
            if ((i % 1024) == 0) assets.cancel();
            std::array<XMFLOAT3, 3> positions{};
            std::memcpy(positions.data(), bytes.data() + 96 + size_t(i) * 50, 36);
            triangle(part, positions);
        }
    } else {
        asciiStl(assets, bytes, part);
    }
    require(!part.vertices.empty(), "STL contains no triangles.");
    Model model;
    model.nodes.push_back({-1, {}, {}});
    model.order.push_back(0);
    model.parts.push_back(std::move(part));
    frameModel(model);
    return model;
}
