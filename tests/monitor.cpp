#include <windows.h>
#include <winternl.h>
#include <d3d11.h>
#include <d3dkmthk.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
int sampleGpu(IDXGIFactory1* factory, int argc, wchar_t** argv)
{
    std::vector<std::pair<LUID, unsigned>> adapters;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) break;
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        D3DKMT_QUERYSTATISTICS stats{};
        stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        stats.AdapterLuid = desc.AdapterLuid;
        if (D3DKMTQueryStatistics(&stats) == 0)
            adapters.emplace_back(desc.AdapterLuid, stats.QueryResult.AdapterInformation.NodeCount);
    }
    for (int i = 2; i < argc; ++i) {
        const auto pid = std::stoul(argv[i]);
        std::unique_ptr<void, decltype(&CloseHandle)> process{
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle};
        std::cout << pid;
        if (process) {
            for (const auto& [luid, nodes] : adapters) {
                for (unsigned node = 0; node < nodes; ++node) {
                    D3DKMT_QUERYSTATISTICS stats{};
                    stats.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
                    stats.AdapterLuid = luid;
                    stats.hProcess = process.get();
                    stats.QueryProcessNode.NodeId = node;
                    if (D3DKMTQueryStatistics(&stats) == 0)
                        std::cout << ',' << stats.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
                    else
                        std::cout << ",NA";
                }
            }
        }
        std::cout << '\n';
    }
    return 0;
}

int capture(IDXGIFactory1* factory, int x, int y, int size, int seconds)
{
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput1> output;
    RECT rect{};
    for (UINT ai = 0; !output; ++ai) {
        if (factory->EnumAdapters1(ai, adapter.ReleaseAndGetAddressOf()) != S_OK) break;
        for (UINT oi = 0;; ++oi) {
            ComPtr<IDXGIOutput> current;
            if (adapter->EnumOutputs(oi, &current) != S_OK) break;
            DXGI_OUTPUT_DESC desc{};
            if (current->GetDesc(&desc) == S_OK && desc.Rotation == DXGI_MODE_ROTATION_IDENTITY &&
                x >= desc.DesktopCoordinates.left && x + size <= desc.DesktopCoordinates.right &&
                y >= desc.DesktopCoordinates.top && y + size <= desc.DesktopCoordinates.bottom) {
                if (FAILED(current.As(&output))) return 2;
                rect = desc.DesktopCoordinates;
                break;
            }
        }
    }
    if (!output) return 3;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) return 4;
    ComPtr<IDXGIOutputDuplication> duplication;
    hr = output->DuplicateOutput(device.Get(), &duplication);
    if (FAILED(hr)) {
        std::cerr << "DuplicateOutput 0x" << std::hex << static_cast<unsigned long>(hr) << '\n';
        return 5;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = UINT(size);
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return 6;
    const UINT left = UINT(x - rect.left), top = UINT(y - rect.top);
    const D3D11_BOX crop{left, top, 0, left + UINT(size), top + UINT(size), 1};
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::cout << "frequency," << frequency.QuadPart << std::endl;
    std::uint64_t previous = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < end) {
        DXGI_OUTDUPL_FRAME_INFO frame{};
        ComPtr<IDXGIResource> resource;
        hr = duplication->AcquireNextFrame(80, &frame, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) {
            std::cerr << "AcquireNextFrame 0x" << std::hex << static_cast<unsigned long>(hr) << '\n';
            return 7;
        }
        if (frame.LastPresentTime.QuadPart && resource) {
            ComPtr<ID3D11Texture2D> display;
            if (SUCCEEDED(resource.As(&display))) {
                context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, display.Get(), 0, &crop);
                D3D11_MAPPED_SUBRESOURCE map{};
                if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) {
                    std::uint64_t hash = 14695981039346656037ull;
                    const auto* pixels = static_cast<const std::uint8_t*>(map.pData);
                    for (int row = 0; row < size; row += 2) {
                        for (int col = 0; col < size * 4; col += 8)
                            hash = (hash ^ pixels[row * map.RowPitch + col]) * 1099511628211ull;
                    }
                    context->Unmap(staging.Get(), 0);
                    std::cout << "desktop," << frame.LastPresentTime.QuadPart << ','
                              << (hash != previous) << ',' << frame.AccumulatedFrames << '\n';
                    previous = hash;
                }
            }
        }
        duplication->ReleaseFrame();
    }
    return 0;
}
}

int wmain(int argc, wchar_t** argv)
{
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return 1;
    if (argc >= 3 && std::wstring(argv[1]) == L"gpu") return sampleGpu(factory.Get(), argc, argv);
    if (argc == 6 && std::wstring(argv[1]) == L"capture")
        return capture(factory.Get(), std::stoi(argv[2]), std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5]));
    return 8;
}
