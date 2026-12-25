"""Present a disposable receiver underneath the Rainmeter overlay for a desktop click."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import time

from probe import (WindowClass, bind, bounds, brush, command, create_window, default_proc, destroy, dialog,
                   expect, get_window, instance, is_enabled, is_visible, overlay, position,
                   plugin_frames, pump, raw_send, register, run_profile, sample, set_dpi, user, window_at, window_callback)

TITLE = "HologramD3D11 desktop click receiver"
set_title = bind(user, "SetWindowTextW", w.BOOL, w.HWND, w.LPCWSTR)
cursor = bind(user, "GetCursorPos", w.BOOL, c.POINTER(w.POINT))
move = bind(user, "SetCursorPos", w.BOOL, c.c_int, c.c_int)


class Mouse(c.Structure):
    _fields_ = [("x", w.LONG), ("y", w.LONG), ("wheel", w.DWORD), ("flags", w.DWORD),
                ("tick", w.DWORD), ("extra", c.c_size_t)]


class Keyboard(c.Structure):
    _fields_ = [("key", w.WORD), ("scan", w.WORD), ("flags", w.DWORD),
                ("tick", w.DWORD), ("extra", c.c_size_t)]


class Event(c.Union):
    _fields_ = [("mouse", Mouse), ("keyboard", Keyboard)]


class Input(c.Structure):
    _anonymous_ = ("event",)
    _fields_ = [("type", w.DWORD), ("event", Event)]


send_input = bind(user, "SendInput", w.UINT, w.UINT, c.POINTER(Input), c.c_int)
metrics = bind(user, "GetSystemMetrics", c.c_int, c.c_int)


def absolute(point):
    left, top, width, height = (metrics(i) for i in (76, 77, 78, 79))
    assert width > 1 and height > 1
    return Input(mouse=Mouse(x=round((point.x-left)*65535/(width-1)),
                             y=round((point.y-top)*65535/(height-1)), flags=0xE001))


def move_pointer(point):
    if move(point.x, point.y):
        return True
    event = absolute(point)
    return send_input(1, c.byref(event), c.sizeof(Input)) == 1


def click_receiver(point, receiver, clicked):
    old = w.POINT()
    if not cursor(c.byref(old)):
        raise c.WinError(c.get_last_error())
    try:
        if not move_pointer(point):
            raise RuntimeError(f"The desktop rejected pointer movement (Win32 {c.get_last_error()}).")
        current = w.POINT()
        assert cursor(c.byref(current)) and abs(current.x-point.x) <= 1 and abs(current.y-point.y) <= 1
        assert window_at(current) == receiver
        events = (Input * 2)(Input(mouse=Mouse(flags=0x2)), Input(mouse=Mouse(flags=0x4)))
        if send_input(2, events, c.sizeof(Input)) != 2:
            raise c.WinError(c.get_last_error())
        expect(clicked, "desktop mouse input reaches receiver", timeout=3)
    finally:
        move_pointer(old)


def inject(event):
    if send_input(1, c.byref(event), c.sizeof(Input)) != 1:
        raise c.WinError(c.get_last_error())


def inject_sequence(*events):
    batch = (Input * len(events))(*events)
    if send_input(len(events), batch, c.sizeof(Input)) != len(events):
        raise c.WinError(c.get_last_error())


def placement(root, classic=False):
    received = []

    @window_callback
    def receive(hwnd, msg, wparam, lparam):
        if msg == 0x0202:
            received.append(lparam)
            return 0
        return default_proc(hwnd, msg, wparam, lparam)

    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "overlay window")
        expect(lambda: any(line.startswith("first_model_present,") for line in plugin_frames(root)), "displayed model")
        first = expect(lambda: bounds(hwnd) if bounds(hwnd)[2] != bounds(hwnd)[3] else None,
                       "portrait model viewport")
        assert not is_enabled(hwnd)
        cls = WindowClass(proc=receive, instance=instance, name="Hologram.ModifiedInputReceiver", background=brush(0x181818))
        assert register(c.byref(cls))
        fixture = create_window(0x08000080, cls.name, "Hologram modifier receiver", 0x80000000,
                                first[0], first[1], first[2], first[3], None, None, instance, None)
        assert fixture
        pump(.4)
        assert position(fixture, w.HWND(-1), *first, 0x40)
        pump(.1)
        assert position(hwnd, w.HWND(-1), 0, 0, 0, 0, 0x13)
        pump(.15)
        old = w.POINT()
        assert cursor(c.byref(old))
        point = w.POINT(first[0] + first[2] // 2, first[1] + first[3] // 2)
        blank = w.POINT(first[0] + 4, first[1] + 4)
        control, shift = 0xA2, 0xA0
        button_down, button_up = Input(mouse=Mouse(flags=0x2)), Input(mouse=Mouse(flags=0x4))
        hit = lambda pixel, mode: raw_send(hwnd, 0x8008, mode, (pixel.x & 0xFFFF) | ((pixel.y & 0xFFFF) << 16))
        try:
            expect(lambda: window_at(point) == fixture and window_at(blank) == fixture,
                   f"receiver {fixture} under the model and padding at {first}; initial targets "
                   f"{window_at(point)}, {window_at(blank)}")
            if classic:
                # Find a pixel covered by the original prism, then verify the
                # same pixel is a visible gap in the Classic glyph grid.
                pixels = [(point.x+dx, point.y+dy) for dx in range(-5, 6) for dy in range(-5, 6)]
                original = sample(pixels)
                command(pid, "Ascii 8 1 2 1")
                pump(.4)
                gaps = [xy for xy, a, b in zip(pixels, original, sample(pixels)) if a != [24]*3 and b == [24]*3]
                assert gaps, "expected a Classic gap within the silhouette"
                point = w.POINT(*min(gaps, key=lambda xy: abs(xy[0]-point.x)+abs(xy[1]-point.y)))
            assert window_at(point) == fixture
            inject_sequence(absolute(point), button_down, button_up)
            expect(lambda: len(received) == 1, "ordinary clicks go through model pixels")
            inject(Input(type=1, keyboard=Keyboard(key=shift)))
            expect(lambda: hit(point, 1) and not hit(blank, 1), "Shift coverage matches visible model")
            assert window_at(blank) == fixture
            inject_sequence(absolute(blank), button_down, button_up)
            expect(lambda: len(received) == 2, "Shift click goes through transparent pixels")
            events = len(plugin_frames(root))
            aim = w.POINT(point.x + 45, point.y + 21)
            assert window_at(point) == fixture
            inject_sequence(absolute(point), button_down, absolute(aim), button_up)
            expect(lambda: len(plugin_frames(root)) > events, "Shift drag redraws the model")
            expect(lambda: bounds(hwnd)[2:] != first[2:], "orbit changes the projected viewport")
            rotated = bounds(hwnd)
            assert len(received) == 2
            assert all(abs(rotated[i] + rotated[i+2]/2 - first[i] - first[i+2]/2) <= 1 for i in range(2))
            inject(Input(type=1, keyboard=Keyboard(key=shift, flags=2)))
            command(pid, "ResetOrbit")
            expect(lambda: bounds(hwnd) == first, "reset restores the original crop")
            pump(.2)
            inject(Input(type=1, keyboard=Keyboard(key=control)))
            expect(lambda: hit(point, 2) and not hit(blank, 2), "Ctrl only activates covered pixels")
            if classic:
                assert sample([(point.x, point.y)])[0] == [24]*3, "Ctrl drag must start in a Classic gap"
            assert window_at(blank) == fixture
            inject_sequence(absolute(blank), button_down, button_up)
            expect(lambda: len(received) == 3, "Ctrl click goes through transparent pixels")
            target = w.POINT(point.x + 82, point.y + 43)
            assert window_at(point) == fixture
            inject_sequence(absolute(point), button_down, absolute(target), button_up)
            expect(lambda: all(abs(a-b) <= 2 for a,b in zip(bounds(hwnd)[:2], (first[0] + 82, first[1] + 43))),
                   "Ctrl drag moves model window")
            moved = bounds(hwnd)
            expect(lambda: hit(target, 2), "moved model stays hit-testable")
            inject_sequence(absolute(target), Input(mouse=Mouse(wheel=120, flags=0x0800)))
            expect(lambda: bounds(hwnd)[2] > moved[2], "Ctrl wheel changes render size")
            enlarged = bounds(hwnd)
            assert abs(enlarged[2]/enlarged[3] - moved[2]/moved[3]) < .02
            assert abs((enlarged[0] + enlarged[2] / 2) - target.x) <= 3
            assert abs((enlarged[1] + enlarged[3] / 2) - target.y) <= 3
        finally:
            inject(button_up)
            inject(Input(type=1, keyboard=Keyboard(key=shift, flags=2)))
            inject(Input(type=1, keyboard=Keyboard(key=control, flags=2)))
            move_pointer(old)
            destroy(fixture)
        expect(lambda: not is_enabled(hwnd), "pass-through resumes after releasing Ctrl")
        command(pid, "Settings")
        panel = dialog(pid)
        panel_x, panel_y, _, _ = bounds(panel)
        position(panel, None, panel_x + 40, panel_y - 20, 0, 0, 0x15)
        assert bounds(hwnd) == enlarged
        command(pid, "Hide")
        expect(lambda: not is_visible(hwnd) and is_visible(panel), "model hides independently of settings")
        command(pid, "Show")
        expect(lambda: is_visible(hwnd) and bounds(hwnd) == enlarged, "model window returns to its placement")
        pump(.5)
    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "restarted overlay")
        expect(lambda: is_visible(hwnd) and bounds(hwnd) == enlarged, "persisted placement and render size")
        assert not is_enabled(hwnd)
        command(pid, "ResetPlacement")
        expect(lambda: bounds(hwnd) == first, "reset only window placement")
    return {"initial": first, "rotated": rotated, "dragged": moved, "wheel": enlarged, "cursor_anchor": True,
            "restored_after_restart": True, "separate_settings_window": True, "input_source": "Win32 SendInput",
            "shift_orbit_on_coverage": True, "classic_gesture_in_gap": classic, "ordinary_clicks_and_transparent_clicks_delivered": len(received)}



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--inject-click", action="store_true", help="Send one desktop click to the verified receiver.")
    parser.add_argument("--classic", action="store_true", help="Start placement gestures in a Classic glyph gap.")
    parser.add_argument("--placement", action="store_true", help="Send Ctrl, drag and wheel input to the test overlay.")
    args = parser.parse_args()
    root = args.profile.resolve()
    set_dpi(-4)
    if args.placement:
        result = json.dumps(placement(root, args.classic), indent=2)
        (root / "placement-result.json").write_text(result + "\n")
        print(result)
        return
    clicks = []
    clicked_at = None

    @window_callback
    def receive(hwnd, msg, wparam, lparam):
        nonlocal clicked_at
        if msg == 0x0202:
            point = w.POINT()
            cursor(c.byref(point))
            clicks.append([point.x, point.y])
            clicked_at = time.monotonic()
            set_title(hwnd, TITLE + " - click received")
            return 0
        return default_proc(hwnd, msg, wparam, lparam)

    with run_profile(root) as pid:
        hwnd = expect(lambda: overlay(pid), "overlay window")
        expect(lambda: is_visible(hwnd) and not is_enabled(hwnd), "pass-through overlay")
        left, top, width, height = bounds(hwnd)
        cls = WindowClass(proc=receive, instance=instance, name="Hologram.ClickReceiver",
                          background=brush(0x9ca5e3))
        if not register(c.byref(cls)):
            raise c.WinError(c.get_last_error())
        fixture = create_window(0x80, cls.name, TITLE, 0x80C80000, left, top, width, height,
                                None, None, instance, None)
        if not fixture:
            raise c.WinError(c.get_last_error())
        try:
            position(fixture, get_window(hwnd, 4), left, top, width, height, 0x50)
            point = w.POINT(left + width // 2, top + height // 2)
            expect(lambda: window_at(point) == fixture, "receiver underneath the overlay")
            print("Ready for a desktop click in the receiver's center.", flush=True)
            if args.inject_click:
                click_receiver(point, fixture, lambda: clicked_at is not None)
            end = time.monotonic() + 180
            while time.monotonic() < end and clicked_at is None:
                pump(.1)
            if not clicks:
                raise RuntimeError("The receiver did not get a desktop click.")
            x, y = clicks[0]
            assert left <= x < left + width and top <= y < top + height and is_visible(hwnd) and not is_enabled(hwnd)
            result = {"overlay_bounds": [left, top, width, height], "overlay_pass_through": True,
                      "desktop_mouse_button_up": clicks[0], "separate_receiver_process": True,
                      "input_source": "Win32 SendInput" if args.inject_click else "manual or Computer Use"}
            (root / "desktop-click-result.json").write_text(json.dumps(result, indent=2) + "\n")
            print(json.dumps(result), flush=True)
            if not args.inject_click:
                pump(8)
        finally:
            destroy(fixture)


if __name__ == "__main__":
    main()
