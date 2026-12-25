#include "assets.h"

#include <windows.h>
#include <wincrypt.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <charconv>
#include <memory>
#include <numeric>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

struct OpenedAsset {
    std::unique_ptr<void, MappedAsset::Close> handle;
    size_t size;
};

void MappedAsset::Close::operator()(void* file) const
{
    CloseHandle(file);
}

void MappedAsset::Unmap::operator()(const std::uint8_t* data) const
{
    UnmapViewOfFile(data);
}

namespace {
bool localDrive(const fs::path& p)
{
    if (!p.is_absolute() || p.root_name().native().size() != 2) return false;
    const auto type = GetDriveTypeW(p.root_path().c_str());
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM || type == DRIVE_RAMDISK;
}

bool inside(const fs::path& path, const fs::path& root)
{
    auto a = path.begin(), b = root.begin();
    for (; b != root.end(); ++a, ++b) {
        if (a == path.end() || *a != *b) return false;
    }
    return true;
}

std::string uriPath(std::string_view uri)
{
    require(uri.find_first_of("?#") == std::string_view::npos, "Asset URI fragments and queries are unsupported.");
    std::string decoded;
    decoded.reserve(uri.size());
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%') {
            require(i + 2 < uri.size(), "Invalid asset URI escape.");
            unsigned ch = 0;
            const auto [end, error] = std::from_chars(uri.data() + i + 1, uri.data() + i + 3, ch, 16);
            require(error == std::errc{} && end == uri.data() + i + 3, "Invalid asset URI escape.");
            decoded.push_back(char(ch));
            i += 2;
        } else {
            decoded.push_back(uri[i]);
        }
    }
    return decoded;
}

fs::path finalPath(HANDLE file)
{
    std::wstring name(32768, L'\0');
    const DWORD length = GetFinalPathNameByHandleW(file, name.data(), DWORD(name.size()), FILE_NAME_NORMALIZED);
    require(length > 4 && length < name.size(), "Cannot verify the input file's resolved location.");
    name.resize(length);
    require(name.starts_with(L"\\\\?\\"), "Invalid resolved Windows path.");
    return fs::path(name.substr(4)).lexically_normal();
}

size_t imageBytes(unsigned width, unsigned height)
{
    return size_t(width) * height * 4;
}

void halve(unsigned& width, unsigned& height)
{
    width = std::max(width / 2, 1u);
    height = std::max(height / 2, 1u);
}

void halveImage(Image& image)
{
    Image smaller{image.width, image.height, {}};
    halve(smaller.width, smaller.height);
    smaller.rgba.resize(imageBytes(smaller.width, smaller.height));
    for (unsigned y = 0; y < smaller.height; ++y) {
        const auto top = y * image.height / smaller.height, bottom = (y + 1) * image.height / smaller.height;
        for (unsigned x = 0; x < smaller.width; ++x) {
            const auto left = x * image.width / smaller.width, right = (x + 1) * image.width / smaller.width;
            unsigned rgba[4]{};
            for (auto v = top; v < bottom; ++v) for (auto u = left; u < right; ++u) {
                const auto* pixel = &image.rgba[(size_t(v) * image.width + u) * 4];
                for (unsigned c = 0; c < 4; ++c) rgba[c] += pixel[c];
            }
            const auto count = (right - left) * (bottom - top);
            for (unsigned c = 0; c < 4; ++c)
                smaller.rgba[(size_t(y) * smaller.width + x) * 4 + c] = std::uint8_t((rgba[c] + count / 2) / count);
        }
    }
    image = std::move(smaller);
}
}

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

std::wstring wide(std::string_view text)
{
    if (text.empty()) return {};
    require(text.size() <= INT_MAX, "Text exceeds the importer limit.");
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0);
    require(size > 0, "Invalid UTF-8 asset path or name.");
    std::wstring result(size_t(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), result.data(), size);
    return result;
}

std::string utf8(std::wstring_view text)
{
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), int(text.size()),
        nullptr, 0, nullptr, nullptr);
    require(size > 0, "Invalid UTF-16 asset path or name.");
    std::string result(size_t(size), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), int(text.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring lowerExtension(const fs::path& path)
{
    auto extension = path.extension().wstring();
    for (auto& ch : extension) if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
    return extension;
}

Assets::Assets(const fs::path& input, const std::atomic_uint64_t& latest, std::uint64_t request)
    : source(input.lexically_normal()), root(source.parent_path()), latest_(latest), request_(request)
{
    require(localDrive(source) && !root.empty(), "Choose a model on a local drive.");
}

void Assets::cancel() const
{
    if (latest_.load(std::memory_order_relaxed) != request_) throw SupersededLoad{};
}

void Assets::account(size_t bytes)
{
    require(bytes <= MaxDependencyBytes && bytes <= inputBudget_, "Referenced assets exceed the input byte budget.");
    inputBudget_ -= bytes;
}

fs::path Assets::relative(const fs::path& directory, const fs::path& name) const
{
    require(!name.empty() && !name.has_root_path(), "External assets must use relative paths within the model folder.");
    for (auto c : name.native())
        require(c >= 32 && c != L':' && c != L'*' && c != L'?', "Invalid external asset path.");
    auto path = (directory / name).lexically_normal();
    require(inside(path, root), "External asset path escapes the model folder.");
    return path;
}

OpenedAsset Assets::open(const fs::path& path, size_t limit)
{
    cancel();
    require(++fileCount_ <= 512 && inside(path, root), "External asset exceeds the local path or file-count budget.");
    auto component = path.root_path();
    for (const auto& segment : path.relative_path()) {
        require(segment != L".." && segment != L"." && !segment.empty(), "Invalid input path component.");
        component /= segment;
        const DWORD attributes = GetFileAttributesW(component.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
            throw std::runtime_error("Missing or unreadable local asset: " + utf8(path.filename().native()));
        require(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT), "Reparse points are excluded from local asset imports.");
    }
    const HANDLE raw = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot open local asset: " + utf8(path.filename().native()));
    std::unique_ptr<void, MappedAsset::Close> handle(raw);
    const auto final = finalPath(raw);
    bool inRoot = inside(final, root);
    if (!inRoot && localDrive(final)) {
        auto actualRoot = final.parent_path();
        const auto depth = std::distance(root.begin(), root.end());
        while (std::distance(actualRoot.begin(), actualRoot.end()) > depth && actualRoot.has_relative_path())
            actualRoot = actualRoot.parent_path();
        std::error_code error;
        inRoot = fs::equivalent(actualRoot, root, error);
    }
    require(localDrive(final) && inRoot, "Resolved input file escapes the model folder.");
    LARGE_INTEGER size{};
    require(GetFileSizeEx(raw, &size) && size.QuadPart > 0, "Input files must be nonempty.");
    require(static_cast<unsigned long long>(size.QuadPart) <= limit,
        limit == MaxModelFileBytes ? "Model file exceeds 384 MiB." : "Input file exceeds 64 MiB.");
    const auto bytes = size_t(size.QuadPart);
    require(bytes <= inputBudget_, "Referenced assets exceed the input byte budget.");
    inputBudget_ -= bytes;
    return {std::move(handle), bytes};
}

MappedAsset Assets::mapSource()
{
    auto input = open(source, MaxModelFileBytes);
    const std::unique_ptr<void, decltype(&CloseHandle)> mapping(
        CreateFileMappingW(input.handle.get(), nullptr, PAGE_READONLY, 0, 0, nullptr), CloseHandle);
    require(bool(mapping), "Could not map the model file.");
    MappedAsset result{std::move(input.handle), std::unique_ptr<const std::uint8_t, MappedAsset::Unmap>(
        static_cast<const std::uint8_t*>(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, input.size))), input.size};
    require(bool(result.data), "Could not open a mapped view of the model file.");
    return result;
}

std::vector<std::uint8_t> Assets::file(const fs::path& path)
{
    const auto input = open(path, MaxDependencyBytes);
    std::vector<std::uint8_t> data(input.size);
    for (size_t offset = 0; offset < data.size();) {
        cancel();
        const auto count = DWORD(std::min<size_t>(MiB, data.size() - offset));
        DWORD completed = 0;
        require(ReadFile(input.handle.get(), data.data() + offset, count, &completed, nullptr) && completed == count,
            "Could not read the complete input file.");
        offset += completed;
    }
    return data;
}

std::vector<std::uint8_t> Assets::uri(std::string_view value, bool image)
{
    cancel();
    if (!value.starts_with("data:"))
        return file(relative(root, wide(uriPath(value))));
    const auto comma = value.find(',');
    const auto header = value.substr(0, comma);
    const bool type = image ? (header == "data:image/png;base64" || header == "data:image/jpeg;base64") :
        (header == "data:application/octet-stream;base64" || header == "data:application/gltf-buffer;base64");
    require(comma != std::string_view::npos && type, "Unsupported data URI media type or encoding.");
    const auto base64 = value.substr(comma + 1);
    require(!base64.empty() && base64.size() <= 64 * MiB, "Data URI exceeds its byte budget.");
    const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT;
    DWORD size = 0;
    require(CryptStringToBinaryA(base64.data(), DWORD(base64.size()), flags, nullptr, &size, nullptr, nullptr) &&
        size > 0, "Invalid base64 data URI.");
    account(size);
    std::vector<std::uint8_t> bytes(size);
    require(CryptStringToBinaryA(base64.data(), DWORD(base64.size()), flags, bytes.data(), &size, nullptr, nullptr),
        "Invalid base64 data URI.");
    cancel();
    return bytes;
}

Image Assets::image(std::span<const std::uint8_t> bytes, Model* model)
{
    cancel();
    require(!bytes.empty() && bytes.size() <= 64 * MiB, "Invalid embedded image byte length.");
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))), "Windows Imaging Component is unavailable.");
    require(SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), DWORD(bytes.size()))) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                WICDecodeMetadataCacheOnDemand, &decoder)), "Cannot decode a PNG or JPEG asset.");
    GUID type{};
    require(SUCCEEDED(decoder->GetContainerFormat(&type)) &&
            (IsEqualGUID(type, GUID_ContainerFormatPng) || IsEqualGUID(type, GUID_ContainerFormatJpeg)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)), "The image must be PNG or JPEG.");
    UINT width = 0, height = 0;
    const UINT maxSourceEdge = model ? 8192 : 4096;
    require(SUCCEEDED(frame->GetSize(&width, &height)) && width && height &&
            width <= maxSourceEdge && height <= maxSourceEdge, "Texture exceeds the source dimension limit.");
    Image result{width, height, {}};
    while (result.width > 4096 || result.height > 4096) halve(result.width, result.height);
    if (model) {
        constexpr size_t budget = 96 * MiB;
        auto& images = model->images;
        auto used = std::accumulate(images.begin(), images.end(), size_t{0},
            [](size_t sum, const Image& item) { return sum + item.rgba.size(); });
        while (used + imageBytes(result.width, result.height) > budget) {
            cancel();
            const auto largest = std::max_element(images.begin(), images.end(),
                [](const Image& a, const Image& b) { return a.rgba.size() < b.rgba.size(); });
            if (largest == images.end() || largest->rgba.size() <= imageBytes(result.width, result.height)) {
                require(result.width > 1 || result.height > 1, "Textures exceed the decoded image budget.");
                halve(result.width, result.height);
            } else {
                used -= largest->rgba.size();
                halveImage(*largest);
                used += largest->rgba.size();
            }
        }
    }
    require(SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
            SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)),
        "Cannot convert the image to RGBA.");
    result.rgba.resize(imageBytes(result.width, result.height));
    if (width == result.width && height == result.height) {
        require(SUCCEEDED(converter->CopyPixels(nullptr, width * 4, UINT(result.rgba.size()), result.rgba.data())),
            "Cannot read the decoded RGBA image.");
    } else {
        // WIC's scaler may return BGRA and premultiply channels internally.
        // Average straight RGBA channels independently, including colors at alpha zero.
        constexpr unsigned BandRows = 64;
        std::vector<std::uint8_t> band(imageBytes(width, std::min(height, BandRows)));
        std::vector<std::array<std::uint64_t, 4>> sums(result.width);
        unsigned targetY = 0;
        for (unsigned top = 0; top < height; top += BandRows) {
            cancel();
            const auto rows = std::min(BandRows, height - top);
            WICRect rect{0, INT(top), INT(width), INT(rows)};
            require(SUCCEEDED(converter->CopyPixels(&rect, width * 4, UINT(imageBytes(width, rows)), band.data())),
                "Cannot read the decoded RGBA image rows.");
            for (unsigned row = 0; row < rows; ++row) {
                const auto* sourceRow = band.data() + size_t(row) * width * 4;
                for (unsigned x = 0; x < result.width; ++x) {
                    const auto left = x * width / result.width;
                    const auto right = (x + 1) * width / result.width;
                    auto& sum = sums[x];
                    for (auto u = left; u < right; ++u)
                        for (unsigned c = 0; c < 4; ++c) sum[c] += sourceRow[size_t(u) * 4 + c];
                }
                const auto bottom = (targetY + 1) * height / result.height;
                if (top + row + 1 != bottom) continue;
                const auto rowsInPixel = bottom - targetY * height / result.height;
                for (unsigned x = 0; x < result.width; ++x) {
                    const auto columns = (x + 1) * width / result.width - x * width / result.width;
                    const auto count = std::uint64_t(rowsInPixel) * columns;
                    auto* pixel = result.rgba.data() + (size_t(targetY) * result.width + x) * 4;
                    for (unsigned c = 0; c < 4; ++c)
                        pixel[c] = std::uint8_t((sums[x][c] + count / 2) / count);
                    sums[x] = {};
                }
                ++targetY;
            }
        }
    }
    cancel();
    return result;
}
