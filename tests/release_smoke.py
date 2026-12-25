"""Install the release in a disposable portable Rainmeter profile and check first launch."""

import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import shutil
import subprocess
import zipfile

import psutil

import probe


def rainmeter_processes():
    return [p for p in psutil.process_iter(["name", "exe"])
            if (p.info["name"] or "").lower() in ("rainmeter.exe", "skininstaller.exe")]


def child_windows(hwnd):
    children = []

    @probe.callback
    def collect(child, _):
        children.append(child)
        return True

    enum_children = probe.bind(probe.user, "EnumChildWindows", w.BOOL, w.HWND, probe.callback, w.LPARAM)
    enum_children(hwnd, collect, 0)
    return children


def smoke(package: Path, source: Path, root: Path, extract_only: bool = False):
    # The official installer may close other Rainmeter instances. Never run this
    # check when the user's desktop profile or another installer is active.
    if not extract_only and rainmeter_processes():
        raise RuntimeError("Close running Rainmeter and SkinInstaller instances before this isolated test.")
    root.mkdir(parents=True, exist_ok=False)
    for name in ("Rainmeter.exe", "Rainmeter.dll", "Rainmeter.exe.config", "SkinInstaller.exe", "Languages", "Defaults"):
        src = source / name
        if src.is_dir():
            shutil.copytree(src, root / name)
        else:
            shutil.copy2(src, root / name)
    for name in ("Skins", "Plugins", "Layouts"):
        (root / name).mkdir()
    (root / "Rainmeter.ini").write_text(
        f"[Rainmeter]\nSkinPath={root}\\Skins\\\nLogging=1\nDisableVersionCheck=1\nTrayIcon=0\nLanguage=1033\n",
        encoding="utf-16",
    )
    installer = subprocess.Popen([str(root / "SkinInstaller.exe"), str(package)], cwd=root)
    pid = None
    try:
        def install_button():
            for _, window in probe.window_list(installer.pid):
                if not probe.is_visible(window):
                    continue
                for child in child_windows(window):
                    if probe.label(child).replace("&", "").strip().casefold() == "install" and probe.is_enabled(child):
                        return child
            return None

        button = probe.expect(install_button, "enabled Install button in official installer", timeout=20)
        if extract_only:
            # The installer has accepted the package. Do not click Install when
            # an unrelated Rainmeter profile is running; extract its payload instead.
            installer.terminate()
            installer.wait(timeout=10)
            with zipfile.ZipFile(package) as archive:
                for name in archive.namelist():
                    if name.startswith("Skins/"):
                        destination = root / name
                    elif name.startswith("Plugins/64bit/"):
                        destination = root / "Plugins" / Path(name).name
                    else:
                        continue
                    if not destination.resolve().is_relative_to(root):
                        raise ValueError(f"Unsafe archive member: {name}")
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_bytes(archive.read(name))
            with (root / "Rainmeter.ini").open("a", encoding="utf-16-le") as config:
                config.write("\n[HologramD3D11]\nActive=1\nWindowX=120\nWindowY=120\nAlwaysOnTop=2\nDraggable=0\n")
            subprocess.Popen([str(root / "Rainmeter.exe"), str(root / "Rainmeter.ini")], cwd=root)
        else:
            post = probe.bind(probe.user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
            if not post(button, 0x00F5, 0, 0):  # BM_CLICK
                raise c.WinError(c.get_last_error())
            installer.wait(timeout=45)
            if installer.returncode:
                raise RuntimeError(f"SkinInstaller returned {installer.returncode}")

        with zipfile.ZipFile(package) as archive:
            for name in archive.namelist():
                if name.startswith("Skins/"):
                    assert (root / name).read_bytes() == archive.read(name), name
                elif name.startswith("Plugins/64bit/"):
                    assert (root / "Plugins" / Path(name).name).read_bytes() == archive.read(name), name

        def installed_rainmeter():
            for p in rainmeter_processes():
                if p.info["exe"] and Path(p.info["exe"]).resolve() == root / "Rainmeter.exe":
                    return p.pid
            return None

        pid = probe.expect(installed_rainmeter, "Rainmeter started by SkinInstaller", timeout=25)
        hwnd = probe.expect(lambda: probe.overlay(pid), "auto-loaded render skin", timeout=25)
        probe.expect(lambda: probe.is_visible(hwnd), "visible overlay")
        probe.command(pid, "Settings")
        panel = probe.dialog(pid)
        probe.expect(lambda: probe.label(probe.item(panel, 106)) == "Bunny.fbx", "bundled Bunny selected", timeout=25)
        probe.expect(lambda: "Model displayed" in probe.label(probe.item(panel, 107)), "Bunny presented", timeout=25)
        model_status = probe.label(probe.item(panel, 107))
        probe.bang(pid, r'!DeactivateConfig "HologramD3D11\Settings"')
        probe.expect(lambda: not probe.is_visible(panel), "settings panel closes independently")
        assert probe.overlay(pid) == hwnd and probe.is_visible(hwnd)
        result = {"installer_accepted": True, "installed_payload_verified": True,
                  "automatic_load": not extract_only, "extracted_profile": extract_only, "model": "Bunny.fbx", "status": model_status,
                  "settings_can_close_independently": True}
        (root / "release-smoke.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(result, indent=2))
    finally:
        if installer.poll() is None:
            installer.terminate()
            installer.wait(timeout=10)
        for p in rainmeter_processes():
            if p.info["exe"] and Path(p.info["exe"]).resolve() == root / "Rainmeter.exe":
                try:
                    probe.bang(p.pid, "!Quit")
                    p.wait(timeout=8)
                except (KeyError, OSError, psutil.TimeoutExpired):
                    p.terminate()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--source", type=Path, default=Path("C:/Soft/Rainmeter"))
    parser.add_argument("--extract-only", action="store_true", help="Validate with SkinInstaller without installing; run an extracted profile instead.")
    args = parser.parse_args()
    probe.set_dpi(-4)
    smoke(args.package.resolve(), args.source.resolve(), args.profile.resolve(), args.extract_only)


if __name__ == "__main__":
    main()
