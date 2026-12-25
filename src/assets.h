#pragma once

#include "model.h"
#include <memory>
#include <span>
#include <string_view>

namespace fs = std::filesystem;
constexpr size_t MiB = 1024 * 1024;
constexpr size_t MaxModelFileBytes = 384 * MiB;
constexpr size_t MaxDependencyBytes = 64 * MiB;

struct MappedAsset {
    struct Close {
        void operator()(void* file) const;
    };
    struct Unmap {
        void operator()(const std::uint8_t* data) const;
    };
    std::unique_ptr<void, Close> file;
    std::unique_ptr<const std::uint8_t, Unmap> data;
    size_t size;
};

struct OpenedAsset;

void require(bool condition, const char* message);
std::wstring wide(std::string_view text);
std::string utf8(std::wstring_view text);
std::wstring lowerExtension(const fs::path& path);

class Assets {
public:
    Assets(const fs::path& source, const std::atomic_uint64_t& latest, std::uint64_t request);
    void cancel() const;
    fs::path relative(const fs::path& directory, const fs::path& name) const;
    MappedAsset mapSource();
    std::vector<std::uint8_t> file(const fs::path& path);
    std::vector<std::uint8_t> uri(std::string_view value, bool image);
    Image image(std::span<const std::uint8_t> bytes, Model* model = nullptr);
    void account(size_t bytes);
    const fs::path source, root;

private:
    OpenedAsset open(const fs::path& path, size_t limit);
    const std::atomic_uint64_t& latest_;
    std::uint64_t request_;
    size_t inputBudget_ = 512 * MiB;
    size_t fileCount_ = 0;
};

void frameModel(Model& model);
Model readStl(Assets& assets);
Model readUfbx(Assets& assets, bool fbx);
