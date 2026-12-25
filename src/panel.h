#pragma once

#include "settings.h"
#include <commctrl.h>
#include <functional>

class SettingsPanel {
public:
    using Command = std::function<void(const std::wstring&)>;
    using Edit = std::function<void(Settings&)>;
    using Change = std::function<void(const Edit&)>;
    using Stats = std::function<FrameStats()>;
    using Move = std::function<void(POINT)>;
    SettingsPanel(Command command, Change change, Stats stats, Move move)
        : command_(std::move(command)), change_(std::move(change)), stats_(std::move(stats)),
          move_(std::move(move)) {}
    ~SettingsPanel();
    void show(HWND owner, HINSTANCE module, bool focus);
    void syncOwner();
    void update(const Settings& settings, const Selection& selection,
                const std::vector<fs::path>& catalog, const std::wstring& status,
                const std::wstring& catalogStatus, bool connected, const GpuState& gpu = {});
    void close();

private:
    struct Control {
        HWND window;
        int page, x, y, width, height;
        const wchar_t* english;
        const wchar_t* russian;
    };
    static INT_PTR CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l);
    static LRESULT CALLBACK keys(HWND window, UINT message, WPARAM w, LPARAM l,
                                 UINT_PTR id, DWORD_PTR data);
    struct Picker;
    static DWORD WINAPI runPicker(void* argument);
    void openFile(bool environment);
    void pickerDone();
    void createControls();
    void layout();
    void tabs();
    void showPage(int page);
    void action(int id, int notification);
    void slide(int id, unsigned event);
    void pickColor(int id);
    void draw(const DRAWITEMSTRUCT& item);
    void paint(HDC dc);
    void drawTabs(HWND window);
    void drawCombo(HWND window);
    void drawSlider(const NMCUSTOMDRAW& item);
    void sampleFps();
    bool selected(int id) const;
    const wchar_t* translated(const wchar_t* english, const wchar_t* russian) const;
    HWND control(int id) const;
    void add(int page, int id, const wchar_t* type, const wchar_t* label, DWORD style,
             int x, int y, int w, int h, const wchar_t* russian = nullptr);

    Command command_;
    Change change_;
    Stats stats_;
    Move move_;
    HWND window_ = nullptr, owner_ = nullptr, previousFocus_ = nullptr;
    HINSTANCE module_ = nullptr;
    HFONT font_ = nullptr, headingFont_ = nullptr;
    std::vector<Control> controls_;
    std::vector<fs::path> catalog_;
    Selection selection_;
    std::vector<GpuOption> gpuOptions_;
    Settings settings_;
    std::shared_ptr<Picker> picker_;
    ULONGLONG fpsTime_ = 0;
    unsigned long long fpsFrames_ = 0;
    HBRUSH background_ = nullptr;
    bool shownAnimation_ = false, requested_ = false, moving_ = false, connected_ = false;
    int page_ = 0;
    int step_ = 90;
    float spinSpeed_ = 18.f;
    bool spinTracking_ = false;
};
