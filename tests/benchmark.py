"""Compare native and WebView2 Rainmeter rendering in generated portable profiles."""
import argparse
import base64
import csv
import json
import math
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import time
from contextlib import contextmanager

import psutil

from probe import (WindowClass, bang, backdrop_proc, bind, bounds, brush, c, command, create_window,
                   destroy, expect, get_window, instance, overlay, position, pump, register, sample,
                   set_dpi, user, w, windows)

PROJECT = Path(__file__).resolve().parents[1]
SNAPSHOT = PROJECT.parent / "HologramWebView/skin"
SOURCE = Path("C:/Soft/Rainmeter")
ASSET = PROJECT / "skin/HologramD3D11/@Resources"
RELEASE = PROJECT / "build/Release"
MONITOR = RELEASE / "HologramMonitor.exe"
COMPOSITOR = RELEASE / "HologramCompositor.exe"
BENCH = "HologramWebViewBaseline"
SI = subprocess.STARTUPINFO(dwFlags=1, wShowWindow=0)

BRIDGE = r"""
function BenchSave(values)
    local file = assert(io.open(resDir .. "bench-web.csv", "a"))
    file:write(values, "\n")
    file:close()
end
"""

TIMING = r"""
const bench = { rows: [], first: false, phase: "", last: 0 };
function benchSave(text) {
    RainmeterAPI.Bang('!CommandMeasure LuaScript "BenchSave(\'' + text + '\')"');
}
function benchMotion() {
    bench.rows = [];
    bench.phase = 'motion';
    bench.last = 0;
    rotating = true;
    rotSpd = 35 * Math.PI / (180 * 60);
}
function benchStop() {
    rotating = false;
    bench.phase = '';
    for (let i = 0; i < bench.rows.length; i += 100)
        benchSave('delta,' + bench.rows.slice(i, i + 100).join(','));
}
function benchFrame(now, cost) {
    if (!bench.first) {
        bench.first = true;
        const canvas = renderer.domElement;
        benchSave(['host', Date.now(), innerWidth, innerHeight, devicePixelRatio,
            canvas.width, canvas.height].join(','));
    }
    if (model) {
        if (bench.first !== 'model') {
            bench.first = 'model';
            benchSave(['model', Date.now(), renderer.info.render.calls,
                renderer.info.render.triangles, renderer.info.memory.geometries,
                renderer.info.memory.textures, renderer.domElement.width, renderer.domElement.height,
                renderer.getPixelRatio(), camera.fov, zoomAdj].join(','));
        }
        if (bench.phase && bench.last)
            bench.rows.push((now - bench.last).toFixed(3) + '/' + cost.toFixed(3));
        bench.last = now;
    }
}
"""


def ini(root, config, x=0, y=0, loaded=True):
    size = f"[{config}]\nActive=1\nWindowX={x}\nWindowY={y}\nAlwaysOnTop=2\nDraggable=0\nKeepOnScreen=0\n"
    body = f"[Rainmeter]\nSkinPath={root / 'Skins'}\\\nLogging=1\nDisableVersionCheck=1\nLanguage=1033\n"
    (root / "Rainmeter.ini").write_text(body + ("\n" + size if loaded else ""), encoding="utf-16")


def prepare(root, variant, model, screen, scale):
    root.mkdir()
    (root / "Skins").mkdir()
    (root / "Plugins").mkdir()
    (root / "Temp").mkdir()
    for name in ("Rainmeter.exe", "Rainmeter.dll", "Rainmeter.exe.config"):
        shutil.copy2(SOURCE / name, root)
    shutil.copytree(SOURCE / "Languages", root / "Languages")
    logical_w, logical_h = (round(value / scale) for value in screen)
    x, y = (logical_w - 360) // 2, (logical_h - 360) // 2
    if variant in ("native", "bare", "stage1", "pbr", "hdri"):
        config = "HologramD3D11"
        ini(root, config, x, y, variant != "bare")
        if variant == "bare":
            # A minimal, transparent Rainmeter skin avoids the first-run default layout.
            ini(root, config)
            skin = root / "Skins" / config
            skin.mkdir()
            (skin / f"{config}.ini").write_text("[Rainmeter]\nUpdate=1000\n[Anchor]\nMeter=Shape\n"
                "Shape=Rectangle 0,0,1,1 | Fill Color 0,0,0,0 | StrokeWidth 0\n")
            return config
        dll = PROJECT / "build/stage1/HologramD3D11.dll" if variant == "stage1" else RELEASE / "HologramD3D11.dll"
        shutil.copy2(dll, root / "Plugins")
        skin = root / "Skins" / config
        shutil.copytree(ASSET, skin / "@Resources")
        path = skin / f"{config}.ini"
        source = (ASSET.parent / path.name).read_text(encoding="utf-8-sig")
        model_entry = ("models/" if variant in ("pbr", "hdri") else "") + model
        source = re.sub(r"(?m)^OverlayY=.*", "OverlayY=0", source)
        source = re.sub(r"(?m)^Model=.*", "Model=" + ("#@#" + model_entry if model else ""), source)
        source = source.replace(";Diagnostics=", "Diagnostics=").replace("Probe=1", "Probe=0\nUnlit=1\nPlay=0").replace("Update=500", "Update=1000")
        # No on-screen controls or periodic status redraw in the timing runs.
        path.write_text(source[:source.index("[ControlStyle]")], encoding="utf-8")
        return config

    compact = variant == "compact"
    ini(root, BENCH, x if compact else 0, y if compact else 0)
    skin = root / "Skins" / BENCH
    shutil.copytree(SNAPSHOT / "@Resources", skin / "@Resources")
    for plugin in ("WebView2.dll", "FileView.dll"):
        shutil.copy2(SOURCE / "Plugins" / plugin, root / "Plugins")
    source = (SNAPSHOT / "hologram.ini").read_text(encoding="utf-8-sig")
    if compact:
        source = source.replace("ViewW=#SCREENAREAWIDTH#", "ViewW=360").replace("ViewH=#SCREENAREAHEIGHT#", "ViewH=360")
    (skin / f"{BENCH}.ini").write_text(source, encoding="utf-8")
    resources = skin / "@Resources"
    (resources / "models").mkdir(exist_ok=True)
    (resources / "hdri").mkdir(exist_ok=True)
    if model:
        shutil.copy2(ASSET / model, resources / "models")
    (resources / "models.txt").write_text(model + "\n" if model else "")
    (resources / "hdri.txt").write_text("")
    settings = dict(model=("models/" + model) if model else "", rotating=False, stage=360, rscale=scale,
                    fps=60, ondemand=True, aa=False, damp=False, shading="unlit", zoom=100*1.06/1.10,
                    fov=math.degrees(.65), cam=dict(px=0,py=0,pz=1,tx=0,ty=0,tz=0), hdri="off")
    (resources / "settings.txt").write_bytes(base64.urlsafe_b64encode(json.dumps(settings).encode()).rstrip(b"="))
    with (resources / "scanner.lua").open("a", encoding="utf-8") as file:
        file.write(BRIDGE)
    path = resources / "index.html"
    html = path.read_text(encoding="utf-8-sig")
    html = re.sub(r'<link href="https://fonts.googleapis.com/[^>]+>', "", html)
    html = html.replace("let inFrame=false;", TIMING + "\nlet inFrame=false;")
    html = html.replace("        renderer.render(scene,camera);",
        "        const benchStart = performance.now();\n        renderer.render(scene,camera);\n"
        "        benchFrame(now, performance.now() - benchStart);")
    path.write_text(html, encoding="utf-8")
    return BENCH


@contextmanager
def launch(root):
    env = os.environ.copy()
    env.update(TEMP=str(root / "Temp"), TMP=str(root / "Temp"),
               WEBVIEW2_USER_DATA_FOLDER=str(root / "BrowserData"))
    args = [str(root / "Rainmeter.exe")]
    with subprocess.Popen(args, cwd=root, env=env, startupinfo=SI) as proc:
        try:
            yield proc.pid
        finally:
            if proc.poll() is None:
                try:
                    bang(proc.pid, "!Quit")
                    proc.wait(timeout=5)
                except (KeyError, OSError, subprocess.TimeoutExpired):
                    proc.terminate()


@contextmanager
def neutral_backdrop(prefix, screen):
    if not prefix:
        yield None
        return
    backdrop = WindowClass(proc=backdrop_proc, instance=instance, name="HologramBenchmark" + prefix,
                           background=brush(0x181818))
    if not register(c.byref(backdrop)):
        raise c.WinError(c.get_last_error())
    x, y = screen[0]//2 - 270, screen[1]//2 - 270
    window = create_window(0x08000080, backdrop.name, "Hologram benchmark background", 0x80000000,
                           x,y,540,540,None,None,instance,None)
    if not window:
        raise c.WinError(c.get_last_error())
    try:
        position(window, w.HWND(-1), x,y,540,540,0x50)
        pump(.15)
        yield window
    finally:
        destroy(window)


def processes(pid):
    children = psutil.Process(pid).children(recursive=True)
    target = [pid] + [p.pid for p in children if p.name().lower() == "msedgewebview2.exe"]
    dwm_pids = [p.pid for p in psutil.process_iter(["name"]) if (p.info["name"] or "").lower() == "dwm.exe"]
    return target, dwm_pids


def snapshot(pids):
    output = subprocess.run([str(MONITOR), "gpu", *map(str, pids)],
                            check=True, capture_output=True, text=True, startupinfo=SI).stdout
    gpu = {int(row[0]): [None if v == "NA" else int(v) for v in row[1:]]
           for row in csv.reader(output.splitlines())}
    result = {}
    for pid in pids:
        try:
            proc = psutil.Process(pid)
            cpu = proc.cpu_times()
            result[pid] = dict(cpu=cpu.user + cpu.system,
                               private=getattr(proc.memory_info(), "private", None),
                               gpu=gpu.get(pid, []))
        except (psutil.AccessDenied, psutil.NoSuchProcess):
            result[pid] = dict(cpu=None, private=None, gpu=gpu.get(pid, []))
    return result


def summarize(before, after, ids, elapsed):
    totals = {"cpu_one_core_pct": [], "private_mib": [], "gpu_node_ticks_per_s": []}
    for pid in ids:
        a, b = before.get(pid, {}), after.get(pid, {})
        if a.get("cpu") is not None and b.get("cpu") is not None:
            totals["cpu_one_core_pct"].append((b["cpu"] - a["cpu"]) / elapsed * 100)
        if b.get("private") is not None:
            totals["private_mib"].append(b["private"] / 2**20)
        pairs = [(old, new) for old, new in zip(a.get("gpu", []), b.get("gpu", []))
                 if old is not None and new is not None]
        if pairs:
            totals["gpu_node_ticks_per_s"].append(sum(n - o for o, n in pairs) / elapsed)
    return {key: sum(values) if values else None for key, values in totals.items()}


def composition():
    run = subprocess.run([str(COMPOSITOR)], capture_output=True, text=True, startupinfo=SI)
    return list(map(int, run.stdout.split(","))) if run.returncode == 0 else None


def take_window(pid, seconds):
    target, dwm = processes(pid)
    before = snapshot(target + dwm)
    start_dwm = composition()
    samples = []
    start = time.perf_counter()
    for index in range(seconds):
        time.sleep(max(0, start + index + .8 - time.perf_counter()))
        try:
            gpu = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu",
                                  "--format=csv,noheader,nounits"],
                                 capture_output=True, text=True, startupinfo=SI, timeout=1)
            if gpu.returncode == 0:
                samples.append(int(gpu.stdout.splitlines()[0]))
        except (OSError, ValueError, subprocess.TimeoutExpired):
            pass
    time.sleep(max(0, start + seconds - time.perf_counter()))
    end = time.perf_counter()
    end_dwm = composition()
    after = snapshot(target + dwm)
    width = end - start
    return dict(start_qpc_ms=start * 1000, end_qpc_ms=end * 1000, wall_seconds=width,
                target=summarize(before, after, target, width), dwm=summarize(before, after, dwm, width),
                dwm_global_before=start_dwm, dwm_global_after=end_dwm,
                nvidia_adapter_util_samples=samples, target_pids=target, dwm_pids=dwm,
                before=before, after=after)


def web_command(pid, script):
    bang(pid, f'!CommandMeasure WebView2 "Execute {script}" {BENCH}')


def rows(path):
    if not path.exists():
        return []
    return list(csv.reader(path.read_text().splitlines()))


def visible_prism(screen):
    x, y = screen[0] // 2, screen[1] // 2
    # The fixture has a saturated cyan grid and an orange diagonal stripe.
    colors = sample([(x + dx, y + dy) for dx, dy in [(-40, 0), (40, 0), (0, -50), (0, 50)]])
    return sum(b - r > 65 and g > 100 for r, g, b in colors) >= 2


def percentile(values):
    if not values:
        return None
    return dict(samples=len(values), p50=statistics.median(values), p95=sorted(values)[math.ceil(.95*len(values))-1])


def measure_process(root, pid, log, variant, model, screen, seconds, pacing, background, launch_at):
    result = {}
    native = variant in ("native", "stage1", "pbr", "hdri")
    expect(lambda: windows(pid).get("RainmeterMeterWindow"), "Rainmeter skin", timeout=18)
    if background:
        window = expect(lambda: overlay(pid), "native composition window")
        left, top, width, height = bounds(background)
        position(background, get_window(window, 4), left, top, width, height, 0x50)
    if model == "TexturedPrism.glb":
        try:
            expect(lambda: visible_prism(screen), "first visible prism", timeout=14)
            result["first_visible_ms"] = (time.perf_counter() - launch_at) * 1000
        except RuntimeError as error:
            result["visible_probe_error"] = str(error)
    if variant != "bare":
        wanted = ("first_model_present" if model else "present") if native else ("model" if model else "host")
        expect(lambda: any(r[0] == wanted for r in rows(log)), wanted, timeout=16)
    host = overlay(pid) if native else windows(pid).get("RainmeterMeterWindow")
    result["bounds_physical"] = bounds(host)
    if variant in ("pbr", "hdri"):
        command(pid, "Shading 2")
        environment = "Studio" if variant == "pbr" else str(log.parent / "environments/Warm.hdr")
        command(pid, "Environment " + environment)
        expect(lambda: any(r[0] == "env_ready" for r in rows(log)), "prepared environment")
    if model == "SkinnedRibbon.glb" and not native:
        web_command(pid, "if(!animPaused)toggleAnimPause()")
    time.sleep(2.0)
    if not pacing:
        result["idle"] = take_window(pid, seconds)
    if model:
        if native:
            if model == "SkinnedRibbon.glb":
                command(pid, "Play")
            else:
                command(pid, "Spin -35")
        else:
            web_command(pid, "benchMotion()" if model != "SkinnedRibbon.glb" else
                        "bench.phase='motion';bench.rows=[];bench.last=0;toggleAnimPause()")
        time.sleep(1.0)
        if pacing:
            x, y = screen[0] // 2 - 48, screen[1] // 2 - 48
            with (root / "desktop.csv").open("w") as capture:
                run = subprocess.run([str(COMPOSITOR), str(x), str(y), "96", str(seconds)],
                                     stdout=capture, stderr=subprocess.PIPE, text=True, startupinfo=SI)
            result["capture_exit"] = run.returncode
            result["capture_error"] = run.stderr.strip()
        else:
            result["motion"] = take_window(pid, seconds)
        if native:
            command(pid, "Pause" if model == "SkinnedRibbon.glb" else "Spin 0")
        else:
            web_command(pid, "benchStop()")
            expect(lambda: any(r[0] == "delta" for r in rows(log)), "browser render timing", timeout=5)
        time.sleep(.2)

    return result

def workload(root, config, variant, model, screen, seconds, pacing):
    native = variant in ("native", "stage1", "pbr", "hdri")
    resources = root / "Skins" / config / "@Resources"
    log = resources / ("render.csv" if native else "bench-web.csv")
    result = {}
    tag = root.name + str(time.perf_counter_ns()) if native and model == "TexturedPrism.glb" else ""
    with neutral_backdrop(tag, screen) as background:
        launch_at = time.perf_counter()
        with launch(root) as pid:
            result = measure_process(root, pid, log, variant, model, screen, seconds, pacing, background, launch_at)
    records = rows(log)
    if native and records:
        start = next(r for r in records if r[0] == "start")
        epoch = float(start[3]) / float(start[4]) * 1000 - float(start[2])
        result["native_first_submit_ms"] = next((epoch + float(r[2]) - launch_at * 1000
            for r in records if r[0] == "first_model_present"), None)
        result["native_stop"] = next((r for r in records if r[0] == "stop"), None)
        for phase in ("idle", "motion"):
            if phase in result:
                data = result[phase]
                selected = [r for r in records if data["start_qpc_ms"] <= epoch + float(r[2]) <= data["end_qpc_ms"]]
                presents = [float(r[2]) for r in selected if r[0] == "present"]
                data["present_success_intervals_ms"] = percentile([b - a for a, b in zip(presents, presents[1:])])
                data["presents"] = len(presents)
                data["busy"] = sum(r[0] == "busy" for r in selected)
    elif records:
        result["web_info"] = [r for r in records if r[0] in ("host", "model")]
        if model:
            pairs = [tuple(map(float, item.split("/"))) for r in records if r[0] == "delta" for item in r[1:]]
            result["web_submission_intervals_ms"] = percentile([d for d, _ in pairs])
            result["web_render_call_ms"] = percentile([cost for _, cost in pairs])
    if pacing and result.get("capture_exit") == 0:
        desktop = rows(root / "desktop.csv")
        hz = int(desktop[0][1])
        times = [int(r[1]) * 1000 / hz for r in desktop[1:] if r[2] == "1"]
        result["visible_crop_intervals_ms"] = percentile([b - a for a, b in zip(times, times[1:])])
        result["desktop_samples"] = len(desktop) - 1
        result["confirmed_dwm_frames_during_sampling"] = int(desktop[-1][3]) - int(desktop[1][3])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--seconds", type=int, default=5)
    parser.add_argument("--rounds", type=int, default=2)
    parser.add_argument("--pacing", action="store_true")
    parser.add_argument("--empty", action="store_true")
    parser.add_argument("--rigged", action="store_true")
    parser.add_argument("--variants", nargs="+", choices=["native", "stage1", "compact", "full", "bare", "pbr", "hdri"],
                        default=["native", "compact", "full"])
    args = parser.parse_args()
    args.output = args.output.resolve()
    args.output.mkdir()
    set_dpi(-4)
    metrics = bind(user, "GetSystemMetrics", c.c_int, c.c_int)
    dpi = bind(user, "GetDpiForSystem", w.UINT)()
    screen = [metrics(0), metrics(1)]
    model = "" if args.empty else ("SkinnedRibbon.glb" if args.rigged else "TexturedPrism.glb")
    print("screen", screen, "DPI", dpi, "model", model)
    results = []
    for round_index in range(args.rounds):
        order = args.variants if round_index % 2 == 0 else list(reversed(args.variants))
        for variant in order:
            root = args.output / variant
            selected = "PBR-Authored.glb" if variant in ("pbr", "hdri") else model
            if round_index == 0:
                config = prepare(root, variant, selected, screen, dpi / 96)
            else:
                config = BENCH if variant in ("compact", "full") else "HologramD3D11"
            resources = root / "Skins" / config / "@Resources"
            for name in ("render.csv", "bench-web.csv"):
                epoch_log = resources / name
                if epoch_log.exists():
                    epoch_log.rename(resources / f"{round_index - 1}-{name}")
            result = dict(variant=variant, round=round_index, model=selected)
            print("run", variant, round_index, flush=True)
            try:
                result.update(workload(root, config, variant, selected if variant != "bare" else "",
                                       screen, args.seconds, args.pacing))
            except (RuntimeError, KeyError, OSError) as exc:
                result["error"] = str(exc)
            print(json.dumps({key: value for key, value in result.items() if key not in ("idle", "motion")}))
            results.append(result)
            (args.output / "summary.json").write_text(json.dumps(results, indent=2) + "\n")


if __name__ == "__main__":
    main()
