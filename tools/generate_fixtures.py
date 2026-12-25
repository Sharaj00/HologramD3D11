"""Generate the original embedded-texture fixtures using Python's standard library."""
from array import array
import base64
import shutil
import json
import math
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[1] / "skin/HologramD3D11/@Resources"
GL_FLOAT = 5126
GL_U16 = 5123


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))


def pattern():
    width, height = 64, 64
    pixels = bytearray()
    for y in range(height):
        pixels.append(0)
        for x in range(width):
            if min(x, y, width - x - 1, height - y - 1) < 3:
                color = (15, 44, 71)
            elif abs(x + y - width) < 9:
                color = (246, 165, 49)
            else:
                color = (53, 154, 199) if (x // 8 + y // 8) % 2 == 0 else (85, 195, 220)
            pixels.extend(color)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(pixels, 9)) + chunk(b"IEND", b""))


class Glb:
    def __init__(self):
        self.binary = bytearray()
        self.views = []
        self.document = {
            "asset": {"version": "2.0", "generator": "HologramD3D11 fixture generator"},
            "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
            "bufferViews": self.views, "accessors": [], "meshes": [],
            "images": [{"bufferView": self.view(pattern()), "mimeType": "image/png"}],
            "samplers": [{"wrapS": 33071, "wrapT": 33071, "magFilter": 9729, "minFilter": 9729}],
            "textures": [{"sampler": 0, "source": 0}],
            "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0},
                                                    "metallicFactor": 0, "roughnessFactor": 1}}],
        }

    def view(self, data):
        self.binary.extend(b"\0" * (-len(self.binary) % 4))
        index = len(self.views)
        self.views.append({"buffer": 0, "byteOffset": len(self.binary), "byteLength": len(data)})
        self.binary.extend(data)
        return index

    def accessor(self, values, type_name, component=GL_FLOAT, bounds=False):
        sequence = [item for value in values for item in value]
        data = array("f" if component == GL_FLOAT else "H", sequence)
        view = self.view(data.tobytes())
        accessor = {"bufferView": view, "componentType": component, "count": len(values), "type": type_name}
        if bounds:
            columns = list(zip(*values))
            accessor["min"] = [min(column) for column in columns]
            accessor["max"] = [max(column) for column in columns]
        index = len(self.document["accessors"])
        self.document["accessors"].append(accessor)
        return index

    def geometry(self, positions, normals, uv, indices, influences=None):
        attributes = {"POSITION": self.accessor(positions, "VEC3", bounds=True),
                      "NORMAL": self.accessor(normals, "VEC3"), "TEXCOORD_0": self.accessor(uv, "VEC2")}
        if influences is not None:
            attributes["JOINTS_0"] = self.accessor([(0, 1, 0, 0)] * len(positions), "VEC4", GL_U16)
            attributes["WEIGHTS_0"] = self.accessor(influences, "VEC4")
        primitive = {"attributes": attributes, "indices": self.accessor([(i,) for i in indices], "SCALAR", GL_U16),
                     "material": 0}
        self.document["meshes"].append({"primitives": [primitive]})

    def save(self, name):
        self.binary.extend(b"\0" * (-len(self.binary) % 4))
        self.document["buffers"] = [{"byteLength": len(self.binary)}]
        metadata = json.dumps(self.document, separators=(",", ":")).encode("utf-8")
        metadata += b" " * (-len(metadata) % 4)
        header = struct.pack("<4sII", b"glTF", 2, 28 + len(metadata) + len(self.binary))
        (ROOT / name).write_bytes(header + struct.pack("<I4s", len(metadata), b"JSON") + metadata
                                  + struct.pack("<I4s", len(self.binary), b"BIN\0") + self.binary)


def prism():
    scene = Glb()
    positions, normals, xy, triangles = [], [], [], []
    for axis, sign in [(2, 1), (0, 1), (2, -1), (0, -1), (1, 1), (1, -1)]:
        normal = [0, 0, 0]
        normal[axis] = sign
        for u, v in [(-1, -1), (1, -1), (1, 1), (-1, 1)]:
            p = [0, 0, 0]
            p[axis] = sign
            p[(axis + 1) % 3] = u * sign
            p[(axis + 2) % 3] = v
            positions.append(tuple(value * extent for value, extent in zip(p, (.54, .66, .32))))
            normals.append(normal[:])
            xy.append(((u + 1) * .5, (1 - v) * .5))
        triangles.extend(len(positions) - 4 + offset for offset in (0, 1, 2, 0, 2, 3))
    scene.geometry(positions, normals, xy, triangles)
    scene.save("TexturedPrism.glb")


def ribbon():
    scene = Glb()
    positions, xy, triangles, weights = [], [], [], []
    rows = 21
    for row in range(rows):
        t = row / (rows - 1)
        bend = min(1, max(0, (t - .2) / .6))
        for x, u in [(-.42, 0), (.42, 1)]:
            positions.append((x, (t - .5) * 2.2, 0))
            xy.append((u, 1 - t))
            weights.append((1 - bend, bend, 0, 0))
        if row:
            a = (row - 1) * 2
            triangles.extend((a, a + 1, a + 3, a, a + 3, a + 2))
    scene.geometry(positions, [(0, 0, 1)] * len(positions), xy, triangles, weights)
    scene.document["materials"][0]["doubleSided"] = True
    scene.document["nodes"] = [{"mesh": 0, "skin": 0}, {"name": "Root", "children": [2]}, {"name": "Bend"}]
    scene.document["scenes"][0]["nodes"] = [0, 1]
    scene.document["skins"] = [{"joints": [1, 2], "skeleton": 1}]

    times = scene.accessor([(0,), (.5,), (1,), (1.5,), (2,)], "SCALAR", bounds=True)
    identity = (0, 0, 0, 1)
    bend = math.pi / 8
    rotations = scene.accessor([identity, (0, 0, math.sin(bend), math.cos(bend)), identity,
                                (0, 0, -math.sin(bend), math.cos(bend)), identity], "VEC4")
    shifts = scene.accessor([(0, 0, 0), (.38, 0, 0), (0, 0, 0), (-.38, 0, 0), (0, 0, 0)], "VEC3")
    scene.document["animations"] = [
        {"name": name, "samplers": [{"input": times, "output": values, "interpolation": "LINEAR"}],
         "channels": [{"sampler": 0, "target": {"node": node, "path": channel}}]}
        for name, values, node, channel in [("Bend", rotations, 2, "rotation"), ("Sway", shifts, 1, "translation")]
    ]
    scene.save("SkinnedRibbon.glb")


def external_formats():
    fixtures = ROOT / "models"
    assets = fixtures / "assets"
    assets.mkdir(parents=True, exist_ok=True)
    for name in ("TexturedPrism.glb", "SkinnedRibbon.glb"):
        shutil.copyfile(ROOT / name, fixtures / name)
    prism_bytes = (ROOT / "TexturedPrism.glb").read_bytes()
    length, = struct.unpack_from("<I", prism_bytes, 12)
    model = json.loads(prism_bytes[20:20 + length])
    binary = prism_bytes[28 + length:]
    (assets / "prism buffer.bin").write_bytes(binary)
    image = pattern()
    (assets / "grid.png").write_bytes(image)
    model["buffers"][0]["uri"] = "assets/prism%20buffer.bin"
    model["images"][0] = {"uri": "assets/grid.png"}
    (fixtures / "External.gltf").write_text(json.dumps(model, indent=2) + "\n", encoding="utf-8")
    model["buffers"][0]["uri"] = "data:application/octet-stream;base64," + base64.b64encode(binary).decode()
    model["images"][0]["uri"] = "data:image/png;base64," + base64.b64encode(image).decode()
    (fixtures / "DataUri.gltf").write_text(json.dumps(model, indent=2) + "\n", encoding="utf-8")
    (fixtures / "TwoMaterials.obj").write_text("""mtllib assets/tiles.mtl
v -1 -0.7 0
v 0 -0.7 0
v 0 0.7 0
v -1 0.7 0
v 1 -0.7 0
v 1 0.7 0
vt 0 0
vt 1 0
vt 1 1
vt 0 1
usemtl Grid
f 1/1 2/2 3/3 4/4
usemtl Orange
f 2/1 5/2 6/3 3/4
""", encoding="utf-8")
    (assets / "tiles.mtl").write_text("""newmtl Grid
Kd 1 1 1
map_Kd grid.png
newmtl Orange
Kd 0.9 0.15 0.03
""", encoding="utf-8")
    (fixtures / "Plain.obj").write_text("v -1 -1 0\nv 1 -1 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
    (fixtures / "Triangle-ASCII.stl").write_text("""solid triangle
facet normal 0 0 1
 outer loop
  vertex -1 -1 0
  vertex 1 -1 0
  vertex 0 1 0
 endloop
endfacet
endsolid triangle
""", encoding="utf-8")
    (fixtures / "Triangle-binary.stl").write_bytes(
        b"HologramD3D11 original fixture".ljust(80, b" ") +
        struct.pack("<I12fH", 1, 0, 0, 1, -1, -1, 0, 1, -1, 0, 0, 1, 0, 0))

def solid_png(rgb):
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes((0, *rgb)))) + chunk(b"IEND", b""))


def pbr_fixtures():
    for label, metal, rough in [("PBR-Authored", .23, .42), ("PBR-UnitFactors", 1, 1)]:
        asset = Glb()
        asset.document["materials"] = [{"pbrMetallicRoughness": {
            "baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 1, "texCoord": 1},
            "metallicFactor": metal, "roughnessFactor": rough},
            "normalTexture": {"index": 2, "texCoord": 1, "scale": .5},
            "occlusionTexture": {"index": 3, "strength": .6},
            "emissiveTexture": {"index": 4}, "emissiveFactor": [.04, .02, .05]}]
        for rgb in [(0, 170, 230), (160, 133, 250), (150, 0, 0), (205, 138, 220)]:
            index = len(asset.document["images"])
            asset.document["images"].append({"bufferView": asset.view(solid_png(rgb)), "mimeType": "image/png"})
            asset.document["textures"].append({"source": index})
        xy = [(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]
        uv = [(0, 1), (1, 1), (1, 0), (0, 0)]
        asset.geometry(xy, [(0, 0, 1)] * 4, uv, [0, 1, 2, 0, 2, 3])
        attr = asset.document["meshes"][0]["primitives"][0]["attributes"]
        attr["TEXCOORD_1"] = asset.accessor([(1 - u, v) for u, v in uv], "VEC2")
        attr["COLOR_0"] = asset.accessor([(1, .9, .8, 1), (.6, 1, .8, 1), (1, 1, 1, 1), (1, .8, 1, 1)], "VEC4")
        asset.save("models/" + label + ".glb")

    asset = Glb()
    asset.document["nodes"].append({"mesh": 1})
    asset.document["scenes"][0]["nodes"] = [0, 1]
    asset.document["materials"] = []
    for layer, color in [(0.15, (1, 0, 0, .45)), (-.15, (0, 0, 1, .5))]:
        n = len(asset.document["materials"])
        asset.document["materials"].append({"pbrMetallicRoughness": {"baseColorFactor": color},
                                             "alphaMode": "BLEND", "doubleSided": True})
        dx = .35 if layer > 0 else -.35
        positions = [(-.7+dx,-.75,layer), (.7+dx,-.75,layer), (.7+dx,.75,layer), (-.7+dx,.75,layer)]
        asset.geometry(positions, [(0,0,1)]*4, [(0,1),(1,1),(1,0),(0,0)], [0, 1, 2, 0, 2, 3])
        asset.document["meshes"][n]["primitives"][0]["material"] = n
    asset.save("models/AlphaLayers.glb")


def test_environments():
    out = ROOT / "environments"
    out.mkdir(exist_ok=True)
    w, h = 32, 16
    hdr = bytearray(f"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {h} +X {w}\n".encode())
    for y in range(h):
        hdr.extend((2, 2, 0, w))
        for channel in range(4):
            hdr.append(w)
            hdr.extend(133 if channel == 3 else (x * (3 + channel) + y * 4) % 254 + 2 for x in range(w))
    (out / "Warm.hdr").write_bytes(hdr)

    def attr(name, type_name, data):
        return name.encode() + b"\0" + type_name.encode() + b"\0" + struct.pack("<I", len(data)) + data

    channels = b"".join(name + b"\0" + struct.pack("<iB3xii", 2, 0, 1, 1) for name in (b"B", b"G", b"R")) + b"\0"
    box = struct.pack("<4i", 0, 0, w - 1, h - 1)
    header = (struct.pack("<II", 20000630, 2) + attr("channels", "chlist", channels)
              + attr("compression", "compression", b"\0") + attr("dataWindow", "box2i", box)
              + attr("displayWindow", "box2i", box) + attr("lineOrder", "lineOrder", b"\0")
              + attr("pixelAspectRatio", "float", struct.pack("<f", 1))
              + attr("screenWindowCenter", "v2f", struct.pack("<ff", 0, 0))
              + attr("screenWindowWidth", "float", struct.pack("<f", 1)) + b"\0")
    payloads = [struct.pack("<ii", y, w * 12) +
                struct.pack("<" + "f" * (w * 3), *[.05 + (channel + 1) * (x + y) / 30
                for channel in (3, 1, 0) for x in range(w)]) for y in range(h)]
    offsets = b"".join(struct.pack("<Q", len(header) + h * 8 + row * len(payloads[0])) for row in range(h))
    (out / "Cool.exr").write_bytes(header + offsets + b"".join(payloads))
    (out / "Grid.png").write_bytes(pattern())
    try:
        from PIL import Image
        image = Image.new("RGB", (w, h))
        image.putdata([(x * 7, y * 15, 145) for y in range(h) for x in range(w)])
        image.save(out / "Grid.jpg")
    except ImportError:
        pass

def take_glb(name):
    content = (ROOT / name).read_bytes()
    size, = struct.unpack_from("<I", content, 12)
    model = Glb()
    model.document = json.loads(content[20:20+size])
    model.views = model.document["bufferViews"]
    model.binary = bytearray(content[28+size:])
    return model


def vrm_fixtures():
    for revision in (0, 1):
        asset = take_glb("SkinnedRibbon.glb")
        doc = asset.document
        root = len(doc["nodes"])
        doc["nodes"].append({"name": "Avatar root", "children": [0, 1]})
        if revision == 0:
            doc["nodes"][root]["rotation"] = [0, 1, 0, 0]
        doc["scenes"][0]["nodes"] = [root]
        primitive = doc["meshes"][0]["primitives"][0]
        count = doc["accessors"][primitive["attributes"]["POSITION"]]["count"]
        indices = asset.view(struct.pack("<HH", count-2, count-1))
        values = asset.view(struct.pack("<6f", -.14, .14, 0, .14, .14, 0))
        target = len(doc["accessors"])
        doc["accessors"].append({
            "componentType": GL_FLOAT, "count": count, "type": "VEC3",
            "min": [-.14, 0, 0], "max": [.14, .14, 0],
            "sparse": {"count": 2, "indices": {"bufferView": indices, "componentType": GL_U16},
                       "values": {"bufferView": values}},
        })
        primitive["targets"] = [{"POSITION": target}]
        doc["meshes"][0]["weights"] = [.45]
        doc["meshes"][0]["extras"] = {"targetNames": ["Widen tip"]}
        hips = 1
        if revision == 0:
            doc["extensionsUsed"] = ["VRM"]
            doc["extensions"] = {"VRM": {
                "specVersion": "0.0", "meta": {"title": "Original ribbon avatar", "author": "Generated fixture"},
                "humanoid": {"humanBones": [{"bone": "hips", "node": hips}]},
                "blendShapeMaster": {"blendShapeGroups": [{"name": "Widen", "presetName": "unknown",
                                                            "binds": [{"mesh": 0, "index": 0, "weight": 100}]}]},
                "secondaryAnimation": {"boneGroups": [{"bones": [2], "stiffiness": 1.0,
                                                         "gravityPower": .1, "dragForce": .3}],
                                       "colliderGroups": []},
                "materialProperties": [{"shader": "VRM/MToon", "floatProperties": {"_ShadeShift": -.2,
                    "_ShadeToony": .76}, "vectorProperties": {"_ShadeColor": [.06, .25, .48, 1]},
                    "textureProperties": {"_MainTex": 0, "_ShadeTexture": 0}}],
            }}
        else:
            doc["extensionsUsed"] = ["VRMC_vrm", "VRMC_materials_mtoon", "VRMC_springBone"]
            doc["extensionsRequired"] = ["VRMC_vrm", "VRMC_materials_mtoon"]
            doc["extensions"] = {"VRMC_vrm": {"specVersion": "1.0", "meta": {
                "name": "Original ribbon avatar", "authors": ["Generated fixture"]},
                "humanoid": {"humanBones": {"hips": {"node": hips}}},
                "expressions": {"custom": {"widen": {"morphTargetBinds": [
                    {"node": 0, "index": 0, "weight": 1}]}}}},
                "VRMC_springBone": {"specVersion": "1.0", "springs": [{
                    "joints": [{"node": 1}, {"node": 2, "gravityPower": .1}]}]},
            }
            doc["materials"][0]["extensions"] = {"VRMC_materials_mtoon": {
                "specVersion": "1.0", "shadeColorFactor": [.06, .25, .48],
                "shadeMultiplyTexture": {"index": 0}, "shadingShiftFactor": .2,
                "shadingToonyFactor": .76,
            }}
        asset.save(f"models/Avatar{revision}-Ribbon.vrm")

    neutral = take_glb("models/Avatar1-Ribbon.vrm")
    neutral.document["meshes"][0]["weights"] = [0]
    neutral.save("models/Avatar1-Ribbon-Neutral.vrm")

    for label, width in [("ToonOutline", .033), ("ToonPlain", 0)]:
        asset = take_glb("TexturedPrism.glb")
        doc = asset.document
        doc["extensionsUsed"] = ["VRMC_vrm", "VRMC_materials_mtoon"]
        doc["extensionsRequired"] = ["VRMC_vrm", "VRMC_materials_mtoon"]
        doc["extensions"] = {"VRMC_vrm": {"specVersion": "1.0",
            "meta": {"name": "Original toon prism", "authors": ["Generated fixture"]},
            "humanoid": {"humanBones": {"hips": {"node": 0}}}}}
        prim = doc["meshes"][0]["primitives"][0]
        positions = doc["accessors"][prim["attributes"]["POSITION"]]
        view = asset.views[positions["bufferView"]]
        rounded = []
        for i in range(positions["count"]):
            xyz = struct.unpack_from("<3f", asset.binary, view["byteOffset"] + i * 12)
            length = math.sqrt(sum(v*v for v in xyz))
            rounded.append(tuple(v/length for v in xyz))
        prim["attributes"]["NORMAL"] = asset.accessor(rounded, "VEC3")
        doc["materials"][0]["extensions"] = {"VRMC_materials_mtoon": {
            "specVersion": "1.0", "shadeColorFactor": [.04, .2, .4],
            "shadeMultiplyTexture": {"index": 0}, "shadingShiftFactor": .1, "shadingToonyFactor": .93,
            "outlineWidthMode": "screenCoordinates", "outlineWidthFactor": width, "outlineColorFactor": [.4, .016, .2]}}
        asset.save("models/Avatar1-" + label + ".vrm")

    asset = take_glb("models/AlphaLayers.glb")
    asset.document["extensionsUsed"] = ["VRMC_vrm", "VRMC_materials_mtoon"]
    asset.document["extensions"] = {"VRMC_vrm": {"specVersion": "1.0",
        "meta": {"name": "Original translucent layers", "authors": ["Generated fixture"]},
        "humanoid": {"humanBones": {"hips": {"node": 0}}}}}
    for material in asset.document["materials"]:
        tint = material["pbrMetallicRoughness"]["baseColorFactor"]
        material["extensions"] = {"VRMC_materials_mtoon": {"specVersion": "1.0",
            "shadingToonyFactor": .8, "shadeColorFactor": [channel*.2 for channel in tint[:3]]}}
    asset.save("models/Avatar1-Blend.vrm")

    asset = take_glb("models/Avatar1-ToonPlain.vrm")
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 1, 8, 6, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(bytes((0, 137, 210, 255, 0, 137, 210, 255, 255)))) + chunk(b"IEND", b""))
    asset.document["images"][0] = {"bufferView": asset.view(png), "mimeType": "image/png"}
    asset.document["materials"][0]["alphaMode"] = "MASK"
    asset.document["materials"][0]["alphaCutoff"] = .5
    asset.save("models/Avatar1-Mask.vrm")

if __name__ == "__main__":
    ROOT.mkdir(parents=True, exist_ok=True)
    prism()
    ribbon()
    external_formats()
    pbr_fixtures()
    colored = take_glb("SkinnedRibbon.glb")
    primitive = colored.document["meshes"][0]["primitives"][0]
    count = colored.document["accessors"][primitive["attributes"]["POSITION"]]["count"]
    primitive["attributes"]["COLOR_0"] = colored.accessor(
        [(1, .2, .5, 1) if i < count/2 else (.2, 1, .6, 1) for i in range(count)], "VEC4")
    colored.save("models/ColoredRibbon.glb")
    test_environments()
    vrm_fixtures()
