#include <windows.h>
#include <objbase.h>
#include "blend.h"
#include "assets.h"
#include <sstream>
#include <stdexcept>

BlendStamp blendStamp(const fs::path& path) noexcept
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return {};
    const auto ticks = [](FILETIME t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return {ticks(data.ftLastWriteTime), (std::uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow,
        ticks(data.ftCreationTime)};
}

namespace {
fs::path findBlender(const fs::path& configured)
{
    auto usable = [](const fs::path& file) {
        std::error_code ec;
        return file.is_absolute() && file.root_name().native().size() == 2 &&
            !_wcsicmp(file.filename().c_str(), L"blender.exe") &&
            GetDriveTypeW(file.root_path().c_str()) == DRIVE_FIXED && fs::is_regular_file(file, ec);
    };
    if (!configured.empty()) {
        require(usable(configured), "BlenderPath must point to a local blender.exe.");
        return configured;
    }
    // Never implicitly search the current directory or resolve a batch file.
    std::wstring paths(32768, L'\0');
    DWORD n = GetEnvironmentVariableW(L"PATH", paths.data(), DWORD(paths.size()));
    if (n && n < paths.size()) {
        paths.resize(n);
        std::wistringstream in(paths);
        for (std::wstring dir; std::getline(in, dir, L';');) {
            if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"')
                dir = dir.substr(1, dir.size() - 2);
            auto file = fs::path(dir) / L"blender.exe";
            if (usable(file)) return file;
        }
    }
    throw std::runtime_error("Blender not found. Set BlenderPath to blender.exe in the render INI.");
}

struct TemporaryExport {
    fs::path directory, file;
    TemporaryExport()
    {
        GUID guid{};
        wchar_t name[40]{}, root[MAX_PATH + 1]{};
        DWORD n = GetTempPathW(MAX_PATH + 1, root);
        require(n && n <= MAX_PATH && SUCCEEDED(CoCreateGuid(&guid)) &&
            StringFromGUID2(guid, name, 40), "Cannot locate a temporary Blender directory.");
        directory = fs::path(root) / (std::wstring(L"HologramD3D11-") + name);
        file = directory / L"scene.glb";
        require(CreateDirectoryW(directory.c_str(), nullptr) != FALSE, "Cannot create Blender export directory.");
    }
    ~TemporaryExport()
    {
        DeleteFileW(file.c_str());
        RemoveDirectoryW(directory.c_str());
    }
};

void convert(const Assets& assets, const fs::path& exe, BlendStamp stamp, const TemporaryExport& out)
{
    // Keep file names out of Python source and the shell. Load the project only after
    // factory startup, without its UI, embedded scripts or automatic Python drivers.
    constexpr auto script =
        L"import bpy,sys;src,dst=sys.argv[-2:];"
        L"'FINISHED' in bpy.ops.wm.open_mainfile(filepath=src,load_ui=False,use_scripts=False) or sys.exit(17);"
        L"'FINISHED' in bpy.ops.export_scene.gltf(filepath=dst,export_format='GLB',use_active_scene=True,"
        L"use_visible=True,export_apply=True,export_animations=True) or sys.exit(17)";
    auto quote = [](const fs::path& file) {
        require(file.native().find(L'"') == std::wstring::npos, "Invalid Blender path.");
        return L"\"" + file.native() + L"\"";
    };
    auto cmd = quote(exe) + L" --background --factory-startup --disable-autoexec --offline-mode"
        L" --python-exit-code 17 --python-expr \"" + script + L"\" -- " + quote(assets.source) + L" " + quote(out.file);

    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    Handle job(CreateJobObjectW(nullptr, nullptr), CloseHandle);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_JOB_MEMORY;
    limits.JobMemoryLimit = 8192 * MiB;
    require(job && SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits),
        "Cannot initialize the Blender job.");
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    assets.cancel();
    require(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, out.directory.c_str(),
        &startup, &process) != FALSE, "Cannot start Blender. Check BlenderPath.");
    Handle child(process.hProcess, CloseHandle), thread(process.hThread, CloseHandle);
    if (!AssignProcessToJobObject(job.get(), child.get())) {
        TerminateProcess(child.get(), 1);
        throw std::runtime_error("Cannot isolate Blender conversion.");
    }
    try {
        require(ResumeThread(thread.get()) != DWORD(-1), "Cannot resume Blender.");
        const auto start = GetTickCount64();
        for (unsigned i = 0;; ++i) {
            const auto result = WaitForSingleObject(child.get(), 50);
            assets.cancel();
            if (result == WAIT_OBJECT_0) break;
            require(result == WAIT_TIMEOUT, "Cannot wait for Blender.");
            require(GetTickCount64() - start < 180000, "Blender export exceeded 180 seconds.");
            if (i % 5 == 0 && blendStamp(assets.source) != stamp) throw BlendChanged{};
        }
    } catch (...) {
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(child.get(), 2000);
        throw;
    }
    DWORD code{};
    require(GetExitCodeProcess(child.get(), &code) && code == 0,
        "Blender could not open or export the scene. Check the file and Blender version.");
}
}

Model readBlend(const fs::path& source, const fs::path& blender, BlendStamp stamp,
    const std::atomic_uint64_t& latest, std::uint64_t id)
{
    Assets assets(source, latest, id);
    (void)assets.mapSource(); // Validate the source, then release the file before Blender opens it.
    const auto exe = findBlender(blender);
    TemporaryExport out;
    convert(assets, exe, stamp, out);
    if (blendStamp(source) != stamp) throw BlendChanged{};
    return readModel(out.file, latest, id);
}
