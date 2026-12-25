# HologramD3D11

A Rainmeter skin and native Direct3D 11 plugin for displaying 3D models directly on the Windows desktop. The transparent, GPU-rendered overlay passes ordinary mouse input through to the desktop and applications.

Inspired by the [original Hologram skin on the Rainmeter forum](https://forum.rainmeter.net/viewtopic.php?t=22766).

## Installation

Requires Windows 10/11, a Direct3D 11-capable GPU and **64-bit Rainmeter 4.5.28 or newer** (tested on Windows 11 with Rainmeter 4.5.28).

1. Download the `.rmskin` package from [Releases](https://github.com/Sharaj00/HologramD3D11/releases) and open it with Rainmeter Skin Installer.
2. Install and load `HologramD3D11.ini`. The included `Bunny.fbx` model appears on the desktop on first launch.
3. In Rainmeter Manage, load `HologramD3D11 > Settings > HologramD3D11Settings.ini` to open the settings panel. Select your own model or catalog folder there. Closing the panel leaves the model running.

| Shortcut | Action |
| --- | --- |
| Shift + left drag | Orbit the model |
| Ctrl + left drag | Move the model |
| Ctrl + wheel | Resize the model |

## Features

- Local GLB/glTF, FBX, OBJ, STL and VRM 0.x/1.0 models; `.blend` live preview with an installed Blender.
- Skeletal animation and selectable clips for supported formats, playback speed, pause and auto-rotation.
- Textured, solid, wireframe, point and ASCII rendering (Standard and Classic, configurable glyphs/fonts).
- PBR, diffuse and unlit shading, three lights, environment maps, material transparency and emissive bloom.
- Configurable camera, GPU, FPS limit, render scale, adaptive resolution and multiple antialiasing methods.
- On-demand rendering and automatic pause when fully covered by other windows; persistent per-skin settings and English/Russian settings UI.

## Known limitations

- x64 Windows only; not a full-featured 3D engine. Import support is a subset of each format. Animated morph targets, VRM expressions/spring bones, compressed glTF textures and advanced materials are not supported.
- Blender preview requires a local Blender installation and a saved, trusted project. Procedural materials may need baking; only the glTF-exportable subset is displayed.
- Large assets are subject to geometry, texture and memory budgets. Render surfaces are capped at 4096 pixels per axis. Transparent materials use approximate order-independent blending.
- Local files only; external dependencies must use supported relative paths. Model-specific compatibility may vary.

See the [format support matrix](docs/formats.md) and [developer reference](docs/usage.md) for detailed limitations, controls and tests.

## Build from source

Requires CMake 3.24+, MSVC x64 and a Windows SDK with FXC.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
python tools/build_release.py --version 2.0.0
```

The DLL is at `build/Release/HologramD3D11.dll`; the installable package is written to `build/releases/`.

Third-party components and their licenses are included in [vendor](vendor), with license notices also included in the release package.

## License and credits

Developed by **Sol 6.2 and sharaj00**. Version 2.0.0 is a native Direct3D 11 rewrite of the earlier experimental WebView-based version 1.0.0.

Original project code, skin and the Bunny.fbx demonstration model are licensed under the [GNU General Public License v3.0](LICENSE) (GPL-3.0-only). Third-party licenses and the CC0 development fixtures retain their own terms; see [NOTICE](NOTICE) and [vendor](vendor).
