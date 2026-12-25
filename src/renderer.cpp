#include "renderer.h"
#include "assets.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dcomp.h>
#include <dxgi1_3.h>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <wrl/client.h>
#include "vsMain.h"
#include "psMain.h"
#include "psTransparent.h"
#include "psResolveTransparency.h"
#include "gsWire.h"
#include "gsPoint.h"
#include "vsCompose.h"
#include "psCompose.h"
#include "psArea.h"
#include "psAreaLinear.h"
#include "psFxaa.h"
#include "psTaa.h"
#include "psAccumulate.h"
#include "psBloom.h"
#include "psAscii.h"
#include "psClassic.h"
#include "psCells.h"
#include "psSmaaEdge.h"
#include "psSmaaWeight.h"
#include "psSmaaBlend.h"
#include "AreaTex.h"
#include "SearchTex.h"
#include "meshoptimizer.h"
#include "psMask.h"
#include "psMaskFxaa.h"
#include "EdgesColor2x2CS.h"
#include "ComputeDispatchArgsCS.h"
#include "ProcessCandidatesCS.h"
#include "DeferredColorApply2x2CS.h"

using Microsoft::WRL::ComPtr;
using namespace DirectX;
using Clock = std::chrono::steady_clock;

namespace {
struct GraphicsError {
    const char* operation;
    HRESULT code;
};
void check(HRESULT hr, const char* operation)
{
    if (FAILED(hr)) throw GraphicsError{operation, hr};
}

struct Constants {
    XMFLOAT4X4 projection, world, normal;
    XMFLOAT4 color, material, factors, emission, toonShade, toonOutline, toonLighting;
    XMUINT4 mapUv, extra;
    XMFLOAT4 uvU[MapCount], uvV[MapCount];
};

struct SceneConstants {
    XMFLOAT4 eye;
    XMFLOAT4 directions[3], lights[3];
    XMFLOAT4 displayColor, raster, effects, output;
    XMUINT4 glyphOptions;
};

float linear(float color)
{
    return color <= .04045f ? color / 12.92f : std::pow((color + .055f) / 1.055f, 2.4f);
}

XMFLOAT4 rgb(unsigned value, float multiplier = 1)
{
    return {linear(float(value >> 16 & 255) / 255) * multiplier,
        linear(float(value >> 8 & 255) / 255) * multiplier,
        linear(float(value & 255) / 255) * multiplier, 1};
}

struct Mesh {
    ComPtr<ID3D11Buffer> vertices, indices, lod;
    std::array<ComPtr<ID3D11ShaderResourceView>, MapCount> textures;
    std::array<std::array<ComPtr<ID3D11SamplerState>, MapCount>, 2> samplers;
    std::array<unsigned, MapCount> uv{};
    std::array<XMFLOAT4, MapCount> uvU{}, uvV{};
    UINT count = 0, vertexCount = 0, lodCount = 0;
    XMFLOAT4 color{1, 1, 1, 1}, factors{0, .65f, 1, 1};
    XMFLOAT3 emission{};
    int node = -1, skin = -1;
    Alpha alpha = Alpha::Opaque;
    float cutoff = .5f;
    bool unlit = false, doubleSided = true, baseAlpha = true;
    std::optional<Toon> toon;
};

struct GpuEnvironment {
    ComPtr<ID3D11ShaderResourceView> irradiance, radiance;
};

constexpr auto SceneFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr auto DepthFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;

struct ColorImage {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> read;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11UnorderedAccessView> write;
};

ColorImage createColor(ID3D11Device* device, UINT width, UINT height, UINT extra, DXGI_FORMAT format = SceneFormat)
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | extra;
    ColorImage image;
    check(device->CreateTexture2D(&desc, nullptr, &image.texture), "Allocate antialiasing color");
    check(device->CreateShaderResourceView(image.texture.Get(), nullptr, &image.read), "Read antialiasing color");
    if (extra & D3D11_BIND_RENDER_TARGET)
        check(device->CreateRenderTargetView(image.texture.Get(), nullptr, &image.target), "Render antialiasing color");
    if (extra & D3D11_BIND_UNORDERED_ACCESS)
        check(device->CreateUnorderedAccessView(image.texture.Get(), nullptr, &image.write), "Write antialiasing color");
    return image;
}

class Cmaa2 {
public:
    Cmaa2(ID3D11Device* device, UINT width, UINT height)
        : width_(width), height_(height)
    {
        check(device->CreateComputeShader(EdgesColor2x2CSCode, sizeof(EdgesColor2x2CSCode), nullptr, &edges_), "CMAA2 edges");
        check(device->CreateComputeShader(ComputeDispatchArgsCSCode, sizeof(ComputeDispatchArgsCSCode), nullptr, &args_), "CMAA2 dispatch");
        check(device->CreateComputeShader(ProcessCandidatesCSCode, sizeof(ProcessCandidatesCSCode), nullptr, &candidates_), "CMAA2 candidates");
        check(device->CreateComputeShader(DeferredColorApply2x2CSCode, sizeof(DeferredColorApply2x2CSCode), nullptr, &apply_), "CMAA2 blend");

        const auto halfWidth = (width + 1) / 2, halfHeight = (height + 1) / 2;
        views_[1] = makeTexture(device, halfWidth, height);
        views_[2] = makeBuffer(device, (width * height + 3) / 4, 4);
        views_[3] = makeBuffer(device, halfWidth * halfHeight, 4);
        views_[4] = makeBuffer(device, (width * height + 1) / 2, 12);
        views_[5] = makeTexture(device, halfWidth, halfHeight);
        views_[6] = makeRaw(device, 16, 0, control_);
        views_[7] = makeRaw(device, 4, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, indirect_);
    }

    void resolve(ID3D11DeviceContext* context, const ColorImage& scene)
    {
        std::array<ID3D11UnorderedAccessView*, 8> views{};
        for (size_t i = 0; i < views.size(); ++i) views[i] = views_[i].Get();
        context->CSSetUnorderedAccessViews(0, UINT(views.size()), views.data(), nullptr);
        context->CSSetShaderResources(0, 1, scene.read.GetAddressOf());
        context->CSSetShader(edges_.Get(), nullptr, 0);
        // Intel uses a 16x16 kernel with a one-thread halo and 2x2 pixels per thread.
        context->Dispatch((width_ + 27) / 28, (height_ + 27) / 28, 1);
        ID3D11UnorderedAccessView* indirect = views[7];
        ID3D11UnorderedAccessView* empty = nullptr;
        context->CSSetShader(args_.Get(), nullptr, 0);
        context->Dispatch(2, 1, 1);
        context->CSSetUnorderedAccessViews(7, 1, &empty, nullptr);
        context->CSSetShader(candidates_.Get(), nullptr, 0);
        context->DispatchIndirect(indirect_.Get(), 0);
        context->CSSetUnorderedAccessViews(7, 1, &indirect, nullptr);
        context->CSSetShader(args_.Get(), nullptr, 0);
        context->Dispatch(1, 2, 1);
        context->CSSetUnorderedAccessViews(7, 1, &empty, nullptr);
        // All source reads finish in the candidate pass. Deferred apply writes
        // only covered edges from the blend lists, so it can update the scene in place.
        ID3D11ShaderResourceView* noSource = nullptr;
        context->CSSetShaderResources(0, 1, &noSource);
        context->CSSetUnorderedAccessViews(0, 1, scene.write.GetAddressOf(), nullptr);
        context->CSSetShader(apply_.Get(), nullptr, 0);
        context->DispatchIndirect(indirect_.Get(), 0);
        views.fill(nullptr);
        context->CSSetUnorderedAccessViews(0, UINT(views.size()), views.data(), nullptr);
        context->CSSetShader(nullptr, nullptr, 0);
    }

private:
    static ComPtr<ID3D11UnorderedAccessView> makeTexture(ID3D11Device* device, UINT width, UINT height)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R32_UINT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11UnorderedAccessView> view;
        check(device->CreateTexture2D(&desc, nullptr, &texture), "Allocate CMAA2 texture");
        check(device->CreateUnorderedAccessView(texture.Get(), nullptr, &view), "View CMAA2 texture");
        return view;
    }

    static ComPtr<ID3D11UnorderedAccessView> makeBuffer(ID3D11Device* device, UINT count, UINT stride)
    {
        D3D11_BUFFER_DESC desc{count * stride, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
            0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride};
        ComPtr<ID3D11Buffer> buffer;
        ComPtr<ID3D11UnorderedAccessView> view;
        check(device->CreateBuffer(&desc, nullptr, &buffer), "Allocate CMAA2 list");
        check(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &view), "View CMAA2 list");
        return view;
    }

    static ComPtr<ID3D11UnorderedAccessView> makeRaw(ID3D11Device* device, UINT count, UINT extra,
                                                   ComPtr<ID3D11Buffer>& buffer)
    {
        D3D11_BUFFER_DESC desc{count * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
            0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS | extra, 0};
        const std::array<UINT, 16> zeros{};
        const D3D11_SUBRESOURCE_DATA data{zeros.data(), 0, 0};
        check(device->CreateBuffer(&desc, &data, &buffer), "Allocate CMAA2 control");
        D3D11_UNORDERED_ACCESS_VIEW_DESC viewDesc{};
        viewDesc.Format = DXGI_FORMAT_R32_TYPELESS;
        viewDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        viewDesc.Buffer.NumElements = count;
        viewDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        ComPtr<ID3D11UnorderedAccessView> view;
        check(device->CreateUnorderedAccessView(buffer.Get(), &viewDesc, &view), "View CMAA2 control");
        return view;
    }

    UINT width_, height_;
    ComPtr<ID3D11ComputeShader> edges_, args_, candidates_, apply_;
    ComPtr<ID3D11Buffer> control_, indirect_;
    std::array<ComPtr<ID3D11UnorderedAccessView>, 8> views_;
};

// Keep the front-view pixel scale. A drag can reach any point on the
// bounding sphere. Spin at a fixed pitch only sweeps circles around Y.
void projectBounds(View& view, const Model& model, float yaw, bool freeOrbit)
{
    const auto box = XMLoadFloat3(&model.halfExtent) / model.radius;
    const auto facing = XMMatrixRotationY(model.reverseFront ? XM_PI : 0.f) *
        XMMatrixRotationRollPitchYaw(XMConvertToRadians(view.orientX), XMConvertToRadians(view.orientY),
            XMConvertToRadians(view.orientZ));
    const auto rotation = XMMatrixRotationRollPitchYaw(view.pitch, yaw, 0);
    const auto camera = XMMatrixTranspose(rotation);
    const float halfFov = XMConvertToRadians(view.fov) * .5f;
    const float distance = 1 / std::sin(halfFov);
    const float sphere = view.orthographic ? 1.f : std::tan(halfFov);
    const auto project = [&](FXMVECTOR p) {
        return XMVectorAbs(p) / (view.orthographic ? 1.f : distance - XMVectorGetZ(p));
    };
    float reference = .6f * sphere;
    float halfWidth = freeOrbit ? sphere : 0.f, halfHeight = halfWidth;
    const float sine = std::sin(view.pitch), cosine = std::cos(view.pitch);
    for (unsigned i = 0; i < 8; ++i) {
        const auto corner = box * XMVectorSet(i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f, i & 4 ? 1.f : -1.f, 0);
        const auto p = XMVector3TransformNormal(corner, facing);
        const auto front = project(p);
        reference = std::max({reference, XMVectorGetX(front), XMVectorGetY(front)});
        if (freeOrbit) continue;
        if (view.spin == 0) {
            const auto pose = project(XMVector3TransformNormal(p, camera));
            halfWidth = std::max(halfWidth, XMVectorGetX(pose));
            halfHeight = std::max(halfHeight, XMVectorGetY(pose));
            continue;
        }
        // Over a full turn, x^2 + z^2 = r^2. The projected horizontal
        // extreme is at the tangent and the vertical extrema are at z = +/-r.
        const float x = XMVectorGetX(p), y = XMVectorGetY(p), z = XMVectorGetZ(p);
        const float r = std::sqrt(x*x + z*z);
        const float depth = distance + y*sine, reach = r*cosine;
        const float divisor = view.orthographic ? 1.f : std::sqrt(depth*depth - reach*reach);
        halfWidth = std::max(halfWidth, r / divisor);
        for (float end : {-r, r}) {
            const float d = view.orthographic ? 1.f : depth - end*cosine;
            halfHeight = std::max(halfHeight, std::abs(y*cosine + end*sine) / d);
        }
    }
    const auto dimension = [&](float extent, unsigned base) {
        const auto pixels = std::max(32u, unsigned(std::lround(view.autoLength * extent / reference)));
        // Equal parity lets the UI center the window using integral offsets.
        return pixels + ((pixels ^ base) & 1u);
    };
    const unsigned w = dimension(halfWidth, view.width), h = dimension(halfHeight, view.height);
    // Window placement and Present run on different threads. Never move the
    // window or resize its swap chain as orbit starts, eases or settles.
    view.canvasWidth = dimension(sphere, view.width);
    view.canvasHeight = dimension(sphere, view.height);
    view.cropX = (int(view.width) - int(w)) / 2;
    view.cropY = (int(view.height) - int(h)) / 2;
    view.width = w;
    view.height = h;
    view.projectionSpan = reference * float(h) / view.autoLength;
}

// Enumerate on the renderer thread. Do not initialize a device on every GPU
// just to build the menu, especially on laptops with a sleeping discrete GPU.
ComPtr<IDXGIAdapter1> enumerateGpus(GpuState& state)
{
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> selected;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return {};
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(index, &adapter) != S_OK) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)) ||
            (desc.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE))) continue;
        GpuOption option{{desc.VendorId, desc.DeviceId, desc.SubSysId, desc.Revision, 0}, desc.Description};
        for (const auto& other : state.options)
            if (option.id == other.id) ++option.id.back();
        if (option.id.back()) option.name += L" #" + std::to_wstring(option.id.back() + 1);
        if (option.id == state.requested && state.requested != GpuId{}) selected = adapter;
        state.options.push_back(std::move(option));
    }
    return selected;
}

class Renderer {
public:
    Renderer(HWND hwnd, const View& view, bool diagnostics, IDXGIAdapter* selected)
    {
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        check(D3D11CreateDevice(selected, selected ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, UINT(std::size(levels)), D3D11_SDK_VERSION,
            &device_, nullptr, &context_), "D3D11CreateDevice");
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 formatSupport{SceneFormat, 0};
        canCmaa_ = SUCCEEDED(device_->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,
            &formatSupport, sizeof(formatSupport))) &&
            (formatSupport.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE);
        ComPtr<IDXGIDevice> dxgi;
        check(device_.As(&dxgi), "IDXGIDevice");
        ComPtr<IDXGIAdapter> adapter;
        check(dxgi->GetAdapter(&adapter), "GetAdapter");
        ComPtr<IDXGIFactory2> factory;
        check(adapter->GetParent(IID_PPV_ARGS(&factory)), "GetParent");
        DXGI_ADAPTER_DESC desc{};
        check(adapter->GetDesc(&desc), "Get device adapter description");
        adapterName = desc.Description;
        adapterLuid = desc.AdapterLuid;

        DXGI_SWAP_CHAIN_DESC1 chain{};
        chain.Width = view.width;
        chain.Height = view.height;
        chain.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        chain.SampleDesc.Count = 1;
        chain.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        chain.BufferCount = 2;
        chain.Scaling = DXGI_SCALING_STRETCH;
        chain.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        chain.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        chain.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        check(factory->CreateSwapChainForComposition(device_.Get(), &chain, nullptr, &swap_),
            "CreateSwapChainForComposition");
        check(dxgi->SetGPUThreadPriority(0), "SetGPUThreadPriority");
        check(swap_.As(&swapScaling_), "IDXGISwapChain2");
        check(swapScaling_->SetMaximumFrameLatency(1), "SetMaximumFrameLatency");
        frameReady_.reset(swapScaling_->GetFrameLatencyWaitableObject());
        if (!frameReady_) throw GraphicsError{"GetFrameLatencyWaitableObject", E_FAIL};
        check(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition_)),
            "DCompositionCreateDevice");
        check(composition_->CreateTargetForHwnd(hwnd, TRUE, &target_), "CreateTargetForHwnd");
        check(composition_->CreateVisual(&visual_), "CreateVisual");
        check(visual_->SetContent(swap_.Get()), "SetContent");
        check(target_->SetRoot(visual_.Get()), "SetRoot");
        check(composition_->Commit(), "DirectComposition Commit");

        createPipeline();
        if (diagnostics) {
            D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            if (SUCCEEDED(device_->CreateQuery(&query, &clockQuery_))) {
                query.Query = D3D11_QUERY_TIMESTAMP;
                for (auto& stamp : stamps_) {
                    if (FAILED(device_->CreateQuery(&query, &stamp))) {
                        clockQuery_.Reset();
                        break;
                    }
                }
            }
        }
        resize(view, view.renderScale);
    }

    ~Renderer()
    {
        context_->ClearState();
        if (SUCCEEDED(target_->SetRoot(nullptr))) composition_->Commit();
        context_->Flush();
    }

    void resize(const View& view, float outputLimit)
    {
        const auto w = view.width, h = view.height;
        constexpr float maxDimension = 4096.f;
        constexpr float surfaceBudget = 192.f * 1024 * 1024;
        auto mode = view.antialiasing;
        if (mode == Antialiasing::Cmaa2 && !canCmaa_) mode = Antialiasing::Fxaa;
        const bool temporal = mode == Antialiasing::Taa || mode == Antialiasing::Progressive;
        const bool glow = hasEmission_ && view.glow > 0 && view.pbr && !view.unlit &&
            view.source() == Display::Textured;
        const bool transparency = hasTransparency_ && view.display != Display::Wireframe && view.display != Display::Points;
        const unsigned divisor = glow ? 8u >> view.bloomQuality : 0;
        const unsigned glyphHeight = view.display == Display::Ascii && !view.classic() ? view.glyphPixels() : 0;
        unsigned bytesPerPixel = glow ? (divisor == 2 ? 25 : 22) : 12;
        if (transparency) bytesPerPixel += glow ? 18 : 10;
        const unsigned canvasW = view.canvasWidth ? view.canvasWidth : w;
        const unsigned canvasH = view.canvasHeight ? view.canvasHeight : h;
        // Rasterize glyphs at desktop resolution even if the 3D input is smaller.
        const float outputScale = std::min({1.f, view.display == Display::Ascii ? 1.f : outputLimit,
            maxDimension / float(std::max(canvasW, canvasH))});
        const auto scaled = [outputScale](unsigned size) {
            return std::max(1u, UINT(std::lround(float(size) * outputScale)));
        };
        const UINT bufferW = scaled(canvasW), bufferH = scaled(canvasH);
        const auto centered = [&](unsigned size, unsigned buffer) {
            const unsigned active = std::min(buffer, scaled(size));
            return active + ((buffer - active) & 1u);
        };
        const UINT outputW = centered(w, bufferW), outputH = centered(h, bufferH);
        // The FP16 cell grid can reach a quarter of the output area at 2 px.
        const UINT glyphWidth = std::max(2u, (5 * glyphHeight + 3) / 7);
        const UINT cols = glyphHeight ? (outputW + glyphWidth - 1) / glyphWidth : 0;
        const UINT rows = glyphHeight ? (outputH + glyphHeight - 1) / glyphHeight : 0;
        const float available = surfaceBudget - 8.f * cols * rows;
        if (temporal) bytesPerPixel += 16;
        if (mode == Antialiasing::Cmaa2) bytesPerPixel += 11;
        if (mode == Antialiasing::Smaa) bytesPerPixel += 14;
        const float pixels = float(w) * float(h);
        // FXAA operates on the reduced image, so its neighborhood is in output pixels.
        const float scratch = mode == Antialiasing::Fxaa && view.renderScale > 1 &&
            pixels * (bytesPerPixel + 8) < available ? pixels * 8 : 0;
        const float requested = mode == Antialiasing::Fxaa && !scratch ?
            std::min(view.renderScale, 1.f) : view.renderScale;
        const float scale = std::min({requested * (mode == Antialiasing::Ssaa2 ? 2.f : 1.f),
            maxDimension / float(std::max(w, h)),
            std::sqrt((available - scratch) / (pixels * float(bytesPerPixel)))});
        const UINT internalW = std::max(1u, UINT(std::lround(float(w) * scale)));
        const UINT internalH = std::max(1u, UINT(std::lround(float(h) * scale)));
        const bool resizedOutput = outputW != outputWidth_ || outputH != outputHeight_;
        const bool resizedBuffer = bufferW != bufferWidth_ || bufferH != bufferHeight_;
        if (resizedBuffer) {
            context_->OMSetRenderTargets(0, nullptr, nullptr);
            renderTarget_.Reset();
            if (bufferWidth_ || bufferW != w || bufferH != h) {
                check(swap_->ResizeBuffers(0, bufferW, bufferH, DXGI_FORMAT_UNKNOWN,
                    DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT), "ResizeBuffers");
            }
            ComPtr<ID3D11Texture2D> back;
            check(swap_->GetBuffer(0, IID_PPV_ARGS(&back)), "GetBuffer");
            check(device_->CreateRenderTargetView(back.Get(), nullptr, &renderTarget_), "CreateRenderTargetView");
            bufferWidth_ = bufferW;
            bufferHeight_ = bufferH;
        }
        if (resizedBuffer || canvasW != canvasWidth_ || canvasH != canvasHeight_) {
            const DXGI_MATRIX_3X2_F transform{float(canvasW) / bufferW, 0, 0, float(canvasH) / bufferH, 0, 0};
            check(swapScaling_->SetMatrixTransform(&transform), "Scale composition surface");
            canvasWidth_ = canvasW;
            canvasHeight_ = canvasH;
        }
        outputWidth_ = outputW;
        outputHeight_ = outputH;
        width_ = w;
        height_ = h;
        if (internalW == sceneWidth_ && internalH == sceneHeight_ && mode == aaMode_ && !resizedOutput && divisor == bloomDivisor_ &&
            glyphHeight == glyphHeight_ && transparency == bool(transparentAccum_.target)) return;
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* empty = nullptr;
        context_->PSSetShaderResources(8, 1, &empty);
        bloomDivisor_ = divisor;
        glyphHeight_ = glyphHeight;
        cells_ = {};
        emission_ = {};
        transparentAccum_ = {};
        transparentGlow_ = {};
        transparentReveal_ = {};
        blur_ = {};
        smaa_ = {};
        scene_ = {};
        reduced_ = {};
        depthTarget_.Reset();
        lastScene_ = nullptr;
        maskPending_ = false;
        cmaa_.reset();
        history_ = {};
        taaSamples_ = taaPhase_ = historyIndex_ = 0;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = internalW;
        desc.Height = internalH;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        UINT bind = D3D11_BIND_RENDER_TARGET;
        if (mode == Antialiasing::Cmaa2) bind |= D3D11_BIND_UNORDERED_ACCESS;
        scene_ = createColor(device_.Get(), internalW, internalH, bind);
        if (mode == Antialiasing::Fxaa && (internalW > outputW || internalH > outputH))
            reduced_ = createColor(device_.Get(), outputW, outputH, D3D11_BIND_RENDER_TARGET);
        desc.Format = DepthFormat;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> depth;
        check(device_->CreateTexture2D(&desc, nullptr, &depth), "Create depth buffer");
        check(device_->CreateDepthStencilView(depth.Get(), nullptr, &depthTarget_), "CreateDepthStencilView");
        if (transparency) {
            transparentAccum_ = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET);
            transparentReveal_ = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET, DXGI_FORMAT_R16_FLOAT);
            if (glow) transparentGlow_ = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET);
        }
        if (mode == Antialiasing::Cmaa2) cmaa_ = std::make_unique<Cmaa2>(device_.Get(), internalW, internalH);
        if (glow) {
            emission_ = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET);
            blurW_ = (internalW+divisor-1)/divisor;
            blurH_ = (internalH+divisor-1)/divisor;
            for (auto& image : blur_)
                image = createColor(device_.Get(), blurW_, blurH_, D3D11_BIND_RENDER_TARGET);
        }
        if (glyphHeight) {
            cols_ = cols;
            rows_ = rows;
            cells_ = createColor(device_.Get(), cols_, rows_, D3D11_BIND_RENDER_TARGET);
        }
        if (mode == Antialiasing::Smaa) {
            smaa_[0] = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET, DXGI_FORMAT_R8G8_UNORM);
            smaa_[1] = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET, DXGI_FORMAT_R8G8B8A8_UNORM);
            smaa_[2] = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET);
            if (!area_) {
                area_ = lookup(areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, AREATEX_PITCH, DXGI_FORMAT_R8G8_UNORM);
                search_ = lookup(searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, SEARCHTEX_PITCH, DXGI_FORMAT_R8_UNORM);
            }
        }
        if (temporal)
            for (auto& image : history_) image = createColor(device_.Get(), internalW, internalH, D3D11_BIND_RENDER_TARGET);
        sceneWidth_ = internalW;
        sceneHeight_ = internalH;
        aaMode_ = mode;
    }

    Antialiasing antialiasing() const { return aaMode_; }
    std::array<UINT, 2> renderSize() const { return {sceneWidth_, sceneHeight_}; }
    std::array<UINT, 2> outputSize() const { return {outputWidth_, outputHeight_}; }
    bool temporalPending() const
    {
        return (aaMode_ == Antialiasing::Taa && taaSamples_ < TaaSampleCount) ||
            (aaMode_ == Antialiasing::Progressive && taaSamples_ < ProgressiveSamples);
    }

    bool coveragePending() const { return maskPending_; }

    void requestCoverage()
    {
        if (!lastScene_ || maskPending_) return;
        const auto scale = std::min(1.f, 768.f / float(std::max(outputWidth_, outputHeight_)));
        const auto w = std::max(1u, unsigned(std::lround(outputWidth_ * scale)));
        const auto h = std::max(1u, unsigned(std::lround(outputHeight_ * scale)));
        if (!maskTarget_ || w != maskWidth_ || h != maskHeight_) {
            maskTarget_.Reset();
            maskSurface_.Reset();
            maskReadback_.Reset();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = w;
            desc.Height = h;
            desc.SampleDesc.Count = desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8_UNORM;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            check(device_->CreateTexture2D(&desc, nullptr, &maskSurface_), "Create input coverage texture");
            check(device_->CreateRenderTargetView(maskSurface_.Get(), nullptr, &maskTarget_), "View input coverage");
            desc.BindFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            check(device_->CreateTexture2D(&desc, nullptr, &maskReadback_), "Allocate input coverage readback");
            maskWidth_ = w;
            maskHeight_ = h;
        }
        context_->PSSetSamplers(5, 1, clamp_.GetAddressOf());
        fullscreen(maskTarget_.Get(), aaMode_ == Antialiasing::Fxaa && !ascii_ ? psMaskFxaa_.Get() : psMask_.Get(),
            w, h, lastScene_);
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        context_->CopyResource(maskReadback_.Get(), maskSurface_.Get());
        context_->Flush();
        maskPending_ = true;
    }

    std::shared_ptr<const CoverageMask> pollCoverage()
    {
        const auto w = maskWidth_, h = maskHeight_;
        auto mask = std::make_shared<CoverageMask>();
        mask->activeWidth = width_;
        mask->activeHeight = height_;
        mask->width = w;
        mask->height = h;
        mask->alpha.resize(size_t(w) * h);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr = context_->Map(maskReadback_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return {};
        maskPending_ = false;
        check(hr, "Read input coverage");
        for (unsigned y = 0; y < h; ++y)
            std::memcpy(mask->alpha.data() + size_t(y) * w,
                static_cast<const std::uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch, w);
        context_->Unmap(maskReadback_.Get(), 0);
        return mask;
    }

    GpuEnvironment prepareEnvironment(const Environment* source)
    {
        if (!source) return {};
        if (!brdf_) {
            const auto& table = brdfLookup();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = Environment::BrdfSize;
            desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R32G32_FLOAT;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{table.data(), Environment::BrdfSize * sizeof(XMFLOAT2), 0};
            ComPtr<ID3D11Texture2D> texture;
            check(device_->CreateTexture2D(&desc, &data, &texture), "Create BRDF lookup");
            check(device_->CreateShaderResourceView(texture.Get(), nullptr, &brdf_), "View BRDF lookup");
        }
        return {cube(source->diffuse, Environment::DiffuseSize, 1),
            cube(source->specular, Environment::SpecularSize, Environment::SpecularLevels)};
    }

    void installEnvironment(GpuEnvironment env)
    {
        ID3D11ShaderResourceView* empty[3]{};
        context_->PSSetShaderResources(5, 3, empty);
        environment_ = std::move(env);
    }

    std::vector<Mesh> prepare(const Model& model, const std::atomic_uint64_t* latest = nullptr,
                              std::uint64_t request = 0)
    {
        const auto cancel = [&] {
            if (latest && latest->load(std::memory_order_relaxed) != request) throw SupersededLoad{};
        };
        constexpr unsigned ColorUsage = 1, DataUsage = 2;
        size_t bytes = 0;
        std::vector<unsigned> usage(model.images.size());
        for (const auto& part : model.parts) {
            bytes += part.vertices.size() * sizeof(Vertex) + part.indices.size() * sizeof(UINT);
            for (size_t i = 0; i < MapCount; ++i)
                if (part.maps[i].image >= 0)
                    usage[part.maps[i].image] |= (i == 0 || i == 4 || i == 5) ? ColorUsage : DataUsage;
        }
        for (size_t i = 0; i < model.images.size(); ++i) {
            const unsigned copies = (usage[i] & ColorUsage ? 1u : 0u) + (usage[i] & DataUsage ? 1u : 0u);
            unsigned width = model.images[i].width, height = model.images[i].height;
            for (;;) {
                bytes += size_t(width) * height * 4 * copies;
                if (width == 1 && height == 1) break;
                width = std::max(width / 2, 1u);
                height = std::max(height / 2, 1u);
            }
        }
        if (bytes > 176 * 1024 * 1024) throw GraphicsError{"GPU model budget exceeded", E_OUTOFMEMORY};
        std::vector<std::array<ComPtr<ID3D11ShaderResourceView>, 2>> textures(model.images.size());
        for (size_t i = 0; i < model.images.size(); ++i) {
            const auto& image = model.images[i];
            for (unsigned kind = 0; kind < 2; ++kind) {
                cancel();
                if (usage[i] & (1u << kind))
                    textures[i][kind] = texture(image.rgba.data(), image.width, image.height, kind == 0, true);
            }
        }

        std::vector<Mesh> meshes;
        meshes.reserve(model.parts.size());
        for (const auto& part : model.parts) {
            cancel();
            Mesh mesh;
            mesh.vertices = buffer(part.vertices.data(), UINT(part.vertices.size()), D3D11_BIND_VERTEX_BUFFER);
            mesh.indices = buffer(part.indices.data(), UINT(part.indices.size()), D3D11_BIND_INDEX_BUFFER);
            const size_t lodBytes = part.lodIndices.size() * sizeof(UINT);
            if (lodBytes && bytes + lodBytes <= 176 * 1024 * 1024) {
                mesh.lodCount = UINT(part.lodIndices.size());
                mesh.lod = buffer(part.lodIndices.data(), mesh.lodCount, D3D11_BIND_INDEX_BUFFER);
                bytes += lodBytes;
            }
            for (size_t i = 0; i < MapCount; ++i) {
                const auto& map = part.maps[i];
                if (map.image >= 0) {
                    mesh.textures[i] = textures[map.image][i == 0 || i == 4 || i == 5 ? 0 : 1];
                    for (int nearest = 0; nearest < 2; ++nearest)
                        mesh.samplers[nearest][i] = sampler(map.addressU, map.addressV, nearest != 0);
                    mesh.uv[i] = map.uv;
                    if (map.transformed) {
                        mesh.uvU[i] = {map.u.x, map.u.y, map.u.z, 1};
                        mesh.uvV[i] = {map.v.x, map.v.y, map.v.z, 0};
                    }
                }
            }
            mesh.count = UINT(part.indices.size());
            mesh.vertexCount = UINT(part.vertices.size());
            mesh.node = part.node;
            mesh.skin = part.skin;
            mesh.color = part.color;
            mesh.alpha = part.alpha;
            mesh.baseAlpha = part.baseAlpha;
            mesh.cutoff = part.cutoff;
            mesh.factors = {part.metallic, part.roughness, part.normalScale, part.occlusion};
            mesh.emission = part.emissive;
            mesh.unlit = part.unlit;
            mesh.toon = part.toon;
            mesh.doubleSided = part.doubleSided;
            meshes.push_back(std::move(mesh));
        }
        return meshes;
    }

    std::vector<Mesh> install(std::vector<Mesh> meshes)
    {
        ID3D11ShaderResourceView* empty[MapCount]{};
        context_->PSSetShaderResources(0, 5, empty);
        context_->PSSetShaderResources(9, 1, empty);
        context_->PSSetShaderResources(15, 1, empty);
        context_->IASetIndexBuffer(nullptr, DXGI_FORMAT_R32_UINT, 0);
        ID3D11Buffer* vertex = nullptr;
        constexpr UINT zero = 0;
        context_->IASetVertexBuffers(0, 1, &vertex, &zero, &zero);
        maskPending_ = false;
        lastScene_ = nullptr;
        meshes_.swap(meshes);
        hasEmission_ = std::any_of(meshes_.begin(), meshes_.end(), [](const Mesh& mesh) {
            return !mesh.unlit && (mesh.emission.x > 0 || mesh.emission.y > 0 || mesh.emission.z > 0);
        });
        hasTransparency_ = std::any_of(meshes_.begin(), meshes_.end(), [](const Mesh& mesh) {
            return mesh.alpha == Alpha::Blend;
        });
        posed_ = nullptr;
        return meshes;
    }

    void releaseUploadResources()
    {
        context_->ClearState();
        ComPtr<IDXGIDevice3> dxgi;
        if (SUCCEEDED(device_.As(&dxgi))) dxgi->Trim();
        else context_->Flush();
    }

    // Sample only when the previous query has completed. Never flush or stall for diagnostics.
    template<class Log>
    void startTiming(unsigned long long frameId, Log& log)
    {
        timing_ = false;
        if (!clockQuery_) return;
        if (pendingFrame_) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
            constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
            if (context_->GetData(clockQuery_.Get(), &clock, sizeof(clock), flags) != S_OK) return;
            if (!clock.Disjoint && clock.Frequency) {
                UINT64 times[4]{};
                for (size_t i = 0; i < stamps_.size(); ++i)
                    if (context_->GetData(stamps_[i].Get(), &times[i], sizeof(UINT64), flags) != S_OK) return;
                const double ms = 1000.0 / clock.Frequency;
                log("gpu_ms", pendingFrame_, (times[1] - times[0]) * ms,
                    (times[2] - times[1]) * ms, (times[3] - times[2]) * ms);
            }
        }
        pendingFrame_ = frameId;
        timing_ = true;
        context_->Begin(clockQuery_.Get());
        context_->End(stamps_[0].Get());
    }

    HRESULT frame(const View& view, float yaw, const Model* model, int clip, float seconds,
                  unsigned long long& submissions, bool invalidateHistory, bool motion)
    {
        const bool progressive = aaMode_ == Antialiasing::Progressive;
        if (invalidateHistory || (progressive && motion)) taaSamples_ = taaPhase_ = 0;
        const auto jitter = progressive && motion ? XMMatrixIdentity() : temporalJitter();
        constexpr float transparent[4]{};
        context_->ClearRenderTargetView(scene_.target.Get(), transparent);
        context_->ClearDepthStencilView(depthTarget_.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        ID3D11RenderTargetView* targets[] = {scene_.target.Get(), emission_.target.Get()};
        if (emission_.target) context_->ClearRenderTargetView(emission_.target.Get(), transparent);
        context_->OMSetRenderTargets(emission_.target ? 2 : 1, targets, depthTarget_.Get());
        D3D11_VIEWPORT viewport{0, 0, float(sceneWidth_), float(sceneHeight_), 0, 1};
        context_->RSSetViewports(1, &viewport);
        context_->IASetInputLayout(layout_.Get());
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vs_.Get(), nullptr, 0);
        context_->VSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        context_->VSSetConstantBuffers(1, 1, skinConstants_.GetAddressOf());
        context_->PSSetShader(ps_.Get(), nullptr, 0);
        context_->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        context_->OMSetBlendState(blend_.Get(), nullptr, ~0u);
        context_->PSSetSamplers(5, 1, clamp_.GetAddressOf());
        context_->VSSetConstantBuffers(2, 1, sceneConstants_.GetAddressOf());
        context_->PSSetConstantBuffers(2, 1, sceneConstants_.GetAddressOf());
        context_->GSSetConstantBuffers(2, 1, sceneConstants_.GetAddressOf());
        if (model) {
            const float aspect = float(width_) / float(height_);
            const float verticalHalfFov = XMConvertToRadians(view.fov) * .5f;
            const auto rotation = XMMatrixRotationRollPitchYaw(view.pitch, yaw, 0);
            const auto facing = XMMatrixRotationY(model->reverseFront ? XM_PI : 0.f) *
                XMMatrixRotationRollPitchYaw(XMConvertToRadians(view.orientX),
                    XMConvertToRadians(view.orientY), XMConvertToRadians(view.orientZ));
            const auto toCamera = facing * XMMatrixTranspose(rotation);
            const auto box = XMLoadFloat3(&model->halfExtent) / model->radius;
            const float margin = (clip >= 0 ? 1.16f : 1.09f) / view.zoom;
            float distance = .15f, orthoHalf = .03f;
            if (view.autoLength) {
                distance = 1 / std::sin(verticalHalfFov);
                orthoHalf = view.projectionSpan * margin;
            } else {
                for (unsigned i = 0; i < 8; ++i) {
                    const auto sign = XMVectorSet(i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f,
                        i & 4 ? 1.f : -1.f, 0);
                    XMFLOAT3 corner{};
                    XMStoreFloat3(&corner, XMVector3TransformNormal(box * sign, toCamera));
                    const auto needed = std::max(std::abs(corner.x) / aspect, std::abs(corner.y)) * margin;
                    orthoHalf = std::max(orthoHalf, needed);
                    distance = std::max(distance, corner.z + std::max(.15f, needed / std::tan(verticalHalfFov)));
                }
            }
            const auto eye = XMVector3TransformCoord(XMVectorSet(0, 0, distance, 1),
                rotation);
            const auto camera = XMMatrixLookAtRH(eye, XMVectorZero(), XMVectorSet(0, 1, 0, 0)) *
                (view.orthographic ? XMMatrixOrthographicRH(2 * orthoHalf * aspect, 2 * orthoHalf,
                    .03f, distance + 16.f) :
                    XMMatrixPerspectiveFovRH(view.autoLength ? 2 * std::atan(orthoHalf) : 2 * verticalHalfFov,
                        aspect, .03f, distance + 16.f)) * jitter;
            const auto center = XMMatrixTranslationFromVector(-XMLoadFloat3(&model->center)) *
                XMMatrixScaling(1 / model->radius, 1 / model->radius, 1 / model->radius) *
                facing;
            if (model != posed_ || poseTime_ != seconds || poseClip_ != clip) {
                model->pose(clip, seconds, transforms_, globals_);
                posed_ = model;
                poseTime_ = seconds;
                poseClip_ = clip;
            }
            applyScene(view, eye, yaw);
            int previousSkin = -1;
            blended_.clear();
            const auto drawPart = [&](const Mesh& mesh, bool opaqueCoverage = false) {
                if (mesh.skin >= 0 && mesh.skin != previousSkin) {
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    check(context_->Map(skinConstants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "Map skin constant buffer");
                    model->palette(unsigned(mesh.skin), globals_, static_cast<XMFLOAT4X4*>(mapped.pData));
                    context_->Unmap(skinConstants_.Get(), 0);
                    previousSkin = mesh.skin;
                }
                auto world = mesh.skin >= 0 ? center : XMLoadFloat4x4(&globals_[mesh.node]) * center;
                draw(mesh, world, camera, view, false, 0, opaqueCoverage);
                ++submissions;
                if (mesh.toon && mesh.toon->outlineMode && mesh.toon->width > 0 &&
                        !view.unlit && view.source() == Display::Textured && mesh.alpha != Alpha::Blend) {
                    const float scale = mesh.toon->outlineMode == 1 ? 1 / model->radius : 1.f;
                    draw(mesh, world, camera, view, false, scale);
                    ++submissions;
                }
            };
            for (const auto& mesh : meshes_) {
                if (mesh.alpha == Alpha::Blend && view.display != Display::Wireframe && view.display != Display::Points)
                    blended_.push_back(&mesh);
                else
                    drawPart(mesh);
            }
            if (!blended_.empty()) {
                // Commit nearly opaque texels to depth so solid hair strands
                // occlude interior cards while retaining soft edges.
                for (const auto* mesh : blended_)
                    if (mesh->color.w >= .999f) drawPart(*mesh, true);

                constexpr float fullyVisible[4]{1, 1, 1, 1};
                context_->ClearRenderTargetView(transparentAccum_.target.Get(), transparent);
                context_->ClearRenderTargetView(transparentReveal_.target.Get(), fullyVisible);
                if (transparentGlow_.target) context_->ClearRenderTargetView(transparentGlow_.target.Get(), transparent);
                ID3D11RenderTargetView* accum[] = {transparentAccum_.target.Get(),
                    transparentGlow_.target.Get(), transparentReveal_.target.Get()};
                context_->OMSetRenderTargets(3, accum, depthTarget_.Get());
                context_->OMSetBlendState(transparencyBlend_.Get(), nullptr, ~0u);
                context_->PSSetShader(psTransparent_.Get(), nullptr, 0);
                for (const auto* mesh : blended_) drawPart(*mesh);
                context_->OMSetRenderTargets(0, nullptr, nullptr);
                context_->PSSetShaderResources(16, 1, transparentReveal_.read.GetAddressOf());
                fullscreen(scene_.target.Get(), psResolveTransparency_.Get(), sceneWidth_, sceneHeight_,
                    transparentAccum_.read.Get(), blend_.Get());
                if (emission_.target)
                    fullscreen(emission_.target.Get(), psResolveTransparency_.Get(), sceneWidth_, sceneHeight_,
                        transparentGlow_.read.Get(), blend_.Get());
                ID3D11ShaderResourceView* empty = nullptr;
                context_->PSSetShaderResources(16, 1, &empty);
            }
        } else if (view.probe) {
            if (!block_.count) createProbe();
            const float aspect = float(width_) / float(height_);
            auto eye = XMVector3TransformCoord(XMVectorSet(0, 0, 3.3f, 1),
                XMMatrixRotationRollPitchYaw(view.pitch, yaw, 0));
            auto camera = XMMatrixLookAtRH(eye, XMVectorZero(), XMVectorSet(0, 1, 0, 0)) *
                XMMatrixPerspectiveFovRH(0.65f, aspect, 0.1f, 20.f) * jitter;
            const View legacy{};
            applyScene(view, eye, yaw);
            draw(block_, XMMatrixRotationY(0.35f), camera, legacy, true);
            draw(edge_, XMMatrixIdentity(), XMMatrixIdentity(), legacy, true);
            submissions += 2;
        } else {
            applyScene(view, XMVectorZero(), yaw);
        }
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        auto* read = scene_.read.Get();
        if (timing_) context_->End(stamps_[1].Get());
        if (cmaa_) cmaa_->resolve(context_.Get(), scene_);
        if (aaMode_ == Antialiasing::Taa || (progressive && !motion)) read = resolveTemporal(motion);
        if (aaMode_ == Antialiasing::Smaa) read = resolveSmaa();
        if (emission_.target) resolveGlow(view.bloomSpread);
        if (timing_) context_->End(stamps_[2].Get());
        auto* compose = psCompose_.Get();
        if (aaMode_ == Antialiasing::Fxaa) {
            if (reduced_.target) {
                fullscreen(reduced_.target.Get(), psAreaLinear_.Get(), outputWidth_, outputHeight_, read);
                read = reduced_.read.Get();
            }
            compose = psFxaa_.Get();
        } else if ((sceneWidth_ != outputWidth_ || sceneHeight_ != outputHeight_) &&
                   (sceneWidth_ != outputWidth_ * 2 || sceneHeight_ != outputHeight_ * 2)) {
            // Exact 2:1 reduction needs only one bilinear tap.
            compose = psArea_.Get();
        }
        ascii_ = view.display == Display::Ascii;
        if (view.classic()) {
            compose = psClassic_.Get();
        } else if (ascii_) {
            fullscreen(cells_.target.Get(), psCells_.Get(), cols_, rows_, read);
            read = cells_.read.Get();
            compose = psAscii_.Get();
        }
        return present(compose, read);
    }

    HRESULT present(ID3D11PixelShader* compose, ID3D11ShaderResourceView* read)
    {
        fullscreen(renderTarget_.Get(), compose, outputWidth_, outputHeight_, read);
        ID3D11ShaderResourceView* empty = nullptr;
        context_->PSSetShaderResources(14, 1, &empty);
        lastScene_ = read;
        if (timing_) {
            context_->End(stamps_[3].Get());
            context_->End(clockQuery_.Get());
        }
        return swap_->Present(1, DXGI_PRESENT_DO_NOT_WAIT);
    }

    HANDLE frameReady() const { return frameReady_.get(); }
    HRESULT removedReason() const { return device_->GetDeviceRemovedReason(); }

    std::wstring adapterName;
    LUID adapterLuid{};

private:
    static constexpr unsigned TaaSampleCount = 8;
    static constexpr unsigned ProgressiveSamples = 16;

    ComPtr<ID3D11ShaderResourceView> lookup(const void* data, UINT w, UINT h, UINT pitch, DXGI_FORMAT format)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = format;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA pixels{data, pitch, 0};
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> read;
        check(device_->CreateTexture2D(&desc, &pixels, &texture), "Allocate SMAA lookup");
        check(device_->CreateShaderResourceView(texture.Get(), nullptr, &read), "Read SMAA lookup");
        return read;
    }

    ID3D11ShaderResourceView* resolveSmaa()
    {
        const XMFLOAT4 metrics{1.f / sceneWidth_, 1.f / sceneHeight_, float(sceneWidth_), float(sceneHeight_)};
        context_->UpdateSubresource(temporal_.Get(), 0, nullptr, &metrics, 0, 0);
        context_->PSSetConstantBuffers(4, 1, temporal_.GetAddressOf());
        context_->PSSetSamplers(0, 1, clamp_.GetAddressOf());
        ID3D11ShaderResourceView* tables[] = {area_.Get(), search_.Get()};
        context_->PSSetShaderResources(11, 2, tables);
        fullscreen(smaa_[0].target.Get(), psSmaaEdge_.Get(), sceneWidth_, sceneHeight_, scene_.read.Get());
        fullscreen(smaa_[1].target.Get(), psSmaaWeight_.Get(), sceneWidth_, sceneHeight_, smaa_[0].read.Get());
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        context_->PSSetShaderResources(13, 1, smaa_[1].read.GetAddressOf());
        fullscreen(smaa_[2].target.Get(), psSmaaBlend_.Get(), sceneWidth_, sceneHeight_, scene_.read.Get());
        ID3D11ShaderResourceView* empty[3]{};
        context_->PSSetShaderResources(11, 3, empty);
        return smaa_[2].read.Get();
    }

    void resolveGlow(float spread)
    {
        const UINT w = blurW_, h = blurH_;
        // Use the same footprint in display pixels at all three sample counts.
        const float radius = 16.f / bloomDivisor_;
        const float step = spread * 4.f / radius;
        const XMFLOAT4 steps[] = {{float(bloomDivisor_), 0, 0, 0},
            {-radius, step/outputWidth_, 0, 0}, {-radius, 0, step/outputHeight_, 0}};
        context_->PSSetConstantBuffers(3, 1, temporal_.GetAddressOf());
        for (size_t i = 0; i < std::size(steps); ++i) {
            context_->UpdateSubresource(temporal_.Get(), 0, nullptr, &steps[i], 0, 0);
            fullscreen(blur_[i % 2].target.Get(), psBloom_.Get(), w, h,
                i ? blur_[(i - 1) % 2].read.Get() : emission_.read.Get());
        }
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        context_->PSSetShaderResources(14, 1, blur_[0].read.GetAddressOf());
    }

    XMMATRIX temporalJitter() const
    {
        constexpr std::array<XMFLOAT2, TaaSampleCount> pattern{{
            {0, 0}, {-.25f, -.16667f}, {.25f, .16667f}, {-.375f, .38889f},
            {.125f, -.38889f}, {-.125f, .27778f}, {.375f, -.27778f}, {-.4375f, .05556f}
        }};
        if (aaMode_ == Antialiasing::Progressive) {
            const unsigned sample = (taaPhase_ * 5) % ProgressiveSamples;
            return XMMatrixTranslation((float(sample % 4) - 1.5f) * .5f / sceneWidth_,
                (float(sample / 4) - 1.5f) * .5f / sceneHeight_, 0);
        }
        if (aaMode_ != Antialiasing::Taa) return XMMatrixIdentity();
        const auto point = pattern[taaPhase_];
        return XMMatrixTranslation(2 * point.x / sceneWidth_, -2 * point.y / sceneHeight_, 0);
    }

    ID3D11ShaderResourceView* resolveTemporal(bool motion)
    {
        const bool progressive = aaMode_ == Antialiasing::Progressive;
        const unsigned count = progressive ? ProgressiveSamples : TaaSampleCount;
        if (progressive && taaSamples_ == count) return history_[historyIndex_].read.Get();
        const unsigned next = historyIndex_ ^ 1;
        auto& current = history_[next];
        if (!taaSamples_) {
            context_->CopyResource(current.texture.Get(), scene_.texture.Get());
        } else {
            const XMFLOAT4 weight{motion ? .25f : float(taaSamples_) / float(taaSamples_ + 1), 0, 0, 0};
            context_->UpdateSubresource(temporal_.Get(), 0, nullptr, &weight, 0, 0);
            context_->PSSetConstantBuffers(3, 1, temporal_.GetAddressOf());
            auto* previous = history_[historyIndex_].read.Get();
            context_->PSSetShaderResources(10, 1, &previous);
            fullscreen(current.target.Get(), progressive ? psAccumulate_.Get() : psTaa_.Get(), sceneWidth_, sceneHeight_, scene_.read.Get());
            previous = nullptr;
            context_->PSSetShaderResources(10, 1, &previous);
            context_->OMSetRenderTargets(0, nullptr, nullptr);
        }
        historyIndex_ = next;
        taaPhase_ = (taaPhase_ + 1) % count;
        taaSamples_ = std::min(taaSamples_ + 1, count);
        return current.read.Get();
    }

    void fullscreen(ID3D11RenderTargetView* target, ID3D11PixelShader* pixel, UINT width, UINT height,
                    ID3D11ShaderResourceView* read, ID3D11BlendState* blend = nullptr)
    {
        context_->OMSetRenderTargets(1, &target, nullptr);
        context_->OMSetBlendState(blend, nullptr, ~0u);
        context_->RSSetState(raster_.Get());
        D3D11_VIEWPORT output{0, 0, float(width), float(height), 0, 1};
        if (target == renderTarget_.Get() && (width < bufferWidth_ || height < bufferHeight_)) {
            constexpr float transparent[4]{};
            context_->ClearRenderTargetView(target, transparent);
            output.TopLeftX = float((bufferWidth_ - width) / 2);
            output.TopLeftY = float((bufferHeight_ - height) / 2);
        }
        context_->RSSetViewports(1, &output);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->IASetInputLayout(nullptr);
        context_->VSSetShader(vsCompose_.Get(), nullptr, 0);
        context_->GSSetShader(nullptr, nullptr, 0);
        context_->PSSetShader(pixel, nullptr, 0);
        context_->PSSetShaderResources(8, 1, &read);
        context_->Draw(3, 0);
        ID3D11ShaderResourceView* empty = nullptr;
        context_->PSSetShaderResources(8, 1, &empty);
    }
    template<typename Item>
    ComPtr<ID3D11Buffer> buffer(const Item* items, UINT count, UINT bind)
    {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = count * sizeof(Item);
        desc.BindFlags = bind;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA data{items, 0, 0};
        ComPtr<ID3D11Buffer> result;
        check(device_->CreateBuffer(&desc, &data, &result), "Create mesh buffer");
        return result;
    }

    ComPtr<ID3D11ShaderResourceView> cube(const std::vector<XMFLOAT4>& pixels, UINT size, UINT levels)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = size;
        desc.ArraySize = 6;
        desc.MipLevels = levels;
        desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        std::vector<D3D11_SUBRESOURCE_DATA> data(size_t(levels) * 6);
        const auto* read = pixels.data();
        for (UINT level = 0; level < levels; ++level) {
            const UINT side = size >> level;
            for (UINT face = 0; face < 6; ++face) {
                data[D3D11CalcSubresource(level, face, levels)] = {read, side * UINT(sizeof(XMFLOAT4)), 0};
                read += size_t(side) * side;
            }
        }
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> result;
        check(device_->CreateTexture2D(&desc, data.data(), &texture), "Create environment cubemap");
        check(device_->CreateShaderResourceView(texture.Get(), nullptr, &result), "View environment cubemap");
        return result;
    }

    void applyScene(const View& view, FXMVECTOR eye, float yaw)
    {
        SceneConstants data{};
        XMStoreFloat4(&data.eye, eye);
        const XMFLOAT3 lightDirections[] = {{.35f, .60f, 1}, {-.75f, .2f, .5f}, {.2f, .5f, -1}};
        const auto orbit = XMMatrixRotationRollPitchYaw(view.pitch, yaw, 0);
        for (size_t i = 0; i < view.lights.size(); ++i) {
            auto dir = XMLoadFloat3(&lightDirections[i]);
            if (view.followCamera) dir = XMVector3TransformNormal(dir, orbit);
            XMStoreFloat4(&data.directions[i], XMVector3Normalize(dir));
            const float intensity = view.lightEnabled[i] ? view.lights[i].intensity : 0.f;
            data.lights[i] = rgb(view.lights[i].rgb, intensity);
            data.lights[i].w = intensity > 0 && view.lights[i].rgb != 0 ? 1.f : 0.f;
        }
        data.displayColor = rgb(view.displayColor);
        data.displayColor.w = view.vertexColor ? 1.f : 0.f;
        const float scale = float(sceneHeight_) / float(height_);
        data.raster = {float(sceneWidth_), float(sceneHeight_), view.pointSize * scale, view.edgeSize * scale};
        if (view.classic()) {
            data.raster.z = std::round(float(view.cropX) * outputWidth_ / width_);
            data.raster.w = std::round(float(view.cropY) * outputHeight_ / height_);
        }
        ID3D11ShaderResourceView* maps[] = {environment_.irradiance.Get(), environment_.radiance.Get(), brdf_.Get()};
        context_->PSSetShaderResources(5, 3, maps);
        data.glyphOptions = {unsigned(view.glyphBackground()), view.glyphStyle().font, 0, 0};
        data.effects = {emission_.target ? view.glow : 0.f, float(outputWidth_), float(outputHeight_),
            view.display == Display::Ascii ? float(view.glyphPixels()) * (view.classic() ? -1.f : 1.f) : 0.f};
        data.output = {std::exp2(view.exposure), environment_.irradiance ? view.environmentIntensity : 0.f,
            float(Environment::SpecularLevels - 1),
            view.pbr && !view.unlit && (view.display <= Display::Solid || view.display == Display::Ascii) ? 1.f : 0.f};
        context_->UpdateSubresource(sceneConstants_.Get(), 0, nullptr, &data, 0, 0);
    }

    void draw(const Mesh& mesh, FXMMATRIX world, CXMMATRIX projection, const View& view, bool probe, float outlineScale = 0, bool opaqueCoverage = false)
    {
        Constants c{};
        XMStoreFloat4x4(&c.projection, projection);
        XMStoreFloat4x4(&c.world, world);
        XMVECTOR determinant;
        const auto inverse = XMMatrixInverse(&determinant, world);
        const float det = XMVectorGetX(determinant);
        const bool invertWinding = det < 0;
        XMStoreFloat4x4(&c.normal, det != 0 && std::isfinite(det) ? XMMatrixTranspose(inverse) : world);
        c.color = mesh.color;
        const float shading = probe ? 3.f : outlineScale > 0 ? 5.f : view.unlit ? 1.f :
            mesh.toon && view.source() == Display::Textured ? 4.f : mesh.unlit ? 1.f : view.pbr ? 2.f : 0.f;
        c.material = {mesh.skin >= 0 ? 1.f : 0.f, shading, float(mesh.alpha), mesh.cutoff};
        c.factors = mesh.factors;
        if (view.gloss) c.factors.y = 1.f - view.smoothness;
        c.emission = {mesh.emission.x, mesh.emission.y, mesh.emission.z, invertWinding ? -1.f : 1.f};
        c.mapUv = {mesh.uv[0], mesh.uv[1], mesh.uv[2], mesh.uv[3]};
        c.extra = {mesh.uv[4], (mesh.textures[2] ? 1u : 0u) | (view.gloss ? 2u : 0u) |
            (mesh.textures[1] ? 4u : 0u) | (mesh.textures[3] ? 8u : 0u) | (mesh.textures[4] ? 16u : 0u) | (mesh.textures[6] ? 32u : 0u) |
            (mesh.baseAlpha ? 0u : 64u) | (opaqueCoverage ? 128u : 0u),
            unsigned(view.source()), unsigned(view.orthographic)};
        if (mesh.toon) {
            const auto& t = *mesh.toon;
            c.toonShade = {t.shade.x, t.shade.y, t.shade.z, 1};
            c.toonOutline = {t.outline.x, t.outline.y, t.outline.z, std::min(.2f, t.width * outlineScale)};
            c.toonLighting = {t.shift, t.toony, float(t.outlineMode), float(mesh.uv[5])};
        }
        std::copy(mesh.uvU.begin(), mesh.uvU.end(), c.uvU);
        std::copy(mesh.uvV.begin(), mesh.uvV.end(), c.uvV);
        const bool points = view.display == Display::Points;
        const bool wire = view.display == Display::Wireframe;
        const bool twoSided = view.faceMode == 2 || (view.faceMode == 0 && mesh.doubleSided);
        const bool transparent = mesh.alpha == Alpha::Blend && !points && !wire && !probe;
        context_->RSSetState(outlineScale > 0 ? (invertWinding ? outlineMirrored_.Get() : outlineRaster_.Get()) :
            transparent ? transparencyRaster_[(twoSided ? 0u : 2u) + unsigned(invertWinding)].Get() :
            twoSided || points || wire ? (invertWinding ? rasterTwoSidedMirrored_.Get() : raster_.Get()) :
            invertWinding ? rasterMirrored_.Get() : rasterCull_.Get());
        context_->OMSetDepthStencilState(mesh.alpha == Alpha::Blend && !points && !wire && !opaqueCoverage ?
            noDepthWrite_.Get() : nullptr, 0);
        context_->GSSetShader(points ? gsPoint_.Get() : wire ? gsWire_.Get() : nullptr, nullptr, 0);
        context_->IASetPrimitiveTopology(points ? D3D11_PRIMITIVE_TOPOLOGY_POINTLIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11SamplerState* samplerStates[MapCount]{};
        ID3D11ShaderResourceView* textures[MapCount]{};
        for (size_t i = 0; i < MapCount; ++i) {
            const auto& selected = mesh.samplers[view.nearest][i];
            samplerStates[i] = selected ? selected.Get() : sampler_.Get();
            textures[i] = mesh.textures[i] ? mesh.textures[i].Get() : white_.Get();
        }
        context_->PSSetSamplers(0, 5, samplerStates);
        context_->PSSetSamplers(6, 2, samplerStates + 5);
        context_->PSSetShaderResources(0, 5, textures);
        context_->PSSetShaderResources(9, 1, textures + 5);
        context_->PSSetShaderResources(15, 1, textures + 6);
        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &c, 0, 0);
        constexpr UINT stride = sizeof(Vertex), offset = 0;
        context_->IASetVertexBuffers(0, 1, mesh.vertices.GetAddressOf(), &stride, &offset);
        if (points) {
            context_->Draw(mesh.vertexCount, 0);
        } else {
            const bool reduced = mesh.lod && !wire && std::max(sceneWidth_, sceneHeight_) <= 768;
            context_->IASetIndexBuffer(reduced ? mesh.lod.Get() : mesh.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
            context_->DrawIndexed(reduced ? mesh.lodCount : mesh.count, 0, 0);
        }
    }

    ComPtr<ID3D11ShaderResourceView> texture(const void* pixels, UINT width, UINT height, bool color, bool mips)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = color ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (mips) {
            desc.MipLevels = 0;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
            desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        }
        D3D11_SUBRESOURCE_DATA data{pixels, width * 4, 0};
        ComPtr<ID3D11Texture2D> image;
        ComPtr<ID3D11ShaderResourceView> result;
        check(device_->CreateTexture2D(&desc, mips ? nullptr : &data, &image), "Create material texture");
        check(device_->CreateShaderResourceView(image.Get(), nullptr, &result), "Create material texture view");
        if (mips) {
            context_->UpdateSubresource(image.Get(), 0, nullptr, pixels, width * 4, 0);
            context_->GenerateMips(result.Get());
        }
        return result;
    }

    ComPtr<ID3D11SamplerState> sampler(unsigned u, unsigned v, bool nearest = false)
    {
        const auto address = [](unsigned mode) {
            if (mode == 33071) return D3D11_TEXTURE_ADDRESS_CLAMP;
            if (mode == 33648) return D3D11_TEXTURE_ADDRESS_MIRROR;
            return D3D11_TEXTURE_ADDRESS_WRAP;
        };
        D3D11_SAMPLER_DESC desc{};
        desc.Filter = nearest ? D3D11_FILTER_MIN_MAG_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        desc.AddressU = address(u);
        desc.AddressV = address(v);
        desc.AddressW = address(u);
        desc.MaxLOD = D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> result;
        check(device_->CreateSamplerState(&desc, &result), "Create sampler");
        return result;
    }

    void createPipeline()
    {
        check(device_->CreateVertexShader(vsMainCode, sizeof(vsMainCode), nullptr, &vs_), "CreateVertexShader");
        check(device_->CreatePixelShader(psMainCode, sizeof(psMainCode), nullptr, &ps_), "CreatePixelShader");
        check(device_->CreatePixelShader(psTransparentCode, sizeof(psTransparentCode), nullptr, &psTransparent_), "Create transparent pixel shader");
        check(device_->CreatePixelShader(psResolveTransparencyCode, sizeof(psResolveTransparencyCode), nullptr,
            &psResolveTransparency_), "Create transparency resolve shader");
        check(device_->CreateGeometryShader(gsWireCode, sizeof(gsWireCode), nullptr, &gsWire_), "Create wireframe shader");
        check(device_->CreateGeometryShader(gsPointCode, sizeof(gsPointCode), nullptr, &gsPoint_), "Create points shader");
        check(device_->CreateVertexShader(vsComposeCode, sizeof(vsComposeCode), nullptr, &vsCompose_), "Create composition vertex shader");
        check(device_->CreatePixelShader(psComposeCode, sizeof(psComposeCode), nullptr, &psCompose_), "Create composition pixel shader");
        check(device_->CreatePixelShader(psAreaCode, sizeof(psAreaCode), nullptr, &psArea_), "Create area resolve");
        check(device_->CreatePixelShader(psAreaLinearCode, sizeof(psAreaLinearCode), nullptr, &psAreaLinear_), "Create linear area resolve");
        check(device_->CreatePixelShader(psFxaaCode, sizeof(psFxaaCode), nullptr, &psFxaa_), "Create FXAA pixel shader");
        check(device_->CreatePixelShader(psTaaCode, sizeof(psTaaCode), nullptr, &psTaa_), "Create TAA pixel shader");
        check(device_->CreatePixelShader(psMaskCode, sizeof(psMaskCode), nullptr, &psMask_), "Create input coverage shader");
        check(device_->CreatePixelShader(psMaskFxaaCode, sizeof(psMaskFxaaCode), nullptr, &psMaskFxaa_), "Create FXAA coverage shader");
        check(device_->CreatePixelShader(psSmaaEdgeCode, sizeof(psSmaaEdgeCode), nullptr, &psSmaaEdge_), "Create psSmaaEdge");
        check(device_->CreatePixelShader(psSmaaWeightCode, sizeof(psSmaaWeightCode), nullptr, &psSmaaWeight_), "Create psSmaaWeight");
        check(device_->CreatePixelShader(psSmaaBlendCode, sizeof(psSmaaBlendCode), nullptr, &psSmaaBlend_), "Create psSmaaBlend");
        check(device_->CreatePixelShader(psAccumulateCode, sizeof(psAccumulateCode), nullptr, &psAccumulate_), "Create psAccumulate");
        check(device_->CreatePixelShader(psBloomCode, sizeof(psBloomCode), nullptr, &psBloom_), "Create psBloom");
        check(device_->CreatePixelShader(psCellsCode, sizeof(psCellsCode), nullptr, &psCells_), "Create psCells");
        check(device_->CreatePixelShader(psClassicCode, sizeof(psClassicCode), nullptr, &psClassic_), "Create psClassic");
        check(device_->CreatePixelShader(psAsciiCode, sizeof(psAsciiCode), nullptr, &psAscii_), "Create psAscii");
        const D3D11_INPUT_ELEMENT_DESC elements[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, UINT(offsetof(Vertex, uv)), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, UINT(offsetof(Vertex, joints)), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, UINT(offsetof(Vertex, weights)), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, UINT(offsetof(Vertex, uv1)), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, UINT(offsetof(Vertex, tint)), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, UINT(offsetof(Vertex, tangent)), D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        check(device_->CreateInputLayout(elements, UINT(std::size(elements)), vsMainCode, sizeof(vsMainCode),
            &layout_), "CreateInputLayout");
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(Constants);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device_->CreateBuffer(&desc, nullptr, &constants_), "Create constant buffer");
        desc.ByteWidth = sizeof(SceneConstants);
        check(device_->CreateBuffer(&desc, nullptr, &sceneConstants_), "Create lighting constant buffer");
        desc.ByteWidth = sizeof(XMFLOAT4);
        check(device_->CreateBuffer(&desc, nullptr, &temporal_), "Create temporal constant buffer");
        static_assert(MaxJoints * sizeof(XMFLOAT4X4) <= D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16);
        desc.ByteWidth = MaxJoints * sizeof(XMFLOAT4X4);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        check(device_->CreateBuffer(&desc, nullptr, &skinConstants_), "Create skin constant buffer");
        D3D11_RASTERIZER_DESC raster{};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        raster.FrontCounterClockwise = TRUE;
        check(device_->CreateRasterizerState(&raster, &raster_), "CreateRasterizerState");
        raster.FrontCounterClockwise = FALSE;
        check(device_->CreateRasterizerState(&raster, &rasterTwoSidedMirrored_), "Create mirrored two-sided rasterizer");
        raster.CullMode = D3D11_CULL_BACK;
        raster.FrontCounterClockwise = TRUE;
        check(device_->CreateRasterizerState(&raster, &rasterCull_), "Create culling state");
        raster.FrontCounterClockwise = FALSE;
        check(device_->CreateRasterizerState(&raster, &rasterMirrored_), "Create mirrored culling state");
        raster.CullMode = D3D11_CULL_FRONT;
        check(device_->CreateRasterizerState(&raster, &outlineMirrored_), "Create mirrored outline state");
        raster.FrontCounterClockwise = TRUE;
        check(device_->CreateRasterizerState(&raster, &outlineRaster_), "Create outline state");
        // The small constant bias stabilizes near-coplanar transparent overlays
        // against the opaque depth buffer, without moving model geometry.
        raster.DepthBias = -2;
        for (unsigned i = 0; i < transparencyRaster_.size(); ++i) {
            raster.CullMode = i < 2 ? D3D11_CULL_NONE : D3D11_CULL_BACK;
            raster.FrontCounterClockwise = (i & 1) == 0;
            check(device_->CreateRasterizerState(&raster, &transparencyRaster_[i]), "Create transparent raster state");
        }
        D3D11_BLEND_DESC blend{};
        auto& rt = blend.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        check(device_->CreateBlendState(&blend, &blend_), "CreateBlendState");
        blend.IndependentBlendEnable = TRUE;
        for (unsigned i = 0; i < 2; ++i) {
            blend.RenderTarget[i] = rt;
            blend.RenderTarget[i].DestBlend = D3D11_BLEND_ONE;
            blend.RenderTarget[i].DestBlendAlpha = D3D11_BLEND_ONE;
        }
        auto& reveal = blend.RenderTarget[2];
        reveal = rt;
        reveal.SrcBlend = D3D11_BLEND_ZERO;
        reveal.DestBlend = D3D11_BLEND_INV_SRC_COLOR;
        reveal.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
        check(device_->CreateBlendState(&blend, &transparencyBlend_), "Create transparency accumulation blend state");
        D3D11_DEPTH_STENCIL_DESC depth{};
        depth.DepthEnable = TRUE;
        depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        depth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        check(device_->CreateDepthStencilState(&depth, &noDepthWrite_), "Create transparent depth state");
        sampler_ = sampler(10497, 10497);
        clamp_ = sampler(33071, 33071);
        constexpr UINT white = ~0u;
        white_ = texture(&white, 1, 1, true, false);
    }

    void createProbe()
    {
        const Vertex points[] = {
            {{-.52f,-.5f,.5f},{0,0,1},{0,1}}, {{.52f,-.5f,.5f},{0,0,1},{1,1}},
            {{.52f,.5f,.5f},{0,0,1},{1,0}}, {{-.52f,.5f,.5f},{0,0,1},{0,0}},
            {{.52f,-.5f,-.5f},{1,0,0},{1,1}}, {{.52f,.5f,-.5f},{1,0,0},{1,0}},
            {{-.52f,-.5f,-.5f},{0,0,-1},{0,1}}, {{-.52f,.5f,-.5f},{0,0,-1},{0,0}},
        };
        const UINT order[] = {0,1,2,0,2,3, 1,4,5,1,5,2, 4,6,7,4,7,5,
            6,0,3,6,3,7, 3,2,5,3,5,7, 6,4,1,6,1,0};
        block_.vertices = buffer(points, UINT(std::size(points)), D3D11_BIND_VERTEX_BUFFER);
        block_.indices = buffer(order, UINT(std::size(order)), D3D11_BIND_INDEX_BUFFER);
        block_.count = UINT(std::size(order));
        block_.color = {0.08f, 0.78f, 0.96f, 1};

        const Vertex strip[] = {
            {{-.83f,-.81f,0},{0,0,1},{0,0}}, {{.83f,-.81f,0},{0,0,1},{0,0}},
            {{.83f,-.66f,0},{0,0,1},{0,0}}, {{-.83f,-.66f,0},{0,0,1},{0,0}},
        };
        edge_.vertices = buffer(strip, UINT(std::size(strip)), D3D11_BIND_VERTEX_BUFFER);
        edge_.indices = buffer(order, 6, D3D11_BIND_INDEX_BUFFER);
        edge_.count = 6;
        edge_.alpha = Alpha::Blend;
        edge_.color = {1, 0.25f, 0.05f, 0.45f};
    }

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<IDXGISwapChain2> swapScaling_;
    ComPtr<ID3D11Query> clockQuery_;
    std::array<ComPtr<ID3D11Query>, 4> stamps_;
    unsigned long long pendingFrame_ = 0;
    bool timing_ = false;
    std::unique_ptr<void, decltype(&CloseHandle)> frameReady_{nullptr, CloseHandle};
    ComPtr<IDCompositionDevice> composition_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<ID3D11RenderTargetView> renderTarget_;
    ColorImage scene_, reduced_, emission_, cells_;
    ColorImage transparentAccum_, transparentGlow_, transparentReveal_;
    UINT cols_ = 0, rows_ = 0, glyphHeight_ = 0, bloomDivisor_ = 0, blurW_ = 0, blurH_ = 0;
    std::array<ColorImage, 2> blur_;
    std::array<ColorImage, 3> smaa_;
    ComPtr<ID3D11ShaderResourceView> area_, search_;
    bool hasEmission_ = false, hasTransparency_ = false, ascii_ = false;
    ComPtr<ID3D11Texture2D> maskSurface_, maskReadback_;
    ComPtr<ID3D11RenderTargetView> maskTarget_;
    UINT maskWidth_ = 0, maskHeight_ = 0;
    bool maskPending_ = false;
    ComPtr<ID3D11DepthStencilState> noDepthWrite_;
    ComPtr<ID3D11DepthStencilView> depthTarget_;
    ComPtr<ID3D11VertexShader> vs_, vsCompose_;
    ComPtr<ID3D11PixelShader> ps_, psCompose_, psFxaa_, psTaa_, psArea_, psAreaLinear_;
    ComPtr<ID3D11PixelShader> psTransparent_, psResolveTransparency_;
    ComPtr<ID3D11PixelShader> psMask_, psMaskFxaa_, psAccumulate_, psBloom_, psClassic_, psAscii_, psCells_;
    ComPtr<ID3D11PixelShader> psSmaaEdge_, psSmaaWeight_, psSmaaBlend_;
    ComPtr<ID3D11GeometryShader> gsPoint_, gsWire_;
    ComPtr<ID3D11InputLayout> layout_;
    ComPtr<ID3D11Buffer> constants_, skinConstants_, sceneConstants_, temporal_;
    ComPtr<ID3D11RasterizerState> raster_, rasterCull_, rasterMirrored_, rasterTwoSidedMirrored_, outlineRaster_, outlineMirrored_;
    std::array<ComPtr<ID3D11RasterizerState>, 4> transparencyRaster_;
    ComPtr<ID3D11BlendState> blend_, transparencyBlend_;
    ComPtr<ID3D11SamplerState> sampler_, clamp_;
    ComPtr<ID3D11ShaderResourceView> white_, brdf_;
    GpuEnvironment environment_;
    Mesh block_, edge_;
    std::vector<Mesh> meshes_;
    std::vector<const Mesh*> blended_;
    std::vector<Transform> transforms_;
    std::vector<XMFLOAT4X4> globals_;
    const Model* posed_ = nullptr;
    float poseTime_ = -1;
    int poseClip_ = -1;
    unsigned width_ = 0, height_ = 0, sceneWidth_ = 0, sceneHeight_ = 0;
    UINT bufferWidth_ = 0, bufferHeight_ = 0, canvasWidth_ = 0, canvasHeight_ = 0;
    UINT outputWidth_ = 0, outputHeight_ = 0;
    ID3D11ShaderResourceView* lastScene_ = nullptr;
    std::unique_ptr<Cmaa2> cmaa_;
    std::array<ColorImage, 2> history_;
    Antialiasing aaMode_ = Antialiasing::Off;
    bool canCmaa_ = false;
    unsigned taaSamples_ = 0, taaPhase_ = 0, historyIndex_ = 0;
};
}

namespace {
struct ComScope {
    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComScope() { if (SUCCEEDED(result)) CoUninitialize(); }
};

std::string narrow(const std::wstring& text)
{
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()),
        nullptr, 0, nullptr, nullptr);
    std::string result(size_t(size), '\0');
    if (size) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()),
        result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring graphicsMessage(const GraphicsError& e)
{
    wchar_t code[16]{};
    swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(e.code));
    return L"Graphics failure: " + std::wstring(e.operation, e.operation + strlen(e.operation)) +
        L" (" + code + L"). Show the view or refresh the skin to retry.";
}

int findClip(const std::vector<std::wstring>& clips, const std::wstring& selection)
{
    if (selection.empty()) return clips.empty() ? -1 : 0;
    for (size_t i = 0; i < clips.size(); ++i)
        if (std::to_wstring(i) == selection) return int(i);
    for (size_t i = 0; i < clips.size(); ++i)
        if (clips[i] == selection) return int(i);
    return -2;
}

bool deviceLost(HRESULT code)
{
    return code == DXGI_ERROR_DEVICE_REMOVED || code == DXGI_ERROR_DEVICE_RESET ||
        code == DXGI_ERROR_DEVICE_HUNG;
}
}

RenderWorker::RenderWorker(HWND window, std::filesystem::path diagnostics, std::filesystem::path blender)
    : blender_(std::move(blender)), window_(window)
{
    if (!wake_) throw std::runtime_error("Cannot create the renderer wake event.");
    thread_ = std::thread([this, window, diagnostics = std::move(diagnostics)] { run(window, diagnostics); });
    try {
        loader_ = std::thread([this] { load(); });
    } catch (...) {
        stop();
        throw;
    }
}

RenderWorker::~RenderWorker() { stop(); }

void RenderWorker::stop()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        ++latest_;
        ++latestEnvironment_;
        request_.reset();
        environmentRequest_.reset();
    }
    SetEvent(wake_.get());
    loadChanged_.notify_one();
    if (loader_.joinable()) loader_.join();
    if (thread_.joinable()) thread_.join();
}

void RenderWorker::setView(const View& view)
{
    {
        std::lock_guard lock(mutex_);
        view_ = view;
        ++revision_;
    }
    SetEvent(wake_.get());
}

void RenderWorker::armPicking(bool armed)
{
    if (picking_.exchange(armed) == armed) return;
    pickNow_.store(armed && !coverage_.load());
    if (armed) SetEvent(wake_.get());
}

void RenderWorker::requestModel(std::filesystem::path path, std::wstring clip)
{
    {
        std::lock_guard lock(mutex_);
        const auto id = ++latest_;
        request_ = Request{id, std::move(path), std::move(clip)};
        status_ = (lowerExtension(request_->path) == L".blend" ? L"Converting " : L"Loading ") +
            request_->path.filename().wstring();
    }
    loadChanged_.notify_one();
    SetEvent(wake_.get());
}

GpuState RenderWorker::gpuState()
{
    std::lock_guard lock(mutex_);
    return gpu_;
}

Selection RenderWorker::selection()
{
    std::lock_guard lock(mutex_);
    return active_;
}

bool RenderWorker::selectClip(const std::wstring& selection)
{
    std::lock_guard lock(mutex_);
    const int clip = findClip(active_.clips, selection);
    if (clip < 0 || !active_.id) return false;
    if (active_.clip != clip) {
        active_.clip = clip;
        ++revision_;
        SetEvent(wake_.get());
    }
    PostMessageW(window_, RenderNotice, 0, 0);
    return true;
}

void RenderWorker::requestEnvironment(std::wstring name)
{
    {
        std::lock_guard lock(mutex_);
        const auto id = ++latestEnvironment_;
        environmentRequest_ = EnvironmentJob{id, std::move(name), {}, {}};
        environmentStatus_ = L"Preparing environment";
    }
    loadChanged_.notify_one();
    SetEvent(wake_.get());
}

std::wstring RenderWorker::environment()
{
    std::lock_guard lock(mutex_);
    return activeEnvironment_;
}

std::wstring RenderWorker::status()
{
    std::lock_guard lock(mutex_);
    return environmentStatus_.empty() ? status_ : status_ + L" | " + environmentStatus_;
}

// Called with mutex_ held. Only a committed selection can replace a live watch.
// Keep watching a failed initial restore so that fixing the file recovers the viewer.
void RenderWorker::finishRequest(const Completion& result, bool installed)
{
    settled_ = result.id;
    if (result.stamp && (installed || !active_.id || result.path == active_.path))
        watch_ = Watch{result.path, *result.stamp};
    else if (installed)
        watch_.reset();
    loadChanged_.notify_one();
}

void RenderWorker::waitForRequest(std::unique_lock<std::mutex>& lock)
{
    using namespace std::chrono_literals;
    const auto ready = [&] { return stopping_ || request_ || environmentRequest_; };
    while (!ready()) {
        // Do not race a user selection that is waiting for GPU upload.
        if (!watch_ || settled_ != latest_) {
            loadChanged_.wait(lock);
            continue;
        }
        const auto id = settled_;
        const auto path = watch_->path;
        if (loadChanged_.wait_for(lock, 300ms, ready)) return;
        lock.unlock();
        const auto next = blendStamp(path);
        lock.lock();
        if (ready() || id != latest_ || next == watch_->attempted) continue;
        // Blender may rename the old file to .blend1 and then replace it.
        if (loadChanged_.wait_for(lock, 350ms, ready)) return;
        lock.unlock();
        const auto stable = blendStamp(path);
        lock.lock();
        if (ready() || id != latest_ || stable != next) continue;
        request_ = Request{++latest_, path, active_.clip >= 0 ? active_.clips[active_.clip] : L""};
        status_ = L"Updating " + path.filename().wstring();
        PostMessageW(window_, RenderNotice, 0, 0);
    }
}

void RenderWorker::load()
{
    const ComScope com;
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        waitForRequest(lock);
        if (stopping_) return;
        if (!request_) {
            auto job = std::move(*environmentRequest_);
            environmentRequest_.reset();
            lock.unlock();
            try {
                if (job.name != L"None") {
                    job.data = std::make_unique<Environment>(::prepareEnvironment(job.name, latestEnvironment_, job.id));
                    (void)brdfLookup();
                }
            } catch (const SupersededLoad&) {
            } catch (const std::exception& e) {
                job.data.reset();
                const std::string message(e.what());
                job.error = std::wstring(message.begin(), message.end());
            }
            lock.lock();
            if (!stopping_ && job.id == latestEnvironment_) {
                environmentCompletion_ = std::move(job);
                SetEvent(wake_.get());
            }
            continue;
        }
        auto request = std::move(*request_);
        request_.reset();
        lock.unlock();

        Completion result{request.id, nullptr, std::move(request.path), {}, -1, {}, 0, {}};
        bool edited = false;
        const auto start = Clock::now();
        try {
            if (FAILED(com.result)) throw std::runtime_error("Cannot initialize COM for image decoding.");
            if (lowerExtension(result.path) == L".blend") {
                result.stamp = blendStamp(result.path);
                result.model = std::make_unique<Model>(
                    readBlend(result.path, blender_, *result.stamp, latest_, request.id));
            } else {
                result.model = std::make_unique<Model>(readModel(result.path, latest_, request.id));
            }
            // Preserve material boundaries, UV seams and original skinned vertices.
            for (auto& part : result.model->parts) {
                if (latest_.load() != request.id) throw SupersededLoad{};
                if (part.indices.size() < 30000 || part.indices.size() > 1500000 ||
                    part.vertices.size() > 300000 || part.alpha != Alpha::Opaque) continue;
                constexpr float weights[] = {.12f, .12f, .12f, .35f, .35f};
                std::vector<unsigned> simplified(part.indices.size());
                const size_t count = meshopt_simplifyWithAttributes(simplified.data(),
                    part.indices.data(), part.indices.size(), &part.vertices.front().position.x,
                    part.vertices.size(), sizeof(Vertex), &part.vertices.front().normal.x, sizeof(Vertex),
                    weights, std::size(weights), nullptr, part.indices.size() / 2, .002f,
                    meshopt_SimplifyLockBorder, nullptr);
                if (count && count < part.indices.size() * 9 / 10)
                    part.lodIndices.assign(simplified.begin(), simplified.begin() + count);
            }
            for (const auto& clip : result.model->clips) result.clips.push_back(clip.name);
            result.clip = findClip(result.clips, request.clip);
            // The saved project may no longer contain the previously playing action.
            if (result.stamp && result.clip < -1) result.clip = findClip(result.clips, L"");
            if (result.clip < -1) throw std::runtime_error("Animation clip was not found.");
        } catch (const BlendChanged&) {
            edited = true;
        } catch (const SupersededLoad&) {
        } catch (const std::exception& e) {
            result.model.reset();
            result.error = e.what();
        } catch (...) {
            result.model.reset();
            result.error = "Unexpected model loader failure.";
        }
        result.milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start).count();

        if (result.stamp && (edited || blendStamp(result.path) != *result.stamp)) {
            // Discard a conversion raced by another save, including on the first load.
            result.model.reset();
            lock.lock();
            if (!stopping_ && request.id == latest_) {
                request.path = std::move(result.path);
                request_ = std::move(request);
                loadChanged_.wait_for(lock, std::chrono::milliseconds(350),
                    [&] { return stopping_ || result.id != latest_; });
            }
            continue;
        }

        lock.lock();
        std::optional<Completion> retired;
        if (!stopping_ && request.id == latest_) {
            retired.swap(completion_);
            completion_ = std::move(result);
            SetEvent(wake_.get());
        }
        lock.unlock();
        retired.reset();
        result.model.reset();
        lock.lock();
    }
}

void RenderWorker::run(HWND window, const std::filesystem::path& diagnostics)
{
    const ComScope com;
    const auto start = Clock::now();
    std::ofstream trace;
    if (!diagnostics.empty()) {
        trace.open(diagnostics, std::ios::app);
        trace << std::setprecision(12);
    }
    const std::unique_ptr<void, decltype(&CloseHandle)> timer{
        CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_MODIFY_STATE | SYNCHRONIZE), CloseHandle};
    auto log = [&](const char* event, auto... fields) {
        if (trace) {
            trace << event << ',' << GetCurrentProcessId() << ','
                  << std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            ((trace << ',' << fields), ...);
            trace << '\n';
        }
    };
    LARGE_INTEGER tick{}, frequency{};
    QueryPerformanceCounter(&tick);
    QueryPerformanceFrequency(&frequency);
    log("start", tick.QuadPart, frequency.QuadPart);

    std::unique_ptr<Renderer> renderer;
    std::unique_ptr<Model> model;
    std::unique_ptr<Environment> environment;
    std::uint64_t modelId = 0, pendingFirst = 0;
    unsigned long long observed = 0, frames = 0, draws = 0, presents = 0, errors = 0, skipped = 0;
    auto last = start, due = start, nextPick = start;
    bool moving = false, dirty = false, retryUsed = false;
    bool lastPlay = false;
    float lastSpin = 0, lastSpeed = 1, yaw = 0, pitch = 0;
    int clip = -1;
    std::optional<std::array<unsigned, 5>> aaTrace;
    std::optional<std::array<unsigned, 4>> surfaceTrace;
    std::array<unsigned, 3> canvasTrace{};
    unsigned previousRate = 0;
    bool rest = false, cameraInitialized = false;
    double angle = 0, time = 0;
    std::unique_lock lock(mutex_);
    try {
        while (!stopping_) {
            const auto signal = [&] {
                return stopping_ || revision_ != observed || pickNow_.load() ||
                    (completion_ && (view_.visible || !completion_->model || completion_->id != latest_)) ||
                    (environmentCompletion_ && (view_.visible || !environmentCompletion_->data ||
                        environmentCompletion_->id != latestEnvironment_));
            };
            if (!signal()) {
                const bool idle = (!moving && !dirty) || !view_.visible;
                const auto remaining = due - Clock::now();
                if (idle || remaining > Clock::duration::zero()) {
                    const bool pending = renderer && renderer->coveragePending() && view_.visible;
                    lock.unlock();
                    if (idle) {
                        if (trace) trace.flush();
                        WaitForSingleObject(wake_.get(), pending ? 4 : INFINITE);
                    } else {
                        LARGE_INTEGER delay{};
                        delay.QuadPart = -std::max<long long>(1,
                            std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count() / 100);
                        if (timer && SetWaitableTimer(timer.get(), &delay, 0, nullptr, nullptr, FALSE)) {
                            const HANDLE signals[] = {wake_.get(), timer.get()};
                            WaitForMultipleObjects(2, signals, FALSE, INFINITE);
                        } else {
                            const auto ms = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();
                            WaitForSingleObject(wake_.get(), DWORD(ms));
                        }
                    }
                    lock.lock();
                    if (!signal() && (idle || Clock::now() < due) &&
                        !(renderer && renderer->coveragePending() && view_.visible)) continue;
                }
            }
            if (stopping_) break;
            auto view = view_;
            if (view.display == Display::Ascii && view.vertexColor) {
                view.unlit = true;
                view.pbr = false;
            }
            if (previousRate != view.fps) {
                previousRate = view.fps;
                due = Clock::now();
            }
            if (view.fps == StillFps) {
                view.spin = 0;
                view.play = view.damping = false;
                view.onDemand = true;
                view.fps = 0;
            }
            int clipSelection = active_.clip;
            if (observed != revision_) {
                observed = revision_;
                dirty = true;
                retryUsed = false;
            }
            std::optional<Completion> completion;
            if (completion_ && (view.visible || !completion_->model || completion_->id != latest_))
                completion.swap(completion_);
            if (completion && completion->id != latest_) {
                lock.unlock();
                completion.reset();
                lock.lock();
                if (stopping_ || revision_ != observed) continue;
            }
            if (completion && !completion->model) {
                finishRequest(*completion, false);
                ++errors;
                log("load_error", completion->id, completion->milliseconds, completion->error);
                status_ = L"Load failed: " + std::wstring(completion->error.begin(), completion->error.end());
                PostMessageW(window_, RenderNotice, 0, 0);
                completion.reset();
            }
            std::optional<EnvironmentJob> env;
            if (environmentCompletion_ && (view.visible || !environmentCompletion_->data ||
                    environmentCompletion_->id != latestEnvironment_)) env.swap(environmentCompletion_);
            if (env && env->id != latestEnvironment_) env.reset();
            if (env && !env->error.empty()) {
                log("env_error", env->id, narrow(env->error));
                environmentStatus_ = L"Environment failed: " + env->error;
                PostMessageW(window_, RenderNotice, 0, 0);
                env.reset();
            }
            const bool switchingGpu = renderer && gpu_.requested != view.gpu;
            if (!view.visible) {
                coverage_.store({});
                pickNow_.store(false);
                if (env && env->name == L"None" && env->id == latestEnvironment_) {
                    if (renderer) renderer->installEnvironment({});
                    environment.swap(env->data);
                    activeEnvironment_ = env->name;
                    environmentStatus_.clear();
                    log("env_ready", env->id);
                    PostMessageW(window_, RenderNotice, 0, 0);
                }
                lastSpin = 0;
                lastPlay = false;
                cameraInitialized = false;
                dirty = moving = false;
                due = Clock::now();
                if (!switchingGpu) continue;
            }

            lock.unlock();
            try {
                if (!renderer || switchingGpu) {
                    GpuState state;
                    state.requested = view.gpu;
                    auto selected = enumerateGpus(state);
                    // A composition target is unique per HWND. Release the old
                    // device before uploading the retained CPU scene to the new one.
                    renderer.reset();
                    coverage_.store({});
                    const auto create = [&](IDXGIAdapter* adapter) {
                        auto next = std::make_unique<Renderer>(window, view, trace.is_open(), adapter);
                        if (model) next->install(next->prepare(*model));
                        if (environment) next->installEnvironment(next->prepareEnvironment(environment.get()));
                        return next;
                    };
                    if (selected) {
                        try {
                            renderer = create(selected.Get());
                        } catch (const GraphicsError& e) {
                            log("adapter_error", e.operation, static_cast<unsigned long>(e.code));
                        }
                    }
                    state.fallback = !renderer && view.gpu != GpuId{};
                    if (!renderer) renderer = create(nullptr);
                    state.active = renderer->adapterName;
                    log("adapter", narrow(state.active));
                    log("gpu", renderer->adapterLuid.HighPart, renderer->adapterLuid.LowPart, state.fallback);
                    if (GetModuleHandleW(L"RTSSHooks64.dll")) log("overlay_hook", "RTSSHooks64.dll");
                    aaTrace.reset();
                    surfaceTrace.reset();
                    if (switchingGpu) {
                        lastPlay = false;
                        lastSpin = 0;
                        due = Clock::now();
                    }
                    lock.lock();
                    gpu_ = std::move(state);
                    PostMessageW(window_, RenderNotice, 0, 0);
                    if (!view.visible) continue;
                    lock.unlock();
                }
                if (env) {
                    try {
                        auto gpu = renderer->prepareEnvironment(env->data.get());
                        lock.lock();
                        if (!stopping_ && env->id == latestEnvironment_) {
                            renderer->installEnvironment(std::move(gpu));
                            environment.swap(env->data);
                            activeEnvironment_ = env->name;
                            environmentStatus_.clear();
                            log("env_ready", env->id);
                            if (trace) trace.flush();
                            dirty = true;
                            PostMessageW(window_, RenderNotice, 0, 0);
                        }
                        lock.unlock();
                    } catch (const GraphicsError& e) {
                        if (deviceLost(e.code)) throw;
                        lock.lock();
                        if (env->id == latestEnvironment_) {
                            environmentStatus_ = graphicsMessage(e);
                            PostMessageW(window_, RenderNotice, 0, 0);
                        }
                        lock.unlock();
                    }
                    env.reset();
                }
                if (completion) {
                    try {
                        auto meshes = renderer->prepare(*completion->model, &latest_, completion->id);
                        lock.lock();
                        if (!stopping_ && completion->id == latest_) {
                            meshes = renderer->install(std::move(meshes));
                            model.swap(completion->model);
                            modelId = pendingFirst = completion->id;
                            finishRequest(*completion, true);
                            clipSelection = completion->clip;
                            active_ = {std::move(completion->path), std::move(completion->clips), modelId,
                                clipSelection, model->halfExtent};
                            coverage_.store({});
                            PostMessageW(window_, RenderNotice, 0, 0);
                            time = 0;
                            lastPlay = false;
                            dirty = true;
                            status_ = L"Model ready";
                            size_t original = 0, reduced = 0, emitting = 0;
                            for (const auto& part : model->parts) {
                                original += part.indices.size();
                                reduced += part.lodIndices.empty() ? part.indices.size() : part.lodIndices.size();
                                if (part.maps[size_t(Map::Emissive)].image >= 0) ++emitting;
                            }
                            log("geometry", modelId, original / 3, reduced / 3, emitting);
                            log("loaded", modelId, completion->milliseconds, model->parts.size(),
                                model->images.size(), model->clips.size());
                        }
                        lock.unlock();
                    } catch (const SupersededLoad&) {
                    } catch (const GraphicsError& e) {
                        if (deviceLost(e.code)) throw;
                        ++errors;
                        log("upload_error", completion->id, e.operation, static_cast<unsigned long>(e.code));
                        lock.lock();
                        if (completion->id == latest_) {
                            finishRequest(*completion, false);
                            status_ = graphicsMessage(e);
                            PostMessageW(window_, RenderNotice, 0, 0);
                        }
                        lock.unlock();
                    }
                    completion.reset();
                    renderer->releaseUploadResources();
                }
                if (!model && !view.probe) dirty = moving = false;
                const auto now = Clock::now();
                bool rendered = false;
                if (now >= due && (dirty || moving)) {
                    const HANDLE signals[] = {wake_.get(), renderer->frameReady()};
                    const auto ready = WaitForMultipleObjects(2, signals, FALSE, 60);
                    if (ready != WAIT_OBJECT_0 + 1) {
                        if (ready == WAIT_FAILED) {
                            const auto hr = HRESULT_FROM_WIN32(GetLastError());
                            throw GraphicsError{"Wait for swap chain", hr};
                        }
                        if (ready == WAIT_TIMEOUT) {
                            check(renderer->removedReason(), "Device removed while waiting for the swap chain");
                            // Occlusion or a stalled compositor can leave the queue full.
                            // The timed wait also lets us recover after the output wakes.
                            log("frame_wait_timeout");
                        }
                        lock.lock();
                        continue;
                    }
                    const auto frameStart = Clock::now();
                    const double elapsed = std::chrono::duration<double>(frameStart - last).count();
                    angle = std::remainder(angle - elapsed * lastSpin, 2 * XM_PI);
                    if (clip != clipSelection || rest != view.rest) {
                        time = 0;
                        log("clip", modelId, clipSelection, int(view.rest));
                        if (trace) trace.flush();
                    }
                    else if (model && clip >= 0 && lastPlay)
                        time = std::fmod(time + elapsed * lastSpeed, model->clips[clip].duration);
                    clip = clipSelection;
                    rest = view.rest;
                    last = frameStart;
                    lastSpin = view.spin;
                    lastSpeed = view.speed;
                    lastPlay = view.play && !rest && model && clip >= 0 && model->clips[clip].duration > 0;
                    float yawError = std::remainder(view.yaw - yaw, XM_2PI);
                    const bool easing = view.damping && cameraInitialized &&
                        (std::abs(yawError) > .001f || std::abs(view.pitch - pitch) > .001f);
                    if (easing) {
                        const auto weight = float(1 - std::exp(-std::clamp(elapsed, .001, .06) * 18));
                        yaw = std::remainder(yaw + yawError * weight, XM_2PI);
                        pitch += (view.pitch - pitch) * weight;
                    } else {
                        yaw = view.yaw;
                        pitch = view.pitch;
                    }
                    cameraInitialized = true;
                    view.pitch = pitch;
                    const bool freeOrbit = easing || view.orbiting;
                    const bool motion = freeOrbit || lastSpin != 0 || lastPlay;
                    moving = !view.onDemand || lastSpin != 0 || lastPlay || easing;
                    const float outputLimit = view.renderScale;
                    // Keep Standard cells anchored across orbit and damping transitions.
                    if (model && view.autoLength) projectBounds(view, *model, float(angle) + yaw,
                        freeOrbit || (view.display == Display::Ascii && !view.classic()));
                    if (view.adaptive && motion) {
                        view.renderScale = std::clamp(view.renderScale * .65f, .25f, .85f);
                        if (view.antialiasing == Antialiasing::Ssaa2) view.antialiasing = Antialiasing::Fxaa;
                    }
                    renderer->resize(view, outputLimit);
                    const std::array canvas{view.autoLength, view.canvasWidth, view.canvasHeight};
                    if (canvasTrace != canvas) {
                        canvasTrace = canvas;
                        if (view.autoLength && model)
                            PostMessageW(window_, CropNotice, view.autoLength, MAKELPARAM(view.canvasWidth, view.canvasHeight));
                        log("canvas", view.canvasWidth, view.canvasHeight);
                    }
                    const auto [renderWidth, renderHeight] = renderer->renderSize();
                    const auto [outputWidth, outputHeight] = renderer->outputSize();
                    const std::array surface{view.width, view.height, outputWidth, outputHeight};
                    if (surfaceTrace != surface) {
                        surfaceTrace = surface;
                        log("surface", view.width, view.height, outputWidth, outputHeight);
                    }
                    const std::array requested{unsigned(view.antialiasing), unsigned(renderer->antialiasing()),
                        1u, renderWidth, renderHeight};
                    if (aaTrace != requested) {
                        aaTrace = requested;
                        resolution_.store({renderWidth, renderHeight});
                        log("aa", requested[0], requested[1], requested[2], renderWidth, renderHeight);
                    }
                    const auto period = view.fps ? std::chrono::duration_cast<Clock::duration>(
                        std::chrono::duration<double>(1.0 / view.fps)) : Clock::duration::zero();
                    due = std::max(due + period, frameStart + period / 2);
                    ++frames;
                    if (trace.is_open()) renderer->startTiming(frames, log);
                    const HRESULT hr = renderer->frame(view, float(angle) + yaw, model.get(),
                        rest ? -1 : clip, float(time), draws, dirty, motion);
                    moving |= !motion && renderer->temporalPending();
                    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
                        ++skipped;
                        dirty = true;
                        log("busy", frames, draws);
                    } else {
                        check(hr, "Present");
                        dirty = false;
                        if (hr == S_OK) {
                            rendered = true;
                            ++presents;
                            presented_.store(presents, std::memory_order_relaxed);
                            log("present", frames, presents, view.width, view.height,
                                std::chrono::duration<double, std::milli>(Clock::now() - frameStart).count(),
                                draws, modelId, time);
                            if (pendingFirst) {
                                log("first_model_present", pendingFirst);
                                pendingFirst = 0;
                                if (trace) trace.flush();
                            }
                        } else {
                            log("present_status", static_cast<unsigned long>(hr));
                        }
                    }
                    lock.lock();
                    if ((latest_ == 0 || modelId == latest_) && !dirty && hr == S_OK) {
                        const wchar_t* label = model ? L"Model displayed" : L"Presented";
                        if (status_ != label) {
                            status_ = label;
                            PostMessageW(window_, RenderNotice, 0, 0);
                        }
                    }
                    lock.unlock();
                }
                const bool requestedPick = pickNow_.exchange(false);
                const bool armed = picking_.load();
                try {
                    if (renderer->coveragePending()) {
                        if (auto mask = renderer->pollCoverage()) coverage_.store(std::move(mask));
                    }
                    if ((rendered && !moving) || (armed && (requestedPick || (rendered && now >= nextPick)))) {
                        renderer->requestCoverage();
                        nextPick = Clock::now() + std::chrono::milliseconds(42);
                    } else if (rendered && !armed && coverage_.load()) {
                        coverage_.store({});
                    }
                } catch (const GraphicsError& e) {
                    coverage_.store({});
                    if (deviceLost(e.code)) throw;
                    log("coverage_error", e.operation, static_cast<unsigned long>(e.code));
                }
                lock.lock();
            } catch (const GraphicsError& e) {
                if (lock.owns_lock()) lock.unlock();
                ++errors;
                log("graphics_error", e.operation, static_cast<unsigned long>(e.code));
                renderer.reset();
                coverage_.store({});
                dirty = deviceLost(e.code) && !retryUsed;
                retryUsed = true;
                due = Clock::now() + std::chrono::milliseconds(80);
                lastPlay = moving = false;
                lastSpin = 0;
                lock.lock();
                gpu_.active.clear();
                if (completion && completion->model && completion->id == latest_ && dirty)
                    completion_ = std::move(completion);
                if (env && env->id == latestEnvironment_ && dirty)
                    environmentCompletion_ = std::move(env);
                status_ = graphicsMessage(e);
                PostMessageW(window_, RenderNotice, 0, 0);
            }
        }
    } catch (const std::exception& e) {
        if (!lock.owns_lock()) lock.lock();
        status_ = L"Renderer stopped; check diagnostics.";
        log("error", e.what());
    }
    lock.unlock();
    renderer.reset();
    log("stop", frames, presents, errors, draws, skipped);
}
