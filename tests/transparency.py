"""Check order-independent transparency using two intersecting GLB cards."""

import argparse
import json
from pathlib import Path
import sys

import probe
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import generate_fixtures as fixtures


def make_model(path, reverse, coplanar):
    scene = fixtures.Glb()
    scene.document["materials"] = [
        {"doubleSided": True, "pbrMetallicRoughness": {"baseColorFactor": color},
         "alphaMode": mode}
        for color, mode in [
            ([.12, .12, .12, 1], "OPAQUE"),
            ([1, 0, 0, .5], "BLEND"),
            ([0, 0, 1, .5], "BLEND"),
        ]
    ]
    for material, half_width, half_height, left_z, right_z in [
        (0, 1, 1, -.6, -.6),
        (1, .8, .8, -.3, .3),
        (2, .8, .8, .3, -.3),
    ]:
        if coplanar:
            left_z = right_z = 0
        scene.geometry(
            [(-half_width, -half_height, left_z), (half_width, -half_height, right_z),
             (half_width, half_height, right_z), (-half_width, half_height, left_z)],
            [(0, 0, 1)] * 4, [(0, 0), (1, 0), (1, 1), (0, 1)],
            [0, 1, 2, 0, 2, 3])
        scene.document["meshes"][-1]["primitives"][0]["material"] = material
    primitives = [mesh["primitives"][0] for mesh in scene.document["meshes"]]
    if reverse:
        primitives[1:] = reversed(primitives[1:])
    scene.document["meshes"] = [{"primitives": primitives}]
    fixtures.ROOT = path.parent
    scene.save(path.name)


def verify(root):
    paths = {}
    for case in ("intersecting", "coplanar"):
        paths[case] = [root / f"{case}.glb", root / f"{case}-reversed.glb"]
        for path, reverse in zip(paths[case], (False, True)):
            make_model(path, reverse, case == "coplanar")

    probe.set_dpi(-4)
    results = {}
    with probe.run_profile(root) as pid:
        hwnd = probe.expect(lambda: probe.overlay(pid), "overlay window")
        probe.expect(lambda: any(line.startswith("first_model_present,")
                                 for line in probe.plugin_frames(root)), "initial model")
        probe.command(pid, "Pause")
        probe.command(pid, "Shading 1")
        probe.command(pid, "ResetOrbit")
        request = 1
        for case, models in paths.items():
            captures = []
            for path in models:
                request += 1
                probe.command(pid, f"Load {path}")
                probe.expect(lambda: any(line.startswith("first_model_present,") and
                                         line.endswith(f",{request}") for line in probe.plugin_frames(root)),
                             path.name, timeout=30)
                probe.pump(.4)
                x, y, width, height = probe.bounds(hwnd)
                points = [(x + width * u // 100, y + height * v // 100)
                          for u in (42, 48, 52, 58) for v in (42, 48, 52, 58)]
                captures.append(probe.sample(points))
            difference = max(abs(a - b) for first, second in zip(*captures) for a, b in zip(first, second))
            assert all(r > g + 35 and b > g + 35 for r, g, b in captures[0]), (case, captures)
            assert difference <= 3, (case, difference, captures)
            results[case] = {"maximum_channel_difference": difference, "samples": captures}
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    args = parser.parse_args()
    result = verify(args.profile.resolve())
    print(json.dumps(result, indent=2))
    (args.profile / "transparency-result.json").write_text(json.dumps(result, indent=2) + "\n")
