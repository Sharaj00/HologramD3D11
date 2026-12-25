#include "panel.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <windowsx.h>

namespace {
constexpr int PanelWidth = 960, PanelHeight = 502;
constexpr UINT PickerNotice = WM_APP + 4;
constexpr UINT ColorNotice = WM_APP + 7;
constexpr COLORREF Background = RGB(6, 6, 6), PanelLine = RGB(43, 43, 43), Muted = RGB(161, 161, 161);

thread_local IFileDialog* pickerDialog = nullptr;
thread_local const std::atomic_bool* pickerCancelled = nullptr;

void CALLBACK monitorPicker(HWND, UINT, UINT_PTR, DWORD)
{
    if (pickerDialog && pickerCancelled && pickerCancelled->load())
        pickerDialog->Close(HRESULT_FROM_WIN32(ERROR_CANCELLED));
}
enum Id {
    Tabs = 100, Catalog, Pick, Load, Folder, Refresh, ModelName, ModelStatus, CatalogStatus,
    Input, Frame, Spin, Projection, Fov, Zoom, OrientX, OrientY, OrientZ, Width, Height,
    Damping, ApplyCamera, Clips, Playback, Rest, Speed, ApplySpeed, Lighting, Rate,
    ApplyRate, Reset, Close, Details, Exposure, EnvIntensity, Follow, KeyLevel, KeyColor,
    FillLevel, FillColor, RimLevel, RimColor, ApplyLights, Mode, Scale, Nearest, Msaa, Edge, Point, Tint, EnvType, EnvPath, ApplyEnv, LargeText,
    Textured, Solid, Wire, Points, VertexColor, Ortho, OrbitReset, Step, OrientReset, SpinToggle,
    XMinus, XPlus, YMinus, YPlus, ZMinus, ZPlus, KeyEnable, FillEnable, RimEnable, Legacy, Unlit, Pbr,
    Face, Gloss, Smoothness, Linear = Smoothness + 4, OnDemand, FpsLabel, Russian, English,
    Accent, Opacity, ResetInterface, ResetPlacement, GroupLabel,
    AaOff, AaSsaa, AaCmaa, AaMsaa, AaFxaa, AaTaa, WindowSize, PanelScale, Resolution,
    AaSmaa, AaProgressive, Adaptive, Smaller, Larger, Glow, Ascii,
    AsciiStandard, GlyphHeight = 210, AsciiClassic = 212, BloomSpread, BloomQuality, GlyphBackground, PixelPerfect, GlyphFont,
    GpuPicker, GpuActive
};
constexpr DWORD Tab = WS_TABSTOP;
constexpr DWORD EditStyle = WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;
constexpr DWORD Combo = WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL;

std::wstring value(HWND hwnd)
{
    const int size = GetWindowTextLengthW(hwnd);
    std::wstring text(size_t(size) + 1, L'\0');
    GetWindowTextW(hwnd, text.data(), size + 1);
    text.resize(size);
    return text;
}

void text(HWND window, const std::wstring& label)
{
    if (value(window) != label) SetWindowTextW(window, label.c_str());
}

COLORREF swatch(unsigned color)
{
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}

std::wstring number(float amount, const wchar_t* unit = L"")
{
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%.4g%s", double(amount), unit);
    return buffer;
}

// Fine control around zero, with exact stops at common whole speeds.
constexpr int SpinSteps = 110;
float spinDegrees(int position)
{
    const int p = std::abs(position);
    const int hundredths = p <= 20 ? p : p <= 36 ? 20 + (p-20)*5 :
        p <= 56 ? 100 + (p-36)*20 : 500 + (p-56)*50;
    return (position < 0 ? -hundredths : hundredths) / 100.f;
}

int spinPosition(float degrees)
{
    int p = 0;
    while (p < SpinSteps && std::abs(degrees) >= (spinDegrees(p) + spinDegrees(p+1)) * .5f) ++p;
    return degrees < 0 ? -p : p;
}

LRESULT choice(HWND window)
{
    return SendMessageW(window, CB_GETCURSEL, 0, 0);
}

void choose(HWND window, int index)
{
    if (choice(window) != index) SendMessageW(window, CB_SETCURSEL, index, 0);
}

struct DpiScope {
    DPI_AWARENESS_CONTEXT previous =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~DpiScope() { if (previous) SetThreadDpiAwarenessContext(previous); }
};
}

struct SettingsPanel::Picker {
    HWND owner = nullptr;
    HMODULE library = nullptr;
    std::atomic_bool cancelled = false;
    std::mutex mutex;
    std::wstring result;
    DWORD thread = 0;
    bool environment = false;

    void cancel()
    {
        cancelled = true;
        if (thread) EnumThreadWindows(thread, [](HWND window, LPARAM) -> BOOL {
            wchar_t name[96]{};
            GetWindowTextW(window, name, UINT(std::size(name)));
            if (wcsncmp(name, L"Open a local hologram ", 22) == 0) PostMessageW(window, WM_CLOSE, 0, 0);
            return TRUE;
        }, 0);
    }
};

DWORD WINAPI SettingsPanel::runPicker(void* argument)
{
    HMODULE library = nullptr;
    {
        const std::unique_ptr<std::shared_ptr<Picker>> holder(static_cast<std::shared_ptr<Picker>*>(argument));
        auto picker = *holder;
        library = picker->library;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(com)) {
            try {
                Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
                if (!picker->cancelled && SUCCEEDED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr,
                        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
                    const COMDLG_FILTERSPEC models{L"3D models", L"*.glb;*.gltf;*.obj;*.stl;*.fbx;*.vrm;*.blend"};
                    const COMDLG_FILTERSPEC environments{L"Environment images", L"*.hdr;*.exr;*.png;*.jpg;*.jpeg"};
                    dialog->SetFileTypes(1, picker->environment ? &environments : &models);
                    dialog->SetOptions(FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
                    dialog->SetTitle(picker->environment ? L"Open a local hologram environment" : L"Open a local hologram model");
                    pickerDialog = dialog.Get();
                    pickerCancelled = &picker->cancelled;
                    const UINT_PTR timer = SetTimer(nullptr, 0, 100, monitorPicker);
                    const bool accepted = timer && SUCCEEDED(dialog->Show(nullptr));
                    if (timer) KillTimer(nullptr, timer);
                    pickerDialog = nullptr;
                    pickerCancelled = nullptr;
                    if (accepted && !picker->cancelled) {
                        Microsoft::WRL::ComPtr<IShellItem> item;
                        wchar_t* name = nullptr;
                        if (SUCCEEDED(dialog->GetResult(&item)) &&
                            SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
                            const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> guard(name, CoTaskMemFree);
                            std::lock_guard lock(picker->mutex);
                            picker->result = name;
                        }
                    }
                }
            } catch (...) {}
            CoUninitialize();
        }
        if (!picker->cancelled) PostMessageW(picker->owner, PickerNotice, 0, 0);
    }
    FreeLibraryAndExitThread(library, 0);
}

void SettingsPanel::openFile(bool environment)
{
    if (picker_) return;
    auto picker = std::make_shared<Picker>();
    auto argument = std::make_unique<std::shared_ptr<Picker>>(picker);
    picker->owner = window_;
    picker->environment = environment;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(module_),
            &picker->library)) return;
    auto* context = argument.release();
    const HANDLE thread = CreateThread(nullptr, 0, runPicker, context, 0, &picker->thread);
    if (!thread) {
        delete context;
        FreeLibrary(picker->library);
        return;
    }
    CloseHandle(thread);
    picker_ = std::move(picker);
}

void SettingsPanel::pickerDone()
{
    if (!picker_) return;
    auto picker = std::move(picker_);
    std::wstring result;
    {
        std::lock_guard lock(picker->mutex);
        result = std::move(picker->result);
    }
    if (!result.empty()) command_((picker->environment ? L"Environment " : L"Load ") + result);
}

SettingsPanel::~SettingsPanel()
{
    if (picker_) picker_->cancel();
    if (window_) DestroyWindow(window_);
    if (font_) DeleteObject(font_);
    if (headingFont_) DeleteObject(headingFont_);
    if (background_) DeleteObject(background_);
}

const wchar_t* SettingsPanel::translated(const wchar_t* english, const wchar_t* russian) const
{
    return settings_.russian && russian ? russian : english;
}

void SettingsPanel::show(HWND owner, HINSTANCE module, bool focus)
{
    if (focus && !requested_) {
        const HWND focused = GetForegroundWindow();
        previousFocus_ = focused == window_ ? owner : focused;
    }
    owner_ = owner;
    module_ = module;
    if (!window_) {
        struct Template {
            DLGTEMPLATE header;
            WORD menu, windowClass, title;
        };
        alignas(DWORD) const Template layout{
            {WS_POPUP | WS_CLIPCHILDREN, WS_EX_CONTROLPARENT | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
                0, 0, 0, 280, 180}, 0, 0, 0};
        const DpiScope dpi;
        INITCOMMONCONTROLSEX classes{sizeof(classes), ICC_TAB_CLASSES | ICC_BAR_CLASSES};
        InitCommonControlsEx(&classes);
        if (!CreateDialogIndirectParamW(module, &layout.header, owner, procedure, reinterpret_cast<LPARAM>(this)))
            return;
        SetLayeredWindowAttributes(window_, 0, BYTE(MulDiv(settings_.panelOpacity, 255, 100)), LWA_ALPHA);
    }
    requested_ = true;
    syncOwner();
    if (focus && IsWindowVisible(window_)) {
        SetForegroundWindow(window_);
        SetFocus(control(Tabs));
    }
}

void SettingsPanel::syncOwner()
{
    if (!window_) return;
    if (!requested_ || !IsWindowVisible(owner_) || IsIconic(owner_)) {
        KillTimer(window_, 1);
        fpsTime_ = 0;
        if (IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
        return;
    }
    if (moving_) return;
    const DpiScope dpi;
    RECT anchor{};
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetWindowRect(owner_, &anchor) ||
        !GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const auto& work = monitor.rcWork;
    const UINT scale = GetDpiForWindow(window_);
    const double factor = std::min({double(scale) / 96 * settings_.panelScale / 100,
        double(work.right - work.left) / PanelWidth, double(work.bottom - work.top) / PanelHeight});
    const int w = int(std::lround(PanelWidth * factor));
    const int h = int(std::lround(PanelHeight * factor));
    const int x = std::clamp(int(anchor.left), int(work.left), int(work.right) - w);
    const int y = std::clamp(int(anchor.top), int(work.top), int(work.bottom) - h);
    const bool topmost = (GetWindowLongPtrW(owner_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    const bool panelTopmost = (GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW;
    if (topmost == panelTopmost) flags |= SWP_NOZORDER;
    SetWindowPos(window_, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, x, y, w, h, flags);
    if (page_ == 4 && connected_ && !fpsTime_) SetTimer(window_, 1, 500, nullptr);
}

void SettingsPanel::close()
{
    if (!window_) return;
    if (picker_) {
        picker_->cancel();
        picker_.reset();
    }
    KillTimer(window_, 1);
    fpsTime_ = 0;
    requested_ = false;
    ShowWindow(window_, SW_HIDE);
    if (previousFocus_ && IsWindowVisible(previousFocus_)) SetForegroundWindow(previousFocus_);
    else if (IsWindowVisible(owner_)) SetForegroundWindow(owner_);
    command_(L"ClosePanel");
}

HWND SettingsPanel::control(int id) const
{
    return GetDlgItem(window_, id);
}

void SettingsPanel::add(int page, int id, const wchar_t* type, const wchar_t* label, DWORD style,
                        int x, int y, int w, int h, const wchar_t* russian)
{
    const HWND hwnd = CreateWindowExW(0, type, label, WS_CHILD | style, 0, 0, 0, 0, window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), module_, nullptr);
    if (!hwnd) return;
    controls_.push_back({hwnd, page, x, y, w, h, label, russian});
    if (style & WS_TABSTOP) SetWindowSubclass(hwnd, keys, 1, reinterpret_cast<DWORD_PTR>(this));
}

void SettingsPanel::createControls()
{
    add(-1, Tabs, WC_TABCONTROLW, L"", Tab | TCS_FIXEDWIDTH, 16, 39, 928, 42);
    const auto label = [this](int page, int id, const wchar_t* en, const wchar_t* ru, int x, int y, int w, DWORD align = SS_LEFT) {
        add(page, id, L"STATIC", en, align | SS_ENDELLIPSIS | SS_CENTERIMAGE, x, y, w, 24, ru);
    };
    const auto tile = [this](int page, int id, const wchar_t* en, const wchar_t* ru, int x, int y, int w, int h = 32) {
        add(page, id, L"BUTTON", en, Tab | BS_OWNERDRAW, x, y, w, h, ru);
    };
    const auto entry = [this](int page, int id, int x, int y, int w) {
        add(page, id, L"EDIT", L"", EditStyle, x, y, w, 25);
    };
    const auto group = [&](int page, const wchar_t* en, const wchar_t* ru, int x, int w) {
        label(page, GroupLabel, en, ru, x, 94, w);
    };
    const auto combo = [this](int page, int id, int x, int y, int w) {
        add(page, id, WC_COMBOBOXW, L"", Combo, x, y, w, 170);
    };
    const auto slider = [&](int page, int id, const wchar_t* en, const wchar_t* ru,
                            int x, int y, int w, int low, int high) {
        label(page, id + 2000, en, ru, x, y, w);
        add(page, id, TRACKBAR_CLASSW, L"", Tab | TBS_NOTICKS, x, y + 23, w - 61, 26);
        SendMessageW(control(id), TBM_SETRANGEMIN, FALSE, low);
        SendMessageW(control(id), TBM_SETRANGEMAX, FALSE, high);
        SendMessageW(control(id), TBM_SETPAGESIZE, 0, std::max(1, (high - low) / 10));
        label(page, id + 1000, L"", nullptr, x + w - 57, y + 23, 57, SS_RIGHT);
    };

    group(0, L">  M O D E L S", L">  М О Д Е Л И", 20, 444);
    add(0, Catalog, L"LISTBOX", L"", Tab | LBS_NOTIFY | LBS_OWNERDRAWFIXED |
        LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT, 20, 132, 444, 237);
    tile(0, Pick, L">> Open file…", L">> Открыть файл…", 20, 377, 180);
    tile(0, Refresh, L">> Refresh", L">> Обновить", 206, 377, 126);
    tile(0, Load, L">> Load", L">> Загрузить", 338, 377, 126);
    entry(0, Folder, 20, 417, 444);
    label(0, CatalogStatus, L"", nullptr, 20, 441, 444);
    group(0, L">  D I S P L A Y", L">  В И Д", 500, 440);
    tile(0, Textured, L"Textured", L"Текстуры", 500, 132, 215);
    tile(0, Solid, L"Solid", L"Сплошной", 725, 132, 215);
    tile(0, Wire, L"Wireframe", L"Каркас", 500, 168, 215);
    tile(0, Points, L"Points", L"Точки", 725, 168, 215);
    tile(0, Ascii, L"ASCII", nullptr, 500, 204, 440);
    tile(0, AsciiStandard, L"Standard", L"Стандарт", 500, 240, 215);
    tile(0, AsciiClassic, L"Classic", L"Классика", 725, 240, 215);
    tile(0, VertexColor, L"Vertex color", L"Цвет вершин", 500, 278, 215);
    tile(0, GlyphBackground, L"Glyph background", L"Фон символов", 725, 278, 215);
    slider(0, GlyphHeight, L"Glyph size", L"Размер символа", 500, 317, 440, MinGlyphHeight, MaxGlyphHeight);
    slider(0, Edge, L"Edge size", L"Толщина линий", 500, 326, 440, 5, 120);
    slider(0, Point, L"Point size", L"Размер точек", 500, 326, 440, 10, 240);
    tile(0, PixelPerfect, L"Pixel-perfect", L"Pixel-perfect", 500, 375, 215);
    combo(0, GlyphFont, 725, 375, 215);
    tile(0, Tint, L"Model color", L"Цвет модели", 500, 417, 440);

    group(1, L">  P R O J E C T I O N", L">  П Р О Е К Ц И Я", 20, 200);
    tile(1, Projection, L"Perspective", L"Перспектива", 20, 132, 200);
    tile(1, Ortho, L"Orthographic", L"Ортогональная", 20, 168, 200);
    slider(1, Fov, L"Field of view", L"Поле зрения", 20, 216, 200, 10, 100);
    group(1, L">  V I E W", L">  К А М Е Р А", 260, 200);
    tile(1, Input, L"Shift orbit", L"Вращение с Shift", 260, 132, 200);
    tile(1, Damping, L"Damping", L"Плавность", 260, 168, 200);
    tile(1, OrbitReset, L">> Reset orbit", L">> Сброс орбиты", 260, 204, 200);
    slider(1, WindowSize, L"Window size", L"Размер окна", 260, 252, 200, 64, 2048);
    group(1, L">  O R I E N T A T I O N", L">  П О В О Р О Т", 500, 200);
    tile(1, XMinus, L"X−", nullptr, 500, 132, 63);
    tile(1, XPlus, L"X+", nullptr, 637, 132, 63);
    label(1, OrientX, L"", nullptr, 568, 136, 64, SS_CENTER);
    tile(1, YMinus, L"Y−", nullptr, 500, 168, 63);
    tile(1, YPlus, L"Y+", nullptr, 637, 168, 63);
    label(1, OrientY, L"", nullptr, 568, 172, 64, SS_CENTER);
    tile(1, ZMinus, L"Z−", nullptr, 500, 204, 63);
    tile(1, ZPlus, L"Z+", nullptr, 637, 204, 63);
    label(1, OrientZ, L"", nullptr, 568, 208, 64, SS_CENTER);
    tile(1, Step, L"Step: 90°", L"Шаг: 90°", 500, 246, 200);
    tile(1, OrientReset, L">> Reset", L">> Сброс", 500, 282, 200);
    group(1, L">  S P I N", L">  А В Т О П О В О Р О Т", 740, 200);
    tile(1, SpinToggle, L"Spin", L"Автоповорот", 740, 132, 200);
    slider(1, Spin, L"Speed (°/s)", L"Скорость (°/с)", 740, 180, 200, -SpinSteps, SpinSteps);

    group(2, L">  C L I P", L">  К Л И П", 20, 444);
    combo(2, Clips, 20, 132, 444);
    tile(2, Playback, L"Play", L"Играть", 20, 174, 218);
    tile(2, Rest, L"Rest pose", L"Исходная поза", 246, 174, 218);
    group(2, L">  P L A Y B A C K", L">  П Р О И Г Р Ы В А Н И Е", 500, 440);
    slider(2, Speed, L"Speed", L"Скорость", 500, 126, 440, 10, 400);

    group(3, L">  L I G H T S  ( 3 - P O I N T )", L">  Т Р И  И С Т О Ч Н И К А", 20, 444);
    const int lightButtons[] = {KeyEnable, FillEnable, RimEnable};
    const int lightColors[] = {KeyColor, FillColor, RimColor};
    const int lightLevels[] = {KeyLevel, FillLevel, RimLevel};
    const wchar_t* names[] = {L"Key", L"Fill", L"Rim"};
    const wchar_t* russianNames[] = {L"Ключевой", L"Заполняющий", L"Контровой"};
    const wchar_t* colorNames[] = {L"Key color", L"Fill color", L"Rim color"};
    const wchar_t* russianColors[] = {L"Цвет ключевого", L"Цвет заполняющего", L"Цвет контрового"};
    for (int i = 0; i < 3; ++i) {
        const int y = 132 + 90 * i;
        tile(3, lightButtons[i], names[i], russianNames[i], 20, y, 337);
        tile(3, lightColors[i], colorNames[i], russianColors[i], 363, y, 101);
        slider(3, lightLevels[i], L"Intensity", L"Яркость", 20, y + 37, 444, 0, 30);
    }
    group(3, L">  S H A D I N G", L">  З А Т Е Н Е Н И Е", 500, 440);
    tile(3, Legacy, L"Diffuse", L"Рассеянный", 500, 132, 140);
    tile(3, Unlit, L"Unlit", L"Без света", 649, 132, 140);
    tile(3, Pbr, L"PBR", nullptr, 798, 132, 142);
    tile(3, Follow, L"Static lights", L"Статичный свет", 500, 168, 215);
    tile(3, Face, L"Faces: authored", L"Грани: из файла", 725, 168, 215);
    tile(3, Gloss, L"Gloss override", L"Переопределить блеск", 500, 204, 440);
    slider(3, Exposure, L"Exposure (EV)", L"Экспозиция (EV)", 500, 241, 210, -80, 80);
    slider(3, EnvIntensity, L"Environment", L"Окружение", 730, 241, 210, 0, 300);
    slider(3, Smoothness, L"Smoothness", L"Гладкость", 500, 295, 210, 0, 100);
    slider(3, BloomSpread, L"Bloom spread", L"Рассеивание Bloom", 20, 407, 210, 25, 300);
    tile(3, BloomQuality, L"Bloom quality", L"Качество Bloom", 244, 420, 220);
    slider(3, Glow, L"Bloom (Glow)", L"Ореол (Bloom)", 730, 295, 210, 0, 300);
    label(3, 0, L"HDRI environment", L"HDRI окружение", 500, 351, 240);
    combo(3, EnvType, 500, 379, 291);
    tile(3, ApplyEnv, L">> Browse…", L">> Обзор…", 800, 374, 140);
    label(3, EnvPath, L"", nullptr, 500, 420, 440);

    group(4, L">  R E S O L U T I O N", L">  Р А З Р Е Ш Е Н И Е", 20, 444);
    slider(4, Scale, L"Render scale", L"Масштаб рендера", 20, 129, 444, 25, 300);
    label(4, Resolution, L"", nullptr, 500, 399, 440);
    slider(4, Rate, L"FPS limit", L"Лимит FPS", 20, 198, 444, 0, MaxFps + 1);
    label(4, 0, L"Textures", L"Текстуры", 20, 267, 444);
    tile(4, Linear, L"Smooth", L"Сглаживание", 20, 296, 218);
    tile(4, Nearest, L"Nearest", L"По соседям", 246, 296, 218);
    label(4, 0, L"GPU", nullptr, 20, 339, 444);
    combo(4, GpuPicker, 20, 367, 444);
    label(4, GpuActive, L"", nullptr, 20, 409, 444);
    group(4, L">  R E N D E R", L">  Р Е Н Д Е Р", 500, 440);
    tile(4, OnDemand, L"On-demand", L"По требованию", 500, 132, 440);
    label(4, 0, L"Antialiasing", L"Сглаживание", 500, 177, 440);
    tile(4, AaOff, L"Off", L"Выключено", 500, 207, 142);
    tile(4, AaSsaa, L"SSAA 2×", nullptr, 649, 207, 142);
    tile(4, AaCmaa, L"CMAA2", nullptr, 798, 207, 142);
    tile(4, AaFxaa, L"FXAA", nullptr, 500, 243, 142);
    tile(4, AaTaa, L"TAA", nullptr, 649, 243, 142);
    tile(4, AaSmaa, L"SMAA 1x", nullptr, 798, 243, 142);
    tile(4, AaProgressive, L"Progressive SSAA", nullptr, 500, 279, 440);
    tile(4, Adaptive, L"Adaptive resolution", L"Адаптивное разрешение", 500, 325, 440);
    label(4, FpsLabel, L"— fps", nullptr, 500, 367, 430);

    group(5, L">  L A N G U A G E", L">  Я З Ы К", 20, 280);
    tile(5, Russian, L"Русский", nullptr, 20, 132, 136);
    tile(5, English, L"English", nullptr, 164, 132, 136);
    group(5, L">  I N T E R F A C E", L">  И Н Т Е Р Ф Е Й С", 340, 280);
    tile(5, Accent, L"Accent color", L"Цвет акцента", 340, 132, 280);
    slider(5, Opacity, L"Panel opacity", L"Прозрачность панели", 340, 174, 280, 30, 100);
    label(5, 0, L"Panel size", L"Размер панели", 340, 230, 280);
    tile(5, Smaller, L"−", nullptr, 340, 253, 78);
    label(5, PanelScale, L"", nullptr, 420, 257, 120, SS_CENTER);
    tile(5, Larger, L"+", nullptr, 542, 253, 78);
    tile(5, LargeText, L"Larger text", L"Крупный шрифт", 340, 296, 280);
    group(5, L">  R E S E T", L">  С Б Р О С", 660, 280);
    tile(5, ResetInterface, L">> Colors and interface", L">> Цвета и интерфейс", 660, 132, 280);
    tile(5, ResetPlacement, L">> Model placement", L">> Положение модели", 660, 168, 280);
    tile(5, Reset, L">> Visual settings", L">> Настройки рендера", 660, 204, 280);
    tile(5, Details, L">> Log diagnostics", L">> Записать диагностику", 660, 260, 280);

    tile(-1, Close, L"×", nullptr, 912, 6, 32, 26);
    label(-1, ModelName, L"", nullptr, 20, 473, 439);
    label(-1, ModelStatus, L"", nullptr, 480, 473, 460);
    tabs();
    showPage(0);
}

void SettingsPanel::layout()
{
    RECT rect{};
    GetClientRect(window_, &rect);
    if (!rect.right || !rect.bottom) return;
    const int textSize = settings_.largeText ? 17 : 15;
    const auto font = CreateFontW(-std::max(10, MulDiv(textSize, rect.bottom, PanelHeight)), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    const auto headingFont = CreateFontW(-std::max(9, MulDiv(12, rect.bottom, PanelHeight)), 0, 0, 0, FW_BOLD,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    for (const auto& c : controls_) {
        SetWindowPos(c.window, nullptr, MulDiv(c.x, rect.right, PanelWidth), MulDiv(c.y, rect.bottom, PanelHeight),
            MulDiv(c.width, rect.right, PanelWidth), MulDiv(c.height, rect.bottom, PanelHeight),
            SWP_NOACTIVATE | SWP_NOZORDER);
        const auto chosen = GetDlgCtrlID(c.window) == GroupLabel ? headingFont : font;
        if (chosen) SendMessageW(c.window, WM_SETFONT, reinterpret_cast<WPARAM>(chosen), TRUE);
    }
    TabCtrl_SetItemSize(control(Tabs), MulDiv(104, rect.right, PanelWidth), MulDiv(35, rect.bottom, PanelHeight));
    SendMessageW(control(Catalog), LB_SETITEMHEIGHT, 0, MulDiv(29, rect.bottom, PanelHeight));
    for (const int id : {Clips, EnvType, GlyphFont, GpuPicker}) {
        SendMessageW(control(id), CB_SETITEMHEIGHT, 0, MulDiv(26, rect.bottom, PanelHeight));
        SendMessageW(control(id), CB_SETITEMHEIGHT, WPARAM(-1), MulDiv(30, rect.bottom, PanelHeight));
    }
    if (font) {
        if (font_) DeleteObject(font_);
        font_ = font;
    }
    if (headingFont) {
        if (headingFont_) DeleteObject(headingFont_);
        headingFont_ = headingFont;
    }
}

void SettingsPanel::tabs()
{
    const HWND tab = control(Tabs);
    TabCtrl_DeleteAllItems(tab);
    const wchar_t* en[] = {L"MODEL", L"CAMERA", L"ANIMATION", L"LIGHT", L"GRAPHICS", L"UTILITIES"};
    const wchar_t* ru[] = {L"МОДЕЛЬ", L"КАМЕРА", L"АНИМАЦИЯ", L"СВЕТ", L"ГРАФИКА", L"УТИЛИТЫ"};
    int index = 0;
    for (int page = 0; page < 6; ++page) {
        if (page == 2 && !shownAnimation_) continue;
        TCITEMW item{};
        item.mask = TCIF_TEXT | TCIF_PARAM;
        item.pszText = const_cast<wchar_t*>(translated(en[page], ru[page]));
        item.lParam = page;
        TabCtrl_InsertItem(tab, index, &item);
        if (page == page_) TabCtrl_SetCurSel(tab, index);
        ++index;
    }
    SendMessageW(control(GlyphFont), CB_RESETCONTENT, 0, 0);
    const wchar_t* fonts[] = {translated(L"Original", L"Исходный"), L"Terminal", L"Arcade", L"Dots"};
    static_assert(std::size(fonts) == GlyphFontCount);
    for (auto font : fonts) {
        const auto entry = std::wstring(translated(L"Font · ", L"Шрифт · ")) + font;
        SendMessageW(control(GlyphFont), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.c_str()));
    }
    SendMessageW(control(EnvType), CB_RESETCONTENT, 0, 0);
    for (auto entry : {translated(L"None", L"Нет"), translated(L"Studio (procedural)", L"Студия (процедурная)"),
                      translated(L"Local file…", L"Локальный файл…")})
        SendMessageW(control(EnvType), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry));
}

void SettingsPanel::showPage(int page)
{
    page_ = page;
    for (const auto& c : controls_) {
        const int id = GetDlgCtrlID(c.window);
        const int slider = id % 1000;
        const bool activeSlider = (slider != Edge && slider != Point) ||
            (settings_.view.display == Display::Wireframe && slider == Edge) ||
            (settings_.view.display == Display::Points && slider == Point);
        const bool asciiControl = (slider >= AsciiStandard && slider <= AsciiClassic) ||
            slider == GlyphBackground || slider == PixelPerfect || slider == GlyphFont;
        const bool available = !asciiControl || settings_.view.display == Display::Ascii;
        ShowWindow(c.window, (c.page < 0 || c.page == page) && available && activeSlider ? SW_SHOWNA : SW_HIDE);
    }
    if (page == 4 && connected_ && IsWindowVisible(window_)) SetTimer(window_, 1, 500, nullptr);
    else {
        KillTimer(window_, 1);
        fpsTime_ = 0;
    }
    InvalidateRect(window_, nullptr, TRUE);
    InvalidateRect(control(Tabs), nullptr, FALSE);
}

bool SettingsPanel::selected(int id) const
{
    const auto& v = settings_.view;
    if (id >= Textured && id <= Points) return unsigned(v.display) == unsigned(id - Textured);
    if (id >= AaOff && id <= AaTaa) return unsigned(v.antialiasing) == unsigned(id - AaOff);
    if (id >= KeyEnable && id <= RimEnable) return v.lightEnabled[id - KeyEnable];
    switch (id) {
    case VertexColor: return v.vertexColor;
    case GlyphBackground: return v.glyphBackground();
    case PixelPerfect: return v.glyphStyle().pixelPerfect;
    case Projection: return !v.orthographic;
    case Ortho: return v.orthographic;
    case Input: return settings_.interactive;
    case Damping: return v.damping;
    case SpinToggle: return v.spin != 0;
    case Legacy: return !v.pbr && !v.unlit;
    case Pbr: return v.pbr;
    case Unlit: return v.unlit;
    case Follow: return !v.followCamera;
    case Gloss: return v.gloss;
    case Linear: return !v.nearest;
    case Nearest: return v.nearest;
    case AaSmaa: return v.antialiasing == Antialiasing::Smaa;
    case AaProgressive: return v.antialiasing == Antialiasing::Progressive;
    case Ascii: return v.display == Display::Ascii;
    case AsciiStandard: return v.asciiMode == AsciiMode::Standard;
    case AsciiClassic: return v.asciiMode == AsciiMode::Classic;
    case Adaptive: return v.adaptive;
    case OnDemand: return v.onDemand;
    case Russian: return settings_.russian;
    case English: return !settings_.russian;
    case LargeText: return settings_.largeText;
    case Rest: return v.rest;
    default: return false;
    }
}

void SettingsPanel::update(const Settings& s, const Selection& selection,
                           const std::vector<fs::path>& catalog, const std::wstring& status,
                           const std::wstring& catalogStatus, bool connected, const GpuState& gpu)
{
    const auto previous = settings_;
    if (connected) settings_ = s;
    const bool linkChanged = connected_ != connected;
    connected_ = connected;
    if (!window_) return;
    if (!connected && picker_) {
        picker_->cancel();
        picker_.reset();
    }
    const bool animated = !selection.clips.empty();
    const bool retab = previous.russian != settings_.russian || shownAnimation_ != animated;
    if (shownAnimation_ != animated) {
        if (!animated && page_ == 2) page_ = 0;
        shownAnimation_ = animated;
    }
    if (retab) tabs();
    if (previous.largeText != settings_.largeText) layout();
    if (previous.panelOpacity != settings_.panelOpacity)
        SetLayeredWindowAttributes(window_, 0, BYTE(MulDiv(settings_.panelOpacity, 255, 100)), LWA_ALPHA);
    const auto& v = settings_.view;
    if (GetFocus() != control(Folder)) text(control(Folder), settings_.folder.wstring());
    text(control(ModelName), selection.path.empty() ? translated(L"No model", L"Нет модели") : selection.path.filename().wstring());
    text(control(ModelStatus), status);
    text(control(CatalogStatus), catalogStatus);
    const bool catalogChanged = catalog != catalog_;
    if (catalogChanged) {
        catalog_ = catalog;
        SendMessageW(control(Catalog), LB_RESETCONTENT, 0, 0);
        for (const auto& file : catalog_)
            SendMessageW(control(Catalog), LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(file.filename().c_str()));
    }
    if (catalogChanged || selection.path != selection_.path || SendMessageW(control(Catalog), LB_GETCURSEL, 0, 0) < 0) {
        const auto active = std::find(catalog_.begin(), catalog_.end(), selection.path);
        if (!catalog_.empty()) SendMessageW(control(Catalog), LB_SETCURSEL,
            active == catalog_.end() ? 0 : active - catalog_.begin(), 0);
    }
    if (selection.id != selection_.id) {
        SendMessageW(control(Clips), CB_RESETCONTENT, 0, 0);
        for (const auto& clip : selection.clips)
            SendMessageW(control(Clips), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(clip.c_str()));
    }
    selection_ = selection;
    choose(control(Clips), selection.clip);
    const auto picker = control(GpuPicker);
    const bool missing = v.gpu != GpuId{} && std::none_of(gpu.options.begin(), gpu.options.end(),
        [&](const GpuOption& option) { return option.id == v.gpu; });
    const auto count = LRESULT(1 + gpu.options.size() + missing);
    if (retab || gpuOptions_ != gpu.options || SendMessageW(picker, CB_GETCOUNT, 0, 0) != count) {
        gpuOptions_ = gpu.options;
        SendMessageW(picker, CB_RESETCONTENT, 0, 0);
        const auto automatic = translated(L"Auto (Windows)", L"Авто (Windows)");
        SendMessageW(picker, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(automatic));
        for (const auto& option : gpuOptions_)
            SendMessageW(picker, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option.name.c_str()));
        if (missing) {
            const auto unavailable = translated(L"Saved GPU unavailable", L"Сохранённый GPU недоступен");
            SendMessageW(picker, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(unavailable));
        }
    }
    int gpuIndex = missing ? int(count - 1) : 0;
    for (size_t i = 0; i < gpuOptions_.size(); ++i)
        if (v.gpu == gpuOptions_[i].id) gpuIndex = int(i + 1);
    choose(picker, gpuIndex);
    const bool pending = gpu.requested != v.gpu || gpu.active.empty();
    const auto prefix = gpu.fallback ? translated(L"Fallback · ", L"Резерв · ") : translated(L"Active · ", L"Работает · ");
    text(control(GpuActive), !connected ? L"" : pending ? translated(L"Switching GPU…", L"Смена GPU…") :
        prefix + gpu.active);
    const auto& environment = settings_.environment;
    choose(control(EnvType), environment == L"None" ? 0 : environment == L"Studio" ? 1 : 2);
    text(control(EnvPath), environment == L"None" || environment == L"Studio" ? L"" : environment);

    for (const auto& c : controls_) {
        const int id = GetDlgCtrlID(c.window);
        if ((linkChanged || !connected_) && id != Tabs && id != Close && (GetWindowLongPtrW(c.window, GWL_STYLE) & WS_TABSTOP))
            EnableWindow(c.window, connected_);
        if (c.russian) text(c.window, translated(c.english, c.russian));
        if ((id >= Textured && id <= Points) || id == VertexColor || id == GlyphBackground || id == PixelPerfect || id == Projection || id == Ortho ||
            id == Input || id == Damping || id == SpinToggle || (id >= KeyEnable && id <= RimEnable) ||
            id == Follow || id == Gloss || id == OnDemand || id == Adaptive || id == Ascii || id == AsciiStandard || id == AsciiClassic || id == LargeText || id == Rest) {
            text(c.window, (selected(id) ? L"[x] " : L"[ ] ") + std::wstring(translated(c.english, c.russian)));
        }
        if (GetWindowLongPtrW(c.window, GWL_STYLE) & WS_TABSTOP) InvalidateRect(c.window, nullptr, FALSE);
    }
    text(control(Playback), v.play && !v.rest ? translated(L"Pause", L"Пауза") : translated(L"Play", L"Играть"));
    text(control(Step), std::wstring(translated(L"Step: ", L"Шаг: ")) + std::to_wstring(step_) + L"°");
    const wchar_t* faces[] = {translated(L"Faces: authored", L"Грани: из файла"),
        translated(L"Faces: cull back", L"Грани: отсечение"), translated(L"Faces: two-sided", L"Грани: обе стороны")};
    text(control(Face), faces[v.faceMode]);
    EnableWindow(control(Load), connected_ && !catalog.empty());
    EnableWindow(control(Smoothness), connected_ && v.gloss);
    text(control(OrientX), number(v.orientX, L"°"));
    text(control(OrientY), number(v.orientY, L"°"));
    text(control(OrientZ), number(v.orientZ, L"°"));
    const auto range = [&](int id, float value, int scale = 1, const wchar_t* unit = L"") {
        const auto hwnd = control(id);
        const int position = int(std::lround(value * scale));
        if (SendMessageW(hwnd, TBM_GETPOS, 0, 0) != position)
            SendMessageW(hwnd, TBM_SETPOS, TRUE, position);
        text(control(id + 1000), number(value, unit));
    };
    const auto speed = DirectX::XMConvertToDegrees(v.spin);
    if (speed != 0.f) spinSpeed_ = speed;
    range(Rate, float(v.fps == StillFps ? 0 : v.fps ? v.fps : MaxFps + 1));
    if (!v.fps) text(control(Rate + 1000), L"∞");
    range(Fov, v.fov, 1, L"°");
    range(WindowSize, float(settings_.windowSize));
    const int stop = spinPosition(spinSpeed_);
    if (SendMessageW(control(Spin), TBM_GETPOS, 0, 0) != stop)
        SendMessageW(control(Spin), TBM_SETPOS, TRUE, stop);
    text(control(Spin + 1000), number(spinSpeed_));
    range(Edge, v.edgeSize, 10, L" px");
    range(Point, v.pointSize, 10, L" px");
    range(Exposure, v.exposure, 10);
    range(EnvIntensity, v.environmentIntensity, 100, L"×");
    range(Smoothness, v.smoothness * 100, 1, L"%");
    range(KeyLevel, v.lights[0].intensity, 10, L"×");
    range(FillLevel, v.lights[1].intensity, 10, L"×");
    range(RimLevel, v.lights[2].intensity, 10, L"×");
    range(Scale, v.renderScale, 100, L"×");
    range(Speed, v.speed, 100, L"×");
    range(Opacity, float(settings_.panelOpacity), 1, L"%");
    text(control(PanelScale), std::to_wstring(settings_.panelScale) + L"%");
    EnableWindow(control(Smaller), connected_ && settings_.panelScale > 60);
    EnableWindow(control(Larger), connected_ && settings_.panelScale < 150);
    range(Glow, v.glow, 100, L"×");
    range(BloomSpread, v.bloomSpread, 100, L"×");
    const wchar_t* quality[] = {translated(L"Bloom: Low", L"Bloom: низкое"),
        translated(L"Bloom: Medium", L"Bloom: среднее"), translated(L"Bloom: High", L"Bloom: высокое")};
    text(control(BloomQuality), quality[v.bloomQuality]);
    choose(control(GlyphFont), v.glyphStyle().font);
    const auto size = control(GlyphHeight);
    const auto unit = v.glyphUnit();
    SendMessageW(size, TBM_SETRANGE, FALSE, MAKELPARAM(unit == 1 ? MinGlyphHeight : 1, MaxGlyphHeight / unit));
    SendMessageW(size, TBM_SETPAGESIZE, 0, unit == 1 ? 3 : 1);
    SendMessageW(size, TBM_SETPOS, TRUE, v.glyphStop());
    text(control(GlyphHeight + 1000), number(float(v.glyphPixels()), L" px"));
    if (previous.panelScale != settings_.panelScale) syncOwner();
    if (retab || linkChanged || previous.view.display != v.display || previous.view.asciiMode != v.asciiMode) showPage(page_);
    InvalidateRect(control(Catalog), nullptr, FALSE);
    InvalidateRect(window_, nullptr, TRUE);
}

void SettingsPanel::slide(int id, unsigned event)
{
    if (!connected_) return;
    auto position = float(SendMessageW(control(id), TBM_GETPOS, 0, 0));
    if (id == Rate && (event == TB_THUMBTRACK || event == TB_THUMBPOSITION)) {
        for (int mark : {30, 60})
            if (std::abs(position - mark) <= 2) position = float(mark);
        SendMessageW(control(id), TBM_SETPOS, TRUE, int(position));
    }
    if (id == Spin) {
        position = spinDegrees(int(position));
        spinSpeed_ = position;
        // A live drag can cross zero without disabling the opposite direction.
        if (event == TB_THUMBTRACK && settings_.view.spin) spinTracking_ = true;
        const bool active = settings_.view.spin != 0 || spinTracking_;
        if (event != TB_THUMBTRACK) spinTracking_ = false;
        if (!active) {
            text(control(Spin + 1000), number(spinSpeed_));
            return;
        }
    }
    change_([=](Settings& s) {
        auto& v = s.view;
        switch (id) {
        case Rate: v.fps = !position ? StillFps : position > MaxFps ? 0 : unsigned(position); break;
        case Fov: v.fov = position; break;
        case WindowSize:
            s.windowSize = unsigned(position);
            s.autoSize = true;
            v.zoom = 1;
            break;
        case Spin: v.spin = DirectX::XMConvertToRadians(position); break;
        case Edge: v.edgeSize = position / 10; break;
        case Point: v.pointSize = position / 10; break;
        case Speed: v.speed = position / 100; break;
        case Exposure: v.exposure = position / 10; break;
        case EnvIntensity: v.environmentIntensity = position / 100; break;
        case Smoothness: v.smoothness = position / 100; break;
        case KeyLevel: v.lights[0].intensity = position / 10; break;
        case FillLevel: v.lights[1].intensity = position / 10; break;
        case RimLevel: v.lights[2].intensity = position / 10; break;
        case Scale: v.renderScale = position / 100; break;
        case Opacity: s.panelOpacity = unsigned(position); break;
        case Glow: v.glow = position / 100; break;
        case BloomSpread: v.bloomSpread = position / 100; break;
        case GlyphHeight: (v.classic() ? v.classicHeight : v.glyphHeight) = unsigned(position) * v.glyphUnit(); break;
        }
    });
}

void SettingsPanel::pickColor(int id)
{
    COLORREF custom[16]{};
    const HWND owner = window_;
    unsigned color = settings_.view.displayColor;
    switch (id) {
    case Accent: color = settings_.accent; break;
    case KeyColor: color = settings_.view.lights[0].rgb; break;
    case FillColor: color = settings_.view.lights[1].rgb; break;
    case RimColor: color = settings_.view.lights[2].rgb; break;
    }
    CHOOSECOLORW dialog{sizeof(dialog)};
    dialog.hwndOwner = owner;
    dialog.rgbResult = swatch(color);
    dialog.lpCustColors = custom;
    dialog.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&dialog) && IsWindow(owner)) {
        const auto rgb = dialog.rgbResult;
        PostMessageW(owner, ColorNotice, id, unsigned(GetRValue(rgb)) << 16 |
            unsigned(GetGValue(rgb)) << 8 | GetBValue(rgb));
    }
}

void SettingsPanel::action(int id, int notification)
{
    if (!connected_ && id != Close) return;
    const auto load = [&] {
        const auto index = SendMessageW(control(Catalog), LB_GETCURSEL, 0, 0);
        if (index >= 0 && size_t(index) < catalog_.size()) command_(L"Load " + catalog_[index].wstring());
    };
    if (id == Catalog && (notification == LBN_SELCHANGE || notification == LBN_DBLCLK)) {
        if (notification == LBN_SELCHANGE) load();
        return;
    }
    if (notification == CBN_SELCHANGE) {
        if (id == Clips) command_(L"Clip " + std::to_wstring(choice(control(Clips))));
        else if (id == GpuPicker) {
            const auto index = size_t(choice(control(GpuPicker)));
            if (index <= gpuOptions_.size()) {
                const auto gpu = index ? gpuOptions_[index - 1].id : GpuId{};
                change_([gpu](Settings& s) { s.view.gpu = gpu; });
            }
        } else if (id == GlyphFont) {
            const auto font = unsigned(choice(control(GlyphFont)));
            if (font < GlyphFontCount)
                change_([font](Settings& s) { s.view.glyphStyle().font = font; });
        } else if (id == EnvType) {
            const auto type = choice(control(EnvType));
            if (type == 2) {
                choose(control(EnvType), settings_.environment == L"None" ? 0 : settings_.environment == L"Studio" ? 1 : 2);
                openFile(true);
            } else command_(type == 0 ? L"Environment None" : L"Environment Studio");
        }
        return;
    }
    if (notification != BN_CLICKED) return;
    switch (id) {
    case Catalog:
    case Load: load(); return;
    case Close: close(); return;
    case Pick: openFile(false); return;
    case Refresh: command_(L"Catalog " + value(control(Folder))); return;
    case OrbitReset: command_(L"ResetOrbit"); return;
    case Playback: command_(settings_.view.play && !settings_.view.rest ? L"Pause" : L"Play"); return;
    case Rest: command_(L"Rest"); return;
    case ApplyEnv: openFile(true); return;
    case ResetPlacement: command_(L"ResetPlacement"); return;
    case Reset: command_(L"ResetSettings"); return;
    case Details: command_(L"Diagnostics"); return;
    case KeyColor:
    case FillColor:
    case RimColor:
    case Tint:
    case Accent: pickColor(id); return;
    case Step:
        step_ = step_ == 90 ? 45 : step_ == 45 ? 15 : step_ == 15 ? 5 : 90;
        text(control(Step), std::wstring(translated(L"Step: ", L"Шаг: ")) + std::to_wstring(step_) + L"°");
        return;
    }
    const auto step = float(step_);
    const auto spin = spinSpeed_ == 0.f ? 18.f : spinSpeed_;
    change_([=](Settings& s) {
        auto& v = s.view;
        if (id >= Textured && id <= Points) v.display = Display(id - Textured);
        else if (id >= AaOff && id <= AaTaa) v.antialiasing = Antialiasing(id - AaOff);
        else if (id >= KeyEnable && id <= RimEnable) v.lightEnabled[id - KeyEnable] = !v.lightEnabled[id - KeyEnable];
        else switch (id) {
        case VertexColor: v.vertexColor = !v.vertexColor; break;
        case GlyphBackground:
            (v.classic() ? v.classicBackground : v.standardBackground) = !v.glyphBackground();
            break;
        case Projection: v.orthographic = false; break;
        case Ortho: v.orthographic = true; break;
        case Input: s.interactive = !s.interactive; break;
        case Damping: v.damping = !v.damping; break;
        case SpinToggle: v.spin = v.spin != 0 ? 0.f : DirectX::XMConvertToRadians(spin); break;
        case XMinus: v.orientX -= step; break;
        case XPlus: v.orientX += step; break;
        case YMinus: v.orientY -= step; break;
        case YPlus: v.orientY += step; break;
        case ZMinus: v.orientZ -= step; break;
        case ZPlus: v.orientZ += step; break;
        case OrientReset: v.orientX = v.orientY = v.orientZ = 0.f; break;
        case Legacy:
        case Pbr:
        case Unlit: v.pbr = id == Pbr; v.unlit = id == Unlit; break;
        case Follow: v.followCamera = !v.followCamera; break;
        case Face: v.faceMode = (v.faceMode + 1) % 3; break;
        case Gloss: v.gloss = !v.gloss; break;
        case Linear: v.nearest = false; break;
        case Nearest: v.nearest = true; break;
        case Smaller: s.panelScale -= 5; break;
        case Larger: s.panelScale += 5; break;
        case AaSmaa: v.antialiasing = Antialiasing::Smaa; break;
        case AaProgressive: v.antialiasing = Antialiasing::Progressive; break;
        case PixelPerfect: v.glyphStyle().pixelPerfect = !v.glyphStyle().pixelPerfect; break;
        case Ascii: v.display = Display::Ascii; break;
        case AsciiStandard: v.asciiMode = AsciiMode::Standard; break;
        case AsciiClassic: v.asciiMode = AsciiMode::Classic; break;
        case BloomQuality: v.bloomQuality = (v.bloomQuality + 1) % 3; break;
        case Adaptive: v.adaptive = !v.adaptive; break;
        case OnDemand: v.onDemand = !v.onDemand; break;
        case Russian: s.russian = true; break;
        case English: s.russian = false; break;
        case LargeText: s.largeText = !s.largeText; break;
        case ResetInterface: {
            const Settings defaults;
            s.accent = defaults.accent;
            s.panelOpacity = defaults.panelOpacity;
            s.panelScale = defaults.panelScale;
            s.largeText = defaults.largeText;
            v.displayColor = defaults.view.displayColor;
            for (size_t i = 0; i < v.lights.size(); ++i) v.lights[i].rgb = defaults.view.lights[i].rgb;
            break;
        }
        }
    });
}

namespace {
void fill(HDC dc, const RECT& rect, COLORREF rgb)
{
    SetDCBrushColor(dc, rgb);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void border(HDC dc, RECT rect, COLORREF rgb)
{
    SetDCBrushColor(dc, rgb);
    FrameRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void write(HDC dc, RECT rect, const std::wstring& line, COLORREF color, UINT flags = DT_LEFT)
{
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, line.c_str(), -1, &rect, flags | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

std::wstring comboItem(HWND window, int index)
{
    const auto length = SendMessageW(window, CB_GETLBTEXTLEN, index, 0);
    if (length < 0) return {};
    std::wstring value(size_t(length) + 1, L'\0');
    SendMessageW(window, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(value.data()));
    value.resize(size_t(length));
    return value;
}
}

void SettingsPanel::draw(const DRAWITEMSTRUCT& item)
{
    const int id = int(item.CtlID);
    RECT bounds = item.rcItem;
    const auto accent = swatch(settings_.accent);
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool focus = (item.itemState & ODS_FOCUS) != 0;
    if (font_) SelectObject(item.hDC, font_);
    if (id == Catalog) {
        if (item.itemID >= catalog_.size()) {
            fill(item.hDC, bounds, Background);
            return;
        }
        const auto& file = catalog_[item.itemID];
        const bool active = file == selection_.path;
        fill(item.hDC, bounds, active ? RGB(37, 37, 37) : Background);
        if (active || focus) border(item.hDC, bounds, active ? accent : Muted);
        bounds.left += 12;
        write(item.hDC, bounds, (active ? L"> " : L"· ") + file.filename().wstring(), active ? RGB(245,245,245) : Muted);
        return;
    }
    if (id == Clips || id == EnvType || id == GlyphFont || id == GpuPicker) {
        const bool active = (item.itemState & ODS_SELECTED) != 0;
        fill(item.hDC, bounds, active ? RGB(37, 37, 37) : Background);
        bounds.left += 9;
        write(item.hDC, bounds, comboItem(item.hwndItem, int(item.itemID)), active ? RGB(245,245,245) : Muted);
        return;
    }
    const bool active = selected(id), down = (item.itemState & ODS_SELECTED) != 0;
    fill(item.hDC, bounds, active || down ? RGB(37, 37, 37) : Background);
    border(item.hDC, bounds, active || focus ? accent : PanelLine);
    const bool colorButton = id == KeyColor || id == FillColor || id == RimColor || id == Tint || id == Accent;
    if (colorButton) {
        RECT chip = bounds;
        InflateRect(&chip, -8, -8);
        if (id == Tint || id == Accent) chip.right = chip.left + (chip.bottom - chip.top) * 2;
        unsigned color = settings_.view.displayColor;
        switch (id) {
        case Accent: color = settings_.accent; break;
        case KeyColor: color = settings_.view.lights[0].rgb; break;
        case FillColor: color = settings_.view.lights[1].rgb; break;
        case RimColor: color = settings_.view.lights[2].rgb; break;
        }
        fill(item.hDC, chip, swatch(color));
        border(item.hDC, chip, Muted);
        bounds.left = chip.right + 12;
    } else {
        bounds.left += 10;
    }
    bounds.right -= 8;
    if (colorButton && id != Accent && id != Tint) return;
    const auto caption = value(item.hwndItem);
    if (!caption.empty()) write(item.hDC, bounds, caption, disabled ? RGB(94,94,94) :
        active || focus ? RGB(245,245,245) : Muted, id == Close ? DT_CENTER : DT_LEFT);
}

void SettingsPanel::paint(HDC dc)
{
    RECT client{};
    GetClientRect(window_, &client);
    fill(dc, client, Background);
    const auto x = [&](int p) { return MulDiv(p, client.right, PanelWidth); };
    const auto y = [&](int p) { return MulDiv(p, client.bottom, PanelHeight); };
    const auto accent = swatch(settings_.accent);
    fill(dc, {x(20), y(15), x(28), y(23)}, accent);
    if (font_) SelectObject(dc, font_);
    write(dc, {x(44), y(5), x(610), y(33)}, translated(L"H O L O G R A M   V I E W E R", L"Г О Л О Г Р А М М Ы"), Muted);
    write(dc, {x(673), y(5), x(892), y(33)}, std::to_wstring(catalog_.size()) +
        translated(L" MODELS", L" · МОДЕЛИ"), Muted, DT_RIGHT);
    for (const int row : {38, 81, 467}) fill(dc, {0, y(row), client.right, y(row) + 1}, PanelLine);
    const int columns = page_ == 1 ? 4 : page_ == 5 ? 3 : 2;
    for (int col = 0; col < columns; ++col) {
        const int left = MulDiv(col, client.right, columns);
        const int right = MulDiv(col + 1, client.right, columns);
        fill(dc, {left + x(20), y(120), right - x(20), y(120) + 1}, PanelLine);
        if (col) fill(dc, {left, y(94), left + 1, y(456)}, PanelLine);
    }
    border(dc, client, PanelLine);
}

void SettingsPanel::drawTabs(HWND window)
{
    PAINTSTRUCT ps{};
    const auto dc = BeginPaint(window, &ps);
    RECT client{};
    GetClientRect(window, &client);
    fill(dc, client, Background);
    const auto tab = TabCtrl_GetCurSel(window);
    if (font_) SelectObject(dc, font_);
    SetTextCharacterExtra(dc, std::max(1, int(client.bottom) / 26));
    for (int i = 0; i < TabCtrl_GetItemCount(window); ++i) {
        RECT bounds{};
        TabCtrl_GetItemRect(window, i, &bounds);
        wchar_t title[32]{};
        TCITEMW entry{};
        entry.mask = TCIF_TEXT;
        entry.pszText = title;
        entry.cchTextMax = int(std::size(title));
        TabCtrl_GetItem(window, i, &entry);
        const auto accent = swatch(settings_.accent);
        const bool current = i == tab;
        if (current) {
            fill(dc, {bounds.left, client.bottom - 3, bounds.right, client.bottom}, accent);
            if (GetFocus() == window) border(dc, bounds, accent);
        }
        bounds.bottom = client.bottom - 3;
        write(dc, bounds, title, current ? RGB(250,250,250) : Muted, DT_CENTER);
    }
    EndPaint(window, &ps);
}

void SettingsPanel::drawCombo(HWND window)
{
    PAINTSTRUCT ps{};
    const auto dc = BeginPaint(window, &ps);
    RECT rect{};
    GetClientRect(window, &rect);
    fill(dc, rect, Background);
    border(dc, rect, GetFocus() == window ? swatch(settings_.accent) : PanelLine);
    if (font_) SelectObject(dc, font_);
    const int arrow = rect.right - rect.bottom;
    write(dc, {10, 0, arrow, rect.bottom}, comboItem(window, int(choice(window))), Muted);
    write(dc, {arrow, 0, rect.right, rect.bottom}, L"⌄", Muted, DT_CENTER);
    EndPaint(window, &ps);
}

void SettingsPanel::drawSlider(const NMCUSTOMDRAW& item)
{
    RECT client{}, thumb{}, channel{};
    const auto window = item.hdr.hwndFrom;
    GetClientRect(window, &client);
    SendMessageW(window, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
    SendMessageW(window, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
    fill(item.hdc, client, Background);
    const int middle = client.bottom / 2;
    fill(item.hdc, {channel.left, middle - 1, channel.right, middle + 1}, PanelLine);
    const int radius = std::max(3, int(client.bottom) / 4);
    if (GetDlgCtrlID(window) == Rate) {
        const int half = (thumb.right - thumb.left) / 2;
        for (int mark : {30, 60}) {
            const int tick = channel.left + half + MulDiv(channel.right - channel.left - 2*half, mark, MaxFps + 1);
            fill(item.hdc, {tick - 1, middle - radius, tick + 1, middle + radius}, Muted);
        }
    }
    const int center = (thumb.left + thumb.right) / 2;
    fill(item.hdc, {center - radius, middle - radius, center + radius, middle + radius},
        IsWindowEnabled(window) ? swatch(settings_.accent) : PanelLine);
    if (GetFocus() == window) border(item.hdc, client, Muted);
}

void SettingsPanel::sampleFps()
{
    const auto now = GetTickCount64();
    const auto [frames, size] = stats_();
    text(control(Resolution), size[0] ? std::wstring(translated(L"Scene  ", L"Сцена  ")) +
        std::to_wstring(size[0]) + L" × " + std::to_wstring(size[1]) + L" px" : L"");
    if (fpsTime_ && now > fpsTime_ && frames >= fpsFrames_)
        text(control(FpsLabel), L"FPS  " + number(1000.f * float(frames - fpsFrames_) / float(now - fpsTime_)));
    fpsTime_ = now;
    fpsFrames_ = frames;
}

INT_PTR CALLBACK SettingsPanel::procedure(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_INITDIALOG) {
        auto* panel = reinterpret_cast<SettingsPanel*>(l);
        panel->window_ = window;
        SetWindowLongPtrW(window, DWLP_USER, reinterpret_cast<LONG_PTR>(panel));
    }
    auto* panel = reinterpret_cast<SettingsPanel*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!panel) return FALSE;
    try {
        switch (message) {
        case WM_INITDIALOG:
            SetWindowTextW(window, L"HologramD3D11 Settings");
            panel->background_ = CreateSolidBrush(Background);
            panel->createControls();
            panel->layout();
            return TRUE;
        case WM_NOTIFY: {
            const auto& notify = *reinterpret_cast<const NMHDR*>(l);
            if (notify.idFrom == Tabs && notify.code == TCN_SELCHANGE) {
                TCITEMW item{};
                item.mask = TCIF_PARAM;
                if (TabCtrl_GetItem(notify.hwndFrom, TabCtrl_GetCurSel(notify.hwndFrom), &item))
                    panel->showPage(int(item.lParam));
                return TRUE;
            }
            if (notify.code == NM_CUSTOMDRAW && notify.idFrom != Tabs) {
                const auto& custom = *reinterpret_cast<const NMCUSTOMDRAW*>(l);
                if (custom.dwDrawStage == CDDS_PREPAINT) {
                    panel->drawSlider(custom);
                    SetWindowLongPtrW(window, DWLP_MSGRESULT, CDRF_SKIPDEFAULT);
                    return TRUE;
                }
            }
            break;
        }
        case WM_COMMAND:
            if (LOWORD(w) == IDCANCEL) panel->close();
            else if (HIWORD(w) == BN_CLICKED || HIWORD(w) == LBN_SELCHANGE || HIWORD(w) == LBN_DBLCLK ||
                     HIWORD(w) == CBN_SELCHANGE)
                panel->action(LOWORD(w), HIWORD(w));
            return TRUE;
        case WM_HSCROLL:
            if (l) panel->slide(GetDlgCtrlID(reinterpret_cast<HWND>(l)), LOWORD(w));
            return TRUE;
        case WM_NCHITTEST: {
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(window, &point);
            RECT rect{};
            GetClientRect(window, &rect);
            if (point.y >= 0 && point.y < MulDiv(38, rect.bottom, PanelHeight) &&
                point.x >= 0 && point.x < MulDiv(907, rect.right, PanelWidth)) {
                SetWindowLongPtrW(window, DWLP_MSGRESULT, HTCAPTION);
                return TRUE;
            }
            break;
        }
        case WM_ENTERSIZEMOVE:
            panel->moving_ = true;
            return TRUE;
        case WM_EXITSIZEMOVE: {
            panel->moving_ = false;
            RECT rect{};
            if (GetWindowRect(window, &rect)) panel->move_({rect.left, rect.top});
            return TRUE;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            const HDC dc = BeginPaint(window, &ps);
            panel->paint(dc);
            EndPaint(window, &ps);
            return TRUE;
        }
        case WM_ERASEBKGND: return TRUE;
        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(l);
            const int state = SaveDC(item.hDC);
            panel->draw(item);
            if (state) RestoreDC(item.hDC, state);
            return TRUE;
        }
        case WM_MEASUREITEM:
            reinterpret_cast<MEASUREITEMSTRUCT*>(l)->itemHeight = 28;
            return TRUE;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORBTN: {
            const auto dc = reinterpret_cast<HDC>(w);
            SetBkColor(dc, Background);
            SetTextColor(dc, Muted);
            return reinterpret_cast<INT_PTR>(panel->background_);
        }
        case WM_TIMER:
            if (w == 1) panel->sampleFps();
            return TRUE;
        case WM_CLOSE: panel->close(); return TRUE;
        case PickerNotice: panel->pickerDone(); return TRUE;
        case ColorNotice:
            panel->change_([w, l](Settings& s) {
                const auto rgb = unsigned(l);
                switch (w) {
                case KeyColor: s.view.lights[0].rgb = rgb; break;
                case FillColor: s.view.lights[1].rgb = rgb; break;
                case RimColor: s.view.lights[2].rgb = rgb; break;
                case Tint: s.view.displayColor = rgb; break;
                case Accent: s.accent = rgb; break;
                }
            });
            return TRUE;
        case WM_DPICHANGED: {
            const auto& rect = *reinterpret_cast<const RECT*>(l);
            SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            return TRUE;
        }
        case WM_SIZE: panel->layout(); return TRUE;
        case WM_NCDESTROY:
            panel->window_ = nullptr;
            SetWindowLongPtrW(window, DWLP_USER, 0);
            break;
        }
    } catch (const std::exception&) {
        SetWindowTextW(panel->control(ModelStatus), L"Invalid setting or path.");
    }
    return FALSE;
}

LRESULT CALLBACK SettingsPanel::keys(HWND window, UINT message, WPARAM w, LPARAM l,
                                     UINT_PTR, DWORD_PTR data)
{
    auto& panel = *reinterpret_cast<SettingsPanel*>(data);
    const int id = GetDlgCtrlID(window);
    if ((id == Tabs || id == Clips || id == EnvType || id == GlyphFont || id == GpuPicker) && message == WM_PAINT) {
        if (id == Tabs) panel.drawTabs(window);
        else panel.drawCombo(window);
        return 0;
    }
    if ((id == Tabs || id == Clips || id == EnvType || id == GlyphFont || id == GpuPicker) && message == WM_ERASEBKGND) return 1;
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS) InvalidateRect(window, nullptr, FALSE);
    if (id == Catalog && message == WM_MOUSEWHEEL) {
        const auto top = SendMessageW(window, LB_GETTOPINDEX, 0, 0);
        const auto count = SendMessageW(window, LB_GETCOUNT, 0, 0);
        RECT area{};
        GetClientRect(window, &area);
        const auto row = std::max<LRESULT>(1, SendMessageW(window, LB_GETITEMHEIGHT, 0, 0));
        const auto last = std::max<LRESULT>(0, count - area.bottom / row);
        SendMessageW(window, LB_SETTOPINDEX,
            std::clamp(top - GET_WHEEL_DELTA_WPARAM(w) * 3 / WHEEL_DELTA, LRESULT(0), last), 0);
        return 0;
    }
    if (message == WM_KEYDOWN && w == VK_TAB) {
        SetFocus(GetNextDlgTabItem(panel.window_, window, (GetKeyState(VK_SHIFT) & 0x8000) != 0));
        return 0;
    }
    if (message == WM_KEYDOWN && w == VK_RETURN && (id == Catalog || id == Folder)) {
        panel.action(id == Folder ? Refresh : Catalog, BN_CLICKED);
        return 0;
    }
    if (message == WM_KEYDOWN && w == VK_ESCAPE) {
        panel.close();
        return 0;
    }
    if (message == WM_CHAR && (w == VK_TAB || w == VK_ESCAPE || (w == VK_RETURN && (id == Catalog || id == Folder)))) return 0;
    return DefSubclassProc(window, message, w, l);
}
