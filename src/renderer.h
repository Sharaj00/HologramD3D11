#pragma once

#include <windows.h>
#include "model.h"
#include "blend.h"
#include "environment.h"
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <memory>
#include <string>
#include <thread>

// Value 1 was the separate Solid selector in v10.
enum class AsciiMode : unsigned { Standard = 0, Classic = 2 };
enum class Display : unsigned { Textured, Solid, Wireframe, Points, Ascii };
// Preserve the historical setting values after removing MSAA.
enum class Antialiasing : unsigned { Off = 0, Ssaa2 = 1, Cmaa2 = 2, Fxaa = 4, Taa = 5, Smaa = 6, Progressive = 7 };

struct Light {
    float intensity;
    unsigned rgb;
};

// FrameRate=0 is the public uncapped setting. Reserve a separate value for still frames.
inline constexpr unsigned MaxFps = 144, StillFps = MaxFps + 1;
inline constexpr unsigned MinGlyphHeight = 2, MaxGlyphHeight = 32;

struct GlyphStyle {
    bool pixelPerfect = false;
    unsigned font = 0;
};
inline constexpr unsigned GlyphFontCount = 4;

// PCI vendor, device, subsystem, revision and occurrence among identical cards.
// An all-zero preference keeps Windows' default adapter selection.
using GpuId = std::array<unsigned, 5>;
struct GpuOption {
    GpuId id;
    std::wstring name;
    bool operator==(const GpuOption&) const = default;
};
struct GpuState {
    std::vector<GpuOption> options;
    GpuId requested{};
    std::wstring active;
    bool fallback = false;
};

struct View {
    GpuId gpu{};
    unsigned width = 1;
    unsigned height = 1;
    unsigned fps = 60;
    bool visible = false;
    bool adaptive = false, orbiting = false;
    unsigned autoLength = 0;
    unsigned canvasWidth = 0, canvasHeight = 0;
    float projectionSpan = 0;
    int cropX = 0, cropY = 0;
    float glow = 1.f, bloomSpread = 1.f;
    unsigned bloomQuality = 1;
    unsigned glyphHeight = 7, classicHeight = 8;
    bool standardBackground = true, classicBackground = false;
    GlyphStyle standardStyle, classicStyle;
    const GlyphStyle& glyphStyle() const { return classic() ? classicStyle : standardStyle; }
    GlyphStyle& glyphStyle() { return classic() ? classicStyle : standardStyle; }
    unsigned glyphUnit() const { return glyphStyle().pixelPerfect ? (classic() ? 8u : 7u) : 1u; }
    unsigned glyphStop() const {
        const unsigned requestedHeight = classic() ? classicHeight : glyphHeight;
        const auto unit = glyphUnit();
        const auto stop = (requestedHeight + unit/2) / unit;
        return stop < 1 ? 1 : stop > MaxGlyphHeight/unit ? MaxGlyphHeight/unit : stop;
    }
    unsigned glyphPixels() const { return glyphStop() * glyphUnit(); }
    bool glyphBackground() const { return classic() ? classicBackground : standardBackground; }
    AsciiMode asciiMode = AsciiMode::Standard;
    bool classic() const { return display == Display::Ascii && asciiMode == AsciiMode::Classic; }
    Display source() const {
        if (display != Display::Ascii) return display;
        return vertexColor ? Display::Solid : Display::Textured;
    }
    bool play = true;
    bool probe = true;
    bool unlit = false;
    float spin = 0;
    float yaw = 0;
    float pitch = 0;
    float zoom = 1;
    float fov = 37.24226f;
    float orientX = 0, orientY = 0, orientZ = 0;
    float speed = 1;
    bool orthographic = false, damping = false, rest = false;
    bool pbr = false, followCamera = false, nearest = false;
    Antialiasing antialiasing = Antialiasing::Off;
    bool onDemand = true, vertexColor = true, gloss = false;
    unsigned faceMode = 0;
    float smoothness = .5f;
    std::array<bool, 3> lightEnabled{true, true, true};
    Display display = Display::Textured;
    float exposure = 0, environmentIntensity = 1, renderScale = 1, edgeSize = 1.5f, pointSize = 3;
    unsigned displayColor = 0xa2c8e8;
    std::array<Light, 3> lights{{{3.0f, 0xfff0da}, {1.0f, 0xc3dbff}, {2.0f, 0xffffff}}};

};

inline constexpr UINT CropNotice = WM_APP + 12;
inline constexpr UINT RenderNotice = WM_APP + 2;

struct FrameStats {
    unsigned long long presented;
    std::array<unsigned, 2> resolution;
};

struct Selection {
    std::filesystem::path path;
    std::vector<std::wstring> clips;
    std::uint64_t id = 0;
    int clip = -1;
    DirectX::XMFLOAT3 halfExtent{};
};

struct CoverageMask {
    unsigned width, height, activeWidth, activeHeight;
    std::vector<std::uint8_t> alpha;
};

class RenderWorker {
public:
    RenderWorker(HWND window, std::filesystem::path diagnostics, std::filesystem::path blender);
    ~RenderWorker();
    void setView(const View& view);
    void requestModel(std::filesystem::path path, std::wstring clip);
    void stop();
    std::wstring status();
    Selection selection();
    GpuState gpuState();
    bool selectClip(const std::wstring& clip);
    void requestEnvironment(std::wstring source);
    std::wstring environment();
    FrameStats frameStats() const { return {presented_.load(), resolution_.load()}; }
    void armPicking(bool armed);
    std::shared_ptr<const CoverageMask> coverage() const { return coverage_.load(std::memory_order_acquire); }

private:
    std::atomic_ullong presented_ = 0;
    std::atomic<std::array<unsigned, 2>> resolution_{};
    std::atomic_bool picking_ = false, pickNow_ = false;
    std::atomic<std::shared_ptr<const CoverageMask>> coverage_;
    void run(HWND window, const std::filesystem::path& diagnostics);
    void load();
    void waitForRequest(std::unique_lock<std::mutex>& lock);
    struct Request {
        std::uint64_t id;
        std::filesystem::path path;
        std::wstring clip;
    };
    struct Completion {
        std::uint64_t id;
        std::unique_ptr<Model> model;
        std::filesystem::path path;
        std::vector<std::wstring> clips;
        int clip = -1;
        std::string error;
        double milliseconds;
        std::optional<BlendStamp> stamp;
    };

    struct EnvironmentJob {
        std::uint64_t id;
        std::wstring name;
        std::unique_ptr<Environment> data;
        std::wstring error;
    };

    std::mutex mutex_;
    std::condition_variable loadChanged_;
    std::unique_ptr<void, decltype(&CloseHandle)> wake_{CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle};
    const std::filesystem::path blender_;
    struct Watch {
        std::filesystem::path path;
        BlendStamp attempted;
    };
    std::optional<Watch> watch_;
    std::uint64_t settled_ = 0;
    void finishRequest(const Completion& result, bool installed);
    std::optional<Request> request_;
    std::optional<Completion> completion_;
    std::optional<EnvironmentJob> environmentRequest_, environmentCompletion_;
    std::atomic_uint64_t latestEnvironment_ = 0;
    std::wstring activeEnvironment_ = L"None", environmentStatus_;
    std::atomic_uint64_t latest_ = 0;
    HWND window_;
    Selection active_;
    GpuState gpu_;
    View view_;
    std::wstring status_ = L"Starting";
    unsigned long long revision_ = 0;
    bool stopping_ = false;
    std::thread thread_, loader_;
};
