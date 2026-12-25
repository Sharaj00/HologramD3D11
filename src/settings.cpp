#include "settings.h"
#include "assets.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {
constexpr unsigned Version = 13;

unsigned settingsVersion(const std::wstring& header)
{
    for (unsigned i = 1; i <= Version; ++i)
        if (header == L"HologramD3D11 " + std::to_wstring(i)) return i;
    return 0;
}
constexpr wchar_t Bom = 0xfeff;
constexpr size_t MaxCatalogFiles = 10000;
constexpr size_t MaxCatalogEntries = 2000;

float limit(float value, float low, float high, float fallback)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

std::wstring fields(const Settings& s, bool modern = true)
{
    const auto& v = s.view;
    std::wostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9)
        << s.width << L' ' << s.height << L' ' << s.interactive << L' ' << v.fps << L'\n'
        << v.probe << L' ' << v.unlit << L' ' << v.play << L' ' << v.rest << L' ' << v.speed
        << L' ' << v.spin << L'\n'
        << v.zoom << L' ' << v.fov << L' ' << v.orthographic << L' ' << v.damping << L' '
        << v.yaw << L' ' << v.pitch << L' ' << v.orientX << L' ' << v.orientY << L' ' << v.orientZ << L'\n'
        << std::quoted(s.model.native()) << L'\n' << std::quoted(s.folder.native()) << L'\n'
        << std::quoted(s.clip) << L'\n';
    if (modern) {
        out << v.pbr << L' ' << v.followCamera << L' ' << unsigned(v.antialiasing) << L' ' << v.nearest << L' '
            << unsigned(v.display) << L' ' << v.exposure << L' ' << v.environmentIntensity
            << L' ' << v.renderScale << L' ' << v.edgeSize << L' ' << v.pointSize << L' ' << v.displayColor;
        for (const auto& light : v.lights) out << L' ' << light.intensity << L' ' << light.rgb;
        out << L'\n' << std::quoted(s.environment) << L'\n' << s.largeText << L'\n'
            << s.placementX << L' ' << s.placementY << L' ' << s.accent << L' ' << s.panelOpacity << L' '
            << s.russian << L' ' << v.onDemand << L' ' << v.vertexColor << L' ' << v.faceMode << L' '
            << v.gloss << L' ' << v.smoothness;
        for (const bool enabled : v.lightEnabled) out << L' ' << enabled;
        out << L'\n' << s.windowSize << L' ' << s.autoSize << L' ' << s.panelScale << L' ' << v.adaptive << L' ' << v.glow << L'\n';
        out << v.glyphHeight << L' ' << v.classicHeight << L' ' << unsigned(v.asciiMode)
            << L' ' << v.bloomSpread << L' ' << v.bloomQuality
            << L' ' << v.standardBackground << L' ' << v.classicBackground << L'\n'
            << v.standardStyle.pixelPerfect << L' ' << v.standardStyle.font << L' '
            << v.classicStyle.pixelPerfect << L' ' << v.classicStyle.font << L'\n';
        for (size_t i = 0; i < v.gpu.size(); ++i) out << (i ? L" " : L"") << v.gpu[i];
        out << L'\n';
    }
    return out.str();
}

StorageResult readSettings(const fs::path& path, const std::wstring& key)
{
    StorageResult result;
    result.loaded = true;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        std::error_code ec;
        result.missing = !fs::exists(path, ec) && !ec;
        return result;
    }
    const auto length = file.tellg();
    if (length > 2 && length < 128 * 1024 && length % sizeof(wchar_t) == 0) {
        std::wstring contents(static_cast<size_t>(length) / sizeof(wchar_t), L'\0');
        file.seekg(0);
        if (file.read(reinterpret_cast<char*>(contents.data()), length) && contents[0] == Bom) {
            std::wistringstream in(contents.substr(1));
            in.imbue(std::locale::classic());
            std::wstring header, seed, model, folder;
            const auto version = std::getline(in, header) ? settingsVersion(header) : 0;
            if (version && std::getline(in, seed)) {
                if (seed != key) {
                    result.storageStatus = L"INI settings applied";
                    return result;
                }
                Settings s;
                auto& v = s.view;
                if (in >> s.width >> s.height >> s.interactive >> v.fps
                    >> v.probe >> v.unlit >> v.play >> v.rest >> v.speed >> v.spin
                    >> v.zoom >> v.fov >> v.orthographic >> v.damping
                    >> v.yaw >> v.pitch >> v.orientX >> v.orientY >> v.orientZ
                    >> std::quoted(model) >> std::quoted(folder) >> std::quoted(s.clip)) {
                    if (version >= 2) {
                        unsigned display = 0, aa = 0;
                        in >> v.pbr >> v.followCamera >> aa >> v.nearest >> display
                            >> v.exposure >> v.environmentIntensity >> v.renderScale >> v.edgeSize
                            >> v.pointSize >> v.displayColor;
                        v.display = Display(display);
                        v.antialiasing = Antialiasing(aa);
                        for (auto& light : v.lights) in >> light.intensity >> light.rgb;
                    }
                    if (version >= 3)
                        in >> std::quoted(s.environment);
                    if (version >= 4) in >> s.largeText;
                    if (version >= 5) {
                        in >> s.placementX >> s.placementY >> s.accent >> s.panelOpacity >> s.russian >>
                            v.onDemand >> v.vertexColor >> v.faceMode >> v.gloss >> v.smoothness;
                        for (auto& enabled : v.lightEnabled) in >> enabled;
                    }
                    if (version >= 7) {
                        in >> s.windowSize >> s.autoSize >> s.panelScale;
                        if (version >= 8) in >> v.adaptive >> v.glow;
                        if (version >= 10) {
                            unsigned mode = 0;
                            in >> v.glyphHeight;
                            if (version < 12) {
                                float unusedDensity;
                                in >> unusedDensity;
                            }
                            in >> v.classicHeight >> mode >> v.bloomSpread >> v.bloomQuality;
                            if (version >= 11) in >> v.standardBackground >> v.classicBackground;
                            if (version >= 12) {
                                in >> v.standardStyle.pixelPerfect >> v.standardStyle.font
                                   >> v.classicStyle.pixelPerfect >> v.classicStyle.font;
                                if (v.standardStyle.font >= GlyphFontCount || v.classicStyle.font >= GlyphFontCount)
                                    in.setstate(std::ios::failbit);
                            }
                            v.asciiMode = mode == unsigned(AsciiMode::Classic) ? AsciiMode::Classic : AsciiMode::Standard;
                            if (mode == 1 && v.display == Display::Ascii) v.vertexColor = true;
                        } else if (version == 9) {
                            float unusedDensity, unusedSpeed;
                            bool solid = false;
                            in >> v.glyphHeight >> unusedDensity >> unusedSpeed >> solid >> v.bloomSpread >> v.bloomQuality;
                            if (solid && v.display == Display::Ascii) v.vertexColor = true;
                        }
                    }
                    else {
                        s.windowSize = std::max(s.width, s.height);
                        v.zoom = 1;
                        s.interactive = true;
                    }
                    if (version >= 13) {
                        for (auto& part : v.gpu) in >> part;
                    }
                    try {
                        if (s.environment != L"None" && s.environment != L"Studio")
                            s.environment = localPath({}, s.environment).wstring();
                        require(!in.fail() && (in >> std::ws).eof(), "Invalid settings payload.");
                        s.model = localPath({}, model);
                        s.folder = localPath({}, folder);
                        validate(s);
                        result.settings = std::move(s);
                        return result;
                    } catch (const std::exception&) {
                    }
                }
            }
        }
    }
    result.storageStatus = L"Settings file is invalid. INI defaults are in use.";
    return result;
}

bool writeSettings(const fs::path& path, const std::wstring& key, const Settings& settings)
{
    auto temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetCurrentThreadId()) + L".tmp";
    const auto data = Bom + std::wstring(L"HologramD3D11 ") + std::to_wstring(Version) + L'\n' + key + L'\n' + fields(settings);
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), data.size() * sizeof(wchar_t));
    out.close();
    if (out && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary.c_str());
    return false;
}

std::vector<fs::path> scanFolder(const fs::path& folder)
{
    std::vector<fs::path> entries;
    size_t visited = 0;
    for (fs::directory_iterator dir(folder); dir != fs::directory_iterator(); ++dir) {
        if (++visited > MaxCatalogFiles || entries.size() >= MaxCatalogEntries)
            throw std::runtime_error("Folder catalog limit reached.");
        std::error_code error;
        if (modelExtension(dir->path()) && dir->is_regular_file(error)) entries.push_back(dir->path());
    }
    std::sort(entries.begin(), entries.end(), [](const fs::path& a, const fs::path& b) {
        const auto insensitive = CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
        return insensitive == CSTR_EQUAL ? a.native() < b.native() : insensitive == CSTR_LESS_THAN;
    });
    return entries;
}
}

void validate(Settings& s)
{
    auto& v = s.view;
    s.width = std::clamp(s.width, 32u, 2048u);
    s.height = std::clamp(s.height, 32u, 2048u);
    s.windowSize = std::clamp(s.windowSize, 64u, 2048u);
    s.panelScale = std::clamp(s.panelScale, 60u, 150u);
    if (v.fps != StillFps) v.fps = std::min(v.fps, MaxFps);
    s.placementX = std::clamp(s.placementX, -32768, 32768);
    s.placementY = std::clamp(s.placementY, -32768, 32768);
    s.accent &= 0xffffff;
    s.panelOpacity = std::clamp(s.panelOpacity, 30u, 100u);
    v.faceMode = std::min(v.faceMode, 2u);
    v.smoothness = limit(v.smoothness, 0, 1, .5f);
    v.zoom = limit(v.zoom, .25f, 4.f, 1.f);
    v.fov = limit(v.fov, 10, 100, 37.24226f);
    v.speed = limit(v.speed, .1f, 4, 1);
    v.spin = limit(v.spin, -4 * DirectX::XM_PI, 4 * DirectX::XM_PI, 0);
    v.pitch = limit(v.pitch, -1.5f, 1.5f, 0);
    for (float* angle : {&v.orientX, &v.orientY, &v.orientZ})
        *angle = std::remainder(limit(*angle, -3600, 3600, 0), 360.f);
    v.exposure = limit(v.exposure, -8, 8, 0);
    v.environmentIntensity = limit(v.environmentIntensity, 0, 3, 1);
    v.glow = limit(v.glow, 0, 3, 1);
    v.bloomSpread = limit(v.bloomSpread, .25f, 3, 1);
    v.bloomQuality = std::min(v.bloomQuality, 2u);
    v.glyphHeight = std::clamp(v.glyphHeight, MinGlyphHeight, MaxGlyphHeight);
    v.classicHeight = std::clamp(v.classicHeight, MinGlyphHeight, MaxGlyphHeight);
    v.renderScale = limit(v.renderScale, .25f, 3.f, 1);
    v.edgeSize = limit(v.edgeSize, .5f, 12, 1.5f);
    v.pointSize = limit(v.pointSize, 1, 24, 3);
    v.display = Display(std::min(unsigned(v.display), unsigned(Display::Ascii)));
    if (unsigned(v.antialiasing) == 3) v.antialiasing = Antialiasing::Fxaa;
    if (v.antialiasing > Antialiasing::Progressive) v.antialiasing = Antialiasing::Off;
    v.displayColor &= 0xffffff;
    for (auto& light : v.lights) {
        light.intensity = limit(light.intensity, 0, 3, 0);
        light.rgb &= 0xffffff;
    }
    v.yaw = std::remainder(limit(v.yaw, -10000, 10000, 0), DirectX::XM_2PI);
}

fs::path localPath(const fs::path& base, const fs::path& input)
{
    if (input.empty()) return {};
    auto result = (base / input).lexically_normal();
    const auto& name = result.native();
    if (!result.is_absolute() || result.root_name().native().size() != 2 || name[1] != L':' ||
        name.find_first_of(L":", 2) != std::wstring::npos ||
        std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; }))
        throw std::runtime_error("Choose a local absolute Windows path, or a path relative to the skin.");
    const auto type = GetDriveTypeW(result.root_path().c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_CDROM && type != DRIVE_RAMDISK)
        throw std::runtime_error("Mapped and network paths are unavailable.");
    return result;
}

bool modelExtension(const fs::path& path)
{
    const auto ext = lowerExtension(path);
    return ext == L".glb" || ext == L".gltf" || ext == L".obj" || ext == L".stl" ||
        ext == L".fbx" || ext == L".vrm" || ext == L".blend";
}

std::wstring settingsKey(const Settings& seed)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const wchar_t unit : fields(seed, false)) hash = (hash ^ unit) * 1099511628211ull;
    return std::to_wstring(hash);
}

SkinStorage::SkinStorage(HWND owner, fs::path path, std::wstring key)
    : owner_(owner), path_(std::move(path)), key_(std::move(key)), thread_([this] { run(); })
{
}

SkinStorage::~SkinStorage()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        scan_.reset();
    }
    changed_.notify_one();
    thread_.join();
}

void SkinStorage::scan(fs::path folder)
{
    std::lock_guard lock(mutex_);
    ++scanRevision_;
    scan_ = std::move(folder);
    result_.catalog.reset();
    result_.catalogStatus.clear();
    changed_.notify_one();
}

void SkinStorage::save(Settings settings)
{
    std::lock_guard lock(mutex_);
    save_ = std::move(settings);
    deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(350);
    changed_.notify_one();
}

StorageResult SkinStorage::take()
{
    std::lock_guard lock(mutex_);
    return std::exchange(result_, {});
}

void SkinStorage::run()
{
    auto initial = readSettings(path_, key_);
    std::unique_lock lock(mutex_);
    result_ = std::move(initial);
    PostMessageW(owner_, StorageNotice, 0, 0);
    while (true) {
        if (save_ && (stopping_ || std::chrono::steady_clock::now() >= deadline_)) {
            auto settings = std::move(*save_);
            save_.reset();
            lock.unlock();
            bool written = false;
            try { written = writeSettings(path_, key_, settings); }
            catch (const std::exception&) {}
            lock.lock();
            if (!written && !stopping_) {
                result_.storageStatus = L"Could not save settings. Check the skin folder permissions.";
                PostMessageW(owner_, StorageNotice, 0, 0);
            }
        } else if (stopping_) {
            return;
        } else if (scan_) {
            auto folder = std::move(*scan_);
            const auto revision = scanRevision_;
            scan_.reset();
            lock.unlock();
            std::vector<fs::path> entries;
            std::wstring status;
            try {
                entries = scanFolder(folder);
                status = std::to_wstring(entries.size()) + L" models";
            } catch (const std::exception&) {
                status = L"Cannot list folder or the catalog exceeds its limit.";
            }
            lock.lock();
            if (revision == scanRevision_ && !stopping_) {
                result_.catalog = std::move(entries);
                result_.catalogStatus = std::move(status);
                PostMessageW(owner_, StorageNotice, 0, 0);
            }
        } else if (save_) {
            changed_.wait_until(lock, deadline_);
        } else {
            changed_.wait(lock);
        }
    }
}
