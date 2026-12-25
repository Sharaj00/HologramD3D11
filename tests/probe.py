"""Run Win32 integration checks against a fresh disposable Rainmeter profile."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import subprocess
import struct
import time

import psutil
from contextlib import contextmanager
import shutil

user = c.WinDLL("user32", use_last_error=True)
gdi = c.WinDLL("gdi32", use_last_error=True)
dwm = c.WinDLL("dwmapi", use_last_error=True)


def bind(library, name, result, *args):
    function = getattr(library, name)
    function.restype = result
    function.argtypes = args
    return function


callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
window_callback = c.WINFUNCTYPE(w.LPARAM, w.HWND, w.UINT, w.WPARAM, w.LPARAM)


class WindowClass(c.Structure):
    _fields_ = [("style", w.UINT), ("proc", window_callback), ("class_extra", c.c_int),
                ("window_extra", c.c_int), ("instance", w.HINSTANCE), ("icon", w.HICON),
                ("cursor", w.HANDLE), ("background", w.HANDLE), ("menu", w.LPCWSTR),
                ("name", w.LPCWSTR)]


register = bind(user, "RegisterClassW", w.ATOM, c.POINTER(WindowClass))
default_proc = bind(user, "DefWindowProcW", w.LPARAM, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
instance = bind(c.WinDLL("kernel32"), "GetModuleHandleW", w.HINSTANCE, w.LPCWSTR)(None)


@window_callback
def backdrop_proc(hwnd, msg, wparam, lparam):
    if msg == 0x14:
        color = get_class(hwnd, -10)
        if color:
            rect = w.RECT()
            client_rect(hwnd, c.byref(rect))
            return fill(wparam, c.byref(rect), color)
    return default_proc(hwnd, msg, wparam, lparam)

enum_windows = bind(user, "EnumWindows", w.BOOL, callback, w.LPARAM)
class_name = bind(user, "GetClassNameW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
window_pid = bind(user, "GetWindowThreadProcessId", w.DWORD, w.HWND, c.POINTER(w.DWORD))
get_window = bind(user, "GetWindow", w.HWND, w.HWND, w.UINT)
get_rect = bind(user, "GetWindowRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
get_dpi = bind(user, "GetDpiForWindow", w.UINT, w.HWND)
set_dpi = bind(user, "SetThreadDpiAwarenessContext", w.HANDLE, w.HANDLE)
is_visible = bind(user, "IsWindowVisible", w.BOOL, w.HWND)
window_style = bind(user, "GetWindowLongPtrW", c.c_ssize_t, w.HWND, c.c_int)
is_enabled = bind(user, "IsWindowEnabled", w.BOOL, w.HWND)
window_at = bind(user, "WindowFromPoint", w.HWND, w.POINT)
create_window = bind(user, "CreateWindowExW", w.HWND, w.DWORD, w.LPCWSTR, w.LPCWSTR,
                     w.DWORD, c.c_int, c.c_int, c.c_int, c.c_int, w.HWND, w.HMENU,
                     w.HINSTANCE, w.LPVOID)
position = bind(user, "SetWindowPos", w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int,
                c.c_int, c.c_int, w.UINT)
destroy = bind(user, "DestroyWindow", w.BOOL, w.HWND)
redraw = bind(user, "RedrawWindow", w.BOOL, w.HWND, w.LPVOID, w.HANDLE, w.UINT)
get_dc = bind(user, "GetDC", w.HDC, w.HWND)
release_dc = bind(user, "ReleaseDC", c.c_int, w.HWND, w.HDC)
set_class = bind(user, "SetClassLongPtrW", c.c_size_t, w.HWND, c.c_int, c.c_ssize_t)
get_class = bind(user, "GetClassLongPtrW", c.c_size_t, w.HWND, c.c_int)
client_rect = bind(user, "GetClientRect", w.BOOL, w.HWND, c.POINTER(w.RECT))
fill = bind(user, "FillRect", c.c_int, w.HDC, c.POINTER(w.RECT), w.HANDLE)
create_dc = bind(gdi, "CreateCompatibleDC", w.HDC, w.HDC)
delete_dc = bind(gdi, "DeleteDC", w.BOOL, w.HDC)
select_object = bind(gdi, "SelectObject", w.HANDLE, w.HDC, w.HANDLE)
create_bitmap = bind(gdi, "CreateDIBSection", w.HANDLE, w.HDC, w.LPVOID, w.UINT,
                     c.POINTER(c.c_void_p), w.HANDLE, w.DWORD)
bitblt = bind(gdi, "BitBlt", w.BOOL, w.HDC, c.c_int, c.c_int, c.c_int, c.c_int,
              w.HDC, c.c_int, c.c_int, w.DWORD)
gdi_flush = bind(gdi, "GdiFlush", w.BOOL)
brush = bind(gdi, "CreateSolidBrush", w.HANDLE, w.DWORD)
delete = bind(gdi, "DeleteObject", w.BOOL, w.HANDLE)
flush = bind(dwm, "DwmFlush", c.c_long)
send = bind(user, "SendMessageTimeoutW", w.LPARAM, w.HWND, w.UINT, w.WPARAM,
            w.LPARAM, w.UINT, w.UINT, c.POINTER(c.c_size_t))
peek = bind(user, "PeekMessageW", w.BOOL, c.POINTER(w.MSG), w.HWND, w.UINT, w.UINT, w.UINT)
dispatch = bind(user, "DispatchMessageW", w.LPARAM, c.POINTER(w.MSG))


class CopyData(c.Structure):
    _fields_ = [("kind", c.c_size_t), ("size", w.DWORD), ("data", c.c_void_p)]


def window_list(pid):
    result = []

    @callback
    def visit(hwnd, _):
        owner = w.DWORD()
        window_pid(hwnd, c.byref(owner))
        if owner.value == pid:
            name = c.create_unicode_buffer(256)
            class_name(hwnd, name, 256)
            result.append((name.value, hwnd))
        return True

    enum_windows(visit, 0)
    return result


def windows(pid):
    return dict(window_list(pid))


def pump(seconds):
    end = time.monotonic() + seconds
    message = w.MSG()
    while time.monotonic() < end:
        while peek(c.byref(message), None, 0, 0, 1):
            dispatch(c.byref(message))
        time.sleep(0.01)


def expect(condition, description, timeout=8):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        result = condition()
        if result:
            return result
        pump(0.03)
    raise RuntimeError(f"Timed out: {description}")


def message_to(hwnd, message, value=0, param=0):
    if not send(hwnd, message, value, param, 2, 2000, None):
        raise c.WinError(c.get_last_error())


def bang(pid, text):
    target = windows(pid)["DummyRainWClass"]
    payload = c.create_unicode_buffer(text)
    message = CopyData(1, c.sizeof(payload), c.addressof(payload))
    message_to(target, 0x4A, 0, c.addressof(message))


def sample(points):
    left, top = min(x for x, _ in points), min(y for _, y in points)
    width = max(x for x, _ in points) - left + 1
    height = max(y for _, y in points) - top + 1
    header = c.create_string_buffer(struct.pack("<IiiHHIIiiII", 40, width, -height,
                                                1, 32, 0, 0, 0, 0, 0, 0))
    dc = get_dc(None)
    target = create_dc(dc)
    memory = c.c_void_p()
    bitmap = create_bitmap(target, header, 0, c.byref(memory), None, 0)
    previous = select_object(target, bitmap) if bitmap else None
    try:
        if not previous or not bitblt(target, 0, 0, width, height, dc, left, top, 0x40CC0020):
            raise RuntimeError("BitBlt could not read the composited test rectangle")
        gdi_flush()
        pixels = (c.c_uint32 * (width * height)).from_address(memory.value)
        values = [pixels[(y - top) * width + x - left] for x, y in points]
        return [[value >> 16 & 255, value >> 8 & 255, value & 255] for value in values]
    finally:
        if previous:
            select_object(target, previous)
        if bitmap:
            delete(bitmap)
        delete_dc(target)
        release_dc(None, dc)


def bounds(hwnd):
    rect = w.RECT()
    if not get_rect(hwnd, c.byref(rect)):
        raise c.WinError(c.get_last_error())
    return rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top


def plugin_frames(root):
    trace = root / "Skins/HologramD3D11/@Resources/render.csv"
    return trace.read_text().splitlines() if trace.exists() else []


def overlay(pid):
    return windows(pid).get("HologramD3D11.Presentation")


def command(pid, text):
    bang(pid, f'!CommandMeasure Hologram "{text}" HologramD3D11')


SETTINGS_CONFIG = r"HologramD3D11\Settings"


def settings_command(pid, text):
    bang(pid, f'!CommandMeasure HologramPanel "{text}" "{SETTINGS_CONFIG}"')


def test_probe(root, pid):
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(line.startswith("present,") for line in plugin_frames(root)), "first frame")
    print("windows", windows(pid))
    owner = get_window(hwnd, 4)
    left, top, width, height = bounds(hwnd)
    owner_left, owner_top, _, _ = bounds(owner)
    offset = left - owner_left, top - owner_top
    dpi = get_dpi(hwnd)
    assert (width, height) == (360 * dpi // 96, 360 * dpi // 96), (width, height, dpi)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.TestBackdrop")
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    fixture = create_window(0x08000080, backdrop.name, "Hologram test backdrop", 0x80000000,
                            left, top, width, height, None, None, instance, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    brushes = []
    result = {"initial_bounds": [left, top, width, height], "actual_dpi": dpi}
    try:
        position(fixture, owner, left, top, width, height, 0x50)
        points = [(left + width * x // 100, top + height * y // 100)
                  for x, y in [(4, 4), (50, 50), (25, 87)]]
        for shade in (24, 224):
            handle = brush(shade * 0x010101)
            brushes.append(handle)
            set_class(fixture, -10, handle)
            redraw(fixture, None, None, 0x105)
            pump(0.30)
            result[f"pixels_on_{shade}"] = sample(points)
        point = w.POINT(left + width // 2, top + height // 2)
        hit_pass = window_at(point)
        name = c.create_unicode_buffer(256)
        class_name(hit_pass, name, 256)
        result["pass_target_class"] = name.value
        result["pass_targets_fixture"] = hit_pass == fixture
        result["pass_style_disabled"] = not is_enabled(hwnd)
        command(pid, "Input orbit")
        expect(lambda: window_at(point) == fixture, "orbit setting preserves ordinary desktop clicks")
        result["orbit_setting_passes_unmodified_input"] = True
        command(pid, "Input pass")
        expect(lambda: not is_enabled(hwnd), "restore pass-through")
        bang(pid, "!Hide HologramD3D11")
        expect(lambda: not is_visible(hwnd), "Rainmeter hide")
        result["hidden_pixels"] = sample(points)
        bang(pid, "!Show HologramD3D11")
        expect(lambda: is_visible(hwnd), "Rainmeter show")
        command(pid, "Resize 240 180")
        expect(lambda: bounds(hwnd)[2:] == (240 * dpi // 96, 180 * dpi // 96), "resize")
        result["resized_bounds"] = list(bounds(hwnd))
        bang(pid, "!ZPos 0 HologramD3D11")
        expect(lambda: not (window_style(hwnd, -20) & 8), "normal z-order")
        assert not window_style(owner, -20) & 8
        bang(pid, "!ZPos 2 HologramD3D11")
        expect(lambda: window_style(hwnd, -20) & 8, "topmost z-order")
        assert window_style(owner, -20) & 8 and get_window(hwnd, 4) == owner
        result["follows_owner_z_order"] = True
        bang(pid, "!Move 220 170 HologramD3D11")
        expect(lambda: tuple(a-b for a,b in zip(bounds(hwnd)[:2], bounds(owner)[:2])) == offset
               and bounds(hwnd)[0] != left, "tracks skin move")
        result["moved_bounds"] = list(bounds(hwnd))
        pump(.20)
        first = plugin_frames(root)
        pump(0.5)
        result["idle_additional_trace_lines"] = len(plugin_frames(root)) - len(first)
        bang(pid, "!DeactivateConfig HologramD3D11")
        expect(lambda: overlay(pid) is None, "unload")
        result["renderer_stopped"] = any(line.startswith("stop,") for line in plugin_frames(root))
        plugin = root / "Plugins/HologramD3D11.dll"
        expect(lambda: all(item.path.casefold() != str(plugin).casefold()
                           for item in psutil.Process(pid).memory_maps()), "DLL is unmapped")
        result["plugin_dll_unmapped"] = True
        bang(pid, "!ActivateConfig HologramD3D11 HologramD3D11.ini")
        expect(lambda: overlay(pid), "reload")
        expect(lambda: sum(line.startswith("start,") for line in plugin_frames(root)) >= 2, "reload trace")
        result["reloaded"] = True
        print(json.dumps(result, indent=2))
        for shade in (24, 224):
            outside, opaque, edge = result[f"pixels_on_{shade}"]
            assert outside == [shade] * 3, ("transparent pixel", shade, outside)
            assert opaque[2] > opaque[0] + 60, ("opaque object", opaque)
            assert edge[0] > shade and edge[0] > edge[2] + 20, ("translucent strip", edge)
        assert result["pass_targets_fixture"] and result["orbit_setting_passes_unmodified_input"], "input routing"
        assert result["idle_additional_trace_lines"] == 0 and result["renderer_stopped"], "lifecycle"
        return result
    finally:
        destroy(fixture)
        for handle in brushes:
            delete(handle)


def test_models(root, pid):
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "initial GLB")
    background = brush(0x181818)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.TestModels",
                           background=background)
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    left, top, width, height = bounds(hwnd)
    fixture = create_window(0x08000080, backdrop.name, "Hologram model backdrop", 0x80000000,
                            left, top, width, height, None, None, instance, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    try:
        position(fixture, hwnd, left, top, width, height, 0x50)
        pump(.25)
        return check_models(root, pid, hwnd)
    finally:
        destroy(fixture)


def check_models(root, pid, hwnd):
    resources = root / "Skins/HologramD3D11/@Resources"
    invalid = resources / "Invalid.glb"
    invalid.write_bytes(b"invalid GLB content" * 8)
    left, top, width, height = bounds(hwnd)
    points = [(left + width * x // 100, top + height * y // 100)
              for x in range(22, 79, 7) for y in range(22, 79, 7)]

    def count(event):
        return sum(line.startswith(event + ",") for line in plugin_frames(root))

    def shown(load):
        return any(line.startswith("first_model_present,") and int(line.split(",")[-1]) == load
                   for line in plugin_frames(root))

    pump(.1)
    static = sample(points)
    assert len({tuple(color) for color in static if color[2] > color[0] + 30}) >= 3, "visible GLB texture"
    initial_count = count("present")
    pump(.5)
    assert count("present") == initial_count, "static idle"

    command(pid, "Spin 45")
    expect(lambda: sample(points) != static, "composited rotation frame")
    command(pid, "Spin 0")
    command(pid, "ResetOrbit")

    command(pid, f"Load {invalid}")
    expect(lambda: count("load_error") == 1, "invalid GLB report")
    stable = sample(points)
    pump(.12)
    assert sample(points) == stable, "previous texture survives failure"

    command(pid, f"Load {resources / 'SkinnedRibbon.glb'}")
    expect(lambda: shown(3), "skinned GLB frame")
    before = sample(points)
    pump(.27)
    assert sample(points) != before, "skinning changes composited pixels"
    command(pid, "Pause")
    pump(.15)
    paused = sample(points)
    paused_count = count("present")
    pump(.45)
    assert count("present") == paused_count, "paused stops issuing presents"
    assert sample(points) == paused, "paused pose remains visible"
    command(pid, "Play")
    expect(lambda: sample(points) != paused, "resume advances pose")
    command(pid, "Clip Sway")
    expect(lambda: any(line.startswith("clip,") and line.endswith(",3,1,0")
                       for line in plugin_frames(root)), "named animation selection")
    assert count("loaded") == 2, "clip switch reuses uploaded model"
    bang(pid, "!Hide HologramD3D11")
    expect(lambda: not is_visible(hwnd), "hide during playback")
    pump(.15)
    hidden_count = count("present")
    pump(.4)
    assert count("present") == hidden_count, "hidden stops presenting"
    bang(pid, "!Show HologramD3D11")
    expect(lambda: count("present") > hidden_count, "show resumes playback")

    # Rainmeter handles nested bangs on one UI callback. The loader can finish early,
    # but a stale result must never replace a newer request after its final commit.
    bang(pid, "".join(f'[!CommandMeasure Hologram "Load {resources / filename}" HologramD3D11]'
                      for filename in ["TexturedPrism.glb", "SkinnedRibbon.glb", "TexturedPrism.glb"]))
    expect(lambda: shown(6), "last model in the replacement burst")
    expect(lambda: len({tuple(color) for color in sample(points) if color[2] > color[0] + 30}) >= 3,
           "last model rendered")
    events = [line for line in plugin_frames(root) if line.startswith("first_model_present,")]
    assert all(int(line.split(",")[-1]) <= 6 for line in events)
    assert events[-1].endswith(",6")
    assert not shown(4) and not shown(5), "superseded models do not present"
    count_after = count("present")
    pump(.4)
    assert count("present") == count_after, "GLB returns to idle"

    bang(pid, "!DeactivateConfig HologramD3D11")
    expect(lambda: overlay(pid) is None, "unload after model replacement")
    assert count("stop") == 1
    result = {"static_texture": True, "orbit_pixels": True, "invalid_kept_old_scene": True,
              "skinned_pixels": True, "pause_resume": True, "named_clip": True, "hidden_idle": True,
              "first_model_events": events, "unloaded": True}
    print(json.dumps(result, indent=2))
    return result


def dialog(pid, previous=None):
    get_title = bind(user, "GetWindowTextW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
    def find():
        for name, hwnd in window_list(pid):
            if name == "#32770" and hwnd != previous and is_visible(hwnd):
                title = c.create_unicode_buffer(256)
                get_title(hwnd, title, len(title))
                if title.value == "HologramD3D11 Settings":
                    return hwnd
        return None
    return expect(find, "settings dialog")


item = bind(user, "GetDlgItem", w.HWND, w.HWND, c.c_int)
raw_send = bind(user, "SendMessageW", w.LPARAM, w.HWND, w.UINT, w.WPARAM, w.LPARAM)


def label(hwnd, limit=1024):
    result = c.create_unicode_buffer(limit)
    message_to(hwnd, 0xD, limit, c.addressof(result))
    return result.value


class GuiThreadInfo(c.Structure):
    _fields_ = [("size", w.DWORD), ("flags", w.DWORD), ("active", w.HWND), ("focus", w.HWND),
                ("capture", w.HWND), ("menu", w.HWND), ("moveSize", w.HWND), ("caret", w.HWND),
                ("caretRect", w.RECT)]


gui_info = bind(user, "GetGUIThreadInfo", w.BOOL, w.DWORD, c.POINTER(GuiThreadInfo))


def focused(hwnd):
    info = GuiThreadInfo(size=c.sizeof(GuiThreadInfo))
    gui_info(window_pid(hwnd, None), c.byref(info))
    return info.focus


@contextmanager
def run_profile(root):
    with subprocess.Popen([str(root / "Rainmeter.exe"), str(root / "Rainmeter.ini")], cwd=root,
                          startupinfo=subprocess.STARTUPINFO(dwFlags=1, wShowWindow=0)) as process:
        try:
            yield process.pid
        finally:
            if process.poll() is None:
                try:
                    bang(process.pid, "!Quit")
                    process.wait(timeout=5)
                except (KeyError, OSError, subprocess.TimeoutExpired):
                    process.terminate()


def fitted_scene(root, hwnd, length, portrait=False):
    sizes = [row.split(",")[3:5] for row in plugin_frames(root) if row.startswith("surface,")]
    if not sizes:
        return False
    w, h = map(int, sizes[-1])
    outer = bounds(hwnd)[2:]
    return (max(w, h) == length and (not portrait or w < h)
            and outer[0] >= w and outer[1] >= h and abs(outer[0]-outer[1]) <= 1)


def select_font(panel, index):
    combo = item(panel, 217)
    assert raw_send(combo, 0x146, 0, 0) == 4
    message_to(combo, 0x14E, index)
    message_to(panel, 0x111, (1 << 16) | 217, combo)
    assert raw_send(combo, 0x147, 0, 0) == index


def test_panel(root):
    resources = root / "Skins/HologramD3D11/@Resources"
    folder = resources / "More models"
    folder.mkdir()
    new_path = folder / "\u0433\u043e\u043b\u043e\u0433\u0440\u0430\u043c\u043c\u0430 test.glb"
    shutil.copyfile(resources / "SkinnedRibbon.glb", new_path)
    settings_file = resources.parent / "HologramD3D11.settings"
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "overlay window")
        expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "initial model")
        assert not is_enabled(hwnd)
        command(pid, "Settings")
        panel = dialog(pid)
        assert is_visible(panel) and not is_enabled(hwnd)
        render_anchor = get_window(hwnd, 4)
        settings_anchor = get_window(panel, 4)
        assert render_anchor and settings_anchor and render_anchor != settings_anchor
        initial_model = bounds(hwnd)
        initial_settings = bounds(panel)
        bang(pid, f'!Move 700 300 "{SETTINGS_CONFIG}"')
        expect(lambda: bounds(panel)[:2] == bounds(settings_anchor)[:2] != initial_settings[:2],
               "moving the settings skin moves only its panel")
        assert bounds(hwnd) == initial_model
        moved_settings = bounds(panel)
        bang(pid, "!Move 154 175 HologramD3D11")
        expect(lambda: bounds(hwnd)[:2] != initial_model[:2], "moving the render skin moves its model")
        assert bounds(panel) == moved_settings
        message_to(panel, 0x0231)
        position(panel, None, 650, 310, 0, 0, 0x15)
        message_to(panel, 0x0232)
        expect(lambda: all(abs(a-b) <= 1 for a,b in zip(bounds(settings_anchor)[:2], (650, 310))),
               "panel header drag saves the settings skin position")
        saved_settings = bounds(settings_anchor)[:2]
        settings_command(pid, "Open")
        tabs = item(panel, 100)
        expect(lambda: focused(panel) == tabs, "tab control focus")
        message_to(tabs, 0x0100, 9)
        expect(lambda: focused(panel) == item(panel, 101), "keyboard Tab navigation")
        assert not is_visible(item(panel, 210))
        message_to(item(panel, 207), 0x00F5)
        expect(lambda: all(is_visible(item(panel, k)) for k in (208, 210, 212, 215, 216, 217)), "ASCII controls")
        assert not item(panel, 209), "obsolete ASCII Solid button"
        assert label(item(panel, 208)) == "[x] Standard" and label(item(panel, 207)).startswith("[x]")
        message_to(item(panel, 158), 0x00F5)
        assert label(item(panel, 158)).startswith("[ ]")
        def set_value(control, value):
            slider = item(panel, control)
            message_to(slider, 0x405, 1, value)
            message_to(panel, 0x114, 5, slider)
        background = item(panel, 215)
        assert label(background).startswith("[x]")
        message_to(background, 0x00F5)
        assert label(background).startswith("[ ]")
        def check_glyph_range():
            control = item(panel, 210)
            assert raw_send(control, 0x401, 0, 0) == 2 and raw_send(control, 0x402, 0, 0) == 32
            for value in (2, 32):
                set_value(210, value)
                assert label(item(panel, 1210)) == f"{value} px"
        check_glyph_range()
        set_value(210, 21)
        assert not item(panel, 211), "removed stroke density"
        perfect = item(panel, 216)
        def perfect_steps(unit):
            set_value(210, 19)
            message_to(perfect, 0xF5)
            assert label(perfect).startswith("[x]")
            assert label(item(panel, 1210)) == ("21 px" if unit == 7 else "16 px")
            message_to(perfect, 0xF5)
            assert label(item(panel, 1210)) == "19 px"
            message_to(perfect, 0xF5)
            for stop in (1, 2, 3, 4):
                set_value(210, stop)
                assert label(item(panel, 1210)) == f"{stop*unit} px"
        perfect_steps(7)
        set_value(210, 3)
        select_font(panel, 1)
        message_to(item(panel, 212), 0x00F5)
        assert label(item(panel, 212)) == "[x] Classic"
        assert raw_send(item(panel, 210), 0x400, 0, 0) == 8
        assert label(background).startswith("[ ]")
        message_to(background, 0x00F5)
        assert label(background).startswith("[x]")
        check_glyph_range()
        assert label(perfect).startswith("[ ]")
        assert raw_send(item(panel, 217), 0x147, 0, 0) == 0
        perfect_steps(8)
        select_font(panel, 3)
        set_value(210, 2)
        message_to(perfect, 0xF5)
        message_to(item(panel, 208), 0x00F5)
        assert label(background).startswith("[ ]")
        assert label(perfect).startswith("[x]") and label(item(panel, 1210)) == "21 px"
        assert raw_send(item(panel, 217), 0x147, 0, 0) == 1
        message_to(item(panel, 212), 0x00F5)
        assert raw_send(item(panel, 210), 0x400, 0, 0) == 16
        message_to(item(panel, 154), 0x00F5)
        assert not is_visible(item(panel, 210))
        command(pid, f"Catalog {folder}")
        combo = item(panel, 101)
        expect(lambda: raw_send(combo, 0x18B, 0, 0) == 1, "Unicode catalog entry")
        message_to(item(panel, 103), 0x00F5)
        expect(lambda: label(item(panel, 106)).endswith(new_path.name), "model picker loads selection")
        new_path.unlink()
        command(pid, "RefreshCatalog")
        expect(lambda: raw_send(combo, 0x18B, 0, 0) == 0, "last deletion clears list")
        assert label(item(panel, 106)).endswith(new_path.name)
        shutil.copyfile(resources / "SkinnedRibbon.glb", new_path)
        command(pid, "RefreshCatalog")
        expect(lambda: raw_send(combo, 0x18B, 0, 0) == 1, "addition refresh")
        invalid = folder / "broken.glb"
        invalid.write_text("invalid")
        command(pid, f"Load {invalid}")
        expect(lambda: "failed" in label(item(panel, 107)).lower(), "failed replacement is reported")
        command(pid, "Clip Sway")
        expect(lambda: any(line.startswith("clip,") and line.endswith(",2,1,0")
                           for line in plugin_frames(root)), "clip affects active model after failure")
        command(pid, "Pause")
        command(pid, "PanelText 1")
        command(pid, "Camera 1 43 135 0 25 0 240 180 0 1")
        expect(lambda: bounds(hwnd)[2:] == (360, 270), "camera size applied")
        scale = item(panel, 144)
        message_to(tabs, 0x0100, 0x27)
        assert is_visible(item(panel, 111))
        set_value(111, -110)
        assert label(item(panel, 1111)) == "-32"
        message_to(item(panel, 163), 0x00F5)
        for pos, degrees in [(-20, "-0.2"), (-1, "-0.01"), (0, "0"), (1, "0.01"), (36, "1"), (110, "32")]:
            set_value(111, pos)
            assert label(item(panel, 1111)) == degrees, (pos, label(item(panel, 1111)))
            assert label(item(panel, 163)).startswith("[x]" if pos else "[ ]")
        message_to(panel, 0x114, 8, item(panel, 111))
        message_to(item(panel, 163), 0x00F5)
        for _ in range(2):
            message_to(tabs, 0x0100, 0x27)
        expect(lambda: is_visible(item(panel, 214)), "Bloom quality on Light tab")
        set_value(213, 170)
        message_to(item(panel, 214), 0x00F5)
        assert label(item(panel, 214)) == "Bloom: High"
        message_to(tabs, 0x0100, 0x27)
        expect(lambda: is_visible(scale), "Graphics tab")
        rate = item(panel, 128)
        assert is_visible(rate) and raw_send(rate, 0x402, 0, 0) == 145
        for pos, expected in ((28, 30), (62, 60), (144, 144), (145, 145), (0, 0), (1, 1), (60, 60)):
            set_value(128, pos)
            assert raw_send(rate, 0x400, 0, 0) == expected
            assert label(item(panel, 1128)) == ("∞" if expected == 145 else str(expected))
        message_to(rate, 0x405, 1, 59)
        message_to(panel, 0x114, 0, rate)
        assert label(item(panel, 1128)) == "59", "arrow steps must not snap"
        set_value(128, 144)
        assert raw_send(scale, 0x401, 0, 0) == 25 and raw_send(scale, 0x402, 0, 0) == 300
        message_to(scale, 0x405, 1, 300)
        message_to(panel, 0x114, 5, scale)
        expect(lambda: any(line.startswith("aa,") and line.endswith(",1080,810")
                           for line in plugin_frames(root)), "3x scene from the panel slider")
        expect(lambda: "1080 × 810" in label(item(panel, 200)), "actual resolution in Graphics")
        message_to(item(panel, 203), 0x00F5)
        assert label(item(panel, 203)).startswith("[x]"), "adaptive resolution enabled"
        message_to(tabs, 0x0100, 0x27)
        before_scale = bounds(panel)
        assert is_visible(item(panel, 204)) and is_visible(item(panel, 205))
        message_to(item(panel, 204), 0x00F5)
        expect(lambda: bounds(panel)[2] < before_scale[2] and label(item(panel, 199)) == "95%", "smaller panel")
        message_to(item(panel, 205), 0x00F5)
        expect(lambda: bounds(panel)[2:] == before_scale[2:] and label(item(panel, 199)) == "100%", "larger panel")
        message_to(tabs, 0x0100, 27)
        expect(lambda: not is_visible(panel), "Escape closes panel")
        assert not is_enabled(hwnd)
        pump(.5)
        assert settings_file.exists()
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "restart overlay")
        expect(lambda: bounds(hwnd)[2:] == (360, 270), "settings restore after restart")
        command(pid, "Settings")
        panel = dialog(pid)
        expect(lambda: bounds(panel)[:2] == saved_settings, "settings skin position restored after restart")
        expect(lambda: label(item(panel, 106)).endswith(new_path.name), "active model restored")
        assert raw_send(item(panel, 122), 0x147, 0, 0) == 1, "selected clip restored"
        assert label(item(panel, 153)).startswith("[x]"), "panel appearance restored"
        assert raw_send(item(panel, 128), 0x400, 0, 0) == 144, "frame cap restored"
        assert raw_send(item(panel, 144), 0x400, 0, 0) == 300, "3x scale restored"
        assert label(item(panel, 203)).startswith("[x]"), "adaptive resolution restored"
        assert label(item(panel, 212)) == "[x] Classic" and label(item(panel, 158)).startswith("[ ]")
        assert raw_send(item(panel, 213), 0x400, 0, 0) == 170
        assert not is_visible(item(panel, 217))
        message_to(item(panel, 207), 0x00F5)
        assert is_visible(item(panel, 217))
        assert raw_send(item(panel, 217), 0x147, 0, 0) == 3 and label(item(panel, 216)).startswith("[ ]")
        assert raw_send(item(panel, 210), 0x400, 0, 0) == 16
        assert label(item(panel, 214)) == "Bloom: High"
        assert label(item(panel, 215)).startswith("[x]")
        message_to(item(panel, 208), 0x00F5)
        assert label(item(panel, 215)).startswith("[ ]")
        assert raw_send(item(panel, 217), 0x147, 0, 0) == 1 and label(item(panel, 216)).startswith("[x]")
        assert label(item(panel, 1210)) == "21 px"
        command(pid, "ResetSettings")
        expect(lambda: fitted_scene(root, hwnd, 540, portrait=True),
               "reset camera to automatically fitted skin defaults")
        command(pid, "Play")
        present_count = lambda: sum(row.startswith("present,") for row in plugin_frames(root))
        loads = sum(row.startswith("first_model_present,") for row in plugin_frames(root))
        model_bounds = bounds(hwnd)
        bang(pid, f'!DeactivateConfig "{SETTINGS_CONFIG}"')
        expect(lambda: not windows(pid).get("#32770"), "unloading the settings skin destroys only its panel")
        before = present_count()
        expect(lambda: present_count() > before, "animation continues after settings unload")
        assert overlay(pid) == hwnd and is_visible(hwnd) and bounds(hwnd) == model_bounds
        bang(pid, f'!ActivateConfig "{SETTINGS_CONFIG}" HologramD3D11Settings.ini')
        panel = dialog(pid)
        expect(lambda: label(item(panel, 106)).endswith(new_path.name), "panel reconnects to the scene")
        assert sum(row.startswith("first_model_present,") for row in plugin_frames(root)) == loads
        bang(pid, "!DeactivateConfig HologramD3D11")
        expect(lambda: not overlay(pid) and is_visible(panel) and not is_enabled(item(panel, 102)),
               "unloading render keeps its settings skin visible and disconnected")
        assert label(item(panel, 107)) == "Render skin is unloaded"
        bang(pid, f'!Refresh "{SETTINGS_CONFIG}"')
        panel = dialog(pid, previous=panel)
        expect(lambda: not is_enabled(item(panel, 102)), "settings starts while the renderer is absent")
        bang(pid, "!ActivateConfig HologramD3D11 HologramD3D11.ini")
        expect(lambda: overlay(pid) and is_enabled(item(panel, 102)) and
               label(item(panel, 106)).endswith(new_path.name), "new render instance reconnects to the open settings skin")
    return {"panel_pass_through": True, "keyboard_tab_and_escape": True, "unicode_catalog": True,
            "folder_refresh_and_last_entry": True, "clip_after_failed_load": True,
            "restart_model_clip_and_size": True, "panel_appearance_restored": True,
            "adaptive_restored": True, "panel_size_buttons": True,
            "render_scale_3x_restored": True, "reset": True, "independent_skin_movement": True, "settings_position_persists": True,
            "settings_unload_keeps_animating": True, "render_unload_keeps_settings": True,
            "reconnect_in_both_load_orders": True}


def test_formats(root, pid):
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "start model")
    left, top, width, height = bounds(hwnd)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.FormatBackdrop",
                           background=brush(0x181818))
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    fixture = create_window(0x08000080, backdrop.name, "Hologram import backdrop", 0x80000000,
                            left, top, width, height, None, None, instance, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    models = root / "Skins/HologramD3D11/@Resources/models"
    points = [(left + width*x//100, top + height*y//100)
              for x in range(25, 76, 5) for y in range(25, 76, 5)]
    def event(kind, request):
        return next((row.split(",") for row in plugin_frames(root)
                     if row.startswith(kind + ",") and int(row.split(",")[3]) == request), None)
    result = {}
    try:
        position(fixture, get_window(hwnd, 4), left, top, width, height, 0x50)
        cases = [("External.gltf", 1, 1), ("DataUri.gltf", 1, 1), ("TwoMaterials.obj", 2, 1),
                 ("Plain.obj", 1, 0), ("Triangle-ASCII.stl", 1, 0), ("Triangle-binary.stl", 1, 0)]
        for request, (name, parts, images) in enumerate(cases, 2):
            command(pid, f"Load {models / name}")
            def completed():
                error = event("load_error", request)
                if error:
                    raise RuntimeError(f"{name}: {error[-1]}")
                return event("first_model_present", request)
            expect(completed, name)
            data = event("loaded", request)
            assert tuple(map(int, data[5:7])) == (parts, images), (name, data)
            expect(lambda: sum(color != [24]*3 for color in sample(points)) >= 8, "visible " + name)
            result[name] = {"primitives": parts, "images": images}
        stable = sample(points)
        import json
        invalid = json.loads((models / "External.gltf").read_text())
        for request, reference in enumerate(("assets/missing.bin", "../outside.bin", "https://example.invalid/buf.bin"), 8):
            invalid["buffers"][0]["uri"] = reference
            file = models / f"bad-{request}.gltf"
            file.write_text(json.dumps(invalid))
            command(pid, f"Load {file}")
            expect(lambda: event("load_error", request), "dependency rejection")
            assert sample(points) == stable, "working model survives dependency failure"
        result["missing_and_escaping_dependencies"] = True
        return result
    finally:
        destroy(fixture)


def test_orbit(root, pid):
    """Send drag messages without moving the desktop pointer. Test real hit routing separately."""
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(l.startswith("first_model_present,") for l in plugin_frames(root)), "displayed model")

    def events(name):
        return [s.split(",") for s in plugin_frames(root) if s.startswith(name + ",")]

    def center(rect):
        x, y, width, height = rect
        return 2*x + width, 2*y + height

    def gesture(msg, x=0, y=0):
        raw_send(hwnd, 0x8000 + msg, 1, (x & 65535) | ((y & 65535) << 16))

    def measure(drag):
        initial = bounds(hwnd)
        offset = len(events("surface"))
        canvas_count = len(events("canvas"))
        count = len(events("present"))
        if drag:
            gesture(9, 325, 360)
        else:
            command(pid, "Spin 180")
        rectangles = set()
        for i in range(60):
            if drag:
                gesture(10, 330 + i*5, 360 + 3*min(i, 60-i))
            pump(.024)
            rectangles.add(bounds(hwnd))
        if drag:
            gesture(11)
        else:
            command(pid, "Spin 0")
        pump(.9)
        final = bounds(hwnd)
        presented = events("present")
        assert len(presented)-count > 20, "rotation did not render"
        assert len(rectangles) == 1, rectangles
        during = rectangles.pop()
        assert center(initial) == center(during) == center(final), (initial, during, final)
        assert initial == during == final, (initial, during, final)
        assert len(events("canvas")) == canvas_count, "orbit changed composition bounds"
        changes = len(events("surface")) - offset
        assert changes <= 2, changes
        pump(.2)
        assert len(events("present")) == len(presented), "rotation failed to settle"
        return dict(start=initial, rotating=during, end=final, surface_changes=changes,
                    frames=len(presented)-count)

    command(pid, "Pause")
    command(pid, "Ascii 8 1 2 1")
    command(pid, "WindowSize 480")
    pump(.4)
    result = {"drag": measure(True), "spin_at_pitch": measure(False)}
    assert not events("graphics_error") and not events("coverage_error")
    return result


def test_effects(root, pid):
    """Compare composited pixels on a fixed backdrop in a disposable profile."""
    hwnd = expect(lambda: overlay(pid), "overlay window")
    resources = root / "Skins/HologramD3D11/@Resources"
    models = resources / "models"

    def events(name):
        return [s.split(",") for s in plugin_frames(root) if s.startswith(name + ",")]

    def send(text):
        command(pid, text)

    expect(lambda: events("first_model_present"), "initial frame")
    send("Pause")
    send("Resize 360 360")
    send("Graphics 0 30 100 0 0 1.5 3 48BBA2")
    pump(.35)
    x, y, w0, h0 = bounds(hwnd)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.EffectsBackdrop",
                           background=brush(0x181818))
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    fixture = create_window(0x08000080, backdrop.name, "test", 0x80000000,
                            x, y, w0, h0, None, None, instance, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    grid = [(i, j) for i in range(x, x+w0, 3) for j in range(y, y+h0, 3)]

    def capture(setting=""):
        if setting:
            send(setting)
        pump(.31)
        return sample(grid)

    def changes(a, b):
        return sum(i != j for i, j in zip(a, b))

    def load(name):
        n = len(events("first_model_present"))
        send(f"Load {models / name}")
        expect(lambda: len(events("first_model_present")) > n, name)

    try:
        position(fixture, hwnd, x, y, w0, h0, 0x50)
        def static_ascii(setting):
            pixels = capture(setting)
            frames = events("present")
            assert pixels == capture() and frames == events("present"), "idle ASCII should sleep"
            assert pixels[0] == [24, 24, 24]
            return pixels

        frozen = static_ascii("Ascii 14 1 0 0")
        # The legacy speed argument stays inert. Vertex Color now selects Solid.
        assert static_ascii("Ascii 14 1 1.5 0 0") == frozen
        solid = static_ascii("Ascii 14 1 0 1")
        assert capture("Ascii 14 1 1 1") == solid
        assert capture("Ascii 14 1 0 0") == frozen
        assert capture("Ascii 14 .1 0 1") == solid == capture("Ascii 14 0 1")
        large = capture("Ascii 28 .1 0 1")
        classic = static_ascii("Ascii 8 1 2 1")
        inside = [i for i, pixel in enumerate(frozen) if pixel != [24]*3]
        gaps = sum(classic[i] == [24]*3 for i in inside)
        assert len(inside)*.25 < gaps < len(inside)*.95
        assert changes(classic, capture("Ascii 16 1 2 1")) > 100
        assert capture("Ascii 8 1 2 1") == classic
        deltas = [changes(a, b) for a, b in [(frozen, solid), (solid, large)]]
        assert min(deltas) > 100
        send("Shading 2")
        send("Lights 0 0 1 0 000000 0 000000 0 000000")
        dark = capture("Ascii 7 1.89 0 0")
        assert max(max(k) for k in dark) <= 24, "unexpected light in a dark scene"
        blue = capture("Lights 1 0 1 1 0000FF 1 0000FF 1 0000FF")
        assert max(max(r,g) for r,g,b in blue) <= 24 and max(b for r,g,b in blue) > 40
        neutral = {}
        for mode in (0, 2):
            for scale in (100, 50, 25):
                send(f"Graphics 4 60 {scale} 0 0 1.5 3 FFFFFF")
                send(f"Ascii 8 1 {mode} 1")
                send("Shading 2")
                white = capture("Lights 0 0 1 3 FFFF00 3 FFFF00 3 FFFF00")
                assert white == capture("Shading 1"), "solid ASCII inherited lighting"
                assert all(r == g == b for r, g, b in white), "warm cast in solid ASCII"
                assert sum(r == 255 for r, _, _ in white) > 500, "expected white ink"
                assert list(map(int, events("aa")[-1][6:])) == [w0*scale//100, h0*scale//100]
                assert list(map(int, events("surface")[-1][5:])) == [w0, h0]
                center = [(x+w0//2+i, y+h0//2+j) for i in range(-32,32) for j in range(-32,32)]
                levels = sorted({rgb[0] for rgb in sample(center)})
                if mode == 2:
                    assert levels == [24, 255], levels
                neutral[f"{mode}-{scale}"] = len(levels)
        send("Graphics 4 60 100 0 0 1.5 3 FFFFFF")
        # No vertex tint. The source material itself is neutral in Unlit.
        prism = json.loads((models / "External.gltf").read_text())
        prism["materials"][0] = {"pbrMetallicRoughness": {"baseColorFactor": [.4, .4, .4, 1]}}
        (models / "neutral.gltf").write_text(json.dumps(prism), encoding="utf-8")
        load("neutral.gltf")
        send("Shading 1")
        # A flat patch must repeat exactly at the glyph pitch. This catches
        # procedural direction or contrast fields even when RGB stays neutral.
        flat_mismatches = {}
        span = 140
        region = [(x+w0//2+i, y+h0//2+j) for j in range(-70,70) for i in range(-70,70)]
        for source in (0, 1):
            send("Graphics 4 60 50 0 0 1.5 3 999999")
            for height, width in ((2, 2), (7, 5), (14, 10)):
                capture(f"Ascii {height} 0 {source}")
                patch = sample(region)
                assert max(k[0] for k in patch) > 80
                if height == 2:
                    assert len({k[0] for k in patch}) == 2, "2 px cells need ink and a gap"
                mismatch = sum(patch[i] != patch[i+width] or patch[i] != patch[i+height*span]
                               for i in range(span*(span-height)) if i % span < span-width)
                flat_mismatches[f"{source}-{height}"] = mismatch
                assert not mismatch, (source, height, mismatch)
        send("Graphics 4 60 100 0 0 1.5 3 FFFFFF")
        for mode in (0, 2):
            for height in (2, 3, 5, 7, 8, 32):
                pixels = capture(f"Ascii {height} 1 {mode} 0")
                assert max(max(k)-min(k) for k in pixels) == 0, (mode, height, "color cast")
                assert sum(r > 35 for r,_,_ in pixels) > 100, (mode, height, "empty glyphs")
                if height in (2, 32):
                    outside = 1 if height == 2 else 42
                    assert pixels == capture(f"Ascii {outside} 1 {mode} 0"), "glyph height must clamp"
        load("ColoredRibbon.glb")
        vertex = []
        for source in (0, 1, 2):
            on = capture(f"Ascii 14 1 {source} 1")
            off = capture(f"Ascii 14 1 {source} 0")
            vertex.append(changes(on, off))
        assert min(vertex) > 20, vertex
        send("Graphics 0 30 100 0 0 1.5 3 FFFFFF")
        send("Shading 2")
        send("Lights 0 0 1 0 000000 0 000000 0 000000")
        send("Glow 0")
        # Make a textured, red-only emitter from the redistributable prism.
        gltf = json.loads((models / "External.gltf").read_text())
        gltf["extensionsUsed"] = ["KHR_materials_emissive_strength"]
        mat = gltf["materials"][0]
        mat["emissiveFactor"] = [.25, 0, 0]
        mat["emissiveTexture"] = {"index": 0}
        strength = {"emissiveStrength": 1}
        mat["extensions"] = {"KHR_materials_emissive_strength": strength}
        for level in (1, 3):
            strength["emissiveStrength"] = level
            name = f"emitter-{level}.gltf"
            (models / name).write_text(json.dumps(gltf), encoding="utf-8")
            load(name)
            pixels = capture()
            if level == 1:
                weak = pixels
        assert sum(r > 80 and g == b == 0 for r, g, b in weak) > 30
        assert sum(b[0] > a[0]+5 for a, b in zip(weak, pixels)) > 30
        # The grid's border is nearly black. Use a uniform emitter to isolate
        # the halo footprint from that texture and its mip levels.
        del mat["emissiveTexture"]
        (models / "uniform.gltf").write_text(json.dumps(gltf), encoding="utf-8")
        load("uniform.gltf")
        uniform = capture()
        halos = []
        for spread, quality in ((.3, 1), (2.5, 1), (1, 0), (1, 2)):
            bloom = capture(f"Bloom 1 {spread} {quality}")
            halos.append(sum(a == [24]*3 and b[0] > 28 for a, b in zip(uniform, bloom)))
        assert min(halos) > 0 and halos[1] > halos[0], halos
        assert capture("Glow 0") == uniform, "turning off Bloom must restore the same emission"
        # At height 24, the right three columns in every 18 px cell are gaps.
        classic_off = capture("Ascii 24 1 2 0")
        classic_on = capture("Bloom 1 1 2")
        assert changes(classic_off, classic_on) > 100, "Classic missed the halo"
        assert all(rgb == [24]*3 for (i,j),rgb in zip(grid,classic_on) if (i-x)%18 == 15), "Bloom leaked through glyph gaps"
        send("Settings")
        panel = dialog(pid)
        bang(pid, f'!Move 950 100 "{SETTINGS_CONFIG}"')
        pump(.4)
        background = item(panel, 215)
        message_to(background, 0x00F5)
        filled = capture()
        assert sum(a == [24]*3 and b[0] > 28 for a,b in zip(classic_on,filled)) > 100
        assert capture("Ascii 14 1 0 0") != filled
        assert label(background).startswith("[x]")
        standard_on = capture()
        message_to(background, 0x00F5)
        standard_off = capture()
        assert sum(a[0] > 28 and b == [24]*3 for a,b in zip(standard_on,standard_off)) > 100
        assert capture("Ascii 24 1 2 0") == filled
        message_to(background, 0x00F5)
        assert capture() == classic_on

        # On an unlit white surface with gaps, every scaled bitmap pixel must
        # cover a constant N by N desktop block, even with a 25% 3D input.
        send("Graphics 4 60 25 0 0 1.5 3 FFFFFF")
        font_counts = {}
        span = 144
        region = [(x+192+i, y+192+j) for j in range(span) for i in range(span)]
        for mode, unit in ((0, 7), (2, 8)):
            send(f"Ascii 19 {mode} 1")
            pump(.3)
            assert label(background).startswith("[ ]")
            message_to(item(panel, 216), 0xF5)
            for multiple in (2, 3, 4):
                message_to(item(panel, 210), 0x405, 1, multiple)
                message_to(panel, 0x114, 5, item(panel, 210))
                assert label(item(panel, 1210)) == f"{multiple*unit} px"
                images = set()
                for font in range(4):
                    select_font(panel, font)
                    pump(.24)
                    pixels = sample(region)
                    ink = bytes(r > 30 for r,g,b in pixels)
                    assert 0 < sum(ink) < len(ink), (mode, multiple, font, sum(ink))
                    for row in range(span):
                        for col in range(span):
                            origin = (row-row%multiple)*span + col-col%multiple
                            assert ink[row*span+col] == ink[origin], (mode, multiple, font, col, row)
                    images.add(ink)
                assert len(images) == 4, (mode, multiple, "font switch failed")
                font_counts[f"{mode}-{multiple}"] = len(images)
        assert not any(events(k) for k in ("graphics_error", "coverage_error", "load_error", "upload_error"))
        return dict(flat_mismatches=flat_mismatches, pixel_perfect_fonts=font_counts, neutral_center_levels=neutral, classic_gaps=gaps, idle_presents=0, source_size=deltas,
                    vertex_color=vertex, emission_peaks=[max(c[0] for c in image) for image in (weak, pixels)],
                    halo_samples=halos)
    finally:
        destroy(fixture)


def test_lighting(root, pid):
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "start model")
    left, top, width, height = bounds(hwnd)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.LightingBackdrop",
                           background=brush(0x181818))
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    fixture = create_window(0x08000080, backdrop.name, "Hologram lighting backdrop", 0x80000000,
                            left, top, width, height, None, None, instance, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    resources = root / "Skins/HologramD3D11/@Resources"
    points = [(left+width*x//100, top+height*y//100)
              for x in range(24, 77, 3) for y in range(24, 77, 3)]
    def event(kind, request):
        return any(line.startswith(kind + ",") and int(line.split(",")[3]) == request
                   for line in plugin_frames(root))
    try:
        position(fixture, get_window(hwnd, 4), left, top, width, height, 0x50)
        command(pid, "Shading 2")
        command(pid, f"Load {resources / 'models/PBR-Authored.glb'}")
        expect(lambda: event("first_model_present", 2), "authored PBR")
        pump(.1)
        authored = sample(points)
        command(pid, f"Load {resources / 'models/PBR-UnitFactors.glb'}")
        expect(lambda: event("first_model_present", 3), "unit metallic and roughness")
        expect(lambda: sum(a != b for a,b in zip(authored, sample(points))) > 60, "metal and roughness factors affect visible output")
        command(pid, "Lights 0 1 0 0 FFFFFF 0 FFFFFF 0 FFFFFF")
        pump(.1)
        ambient_only = sample(points)
        env_pixels = {}
        for request, name in enumerate(("Studio", "Warm.hdr", "Cool.exr", "Grid.png", "Grid.jpg"), 1):
            path = name if name == "Studio" else str(resources / "environments" / name)
            command(pid, "Environment " + path)
            def loaded():
                if event("env_error", request):
                    raise RuntimeError(f"Environment failure: {plugin_frames(root)[-5:]}")
                return event("env_ready", request)
            expect(loaded, name)
            expect(lambda: sample(points) != ambient_only, "visible IBL " + name)
            env_pixels[name] = sample(points)[len(points)//2]
        assert len({tuple(x) for x in env_pixels.values()}) >= 4
        stable = sample(points)
        command(pid, f"Environment {resources / 'missing.hdr'}")
        expect(lambda: event("env_error", 6), "environment failure is reported")
        assert sample(points) == stable
        bang(pid, "".join(f'[!CommandMeasure Hologram "Environment {path}" HologramD3D11]'
                         for path in [resources / "environments/Warm.hdr", "Studio", "None"]))
        expect(lambda: event("env_ready", 9), "last environment wins")
        assert not event("env_ready", 7) and not event("env_ready", 8)
        expect(lambda: sample(points) == ambient_only, "None clears IBL")
        modes = {}
        command(pid, "Shading 1")
        for mode in (0, 1, 2, 3):
            command(pid, f"Graphics {mode} 60 75 1 1 4 14 FFC040")
            pump(.11)
            modes[str(mode)] = sample(points)
        assert len({str(x) for x in modes.values()}) == 4, "four visually distinct display modes"
        command(pid, "Graphics 0 60 100 0 1 1.5 3 A2C8E8")
        command(pid, f"Load {resources / 'models/AlphaLayers.glb'}")
        expect(lambda: event("first_model_present", 4), "overlapping BLEND primitives")
        blended = {}
        points_alpha = [(left+width//12, top+height//6), (left+width//2, top+height//2)]
        for shade in (24, 224):
            handle = brush(shade * 0x010101)
            position(fixture, hwnd, left, top, width, height, 0x50)
            set_class(fixture, -10, handle)
            redraw(fixture, None, None, 0x105)
            pump(.15)
            expect(lambda: sample(points_alpha)[0] == [shade]*3, f"backdrop RGB {shade}, read {sample(points_alpha)}")
            outside, center = sample(points_alpha)
            assert outside == [shade]*3, (shade, outside, center)
            assert center[0] > center[2] > center[1] + 30
            blended[str(shade)] = center
        assert all(49 <= hi-lo <= 61 for lo,hi in zip(blended["24"], blended["224"])), blended
        count = sum(row.startswith("present,") for row in plugin_frames(root))
        pump(.5)
        assert count == sum(row.startswith("present,") for row in plugin_frames(root))
        command(pid, f"Load {resources / 'models/ColoredRibbon.glb'}")
        expect(lambda: event("first_model_present", 5), "vertex-colored skinned ribbon")
        skinned_modes = []
        dense = [(left+width*x//100, top+height*y//100)
                 for x in range(20, 81, 2) for y in range(16, 85, 2)]
        for mode in (0, 1, 2, 3):
            command(pid, f"Graphics {mode} 60 100 0 0 3 14 FFFFFF")
            command(pid, "Play")
            pump(.11)
            a = sample(dense)
            pump(.23)
            b = sample(dense)
            assert a != b and len(set(map(tuple, b))) >= 3, f"colored skin in mode {mode}"
            skinned_modes.append(mode)
            command(pid, "Pause")
        return {"metallic_roughness_factors": True, "environment_pixels": env_pixels,
                "environment_failure_preserved": True, "latest_environment_committed": True,
                "four_display_modes": True, "colored_skin_modes": skinned_modes, "linear_alpha_on_backdrops": blended,
                "settled_zero_presents": True}
    finally:
        destroy(fixture)


def test_antialiasing(root, pid):
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "start model")
    command(pid, "Shading 1")
    command(pid, "Camera 0 37.24226 100 0 0 13 360 360 0 0")
    path = root / "Skins/HologramD3D11/@Resources/models/AlphaLayers.glb"
    command(pid, f"Load {path}")
    expect(lambda: any(line.startswith("first_model_present,") and line.endswith(",2")
                       for line in plugin_frames(root)), "alpha layers visible")
    left, top, width, height = bounds(hwnd)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.AABackdrop")
    assert register(c.byref(backdrop))
    fixture = create_window(0x08000080, backdrop.name, "Hologram AA backdrop", 0x80000000,
                            left, top, width, height, None, None, instance, None)
    assert fixture
    points = [(left+width//12, top+height//6), (left+width//2, top+height//2)]
    grid = [(x, y) for x in range(left+width//12, left+11*width//12, 2)
            for y in range(top+height//12, top+11*height//12, 2)]
    brushes = []
    result = {}

    def frame_count():
        return sum(row.startswith("present,") for row in plugin_frames(root))

    def background(value):
        handle = brush(value * 0x010101)
        brushes.append(handle)
        set_class(fixture, -10, handle)
        redraw(fixture, None, None, 0x105)
        expect(lambda: sample(points)[0] == [value]*3, "transparent corner")

    try:
        position(fixture, hwnd, left, top, width, height, 0x50)
        background(24)
        baseline = None
        for mode, name in ((0, "Off"), (1, "SSAA"), (2, "CMAA2"), (4, "FXAA"), (5, "TAA"),
                           (6, "SMAA"), (7, "Progressive")):
            background(24)
            before = frame_count()
            command(pid, f"Antialiasing {name}")
            expect(lambda: frame_count() > before, name + " first present")
            pump(.55)
            aa = [row.split(",") for row in plugin_frames(root) if row.startswith("aa,")][-1]
            assert list(map(int, aa[3:5])) == [mode, mode], aa
            frames = frame_count() - before
            if name in ("TAA", "Progressive"):
                assert frames == (8 if name == "TAA" else 16), frames
            dark = sample(points)[1]
            pixels = sample(grid)
            if baseline is None:
                baseline = pixels
            changed = sum(a != b for a,b in zip(baseline, pixels))
            if mode:
                assert changed > 0, name + " left the test edges unchanged"
            background(224)
            bright = sample(points)[1]
            assert all(49 <= hi-lo <= 61 for lo,hi in zip(dark,bright)), (name, dark, bright)
            settled = frame_count()
            pump(.2)
            assert frame_count() == settled, name + " continues presenting when settled"
            result[name] = {"samples": int(aa[5]), "scene_size": list(map(int, aa[6:])),
                            "changed_pixels": changed, "frames_to_settle": frames,
                            "alpha_backdrop_difference": [hi-lo for lo,hi in zip(dark,bright)]}
        for percent, name in ((150, "Off"), (300, "Off"), (300, "CMAA2"), (300, "FXAA"),
                              (300, "TAA"), (300, "SMAA"), (300, "Progressive"), (300, "SSAA")):
            background(24)
            before = frame_count()
            command(pid, f"Graphics 0 60 {percent} 0 0 1.5 3 AAAAAA")
            command(pid, f"Antialiasing {name}")
            expect(lambda: frame_count() > before, "supersampled frame")
            pump(.5)
            scene = [row for row in plugin_frames(root) if row.startswith("aa,")][-1].split(",")
            surface = [row for row in plugin_frames(root) if row.startswith("surface,")][-1].split(",")
            factor = percent / 100 * (2 if name == "SSAA" else 1)
            size = list(map(int, scene[6:]))
            assert size == [int(width * factor + .5), int(height * factor + .5)], scene
            assert list(map(int, surface[5:])) == [width, height], surface
            dark = sample(points)[1]
            pixels = sample(grid)
            changed = sum(a != b for a, b in zip(baseline, pixels))
            assert changed > 0, (name, percent, "no edge coverage improvement")
            if name == "Off" and percent == 300:
                triple = pixels
            if name == "SSAA":
                # Compare 1x and 3x against the same scene supersampled at 6x.
                def distance(image):
                    return sum(abs(a - b) for rgb, ref in zip(image, pixels) for a, b in zip(rgb, ref))
                native_error, triple_error = distance(baseline), distance(triple)
                assert triple_error < native_error, (native_error, triple_error)
                result["absolute_rgb_error_vs_6x"] = {"1x": native_error, "3x": triple_error}
            background(224)
            bright = sample(points)[1]
            assert all(49 <= hi-lo <= 61 for lo, hi in zip(dark, bright)), (name, dark, bright)
            settled = frame_count()
            pump(.2)
            assert frame_count() == settled
            result[f"{name}_{percent}"] = {"scene_size": size, "changed_pixels": changed,
                                          "surface": [width, height], "settled": True}
        assert not any(row.startswith("graphics_error,") for row in plugin_frames(root))
        return result
    finally:
        destroy(fixture)
        for handle in brushes:
            delete(handle)


def test_avatars(root, pid):
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "start model")
    left, top, width, height = bounds(hwnd)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.AvatarBackdrop",
                           background=brush(0x181818))
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    fixture = create_window(0x08000080, backdrop.name, "Hologram avatar backdrop", 0x80000000,
                            left, top, width, height, None, None, instance, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    models = root / "Skins/HologramD3D11/@Resources/models"
    points = [(left+width*x//100, top+height*y//100)
              for x in range(12, 89, 2) for y in range(12, 89, 2)]

    def event(kind, request):
        return next((row.split(",") for row in plugin_frames(root)
                     if row.startswith(kind + ",") and int(row.split(",")[3]) == request), None)
    def load(name, request):
        command(pid, f"Load {models / name}")
        def ready():
            error = event("load_error", request)
            if error:
                raise RuntimeError(f"{name}: {error[-1]}")
            return event("first_model_present", request)
        expect(ready, name)
        expect(lambda: any(color != [24]*3 for color in sample(points)), "visible " + name)
        return event("loaded", request)

    try:
        position(fixture, get_window(hwnd, 4), left, top, width, height, 0x50)
        results = {}
        for request, name in enumerate(("Ribbon-External.fbx", "Ribbon-Embedded.fbx",
                                         "Avatar0-Ribbon.vrm", "Avatar1-Ribbon.vrm"), 2):
            geometry = load(name, request)
            assert int(geometry[6]) == 1 and int(geometry[7]) >= 1, (name, geometry)
            before = sample(points)
            pump(.3)
            assert sample(points) != before, name
            command(pid, "Pause")
            pump(.09)
            snapshot = sample(points)
            pump(.28)
            assert sample(points) == snapshot, name
            if name.endswith(".vrm"):
                command(pid, "Clip Sway")
                expect(lambda: any(row.startswith("clip,") and row.endswith(f",{request},1,0")
                                   for row in plugin_frames(root)), "VRM clip selection")
            results[name] = {"primitives": int(geometry[5]), "images": int(geometry[6]), "clips": int(geometry[7]),
                             "visible_first_pose_and_playback": True}
            command(pid, "Play")
        command(pid, "Pause")
        command(pid, "Shading 2")
        command(pid, "Camera 0 37.24 100 15 26 0 360 360 0 0")
        load("Avatar1-ToonPlain.vrm", 6)
        pump(.13)
        plain = sample(points)
        load("Avatar1-ToonOutline.vrm", 7)
        pump(.13)
        outline = sample(points)
        from collections import Counter
        changes = Counter((tuple(p),tuple(q)) for p,q in zip(plain,outline) if p != q)
        assert any(p != q and p == [24]*3 and q[0] > q[1]+18 for p,q in zip(plain, outline)), (
            "toon outline silhouette", len(changes), changes.most_common(9))
        command(pid, "Lights 0 0 0 0 FFFFFF 0 FFFFFF 0 FFFFFF")
        expect(lambda: sample(points) != outline, "toon direct lighting response")
        command(pid, "Lights 0 0 0 3 FFFFFF 1 FFFFFF 0 FFFFFF")
        command(pid, "Frame")
        command(pid, "Camera 0 37.24 100 0 0 0 360 360 0 0")
        load("Avatar1-Mask.vrm", 8)
        pump(.13)
        left, top, width, height = bounds(hwnd)
        cutout = sample([(left+width*42//100, top+height//2),(left+width*58//100, top+height//2)])
        assert ([24]*3 in cutout) and (cutout[0] != cutout[1]), cutout
        load("Avatar1-Blend.vrm", 9)
        pump(.13)
        center = sample([(left+width//2, top+height//2)])[0]
        assert center[0] > center[1] and center[2] > center[1], center
        results["mtoon"] = {"outline": True, "light_response": True, "alpha_mask": cutout, "alpha_blend": center}
        command(pid, "Shading 1")
        command(pid, "Rest")
        load("Avatar1-Ribbon.vrm", 10)
        pump(.13)
        deformed = sample(points)
        load("Avatar1-Ribbon-Neutral.vrm", 11)
        pump(.13)
        assert sample(points) != deformed, "sparse default morph weights alter the pose"
        results["default_sparse_morph"] = True
        return results
    finally:
        destroy(fixture)


def test_soak(root):
    first = root / "Skins/HologramD3D11"
    second = root / "Skins/HologramD3D11Second"
    shutil.copytree(first, second)
    profile = root / "Rainmeter.ini"
    text = profile.read_text(encoding="utf-16")
    text += "\n[HologramD3D11Second]\nActive=1\nWindowX=640\nWindowY=120\nAlwaysOnTop=0\nDraggable=0\n"
    profile.write_text(text, encoding="utf-16")
    large = second / "@Resources/models/Pending.stl"
    facet = struct.pack("<12fH", 0,0,1, -1,-1,0, 1,-1,0, 0,1,0, 0)
    with large.open("wb") as file:
        file.write(b"Disposable stress asset".ljust(80, b" "))
        file.write(struct.pack("<I", 250_000))
        for _ in range(25):
            file.write(facet * 10_000)

    def overlays(pid):
        return sorted((hwnd for name, hwnd in window_list(pid) if name == "HologramD3D11.Presentation"),
                      key=lambda hwnd: bounds(hwnd)[0])

    def send_skin(pid, command_text, config):
        bang(pid, f'!CommandMeasure Hologram "{command_text}" {config}')

    configs = ("HologramD3D11", "HologramD3D11Second")
    with run_profile(root) as pid:
        expect(lambda: len(overlays(pid)) == 2, "two overlays")
        for i, config in enumerate(configs):
            send_skin(pid, f"Resize {240 + i * 40} {180 + i * 30}", config)
        expect(lambda: [bounds(hwnd)[2:] for hwnd in overlays(pid)] == [(360,270), (420,315)],
               "independent skin sizes")
        assert window_style(overlays(pid)[0], -20) & 8
        assert not window_style(overlays(pid)[1], -20) & 8
        for _ in range(5):
            send_skin(pid, f"Load {large}", configs[1])
            pump(.015)
            bang(pid, f"!Refresh {configs[1]}")
            expect(lambda: len(overlays(pid)) == 2, "second skin refresh during pending import")
            send_skin(pid, "Hide", configs[1])
            expect(lambda: not is_visible(overlays(pid)[1]), "second skin hides independently")
            assert is_visible(overlays(pid)[0])
            send_skin(pid, "Show", configs[1])
            expect(lambda: is_visible(overlays(pid)[1]), "second skin shows again")
        pump(.4)
        assert all((folder / "HologramD3D11.settings").exists() for folder in (first, second))
    with run_profile(root) as pid:
        expect(lambda: len(overlays(pid)) == 2, "restart both profiles")
        expect(lambda: [bounds(hwnd)[2:] for hwnd in overlays(pid)] == [(360,270), (420,315)],
               "two skin state files restored separately")
        send_skin(pid, "Settings", configs[0])
        panel = dialog(pid)
        message_to(item(panel, 102), 0x00F5)
        title = bind(user, "GetWindowTextW", c.c_int, w.HWND, w.LPWSTR, c.c_int)
        def file_picker():
            for _, hwnd in window_list(pid):
                name = c.create_unicode_buffer(256)
                title(hwnd, name, 256)
                if name.value == "Open a local hologram model" and is_visible(hwnd):
                    return hwnd
            return None
        expect(file_picker, "native file picker", timeout=10)
        bang(pid, f'!DeactivateConfig "{SETTINGS_CONFIG}"')
        expect(lambda: not file_picker(), "file picker cancels on settings unload")
        assert len(overlays(pid)) == 2, "settings unload leaves both render skins"
        bang(pid, f'!DeactivateConfig {configs[0]}')
        send_skin(pid, f"Load {large}", configs[1])
        bang(pid, f'!DeactivateConfig {configs[1]}')
        expect(lambda: not overlays(pid), "last overlay destroyed during pending import")
        path = str(root / "Plugins/HologramD3D11.dll").casefold()
        expect(lambda: all(item.path.casefold() != path for item in psutil.Process(pid).memory_maps()),
               "DLL unmapped after both skins unload")
    displays = bind(user, "GetSystemMetrics", c.c_int, c.c_int)(80)
    return {"mixed_z_order": True, "separate_skin_state_after_restart": True,
            "refresh_cycles_during_pending_import": 5, "picker_cancelled": True,
            "unload_during_pending_import_and_dll_unmapped": True, "active_displays": displays}

def test_references(root, pid, candidates):
    hwnd = expect(lambda: overlay(pid), "overlay window")
    expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "start model")
    left, top, width, height = bounds(hwnd)
    span = max(width, height)
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.ReferenceBackdrop",
                           background=brush(0x181818))
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    fixture = create_window(0x08000080, backdrop.name, "Hologram reference backdrop", 0x80000000,
                            left, top, span, span, None, None, instance, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    # The fitted overlay can be a short strip for models such as a sheathed sword.
    # Keep one crop, including its borders, across both tall and wide models.
    points = [(left+x, top+y) for x in range(2, span-2, 4) for y in range(2, span-2, 4)]
    result = {}
    process = psutil.Process(pid)
    def private_mib():
        return process.memory_info().private / 2**20

    try:
        position(fixture, hwnd, left, top, span, span, 0x50)
        command(pid, "Pause")
        pump(.2)
        previous = sample(points)
        for request, path in enumerate(candidates, 2):
            before = peak = private_mib()
            started = time.monotonic()
            command(pid, f"Load {path.resolve()}")
            def completion():
                nonlocal peak
                peak = max(peak, private_mib())
                return next((row for row in plugin_frames(root)
                             if row.startswith(("first_model_present,", "load_error,", "upload_error,"))
                             and int(row.split(",", 4)[3]) == request), None)
            try:
                event = expect(completion, path.name, timeout=60)
            except RuntimeError as error:
                result[path.name] = {"status": "timeout", "detail": str(error)}
                continue
            elapsed = (time.monotonic() - started) * 1000
            pump(.25)
            current = sample(points)
            changed = sum(a != b for a, b in zip(previous, current))
            pixels = sum(value != [24]*3 for value in current)
            presents = sum(1 for line in plugin_frames(root)
                           if line.startswith("present,") and int(line.split(",")[9]) == request)
            status = event.split(",", 1)[0]
            if status == "first_model_present":
                status = "visible" if changed and pixels else "no_pixel_change"
            settled = private_mib()
            result[path.name] = {"status": status, "bytes": path.stat().st_size, "event": event,
                                 "completion_ms": round(elapsed, 1), "paused_presents": presents,
                                 "changed_crop_samples": changed, "non_backdrop_samples": pixels,
                                 "previous_frame_preserved": not changed,
                                 "before_private_mib": round(before, 1),
                                 "sampled_peak_private_mib": round(max(peak, settled), 1),
                                 "settled_private_mib": round(settled, 1)}
            previous = current
        return result
    finally:
        destroy(fixture)


def test_ini_policy(root):
    skin = root / "Skins/HologramD3D11/HologramD3D11.ini"
    settings = skin.with_name("HologramD3D11.settings")
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "initial overlay")
        expect(lambda: any(row.startswith("first_model_present,") for row in plugin_frames(root)), "initial model")
        command(pid, "Resize 240 180")
        expect(lambda: bounds(hwnd)[2:] == (360,270), "persist a different size")
        pump(.4)
        assert settings.exists()
    skin.write_text(skin.read_text().replace("OverlayWidth=360","OverlayWidth=420"))
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "edited INI overlay")
        expect(lambda: fitted_scene(root, hwnd, 630), "edited INI seed takes precedence")
    settings.write_bytes(b"corrupt settings")
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "corrupt-settings fallback overlay")
        expect(lambda: fitted_scene(root, hwnd, 630), "invalid file falls back to INI")
        command(pid, "Settings")
        panel = dialog(pid)
        expect(lambda: "invalid" in label(item(panel,107)).lower(), "fallback diagnostic")
    return {"changed_ini_seed_applied": True, "corrupt_settings_used_ini_defaults": True,
            "fallback_diagnostic_visible": True}


def test_gpu(root):
    settings = root / "Skins/HologramD3D11/HologramD3D11.settings"

    def rows(event):
        return [s.split(",") for s in plugin_frames(root) if s.startswith(f"{event},{pid},")]

    def ready():
        expect(lambda: rows("first_model_present"), "model presented", 15)
        return overlay(pid)

    with run_profile(root) as pid:
        hwnd = ready()
        command(pid, "Settings")
        panel = dialog(pid)
        picker = item(panel, 218)
        for _ in range(3):
            message_to(item(panel, 100), 0x0100, 0x27)
        expect(lambda: is_visible(picker), "GPU picker on Graphics")
        names = []
        for i in range(raw_send(picker, 0x146, 0, 0)):
            name = c.create_unicode_buffer(256)
            raw_send(picker, 0x148, i, c.addressof(name))
            names.append(name.value)
        assert len(names) >= 2 and names[0].startswith("Auto")
        command(pid, "Resize 320 320")
        command(pid, "Shading 2")
        command(pid, "Environment Studio")
        expect(lambda: rows("env_ready"), "studio environment", 15)
        command(pid, "Load @Resources/SkinnedRibbon.glb")
        expect(lambda: len(rows("first_model_present")) == 2, "animated GLB")
        command(pid, "Clip Sway")
        expect(lambda: any(r[3:5] == ["2", "1"] for r in rows("clip")), "active clip")
        command(pid, "Pause")
        pump(.4)
        x, y, w0, h0 = bounds(hwnd)
        points = [(x + w0*i//100, y + h0*j//100) for i in range(30, 71, 3) for j in range(24, 77, 3)]
        default = rows("adapter")[0][3]
        for i in [*range(1, len(names)), 0]:
            count = len(rows("adapter"))
            before = rows("present")[-1][10]
            message_to(picker, 0x14E, i)
            message_to(panel, 0x111, (1 << 16) | 218, picker)
            expect(lambda: len(rows("adapter")) > count, "GPU switch", 12)
            actual = rows("adapter")[-1][3]
            assert (names[i].startswith(actual) if i else default == actual), (i, names, actual)
            assert actual in label(item(panel, 219)) and rows("gpu")[-1][-1] == "0"
            pump(.25)
            frames = rows("present")
            assert frames[-1][10] == before and frames[-1][9] == "2"
            paused = sample(points)
            pump(.25)
            assert frames == rows("present") and paused == sample(points)
            command(pid, "Play")
            expect(lambda: sample(points) != paused, "skinned pixels change after device switch")
            command(pid, "Pause")
            pump(.25)
        assert len(rows("loaded")) == 2 and len(rows("env_ready")) == 1
        command(pid, "Hide")
        pump(.25)
        frames = rows("present")
        command(pid, f"GPU {len(names)-1}")
        expect(lambda: rows("adapter")[-1][3] in names[-1] and
               raw_send(picker, 0x147, 0, 0) == len(names)-1, "hidden GPU selection")
        pump(.55)
        assert frames == rows("present") and not rows("graphics_error") and not rows("adapter_error")
        saved = settings.read_text(encoding="utf-16").splitlines()
        assert saved[0] == "HologramD3D11 13" and any(map(int, saved[-1].split()))

    with run_profile(root) as pid:
        ready()
        assert len(rows("adapter")) == 1 and names[-1].startswith(rows("adapter")[0][3])
        assert rows("clip")[-1][4] == "1"
        command(pid, "GPU 0")
        expect(lambda: len(rows("adapter")) == 2, "return to Auto")
        assert rows("adapter")[-1][3] == default

    saved[-1] = "65535 65535 65535 65535 1"
    settings.write_text("\n".join(saved) + "\n", encoding="utf-16", newline="\n")
    with run_profile(root) as pid:
        ready()
        assert rows("gpu")[0][-1] == "1" and rows("adapter")[0][3] == default
        command(pid, "Settings")
        panel = dialog(pid)
        expect(lambda: "Fallback" in label(item(panel, 219)), "fallback surfaced")
        assert raw_send(item(panel, 218), 0x147, 0, 0) == len(names)
        command(pid, "GPU 0")
        expect(lambda: "Active" in label(item(panel, 219)), "fallback cleared")
    return {"options": names, "auto": default, "switch_preserves_pose": True, "resumed_pixels": True,
            "hidden_zero_presents": True, "direct_restart": True, "missing_gpu_fallback": True}


def test_fullscreen(root, click=False, maximized=False):
    """Check renderer submissions beneath full-size windows with a partly offscreen canvas."""
    metrics = bind(user, "GetSystemMetrics", c.c_int, c.c_int)
    foreground = bind(user, "GetForegroundWindow", w.HWND)
    activate = bind(user, "SetForegroundWindow", w.BOOL, w.HWND)
    counter = bind(c.WinDLL("kernel32"), "QueryPerformanceCounter", w.BOOL, c.POINTER(c.c_longlong))
    width, height = metrics(0), metrics(1)
    skin = root / "Skins/HologramD3D11/HologramD3D11.ini"
    ini = skin.read_text().replace("TexturedPrism.glb", "SkinnedRibbon.glb")
    skin.write_text(ini.replace("OverlayHeight=360", "OverlayHeight=360\nOverlayY=-260"))
    cover = WindowClass(proc=backdrop_proc, instance=instance, name="Hologram.FullscreenTest",
                        background=brush(0x261A12))
    if not register(c.byref(cover)):
        raise c.WinError(c.get_last_error())
    checks = {}
    previous = foreground()

    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "overlay")
        expect(lambda: any(l.startswith("first_model_present,") for l in plugin_frames(root)), "animated model")
        process = psutil.Process(pid)
        command(pid, "Resize 320 320")
        command(pid, "Spin 12")
        command(pid, "FrameRate 60")
        pump(.6)
        assert bounds(hwnd)[1] < 0 < sum(bounds(hwnd)[1::2]), bounds(hwnd)
        start = next(l.split(",") for l in plugin_frames(root) if l.startswith("start,"))
        origin, freq = int(start[3]), int(start[4])

        def now():
            ticks = c.c_longlong()
            assert counter(c.byref(ticks))
            return (ticks.value - origin) * 1000 / freq

        def measure(key, duration):
            a = process.cpu_times()
            t = now()
            pump(duration)
            end = now()
            b = process.cpu_times()
            checks[key] = dict(start=t, end=end, cpu_ms=round((b.user+b.system-a.user-a.system)*1000, 2))

        def exercise(name, style):
            popup = create_window(style | 8, cover.name, "HologramD3D11 fullscreen test", 0x80000000,
                                  0, 0, width, height, None, None, instance, None)
            assert popup
            try:
                assert position(popup, -1, 20, 20, 320, 180, 0x50)
                pump(.12)
                if not activate(popup) and click and foreground() != popup:
                    from click_target import click_receiver
                    click_receiver(w.POINT(100, 100), popup, lambda: foreground() == popup)
                expect(lambda: foreground() == popup, "fullscreen test foreground", 1)
                assert position(popup, -1, 0, 0, width, height, 0x10)
                if not style:
                    dc = get_dc(popup)
                    try:
                        draw = bind(user, "DrawTextW", c.c_int, w.HDC, w.LPCWSTR, c.c_int, c.POINTER(w.RECT), w.UINT)
                        area = w.RECT(0, 0, width, height)
                        draw(dc, "  HologramD3D11   /   Fullscreen test (2 seconds)  ", -1, c.byref(area), 0x25)
                    finally:
                        release_dc(popup, dc)
                pump(.55)
                assert bounds(popup) == (0, 0, width, height)
                assert foreground() == popup
                measure(name, 1)
                if foreground() != popup:
                    other = c.create_unicode_buffer(256)
                    class_name(foreground(), other, 256)
                    raise AssertionError(f"Focus changed during measurement to {other.value}")
                assert is_visible(hwnd), "the widget was hidden by Rainmeter"
                # Same foreground app, now windowed and clear of the widget.
                assert position(popup, -1, width-160, height-160, 120, 120, 0x10)
                pump(.45)
                measure(name + "_resumed", .45)
            finally:
                destroy(popup)

        def exercise_maximized(name, style):
            # A captioned WS_OVERLAPPEDWINDOW with WS_MAXIMIZE. Leave focus on
            # another application, as when Task Manager is over the browser.
            zoomed = bind(user, "IsZoomed", w.BOOL, w.HWND)
            popup = create_window(style | 0x08000008, cover.name, "HologramD3D11 maximized test",
                                  0x01CF0000, 0, 0, 320, 180, None, None, instance, None)
            assert popup
            try:
                assert position(popup, -1, 0, 0, 0, 0, 0x53)
                pump(.55)
                assert zoomed(popup) and is_visible(popup) and foreground() != popup, bounds(popup)
                client = w.RECT()
                assert client_rect(popup, c.byref(client)) and client.bottom < height
                measure(name, 1)
                assert is_visible(hwnd) and foreground() != popup
                assert position(popup, None, 0, 0, 0, 0, 0x97)
                assert not is_visible(popup)
                pump(.45)
                measure(name + "_resumed", .45)
            finally:
                destroy(popup)

        cover_model = exercise_maximized if maximized else exercise
        first = "maximized" if maximized else "borderless"
        try:
            measure("playing", 1)
            cover_model(first, 0)
            command(pid, "Pause")
            command(pid, "OnDemand 0")
            pump(.3)
            cover_model("no_redirection", 0x00200000)
            command(pid, "Spin 0")
            command(pid, "OnDemand 1")
            pump(.55)
            measure("manual_pause", .45)
        finally:
            if previous and not foreground():
                activate(previous)

    frames = [row.split(",") for row in plugin_frames(root) if row.startswith("present,")]
    for check in checks.values():
        samples = [f for f in frames if check["start"] <= float(f[2]) < check["end"]]
        check["presents"] = len(samples)
    end = checks[first]["end"]
    before = next(f for f in reversed(frames) if float(f[2]) < end)
    after = next(f for f in frames if float(f[2]) >= end)
    checks["clip_time_before_and_after"] = [float(f[10]) for f in (before, after)]
    checks["displays"] = metrics(80)
    print(json.dumps(checks, indent=2))
    (root / "fullscreen.json").write_text(json.dumps(checks, indent=2) + "\n")
    for key in ("playing", first + "_resumed", "no_redirection_resumed"):
        assert checks[key]["presents"] > 5, key
    for key in (first, "no_redirection", "manual_pause"):
        assert checks[key]["presents"] == 0, key
    assert before[10] == after[10], "hidden interval advanced the clip"
    assert len({f[10] for f in frames if float(f[2]) >= checks["no_redirection"]["start"]}) == 1
    return checks


def test_blend(root):
    blender = shutil.which("blender.exe")
    if not blender:
        raise RuntimeError("The blend test requires Blender on PATH.")
    resources = root / "Skins/HologramD3D11/@Resources"
    folder = resources / "Editor models"
    folder.mkdir()
    source = folder / "\u0421\u0446\u0435\u043d\u0430 '01'.blend"
    settings = resources.parent / "HologramD3D11.settings"
    subprocess.run([blender, "--background", "--factory-startup", "--disable-autoexec", "--offline-mode",
                    "--python-exit-code", "17", "--python", str(Path(__file__).with_name("blend_fixture.py").resolve()),
                    "--", str(root)], check=True, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)

    def save(name):
        temp = source.with_suffix(".tmp")
        if name == "invalid":
            temp.write_bytes(b"not a Blender file")
        else:
            shutil.copyfile(root / (name + ".blend"), temp)
        temp.replace(source)

    def events(name):
        return [s.split(",") for s in plugin_frames(root) if s.startswith(f"{name},{pid},")]

    def loaded(count):
        def done():
            if len(events("load_error")) > errors or events("upload_error"):
                raise RuntimeError(str(plugin_frames(root)[-5:]))
            return len(events("first_model_present")) == count
        expect(done, "converted frame", 30)
        assert all(int(s[9]) for s in events("present")), "unexpected probe frame"

    def color(channel):
        def match():
            x, y, w, h = bounds(hwnd)
            rgb = sample([(x + w // 2, y + h // 2)])[0]
            return rgb if rgb[channel] > 180 and rgb[1-channel] < 40 else None
        return expect(match, "project color")

    def converter():
        return next((child for child in psutil.Process(pid).children()
                     if child.name().lower() == "blender.exe"), None)

    save("red")
    errors = 0
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "overlay")
        loaded(1)
        command(pid, "Pause")
        command(pid, "Shading 1")
        command(pid, "Settings")
        panel = dialog(pid)
        command(pid, f"Catalog {folder}")
        expect(lambda: raw_send(item(panel, 101), 0x18B, 0, 0) == 1, "blend catalog")
        message_to(item(panel, 103), 0x00F5)
        loaded(2)
        assert label(item(panel, 106)).endswith(source.name)
        assert all(int(v) > 0 for v in events("loaded")[-1][-2:]), "texture and animation"
        red = color(0)
        save("invalid")
        errors += 1
        expect(lambda: len(events("load_error")) == errors, "invalid save", 25)
        assert color(0) == red
        pump(1)
        assert not converter() and len(events("load_error")) == errors
        save("red")
        expect(converter, "conversion started")
        save("green")
        loaded(3)
        green = color(1)
        assert source.read_bytes() == (root / "green.blend").read_bytes()
        expect(lambda: settings.exists() and str(source) == json.loads(
            settings.read_text(encoding="utf-16").splitlines()[5]), "persistent source path")
        frames = len(events("present"))
        pump(1)
        assert frames == len(events("present")), "watching must not trigger idle frames"

    errors = 0
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "restored overlay")
        loaded(1)
        assert color(1) == green
        assert all(int(v) > 0 for v in events("loaded")[0][-2:])
        source.unlink()
        errors += 1
        expect(lambda: len(events("load_error")) == errors, "source removed")
        assert color(1) == green
        save("red")
        loaded(2)
        assert color(0) == red
        # Save directly from Blender, including an edit to the active object's material.
        script = ("import bpy;obj=bpy.context.active_object;"
                  "mat=bpy.data.materials.new('Green');mat.use_nodes=True;"
                  "mat.node_tree.nodes.get('Principled BSDF').inputs['Base Color'].default_value=(0,1,0,1);"
                  "obj.active_material=mat;bpy.ops.wm.save_as_mainfile(filepath=bpy.data.filepath)")
        subprocess.run([blender, "--background", "--factory-startup", "--disable-autoexec", "--offline-mode",
                        "--python-exit-code", "17", str(source), "--python-expr", script],
                       check=True, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
        loaded(3)
        color(1)
        save("red")
        child = expect(converter, "pending save")
        command(pid, "Load @Resources/TexturedPrism.glb")
        loaded(4)
        expect(lambda: not child.is_running(), "superseded Blender stopped")
        save("red")
        pump(1)
        assert not converter() and len(events("loaded")) == 4
        command(pid, f"Load {source}")
        child = expect(converter, "pending export")
        bang(pid, "!DeactivateConfig HologramD3D11")
        expect(lambda: not overlay(pid) and not child.is_running(), "unload stops Blender")
        assert not events("graphics_error") and not events("upload_error")
    return {"first_rgb": red, "updated_rgb": green, "restart_without_probe": True,
            "packed_texture_and_clip": True, "failed_save_preserves_model": True, "rapid_save": True,
            "delete_and_recreate": True, "direct_blender_save": True,
            "cancel_on_switch_and_unload": True, "idle_presents": 0}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--models", action="store_true")
    parser.add_argument("--blend", action="store_true")
    parser.add_argument("--gpu", action="store_true")
    parser.add_argument("--fullscreen", action="store_true")
    parser.add_argument("--maximized", action="store_true")
    parser.add_argument("--activate-test-window", action="store_true",
                        help="Allow a guarded click inside the fullscreen fixture if focus was denied.")
    parser.add_argument("--panel", action="store_true")
    parser.add_argument("--formats", action="store_true")
    parser.add_argument("--orbit", action="store_true")
    parser.add_argument("--effects", action="store_true")
    parser.add_argument("--lighting", action="store_true")
    parser.add_argument("--aa", action="store_true")
    parser.add_argument("--avatars", action="store_true")
    parser.add_argument("--soak", action="store_true")
    parser.add_argument("--ini-policy", action="store_true")
    parser.add_argument("--references", type=Path, nargs="+")
    args = parser.parse_args()
    root = args.profile.resolve()
    if not (root / "Rainmeter.ini").is_file() or not (root / "Plugins/HologramD3D11.dll").is_file():
        raise SystemExit("Pass a disposable profile from New-TestProfile.ps1.")
    set_dpi(-4)
    if args.gpu:
        result = test_gpu(root)
        print(json.dumps(result, indent=2))
    elif args.fullscreen or args.maximized:
        result = test_fullscreen(root, args.activate_test_window, args.maximized)
    elif args.blend:
        result = test_blend(root)
        print(json.dumps(result, indent=2))
    elif args.panel or args.soak or args.ini_policy:
        result = test_panel(root) if args.panel else test_soak(root) if args.soak else test_ini_policy(root)
        print(json.dumps(result, indent=2))
    else:
        with run_profile(root) as pid:
            test = (test_orbit if args.orbit else test_effects if args.effects else test_antialiasing if args.aa else test_avatars if args.avatars else test_lighting if args.lighting
                    else test_formats if args.formats else test_models if args.models else test_probe)
            result = test_references(root, pid, args.references) if args.references else test(root, pid)
    if args.orbit or args.effects or args.formats or args.lighting or args.aa or args.avatars or args.references:
        print(json.dumps(result, indent=2))
    (root / "probe-result.json").write_text(json.dumps(result, indent=2) + "\n")
    if args.references and any(check["status"] != "visible" for check in result.values()):
        raise SystemExit(2)


if __name__ == "__main__":
    main()
