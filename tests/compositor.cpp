#include <windows.h>
#include <dwmapi.h>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>

namespace {
int timing()
{
    DWM_TIMING_INFO info{};
    info.cbSize = sizeof(info);
    const HRESULT hr = DwmGetCompositionTimingInfo(nullptr, &info);
    if (FAILED(hr)) {
        std::cerr << "DwmGetCompositionTimingInfo 0x" << std::hex << static_cast<unsigned long>(hr) << '\n';
        return 2;
    }
    std::cout << info.rateRefresh.uiNumerator << ',' << info.rateRefresh.uiDenominator << ','
              << info.cFrame << ',' << info.cFrameConfirmed << ',' << info.cFramesLate << ','
              << info.cRefresh << '\n';
    return 0;
}

int capture(int x, int y, int size, int seconds)
{
    const HDC screen = GetDC(nullptr);
    const HDC copy = CreateCompatibleDC(screen);
    BITMAPINFO description{};
    auto& header = description.bmiHeader;
    header.biSize = sizeof(header);
    header.biWidth = size;
    header.biHeight = -size;
    header.biPlanes = 1;
    header.biBitCount = 32;
    void* memory = nullptr;
    const HBITMAP bitmap = CreateDIBSection(copy, &description, DIB_RGB_COLORS, &memory, nullptr, 0);
    if (!screen || !copy || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (copy) DeleteDC(copy);
        if (screen) ReleaseDC(nullptr, screen);
        return 3;
    }
    const HGDIOBJ old = SelectObject(copy, bitmap);
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::cout << "frequency," << frequency.QuadPart << '\n';
    std::uint64_t previous = 0;
    int result = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < end) {
        if (!BitBlt(copy, 0, 0, size, size, screen, x, y, SRCCOPY | CAPTUREBLT)) {
            result = 4;
            break;
        }
        GdiFlush();
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        std::uint64_t hash = 14695981039346656037ull;
        const auto* pixels = static_cast<const std::uint32_t*>(memory);
        for (int i = 0; i < size * size; ++i)
            hash = (hash ^ (pixels[i] & 0x00ffffff)) * 1099511628211ull;
        DWM_TIMING_INFO info{};
        info.cbSize = sizeof(info);
        const auto status = DwmGetCompositionTimingInfo(nullptr, &info);
        std::cout << "desktop," << now.QuadPart << ',' << (hash != previous) << ','
                  << (SUCCEEDED(status) ? info.cFrameConfirmed : 0) << '\n';
        previous = hash;
    }
    SelectObject(copy, old);
    DeleteObject(bitmap);
    DeleteDC(copy);
    ReleaseDC(nullptr, screen);
    return result;
}
}

int wmain(int argc, wchar_t** argv)
{
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc == 1) return timing();
    if (argc == 5)
        return capture(std::stoi(argv[1]), std::stoi(argv[2]), std::stoi(argv[3]), std::stoi(argv[4]));
    return 5;
}
