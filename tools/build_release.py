"""Create an x64 Rainmeter release package from a local Release build."""

import argparse
import hashlib
from pathlib import Path
import re
import struct
import zipfile

ROOT = Path(__file__).resolve().parents[1]
SKIN = ROOT / "skin" / "HologramD3D11"
PLUGIN = ROOT / "build" / "Release" / "HologramD3D11.dll"
FOOTER = struct.Struct("<qB7s")
SKIN_FILES = (
    "HologramD3D11.ini",
    "Settings/HologramD3D11Settings.ini",
    "@Resources/models/Bunny.fbx",
)
LICENSES = {
    "cgltf": "LICENSE",
    "cmaa2": "LICENSE.txt",
    "living-ascii": "LICENSE",
    "meshoptimizer": "LICENSE.md",
    "rainmeter": "COPYING",
    "smaa": "LICENSE.txt",
    "tinyexr": "LICENSE",
    "ufbx": "LICENSE",
}


def build(version: str, author: str, output: Path, plugin: Path) -> Path:
    if not re.fullmatch(r"[0-9][A-Za-z0-9.-]*", version):
        raise ValueError("Version must start with a digit and contain only letters, digits, dots or hyphens.")
    if not author.strip() or any(c in author for c in "\r\n\0"):
        raise ValueError("Author must be a non-empty single line.")
    dll = plugin.read_bytes()
    if len(dll) < 64 or dll[:2] != b"MZ":
        raise ValueError("Plugin is not a PE file.")
    pe = struct.unpack_from("<I", dll, 60)[0]
    if dll[pe:pe + 6] != b"PE\0\0\x64\x86":
        raise ValueError("An x64 plugin is required.")
    metadata = (
        "[rmskin]\r\n"
        "Name=HologramD3D11\r\n"
        f"Author={author}\r\n"
        f"Version={version}\r\n"
        "MinimumRainmeter=4.5.28\r\n"
        "MinimumWindows=10.0\r\n"
        "LoadType=Skin\r\n"
        "Load=HologramD3D11\\HologramD3D11.ini\r\n"
    )
    entries = {"RMSKIN.ini": metadata.encode("utf-16"), "Plugins/64bit/HologramD3D11.dll": dll}
    for name in SKIN_FILES:
        entries[f"Skins/HologramD3D11/{name}"] = (SKIN / name).read_bytes()
    for filename in ("LICENSE", "NOTICE"):
        entries[f"Skins/HologramD3D11/@Resources/licenses/{filename}"] = (ROOT / filename).read_bytes()
    for component, filename in LICENSES.items():
        entries[f"Skins/HologramD3D11/@Resources/licenses/{component}-{filename}"] = (
            ROOT / "vendor" / component / filename
        ).read_bytes()
    if b"Model=#@#models\\Bunny.fbx" not in entries["Skins/HologramD3D11/HologramD3D11.ini"]:
        raise ValueError("The render skin must load the bundled Bunny model by default.")

    output.mkdir(parents=True, exist_ok=True)
    package = output / f"HologramD3D11-{version}-x64.rmskin"
    # Rainmeter packages are standard ZIP archives followed by a 16-byte footer.
    # Use an allowlist to exclude development fixtures, local state and test logs.
    with package.open("xb") as stream:
        with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            for name, data in entries.items():
                archive.writestr(name, data)
        size = stream.tell()
        stream.write(FOOTER.pack(size, 0, b"RMSKIN\0"))
    with package.open("rb") as stream:
        stream.seek(-FOOTER.size, 2)
        assert FOOTER.unpack(stream.read()) == (size, 0, b"RMSKIN\0")
    with zipfile.ZipFile(package) as archive:
        if archive.testzip() is not None or set(archive.namelist()) != entries.keys():
            raise RuntimeError("Archive integrity check failed.")
        for name, data in entries.items():
            if archive.read(name) != data:
                raise RuntimeError(f"Archive content mismatch: {name}")
    digest = hashlib.sha256(package.read_bytes()).hexdigest()
    package.with_suffix(".rmskin.sha256").write_text(f"{digest}  {package.name}\n", encoding="ascii")
    print(f"{package}: {package.stat().st_size:,} bytes\nSHA-256: {digest}")
    return package


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--author", default="Sol 6.2 and sharaj00")
    parser.add_argument("--output", type=Path, default=ROOT / "build" / "releases")
    parser.add_argument("--plugin", type=Path, default=PLUGIN)
    args = parser.parse_args()
    build(args.version, args.author, args.output, args.plugin)


if __name__ == "__main__":
    main()
