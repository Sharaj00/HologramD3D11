#include "panel.h"

#include <algorithm>
#include <commctrl.h>
#include <cmath>
#include <memory>
#include <sstream>
#include <windowsx.h>
#include <dwmapi.h>
#include "RainmeterAPI.h"

namespace {
constexpr wchar_t WindowClass[] = L"HologramD3D11.Presentation";
constexpr UINT SyncMessage = WM_APP + 1;
constexpr UINT ModifierNotice = WM_APP + 5;
constexpr UINT ResizeWheel = WM_APP + 6;
constexpr UINT HitPoint = WM_APP + 8;
constexpr UINT GestureStart = WM_APP + 9;
constexpr UINT GestureMove = WM_APP + 10;
constexpr UINT GestureEnd = WM_APP + 11;
enum class Drag : unsigned { None, Orbit, Move };
extern "C" IMAGE_DOS_HEADER __ImageBase;

HINSTANCE module() { return reinterpret_cast<HINSTANCE>(&__ImageBase); }

unsigned color(std::wistream& in)
{
    std::wstring value;
    in >> value;
    if (!value.empty() && value.front() == L'#') value.erase(0, 1);
    if (value.size() != 6 || value.find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos)
        throw std::runtime_error("Colors require six hexadecimal RGB digits.");
    return unsigned(std::stoul(value, nullptr, 16));
}

struct DpiScope {
    DPI_AWARENESS_CONTEXT previous =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~DpiScope() { if (previous) SetThreadDpiAwarenessContext(previous); }
};

// The visual window is always mouse-transparent. Only modified gestures over
// the model silhouette are routed through the owning Rainmeter UI thread.
struct PlacementInput {
    std::vector<HWND> windows;
    HHOOK keyboard = nullptr, pointer = nullptr;
    unsigned modifiers = 0;
    HWND dragWindow = nullptr;
    Drag drag = Drag::None;
    bool consumedDown = false;
};
thread_local PlacementInput placementInput;

struct Measure;
// Only live measures on this Rainmeter UI thread are discoverable.
thread_local std::vector<Measure*> measures;

bool ctrlDown() { return (placementInput.modifiers & 3) != 0; }
bool shiftDown() { return (placementInput.modifiers & 12) != 0; }
bool dragModifier(Drag drag) { return drag == Drag::Move ? ctrlDown() : shiftDown(); }

HWND modelAt(POINT point, Drag gesture)
{
    const DpiScope dpi;
    const auto under = GetAncestor(WindowFromPoint(point), GA_ROOT);
    const auto& windows = placementInput.windows;
    const LPARAM position = MAKELPARAM(point.x, point.y);
    for (HWND current = GetTopWindow(nullptr); current && current != under;
         current = GetWindow(current, GW_HWNDNEXT)) {
        if (std::find(windows.begin(), windows.end(), current) != windows.end() &&
            SendMessageW(current, HitPoint, WPARAM(gesture), position)) return current;
    }
    return nullptr;
}

void endPointerDrag()
{
    auto& input = placementInput;
    if (input.dragWindow) PostMessageW(input.dragWindow, GestureEnd, 0, 0);
    input.dragWindow = nullptr;
    input.drag = Drag::None;
}

void updatePointerHook();

LRESULT CALLBACK placementPointer(int code, WPARAM message, LPARAM args)
{
    auto& input = placementInput;
    if (code != HC_ACTION) return CallNextHookEx(nullptr, code, message, args);
    const auto& event = *reinterpret_cast<const MSLLHOOKSTRUCT*>(args);
    const LPARAM position = MAKELPARAM(event.pt.x, event.pt.y);
    if (message == WM_LBUTTONUP && input.consumedDown) {
        endPointerDrag();
        input.consumedDown = false;
        for (auto window : input.windows) PostMessageW(window, ModifierNotice, 0, 0);
        return 1;
    }
    if (message == WM_MOUSEMOVE && input.dragWindow) {
        PostMessageW(input.dragWindow, GestureMove, 0, position);
        return CallNextHookEx(nullptr, code, message, args);
    }
    if (message == WM_LBUTTONDOWN && !input.consumedDown && (ctrlDown() || shiftDown())) {
        const auto mode = ctrlDown() ? Drag::Move : Drag::Orbit;
        const HWND target = modelAt(event.pt, mode);
        if (target && PostMessageW(target, GestureStart, WPARAM(mode), position)) {
            input.dragWindow = target;
            input.drag = mode;
            input.consumedDown = true;
            return 1;
        }
    }
    if (message == WM_MOUSEWHEEL && ctrlDown() && !input.dragWindow) {
        const HWND target = modelAt(event.pt, Drag::Move);
        if (target && PostMessageW(target, ResizeWheel, event.mouseData, position)) return 1;
    }
    return CallNextHookEx(nullptr, code, message, args);
}

void updatePointerHook()
{
    auto& input = placementInput;
    const bool needed = !input.windows.empty() && (input.modifiers || input.consumedDown);
    if (needed && !input.pointer) input.pointer = SetWindowsHookExW(WH_MOUSE_LL, placementPointer, module(), 0);
    if (!needed && input.pointer) {
        UnhookWindowsHookEx(input.pointer);
        input.pointer = nullptr;
    }
}

LRESULT CALLBACK placementKey(int code, WPARAM message, LPARAM args)
{
    if (code == HC_ACTION) {
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(args);
        const auto key = event.vkCode;
        const unsigned bit = key == VK_LCONTROL ? 1u : key == VK_RCONTROL ? 2u :
            key == VK_LSHIFT ? 4u : key == VK_RSHIFT ? 8u :
            key == VK_CONTROL ? ((event.flags & LLKHF_EXTENDED) ? 2u : 1u) :
            key == VK_SHIFT ? (event.scanCode == 0x36 ? 8u : 4u) : 0u;
        if (bit) {
            auto& input = placementInput;
            const auto before = input.modifiers;
            if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) input.modifiers |= bit;
            else input.modifiers &= ~bit;
            if (input.dragWindow && !dragModifier(input.drag)) endPointerDrag();
            if (before != input.modifiers)
                for (HWND window : input.windows) PostMessageW(window, ModifierNotice, 0, 0);
        }
    }
    return CallNextHookEx(nullptr, code, message, args);
}

void trackPlacement(HWND window, bool track)
{
    auto& input = placementInput;
    if (track) {
        input.windows.push_back(window);
        if (!input.keyboard) {
            const unsigned keys[] = {VK_LCONTROL, VK_RCONTROL, VK_LSHIFT, VK_RSHIFT};
            for (unsigned i = 0; i < std::size(keys); ++i)
                if (GetAsyncKeyState(keys[i]) & 0x8000) input.modifiers |= 1u << i;
            input.keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, placementKey, module(), 0);
        }
    } else {
        if (input.dragWindow == window) endPointerDrag();
        std::erase(input.windows, window);
        if (input.windows.empty()) {
            if (input.keyboard) UnhookWindowsHookEx(input.keyboard);
            input.keyboard = nullptr;
            input.modifiers = 0;
            input.consumedDown = false;
            std::vector<HWND>().swap(input.windows);
        }
    }
    updatePointerHook();
}

struct Measure {
    explicit Measure(void* api) : rm(api), skin(RmGetSkinWindow(api)), context(RmGetSkin(api)),
        config(RmReplaceVariables(api, L"#CURRENTCONFIG#")), measureName(RmGetMeasureName(api)) {}
    ~Measure()
    {
        std::erase(measures, this);
        if (subclassed) RemoveWindowSubclass(skin, skinProc, reinterpret_cast<UINT_PTR>(this));
        close();
        if (measures.empty()) std::vector<Measure*>().swap(measures);
    }

    static bool same(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

    bool targets(const Measure& candidate) const
    {
        return kind == Kind::Settings && candidate.kind == Kind::Renderer &&
            same(targetConfig, candidate.config) && same(targetMeasure, candidate.measureName);
    }

    Measure* target() const
    {
        for (auto* measure : measures)
            if (measure->worker && !measure->closing && targets(*measure)) return measure;
        return nullptr;
    }

    void reloadSettings()
    {
        if (!skin || GetWindowThreadProcessId(skin, nullptr) != GetCurrentThreadId()) return;
        targetConfig = RmReadString(rm, L"TargetConfig", L"HologramD3D11");
        targetMeasure = RmReadString(rm, L"TargetMeasure", L"Hologram");
        const bool first = !panel;
        if (first) {
            subclassed = SetWindowSubclass(skin, skinProc, reinterpret_cast<UINT_PTR>(this),
                reinterpret_cast<DWORD_PTR>(this)) != FALSE;
            if (!subclassed) return;
            panel = std::make_unique<SettingsPanel>(
                [this](const std::wstring& cmd) {
                    if (cmd == L"ClosePanel") RmExecute(context, L"!DeactivateConfig");
                    else if (auto* linked = target()) linked->command(cmd.c_str());
                },
                [this](const SettingsPanel::Edit& edit) {
                    if (auto* linked = target()) {
                        edit(linked->settings);
                        linked->changed(true);
                    }
                },
                [this] {
                    const auto* linked = target();
                    return linked ? linked->worker->frameStats() : FrameStats{};
                },
                [this](POINT point) {
                    if (!skin) return;
                    const DpiScope dpi;
                    // Convert the owner's actual position on the destination monitor.
                    if (!SetWindowPos(skin, nullptr, point.x, point.y, 0, 0,
                            SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER)) return;
                    RECT rect{};
                    if (!GetWindowRect(skin, &rect)) return;
                    point = {rect.left, rect.top};
                    if (!PhysicalToLogicalPointForPerMonitorDPI(skin, &point)) return;
                    const auto move = L"!Move " + std::to_wstring(point.x) + L" " + std::to_wstring(point.y);
                    RmExecute(context, move.c_str());
                });
        }
        if (first && RmReadInt(rm, L"OpenOnLoad", 1)) showSettings(false);
        else updatePanel();
    }

    void showSettings(bool focus)
    {
        if (!panel || !skin) return;
        updatePanel();
        panel->show(skin, module(), focus);
        updatePanel();
    }

    bool open()
    {
        if (!skin || GetWindowThreadProcessId(skin, nullptr) != GetCurrentThreadId()) return false;
        WNDCLASSW cls{};
        cls.lpfnWndProc = windowProc;
        cls.hInstance = module();
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = WindowClass;
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        registered = true;

        DpiScope dpi;
        window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP |
            WS_EX_LAYERED | WS_EX_TRANSPARENT, WindowClass, WindowClass, WS_POPUP | WS_DISABLED,
            0, 0, 1, 1, skin, nullptr, module(), this);
        if (!window) return false;
        // The layered flag makes WS_EX_TRANSPARENT apply to cross-process input.
        // DirectComposition still supplies the window pixels without a redirection bitmap.
        if (!SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA)) return false;
        subclassed = SetWindowSubclass(skin, skinProc, reinterpret_cast<UINT_PTR>(this),
            reinterpret_cast<DWORD_PTR>(this)) != FALSE;
        if (subclassed) {
            trackPlacement(window, true);
            if (!placementInput.keyboard)
                RmLog(rm, LOG_WARNING, L"HologramD3D11: the Ctrl placement shortcut is unavailable.");
        }
        return subclassed;
    }

    void close()
    {
        if (closing) return;
        closing = true;
        if (window) trackPlacement(window, false);
        panel.reset();
        if (worker) {
            try { updatePanel(); }
            catch (...) {}
        }
        worker.reset();
        storage.reset();
        if (window) {
            DestroyWindow(window);
            window = nullptr;
        }
        if (registered) {
            UnregisterClassW(WindowClass, module());
            registered = false;
        }
        closing = false;
    }

    void reload()
    {
        if (kind == Kind::Unknown)
            kind = same(RmReadString(rm, L"Role", L"Render"), L"Settings") ? Kind::Settings : Kind::Renderer;
        if (kind == Kind::Settings) {
            reloadSettings();
            return;
        }
        const auto sibling = config + L"\\Settings";
        settingsConfig = RmReadString(rm, L"SettingsConfig", sibling.c_str());
        x = option(L"OverlayX", 0, -8192, 8192);
        y = option(L"OverlayY", 0, -8192, 8192);
        if (!window && !open()) {
            close();
            RmLog(rm, LOG_ERROR, L"HologramD3D11: could not create the overlay on the skin window thread.");
            return;
        }
        base = fs::path(RmPathToAbsolute(rm, L".")).lexically_normal();
        const auto readPath = [&](const wchar_t* name, const wchar_t* fallback) {
            return localPath(base, std::wstring(RmReadString(rm, name, fallback)));
        };
        defaults = {};
        defaults.width = unsigned(option(L"OverlayWidth", 360, 32, 2048));
        defaults.height = unsigned(option(L"OverlayHeight", 360, 32, 2048));
        defaults.windowSize = std::max(defaults.width, defaults.height);
        defaults.view.fps = unsigned(option(L"FrameRate", 60, 0, MaxFps));
        defaults.view.probe = option(L"Probe", 1, 0, 1) != 0;
        defaults.view.unlit = option(L"Unlit", 0, 0, 1) != 0;
        defaults.view.play = option(L"Play", 1, 0, 1) != 0;
        defaults.view.spin = DirectX::XMConvertToRadians(float(option(L"Spin", 0, -720, 720)));
        defaults.interactive = option(L"Interactive", 0, 0, 1) != 0;
        defaults.model = readPath(L"Model", L"");
        defaults.folder = readPath(L"ModelsPath", L"@Resources/models");
        defaults.clip = RmReadString(rm, L"Clip", L"");
        validate(defaults);
        const auto key = settingsKey(defaults);
        const auto path = readPath(L"SettingsFile", L"HologramD3D11.settings");
        if (!worker) worker = std::make_unique<RenderWorker>(window, readPath(L"Diagnostics", L""),
            readPath(L"BlenderPath", L""));
        if (!storage || settingsFile != path || iniKey != key) {
            storage.reset();
            settingsFile = path;
            iniKey = key;
            settings = defaults;
            settings.interactive = true;
            settings.model.clear();
            settings.clip.clear();
            restorePending = true;
            allowProbe = false;
            changedBeforeRestore = modelBeforeRestore = environmentBeforeRestore = false;
            storage = std::make_unique<SkinStorage>(window, path, key);
        }
        changed(false);
    }

    void updatePanel()
    {
        if (kind == Kind::Settings) {
            if (!panel) return;
            if (auto* linked = target())
                panel->update(linked->settings, linked->active, linked->catalog, linked->displayStatus(),
                    linked->catalogStatus, true, linked->worker->gpuState());
            else
                panel->update({}, {}, {}, L"Render skin is unloaded", L"", false);
        } else {
            for (auto* measure : measures)
                if (measure->targets(*this)) measure->updatePanel();
        }
    }

    std::wstring displayStatus() const
    {
        if (kind == Kind::Settings) {
            const auto* linked = target();
            return linked ? linked->displayStatus() : L"Render skin is unloaded";
        }
        if (!worker) return L"Unavailable";
        const auto status = worker->status();
        return notice.empty() ? status : notice + L" | " + status;
    }

    void save()
    {
        if (storage && !restorePending) storage->save(settings);
    }

    void changed(bool persist)
    {
        validate(settings);
        applyInput();
        publishNeeded = true;
        queueSync();
        if (persist) {
            changedBeforeRestore = true;
            save();
        }
        updatePanel();
    }

    void storageNotice()
    {
        if (!storage) return;
        auto event = storage->take();
        if (!event.storageStatus.empty()) notice = std::move(event.storageStatus);
        if (event.loaded) {
            restorePending = false;
            allowProbe = event.missing && defaults.model.empty() && !modelBeforeRestore;
            auto restored = event.settings.value_or(defaults);
            if (!event.settings) restored.interactive = true;
            if (!changedBeforeRestore) settings = restored;
            settings.model = active.id ? active.path : event.settings ? restored.model : fs::path{};
            settings.clip = active.id && active.clip >= 0 ? std::to_wstring(active.clip) :
                !active.id && event.settings ? restored.clip : L"";
            settings.environment = worker->environment();
            if (!modelBeforeRestore && !restored.model.empty())
                request(restored.model, restored.clip);
            if (!environmentBeforeRestore && restored.environment != settings.environment)
                worker->requestEnvironment(restored.environment);
            changed(false);
            if (changedBeforeRestore) save();
            refreshCatalog();
        }
        if (event.catalog) {
            catalog = std::move(*event.catalog);
            catalogStatus = std::move(event.catalogStatus);
        }
        updatePanel();
    }

    void renderNotice()
    {
        if (!worker) return;
        auto selection = worker->selection();
        if (selection.id != active.id || selection.clip != active.clip) {
            active = std::move(selection);
            settings.model = active.path;
            settings.clip = active.clip >= 0 ? std::to_wstring(active.clip) : L"";
            queueSync();
            save();
        }
        const auto environment = worker->environment();
        if (environment != settings.environment) {
            settings.environment = environment;
            save();
        }
        updatePanel();
    }

    void refreshCatalog()
    {
        if (storage && !settings.folder.empty()) {
            catalogStatus = L"Scanning folder...";
            catalog.clear();
            storage->scan(settings.folder);
        }
        updatePanel();
    }

    void command(const wchar_t* args)
    {
        std::wistringstream stream(args);
        stream.imbue(std::locale::classic());
        std::wstring name;
        stream >> name;
        const auto is = [&](const wchar_t* key) { return _wcsicmp(name.c_str(), key) == 0; };
        if (kind == Kind::Settings) {
            if (is(L"Open") || is(L"Settings")) showSettings(true);
            else if ((is(L"Close") || is(L"Hide")) && panel) panel->close();
            return;
        }
        if (!worker) return;
        if (!is(L"Settings")) notice.clear();
        try {
            if (is(L"Settings")) {
                for (auto* measure : measures) {
                    if (measure->kind != Kind::Settings || !same(measure->config, settingsConfig)) continue;
                    if (measure->targets(*this)) measure->showSettings(true);
                    else notice = L"The settings skin targets a different render measure.";
                    return;
                }
                if (!settingsConfig.empty() && settingsConfig.find_first_of(L"\"[]\r\n") == std::wstring::npos) {
                    const auto quotedConfig = L"\"" + settingsConfig + L"\"";
                    const auto open = L"[!ActivateConfig " + quotedConfig +
                        L" HologramD3D11Settings.ini][!CommandMeasure HologramPanel Open " + quotedConfig + L"]";
                    RmExecute(context, open.c_str());
                }
                return;
            }
            if (is(L"Load")) {
                std::wstring path;
                if (std::getline(stream >> std::ws, path) && !path.empty()) {
                    request(localPath(base, path), L"");
                    if (restorePending) changedBeforeRestore = modelBeforeRestore = true;
                }
                updatePanel();
                return;
            }
            if (is(L"Clip")) {
                std::wstring selection;
                std::getline(stream >> std::ws, selection);
                if (worker->selectClip(selection)) {
                    view.rest = false;
                    renderNotice();
                } else {
                    notice = L"Animation clip not found on the active model.";
                    updatePanel();
                    return;
                }
            } else if (is(L"Catalog") || is(L"RefreshCatalog")) {
                std::wstring path;
                if (std::getline(stream >> std::ws, path) && !path.empty()) {
                    settings.folder = localPath(base, path);
                    changedBeforeRestore = true;
                    save();
                }
                refreshCatalog();
                return;
            } else if (is(L"Input")) {
                std::wstring mode;
                stream >> mode;
                if (mode != L"orbit" && mode != L"pass") return;
                interactive = mode == L"orbit";
            } else if (is(L"Show") || is(L"Hide")) {
                hidden = is(L"Hide");
                changed(false);
                return;
            } else if (is(L"Resize")) {
                int w, h;
                if (!(stream >> w >> h)) return;
                width = unsigned(std::clamp(w, 32, 2048));
                height = unsigned(std::clamp(h, 32, 2048));
                settings.autoSize = false;
                settings.windowSize = std::max(width, height);
            } else if (is(L"WindowSize")) {
                unsigned length;
                if (!(stream >> length)) return;
                settings.windowSize = length;
                settings.autoSize = true;
                view.zoom = 1;
            } else if (is(L"Spin")) {
                float degrees;
                if (!(stream >> degrees)) return;
                view.spin = DirectX::XMConvertToRadians(degrees);
            } else if (is(L"Pause") || is(L"Play") || is(L"Rest")) {
                view.play = is(L"Play");
                view.rest = is(L"Rest") || (view.rest && is(L"Pause"));
            } else if (is(L"ResetOrbit") || is(L"Frame")) {
                view.yaw = view.pitch = 0;
                if (is(L"Frame")) view.zoom = 1;
            } else if (is(L"Camera")) {
                auto next = view;
                int w, h;
                float zoom, spin;
                if (!(stream >> next.orthographic >> next.fov >> zoom
                      >> next.orientX >> next.orientY >> next.orientZ >> w >> h >> spin >> next.damping))
                    throw std::runtime_error("Invalid camera.");
                next.zoom = zoom / 100;
                next.spin = DirectX::XMConvertToRadians(spin);
                width = unsigned(std::clamp(w, 32, 2048));
                height = unsigned(std::clamp(h, 32, 2048));
                settings.autoSize = false;
                settings.windowSize = std::max(width, height);
                view = next;
            } else if (is(L"Speed")) {
                float amount;
                if (!(stream >> amount)) return;
                view.speed = amount;
            } else if (is(L"GPU")) {
                unsigned index;
                const auto gpu = worker->gpuState();
                if (!(stream >> index) || index > gpu.options.size())
                    throw std::runtime_error("Choose GPU 0 for Auto or an available adapter number.");
                view.gpu = index ? gpu.options[index - 1].id : GpuId{};
            } else if (is(L"FrameRate")) {
                int rate;
                if (!(stream >> rate)) return;
                view.fps = unsigned(std::clamp(rate, 0, int(MaxFps)));
            } else if (is(L"OnDemand")) {
                if (!(stream >> view.onDemand)) return;
            } else if (is(L"ResetPlacement")) {
                settings.placementX = settings.placementY = 0;
                width = defaults.width;
                height = defaults.height;
                settings.windowSize = defaults.windowSize;
                settings.autoSize = true;
                view.zoom = 1;
            } else if (is(L"Shading")) {
                int shading;
                if (!(stream >> shading) || shading < 0 || shading > 2) return;
                view.unlit = shading == 1;
                view.pbr = shading == 2;
            } else if (is(L"Lights")) {
                auto next = view;
                if (!(stream >> next.exposure >> next.environmentIntensity >> next.followCamera))
                    throw std::runtime_error("Invalid lighting settings.");
                for (auto& light : next.lights) {
                    if (!(stream >> light.intensity)) throw std::runtime_error("Invalid light intensity.");
                    light.rgb = color(stream);
                }
                view = next;
            } else if (is(L"Adaptive")) {
                int enabled;
                if (!(stream >> enabled)) return;
                view.adaptive = enabled != 0;
            } else if (is(L"Ascii")) {
                auto next = view;
                unsigned mode = 0;
                int glyphHeight;
                if (!(stream >> glyphHeight)) return;
                // Older skins passed density and, optionally, motion before the mode.
                const auto start = stream.tellg();
                bool parsed = false;
                for (int legacy = 0; legacy <= 2 && !parsed; ++legacy) {
                    stream.clear();
                    stream.seekg(start);
                    float unused;
                    for (int i = 0; i < legacy; ++i) stream >> unused;
                    parsed = (stream >> mode >> next.vertexColor) && (stream >> std::ws).eof();
                }
                if (!parsed) return;
                if (mode > unsigned(AsciiMode::Classic)) return;
                // Mode 1 remains an alias for old skin commands. Vertex color selects the source.
                next.asciiMode = mode == unsigned(AsciiMode::Classic) ? AsciiMode::Classic : AsciiMode::Standard;
                if (next.asciiMode == AsciiMode::Classic) {
                    next.classicHeight = unsigned(std::max(0, glyphHeight));
                } else {
                    next.glyphHeight = unsigned(std::max(0, glyphHeight));
                }
                next.display = Display::Ascii;
                view = next;
            } else if (is(L"Bloom")) {
                auto next = view;
                int quality;
                if (!(stream >> next.glow >> next.bloomSpread >> quality)) return;
                next.bloomQuality = unsigned(std::clamp(quality, 0, 2));
                view = next;
            } else if (is(L"Glow")) {
                float amount;
                if (!(stream >> amount)) return;
                view.glow = amount;
            } else if (is(L"Graphics")) {
                auto next = view;
                unsigned mode;
                bool aa;
                float scale;
                if (!(stream >> mode >> next.fps >> scale >> next.nearest >> aa
                      >> next.edgeSize >> next.pointSize))
                    throw std::runtime_error("Invalid graphics settings.");
                next.fps = std::min(next.fps, MaxFps);
                next.display = Display(mode);
                next.antialiasing = aa ? Antialiasing::Ssaa2 : Antialiasing::Off;
                next.renderScale = scale / 100;
                next.displayColor = color(stream);
                view = next;
            } else if (is(L"Antialiasing")) {
                std::wstring mode;
                stream >> mode;
                const wchar_t* names[] = {L"Off", L"SSAA", L"CMAA2", L"", L"FXAA", L"TAA", L"SMAA", L"Progressive"};
                const auto found = std::find_if(std::begin(names), std::end(names),
                    [&](const wchar_t* item) { return same(mode, item); });
                if (mode.empty() || found == std::end(names)) throw std::runtime_error("Unknown antialiasing mode.");
                view.antialiasing = Antialiasing(found - std::begin(names));
            } else if (is(L"Environment")) {
                std::wstring source;
                std::getline(stream >> std::ws, source);
                if (source.empty()) return;
                if (_wcsicmp(source.c_str(), L"None") == 0) source = L"None";
                else if (_wcsicmp(source.c_str(), L"Studio") == 0) source = L"Studio";
                else source = localPath(base, source).wstring();
                worker->requestEnvironment(std::move(source));
                changedBeforeRestore = environmentBeforeRestore = true;
                updatePanel();
                return;
            } else if (is(L"PanelText")) {
                if (!(stream >> settings.largeText)) return;
            } else if (is(L"ResetSettings")) {
                worker->requestEnvironment(defaults.environment);
                environmentBeforeRestore = true;
                const bool play = view.play, rest = view.rest;
                const float speed = view.speed;
                view = defaults.view;
                view.play = play;
                view.rest = rest;
                view.speed = speed;
                width = defaults.width;
                height = defaults.height;
                settings.windowSize = defaults.windowSize;
                settings.autoSize = true;
            } else if (is(L"Diagnostics")) {
                const auto gpu = worker->gpuState();
                auto details = worker->status() + L" | Models: " + std::to_wstring(catalog.size()) +
                    L" | GPU: " + gpu.active + (gpu.fallback ? L" (fallback)" : L"");
                for (size_t i = 0; i < gpu.options.size(); ++i)
                    details += L" | GPU " + std::to_wstring(i + 1) + L" " + gpu.options[i].name;
                RmLog(rm, LOG_NOTICE, details.c_str());
                notice = L"Diagnostics written to the Rainmeter log.";
                updatePanel();
                return;
            } else {
                RmLog(rm, LOG_WARNING, L"HologramD3D11: unknown command.");
                return;
            }
            changed(true);
        } catch (const std::exception& e) {
            const std::string message(e.what());
            notice = std::wstring(message.begin(), message.end());
            RmLog(rm, LOG_WARNING, notice.c_str());
            updatePanel();
        }
    }

    void request(const fs::path& path, const std::wstring& clip)
    {
        if (!modelExtension(path)) throw std::runtime_error("Choose a supported model file.");
        worker->requestModel(path, clip);
    }

    void applyInput()
    {
        if (worker) worker->armPicking(!hidden && IsWindowVisible(window) &&
            (ctrlDown() || (interactive && shiftDown())));
    }

    bool hitPoint(POINT point, Drag gesture) const
    {
        if (!worker || hidden || !IsWindowVisible(window) || (gesture == Drag::Orbit && !interactive)) return false;
        const auto mask = worker->coverage();
        RECT rect{};
        if (!mask || !GetWindowRect(window, &rect) || !PtInRect(&rect, point)) return false;
        const unsigned px = point.x - rect.left - (rect.right - rect.left - int(mask->activeWidth)) / 2;
        const unsigned py = point.y - rect.top - (rect.bottom - rect.top - int(mask->activeHeight)) / 2;
        if (px >= mask->activeWidth || py >= mask->activeHeight) return false;
        const auto maskX = px * mask->width / mask->activeWidth;
        const auto maskY = py * mask->height / mask->activeHeight;
        return mask->alpha[size_t(maskY) * mask->width + maskX] >= 3;
    }

    void rememberPlacement() { changedBeforeRestore = true; save(); }

    std::array<unsigned, 2> windowDimensions(unsigned length) const
    {
        if (!settings.autoSize) return {width, height};
        using namespace DirectX;
        const auto rotation = XMMatrixRotationRollPitchYaw(XMConvertToRadians(view.orientX),
            XMConvertToRadians(view.orientY), XMConvertToRadians(view.orientZ));
        const auto box = active.halfExtent;
        const auto size = XMVectorAbs(rotation.r[0]) * box.x + XMVectorAbs(rotation.r[1]) * box.y +
            XMVectorAbs(rotation.r[2]) * box.z;
        const float w = XMVectorGetX(size), h = XMVectorGetY(size);
        const float largest = std::max(w, h);
        if (largest <= 1e-8f) return {length, length};
        return {std::max(32u, unsigned(std::lround(length * w / largest))),
            std::max(32u, unsigned(std::lround(length * h / largest)))};
    }

    void scaleAt(POINT cursor, int delta)
    {
        if (!delta || !IsWindowVisible(window)) return;
        RECT rect{};
        GetWindowRect(window, &rect);
        const UINT dpi = GetDpiForWindow(window);
        const auto [oldWidth, oldHeight] = windowDimensions(settings.windowSize);
        const double factor = std::pow(1.12, double(delta) / WHEEL_DELTA);
        const unsigned length = unsigned(std::lround(std::clamp(settings.windowSize * factor, 64., 2048.)));
        const auto next = settings.autoSize ? windowDimensions(length) : std::array<unsigned,2>{
            unsigned(std::lround(std::clamp(width * factor, 32., 2048.))),
            unsigned(std::lround(std::clamp(height * factor, 32., 2048.)))};
        const auto [nextWidth, nextHeight] = next;
        if (nextWidth == oldWidth && nextHeight == oldHeight) return;
        const auto w = rect.right - rect.left, h = rect.bottom - rect.top;
        if (w <= 0 || h <= 0) return;
        const int baseW = MulDiv(oldWidth, dpi, 96), baseH = MulDiv(oldHeight, dpi, 96);
        settings.placementX += MulDiv(cursor.x - rect.left + (baseW - w) / 2, baseW - MulDiv(nextWidth, dpi, 96), baseW);
        settings.placementY += MulDiv(cursor.y - rect.top + (baseH - h) / 2, baseH - MulDiv(nextHeight, dpi, 96), baseH);
        settings.windowSize = length;
        if (!settings.autoSize) {
            width = nextWidth;
            height = nextHeight;
        }
        changed(true);
    }

    void queueSync()
    {
        if (window && !queued) queued = PostMessageW(window, SyncMessage, 0, 0) != FALSE;
    }

    // The orbit canvas can extend offscreen. Check the work area on each
    // display it touches, excluding taskbars and invisible desktop margins.
    struct DisplayCoverage {
        RECT frame;
        bool matched = false;
    };

    static BOOL CALLBACK checkMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data)
    {
        auto& check = *reinterpret_cast<DisplayCoverage*>(data);
        check.matched = false;
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) return FALSE;
        const auto& work = info.rcWork;
        const auto& frame = check.frame;
        check.matched = frame.left <= work.left && frame.top <= work.top &&
            frame.right >= work.right && frame.bottom >= work.bottom;
        return check.matched;
    }

    static bool coversDisplays(HWND app, const RECT& target, RECT frame, LONG_PTR style, HRGN shape)
    {
        // Count the title bar and borders of maximized windows. Borderless
        // players and browsers in F11 mode need not report WS_MAXIMIZE.
        if (!IsZoomed(app) && (GetWindowLongPtrW(app, GWL_STYLE) & (WS_CAPTION | WS_THICKFRAME)))
            return false;
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(app, &pid) || pid == GetCurrentProcessId() ||
            app == GetShellWindow() || app == GetDesktopWindow()) return false;
        wchar_t name[64]{};
        if (!GetClassNameW(app, name, 64) || !wcscmp(name, L"WorkerW") || !wcscmp(name, L"Progman"))
            return false;
        if (style & WS_EX_LAYERED) {
            BYTE alpha = 0;
            DWORD flags = 0;
            if (!GetLayeredWindowAttributes(app, nullptr, &alpha, &flags) ||
                (flags & LWA_COLORKEY) || !(flags & LWA_ALPHA) || alpha != 255) return false;
        }
        if (shape) {
            RECT extent{};
            if (GetRgnBox(shape, &extent) != SIMPLEREGION ||
                !IntersectRect(&frame, &frame, &extent)) return false;
        }
        DisplayCoverage check{frame};
        return EnumDisplayMonitors(nullptr, &target, checkMonitor, reinterpret_cast<LPARAM>(&check)) &&
            check.matched;
    }

    bool fullyCovered() const
    {
        RECT target{};
        if (!GetWindowRect(window, &target)) return false;
        HRGN uncovered = CreateRectRgnIndirect(&target);
        HRGN region = CreateRectRgn(0, 0, 0, 0);
        bool occluded = false;
        if (uncovered && region) {
            for (HWND above = GetWindow(window, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
                if (!IsWindowVisible(above) || IsIconic(above)) continue;
                const auto style = GetWindowLongPtrW(above, GWL_EXSTYLE);
                const bool special = (style & (WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP)) != 0;
                // Shell composition tools can span the whole screen without
                // obscuring it, for example during a maximize/restore transition.
                if (style & WS_EX_TRANSPARENT) continue;
                if (special && (style & WS_EX_TOOLWINDOW)) continue;
                RECT rect{}, overlap{};
                if (!GetWindowRect(above, &rect) || !IntersectRect(&overlap, &rect, &target)) continue;
                DWORD cloaked = 0;
                if (FAILED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked) continue;
                // Z-order matters, not focus. A floating tool such as Task Manager
                // can take focus while a maximized browser still hides the model.
                const bool shaped = GetWindowRgn(above, region) != ERROR;
                if (shaped) OffsetRgn(region, rect.left, rect.top);
                if (coversDisplays(above, target, rect, style, shaped ? region : nullptr)) {
                    occluded = true;
                    break;
                }
                if (special) continue;
                if (!shaped) {
                    if (!GetClientRect(above, &rect)) continue;
                    MapWindowPoints(above, nullptr, reinterpret_cast<POINT*>(&rect), 2);
                    if (!IsZoomed(above) && (GetWindowLongPtrW(above, GWL_STYLE) & (WS_CAPTION | WS_THICKFRAME)))
                        InflateRect(&rect, -8, -8);
                    SetRectRgn(region, rect.left, rect.top, rect.right, rect.bottom);
                }
                if (CombineRgn(uncovered, uncovered, region, RGN_DIFF) == NULLREGION) {
                    occluded = true;
                    break;
                }
            }
        }
        if (region) DeleteObject(region);
        if (uncovered) DeleteObject(uncovered);
        return occluded;
    }

    void publishView()
    {
        // Suppress the diagnostic cube during restore without changing the saved Probe option.
        auto published = view;
        // Avoid waking the default GPU before we know the saved adapter.
        published.visible = view.visible && !restorePending;
        published.probe = view.probe && allowProbe;
        worker->setView(published);
    }

    void sync()
    {
        queued = false;
        if (!worker) return;
        RECT rect{};
        DpiScope dpiScope;
        bool visible = !hidden && IsWindowVisible(skin) && !IsIconic(skin) &&
            GetWindowRect(skin, &rect);
        if (visible) {
            const POINT center{rect.left, rect.top};
            const UINT dpi = GetDpiForWindow(window);
            const auto [windowWidth, windowHeight] = windowDimensions(settings.windowSize);
            const int baseW = MulDiv(windowWidth, dpi, 96), baseH = MulDiv(windowHeight, dpi, 96);
            const unsigned length = settings.autoSize ? MulDiv(settings.windowSize, dpi, 96) : 0;
            if (view.autoLength != length) {
                crop = {};
                publishNeeded = true;
            }
            view.autoLength = length;
            const int w = crop.cx ? crop.cx : baseW, h = crop.cy ? crop.cy : baseH;
            const auto anchorDpi = GetDpiForWindow(skin);
            const int left = center.x + MulDiv(x, anchorDpi, 96) + settings.placementX + (baseW - w) / 2;
            const int top = center.y + MulDiv(y, anchorDpi, 96) + settings.placementY + (baseH - h) / 2;
            RECT current{};
            GetWindowRect(window, &current);

            const bool topmost = (GetWindowLongPtrW(skin, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            const bool overlayTopmost = (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            if (topmost != overlayTopmost)
                SetWindowPos(window, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER;
            if (current.left == left && current.top == top) flags |= SWP_NOMOVE;
            if (current.right - current.left == w && current.bottom - current.top == h) flags |= SWP_NOSIZE;
            if (!IsWindowVisible(window)) flags |= SWP_SHOWWINDOW;
            if ((flags & (SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)) !=
                         (SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE))
                SetWindowPos(window, nullptr, left, top, w, h, flags);
            // Rainmeter can lower the anchor to the desktop after we show our
            // owned popup. Keep it directly above the anchor in both directions.
            const HWND above = GetWindow(skin, GW_HWNDPREV);
            if (above != window) {
                const bool sameBand = above &&
                    ((GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) == topmost;
                SetWindowPos(window, sameBand ? above : HWND_TOP, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            }
            publishNeeded |= view.width != unsigned(baseW) || view.height != unsigned(baseH);
            view.width = unsigned(baseW);
            view.height = unsigned(baseH);
            const bool animated = view.fps != StillFps && (!view.onDemand || view.spin != 0 ||
                (view.play && !view.rest && active.clip >= 0));
            if (animated && !coverageTimer) coverageTimer = SetTimer(window, 1, 300, nullptr);
            if (!animated && coverageTimer) {
                KillTimer(window, coverageTimer);
                coverageTimer = 0;
                covered = false;
            }
            if (covered) visible = false;
        } else if (IsWindowVisible(window)) {
            if (placementInput.dragWindow == window) endPointerDrag();
            ShowWindow(window, SW_HIDE);
            if (coverageTimer) KillTimer(window, coverageTimer);
            coverageTimer = 0;
            covered = false;
        }

        if (publishNeeded || visible != view.visible) {
            view.visible = visible;
            publishView();
            publishNeeded = false;
        }
        applyInput();
    }

    int option(const wchar_t* name, int fallback, int low, int high) const
    {
        const double value = RmReadFormula(rm, name, fallback);
        return std::isfinite(value) ? int(std::clamp(value, double(low), double(high))) : fallback;
    }

    static LRESULT CALLBACK skinProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data)
    {
        auto& self = *reinterpret_cast<Measure*>(data);
        switch (msg) {
        case WM_WINDOWPOSCHANGED:
        case WM_SHOWWINDOW:
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
        case WM_STYLECHANGED:
            if (self.panel) self.panel->syncOwner();
            else self.queueSync();
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, skinProc, id);
            self.subclassed = false;
            self.skin = nullptr;
            self.close();
            break;
        }
        return DefSubclassProc(hwnd, msg, w, l);
    }

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
    {
        if (msg == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self = reinterpret_cast<Measure*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, w, l);
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        switch (msg) {
        case WM_TIMER:
            if (w == self->coverageTimer) {
                const DpiScope dpi;
                const bool covered = self->fullyCovered();
                if (covered != self->covered) {
                    self->covered = covered;
                    self->queueSync();
                }
            }
            return 0;
        case CropNotice:
            if (w && w == self->view.autoLength) {
                self->crop = {LOWORD(l), HIWORD(l)};
                self->queueSync();
            }
            return 0;
        case RenderNotice:
            try { self->renderNotice(); } catch (...) {}
            return 0;
        case StorageNotice:
            try { self->storageNotice(); }
            catch (...) {
                self->notice = L"Could not restore the saved model or settings.";
                RmLog(self->rm, LOG_WARNING, self->notice.c_str());
            }
            return 0;
        case SyncMessage:
            self->sync();
            return 0;
        case WM_DPICHANGED:
            self->queueSync();
            return 0;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case ModifierNotice:
            updatePointerHook();
            self->applyInput();
            return 0;
        case HitPoint:
            return dragModifier(Drag(w)) && self->hitPoint(point, Drag(w));
        case ResizeWheel: {
            const DpiScope dpi;
            self->scaleAt(point, GET_WHEEL_DELTA_WPARAM(w));
            return 0;
        }
        case GestureStart:
            self->drag = Drag(w);
            self->lastPoint = point;
            return 0;
        case GestureMove:
            if (self->drag == Drag::Move) {
                self->settings.placementX = std::clamp(self->settings.placementX + point.x - self->lastPoint.x,
                    -32768l, 32768l);
                self->settings.placementY = std::clamp(self->settings.placementY + point.y - self->lastPoint.y,
                    -32768l, 32768l);
                self->queueSync();
            } else if (self->drag == Drag::Orbit && self->worker) {
                self->view.orbiting = true;
                self->view.yaw = std::remainder(self->view.yaw -
                    float(point.x - self->lastPoint.x) * .009f, DirectX::XM_2PI);
                self->view.pitch = std::clamp(self->view.pitch -
                    float(point.y - self->lastPoint.y) * .009f, -1.5f, 1.5f);
                self->publishView();
            }
            self->lastPoint = point;
            return 0;
        case GestureEnd:
            if (self->drag != Drag::None) {
                self->drag = Drag::None;
                if (self->view.orbiting && self->worker) {
                    self->view.orbiting = false;
                    self->publishView();
                }
                self->rememberPlacement();
                self->updatePanel();
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }

    void* rm;
    HWND skin, window = nullptr;
    void* context;
    enum class Kind { Unknown, Renderer, Settings };
    Kind kind = Kind::Unknown;
    bool closing = false;
    bool registered = false, subclassed = false, queued = false, hidden = false;
    bool allowProbe = false;
    bool publishNeeded = false, restorePending = false, changedBeforeRestore = false;
    bool modelBeforeRestore = false, environmentBeforeRestore = false;
    int x = 0, y = 0;
    Drag drag = Drag::None;
    POINT lastPoint{};
    SIZE crop{};
    UINT_PTR coverageTimer = 0;
    bool covered = false;
    Settings defaults, settings;
    View& view = settings.view;
    bool& interactive = settings.interactive;
    unsigned& width = settings.width;
    unsigned& height = settings.height;
    fs::path base, settingsFile;
    std::vector<fs::path> catalog;
    Selection active;
    std::wstring config, measureName, targetConfig, targetMeasure, settingsConfig;
    std::wstring text, iniKey, notice, catalogStatus;
    std::unique_ptr<SettingsPanel> panel;
    std::unique_ptr<SkinStorage> storage;
    std::unique_ptr<RenderWorker> worker;
};

void callbackError(Measure& measure)
{
    RmLog(measure.rm, LOG_ERROR, L"HologramD3D11: callback failed. Check resources and options.");
}
}

PLUGIN_EXPORT void Initialize(void** data, void* rm)
{
    try {
        auto measure = std::make_unique<Measure>(rm);
        measures.push_back(measure.get());
        *data = measure.release();
    }
    catch (...) {
        *data = nullptr;
        RmLog(rm, LOG_ERROR, L"HologramD3D11: initialization failed.");
    }
}

PLUGIN_EXPORT void Reload(void* data, void*, double*)
{
    if (auto* measure = static_cast<Measure*>(data)) {
        try { measure->reload(); }
        catch (...) { callbackError(*measure); }
    }
}

PLUGIN_EXPORT void ExecuteBang(void* data, LPCWSTR args)
{
    if (auto* measure = static_cast<Measure*>(data)) {
        try { measure->command(args); }
        catch (...) { callbackError(*measure); }
    }
}

PLUGIN_EXPORT double Update(void* data)
{
    auto* measure = static_cast<Measure*>(data);
    return measure && (measure->worker || measure->target()) ? 1.0 : 0.0;
}

PLUGIN_EXPORT LPCWSTR GetString(void* data)
{
    auto* measure = static_cast<Measure*>(data);
    if (!measure) return L"Unavailable";
    try {
        measure->text = measure->displayStatus();
        return measure->text.c_str();
    } catch (...) {
        return L"Status unavailable";
    }
}

PLUGIN_EXPORT void Finalize(void* data)
{
    delete static_cast<Measure*>(data);
}
