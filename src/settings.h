#pragma once

#include "renderer.h"
#include <chrono>

namespace fs = std::filesystem;
inline constexpr UINT StorageNotice = WM_APP + 3;

struct Settings {
    View view;
    unsigned width = 360, height = 360;
    unsigned windowSize = 360, panelScale = 100;
    bool autoSize = true;
    bool interactive = false, largeText = false;
    int placementX = 0, placementY = 0;
    unsigned accent = 0xffffff, panelOpacity = 100;
    bool russian = false;
    fs::path model, folder;
    std::wstring clip, environment = L"None";
};

void validate(Settings& settings);
fs::path localPath(const fs::path& base, const fs::path& input);
bool modelExtension(const fs::path& path);
std::wstring settingsKey(const Settings& seed);

struct StorageResult {
    bool loaded = false, missing = false;
    std::optional<Settings> settings;
    std::optional<std::vector<fs::path>> catalog;
    std::wstring storageStatus, catalogStatus;
};

class SkinStorage {
public:
    SkinStorage(HWND owner, fs::path path, std::wstring key);
    ~SkinStorage();
    void scan(fs::path folder);
    void save(Settings settings);
    StorageResult take();

private:
    void run();
    HWND owner_;
    fs::path path_;
    std::wstring key_;
    std::mutex mutex_;
    std::condition_variable changed_;
    StorageResult result_;
    bool stopping_ = false;
    std::uint64_t scanRevision_ = 0;
    std::optional<fs::path> scan_;
    std::optional<Settings> save_;
    std::chrono::steady_clock::time_point deadline_;
    std::thread thread_;
};
